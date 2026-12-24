#include "BcRpc.h"

#include <QList>
#include <QStringList>
#include <QXmlStreamReader>

namespace rl {

QByteArray bc::channelExtension(int channel, int subChannel)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                             "<Extension version=\"1.1\">\n<channelId>")
        + QByteArray::number(channel) + QByteArrayLiteral("</channelId>\n")
        + (subChannel >= 0 ? QByteArrayLiteral("<subChannel>") + QByteArray::number(subChannel)
                                 + QByteArrayLiteral("</subChannel>\n")
                           : QByteArray())
        + QByteArrayLiteral("</Extension>\n");
}

QByteArray BcRpc::transact(quint32 cmdId, int channel, const QByteArray &bodyXml,
                                     quint16 *statusOut)
{
    return transactReply(cmdId, cmdId, channel, bodyXml, statusOut);
}

QByteArray BcRpc::transactReply(quint32 requestCmd, quint32 responseCmd,
                                          int channel, const QByteArray &bodyXml,
                                          quint16 *statusOut)
{
    return exchange(requestCmd, responseCmd, channel, bodyXml,
                                 channel < 0 ? QByteArray() : bc::channelExtension(channel, subChannel()), statusOut);
}

QByteArray BcRpc::transactExt(quint32 cmdId, int channel, const QByteArray &bodyXml,
                                        const QByteArray &extXml, quint16 *statusOut)
{
    return exchange(cmdId, cmdId, channel, bodyXml, extXml, statusOut);
}

QByteArray BcRpc::get(quint32 cmdId, int channel, quint16 *statusOut)
{
    return transact(cmdId, channel, QByteArray(), statusOut);
}

int BcRpc::readEnable(quint32 getCmdId, int channel)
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

QVariantMap BcRpc::getConfigFlat(quint32 cmdId, int channel, const QByteArray &reqBody)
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

bcsettings::Result BcRpc::getConfig(const bcsettings::Schema &schema, int channel)
{
    if (schema.scope == bcsettings::ChannelScope::Host)
        channel = -1;
    quint16 status = 0;
    const QByteArray xml = transact(schema.getCommand, channel, schema.requestBody, &status);
    return bcsettings::parse(xml, status, schema);
}

bcsettings::WriteResult BcRpc::writeConfig(const bcsettings::Schema &schema,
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
        switch (lastFailure()) {
        case FailureKind::Auth:
            result.auth = true;
            result.error = QStringLiteral("invalid Baichuan username or password");
            break;
        case FailureKind::Locked:
            result.locked = true;
            result.error = QStringLiteral("Baichuan login is locked");
            break;
        case FailureKind::Denied:
            result.auth = true;
            result.error = QStringLiteral("Baichuan login denied by the device");
            break;
        case FailureKind::Refused:
            result.transport = true;
            result.error = QStringLiteral("the device refused the Baichuan login");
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
    // The target-size fractions are written with "%e".
    QVariantMap wire = changes;
    if (schema.getCommand == 342) {
        for (auto it = wire.begin(); it != wire.end(); ++it)
            if (it.key().endsWith(QLatin1String("TargetWidth"))
                || it.key().endsWith(QLatin1String("TargetHeight")))
                it.value() = QString::asprintf("%e", it.value().toDouble());
    }
    const bool ok = writeFields(schema.getCommand, schema.setCommand, channel, wire,
                                getBody.isEmpty() ? schema.requestBody : getBody);
    result.ok = ok;
    if (!ok) {
        result.deviceRejected = true;
        result.error = QStringLiteral("device rejected Baichuan settings");
    }
    return result;
}

bool BcRpc::writeFields(quint32 getCmdId, quint32 setCmdId, int channel,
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
            // "a/b/child": walk each ancestor in turn (cmd 26's
            // <bdNight><bright><cur>), the last one being the parent.
            const QList<QByteArray> parts = key.split('/');
            child = parts.last();
            int p = 0;
            for (int i = 0; i + 1 < parts.size() && p >= 0; ++i) {
                const int from = p;
                p = xml.indexOf("<" + parts.at(i) + ">", from);
                if (p < 0)
                    p = xml.indexOf("<" + parts.at(i) + " ", from); // element with attributes
            }
            if (p < 0)
                continue;
            searchFrom = p;
        }
        const QByteArray open = "<" + child + ">";
        const QByteArray close = "</" + child + ">";
        int a = xml.indexOf(open, searchFrom);
        if (a < 0)
            continue;
        if (slash >= 0) {
            // The parser keys a leaf by its direct parent, so prefer the
            // parent's own child over a same-named one nested deeper: cmd 26's
            // <InputAdvanceCfg> holds <separateCfg><encType> before its own
            // <encType> (the bitrate mode).
            int depth = 0, pos = searchFrom, direct = -1;
            while (pos < xml.size()) {
                const int lt = xml.indexOf('<', pos);
                if (lt < 0 || lt + 1 >= xml.size())
                    break;
                const int gt = xml.indexOf('>', lt);
                if (gt < 0)
                    break;
                const char c1 = xml.at(lt + 1);
                const bool closing = c1 == '/';
                const bool selfClosing = xml.at(gt - 1) == '/';
                if (c1 == '?' || c1 == '!') {
                    // declaration or comment
                } else if (closing) {
                    if (--depth <= 0)
                        break; // left the parent
                } else {
                    if (depth == 1 && xml.mid(lt, gt - lt + 1) == open) {
                        direct = lt;
                        break;
                    }
                    if (!selfClosing)
                        ++depth;
                }
                pos = gt + 1;
            }
            if (direct >= 0)
                a = direct;
        }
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

bool BcRpc::writeEnable(quint32 getCmdId, quint32 setCmdId, int channel, bool enable)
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
