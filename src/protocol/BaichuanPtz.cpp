#include "BaichuanPtz.h"

#include <QVariantList>
#include <QXmlStreamReader>

namespace rl::bcptz {

namespace {

QByteArray head(const char *element)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<")
        + element + QByteArrayLiteral(" version=\"1.1\">\n");
}

QByteArray tail(const char *element)
{
    return QByteArrayLiteral("</") + element + QByteArrayLiteral(">\n</body>\n");
}

QByteArray leaf(const char *tag, const QByteArray &value)
{
    return '<' + QByteArray(tag) + '>' + value + "</" + QByteArray(tag) + ">\n";
}

QByteArray escaped(const QString &text)
{
    return text.toHtmlEscaped().toUtf8();
}

// The text of each leaf below the first <element> (or the whole document
// when element is empty), first occurrence of each tag winning.
QHash<QString, QString> leaves(const QByteArray &xml, const QString &element)
{
    QHash<QString, QString> out;
    QXmlStreamReader r(xml);
    int depth = 0; // inside element: > 0
    bool inside = element.isEmpty();
    while (!r.atEnd()) {
        const auto token = r.readNext();
        if (token == QXmlStreamReader::StartElement) {
            if (!inside && r.name() == element) {
                inside = true;
                depth = 1;
                continue;
            }
            if (!inside)
                continue;
            ++depth;
            const QString name = r.name().toString();
            const QString text = r.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
            --depth; // readElementText consumed the end element
            if (!out.contains(name))
                out.insert(name, text);
        } else if (token == QXmlStreamReader::EndElement && inside && !element.isEmpty()) {
            if (--depth == 0)
                break;
        }
    }
    return out;
}

int toInt(const QString &text, int fallback = -1)
{
    bool ok = false;
    const int v = text.toInt(&ok);
    return ok ? v : fallback;
}

} // namespace

QByteArray controlXml(int channel, const QString &op, int speed)
{
    QByteArray body = head("PtzControl") + leaf("channelId", QByteArray::number(channel))
                      + leaf("command", escaped(op));
    if (speed > 0)
        body += leaf("speed", QByteArray::number(speed));
    return body + tail("PtzControl");
}

QByteArray presetGoXml(int channel, int presetId)
{
    return head("PtzPreset") + leaf("channelId", QByteArray::number(channel))
           + QByteArrayLiteral("<presetList>\n<preset>\n") + leaf("id", QByteArray::number(presetId))
           + leaf("command", "toPos") + QByteArrayLiteral("</preset>\n</presetList>\n")
           + tail("PtzPreset");
}

QByteArray zoomFocusXml(int channel, bool focus, int pos)
{
    return head("StartZoomFocus") + leaf("channelId", QByteArray::number(channel))
           + leaf("command", focus ? "focusPos" : "zoomPos")
           + leaf("movePos", QByteArray::number(pos)) + tail("StartZoomFocus");
}

QByteArray guardXml(int channel, const QString &command, bool enable, int timeoutSecs,
                    bool setPos)
{
    return head("PtzGuard") + leaf("channelId", QByteArray::number(channel))
           + leaf("benable", enable ? "1" : "0") + leaf("command", escaped(command))
           + leaf("timeout", QByteArray::number(qMax(1, timeoutSecs)))
           + leaf("needSetPos", setPos ? "1" : "0") + QByteArrayLiteral("<imageName></imageName>\n")
           + tail("PtzGuard");
}

QHash<int, QHash<QString, int>> parseAbilityItems(const QByteArray &xml)
{
    QHash<int, QHash<QString, int>> out;
    QXmlStreamReader r(xml);
    // Inside a top-level <item>: its leaves; nested elements (subItem) skipped.
    int itemDepth = 0;
    int depth = 0;
    QHash<QString, int> current;
    int channel = -1;
    while (!r.atEnd()) {
        const auto token = r.readNext();
        if (token == QXmlStreamReader::StartElement) {
            ++depth;
            if (itemDepth == 0) {
                if (r.name() == QLatin1String("item")) {
                    itemDepth = depth;
                    current.clear();
                    channel = -1;
                }
                continue;
            }
            if (r.name() == QLatin1String("subItem")) {
                r.skipCurrentElement();
                --depth;
                continue;
            }
            const QString name = r.name().toString();
            const QString text = r.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
            --depth;
            bool ok = false;
            const int v = text.toInt(&ok);
            if (!ok)
                continue;
            if (name == QLatin1String("chnID"))
                channel = v;
            else if (!current.contains(name))
                current.insert(name, v);
        } else if (token == QXmlStreamReader::EndElement) {
            if (itemDepth != 0 && depth == itemDepth) {
                if (channel >= 0)
                    out.insert(channel, current);
                itemDepth = 0;
            }
            --depth;
        }
    }
    return out;
}

void applyPtzAbilities(const QHash<QString, int> &a, api::ChannelCaps &caps)
{
    const int type = a.value(QStringLiteral("ptzType"), 0);
    const int control = a.value(QStringLiteral("ptzControl"), 0);
    if (type == 0)
        return;
    const bool zoom = type == 1 || type == 2 || type == 5;
    const bool panTilt = type == 2 || type == 3 || type == 5 || type == 6 || type == 7;
    caps.ptz = true;
    caps.zoom = caps.zoom || zoom;
    caps.zoomFocusPos = caps.zoomFocusPos || zoom;
    caps.ptz3D = caps.ptz3D || (zoom && a.value(QStringLiteral("supportPtz3DLocation"), 0) > 0);
    if (panTilt) {
        caps.ptzPreset = caps.ptzPreset || a.value(QStringLiteral("ptzPreset"), 0) > 0;
        caps.ptzSpeed = caps.ptzSpeed || ((control >> 6) & 1);
        caps.ptzDiagonal = !((control >> 1) & 1);
    }
}

QVariantMap presetsState(const QByteArray &xml)
{
    QVariantList presets;
    QXmlStreamReader r(xml);
    while (!r.atEnd()) {
        if (r.readNext() != QXmlStreamReader::StartElement || r.name() != QLatin1String("preset"))
            continue;
        int id = -1;
        QString name;
        while (r.readNextStartElement()) {
            if (r.name() == QLatin1String("id"))
                id = toInt(r.readElementText().trimmed());
            else if (r.name() == QLatin1String("name"))
                name = r.readElementText().trimmed();
            else
                r.skipCurrentElement();
        }
        if (id >= 0)
            presets.append(QVariantMap{{QStringLiteral("id"), id},
                                       {QStringLiteral("name"), name},
                                       {QStringLiteral("enable"), 1}});
    }
    if (presets.isEmpty() && !xml.contains("PtzPreset"))
        return {};
    return {{QStringLiteral("PtzPreset"), presets}};
}

QVariantMap zoomFocusState(const QByteArray &xml)
{
    QVariantMap value, range;
    for (const char *part : {"zoom", "focus"}) {
        const auto l = leaves(xml, QString::fromLatin1(part));
        const int pos = toInt(l.value(QStringLiteral("curPos")));
        if (pos < 0)
            continue;
        value.insert(QString::fromLatin1(part), QVariantMap{{QStringLiteral("pos"), pos}});
        const int min = toInt(l.value(QStringLiteral("minPos")), 0);
        const int max = toInt(l.value(QStringLiteral("maxPos")), pos);
        range.insert(QString::fromLatin1(part),
                     QVariantMap{{QStringLiteral("pos"),
                                  QVariantMap{{QStringLiteral("min"), min},
                                              {QStringLiteral("max"), max}}}});
    }
    if (!value.contains(QStringLiteral("zoom")))
        return {};
    if (!value.contains(QStringLiteral("focus")))
        value.insert(QStringLiteral("focus"), QVariantMap{{QStringLiteral("pos"), 0}});
    return {{QStringLiteral("ZoomFocus"), value},
            {QStringLiteral("_range"), QVariantMap{{QStringLiteral("ZoomFocus"), range}}}};
}

QVariantMap guardState(const QByteArray &xml)
{
    const auto l = leaves(xml, QStringLiteral("PtzGuard"));
    const int enable = toInt(l.value(QStringLiteral("benable")));
    const int timeout = toInt(l.value(QStringLiteral("timeout")));
    if (enable < 0 && timeout < 0)
        return {};
    return {{QStringLiteral("PtzGuard"),
             QVariantMap{{QStringLiteral("benable"), qMax(0, enable)},
                         {QStringLiteral("timeout"), timeout < 0 ? 60 : timeout},
                         {QStringLiteral("bexistPos"),
                          qMax(0, toInt(l.value(QStringLiteral("bexistPos")), 0))}}}};
}

} // namespace rl::bcptz
