#include "PanoramaLink.h"

#include "core/Log.h"

#include <QFile>

#include <climits>

namespace rl {

using bcpano::Action;

namespace {
constexpr int kReadSliceMs = 200;
} // namespace

struct PanoramaLink::Pending {
    Action action = Action::Stop;
    int channel = 0;
    int inputId = -1;
    quint32 messId = 0;
    QElapsedTimer timer;
    QString filePath;    // setLocation: the file going up
    qint64 fileSize = 0;
    qint64 offset = 0;   // the next step's fread offset
    QByteArray pieceExt; // <binaryData> Extension of the file steps
    int piece = 0;
};

PanoramaLink::PanoramaLink(BaichuanControl::Params params, Callbacks callbacks)
    : m_params(std::move(params)), m_cb(std::move(callbacks))
{
    m_thread = std::thread([this] { run(); });
}

PanoramaLink::~PanoramaLink()
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_stop = true;
        m_queue.clear();
    }
    m_cv.notify_all();
    if (m_thread.joinable())
        m_thread.join();
}

void PanoramaLink::post(Command command)
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_queue.push_back(std::move(command));
    }
    m_cv.notify_all();
}

void PanoramaLink::start(int channel, int inputId, const QString &saveDir)
{
    Command c;
    c.action = Action::Start;
    c.channel = channel;
    c.inputId = inputId;
    c.saveDir = saveDir;
    post(std::move(c));
}

void PanoramaLink::stop(int channel, int inputId)
{
    Command c;
    c.channel = channel;
    c.inputId = inputId;
    post(std::move(c));
}

void PanoramaLink::setLocation(int channel, int inputId, const bcpano::Location &location,
                               const QString &filePath, int fileSize)
{
    Command c;
    c.action = Action::SetLocation;
    c.channel = channel;
    c.inputId = inputId;
    c.location = location;
    c.filePath = filePath;
    c.fileSize = fileSize;
    post(std::move(c));
}

void PanoramaLink::begin(BaichuanControl &bc, const Command &c, std::unique_ptr<Pending> &pending)
{
    const QString action = QLatin1String(bcpano::actionName(c.action));
    const auto fail = [&](const QString &why) { m_cb.controlDone(c.channel, c.inputId, action, false, 0, why); };
    const QByteArray ext = bcpano::extensionXml(c.channel, c.inputId, false);
    if (c.action == Action::Start) {
        // Start needs a saveDir (else -207).
        if (c.saveDir.isEmpty()) {
            fail(QStringLiteral("save directory is empty."));
            return;
        }
        const quint32 messId = bc.newMessageId();
        if (!bc.sendMessage(bcpano::kCmdPanoramaStitchControl, c.channel, messId, ext,
                            bcpano::controlXml(Action::Start))) {
            fail(QStringLiteral("send failed"));
            return;
        }
        // The device's one panorama state is the new start's from here on; a
        // running stream is dropped without a report.
        if (m_receiver)
            qCInfo(lcProto) << m_params.host << "panorama stitch: new start supersedes ch" << m_streamChannel;
        m_receiver = std::make_unique<bcpano::Receiver>(c.saveDir);
        m_streamMessId = messId;
        m_streamChannel = c.channel;
        m_streamInput = c.inputId;
        m_streamIdle.start();
        return;
    }
    auto p = std::make_unique<Pending>();
    p->action = c.action;
    p->channel = c.channel;
    p->inputId = c.inputId;
    QByteArray body = bcpano::controlXml(c.action);
    if (c.action == Action::SetLocation) {
        // A path is needed (-207). A fileSize <= 0 is the file's own size,
        // found before anything is sent (fseek / ftell, < 1 is -207); a given
        // size is trusted and the file is only read step by step.
        if (c.filePath.isEmpty()) {
            fail(QStringLiteral("metadata path is empty"));
            return;
        }
        qint64 size = c.fileSize;
        if (size <= 0) {
            QFile f(c.filePath);
            if (!f.open(QIODevice::ReadOnly) || f.size() < 1 || f.size() > INT_MAX) {
                fail(QStringLiteral("metadata file can't be read"));
                return;
            }
            size = f.size();
        }
        body = bcpano::setLocationXml(c.location, c.filePath, int(size));
        if (body.isEmpty()) {
            fail(QStringLiteral("invalid metadata path"));
            return;
        }
        p->filePath = c.filePath;
        p->fileSize = size;
        p->pieceExt = bcpano::extensionXml(c.channel, c.inputId, true);
        p->piece = bcpano::uploadPieceBytes(int(p->pieceExt.size()));
    }
    p->messId = bc.newMessageId();
    if (!bc.sendMessage(bcpano::kCmdPanoramaStitchControl, c.channel, p->messId, ext, body)) {
        fail(QStringLiteral("send failed"));
        return;
    }
    p->timer.start();
    pending = std::move(p);
}

// A stop / setLocation reply: 200, 300 and 301 go on. setLocation then sends
// the file while the step offset is below fileSize: each step opens the file,
// seeks to the offset and freads 11976 - extLen bytes, so the last piece may
// run past fileSize; a fread under 1 byte fails the request.
void PanoramaLink::onPendingReply(BaichuanControl &bc, quint16 status, std::unique_ptr<Pending> &pending)
{
    const QString action = QLatin1String(bcpano::actionName(pending->action));
    const auto done = [&](bool ok, int st, const QString &why) {
        m_cb.controlDone(pending->channel, pending->inputId, action, ok, st, why);
        pending.reset();
    };
    if (status != 200 && status != 300 && status != 301) {
        done(false, status, QStringLiteral("refused"));
        return;
    }
    if (pending->action != Action::SetLocation || pending->offset >= pending->fileSize) {
        done(true, status, {});
        return;
    }
    QFile f(pending->filePath);
    QByteArray piece;
    if (f.open(QIODevice::ReadOnly) && f.seek(pending->offset))
        piece = f.read(pending->piece);
    if (piece.isEmpty()) {
        done(false, 0, QStringLiteral("metadata file can't be read"));
        return;
    }
    if (!bc.sendMessage(bcpano::kCmdPanoramaStitchControl, pending->channel, pending->messId, pending->pieceExt,
                        piece, false)) {
        done(false, 0, QStringLiteral("send failed"));
        return;
    }
    pending->offset += piece.size();
    pending->timer.restart();
}

void PanoramaLink::deliver()
{
    if (!m_receiver)
        return;
    const int ch = m_streamChannel, in = m_streamInput;
    for (const auto &ev : m_receiver->takeEvents()) {
        switch (ev.kind) {
        case bcpano::Receiver::Event::Started:
            m_cb.controlDone(ch, in, QStringLiteral("start"), true, ev.code, {});
            break;
        case bcpano::Receiver::Event::StartFailed:
            m_cb.controlDone(ch, in, QStringLiteral("start"), false, ev.code, m_receiver->lastError());
            break;
        case bcpano::Receiver::Event::Report:
            m_cb.report(ch, in, ev.report);
            break;
        }
    }
    if (m_receiver->done()) {
        if (!m_receiver->lastError().isEmpty())
            qCWarning(lcProto) << m_params.host << "panorama stitch ch" << ch << m_receiver->lastError();
        endStream();
    }
}

void PanoramaLink::endStream()
{
    m_receiver.reset();
    m_streamMessId = 0;
}

// The stream ends without its last word. Before the device took the start,
// the start session's 120 s run out or the connection dropped: the start
// fails. After it, the state is kept with no timer, so only a dropped
// connection ends it here; we then send a failed finished report so the
// caller isn't left waiting (our rule).
void PanoramaLink::abandonStream(const QString &why)
{
    if (!m_receiver)
        return;
    if (m_receiver->acked())
        m_cb.report(m_streamChannel, m_streamInput,
                    bcpano::reportJson(bcpano::FileNone, -1, -1, bcpano::StatusFailed, true, {}));
    else
        m_cb.controlDone(m_streamChannel, m_streamInput, QStringLiteral("start"), false, 0, why);
    qCWarning(lcProto) << m_params.host << "panorama stitch ch" << m_streamChannel << why;
    endStream();
}

void PanoramaLink::run()
{
    std::unique_ptr<BaichuanControl> bc;
    std::unique_ptr<Pending> pending;
    for (;;) {
        Command command;
        bool have = false;
        {
            std::unique_lock<std::mutex> lk(m_mutex);
            if (!m_receiver && !pending) {
                if (bc) {
                    lk.unlock();
                    bc->close();
                    bc.reset();
                    lk.lock();
                }
                m_cv.wait(lk, [this] { return m_stop || !m_queue.empty(); });
            }
            if (m_stop)
                break;
            if (!pending && !m_queue.empty()) {
                command = std::move(m_queue.front());
                m_queue.pop_front();
                have = true;
            }
        }
        if (have) {
            if (!bc || !bc->isOpen()) {
                bc = std::make_unique<BaichuanControl>(m_params);
                if (!bc->open()) {
                    bc.reset();
                    m_cb.controlDone(command.channel, command.inputId,
                                     QLatin1String(bcpano::actionName(command.action)), false, 0,
                                     QStringLiteral("login failed"));
                    if (m_receiver)
                        abandonStream(QStringLiteral("connection lost"));
                    continue;
                }
            }
            begin(*bc, command, pending);
        }
        if (!bc)
            continue;
        const bool alive = bc->readReplies(
            bcpano::kCmdPanoramaStitchControl, kReadSliceMs,
            [&](quint32 messId, const BaichuanControl::StreamReply &r) {
                if (m_receiver && messId == m_streamMessId) {
                    m_streamIdle.restart();
                    if (r.binary.isEmpty() && r.ext.isEmpty())
                        m_receiver->feedXml(r.status, r.xml);
                    else
                        m_receiver->feedBinary(r.status, r.binary);
                    deliver();
                } else if (pending && messId == pending->messId) {
                    onPendingReply(*bc, r.status, pending);
                }
                // Anything else is a superseded stream's: stale, dropped.
            });
        if (pending && (!alive || pending->timer.elapsed() > bcpano::kControlTimeoutMs)) {
            m_cb.controlDone(pending->channel, pending->inputId, QLatin1String(bcpano::actionName(pending->action)),
                             false, 0, alive ? QStringLiteral("no reply") : QStringLiteral("connection lost"));
            pending.reset();
        }
        if (m_receiver && !alive)
            abandonStream(QStringLiteral("connection lost"));
        else if (m_receiver && !m_receiver->acked() && m_streamIdle.elapsed() > bcpano::kStartTimeoutMs)
            abandonStream(QStringLiteral("no reply"));
        if (!alive)
            bc.reset();
    }
    pending.reset();
    m_receiver.reset();
    if (bc)
        bc->close();
}

} // namespace rl
