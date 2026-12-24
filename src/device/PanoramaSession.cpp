// PTZ panorama sessions.
#include "PanoramaSession.h"

#include "core/Log.h"
#include "media/PanoramaStitcher.h"
#include "protocol/BaichuanPanorama.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>

#include <atomic>
#include <utility>

namespace rl {

// The stitcher side of one session: touched only by its jobs, which run one
// at a time; `cancel` is set from the GUI thread.
struct PanoramaSessions::Backend {
    PanoramaStitcher stitcher;
    std::atomic_bool cancel{ false };
    qint64 generation = 0; // the streaming session the stitcher has begun
    bool begunOk = false;
};

struct PanoramaSessions::FinalizeOutcome {
    bool cancelled = false;
    QString error;
    PanoramaResult result;
};

namespace {
bool isTerminal(PanoramaSessions::State s)
{
    return s == PanoramaSessions::Cancelled || s == PanoramaSessions::Completed
           || s == PanoramaSessions::Failed;
}

const QString kImage = QStringLiteral("image");
const QString kStitchParam = QStringLiteral("stitchParam");

// A ".json" name (any case) holding a JSON object.
bool isSupportedConfig(const QString &path)
{
    if (!QFileInfo(path).fileName().toLower().endsWith(QLatin1String(".json")))
        return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    return err.error == QJsonParseError::NoError && doc.isObject();
}

QVariantMap resultMap(const PanoramaResult &r)
{
    return {
        { QStringLiteral("imagePath"), r.imagePath },
        { QStringLiteral("width"), r.width },
        { QStringLiteral("height"), r.height },
        { QStringLiteral("metadataPath"), r.metadataPath },
        { QStringLiteral("metadataFileSize"), r.metadataFileSize },
        { QStringLiteral("roiWidth"), r.roiWidth },
        { QStringLiteral("roiHeight"), r.roiHeight },
    };
}

// copyFallbackMetadata: the newest device stitchParam when it has bytes,
// else the stitcher's config when it has; copied over the metadata file.
QString copyFallbackMetadata(const QString &latest, const QString &selected, const QString &target)
{
    auto usable = [](const QString &p) {
        const QFileInfo fi(p);
        return !p.isEmpty() && fi.exists() && fi.size() > 0;
    };
    const QString source = usable(latest) ? latest : (usable(selected) ? selected : QString());
    if (source.isEmpty())
        return {};
    QFile::remove(target);
    if (!QFile::copy(source, target)) {
        qCWarning(lcMedia) << "copy fallback metadata failed:" << source << "->" << target;
        return {};
    }
    return target;
}
} // namespace

const char *panoramaStateName(PanoramaSessions::State state)
{
    switch (state) {
    case PanoramaSessions::WaitingDeviceReport: return "WAITING_DEVICE_REPORT";
    case PanoramaSessions::ReceivingDeviceReport: return "RECEIVING_DEVICE_REPORT";
    case PanoramaSessions::DeviceReportCompleted: return "DEVICE_REPORT_COMPLETED";
    case PanoramaSessions::Cancelled: return "CANCELLED";
    case PanoramaSessions::Completed: return "COMPLETED";
    case PanoramaSessions::Failed: return "FAILED";
    }
    return "?";
}

int PanoramaSessions::Progress::percent() const
{
    if (expected <= 0)
        return 0;
    return qBound(0, int(float(submitted) * 100.0f / float(expected)), 99);
}

PanoramaSessions::PanoramaSessions(PanoramaStore store, QObject *parent, Executor executor)
    : QObject(parent), m_store(std::move(store)), m_executor(std::move(executor))
{
    m_pool.setMaxThreadCount(1);
}

PanoramaSessions::~PanoramaSessions()
{
    for (const Session &s : std::as_const(m_sessions))
        s.backend->cancel = true;
    m_pool.waitForDone();
}

QString PanoramaSessions::keyString(const PanoramaKey &key)
{
    return key.device + QLatin1Char('\n') + QString::number(key.channel) + QLatin1Char('\n')
           + QString::number(key.subChannel);
}

PanoramaSessions::Session *PanoramaSessions::find(const PanoramaKey &key)
{
    auto it = m_sessions.find(keyString(key));
    return it == m_sessions.end() ? nullptr : &it.value();
}

const PanoramaSessions::Session *PanoramaSessions::find(const PanoramaKey &key) const
{
    auto it = m_sessions.constFind(keyString(key));
    return it == m_sessions.constEnd() ? nullptr : &it.value();
}

void PanoramaSessions::run(std::function<void()> job)
{
    if (m_executor)
        m_executor(std::move(job));
    else
        m_pool.start(std::move(job));
}

void PanoramaSessions::emitEvent(const PanoramaKey &key, const QString &type, const QVariantMap &data)
{
    emit sessionEvent(key.device, key.channel, key.subChannel, type, data);
}

void PanoramaSessions::setState(Session &s, State state, const char *reason)
{
    // Nothing leaves a terminal state.
    if (s.state == state)
        return;
    if (isTerminal(s.state)) {
        qCDebug(lcMedia) << "ignore panorama session state change from terminal state, key="
                         << s.key.toString() << "old=" << panoramaStateName(s.state)
                         << "new=" << panoramaStateName(state) << "reason=" << reason;
        return;
    }
    qCInfo(lcMedia) << "panorama session state changed, key=" << s.key.toString()
                    << "old=" << panoramaStateName(s.state) << "new=" << panoramaStateName(state)
                    << "reason=" << reason;
    s.state = state;
}

PanoramaSessions::Token PanoramaSessions::startLocal(const PanoramaKey &key)
{
    const QString ks = keyString(key);
    // One panorama per device: another lens / channel's session ends.
    const QString other = m_activeDevice.value(key.device);
    if (!other.isEmpty() && other != ks) {
        const auto it = m_sessions.constFind(other);
        if (it != m_sessions.constEnd())
            destroy(it->key);
    }
    if (find(key))
        destroy(key);
    const qint64 token = ++m_lastToken;
    const QString dir = m_store.prepareProcessSessionDir(key, token);
    if (dir.isEmpty())
        return {};
    Session s;
    s.key = key;
    s.token = token;
    s.processDir = dir;
    s.backend = std::make_shared<Backend>();
    m_sessions.insert(ks, std::move(s));
    m_activeDevice.insert(key.device, ks);
    qCInfo(lcMedia) << "start local panorama session, key=" << key.toString() << "token=" << token
                    << "processDir=" << dir;
    emitEvent(key, QStringLiteral("started"));
    return { token, dir };
}

void PanoramaSessions::stopLocal(const PanoramaKey &key)
{
    qCInfo(lcMedia) << "stop local panorama session, key=" << key.toString();
    destroy(key);
    emitEvent(key, QStringLiteral("stopped"));
}

bool PanoramaSessions::stopLocalIfCurrent(const PanoramaKey &key, qint64 token)
{
    const Session *s = find(key);
    if (!s || s->token != token) {
        qCInfo(lcMedia) << "skip stop stale local panorama session, key=" << key.toString()
                        << "token=" << token;
        return false;
    }
    destroy(key);
    emitEvent(key, QStringLiteral("stopped"));
    return true;
}

bool PanoramaSessions::startAnswered(const PanoramaKey &key, qint64 token, bool ok, const QString &error)
{
    if (ok) {
        if (!isCurrent(key, token))
            qCInfo(lcMedia) << "start: ignore stale device command success, key=" << key.toString()
                            << ", token=" << token;
        return true;
    }
    if (!stopLocalIfCurrent(key, token)) {
        qCInfo(lcMedia) << "start: ignore stale device command failure, key=" << key.toString()
                        << ", token=" << token << ", message=" << error;
        return true;
    }
    qCWarning(lcMedia) << "start: device command failed, stop local session, key=" << key.toString()
                       << ", token=" << token << ", message=" << error;
    return false;
}

void PanoramaSessions::clearDevice(const QString &device)
{
    clearMatching([&](const PanoramaKey &k) { return k.device == device; });
}

void PanoramaSessions::clearChannel(const QString &device, int channel)
{
    clearMatching([&](const PanoramaKey &k) { return k.device == device && k.channel == channel; });
}

void PanoramaSessions::clearMatching(const std::function<bool(const PanoramaKey &)> &match)
{
    // Each session is cancelled and destroyed; "Generation failed" is shown
    // for each and Stopped is emitted.
    QList<PanoramaKey> keys;
    for (const Session &s : std::as_const(m_sessions))
        if (match(s.key))
            keys << s.key;
    for (const PanoramaKey &k : std::as_const(keys)) {
        destroy(k);
        emitEvent(k, QStringLiteral("stopped"), { { QStringLiteral("cleared"), true } });
    }
}

void PanoramaSessions::destroy(const PanoramaKey &key)
{
    const QString ks = keyString(key);
    auto it = m_sessions.find(ks);
    if (it == m_sessions.end())
        return;
    Session s = it.value();
    m_sessions.erase(it);
    setState(s, Cancelled, "destroy session");
    if (m_activeDevice.value(key.device) == ks)
        m_activeDevice.remove(key.device);
    qCDebug(lcMedia) << "destroy panorama session, key=" << key.toString()
                     << "hasStreaming=" << s.streaming.has_value() << "pending=" << s.pending.size();
    // The stitcher stops at its next check; the work folder goes after any
    // job still running for this session (the jobs run in order).
    s.backend->cancel = true;
    run([backend = s.backend, store = m_store, key, dir = s.processDir] {
        backend->stitcher.reset();
        if (!store.deleteProcessSessionDir(key, dir))
            qCWarning(lcMedia) << "delete panorama process directory failed, key=" << key.toString();
    });
}

void PanoramaSessions::fail(const PanoramaKey &key, const QString &message)
{
    Session *s = find(key);
    if (!s)
        return;
    qCWarning(lcMedia) << "panorama session failed, key=" << key.toString() << "message=" << message;
    setState(*s, Failed, "failed");
    destroy(key);
    emitEvent(key, QStringLiteral("failed"), { { QStringLiteral("message"), message } });
}

bool PanoramaSessions::isLocalSession(const PanoramaKey &key) const
{
    const Session *s = find(key);
    return s && m_activeDevice.value(key.device) == keyString(key) && s->state != Cancelled;
}

bool PanoramaSessions::isCurrent(const PanoramaKey &key, qint64 token) const
{
    const Session *s = find(key);
    return s && s->token == token && m_activeDevice.value(key.device) == keyString(key)
           && s->state != Cancelled;
}

bool PanoramaSessions::hasCompletedDeviceReport(const PanoramaKey &key) const
{
    const Session *s = find(key);
    return s && (s->state == DeviceReportCompleted || s->state == Completed);
}

std::optional<PanoramaSessions::State> PanoramaSessions::state(const PanoramaKey &key) const
{
    const Session *s = find(key);
    return s ? std::optional<State>(s->state) : std::nullopt;
}

std::optional<PanoramaSessions::Progress> PanoramaSessions::progress(const PanoramaKey &key) const
{
    const Session *s = find(key);
    if (!s || s->state == Cancelled)
        return std::nullopt;
    return s->progress;
}

void PanoramaSessions::updateProgress(Session &s, int submitted, int expected)
{
    s.progress = { qMax(0, submitted), qMax(0, expected) };
    emitEvent(s.key, QStringLiteral("progress"),
              { { QStringLiteral("submitted"), s.progress.submitted },
                { QStringLiteral("expected"), s.progress.expected },
                { QStringLiteral("percent"), s.progress.percent() } });
}

void PanoramaSessions::consumeReport(const PanoramaKey &key, const QVariantMap &report)
{
    Session *s = find(key);
    const QString type = report.value(QStringLiteral("fileType")).toString();
    if (!s) {
        qCDebug(lcMedia) << "ignore panorama report without active session, key=" << key.toString();
        return;
    }
    if (s->state == Cancelled)
        return;
    // A failed report ends the session.
    if (report.value(QStringLiteral("status")).toString() == QLatin1String("failed")) {
        fail(key, QStringLiteral("device panorama stitch failed"));
        return;
    }
    const QString path = report.value(QStringLiteral("savedFilePath")).toString();
    if (type == kStitchParam || type == kImage) {
        // A blank path or one outside the work folder.
        if (bcpano::kotlinIsBlank(path) || !m_store.isProcessFile(key, s->processDir, path)) {
            fail(key, QStringLiteral("panorama report file is outside process directory"));
            return;
        }
    }
    if (s->state == WaitingDeviceReport)
        setState(*s, ReceivingDeviceReport, "first device file report received");
    if (type == kStitchParam)
        consumeStitchParam(*s, report);
    else if (type == kImage)
        consumeImage(*s, report);
    else if (!report.value(QStringLiteral("finished")).toBool())
        qCDebug(lcMedia) << "ignore unsupported panorama report:" << report;

    s = find(key); // the report may have ended it
    if (!s || isTerminal(s->state))
        return;
    if (report.value(QStringLiteral("finished")).toBool()) {
        s->deviceFinished = true;
        qCInfo(lcMedia) << "device panorama report finished, key=" << key.toString()
                        << "status=" << report.value(QStringLiteral("status")).toString();
    }
    finalizeIfReady(*s, "report consumed");
}

void PanoramaSessions::consumeStitchParam(Session &s, const QVariantMap &report)
{
    const QString path = report.value(QStringLiteral("savedFilePath")).toString();
    s.latestStitchParam = path;
    // consumeStitchParamLocked (PSM l.2559-2566): a blank path or a file
    // that is not there ends the session.
    if (bcpano::kotlinIsBlank(path) || !QFileInfo::exists(path)) {
        fail(s.key, QStringLiteral("stitchParam file is missing"));
        return;
    }
    // An unsupported config is only logged and used anyway.
    if (!isSupportedConfig(path))
        qCWarning(lcMedia) << "consumeStitchParamLocked: stitchParam is not supported by local streaming stitcher.";
    s.selectedConfig = path;
    // The pending list is cleared, then the pictures that came first are
    // consumed in order.
    s.replay += std::exchange(s.pending, {});
    if (!s.replayWaiting)
        replayNext(s.key);
}

void PanoramaSessions::replayNext(const PanoramaKey &key)
{
    for (;;) {
        Session *s = find(key);
        if (!s || isTerminal(s->state) || s->replay.isEmpty())
            return;
        if (s->streaming && s->streaming->finalizeStarted) {
            qCDebug(lcMedia) << "replay pending images reached finalize, key=" << key.toString()
                             << "dropped=" << s->replay.size();
            s->replay.clear();
            return;
        }
        const QVariantMap r = s->replay.takeFirst();
        if (consumeImage(*s, r, true)) {
            if (Session *cur = find(key))
                cur->replayWaiting = true;
            return; // onSubmitted continues
        }
    }
}

bool PanoramaSessions::consumeImage(Session &s, const QVariantMap &report, bool fromReplay)
{
    // Ours queue behind it.
    if (!fromReplay && (s.replayWaiting || !s.replay.isEmpty())) {
        s.replay << report;
        return false;
    }
    const QString path = report.value(QStringLiteral("savedFilePath")).toString();
    const int seqNo = report.value(QStringLiteral("seqNo"), -1).toInt();
    if (s.selectedConfig.isEmpty()) {
        // Once per (seqNo, path); progress 0 / 0.
        bool known = false;
        for (const QVariantMap &p : std::as_const(s.pending))
            known = known
                    || (p.value(QStringLiteral("seqNo"), -1).toInt() == seqNo
                        && p.value(QStringLiteral("savedFilePath")).toString() == path);
        if (!known)
            s.pending << report;
        updateProgress(s, 0, 0);
        return false;
    }
    if (bcpano::kotlinIsBlank(path) || !QFileInfo::exists(path)) {
        fail(s.key, QStringLiteral("image file is missing"));
        return false;
    }
    ensureStreaming(s);
    Streaming &st = *s.streaming;
    int sequence = seqNo;
    if (sequence <= 0) {
        int top = 0;
        for (int q : std::as_const(st.sequences))
            top = qMax(top, q);
        sequence = top + 1;
    }
    if (st.sequences.contains(sequence)) {
        qCDebug(lcMedia) << "skip duplicated panorama image, key=" << s.key.toString() << "seq=" << sequence;
        return false;
    }
    st.sequences.insert(sequence);
    QPointer<PanoramaSessions> self(this);
    run([self, backend = s.backend, key = s.key, token = s.token, gen = st.generation, sequence, path] {
        if (backend->cancel)
            return;
        // A replaced streaming session (or a failed begin) skips the
        // picture; the answer still comes back so a replay goes on.
        const bool skipped = backend->generation != gen || !backend->begunOk;
        const bool ok = !skipped && backend->stitcher.submitImage(path, sequence);
        const int submitted = backend->stitcher.submitted();
        const QString error = backend->stitcher.lastError();
        QMetaObject::invokeMethod(self, [=] {
            if (self)
                self->onSubmitted(key, token, gen, sequence, path, ok, submitted, error, skipped);
        }, Qt::QueuedConnection);
    });
    return true;
}

void PanoramaSessions::ensureStreaming(Session &s)
{
    if (s.streaming && s.streaming->configFile == s.selectedConfig)
        return;
    if (s.streaming)
        qCDebug(lcMedia) << "replace panorama streaming session, key=" << s.key.toString()
                         << "oldConfig=" << s.streaming->configFile << "newConfig=" << s.selectedConfig;
    Streaming st;
    st.generation = ++m_lastGeneration;
    st.configFile = s.selectedConfig;
    // panorama_stream_<yyyyMMdd_HHmmss>.jpg in the work folder.
    st.outputFile = s.processDir + QStringLiteral("/panorama_stream_")
                    + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))
                    + QStringLiteral(".jpg");
    s.streaming = st;
    QPointer<PanoramaSessions> self(this);
    run([self, backend = s.backend, key = s.key, token = s.token, gen = st.generation,
         config = st.configFile] {
        if (backend->cancel)
            return;
        backend->stitcher.reset();
        backend->generation = gen;
        backend->begunOk = backend->stitcher.begin(config);
        const bool ok = backend->begunOk;
        // The expected count: the larger of the stitcher's and the config's
        // "images" array size.
        const int expected = qMax(ok ? backend->stitcher.expected() : 0,
                                  qMax(bcpano::expectedImageCount(config), 0));
        const QString error = backend->stitcher.lastError();
        QMetaObject::invokeMethod(self, [=] {
            if (self)
                self->onBegun(key, token, gen, ok, expected, error);
        }, Qt::QueuedConnection);
    });
}

void PanoramaSessions::onBegun(const PanoramaKey &key, qint64 token, qint64 generation, bool ok,
                               int expected, const QString &error)
{
    Session *s = find(key);
    if (!s || s->token != token || isTerminal(s->state) || !s->streaming
        || s->streaming->generation != generation)
        return;
    if (!ok) {
        // The text carries the error code; ours has the reason.
        fail(key, QStringLiteral("begin streaming failed: ") + error);
        return;
    }
    s->streaming->begun = true;
    s->streaming->expected = expected;
    qCDebug(lcMedia) << "create panorama streaming session, key=" << key.toString()
                     << "expected=" << expected << "output=" << s->streaming->outputFile;
}

void PanoramaSessions::onSubmitted(const PanoramaKey &key, qint64 token, qint64 generation, int sequence,
                                   const QString &path, bool ok, int stitcherSubmitted,
                                   const QString &error, bool skipped)
{
    Session *s = find(key);
    if (!s || s->token != token || isTerminal(s->state))
        return;
    s->replayWaiting = false;
    if (skipped || !s->streaming || s->streaming->generation != generation) {
        replayNext(key);
        return;
    }
    Streaming &st = *s->streaming;
    if (!ok) {
        st.sequences.remove(sequence);
        st.paths.remove(sequence);
        fail(key, QStringLiteral("submit image failed: ") + error);
        return;
    }
    st.paths.insert(sequence, path);
    st.stitcherSubmitted = stitcherSubmitted;
    const int submitted = qMax(stitcherSubmitted, int(st.paths.size()));
    qCDebug(lcMedia) << "submit panorama image success, key=" << key.toString() << "seq=" << sequence
                     << "submitted=" << submitted << "expected=" << st.expected;
    updateProgress(*s, submitted, st.expected);
    finalizeIfReady(*s, "image submitted");
    replayNext(key);
}

void PanoramaSessions::finalizeIfReady(Session &s, const char *reason)
{
    if (!s.streaming || s.streaming->finalizeStarted)
        return;
    Streaming &st = *s.streaming;
    const int submitted = qMax(st.stitcherSubmitted, int(st.paths.size()));
    if (!s.deviceFinished || st.expected < 1 || st.expected > submitted) {
        qCDebug(lcMedia) << "wait panorama finalize, key=" << s.key.toString() << "reason=" << reason
                         << "deviceFinished=" << s.deviceFinished << "submitted=" << submitted
                         << "expected=" << st.expected;
        return;
    }
    st.finalizeStarted = true;
    setState(s, DeviceReportCompleted, "device finished and all expected images submitted");
    qCInfo(lcMedia) << "panorama finalize ready, key=" << s.key.toString() << "submitted=" << submitted;

    // The metadata first, then the picture, then the result store.
    const QFileInfo out(st.outputFile);
    const QString metaPath = out.absolutePath() + QLatin1Char('/') + out.completeBaseName()
                             + QStringLiteral(".metadata.json");
    QPointer<PanoramaSessions> self(this);
    run([self, backend = s.backend, store = m_store, key = s.key, token = s.token,
         processDir = s.processDir, output = st.outputFile, metaPath, hasImages = !st.paths.isEmpty(),
         latest = s.latestStitchParam, selected = s.selectedConfig] {
        FinalizeOutcome o;
        auto post = [&] {
            QMetaObject::invokeMethod(self, [self, key, token, o] {
                if (self)
                    self->onFinalized(key, token, o);
            }, Qt::QueuedConnection);
        };
        if (backend->cancel) {
            o.cancelled = true;
            post();
            return;
        }
        QString metadataFile;
        int roiW = 0, roiH = 0;
        if (hasImages) {
            if (const auto meta = backend->stitcher.metadata()) {
                // Valid metadata: the compact form (toUploadJson), and its
                // default_roi for the tap box.
                QSaveFile f(metaPath);
                if (!f.open(QIODevice::WriteOnly) || f.write(meta->toUploadJson()) < 0 || !f.commit()) {
                    o.error = QStringLiteral("persist panorama metadata failed");
                    post();
                    return;
                }
                metadataFile = metaPath;
                roiW = meta->roiWidth;
                roiH = meta->roiHeight;
            } else {
                qCWarning(lcMedia) << "persist panorama metadata fallback, key=" << key.toString();
                metadataFile = copyFallbackMetadata(latest, selected, metaPath);
            }
        }
        if (backend->cancel) {
            o.cancelled = true;
            post();
            return;
        }
        const PanoramaStitcher::Result r = backend->stitcher.finalize(output, &backend->cancel);
        if (backend->cancel) {
            o.cancelled = true;
        } else if (!r.success) {
            o.error = r.error.trimmed().isEmpty() ? QStringLiteral("finalize streaming failed") : r.error;
        } else {
            PanoramaResult staged;
            staged.imagePath = output;
            staged.width = r.width;
            staged.height = r.height;
            staged.metadataPath = metadataFile;
            staged.metadataFileSize = metadataFile.isEmpty() ? 0 : int(QFileInfo(metadataFile).size());
            staged.roiWidth = roiW;
            staged.roiHeight = roiH;
            QString error;
            if (const auto committed = store.commit(key, processDir, staged, &error))
                o.result = *committed;
            else
                o.error = error.trimmed().isEmpty() ? QStringLiteral("persist panorama result failed") : error;
        }
        post();
    });
}

void PanoramaSessions::onFinalized(const PanoramaKey &key, qint64 token, const FinalizeOutcome &o)
{
    Session *s = find(key);
    if (!s || s->token != token || s->state == Cancelled || o.cancelled) {
        qCInfo(lcMedia) << "ignore panorama finalize result after session cancelled, key=" << key.toString();
        return;
    }
    if (!o.error.isEmpty()) {
        fail(key, o.error);
        return;
    }
    setState(*s, Completed, "local panorama result persisted");
    qCInfo(lcMedia) << "finalize panorama streaming success, key=" << key.toString()
                    << "image=" << o.result.imagePath << "size=" << o.result.width << "x" << o.result.height;
    destroy(key);
    emitEvent(key, QStringLiteral("completed"), resultMap(o.result));
}

} // namespace rl
