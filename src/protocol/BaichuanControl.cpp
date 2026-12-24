#include "BaichuanControl.h"

#include "core/Log.h"
#include "protocol/BcLoginGuard.h"
#include "protocol/BcLoginStatus.h"

#include "protocol/BaichuanSession.h"
#include "protocol/BcCrypto.h"
#include "protocol/BcFrame.h"

#include <QElapsedTimer>
#include <QTcpSocket>
#include <QHash>
#include <QList>
#include <QMutex>
#include <QXmlStreamReader>
#include <QtEndian>

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

namespace rl {

namespace {

constexpr quint32 kMagic = 0x0ABCDEF0;
constexpr quint32 kMagicRev = 0x0FEDCBA0;
constexpr quint16 kClassModern = 0x6414; // 24-byte header, settings/control
constexpr quint16 kClassLegacy = 0x6514; // 20-byte header, only the nonce/hello

// Params::tcpKeepAlive: idle 20 s, a probe every 5 s, 3 probes.
void enableKeepAlive(QTcpSocket *sock)
{
    sock->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
    const qintptr fd = sock->socketDescriptor();
    if (fd < 0)
        return;
    const int idle = 20, interval = 5, count = 3;
    setsockopt(int(fd), IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    setsockopt(int(fd), IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof interval);
    setsockopt(int(fd), IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof count);
}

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
    quint32 cmdId = 0;
    quint8 chId = 0;
    quint32 messId = 0;
    quint16 status = 0;
    quint16 cls = 0;
    quint32 payloadOffset = 0;
    QByteArray body;
};

QByteArray helloMessage()
{
    QByteArray m;
    putLE32(m, kMagic);
    putLE32(m, 1);
    putLE32(m, 0);
    m.append(char(0));
    m.append(char(0));
    m.append(char(0));
    m.append(char(0));
    putLE16(m, 0xDC12);      // enc-type field: bytes 0x12 0xDC
    putLE16(m, kClassLegacy);
    return m;
}

// A modern (0x6414) message. `encExt`/`encBody` are already-ciphered
// segments; encExt length (the split point the receiver uses).
QByteArray modernMessage(quint32 cmdId, quint8 chId, quint32 messId, const QByteArray &encExt,
                         const QByteArray &encBody)
{
    QByteArray m;
    putLE32(m, kMagic);
    putLE32(m, cmdId);
    putLE32(m, static_cast<quint32>(encExt.size() + encBody.size()));
    m.append(char(chId));
    m.append(char(messId & 0xFF));
    m.append(char((messId >> 8) & 0xFF));
    m.append(char((messId >> 16) & 0xFF));
    putLE16(m, 0);              // status (0 on send)
    putLE16(m, kClassModern);
    putLE32(m, static_cast<quint32>(encExt.size()));
    m.append(encExt);
    m.append(encBody);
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
        return false;
    const quint32 bodyLen = getLE32(buf.constData() + 8);
    const quint16 cls = getLE16(buf.constData() + 18);
    const bool modern = (cls == kClassModern || cls == 0x0000);
    const int headerLen = modern ? 24 : 20;
    if (buf.size() < headerLen + qsizetype(bodyLen))
        return false;
    m.cmdId = getLE32(buf.constData() + 4);
    m.chId = static_cast<quint8>(buf[12]);
    m.messId = quint32(quint8(buf[13])) | (quint32(quint8(buf[14])) << 8)
               | (quint32(quint8(buf[15])) << 16);
    m.status = getLE16(buf.constData() + 16); // 200/201/300 = ok on a modern reply
    m.cls = cls;
    m.payloadOffset = modern ? getLE32(buf.constData() + 20) : 0;
    m.body = buf.mid(headerLen, qsizetype(bodyLen));
    buf.remove(0, headerLen + qsizetype(bodyLen));
    return true;
}


} // namespace

BaichuanControl::BaichuanControl(Params params) : m_p(std::move(params)) {}

BaichuanControl::~BaichuanControl()
{
    close();
}

bool BaichuanControl::isOpen() const
{
    return m_sock && m_sock->state() == QAbstractSocket::ConnectedState;
}

void BaichuanControl::close()
{
    if (m_sock) {
        m_sock->disconnectFromHost();
        m_sock.reset();
    }
    m_netBuf.clear();
    m_aesKey.clear();
    m_messId = 0;
}

// False on timeout/abort. `other`, when set, gets each message that isn't the
// wanted one.
static bool recvMatch(QTcpSocket *sock, QByteArray &netBuf, quint32 wantCmd, Msg &out,
                      int timeoutMs, const std::function<void(const Msg &)> &other = {})
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        while (parseMessage(netBuf, out)) {
            if (out.cmdId == wantCmd)
                return true;
            if (other)
                other(out);
        }
        const int remaining = timeoutMs - static_cast<int>(timer.elapsed());
        if (remaining <= 0)
            break;
        if (!sock->waitForReadyRead(qMin(300, remaining))) {
            // waitForReadyRead returns at once on a closed socket: stop
            // rather than spin until the timeout.
            if (sock->state() != QAbstractSocket::ConnectedState && sock->bytesAvailable() == 0)
                break;
            continue;
        }
        netBuf.append(sock->readAll());
    }
    return false;
}

bool BaichuanControl::open()
{
    m_lastFailure = FailureKind::None;
    m_loginSent = false;
    m_openBlocked = false;
    // The account's turn (bc::LoginGuard): wait for a login in flight and
    // for the gap after a refusal; once the device has refused this login,
    // fail as it did without sending it again (settings, PTZ, talk, covers).
    bc::LoginTurn turn(m_p.host, m_p.username, m_p.password);
    if (!turn.mayLogIn()) {
        switch (turn.why()) {
        case bc::LoginRefusal::Password: m_lastFailure = FailureKind::Auth; break;
        case bc::LoginRefusal::Locked: m_lastFailure = FailureKind::Locked; break;
        case bc::LoginRefusal::Denied: m_lastFailure = FailureKind::Denied; break;
        case bc::LoginRefusal::Other: m_lastFailure = FailureKind::Refused; break;
        case bc::LoginRefusal::None: m_lastFailure = FailureKind::Transport; break; // released
        }
        m_openBlocked = turn.why() != bc::LoginRefusal::None;
        qCDebug(lcProto) << m_p.host << "Baichuan: not logging in now"
                         << (m_openBlocked ? "(the device refused this login)"
                                           : "(no password yet, or another login got no answer)");
        return false;
    }
    // Connect + hello + login time, from the connect to the login's answer
    // (the baseline a shared session is measured against).
    QElapsedTimer openTimer;
    openTimer.start();
    m_sock = std::make_unique<QTcpSocket>();
    m_sock->connectToHost(m_p.host, static_cast<quint16>(m_p.port));
    if (!m_sock->waitForConnected(m_p.connectTimeoutMs)) {
        qCWarning(lcProto) << m_p.host << "Baichuan: can't connect to port" << m_p.port << "-"
                           << m_sock->errorString();
        m_lastFailure = FailureKind::Transport;
        m_sock.reset();
        return false;
    }
    if (m_p.tcpKeepAlive)
        enableKeepAlive(m_sock.get());

    // Step 1: legacy hello, receive the AES nonce.
    m_sock->write(helloMessage());
    m_sock->flush();
    Msg nonceMsg;
    if (!recvMatch(m_sock.get(), m_netBuf, 1, nonceMsg, m_p.replyTimeoutMs)) {
        qCWarning(lcProto) << m_p.host << "Baichuan: no reply to hello (not a Reolink device?)";
        m_lastFailure = FailureKind::Protocol;
        close();
        return false;
    }
    const QByteArray nonceXml = bc::xorCrypt(nonceMsg.body, nonceMsg.chId);
    const int a = nonceXml.indexOf("<nonce>");
    const int z = nonceXml.indexOf("</nonce>");
    if (a < 0 || z < 0) {
        qCWarning(lcProto) << m_p.host << "Baichuan: hello reply has no nonce";
        m_lastFailure = FailureKind::Protocol;
        close();
        return false;
    }
    const QString nonce = QString::fromUtf8(nonceXml.mid(a + 7, z - a - 7));
    m_aesKey = bc::aesKey(nonce, m_p.password);
    m_cipher = bc::cipherFromNonceStatus(nonceMsg.status);

    // Step 2: modern login (XOR body, but the modern 0x6414 header).
    const QByteArray user = bc::modernHash(m_p.username, nonce);
    const QByteArray pass = bc::modernHash(m_p.password, nonce);
    const QByteArray login =
        QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                          "<LoginUser version=\"1.1\">\n<userName>")
        + user + QByteArrayLiteral("</userName>\n<password>") + pass
        + QByteArrayLiteral("</password>\n<userVer>1</userVer>\n</LoginUser>\n"
                            "<LoginNet version=\"1.1\"><type>LAN</type><udpPort>0</udpPort>"
                            "</LoginNet>\n</body>\n");
    m_loginSent = true;
    m_sock->write(modernMessage(1, 0, 0, QByteArray(), bc::xorCrypt(login, 0)));
    m_sock->flush();
    Msg loginReply;
    if (!recvMatch(m_sock.get(), m_netBuf, 1, loginReply, m_p.replyTimeoutMs)) {
        qCWarning(lcProto) << m_p.host << "Baichuan: no reply to login";
        m_lastFailure = FailureKind::Transport;
        close();
        return false;
    }
    if (loginReply.status != 200) {
        // Each rejection counts towards the device's lockout: worth seeing.
        // A wrong password, a locked account and 406 are final
        // (bc::loginRefusal); other refusals (e.g. 409, too many users
        // online) are Refused, which callers retry a few times only.
        const bc::LoginRefusal refusal = bc::loginRefusal(loginReply.status);
        qCWarning(lcProto) << m_p.host << "Baichuan: login"
                           << (refusal == bc::LoginRefusal::Locked ? "refused, account locked"
                               : refusal == bc::LoginRefusal::Password ? "rejected"
                               : refusal == bc::LoginRefusal::Denied   ? "denied"
                                                                        : "refused")
                           << "for user" << m_p.username << "(status" << loginReply.status << ")";
        m_lastFailure = refusal == bc::LoginRefusal::Locked     ? FailureKind::Locked
                      : refusal == bc::LoginRefusal::Password ? FailureKind::Auth
                      : refusal == bc::LoginRefusal::Denied   ? FailureKind::Denied
                                                              : FailureKind::Refused;
        close();
        // Blocks the account at once on a final answer (and tells
        // DeviceManager), counts any other refusal.
        turn.answer(refusal);
        turn.finish();
        m_openBlocked = turn.guard().blocked() != bc::LoginRefusal::None;
        return false;
    }
    turn.answer(bc::LoginRefusal::None);
    // The login reply carries DeviceInfo (XOR-encoded, like the request).
    const auto info = BaichuanSession::parseDeviceInfo(bc::xorCrypt(loginReply.body, loginReply.chId));
    m_deviceType = info.type;
    m_userVer = info.userVer;
    m_sdCard = info.sdCard;
    m_diskNum = info.diskNum;
    m_ioInputPorts = info.ioInputPorts;
    m_binoType = info.binoType;
    m_os = info.os;
    m_authType = info.authType;
    m_authMode = info.authMode;
    m_supportBatteryDevice = info.supportBatteryDevice;
    m_sleepMode = info.sleep;
    m_channelNum = info.rawChannelNum;
    m_rfNumber = info.rfNumber;
    qCDebug(lcProto).nospace() << m_p.host << " Baichuan: session open in " << openTimer.elapsed()
                               << " ms, type " << m_deviceType;
    return true;
}

// Decrypt a reply body. Settings replies are usually a single encrypted
// segment (the config XML); Try the whole body first, fall back to the split,
// sanity-checked on a leading XML declaration.
static QByteArray decryptReply(const Msg &m, bc::Cipher cipher, const QByteArray &key)
{
    if (m.body.isEmpty())
        return {};
    const QByteArray whole = bc::open(cipher, m.body, key, m.chId);
    if (whole.contains("<?xml") || whole.contains("<body"))
        return whole;
    if (m.payloadOffset > 0 && m.payloadOffset < static_cast<quint32>(m.body.size())) {
        const QByteArray s1 = bc::open(cipher, m.body.left(m.payloadOffset), key, m.chId);
        const QByteArray s2 = bc::open(cipher, m.body.mid(m.payloadOffset), key, m.chId);
        return s1 + s2;
    }
    return whole;
}

// A push's XML: the body after the Extension when there is one (the two are
// sealed separately), else the whole message.
static QByteArray pushBody(const Msg &m, bc::Cipher cipher, const QByteArray &key)
{
    if (m.payloadOffset > 0 && m.payloadOffset < static_cast<quint32>(m.body.size()))
        return bc::open(cipher, m.body.mid(m.payloadOffset), key, m.chId);
    return decryptReply(m, cipher, key);
}

// One reply of a stream session: its status and either its XML or its binary
// payload (with the Extension before it).
// The most the socket buffer may hold: one whole message of the largest size
// accepted (part of it may be in). More is unparseable.
constexpr qsizetype kNetBufMax = qsizetype(bc::kMaxFrameBody) + 64;

static BaichuanControl::StreamReply streamReplyOf(const Msg &m, bc::Cipher cipher, const QByteArray &key)
{
    BaichuanControl::StreamReply r;
    r.status = m.status;
    if (m.payloadOffset > 0 && m.payloadOffset < quint32(m.body.size())) {
        // Extension + binary: the media rule (BaichuanClient::pumpMedia).
        const QByteArray x = bc::open(cipher, m.body.left(m.payloadOffset), key, m.chId);
        const int encLen = bc::extEncryptLen(x);
        const QByteArray payload = m.body.mid(m.payloadOffset);
        r.ext = x;
        r.binary = encLen > 0 && cipher == bc::Cipher::Aes
            ? bc::aesCfb(payload.left(encLen), key, true) + payload.mid(encLen)
            : payload;
    } else if (!m.body.isEmpty()) {
        const QByteArray x = bc::open(cipher, m.body, key, m.chId);
        if (x.contains("<?xml") || x.contains("<body"))
            r.xml = x;
        else
            r.binary = m.body; // binary without an Extension is sent plain
    }
    return r;
}

// Hands non-matching messages to the session's push handler (none: dropped).
static std::function<void(const Msg &)> forwarder(const BaichuanControl::PushHandler &handler,
                                                  bc::Cipher cipher, const QByteArray &key)
{
    if (!handler)
        return {};
    return [&handler, cipher, &key](const Msg &m) { handler(m.cmdId, m.status, pushBody(m, cipher, key)); };
}

bool BaichuanControl::logout(int waitMs)
{
    if (!isOpen())
        return false;
    const QByteArray body =
        QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                          "<LoginUser version=\"1.1\">\n<userVer>1</userVer>\n</LoginUser>\n</body>\n");
    // Our message counter stands in for it, low byte first (the channel
    // byte), the rest in the message number.
    const quint32 handle = (++m_messId) & 0xFFFFFF;
    const quint8 chId = quint8(handle & 0xFF);
    const quint32 messId = handle >> 8;
    m_sock->write(modernMessage(2, chId, messId, QByteArray(), bc::seal(m_cipher, body, m_aesKey, chId)));
    m_sock->flush();
    Msg reply;
    const bool answered = recvMatch(m_sock.get(), m_netBuf, 2, reply, waitMs,
                                    forwarder(m_pushHandler, m_cipher, m_aesKey));
    qCDebug(lcProto) << m_p.host << "Baichuan: logout"
                     << (answered ? QStringLiteral("status %1").arg(reply.status) : QStringLiteral("unanswered"));
    return answered;
}

void BaichuanControl::setPushHandler(PushHandler handler)
{
    m_pushHandler = std::move(handler);
}

bool BaichuanControl::pollPushes(int waitMs)
{
    if (!isOpen())
        return false;
    if (m_sock->bytesAvailable() > 0 || m_sock->waitForReadyRead(qMax(0, waitMs)))
        m_netBuf.append(m_sock->readAll());
    const auto forward = forwarder(m_pushHandler, m_cipher, m_aesKey);
    Msg m;
    while (parseMessage(m_netBuf, m))
        if (forward)
            forward(m);
    if (m_netBuf.size() > kNetBufMax)
        m_netBuf.clear();
    return isOpen();
}




QByteArray BaichuanControl::exchange(quint32 requestCmd, quint32 responseCmd,
                                                  int channel, const QByteArray &bodyXml,
                                                  const QByteArray &ext, quint16 *statusOut)
{
    if (!isOpen())
        return {};
    const quint8 chId = channel < 0 ? 250 : static_cast<quint8>(channel + 1);
    const QByteArray encExt = ext.isEmpty() ? QByteArray() : bc::seal(m_cipher, ext, m_aesKey, chId);
    const QByteArray encBody =
        bodyXml.isEmpty() ? QByteArray() : bc::seal(m_cipher, bodyXml, m_aesKey, chId);
    const quint32 messId = (++m_messId) & 0xFFFFFF;

    m_sock->write(modernMessage(requestCmd, chId, messId, encExt, encBody));
    m_sock->flush();

    Msg reply;
    if (!recvMatch(m_sock.get(), m_netBuf, responseCmd, reply, m_p.replyTimeoutMs, forwarder(m_pushHandler, m_cipher, m_aesKey))) {
        qCWarning(lcProto) << m_p.host << "Baichuan: no reply to cmd" << requestCmd
                           << "channel" << channel;
        return {};
    }
    if (statusOut)
        *statusOut = reply.status;
    qCDebug(lcProto) << m_p.host << "Baichuan: cmd" << requestCmd << "channel" << channel
                     << "status" << reply.status << "bytes" << reply.body.size();
    return decryptReply(reply, m_cipher, m_aesKey);
}

void BaichuanControl::sendOnly(quint32 cmdId, int channel, const QByteArray &bodyXml)
{
    if (!isOpen())
        return;
    const quint8 chId = channel < 0 ? 250 : static_cast<quint8>(channel + 1);
    const QByteArray ext = channel < 0 ? QByteArray() : bc::channelExtension(channel, m_p.subChannel);
    const QByteArray encExt = ext.isEmpty() ? QByteArray() : bc::seal(m_cipher, ext, m_aesKey, chId);
    const QByteArray encBody = bodyXml.isEmpty() ? QByteArray() : bc::seal(m_cipher, bodyXml, m_aesKey, chId);
    m_sock->write(modernMessage(cmdId, chId, (++m_messId) & 0xFFFFFF, encExt, encBody));
    m_sock->flush();
}

bool BaichuanControl::sendBare(quint32 cmdId)
{
    if (!isOpen())
        return false;
    if (m_sock->write(modernMessage(cmdId, 0, 0, QByteArray(), QByteArray())) < 0)
        return false;
    m_sock->flush();
    return isOpen();
}

bool BaichuanControl::sendRaw(quint32 cmdId, const QByteArray &extXml, const QByteArray &binary)
{
    if (!isOpen())
        return false;
    const QByteArray encExt = bc::seal(m_cipher, extXml, m_aesKey, 0);
    if (m_sock->write(modernMessage(cmdId, 0, 0, encExt, binary)) < 0)
        return false;
    m_sock->flush();
    return isOpen();
}

int BaichuanControl::readIncoming(const std::function<void(quint32, const QByteArray &)> &onMsg)
{
    if (!isOpen())
        return 0;
    m_sock->waitForReadyRead(0);
    m_netBuf.append(m_sock->readAll());
    Msg m;
    int n = 0;
    while (parseMessage(m_netBuf, m)) {
        ++n;
        if (!onMsg)
            continue;
        int encLen = 0;
        if (m.payloadOffset > 0) {
            const QByteArray ext = bc::open(m_cipher, m.body.left(int(m.payloadOffset)), m_aesKey, m.chId);
            encLen = bc::extEncryptLen(ext);
        }
        const QByteArray payload = m.body.mid(int(m.payloadOffset));
        onMsg(m.cmdId, encLen > 0 && m_cipher == bc::Cipher::Aes
                           ? bc::aesCfb(payload.left(encLen), m_aesKey, true) + payload.mid(encLen)
                           : payload);
    }
    if (m_netBuf.size() > kNetBufMax) // unparseable: don't let it grow
        m_netBuf.clear();
    return n;
}

bool BaichuanControl::uploadBinary(quint32 cmdId, int channel, const QByteArray &bodyXml,
                                   const QByteArray &data,
                                   const std::function<void(qint64, qint64)> &progress,
                                   quint16 *statusOut,
                                   const std::function<int(int)> &pieceBytes,
                                   bool stepZeroExtension)
{
    if (statusOut)
        *statusOut = 0;
    if (!isOpen() || data.isEmpty())
        return false;
    const quint8 chId = channel < 0 ? 250 : static_cast<quint8>(channel + 1);
    const quint32 messId = (++m_messId) & 0xFFFFFF;
    auto exchange = [&](const QByteArray &ext, const QByteArray &body, bool sealBody) {
        const QByteArray encExt = ext.isEmpty() ? QByteArray() : bc::seal(m_cipher, ext, m_aesKey, chId);
        const QByteArray encBody = sealBody ? bc::seal(m_cipher, body, m_aesKey, chId) : body;
        m_sock->write(modernMessage(cmdId, chId, messId, encExt, encBody));
        m_sock->flush();
        Msg reply;
        if (!recvMatch(m_sock.get(), m_netBuf, cmdId, reply, m_p.replyTimeoutMs, forwarder(m_pushHandler, m_cipher, m_aesKey))) {
            qCWarning(lcProto) << m_p.host << "Baichuan: no reply to upload cmd" << cmdId;
            return false;
        }
        if (statusOut)
            *statusOut = reply.status;
        return reply.status == 200;
    };
    // Step 0: the channel Extension and the request body.
    if (!exchange(stepZeroExtension ? bc::channelExtension(qMax(channel, 0)) : QByteArray(), bodyXml, true))
        return false;
    // Step 1: <binaryData>1</binaryData>, <channelId> when >= 0.
    const QByteArray binExt = QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                                                "<Extension version=\"1.1\">\n<binaryData>1</binaryData>\n")
        + (channel >= 0 ? QByteArrayLiteral("<channelId>") + QByteArray::number(channel)
                              + QByteArrayLiteral("</channelId>\n")
                        : QByteArray())
        + QByteArrayLiteral("</Extension>\n");
    // fread(…, 0x800) per step for the ringtone; the image import's piece
    // depends on the printed Extension's length (declaration included).
    const int kPiece = pieceBytes ? qMax(1, pieceBytes(int(binExt.size()))) : 2048;
    for (qint64 sent = 0; sent < data.size();) {
        const QByteArray piece = data.mid(sent, kPiece);
        if (!exchange(binExt, piece, false))
            return false;
        sent += piece.size();
        if (progress)
            progress(sent, data.size());
    }
    return true;
}

bool BaichuanControl::upgradeFirmware(const QByteArray &bodyXml, const QByteArray &data, bool speedControl,
                                      bool channelBits, const std::function<void(qint64, qint64)> &progress,
                                      quint16 *statusOut, int replyTimeoutMs)
{
    constexpr quint32 kCmd = 67;
    if (statusOut)
        *statusOut = 0;
    if (!isOpen() || data.isEmpty())
        return false;
    const quint32 handle = (++m_messId) & 0xFFFF;
    // The header word +12 = (handle << 16) | seq: our channel byte is seq's
    // low byte and the message id the rest.
    auto send = [&](quint32 seq, const QByteArray &ext, const QByteArray &body, bool sealBody) {
        const quint8 chId = quint8(seq & 0xFF);
        const quint32 messId = ((seq >> 8) & 0xFF) | (handle << 8);
        const QByteArray encExt = ext.isEmpty() ? QByteArray() : bc::seal(m_cipher, ext, m_aesKey, chId);
        const QByteArray encBody = sealBody ? bc::seal(m_cipher, body, m_aesKey, chId) : body;
        m_sock->write(modernMessage(kCmd, chId, messId, encExt, encBody));
        m_sock->flush();
    };
    auto waitReply = [&]() {
        Msg reply;
        if (!recvMatch(m_sock.get(), m_netBuf, kCmd, reply, replyTimeoutMs,
                       forwarder(m_pushHandler, m_cipher, m_aesKey))) {
            qCWarning(lcProto) << m_p.host << "Baichuan: no reply to firmware upgrade";
            return false;
        }
        if (statusOut)
            *statusOut = reply.status;
        if (reply.status != 200)
            qCWarning(lcProto) << m_p.host << "Baichuan: firmware upgrade refused" << reply.status;
        return reply.status == 200;
    };
    // Step 0: header with payload offset 0, then the XML.
    send(0, QByteArray(), bodyXml, true);
    if (!waitReply())
        return false;
    const QByteArray binExt = QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                                                "<Extension version=\"1.1\">\n<binaryData>1</binaryData>\n"
                                                "</Extension>\n");
    const int total = speedControl && channelBits ? 31744 : 38000;
    const int piece = total - int(binExt.size()) - 24;
    const qint64 size = data.size();
    if (!speedControl) {
        // Strategy ack: seq stays 0.
        for (qint64 sent = 0; sent < size;) {
            const QByteArray chunk = data.mid(sent, piece);
            send(0, binExt, chunk, false);
            if (!waitReply())
                return false;
            sent += chunk.size();
            if (progress)
                progress(sent, size);
        }
        return true;
    }
    // Send from while seq - acks < 11; every 200 acks one piece until
    // fileSize.
    quint32 seq = 0, acks = 0;
    qint64 queued = 0, acked = 0;
    while (acked < size) {
        while (queued < size && seq - acks < 11) {
            const QByteArray chunk = data.mid(queued, piece);
            send(seq, binExt, chunk, false);
            queued += chunk.size();
            ++seq;
        }
        if (!waitReply())
            return false;
        ++acks;
        acked = qMin(size, acked + piece);
        if (progress)
            progress(acked, size);
    }
    return true;
}

quint32 BaichuanControl::newMessageId()
{
    return (++m_messId) & 0xFFFFFF;
}

bool BaichuanControl::sendMessage(quint32 cmdId, int channel, quint32 messId, const QByteArray &extXml,
                                  const QByteArray &body, bool sealBody)
{
    if (!isOpen())
        return false;
    const quint8 chId = channel < 0 ? 250 : static_cast<quint8>(channel + 1);
    const QByteArray encExt = extXml.isEmpty() ? QByteArray() : bc::seal(m_cipher, extXml, m_aesKey, chId);
    const QByteArray encBody = body.isEmpty() || !sealBody ? body : bc::seal(m_cipher, body, m_aesKey, chId);
    m_sock->write(modernMessage(cmdId, chId, messId, encExt, encBody));
    m_sock->flush();
    // A socket that closed during the write: how much of the message got out
    // isn't known, and a part of one does nothing on the device, so it counts
    // as not sent (a search close then stays armed for the next login). Still
    // open, the rest of it goes out with the next write or read; a connection
    // lost after that isn't seen here.
    return isOpen();
}

bool BaichuanControl::readReplies(quint32 cmdId, int waitMs,
                                  const std::function<void(quint32, const StreamReply &)> &onReply)
{
    if (!isOpen())
        return false;
    if (m_sock->bytesAvailable() > 0 || m_sock->waitForReadyRead(qMax(0, waitMs)))
        m_netBuf.append(m_sock->readAll());
    const auto forward = forwarder(m_pushHandler, m_cipher, m_aesKey);
    Msg m;
    while (parseMessage(m_netBuf, m)) {
        if (m.cmdId != cmdId) {
            if (forward)
                forward(m);
            continue;
        }
        onReply(m.messId, streamReplyOf(m, m_cipher, m_aesKey));
    }
    return isOpen();
}

bool BaichuanControl::readMessages(int waitMs, const std::function<void(const Incoming &)> &onMessage)
{
    if (!isOpen())
        return false;
    if (m_sock->bytesAvailable() > 0 || m_sock->waitForReadyRead(qMax(0, waitMs)))
        m_netBuf.append(m_sock->readAll());
    Msg m;
    while (parseMessage(m_netBuf, m)) {
        Incoming in;
        in.cmdId = m.cmdId;
        in.chId = m.chId;
        in.messId = m.messId;
        in.status = m.status;
        in.payloadOffset = m.payloadOffset;
        in.body = m.body;
        onMessage(in);
    }
    if (m_netBuf.size() > kNetBufMax) // unparseable: don't let it grow
        m_netBuf.clear();
    return isOpen();
}

static Msg msgOf(const BaichuanControl::Incoming &in)
{
    Msg m;
    m.cmdId = in.cmdId;
    m.chId = in.chId;
    m.messId = in.messId;
    m.status = in.status;
    m.payloadOffset = in.payloadOffset;
    m.body = in.body;
    return m;
}

BaichuanControl::StreamReply BaichuanControl::streamReply(const Incoming &in) const
{
    return streamReplyOf(msgOf(in), m_cipher, m_aesKey);
}

QByteArray BaichuanControl::replyXml(const Incoming &in) const
{
    return decryptReply(msgOf(in), m_cipher, m_aesKey);
}

QByteArray BaichuanControl::pushXml(const Incoming &in) const
{
    return pushBody(msgOf(in), m_cipher, m_aesKey);
}

bool BaichuanControl::transactStream(quint32 cmdId, int channel, const QByteArray &bodyXml,
                                     const std::function<bool(const StreamReply &)> &onReply,
                                     int idleTimeoutMs, const std::atomic<bool> *cancel)
{
    if (!isOpen())
        return false;
    const quint8 chId = channel < 0 ? 250 : static_cast<quint8>(channel + 1);
    const QByteArray ext = channel < 0 ? QByteArray() : bc::channelExtension(channel, m_p.subChannel);
    const QByteArray encExt = ext.isEmpty() ? QByteArray() : bc::seal(m_cipher, ext, m_aesKey, chId);
    const QByteArray encBody = bodyXml.isEmpty() ? QByteArray() : bc::seal(m_cipher, bodyXml, m_aesKey, chId);
    const quint32 messId = (++m_messId) & 0xFFFFFF;
    m_sock->write(modernMessage(cmdId, chId, messId, encExt, encBody));
    m_sock->flush();

    QElapsedTimer idle;
    idle.start();
    for (;;) {
        Msg m;
        while (parseMessage(m_netBuf, m)) {
            if (m.cmdId != cmdId || m.messId != messId)
                continue;
            idle.restart();
            if (!onReply(streamReplyOf(m, m_cipher, m_aesKey)))
                return true;
        }
        if (cancel && cancel->load())
            return true;
        if (!isOpen() || idle.elapsed() > idleTimeoutMs) {
            qCWarning(lcProto) << m_p.host << "Baichuan: stream of cmd" << cmdId << "ended without a reply";
            return false;
        }
        if (m_sock->waitForReadyRead(300))
            m_netBuf.append(m_sock->readAll());
    }
}



QVector<BaichuanControl::ChannelSlot> BaichuanControl::parseChannelInfoList(const QByteArray &xml,
                                                                              QLatin1String element)
{
    QVector<ChannelSlot> out;
    QXmlStreamReader r(xml);
    ChannelSlot cur;
    bool inInfo = false;
    QString tag;
    while (!r.atEnd()) {
        const auto token = r.readNext();
        if (token == QXmlStreamReader::StartElement) {
            tag = r.name().toString();
            if (tag == element) {
                inInfo = true;
                cur = ChannelSlot{};
            }
        } else if (token == QXmlStreamReader::Characters && inInfo && !r.isWhitespace()) {
            const QString text = r.text().toString().trimmed();
            if (tag == QLatin1String("channelId")) {
                bool ok = false;
                const int ch = text.toInt(&ok);
                if (ok)
                    cur.channel = ch;
            } else if (tag == QLatin1String("state")) {
                cur.state = text;
                cur.connected = text.compare(QLatin1String("connect"), Qt::CaseInsensitive) == 0;
            } else if (tag == QLatin1String("uid")) {
                cur.uid = text;
            } else if (tag == QLatin1String("streamSupport")) {
                cur.streamSupport = text;
            } else if (tag == QLatin1String("loginState")) {
                cur.loginState = text;
            } else if (tag == QLatin1String("devName")) {
                cur.name = text;
            } else if (tag == QLatin1String("deviceLinkType")) {
                cur.linkType = text;
            } else if (tag == QLatin1String("networkSegment")) {
                cur.networkSegment = text;
            }
        } else if (token == QXmlStreamReader::EndElement) {
            if (r.name() == element) {
                inInfo = false;
                if (cur.channel >= 0)
                    out.append(cur);
            }
            tag.clear();
        }
    }
    return out;
}

QByteArray BaichuanControl::waitForPush(quint32 cmdId, int timeoutMs)
{
    if (!isOpen())
        return {};
    Msg msg;
    if (!recvMatch(m_sock.get(), m_netBuf, cmdId, msg, timeoutMs))
        return {};
    return decryptReply(msg, m_cipher, m_aesKey);
}

QHash<int, BaichuanControl::LightAbility>
BaichuanControl::parseLightAbilities(const QByteArray &xml, int binoType)
{
    QHash<int, LightAbility> out;
    if (xml.isEmpty())
        return out;

    struct Context {
        QString element;
        int channel = -1;
        int ledCtrl = -1;
        int lightType = -1;
    };
    QVector<Context> stack;
    QXmlStreamReader r(xml);
    while (!r.atEnd()) {
        const auto token = r.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QString name = r.name().toString();
            if (name == QLatin1String("item") || name == QLatin1String("subItem")) {
                Context ctx{name};
                if (!stack.isEmpty())
                    ctx.channel = stack.last().channel;
                stack.push_back(std::move(ctx));
                continue;
            }
            if (stack.isEmpty())
                continue;
            if (name == QLatin1String("chnID")) {
                bool ok = false;
                const int value = r.readElementText().trimmed().toInt(&ok);
                if (ok)
                    stack.last().channel = value;
            } else if (name == QLatin1String("ledCtrl")) {
                bool ok = false;
                const int value = r.readElementText().trimmed().toInt(&ok);
                if (ok)
                    stack.last().ledCtrl = value;
            } else if (name == QLatin1String("lightType")) {
                bool ok = false;
                const int value = r.readElementText().trimmed().toInt(&ok);
                if (ok)
                    stack.last().lightType = value;
            }
        } else if (token == QXmlStreamReader::EndElement && !stack.isEmpty()) {
            const QString name = r.name().toString();
            if (name != stack.last().element)
                continue;
            const Context ctx = stack.takeLast();
            if (ctx.channel < 0)
                continue;
            LightAbility &ability = out[ctx.channel];
            // <ledCtrl> bit 1; a present ledCtrl without it is a negative. A
            // positive sibling record is kept.
            if (ctx.ledCtrl >= 0) {
                if ((ctx.ledCtrl >> 1) & 1)
                    ability.support = api::LightSupport::Supported;
                else if (ability.support == api::LightSupport::Unknown)
                    ability.support = api::LightSupport::Unsupported;
            }
            // <lightType> 2 is a floodlight, any other non-zero value a
            // spotlight; 0 or absent falls back to <ledCtrl> bit 4 on a login
            // <binoType> 2 device, else spotlight.
            if (ctx.lightType >= 0 || ctx.ledCtrl >= 0) {
                const bool flood = ctx.lightType > 0
                    ? ctx.lightType == 2
                    : binoType == 2 && ctx.ledCtrl >= 0 && ((ctx.ledCtrl >> 4) & 1);
                if (ability.type == api::LightType::Unknown || ctx.lightType > 0)
                    ability.type = flood ? api::LightType::Floodlight : api::LightType::Spotlight;
            }
        }
    }
    return out;
}

QByteArray BaichuanControl::ptz3DLocationXml(double left, double top, double w, double h, int speed,
                                             const QString &streamType)
{
    // Same elements, order and "%e" number format as seen on the wire.
    const auto frac = [](double v) { return QString::asprintf("%e", qBound(0.0, v, 1.0)).toUtf8(); };
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<Ptz3DLocation version=\"1.1\">\n"
           "<topLeftX>" + frac(left) + "</topLeftX>\n"
           "<topLeftY>" + frac(top) + "</topLeftY>\n"
           "<width>" + frac(w) + "</width>\n"
           "<height>" + frac(h) + "</height>\n"
           "<speed>" + QByteArray::number(qBound(1, speed, 64)) + "</speed>\n"
           "<streamType>" + streamType.toUtf8() + "</streamType>\n"
           "</Ptz3DLocation>\n</body>\n";
}

QByteArray BaichuanControl::coordinatePointXml(double x, double y, int speed)
{
    const auto frac = [](double v) { return QString::asprintf("%e", qBound(0.0, v, 1.0)).toUtf8(); };
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
           "<coordinatePointList version=\"1.1\">\n<coordinatePoint>\n"
           "<xpos>" + frac(x) + "</xpos>\n"
           "<ypos>" + frac(y) + "</ypos>\n"
           "<speed>" + QByteArray::number(qBound(1, speed, 64)) + "</speed>\n"
           "</coordinatePoint>\n</coordinatePointList>\n</body>\n";
}

QByteArray BaichuanControl::floodlightManualXml(int channel, bool on)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                             "<FloodlightManual version=\"1.1\">\n<channelId>")
        + QByteArray::number(channel) + QByteArrayLiteral("</channelId>\n<status>")
        + (on ? "1" : "0")
        + QByteArrayLiteral("</status>\n<duration>180</duration>\n</FloodlightManual>\n</body>\n");
}

QHash<int, BaichuanControl::LightAbility> BaichuanControl::lightAbilities()
{
    // cmd 199 is host-level and returns per-channel <item> capability records.
    return parseLightAbilities(get(199, -1), m_binoType);
}






} // namespace rl
