#include "BaichuanClient.h"

#include "core/Log.h"
#include "protocol/BcLoginGuard.h"
#include "protocol/BcLoginStatus.h"
#include "media/StreamRetry.h"
#include "protocol/BaichuanFeatures.h"
#include "protocol/BcCrypto.h"
#include "protocol/BcFrame.h"
#include "media/AiTlv.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QTcpSocket>
#include <QThread>
#include <QtEndian>

extern "C" {
#include <libavutil/error.h>
}

namespace rl {

namespace {

constexpr quint32 kMagic = 0x0ABCDEF0;
constexpr quint32 kMagicRev = 0x0FEDCBA0;
constexpr int kMaxRing = 8 * 1024 * 1024; // backpressure cap for the decoded buffer

void putLE32(QByteArray &b, quint32 v)
{
    char t[4];
    qToLittleEndian(v, t);
    b.append(t, 4);
}
void putLE16(QByteArray &b, quint16 v)
{
    char t[2];
    qToLittleEndian(v, t);
    b.append(t, 2);
}
quint32 getLE32(const char *p)
{
    return qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(p));
}
quint16 getLE16(const char *p)
{
    return qFromLittleEndian<quint16>(reinterpret_cast<const uchar *>(p));
}

struct Msg {
    quint32 id = 0;
    quint8 channel = 0;
    quint16 msgNum = 0;
    quint16 code = 0;
    quint16 cls = 0;
    quint32 payloadOffset = 0;
    QByteArray body;
};

// Serialize one BC message. `cls` selects legacy(0x6514, 20-byte) vs modern.
QByteArray frame(quint32 id, quint8 ch, quint8 streamType, quint16 msgNum, quint16 code,
                 quint16 cls, const QByteArray &body)
{
    const bool hasPayloadOffset = (cls == 0x6414 || cls == 0x0000);
    QByteArray m;
    putLE32(m, kMagic);
    putLE32(m, id);
    putLE32(m, static_cast<quint32>(body.size()));
    m.append(static_cast<char>(ch));
    m.append(static_cast<char>(streamType));
    putLE16(m, msgNum);
    putLE16(m, code);
    putLE16(m, cls);
    if (hasPayloadOffset)
        putLE32(m, 0); // no Extension on anything we send
    m.append(body);
    return m;
}

QByteArray frameExt(quint32 id, quint8 ch, quint8 streamType, quint16 msgNum,
                    const QByteArray &sealedExt, const QByteArray &sealedBody)
{
    QByteArray m;
    putLE32(m, kMagic);
    putLE32(m, id);
    putLE32(m, static_cast<quint32>(sealedExt.size() + sealedBody.size()));
    m.append(static_cast<char>(ch));
    m.append(static_cast<char>(streamType));
    putLE16(m, msgNum);
    putLE16(m, 0);
    putLE16(m, 0x6414);
    putLE32(m, static_cast<quint32>(sealedExt.size()));
    m.append(sealedExt);
    m.append(sealedBody);
    return m;
}

// Pull one complete message from `buf` (consuming it). False if incomplete.
bool parseMessage(QByteArray &buf, Msg &m)
{
    // Bytes that cannot start a frame (a corrupt or misaligned stream) are
    // skipped up to the next magic, and a header with an impossible body
    // length is dropped, instead of stalling or spinning the reader.
    for (;;) {
        if (bc::checkFrameStart(buf) == bc::FrameStart::Invalid) {
            const qsizetype dropped = bc::resyncFrame(buf, 1);
            qCWarning(lcProto) << "Baichuan: skipped" << dropped << "bytes that are not a message";
        }
        if (buf.size() < 20)
            return false;
        if (getLE32(buf.constData() + 8) <= bc::kMaxFrameBody)
            break;
        qCWarning(lcProto) << "Baichuan: dropped a header with body length"
                           << getLE32(buf.constData() + 8);
        bc::resyncFrame(buf, 1);
    }
    const quint32 magic = getLE32(buf.constData());
    if (magic != kMagic && magic != kMagicRev)
        return false; // caller resyncs
    const quint32 bodyLen = getLE32(buf.constData() + 8);
    const quint16 cls = getLE16(buf.constData() + 18);
    const quint32 id = getLE32(buf.constData() + 4);
    // Playback by time V2 (381/383): after the first reply the RLN8-410
    // fills bytes 16-19 with a running value instead of a status and class,
    // and every message still carries the payload offset (seen on hardware).
    const bool hasPayloadOffset = (cls == 0x6414 || cls == 0x0000 || id == 381 || id == 383);
    const int headerLen = hasPayloadOffset ? 24 : 20;
    if (buf.size() < headerLen + qsizetype(bodyLen))
        return false;
    m.id = id;
    m.channel = static_cast<quint8>(buf[12]);
    m.msgNum = getLE16(buf.constData() + 14);
    m.code = getLE16(buf.constData() + 16);
    m.cls = cls;
    m.payloadOffset = hasPayloadOffset ? getLE32(buf.constData() + 20) : 0;
    m.body = buf.mid(headerLen, qsizetype(bodyLen));
    buf.remove(0, headerLen + qsizetype(bodyLen));
    return true;
}

QByteArray timeXml(const QString &tag, const QDateTime &dt)
{
    const QDate d = dt.date();
    const QTime t = dt.time();
    return QStringLiteral("<%1><year>%2</year><month>%3</month><day>%4</day>"
                          "<hour>%5</hour><minute>%6</minute><second>%7</second></%1>")
        .arg(tag)
        .arg(d.year())
        .arg(d.month())
        .arg(d.day())
        .arg(t.hour())
        .arg(t.minute())
        .arg(t.second())
        .toUtf8();
}

} // namespace

BaichuanClient::BaichuanClient(Params params) : m_p(std::move(params)) {}

BaichuanClient::~BaichuanClient()
{
    stop();
    // Join (not detach): the worker touches our members, so it must finish before
    // they are destroyed. It never holds a reference to us, so this can't
    // self-deadlock, and every network wait is short + abort-checked, so the join
    // is bounded (sub-second). The last owning reference is dropped by the
    // StreamPlayer decode worker, so this runs off the GUI thread in practice.
    if (m_thread.joinable())
        m_thread.join();
}

void BaichuanClient::start()
{
    if (m_started)
        return;
    m_started = true;
    m_thread = std::thread([this] { run(); });
}

void BaichuanClient::stop()
{
    m_abort.store(true);
    QMutexLocker lock(&m_mutex);
    m_finished = true;
    m_cond.wakeAll();
}

bool BaichuanClient::finished()
{
    QMutexLocker lock(&m_mutex);
    return m_finished;
}

QString BaichuanClient::ffmpegFormat()
{
    QMutexLocker lock(&m_mutex);
    return m_format;
}

int BaichuanClient::read(unsigned char *buf, int size)
{
    QMutexLocker lock(&m_mutex);
    while (m_ring.isEmpty() && !m_finished && !m_abort.load())
        m_cond.wait(&m_mutex);
    if (m_abort.load() && m_ring.isEmpty())
        return AVERROR_EOF;
    if (m_ring.isEmpty())
        return !m_finished ? 0 : m_loginRejected.load() ? m_loginRejected.load() : AVERROR_EOF;
    const int n = qMin(size, static_cast<int>(m_ring.size()));
    memcpy(buf, m_ring.constData(), n);
    m_ring.remove(0, n);
    m_cond.wakeAll(); // unblock the producer if it was backpressured
    return n;
}

int BaichuanClient::readSecond(unsigned char *buf, int size)
{
    QMutexLocker lock(&m_mutex);
    while (m_ring2.isEmpty() && !m_finished && !m_abort.load() && !m_secondDetached)
        m_cond.wait(&m_mutex);
    if (m_ring2.isEmpty() && m_finished && m_loginRejected.load() && !m_abort.load() && !m_secondDetached)
        return m_loginRejected.load();
    if (m_ring2.isEmpty())
        return (m_finished || m_abort.load() || m_secondDetached) ? AVERROR_EOF : 0;
    const int n = qMin(size, static_cast<int>(m_ring2.size()));
    memcpy(buf, m_ring2.constData(), n);
    m_ring2.remove(0, n);
    m_cond.wakeAll();
    return n;
}

void BaichuanClient::detachSecond()
{
    QMutexLocker lock(&m_mutex);
    m_secondDetached = true;
    m_ring2.clear();
    m_cond.wakeAll();
}

void BaichuanClient::pushSecond(const QByteArray &bytes)
{
    QMutexLocker lock(&m_mutex);
    // Both lenses arrive interleaved on one socket: holding the producer while
    // the second reader catches up keeps the two cells together.
    while (m_ring2.size() > kMaxRing && !m_abort.load() && !m_secondDetached)
        m_cond.wait(&m_mutex);
    if (m_abort.load() || m_secondDetached)
        return;
    m_ring2.append(bytes);
    m_cond.wakeAll();
}

void BaichuanClient::pushAnnexB(const QByteArray &bytes)
{
    QMutexLocker lock(&m_mutex);
    // Backpressure: block the producer if the reader falls far behind.
    while (m_ring.size() > kMaxRing && !m_abort.load())
        m_cond.wait(&m_mutex);
    if (m_abort.load())
        return;
    m_ring.append(bytes);
    m_cond.wakeAll();
}

void BaichuanClient::run()
{
    QTcpSocket sock;
    QByteArray aesKey;
    if (connectAndLogin(sock, aesKey) && !m_abort.load()) {
        if (startStream(sock, aesKey))
            pumpMedia(sock, aesKey, /*streamMsgNum=*/20);
        if (m_p.replayV2 && sock.state() == QAbstractSocket::ConnectedState)
            sendReplayV2Close(sock, aesKey);
        else if (m_p.sdRecord && sock.state() == QAbstractSocket::ConnectedState)
            sendSdClose(sock, aesKey);
    }
    QMutexLocker lock(&m_mutex);
    m_finished = true;
    m_cond.wakeAll();
}

namespace {
// What read() returns for a login that ended logins to the host
// (bc::LoginGuard); 0 = a plain end of stream, retried by the owner.
int loginEndedError(bc::LoginRefusal why)
{
    switch (why) {
    case bc::LoginRefusal::Password: return AVERROR_HTTP_UNAUTHORIZED;
    case bc::LoginRefusal::Locked: return streamretry::kLoginLocked;
    case bc::LoginRefusal::Denied: return streamretry::kLoginDenied;
    case bc::LoginRefusal::Other: return streamretry::kLoginRefused;
    case bc::LoginRefusal::None: break;
    }
    return 0;
}
} // namespace

bool BaichuanClient::connectAndLogin(QTcpSocket &sock, QByteArray &aesKey)
{
    // One login to the account at a time (bc::LoginGuard): wait for the one
    // in flight, and don't log in at all once logins are blocked.
    bc::LoginTurn turn(m_p.host, m_p.username, m_p.password, m_abort);
    if (!turn.mayLogIn()) {
        if (turn.why() != bc::LoginRefusal::None) {
            m_loginRejected.store(loginEndedError(turn.why()));
            qCInfo(lcProto) << m_p.host << "Baichuan stream: not logging in, the device refused"
                            << "this login already";
        }
        return false;
    }

    sock.connectToHost(m_p.host, static_cast<quint16>(m_p.port));
    if (!sock.waitForConnected(5000))
        return false;

    QByteArray netBuf;
    auto recvMatch = [&](quint16 wantMsgNum, Msg &out) -> bool {
        // Short per-wait timeout so abort (destruction) is honored within ~0.3s;
        // the loop count still allows several seconds total for a slow login.
        for (int i = 0; i < 40 && !m_abort.load(); ++i) {
            while (parseMessage(netBuf, out))
                if (out.msgNum == wantMsgNum)
                    return true;
            if (!sock.waitForReadyRead(300))
                continue;
            netBuf.append(sock.readAll());
        }
        return false;
    };

    // Step 1: legacy-upgrade requesting AES. Most firmware agrees; older firmware
    // answers with BCEncrypt instead, and the session then uses that (m_cipher).
    // The login handshake is connection-level, ALWAYS channel 0 — the NVR rejects
    // a login framed with a camera channel. The camera is selected later by the
    // stream request (header channel byte + <channelId> in its XML).
    sock.write(frame(1, 0, 0, 1, 0xDC12, 0x6514, QByteArray()));
    sock.flush();
    Msg nonceMsg;
    if (!recvMatch(1, nonceMsg))
        return false;
    const QByteArray nonceXml = bc::xorCrypt(nonceMsg.body, nonceMsg.channel);
    const int a = nonceXml.indexOf("<nonce>");
    const int z = nonceXml.indexOf("</nonce>");
    if (a < 0 || z < 0)
        return false;
    const QString nonce = QString::fromUtf8(nonceXml.mid(a + 7, z - a - 7));
    aesKey = bc::aesKey(nonce, m_p.password);
    m_cipher = bc::cipherFromNonceStatus(nonceMsg.code);

    // Step 2: modern login.
    const QByteArray user = bc::modernHash(m_p.username, nonce);
    const QByteArray pass = bc::modernHash(m_p.password, nonce);
    QByteArray login = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<LoginUser version=\"1.1\">\n"
                       "<userName>" + user + "</userName>\n<password>" + pass +
                       "</password>\n<userVer>1</userVer>\n</LoginUser>\n"
                       "<LoginNet version=\"1.1\"><type>LAN</type><udpPort>0</udpPort></LoginNet>\n</body>\n";
    sock.write(frame(1, 0, 0, 1, 0, 0x6414, bc::xorCrypt(login, 0)));
    sock.flush();
    Msg loginReply;
    if (!recvMatch(1, loginReply))
        return false;
    // Carry any leftover bytes into the media pump.
    m_loginTail = netBuf;
    if (loginReply.code != 200) {
        // A wrong password, a locked account or 406 (bc::loginRefusal) is
        // final: the reader is told (read() returns it), so the player stops
        // instead of logging in again. Other refusals end the stream as
        // before and are retried, until the account has seen too many.
        // An answer the guard ignores (from before a validated login, or
        // for an old password) is a plain end: it says nothing now.
        const bc::LoginRefusal refusal = bc::loginRefusal(loginReply.code);
        qCWarning(lcProto) << m_p.host << "Baichuan stream: login"
                           << (refusal == bc::LoginRefusal::Locked ? "refused, account locked"
                               : refusal == bc::LoginRefusal::Password ? "rejected"
                               : refusal == bc::LoginRefusal::Denied   ? "denied"
                                                                        : "refused")
                           << "for user" << m_p.username << "(status" << loginReply.code << ")";
        const bool counted = turn.answer(refusal);
        turn.finish();
        if (counted && refusal != bc::LoginRefusal::Other)
            m_loginRejected.store(loginEndedError(refusal));
        else if (counted && turn.guard().blocked() == bc::LoginRefusal::Other)
            m_loginRejected.store(streamretry::kLoginRefused);
        return false;
    }
    turn.answer(bc::LoginRefusal::None);
    return true;
}

bool BaichuanClient::startStream(QTcpSocket &sock, const QByteArray &aesKey)
{
    const quint8 streamByte = m_p.mainStream ? 0 : 1;
    const QString streamName = m_p.mainStream ? QStringLiteral("mainStream")
                                              : QStringLiteral("subStream");
    QByteArray netBuf = m_loginTail;

    if (m_p.startEpoch <= 0) {
        // Main and sub keep the form verified on the NVRs. The session seed
        // puts the same channel/stream pair in the header.
        static const char *const kStreamNames[] = {"mainStream", "subStream", "mobileStream", "",
                                                   "externStream", "", "featureTrack"};
        const int st = m_p.streamType;
        const bool other = st >= 2 && st <= 6 && *kStreamNames[st];
        const quint8 headerStream = other ? quint8(st) : streamByte;
        const QByteArray handle = other ? QByteArray::number(m_p.channel | (st << 8))
                                        : QByteArray::number(m_p.mainStream ? 0 : 256);
        const QByteArray name = other ? QByteArray(kStreamNames[st]) : streamName.toUtf8();
        const QByteArray policy = other ? QByteArrayLiteral("<policy>newestIFrame</policy>\n") : QByteArray();
        QByteArray preview =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body><Preview version=\"1.1\">\n"
            "<channelId>" + QByteArray::number(m_p.channel) + "</channelId>\n<handle>" +
            handle + "</handle>\n<streamType>" + name + "</streamType>\n" + policy +
            "</Preview></body>\n";
        sock.write(frame(3, m_p.channel, headerStream, 20, 0, 0x6414, bc::seal(m_cipher, preview, aesKey, m_p.channel)));
        sock.flush();
        m_streamTail = netBuf;
        return true;
    }

    // Recorded playback by time (cmd 143).
    if (!m_p.decryptCode.isEmpty())
        sendDecryptKey(sock, aesKey, netBuf);
    sendPlayback(sock, aesKey, m_p.startEpoch);
    m_streamTail = netBuf;
    return !m_p.replayV2 || m_v2Open; // V2 with nothing to play: the open failed
}

// Request recorded playback from `startEpoch` by time (cmd 143). Used both to
// start playback and to seek in place. Structure verified across independent
// PCAP-derived implementations: a FileInfoList/FileInfo with the channel, stream,
// and a start/end time range.
// Returns false when nothing was sent (V2 with no file left to play from there).
bool BaichuanClient::sendPlayback(QTcpSocket &sock, const QByteArray &aesKey, qint64 startEpoch, bool reopen)
{
    if (m_p.replayV2)
        return sendReplayV2(sock, aesKey, startEpoch, reopen);
    if (m_p.sdRecord) {
        sendSdPlayback(sock, aesKey, startEpoch);
        return true;
    }
    // Other streams (a dual-lens camera's second lens: 2 mobileStream, 4
    // externStream) take the same name table and header stream byte as the
    // live Preview above.
    static const char *const kStreamNames[] = {"mainStream", "subStream", "mobileStream", "",
                                               "externStream", "", "featureTrack"};
    const int st = m_p.streamType;
    const bool other = st >= 2 && st <= 6 && *kStreamNames[st];
    const quint8 streamByte = other ? quint8(st) : m_p.mainStream ? 0 : 1;
    const QByteArray streamName = other ? QByteArray(kStreamNames[st])
                                  : m_p.mainStream ? QByteArrayLiteral("mainStream")
                                                   : QByteArrayLiteral("subStream");
    const QDateTime start = QDateTime::fromSecsSinceEpoch(startEpoch);
    const QDateTime dayEnd(start.date(), QTime(23, 59, 59));
    const QByteArray uid = m_p.uid.toUtf8();
    const QByteArray ch = QByteArray::number(m_p.channel);
    const QByteArray uidEl = uid.isEmpty() ? QByteArray() : ("<uid>" + uid + "</uid>\n");

    const QByteArray byTime =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<FileInfoList version=\"1.1\">\n<FileInfo>\n"
        "<logicChnBitmap>255</logicChnBitmap>\n<channelId>" + ch + "</channelId>\n" + uidEl +
        "<supportSub>" + QByteArray(m_p.mainStream ? "0" : "1") + "</supportSub>\n"
        "<streamType>" + streamName + "</streamType>\n"
        + timeXml(QStringLiteral("startTime"), start) + "\n"
        + timeXml(QStringLiteral("endTime"), dayEnd) + "\n</FileInfo>\n</FileInfoList>\n</body>\n";
    sock.write(frame(143, m_p.channel, streamByte, 20, 0, 0x6414, bc::seal(m_cipher, byTime, aesKey, m_p.channel)));
    sock.flush();
    return true;
}

namespace {
// 0 main, 1 sub, 2 mobile, 4 extern, 6 featureTrack.
QByteArray replayStreamName(int st)
{
    static const char *const kNames[] = {"mainStream", "subStream", "mobileStream", "",
                                         "externStream", "", "featureTrack"};
    return st >= 0 && st <= 6 && *kNames[st] ? QByteArray(kNames[st]) : QByteArray("mainStream");
}

QByteArray remoteChnExtension(int channel)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<Extension version=\"1.1\">\n<channelId>"
        + QByteArray::number(channel) + "</channelId>\n</Extension>\n";
}
} // namespace

// Reopening needs no seq.
int BaichuanClient::sendSdPlayback(QTcpSocket &sock, const QByteArray &aesKey, qint64 startEpoch)
{
    int idx = -1;
    for (int i = 0; i < m_p.sdFiles.size(); ++i) {
        const auto &f = m_p.sdFiles.at(i);
        if (startEpoch < f.end || i == m_p.sdFiles.size() - 1) {
            idx = i;
            break;
        }
    }
    if (m_sdFile >= 0)
        sendSdClose(sock, aesKey);
    if (idx < 0) {
        qCWarning(lcProto) << m_p.host << "baichuan SD playback: no recording at" << startEpoch;
        return -1;
    }
    const auto &f = m_p.sdFiles.at(idx);
    const qint64 at = qBound(f.start, startEpoch, qMax(f.start, f.end - 1));
    const int st = m_p.streamType >= 0 ? m_p.streamType : (m_p.mainStream ? 0 : 1);
    const quint8 streamByte = quint8(st);
    const QByteArray uid = m_p.uid.toUtf8();
    const QByteArray body =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<FileInfoList version=\"1.1\">\n<FileInfo>\n"
        "<channelId>" + QByteArray::number(m_p.channel) + "</channelId>\n"
        "<name>" + f.name.toUtf8() + "</name>\n"
        + (uid.isEmpty() ? QByteArray() : "<uid>" + uid + "</uid>\n")
        + "<supportSub>" + QByteArray(st != 0 && st != 6 ? "1" : "0") + "</supportSub>\n"
        + (bcreplay::v1PlaySpeed(m_speed.load()) > 0
               ? "<playSpeed>" + QByteArray::number(bcreplay::v1PlaySpeed(m_speed.load())) + "</playSpeed>\n"
               : QByteArray())
        + "<streamType>" + replayStreamName(st) + "</streamType>\n"
        + timeXml(QStringLiteral("startTime"), QDateTime::fromSecsSinceEpoch(at))
        + "\n</FileInfo>\n</FileInfoList>\n</body>\n";
    const quint8 ch = quint8(m_p.channel);
    sock.write(frameExt(5, ch, streamByte, 20, bc::seal(m_cipher, remoteChnExtension(m_p.channel), aesKey, ch),
                        bc::seal(m_cipher, body, aesKey, ch)));
    sock.flush();
    m_sdFile = idx;
    qCInfo(lcProto) << m_p.host << "baichuan SD playback: channel" << m_p.channel << "file" << f.name
                    << "from" << at;
    return idx;
}

void BaichuanClient::setReplayFiles(const QList<bcreplay::Span> &files)
{
    QMutexLocker lock(&m_mutex);
    m_p.replayFiles = files;
}

void BaichuanClient::setSecondReplayFiles(const QList<bcreplay::Span> &files)
{
    QMutexLocker lock(&m_mutex);
    m_p.secondFiles = files;
}

// A reopen closes the running session (382) only once the new open has
// something to play, so a time with no file left never leaves the stream
// closed.
bool BaichuanClient::sendReplayV2(QTcpSocket &sock, const QByteArray &aesKey, qint64 startEpoch, bool reopen)
{
    const int st = m_p.streamType >= 0 ? m_p.streamType : (m_p.mainStream ? 0 : 1);
    bcreplay::Channel ch{m_p.channel, m_p.replayUid.toUtf8(), replayStreamName(st), m_p.logicChnBitmap};
    const int seq = int(QDateTime::currentSecsSinceEpoch()) + m_v2Opens;
    const bool seek = m_v2Open && !reopen;
    const bool clip = m_p.clip.end > m_p.clip.start;
    QList<bcreplay::Stream> streams;
    {
        QMutexLocker lock(&m_mutex);
        streams.append({ch, m_p.replayFiles});
        if (m_p.secondStreamType >= 0)
            streams.append({{m_p.channel, ch.uid, replayStreamName(m_p.secondStreamType)}, m_p.secondFiles});
    }
    const QByteArray body = clip ? (seek ? bcreplay::clipSeekXml(seq, startEpoch, ch, m_p.clip)
                                         : bcreplay::clipOpenXml(seq, startEpoch, m_speed.load(), ch, m_p.clip))
                          : seek ? bcreplay::seekXml(seq, startEpoch, streams)
                                 : bcreplay::openXml(seq, startEpoch, m_speed.load(), streams);
    if (body.isEmpty()) { // nothing left to play from there: no seek / the open fails
        qCInfo(lcProto) << m_p.host << "baichuan playback V2: no recording from" << startEpoch;
        return false;
    }
    if (reopen)
        sendReplayV2Close(sock, aesKey);
    ++m_v2Opens;
    const quint32 cmd = seek ? 383 : 381;
    if (m_p.sdRecord) {
        const quint8 c = quint8(m_p.channel);
        sock.write(frameExt(cmd, c, quint8(st), 20, bc::seal(m_cipher, remoteChnExtension(m_p.channel), aesKey, c),
                            bc::seal(m_cipher, body, aesKey, c)));
    } else {
        sock.write(frame(cmd, 250, 0, 20, 0, 0x6414, bc::seal(m_cipher, body, aesKey, 250)));
    }
    sock.flush();
    m_v2Open = true;
    qCInfo(lcProto) << m_p.host << "baichuan playback V2:" << (seek ? "seek" : "open") << "channel"
                    << m_p.channel << "from" << startEpoch << "speed" << bcreplay::v2PlaySpeed(m_speed.load());
    return true;
}

// V2 close: no body.
void BaichuanClient::sendReplayV2Close(QTcpSocket &sock, const QByteArray &aesKey)
{
    if (!m_v2Open)
        return;
    if (m_p.sdRecord) {
        const quint8 c = quint8(m_p.channel);
        sock.write(frameExt(382, c, 0, 21, bc::seal(m_cipher, remoteChnExtension(m_p.channel), aesKey, c),
                            QByteArray()));
    } else {
        sock.write(frame(382, 250, 0, 21, 0, 0x6414, QByteArray()));
    }
    sock.flush();
    m_v2Open = false;
}

void BaichuanClient::sendSdClose(QTcpSocket &sock, const QByteArray &aesKey)
{
    if (m_sdFile < 0 || m_sdFile >= m_p.sdFiles.size())
        return;
    const int st = m_p.streamType >= 0 ? m_p.streamType : (m_p.mainStream ? 0 : 1);
    const QByteArray uid = m_p.uid.toUtf8();
    const QByteArray body =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<FileInfoList version=\"1.1\">\n<FileInfo>\n"
        + (uid.isEmpty() ? QByteArray() : "<uid>" + uid + "</uid>\n")
        + "<channelId>" + QByteArray::number(m_p.channel) + "</channelId>\n"
        "<name>" + m_p.sdFiles.at(m_sdFile).name.toUtf8() + "</name>\n"
        "<streamType>" + replayStreamName(st) + "</streamType>\n"
        "</FileInfo>\n</FileInfoList>\n</body>\n";
    const quint8 ch = quint8(m_p.channel);
    sock.write(frameExt(7, ch, quint8(st), 22, bc::seal(m_cipher, remoteChnExtension(m_p.channel), aesKey, ch),
                        bc::seal(m_cipher, body, aesKey, ch)));
    sock.flush();
    m_sdFile = -1;
}

// This client opens its own connection per stream, so the code goes on that
// connection (wire 508), host-level (channel byte 250), and before the
// by-time request. A refused code (431) is only logged: the playback request
// then gets its own 431 and the player asks again.
void BaichuanClient::sendDecryptKey(QTcpSocket &sock, const QByteArray &aesKey, QByteArray &netBuf)
{
    constexpr quint8 kHost = 250;
    const QByteArray body = bcfeatures::buildRecDecKey(m_p.decryptCode, m_p.decryptFileName, 0);
    sock.write(frame(508, kHost, 0, 21, 0, 0x6414, bc::seal(m_cipher, body, aesKey, kHost)));
    sock.flush();
    Msg m;
    for (int i = 0; i < 20 && !m_abort.load(); ++i) {
        while (parseMessage(netBuf, m)) {
            if (m.id == 508) {
                qCInfo(lcProto) << m_p.host << "baichuan playback: decryption key status" << m.code;
                return;
            }
        }
        if (sock.waitForReadyRead(250))
            netBuf.append(sock.readAll());
    }
    qCWarning(lcProto) << m_p.host << "baichuan playback: no reply to the decryption key";
}

bool BaichuanClient::seek(qint64 startEpoch)
{
    if (startEpoch <= 0)
        return false;
    QMutexLocker lock(&m_mutex);
    if (m_finished || m_abort.load())
        return false;
    m_seekEpoch = startEpoch;
    m_seeking.store(true);
    m_playTime.store(0); // the old position's time must not reach the playhead
    return true;
}

void BaichuanClient::pumpMedia(QTcpSocket &sock, const QByteArray &aesKey, quint16 streamMsgNum)
{
    BcMediaParser parser;
    AiTlvParser tlv;         // only with m_picTypeHandler
    int lastPicType = -1;
    bool started = false;
    // Seeking. Recorded playback arrives faster than real time, so when a seek
    // is issued the socket can already hold seconds of the old position (11 MB,
    // about ten seconds, on an RLN8-410). None of it may play, and a time check
    // alone can't tell it apart on a short jump. The device answers each
    // playback request with a FileInfoList reply on the stream's message number
    // before streaming the new position, so everything ahead of that reply is
    // old. A little old video can still trail the reply, so the first frame must
    // also be an I-frame near the requested time. Devices that send no reply rely
    // on the time check alone, and a seek that never matches stops waiting after
    // a few seconds rather than hanging.
    qint64 seekTarget = 0;          // requested POSIX seconds; 0 = no seek pending
    // V2 answers every open (381) and seek (383) with an empty reply on the
    // stream's message number, behind the old position's media.
    bool repliesMark = m_p.replayV2; // this device answered the stream request with a reply
    int repliesPending = 0;         // seeks whose reply hasn't arrived yet
    QElapsedTimer seekClock;
    constexpr qint64 kSeekGiveUpMs = 4000;
    // Frame time minus requested time, learned from the first I-frame. It covers
    // a device clock in another time zone; otherwise it is the second or two to
    // the first I-frame.
    qint64 clockOffset = 0;
    bool offsetKnown = false;
    qint64 lastFrameTime = 0; // the latest I-frame's own time (device seconds)
    quint32 keyMicros = 0;    // and its microsecond clock
    // Recorded playback is delivered faster than realtime; pace it to the chosen
    // speed (1x by default) from the frame timestamps. Live preview is not paced.
    const bool pace = m_p.startEpoch > 0;
    QElapsedTimer clock;
    quint32 firstMicros = 0;
    double pacedSpeed = m_speed.load();
    double sentSpeed = pacedSpeed; // the speed the open request was made at
    // The reader only knows a picture is complete when the next one starts.
    // Sped up, that is a second or more later (the device sends little but
    // I-frames), so end each picture with an access unit delimiter.
    const auto ended = [&](const BcMediaParser::VideoFrame &f) {
        if (!pace || m_speed.load() <= 1.0)
            return f.annexB;
        return f.annexB + (f.codec == BcMediaParser::Codec::H265
                               ? QByteArray::fromHex("00000001460150")
                               : QByteArray::fromHex("0000000109f0"));
    };
    parser.onVideo = [&](const BcMediaParser::VideoFrame &f) {
        if (f.codec != BcMediaParser::Codec::Unknown) {
            QMutexLocker lock(&m_mutex);
            if (m_format.isEmpty())
                m_format = (f.codec == BcMediaParser::Codec::H265) ? QStringLiteral("hevc")
                                                                   : QStringLiteral("h264");
        }
        if (!started) {
            if (!f.keyFrame)
                return; // recorded playback opens mid-GOP; wait for the first I-frame
            if (seekTarget > 0) {
                const bool gaveUp = seekClock.hasExpired(kSeekGiveUpMs);
                if (repliesPending > 0 && !gaveUp)
                    return; // still the old position
                const qint64 off = qint64(f.time) - (seekTarget + clockOffset);
                if (offsetKnown && f.time != 0 && (off < -6 || off > 10) && !gaveUp) {
                    qCDebug(lcProto) << m_p.host << "baichuan seek: skipping I-frame" << off << "s from target";
                    return; // old video trailing the reply
                }
                if (gaveUp)
                    qCWarning(lcProto) << m_p.host << "baichuan seek: no match after"
                                       << kSeekGiveUpMs << "ms, playing what arrives";
                qCDebug(lcProto) << m_p.host << "baichuan seek: target" << seekTarget << "first I-frame"
                                 << (f.time ? qint64(f.time) - clockOffset : 0) << "after"
                                 << seekClock.elapsed() << "ms";
                seekTarget = 0;
                repliesPending = 0;
            } else if (!offsetKnown && f.time != 0 && m_p.startEpoch > 0) {
                clockOffset = qint64(f.time) - m_p.startEpoch;
                offsetKnown = true;
            }
            started = true;
            m_seeking.store(false);
        }
        if (pace && f.microseconds && m_speed.load() > 0) {
            // A speed change re-anchors at this frame so the picture doesn't jump.
            const double speed = m_speed.load();
            if (speed != pacedSpeed) {
                clock.invalidate();
                pacedSpeed = speed;
            }
            if (!clock.isValid()) {
                clock.start();
                firstMicros = f.microseconds;
            }
            const qint64 targetMs =
                qint64(((qint64(f.microseconds) - qint64(firstMicros)) / 1000) / speed);
            const qint64 elapsed = clock.elapsed();
            if (targetMs < 0 || targetMs - elapsed > 10000) {
                clock.restart(); // timestamp discontinuity/seek — rebase
                firstMicros = f.microseconds;
            } else {
                for (qint64 wait = targetMs - elapsed; wait > 0 && !m_abort.load();
                     wait = targetMs - clock.elapsed())
                    QThread::msleep(static_cast<unsigned long>(qMin<qint64>(wait, 50)));
            }
        }
        if (f.time != 0) {
            lastFrameTime = qint64(f.time);
            keyMicros = f.microseconds;
        }
        if (lastFrameTime > 0) {
            // A device clock in another zone is a whole number of quarter
            // hours off; the rest of the learned offset is the wait for the
            // first I-frame, which the picture's own time must keep. P-frames
            // (no time of their own) count on from their I-frame.
            const qint64 since = (qint64(f.microseconds) - qint64(keyMicros)) / 1000000;
            m_playTime.store(lastFrameTime + std::clamp<qint64>(since, 0, 60) - qRound(clockOffset / 900.0) * 900);
        }
        if (m_picTypeHandler && !f.tlv.isEmpty()) {
            const int pt = tlv.parse(f.tlv).picType;
            if (pt != lastPicType) {
                lastPicType = pt;
                m_picTypeHandler(pt);
            }
        }
        if (m_frameSink)
            m_frameSink(f);
        else
            pushAnnexB(ended(f));
    };
    // Binocular playback (V2, two <duration>s on one request): the second
    // lens's frames share the message number and are told apart by the
    // Extension's <streamType>. They play in the second cell, starting on its
    // own first I-frame at the new position; the first lens keeps the pacing,
    // the clock and the audio.
    const bool dual = m_p.replayV2 && m_p.secondStreamType >= 0;
    const QByteArray secondName = dual ? replayStreamName(m_p.secondStreamType) : QByteArray();
    BcMediaParser parser2;
    bool started2 = false;
    qint64 seekTarget2 = 0;
    bool lastWasSecond = false; // a message without an Extension continues the last one
    if (dual) {
        parser2.onVideo = [&](const BcMediaParser::VideoFrame &f) {
            if (!started2) {
                if (!f.keyFrame)
                    return;
                if (seekTarget2 > 0) {
                    const bool gaveUp = seekClock.hasExpired(kSeekGiveUpMs);
                    if (repliesPending > 0 && !gaveUp)
                        return; // still the old position
                    const qint64 off = qint64(f.time) - (seekTarget2 + clockOffset);
                    if (offsetKnown && f.time != 0 && (off < -6 || off > 10) && !gaveUp)
                        return;
                    seekTarget2 = 0;
                }
                started2 = true;
            }
            pushSecond(ended(f));
        };
    }
    if (m_audioSink) {
        parser.onAudio = [&](const QByteArray &adts) {
            if (started) // not before the first I-frame (or a seek's old-position audio)
                m_audioSink(adts);
        };
        parser.onOtherAudio = [&] {
            if (started)
                m_audioSink(QByteArray());
        };
    }

    QByteArray netBuf = m_streamTail;
    Msg m;
    int stalls = 0;
    // Live preview streams continuously; this long without a byte means the
    // connection is half-open (device rebooted, Wi-Fi dropped) — end it so the
    // reader sees EOF and the pane can reconnect. Recorded playback legitimately
    // stalls between bursts, so it relies on the disconnect check alone.
    constexpr qint64 kLiveSilenceMs = 15000;
    QElapsedTimer lastData;
    lastData.start();
    while (!m_abort.load()) {
        // In-place seek: reissue by-time playback and reset the media pipeline. The
        // BC message framing stays intact (continuous connection); only the BCMedia
        // layer resets, resyncing on the new position's first I-frame.
        qint64 seekTo = 0;
        {
            QMutexLocker lock(&m_mutex);
            if (m_seekEpoch > 0) {
                seekTo = m_seekEpoch;
                m_seekEpoch = 0;
            }
        }
        // The device plays at the speed it was sent (V2, SD mode's cmd 5):
        // any speed change reopens the stream where it is.
        bool reopen = false;
        if ((m_p.replayV2 || m_p.sdRecord) && pace && seekTo == 0) {
            const double ws = m_speed.load();
            if (ws != sentSpeed) {
                sentSpeed = ws;
                // Where the picture is now.
                seekTo = m_playTime.load() > 0 ? m_playTime.load() : m_p.startEpoch;
                reopen = seekTo > 0;
            }
        }
        if (seekTo > 0 && !sendPlayback(sock, aesKey, seekTo, reopen)) {
            // Nothing to play from there (V2, past the last playing file):
            // the stream carries on where it is.
            m_seeking.store(false);
            seekTo = 0;
        }
        if (seekTo > 0) {
            parser.reset();
            started = false;
            seekTarget = seekTo; // discard until an I-frame at the new position
            if (dual) {
                parser2.reset();
                started2 = false;
                seekTarget2 = seekTo;
            }
            if (repliesMark)
                ++repliesPending;
            seekClock.start();
            clock.invalidate();
            firstMicros = 0;
            QMutexLocker lock(&m_mutex);
            m_ring.clear(); // drop queued old-position frames so playback jumps
            m_ring2.clear();
            m_cond.wakeAll();
        }
        if (!parseMessage(netBuf, m)) {
            // Short wait so abort is honored quickly; recorded playback bursts then
            // stalls, so nudge it with a keep-alive after ~1s of silence.
            if (!sock.waitForReadyRead(300)) {
                // waitForReadyRead() returns false IMMEDIATELY on a socket that is
                // no longer connected, so without this exit a dropped connection
                // turns the loop into a busy-spin at 100% CPU — and the reader
                // blocks forever on a stream that never finishes.
                if (sock.state() != QAbstractSocket::ConnectedState &&
                    sock.bytesAvailable() == 0) {
                    qCWarning(lcProto) << m_p.host << "baichuan stream: connection closed ("
                                       << sock.errorString() << ")";
                    return;
                }
                if (!pace && lastData.hasExpired(kLiveSilenceMs)) {
                    qCWarning(lcProto) << m_p.host << "baichuan stream: no data for"
                                       << kLiveSilenceMs / 1000 << "s — closing";
                    return;
                }
                if (++stalls >= 4) {
                    stalls = 0;
                    // SD mode plays one file per cmd 5: once its last
                    // seconds have played and the device goes quiet, carry
                    // on with the next file, as the pane's timeline does.
                    if (m_p.sdRecord && started && m_sdFile >= 0 && m_sdFile + 1 < m_p.sdFiles.size()
                        && lastFrameTime - clockOffset >= m_p.sdFiles.at(m_sdFile).end - 3) {
                        QMutexLocker lock(&m_mutex);
                        if (m_seekEpoch == 0)
                            m_seekEpoch = m_p.sdFiles.at(m_sdFile + 1).start;
                        continue;
                    }
                    sock.write(frame(93, 0, 0, 99, 0, 0x6414, QByteArray())); // keep-alive: connection-level
                    sock.flush();
                }
                continue;
            }
            stalls = 0;
            lastData.restart();
            netBuf.append(sock.readAll());
            continue;
        }
        // A refused stream request (preview cmd 3, playback cmd 143) gets an
        // error status and then nothing. End the stream so the player reports
        // it, rather than waiting on "Connecting" for good. Only a plain reply
        // is a refusal: media can carry a status too. After a seek, the header
        // that starts the next recording file arrives with status 331, and the
        // video carries on after it.
        if ((m.id == 143 || m.id == 5 || m.id == 381) && m.code == 431 && m.payloadOffset == 0) {
            // The body is a <RecordPrompt> naming the file and its code hint.
            const QVariantMap info = bcfeatures::parseRecordPrompt(
                m.body.isEmpty() ? QByteArray() : bc::open(m_cipher, m.body, aesKey, m.channel));
            qCInfo(lcProto) << m_p.host << "baichuan playback: recording is encrypted";
            m_encrypted.store(true);
            if (m_encryptedHandler)
                m_encryptedHandler(info.value(QStringLiteral("prompt")).toString(),
                                   info.value(QStringLiteral("fileName")).toString());
            return;
        }
        if ((m.id == 381 || m.id == 383 || m.id == 382) && m.payloadOffset == 0)
            qCInfo(lcProto) << m_p.host << "baichuan playback V2: reply to cmd" << m.id << "code" << m.code
                            << "msgNum" << m.msgNum << "bytes" << m.body.size();
        if ((m.id == 3 || m.id == 143 || m.id == 5 || ((m.id == 381 || m.id == 383) && m.code < 1000))
            && m.code >= 300 && m.payloadOffset == 0) {
            qCWarning(lcProto) << m_p.host << "baichuan stream: device refused cmd" << m.id
                               << "with status" << m.code;
            return;
        }
        if (m.msgNum != streamMsgNum)
            continue;
        // V2's reply has no body: it marks the new position's start just the same.
        if (m_p.replayV2 && m.payloadOffset == 0 && (m.id == 381 || m.id == 383)) {
            if (repliesPending > 0)
                --repliesPending;
            continue;
        }
        // A reply to the stream request (playback answers with a FileInfoList)
        // carries no Extension and no media, so it must not reach the parser.
        // It marks where a seek's new position begins.
        if (m.payloadOffset == 0 && !m.body.isEmpty()
            && bc::open(m_cipher, m.body.left(64), aesKey, m.channel).startsWith("<?xml")) {
            repliesMark = true;
            if (repliesPending > 0)
                --repliesPending;
            continue;
        }
        // The Extension carries <encryptLen> — AES-decrypt that many bytes of
        // the payload, the remainder is plaintext. Under BCEncrypt only the
        // Extension is encrypted and the media is plain.
        int encLen = 0;
        if (m.payloadOffset > 0) {
            const QByteArray ext = bc::open(m_cipher, m.body.left(m.payloadOffset), aesKey, m.channel);
            encLen = bc::extEncryptLen(ext);
            if (dual) {
                const int i = ext.indexOf("<streamType>");
                const int j = i < 0 ? -1 : ext.indexOf("</streamType>", i);
                if (j > i)
                    lastWasSecond = ext.mid(i + 12, j - i - 12).trimmed() == secondName;
            }
        }
        const QByteArray payload = m.body.mid(m.payloadOffset);
        const QByteArray media = encLen > 0 && m_cipher == bc::Cipher::Aes
            ? bc::aesCfb(payload.left(encLen), aesKey, true) + payload.mid(encLen)
            : payload;
        if (dual && lastWasSecond)
            parser2.append(media);
        else
            parser.append(media);
    }
}

} // namespace rl
