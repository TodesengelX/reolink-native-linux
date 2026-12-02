#include "BaichuanControl.h"

#include "core/Log.h"

#include "protocol/BcCrypto.h"

#include <QElapsedTimer>
#include <QTcpSocket>
#include <QList>
#include <QXmlStreamReader>
#include <QtEndian>

namespace rl {

namespace {

constexpr quint32 kMagic = 0x0ABCDEF0;
constexpr quint32 kMagicRev = 0x0FEDCBA0;
constexpr quint16 kClassModern = 0x6414; // 24-byte header, settings/control
constexpr quint16 kClassLegacy = 0x6514; // 20-byte header, only the nonce/hello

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
    quint16 status = 0;
    quint16 cls = 0;
    quint32 payloadOffset = 0;
    QByteArray body;
};

// The legacy nonce/hello: cmd_id 1, class 0x6514, enc-type "12dc", empty body.
QByteArray helloMessage()
{
    QByteArray m;
    putLE32(m, kMagic);
    putLE32(m, 1);            // cmd_id
    putLE32(m, 0);            // mess_len
    m.append(char(0));       // ch_id
    m.append(char(0));       // mess_id (3 bytes LE)
    m.append(char(0));
    m.append(char(0));
    putLE16(m, 0xDC12);      // enc-type field: bytes 0x12 0xDC
    putLE16(m, kClassLegacy);
    return m;
}

// A modern (0x6414) message. `encExt`/`encBody` are already-ciphered segments;
// payload_offset = encExt length (the split point the receiver uses).
QByteArray modernMessage(quint32 cmdId, quint8 chId, quint32 messId, const QByteArray &encExt,
                         const QByteArray &encBody)
{
    QByteArray m;
    putLE32(m, kMagic);
    putLE32(m, cmdId);
    putLE32(m, static_cast<quint32>(encExt.size() + encBody.size())); // mess_len
    m.append(char(chId));
    m.append(char(messId & 0xFF)); // mess_id (3 bytes LE)
    m.append(char((messId >> 8) & 0xFF));
    m.append(char((messId >> 16) & 0xFF));
    putLE16(m, 0);              // status (0 on send)
    putLE16(m, kClassModern);
    putLE32(m, static_cast<quint32>(encExt.size())); // payload_offset
    m.append(encExt);
    m.append(encBody);
    return m;
}

// Pull one complete message from `buf` (consuming it). False if incomplete.
bool parseMessage(QByteArray &buf, Msg &m)
{
    if (buf.size() < 20)
        return false;
    const quint32 magic = getLE32(buf.constData());
    if (magic != kMagic && magic != kMagicRev)
        return false;
    const quint32 bodyLen = getLE32(buf.constData() + 8);
    const quint16 cls = getLE16(buf.constData() + 18);
    const bool modern = (cls == kClassModern || cls == 0x0000);
    const int headerLen = modern ? 24 : 20;
    if (buf.size() < headerLen + static_cast<int>(bodyLen))
        return false;
    m.cmdId = getLE32(buf.constData() + 4);
    m.chId = static_cast<quint8>(buf[12]);
    m.status = getLE16(buf.constData() + 16); // 200/201/300 = ok on a modern reply
    m.cls = cls;
    m.payloadOffset = modern ? getLE32(buf.constData() + 20) : 0;
    m.body = buf.mid(headerLen, static_cast<int>(bodyLen));
    buf.remove(0, headerLen + static_cast<int>(bodyLen));
    return true;
}

QByteArray channelExtension(int channel)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                             "<Extension version=\"1.1\">\n<channelId>")
        + QByteArray::number(channel) + QByteArrayLiteral("</channelId>\n</Extension>\n");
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

// Read messages until one with the wanted cmd_id arrives (skipping unsolicited
// pushes like cmd 580). False on timeout/abort.
static bool recvMatch(QTcpSocket *sock, QByteArray &netBuf, quint32 wantCmd, Msg &out,
                      int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        while (parseMessage(netBuf, out))
            if (out.cmdId == wantCmd)
                return true;
        const int remaining = timeoutMs - static_cast<int>(timer.elapsed());
        if (remaining <= 0)
            break;
        if (!sock->waitForReadyRead(qMin(300, remaining)))
            continue;
        netBuf.append(sock->readAll());
    }
    return false;
}

static bool recvMatchAny(QTcpSocket *sock, QByteArray &netBuf, const QList<quint32> &wantCmds,
                         Msg &out)
{
    for (int i = 0; i < 40; ++i) {
        while (parseMessage(netBuf, out))
            if (wantCmds.contains(out.cmdId))
                return true;
        if (!sock->waitForReadyRead(300))
            continue;
        netBuf.append(sock->readAll());
    }
    return false;
}

bool BaichuanControl::open()
{
    m_lastFailure = FailureKind::None;
    m_sock = std::make_unique<QTcpSocket>();
    m_sock->connectToHost(m_p.host, static_cast<quint16>(m_p.port));
    if (!m_sock->waitForConnected(m_p.connectTimeoutMs)) {
        qCWarning(lcProto) << m_p.host << "Baichuan: can't connect to port" << m_p.port << "-"
                           << m_sock->errorString();
        m_lastFailure = FailureKind::Transport;
        m_sock.reset();
        return false;
    }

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
        qCWarning(lcProto) << m_p.host << "Baichuan: login"
                           << (loginReply.status == 403 ? "refused, account locked" : "rejected")
                           << "for user" << m_p.username << "(status" << loginReply.status << ")";
        m_lastFailure = loginReply.status == 403 ? FailureKind::Locked : FailureKind::Auth;
        close();
        return false;
    }
    qCDebug(lcProto) << m_p.host << "Baichuan: session open";
    return true;
}

// Decrypt a reply body. Settings replies are usually a single encrypted segment
// (the config XML); some carry two independently-encrypted segments split at
// payload_offset. Try the whole body first, fall back to the split, sanity-checked
// on a leading XML declaration.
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

QByteArray BaichuanControl::transact(quint32 cmdId, int channel, const QByteArray &bodyXml,
                                     quint16 *statusOut)
{
    return transactReply(cmdId, cmdId, channel, bodyXml, statusOut);
}

QByteArray BaichuanControl::transactReply(quint32 requestCmd, quint32 responseCmd,
                                          int channel, const QByteArray &bodyXml,
                                          quint16 *statusOut)
{
    if (!isOpen())
        return {};
    const quint8 chId = channel < 0 ? 250 : static_cast<quint8>(channel + 1);
    const QByteArray ext = channel < 0 ? QByteArray() : channelExtension(channel);
    const QByteArray encExt = ext.isEmpty() ? QByteArray() : bc::seal(m_cipher, ext, m_aesKey, chId);
    const QByteArray encBody =
        bodyXml.isEmpty() ? QByteArray() : bc::seal(m_cipher, bodyXml, m_aesKey, chId);
    const quint32 messId = (++m_messId) & 0xFFFFFF;

    m_sock->write(modernMessage(requestCmd, chId, messId, encExt, encBody));
    m_sock->flush();

    Msg reply;
    if (!recvMatch(m_sock.get(), m_netBuf, responseCmd, reply, m_p.replyTimeoutMs)) {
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

QByteArray BaichuanControl::transactReplyAny(quint32 requestCmd,
                                             const QList<quint32> &responseCmds,
                                             int channel, const QByteArray &bodyXml,
                                             quint16 *statusOut, quint32 *matchedCmd)
{
    if (!isOpen() || responseCmds.isEmpty())
        return {};
    const quint8 chId = channel < 0 ? 250 : static_cast<quint8>(channel + 1);
    const QByteArray ext = channel < 0 ? QByteArray() : channelExtension(channel);
    const QByteArray encExt = ext.isEmpty() ? QByteArray() : bc::seal(m_cipher, ext, m_aesKey, chId);
    const QByteArray encBody = bodyXml.isEmpty() ? QByteArray() : bc::seal(m_cipher, bodyXml, m_aesKey, chId);
    const quint32 messId = (++m_messId) & 0xFFFFFF;
    m_sock->write(modernMessage(requestCmd, chId, messId, encExt, encBody));
    m_sock->flush();
    Msg reply;
    if (!recvMatchAny(m_sock.get(), m_netBuf, responseCmds, reply))
        return {};
    if (statusOut)
        *statusOut = reply.status;
    if (matchedCmd)
        *matchedCmd = reply.cmdId;
    return decryptReply(reply, m_cipher, m_aesKey);
}

QByteArray BaichuanControl::get(quint32 cmdId, int channel, quint16 *statusOut)
{
    return transact(cmdId, channel, QByteArray(), statusOut);
}

int BaichuanControl::readEnable(quint32 getCmdId, int channel)
{
    const QByteArray xml = get(getCmdId, channel);
    if (xml.isEmpty())
        return -1;
    const int a = xml.indexOf("<enable>");
    if (a < 0)
        return -1;
    const int b = xml.indexOf("</enable>", a);
    if (b < 0)
        return -1;
    return xml.mid(a + 8, b - a - 8).trimmed().toInt();
}

QVector<BaichuanControl::ChannelSlot> BaichuanControl::parseChannelInfoList(const QByteArray &xml)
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
            if (tag == QLatin1String("ChannelInfo")) {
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
                cur.connected = text.compare(QLatin1String("connect"), Qt::CaseInsensitive) == 0;
            } else if (tag == QLatin1String("uid")) {
                cur.uid = text;
            }
        } else if (token == QXmlStreamReader::EndElement) {
            if (r.name() == QLatin1String("ChannelInfo")) {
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
BaichuanControl::parseLightAbilities(const QByteArray &xml)
{
    QHash<int, LightAbility> out;
    if (xml.isEmpty())
        return out;

    struct Context {
        QString element;
        int channel = -1;
        int ledCtrl = -1;
        api::LightType type = api::LightType::Unknown;
        bool typeExplicit = false;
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
                if (ok) {
                    stack.last().type = api::lightTypeFromInt(value);
                    stack.last().typeExplicit = true;
                }
            }
        } else if (token == QXmlStreamReader::EndElement && !stack.isEmpty()) {
            const QString name = r.name().toString();
            if (name != stack.last().element)
                continue;
            const Context ctx = stack.takeLast();
            if (ctx.channel < 0)
                continue;
            LightAbility &ability = out[ctx.channel];
            // reolink_aio's clean-room cmd-199 analysis: ledCtrl bit 1 AND bit 2
            // are the white-light capability. Preserve a positive sibling record;
            // otherwise an explicit ledCtrl value is a trustworthy negative.
            if (ctx.ledCtrl >= 0) {
                const bool supported = ((ctx.ledCtrl >> 1) & 1) && ((ctx.ledCtrl >> 2) & 1);
                if (supported)
                    ability.support = api::LightSupport::Supported;
                else if (ability.support == api::LightSupport::Unknown)
                    ability.support = api::LightSupport::Unsupported;
            }
            if (ctx.typeExplicit && ctx.type != api::LightType::Unknown)
                ability.type = ctx.type;
        }
    }
    return out;
}

QByteArray BaichuanControl::ptz3DLocationXml(double left, double top, double w, double h, int speed,
                                             const QString &streamType)
{
    // Same elements, order and "%e" number format the official app sends.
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

QByteArray BaichuanControl::ptzGuardOptionsXml(int channel, bool enable, int timeoutSecs)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<PtzGuard version=\"1.1\">\n"
           "<channelId>" + QByteArray::number(channel) + "</channelId>\n"
           "<benable>" + QByteArray(enable ? "1" : "0") + "</benable>\n"
           "<command>setGrd</command>\n"
           "<timeout>" + QByteArray::number(qMax(1, timeoutSecs)) + "</timeout>\n"
           "<needSetPos>0</needSetPos>\n"
           "<imageName></imageName>\n"
           "</PtzGuard>\n</body>\n";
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
    return parseLightAbilities(get(199, -1));
}

QVariantMap BaichuanControl::getConfigFlat(quint32 cmdId, int channel, const QByteArray &reqBody)
{
    QVariantMap out;
    const QByteArray xml = transact(cmdId, channel, reqBody);
    if (xml.isEmpty())
        return out;
    QXmlStreamReader r(xml);
    QStringList stack;
    while (!r.atEnd()) {
        const auto tok = r.readNext();
        if (tok == QXmlStreamReader::StartElement) {
            stack.append(r.name().toString());
        } else if (tok == QXmlStreamReader::EndElement) {
            if (!stack.isEmpty())
                stack.removeLast();
        } else if (tok == QXmlStreamReader::Characters && !r.isWhitespace() && !stack.isEmpty()) {
            const QString tag = stack.last();
            const QString text = r.text().toString();
            // Flat leaf tag (first occurrence wins) AND a "parent/tag" path key, so
            // ambiguous tags like DayNight/mode (vs anti-flicker mode) are reachable.
            if (!out.contains(tag))
                out.insert(tag, text);
            if (stack.size() >= 2) {
                const QString path = stack.at(stack.size() - 2) + '/' + tag;
                if (!out.contains(path))
                    out.insert(path, text);
            }
        }
    }
    return out;
}

bcsettings::Result BaichuanControl::getConfig(const bcsettings::Schema &schema, int channel)
{
    if (schema.scope == bcsettings::ChannelScope::Host)
        channel = -1;
    quint16 status = 0;
    const QByteArray xml = transact(schema.getCommand, channel, schema.requestBody, &status);
    return bcsettings::parse(xml, status, schema);
}

bcsettings::WriteResult BaichuanControl::writeConfig(const bcsettings::Schema &schema,
                                                     int channel,
                                                     const QVariantMap &changes,
                                                     const QByteArray &getBody)
{
    bcsettings::WriteResult result;
    if (!bcsettings::validateChanges(schema.getCommand, changes, &result.error)) {
        result.protocol = true;
        return result;
    }
    if (schema.scope == bcsettings::ChannelScope::Host)
        channel = -1;
    if (!isOpen()) {
        switch (m_lastFailure) {
        case FailureKind::Auth:
            result.auth = true;
            result.error = QStringLiteral("invalid Baichuan username or password");
            break;
        case FailureKind::Locked:
            result.locked = true;
            result.error = QStringLiteral("Baichuan login is locked");
            break;
        case FailureKind::Protocol:
            result.protocol = true;
            result.error = QStringLiteral("unexpected Baichuan reply");
            break;
        default:
            result.transport = true;
            result.error = QStringLiteral("Baichuan session is not open");
            break;
        }
        return result;
    }
    const bool ok = writeFields(schema.getCommand, schema.setCommand, channel, changes,
                                getBody.isEmpty() ? schema.requestBody : getBody);
    result.ok = ok;
    if (!ok) {
        result.deviceRejected = true;
        result.error = QStringLiteral("device rejected Baichuan settings");
    }
    return result;
}

bool BaichuanControl::writeFields(quint32 getCmdId, quint32 setCmdId, int channel,
                                  const QVariantMap &changes, const QByteArray &getBody,
                                  bool requireMatch)
{
    QByteArray xml = transact(getCmdId, channel, getBody);
    if (xml.isEmpty())
        return false;
    bool matched = false;
    for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
        const QByteArray key = it.key().toUtf8();
        const QByteArray val = it.value().toString().toUtf8();

        // "parent//child": set EVERY <child> inside the first <parent> element —
        // for list configs like motion's <sensitivityInfoList> where each time
        // block carries its own <sensitivity>, without touching a sibling range.
        const int dslash = key.indexOf("//");
        if (dslash >= 0) {
            const QByteArray parent = key.left(dslash);
            const QByteArray child = key.mid(dslash + 2);
            int pStart = xml.indexOf("<" + parent + ">");
            if (pStart < 0)
                pStart = xml.indexOf("<" + parent + " ");
            if (pStart < 0)
                continue;
            int pEnd = xml.indexOf("</" + parent + ">", pStart);
            if (pEnd < 0)
                pEnd = xml.size();
            const QByteArray inner = xml.mid(pStart, pEnd - pStart);
            const QByteArray co = "<" + child + ">";
            const QByteArray cc = "</" + child + ">";
            QByteArray rebuilt;
            int pos = 0;
            bool localMatched = false;
            while (true) {
                const int o = inner.indexOf(co, pos);
                if (o < 0) {
                    rebuilt += inner.mid(pos);
                    break;
                }
                const int c = inner.indexOf(cc, o + co.size());
                if (c < 0) {
                    rebuilt += inner.mid(pos);
                    break;
                }
                rebuilt += inner.mid(pos, o + co.size() - pos) + val;
                pos = c;
                localMatched = true;
            }
            xml = xml.left(pStart) + rebuilt + xml.mid(pEnd);
            matched = matched || localMatched;
            continue;
        }

        const int slash = key.indexOf('/');
        int searchFrom = 0;
        QByteArray child = key;
        if (slash >= 0) {
            // "parent/child": scope the search to inside the parent element so an
            // ambiguous child tag (e.g. DayNight/mode) hits the right one.
            const QByteArray parent = key.left(slash);
            child = key.mid(slash + 1);
            int p = xml.indexOf("<" + parent + ">");
            if (p < 0)
                p = xml.indexOf("<" + parent + " "); // element with attributes
            if (p < 0)
                continue;
            searchFrom = p;
        }
        const QByteArray open = "<" + child + ">";
        const QByteArray close = "</" + child + ">";
        const int a = xml.indexOf(open, searchFrom);
        if (a < 0)
            continue;
        const int b = xml.indexOf(close, a + open.size());
        if (b < 0)
            continue;
        xml = xml.left(a + open.size()) + val + xml.mid(b);
        matched = true;
    }
    if (requireMatch && !matched)
        return false;
    quint16 status = 0;
    transact(setCmdId, channel, xml, &status);
    return status == 200 || status == 201 || status == 300;
}

bool BaichuanControl::writeEnable(quint32 getCmdId, quint32 setCmdId, int channel, bool enable)
{
    // Read-modify-write: GET the config, flip only the first <enable>, SET it back.
    QByteArray xml = get(getCmdId, channel);
    if (xml.isEmpty())
        return false;
    const int a = xml.indexOf("<enable>");
    if (a < 0)
        return false;
    const int b = xml.indexOf("</enable>", a);
    if (b < 0)
        return false;
    const QByteArray mutated =
        xml.left(a + 8) + (enable ? "1" : "0") + xml.mid(b);
    quint16 status = 0;
    transact(setCmdId, channel, mutated, &status);
    return status == 200 || status == 201 || status == 300;
}

} // namespace rl
