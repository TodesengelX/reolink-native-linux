// Focus settings: the "Focus Settings" group on the PTZ settings page, its
// three rows and their wire formats. Sources cited in BaichuanPtz.h.
#include "BaichuanPtz.h"

#include <QStringList>
#include <QXmlStreamReader>

namespace rl::bcptz {

namespace {

QByteArray open(const char *element)
{
    return QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<")
        + element + QByteArrayLiteral(" version=\"1.1\">\n");
}

QByteArray close(const char *element)
{
    return QByteArrayLiteral("</") + element + QByteArrayLiteral(">\n</body>\n");
}

QByteArray leaf(const char *tag, const QByteArray &value)
{
    return '<' + QByteArray(tag) + '>' + value + "</" + QByteArray(tag) + ">\n";
}

QByteArray leafF(const char *tag, double v)
{
    return leaf(tag, QString::asprintf("%e", v).toLatin1());
}

// The text of each leaf, by name (any root); "range." prefixes the children
// of <range>. The first of a name wins.
QHash<QString, QString> leaves(const QByteArray &xml)
{
    QHash<QString, QString> out;
    QXmlStreamReader r(xml);
    QStringList stack;
    QString text;
    bool leafOpen = false;
    while (!r.atEnd()) {
        switch (r.readNext()) {
        case QXmlStreamReader::StartElement:
            stack.append(r.name().toString());
            text.clear();
            leafOpen = true;
            break;
        case QXmlStreamReader::Characters:
            if (leafOpen)
                text += r.text();
            break;
        case QXmlStreamReader::EndElement:
            if (leafOpen && !stack.isEmpty()) {
                const QString name = stack.last();
                const bool inRange = stack.size() > 1 && stack.at(stack.size() - 2) == QLatin1String("range");
                const QString key = inRange ? QStringLiteral("range.") + name : name;
                if (!out.contains(key))
                    out.insert(key, text.trimmed());
            }
            leafOpen = false;
            if (!stack.isEmpty())
                stack.removeLast();
            break;
        default:
            break;
        }
    }
    return out;
}

} // namespace

FocusAbilities focusAbilities(const QHash<QString, int> &item)
{
    FocusAbilities out;
    const quint32 control = quint32(item.value(QStringLiteral("ptzControl"), 0));
    out.autoFocus = item.value(QStringLiteral("autoFocus"), 0) == 1;
    const QString lens0 = QStringLiteral("@sub0.ptzControl");
    const quint32 first = item.contains(lens0) ? quint32(item.value(lens0)) : control;
    out.defaultMode = (first >> 14) & 1;
    out.algorithm = (control >> 10) & 1;
    return out;
}

void applyFocusAbilities(const QHash<QString, int> &item, api::ChannelCaps &caps)
{
    const FocusAbilities f = focusAbilities(item);
    caps.autoFocus = caps.autoFocus || f.autoFocus;
    caps.focusDefaultMode = f.defaultMode;
    caps.focusAlgorithm = f.algorithm;
    caps.ptzManualFocus = (quint32(item.value(QStringLiteral("ptzControl"), 0)) >> 14) & 1;
    caps.ptzRoiConfig = (quint32(item.value(QStringLiteral("ptzControl"), 0)) >> 13) & 1;
    // Byte +2 of <ptzControl>, bit 3.
    caps.ptzZoomMultiple = (quint32(item.value(QStringLiteral("ptzControl"), 0)) >> 19) & 1;
    // The channel's own record, = <ptzControl> bit 12 (no pan/tilt check).
    caps.trackShelter = (quint32(item.value(QStringLiteral("ptzControl"), 0)) >> 12) & 1;
}

QByteArray manualFocusXml(double x, double y)
{
    return open("manualFocus") + leafF("xpos", x) + leafF("ypos", y) + leafF("height", 0)
           + leafF("width", 0) + close("manualFocus");
}

AfMode parseAfMode(const QByteArray &xml)
{
    AfMode m;
    const auto l = leaves(xml);
    if (!l.contains(QStringLiteral("mode")))
        return m;
    m.ok = true;
    // "global" -> 0, "center" -> 1 (case-blind).
    m.mode = l.value(QStringLiteral("mode")).compare(QLatin1String("center"), Qt::CaseInsensitive) == 0 ? 1 : 0;
    m.centerRatio = l.value(QStringLiteral("centerRatio")).toDouble();
    m.manualHeightRatio = l.value(QStringLiteral("manualHightRatio")).toDouble();
    m.manualWidthRatio = l.value(QStringLiteral("manualWidthRatio")).toDouble();
    m.rangeMin = l.value(QStringLiteral("range.min")).toDouble();
    m.rangeMax = l.value(QStringLiteral("range.max")).toDouble();
    return m;
}

QByteArray afModeXml(const AfMode &m)
{
    return open("afMode") + leaf("mode", m.mode == 0 ? "global" : "center")
           + leafF("centerRatio", m.centerRatio) + leafF("manualHightRatio", m.manualHeightRatio)
           + leafF("manualWidthRatio", m.manualWidthRatio) + close("afMode");
}

std::optional<bool> parseAutoFocusEnabled(const QByteArray &xml)
{
    const auto l = leaves(xml);
    if (!l.contains(QStringLiteral("disable")))
        return std::nullopt;
    return l.value(QStringLiteral("disable")).toInt() == 0;
}

QByteArray autoFocusXml(int channel, bool enable)
{
    return open("AutoFocus") + leaf("channelId", QByteArray::number(channel))
           + leaf("disable", enable ? "0" : "1") + close("AutoFocus");
}

std::optional<int> parseAfAlgorithm(const QByteArray &xml)
{
    const auto l = leaves(xml);
    if (!l.contains(QStringLiteral("algorithm")))
        return std::nullopt;
    return l.value(QStringLiteral("algorithm")).toInt();
}

QByteArray afAlgorithmXml(int channel, int algorithm)
{
    return open("afAlgorithm") + leaf("channelId", QByteArray::number(channel))
           + leaf("algorithm", QByteArray::number(algorithm)) + close("afAlgorithm");
}

} // namespace rl::bcptz
