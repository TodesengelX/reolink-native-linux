#include <climits>
#include <iterator>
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
                    bool setPos, const QString &imageName, const FocusArea &area)
{
    const auto f = [](double v) { return QString::asprintf("%e", v).toLatin1(); };
    QByteArray tailFields = leaf("xpos", f(area.x)) + leaf("ypos", f(area.y))
                            + leaf("height", f(area.height)) + leaf("width", f(area.width));
    if (area.mode >= 0 && area.mode <= 2)
        tailFields += leaf("mode", area.mode == 0 ? "global" : area.mode == 1 ? "center" : "area");
    return head("PtzGuard") + leaf("channelId", QByteArray::number(channel))
           + leaf("benable", enable ? "1" : "0") + leaf("command", escaped(command))
           + leaf("timeout", QByteArray::number(qMax(1, timeoutSecs)))
           + leaf("needSetPos", setPos ? "1" : "0")
           + QByteArrayLiteral("<imageName>") + escaped(imageName) + QByteArrayLiteral("</imageName>\n")
           + tailFields + tail("PtzGuard");
}

bool lensTypeInfoSupported(const QHash<QString, int> &item, int lens)
{
    const QString own = QStringLiteral("@sub%1.newIspCfg").arg(lens);
    const QString key = lens >= 0 && item.contains(own) ? own : QStringLiteral("newIspCfg");
    return item.contains(key) && (quint32(item.value(key)) & (1u << 19));
}

int trackLimitLens(const QHash<QString, int> &item)
{
    auto bit13 = [&](const QString &key) {
        const int v = item.value(key, 0);
        return v > 0 && (quint32(v) & (1u << 13));
    };
    const int lenses = item.value(QStringLiteral("@subItems"), 0);
    // A lens record starts as a copy of the item (see lensTypeInfoSupported),
    // so a lens without its own <aitype> has the channel's. Records are kept
    // for lenses 0 and 1 only; a higher one reads the channel's.
    for (int lens = 0; lens < lenses; ++lens) {
        const QString own = QStringLiteral("@sub%1.aitype").arg(lens);
        if (bit13(lens < 2 && item.contains(own) ? own : QStringLiteral("aitype")))
            return lens;
    }
    if (lenses > 0)
        return -2;
    return bit13(QStringLiteral("aitype")) ? -1 : -2;
}

QString parseLensType(const QByteArray &xml)
{
    QXmlStreamReader r(xml);
    while (!r.atEnd()) {
        if (r.readNext() == QXmlStreamReader::StartElement && r.name() == QLatin1String("lensType"))
            return r.readElementText().trimmed();
    }
    return {};
}

QString effectiveLensType(const QString &type, int aiTypes)
{
    if (type == QLatin1String("telephoto") && aiTypes > 0 && (aiTypes & 0x80))
        return QStringLiteral("track");
    return type;
}

QHash<QString, int> parseAbilityHost(const QByteArray &xml)
{
    QHash<QString, int> out;
    QXmlStreamReader r(xml);
    int depth = 0;
    int supportDepth = 0;
    while (!r.atEnd()) {
        const auto token = r.readNext();
        if (token == QXmlStreamReader::StartElement) {
            ++depth;
            if (supportDepth == 0) {
                if (r.name().compare(QLatin1String("Support"), Qt::CaseInsensitive) == 0)
                    supportDepth = depth;
                continue;
            }
            if (depth != supportDepth + 1) { // inside an <item> or a nested block
                r.skipCurrentElement();
                --depth;
                continue;
            }
            const QString name = r.name().toString();
            if (name.compare(QLatin1String("IOTsupport"), Qt::CaseInsensitive) == 0) {
                // Smart Linking action abilities:
                // <IOTsupport><alertorLight><openClose>1</openClose>... kept
                // as "IOTsupport.<block>.<leaf>".
                while (r.readNextStartElement()) {
                    const QString block = r.name().toString();
                    while (r.readNextStartElement()) {
                        const QString leafName = r.name().toString();
                        bool ok = false;
                        const int v = r.readElementText(QXmlStreamReader::SkipChildElements).trimmed().toInt(&ok);
                        if (ok)
                            out.insert(QStringLiteral("IOTsupport.") + block + u'.' + leafName, v);
                    }
                }
                --depth;
                continue;
            }
            const QString text = r.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
            --depth;
            bool ok = false;
            const qint64 wide = text.toLongLong(&ok);
            if (ok && wide >= INT_MIN && wide <= qint64(UINT_MAX) && !out.contains(name))
                out.insert(name, int(quint32(wide)));
        } else if (token == QXmlStreamReader::EndElement) {
            if (depth == supportDepth)
                supportDepth = 0;
            --depth;
        }
    }
    return out;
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
                // Counted as "@subItems": a channel with two is a dual-lens
                // camera. Its leaves are that lens's (keyed by its chnID).
                const int index = current.value(QStringLiteral("@subItems"));
                current[QStringLiteral("@subItems")] = index + 1;
                QHash<QString, int> sub;
                while (r.readNextStartElement()) {
                    const QString name = r.name().toString();
                    const QString text = r.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                    bool ok = false;
                    const qint64 wide = text.toLongLong(&ok);
                    if (ok && wide >= INT_MIN && wide <= qint64(UINT_MAX) && !sub.contains(name))
                        sub.insert(name, int(quint32(wide)));
                }
                const int id = sub.value(QStringLiteral("chnID"), index);
                const QString prefix = QStringLiteral("@sub%1.").arg(id);
                for (auto it = sub.cbegin(); it != sub.cend(); ++it)
                    current.insert(prefix + it.key(), it.value());
                --depth;
                continue;
            }
            const QString name = r.name().toString();
            const QString text = r.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
            --depth;
            if (name == QLatin1String("channelType")) {
                static const char *const kTypes[] = {"ipc", "plug", "usb", "SD7", "Doorbell",
                                                     "B21", "fisheye_ipc", "repeater"};
                for (int i = 0; i < 8; ++i)
                    if (text.compare(QLatin1String(kTypes[i]), Qt::CaseInsensitive) == 0
                        && !current.contains(QStringLiteral("@channelType")))
                        current.insert(QStringLiteral("@channelType"), i);
                continue;
            }
            // Bitmask leaves (ispCfg…) can use bit 31: read as unsigned 32-bit.
            bool ok = false;
            const qint64 wide = text.toLongLong(&ok);
            if (!ok || wide < INT_MIN || wide > qint64(UINT_MAX))
                continue;
            const int v = int(quint32(wide));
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

bool isIpcHost(const QString &type, int channelNum)
{
    const QString t = type.toLower();
    if (t == QLatin1String("ipc") || t == QLatin1String("wifi_ipc") || t == QLatin1String("nxp_ipc")
        || t == QLatin1String("wifi_solo_ipc"))
        return true;
    if (t == QLatin1String("dvr") || t == QLatin1String("nvr") || t == QLatin1String("wifi_nvr")
        || t == QLatin1String("base"))
        return false;
    return channelNum == 1;
}

int secondLensChannel(const QString &type, int channelNum, const QHash<int, QHash<QString, int>> &items)
{
    if (channelNum != 2 || !isIpcHost(type, channelNum) || !items.contains(0) || !items.contains(1))
        return -1;
    for (const int ch : {0, 1})
        if (items.value(ch).value(QStringLiteral("@subItems"), 0) > 0)
            return -1; // its lenses share a channel, as behind an NVR
    return 1;
}

std::optional<api::LensPtz> ptzAbility(const QHash<QString, int> &a, const QString &prefix,
                                       const HostPtz &host)
{
    const auto key = [&prefix](const char *tag) { return prefix + QLatin1String(tag); };
    const int mode = host.ptzMode;
    const bool reported = a.contains(key("ptzType"));
    if (!reported && mode < 0)
        return std::nullopt;
    const int type = a.value(key("ptzType"));
    const int control = a.value(key("ptzControl"), 0);
    // A standalone camera's own ptzMode vetoes what its record claims.
    const bool ptVeto = host.isIpc && mode >= 0 && mode < 2;
    const bool modePt = (mode & ~1) == 2; // ptz or pt
    api::LensPtz l;
    if (reported) {
        l.pt = !ptVeto && type >= 2 && type <= 8;
        l.zoom = !(host.isIpc && mode == 0) && type >= 0 && type < 6 && ((0x36 >> type) & 1);
        l.speed = !ptVeto && (type == 2 || type == 4 || ((control >> 6) & 1));
    } else {
        l.pt = modePt;
        l.zoom = mode == 1 || mode == 2;
        l.speed = modePt;
    }
    l.preset = a.contains(key("ptzPreset")) ? (a.value(key("ptzPreset")) & 1)
                                            : (reported ? l.pt : modePt);
    l.patrol = a.contains(key("ptzPatrol")) ? (a.value(key("ptzPatrol")) & 1)
                                            : (reported ? l.pt : modePt);
    l.presetImage = l.preset && (a.value(key("ptzPreset"), 0) & 2)
                    && a.value(key("thumbnail"), a.value(QStringLiteral("thumbnail"), 0)) != 0;
    l.patrolSettings = l.patrol && (a.value(key("ptzPatrol"), 0) & 8);
    l.pinpoint = (control >> 15) & 1;
    l.manualFocus = (control >> 14) & 1;
    l.roiConfig = (control >> 13) & 1;
    l.zoomMultiple = (control >> 19) & 1;
    l.location3D = ((control >> 8) & 1) || ((a.value(QStringLiteral("ptzControl"), 0) >> 8) & 1);
    if (l.pt) {
        if ((control >> 11) & 1)
            l.direction = 192;
        else if ((control >> 1) & 1)
            l.direction = 201;
        else if ((control >> 16) & 1)
            l.direction = 9;
        else
            l.direction = 255;
    }
    return l;
}

QVector<api::LensPtz> lensPtzAbilities(const QHash<QString, int> &a, const HostPtz &host)
{
    QVector<api::LensPtz> out;
    const int n = a.value(QStringLiteral("@subItems"), 0);
    for (int i = 0; i < n; ++i) {
        auto l = ptzAbility(a, QStringLiteral("@sub%1.").arg(i), host);
        if (!l)
            return {};
        // Keeps records for lenses 0 and 1 only.
        if (i >= 2)
            l->roiConfig = false;
        out.append(*l);
    }
    return out;
}

void applyPtzAbilities(const QHash<QString, int> &a, api::ChannelCaps &caps, const HostPtz &host)
{
    caps.lensPtz = lensPtzAbilities(a, host);
    caps.hostIsIpc = host.isIpc;
    // <ptzPatrol> bit 4 of the channel's record or of a lens's; the status
    // bubble asks the channel and, for a dual-lens one, each lens.
    caps.ptzOneKeyCruise = false;
    for (auto it = a.cbegin(); it != a.cend(); ++it) {
        if ((it.key() == QLatin1String("ptzPatrol")
             || (it.key().startsWith(QLatin1String("@sub")) && it.key().endsWith(QLatin1String(".ptzPatrol"))))
            && (it.value() & 0x10))
            caps.ptzOneKeyCruise = true;
    }
    const auto l = ptzAbility(a, {}, host);
    if (!l || (!l->pt && !l->zoom))
        return;
    caps.ptz = true;
    caps.zoom = caps.zoom || l->zoom;
    caps.zoomFocusPos = caps.zoomFocusPos || l->zoom;
    caps.ptz3D = caps.ptz3D || (l->zoom && a.value(QStringLiteral("supportPtz3DLocation"), 0) > 0);
    // A dual-lens channel's own item speaks for the camera as a whole; its
    // lenses can each do more (the X16's item says ptzType 8, its PTZ lens 2).
    for (const api::LensPtz &lens : std::as_const(caps.lensPtz)) {
        caps.zoom = caps.zoom || lens.zoom;
        caps.zoomFocusPos = caps.zoomFocusPos || lens.zoom;
    }
    if (l->pt) {
        caps.ptzPreset = caps.ptzPreset || l->preset;
        caps.ptzPatrol = caps.ptzPatrol || l->patrol;
        caps.ptzPresetImage = caps.ptzPresetImage || l->presetImage;
        caps.ptzPatrolSettings = caps.ptzPatrolSettings || l->patrolSettings;
        caps.ptzSpeed = caps.ptzSpeed || l->speed;
        caps.ptzDirection = l->direction;
        caps.ptzDiagonal = l->direction == 255;
    }
    for (const api::LensPtz &lens : std::as_const(caps.lensPtz)) {
        caps.ptzPreset = caps.ptzPreset || lens.preset;
        caps.ptzPatrol = caps.ptzPatrol || lens.patrol;
        caps.ptzSpeed = caps.ptzSpeed || lens.speed;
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
        QString name, imageName;
        int mode = 0;
        double fx = 0, fy = 0, fw = 0, fh = 0;
        while (r.readNextStartElement()) {
            const auto n = r.name();
            if (n == QLatin1String("id"))
                id = toInt(r.readElementText().trimmed());
            else if (n == QLatin1String("name"))
                name = r.readElementText().trimmed();
            else if (n == QLatin1String("imageName"))
                imageName = r.readElementText().trimmed();
            else if (n == QLatin1String("mode"))
                mode = focusModeFromText(r.readElementText());
            else if (n == QLatin1String("xpos"))
                fx = r.readElementText().trimmed().toDouble();
            else if (n == QLatin1String("ypos"))
                fy = r.readElementText().trimmed().toDouble();
            else if (n == QLatin1String("width"))
                fw = r.readElementText().trimmed().toDouble();
            else if (n == QLatin1String("height"))
                fh = r.readElementText().trimmed().toDouble();
            else
                r.skipCurrentElement();
        }
        if (id >= 0)
            presets.append(QVariantMap{{QStringLiteral("id"), id},
                                       {QStringLiteral("name"), name},
                                       {QStringLiteral("imageName"), imageName},
                                       {QStringLiteral("enable"), 1},
                                       {QStringLiteral("focusMode"), mode},
                                       {QStringLiteral("focusX"), fx},
                                       {QStringLiteral("focusY"), fy},
                                       {QStringLiteral("focusWidth"), fw},
                                       {QStringLiteral("focusHeight"), fh}});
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
    // Also reads imageName, the focus rect and <mode> (global/center/area).
    return {{QStringLiteral("PtzGuard"),
             QVariantMap{{QStringLiteral("benable"), qMax(0, enable)},
                         {QStringLiteral("timeout"), timeout < 0 ? 60 : timeout},
                         // The native reply's <bvalid>; the HTTP API calls it
                         // bexistPos.
                         {QStringLiteral("bexistPos"),
                          qMax(0, toInt(l.value(QStringLiteral("bexistPos"),
                                                l.value(QStringLiteral("bvalid"))), 0))},
                         {QStringLiteral("imageName"), l.value(QStringLiteral("imageName")).trimmed()},
                         {QStringLiteral("focusMode"), focusModeFromText(l.value(QStringLiteral("mode")))},
                         {QStringLiteral("focusX"), l.value(QStringLiteral("xpos")).toDouble()},
                         {QStringLiteral("focusY"), l.value(QStringLiteral("ypos")).toDouble()},
                         {QStringLiteral("focusWidth"), l.value(QStringLiteral("width")).toDouble()},
                         {QStringLiteral("focusHeight"), l.value(QStringLiteral("height")).toDouble()}}}};
}

QVector<CoordinatePoint> parseCoordinatePoints(const QByteArray &xml)
{
    QVector<CoordinatePoint> out;
    QXmlStreamReader r(xml);
    bool inside = false;
    CoordinatePoint p;
    while (!r.atEnd()) {
        const auto token = r.readNext();
        if (token == QXmlStreamReader::StartElement) {
            if (r.name() == QLatin1String("coordinatePoint")) {
                inside = true;
                p = {};
                continue;
            }
            if (!inside)
                continue;
            const QString name = r.name().toString();
            const QString text = r.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
            // <channel> and <channelId> are one field.
            if (name.compare(QLatin1String("channelId"), Qt::CaseInsensitive) == 0
                || name.compare(QLatin1String("channel"), Qt::CaseInsensitive) == 0)
                p.channel = text.toInt();
            else if (name.compare(QLatin1String("subChannel"), Qt::CaseInsensitive) == 0)
                p.subChannel = text.toInt();
            else if (name.compare(QLatin1String("xpos"), Qt::CaseInsensitive) == 0)
                p.x = text.toDouble();
            else if (name.compare(QLatin1String("ypos"), Qt::CaseInsensitive) == 0)
                p.y = text.toDouble();
            else if (name.compare(QLatin1String("type"), Qt::CaseInsensitive) == 0)
                p.type = text.compare(QLatin1String("pinpoint"), Qt::CaseInsensitive) == 0 ? 1 : 0;
        } else if (token == QXmlStreamReader::EndElement && inside
                   && r.name() == QLatin1String("coordinatePoint")) {
            inside = false;
            if (p.channel >= 0)
                out.append(p);
        }
    }
    return out;
}

namespace {
// Strncasecmp over the device tag's own length, so a tag matches every name
// it begins.
bool sdkTag(QStringView name, QLatin1String tag)
{
    return !name.isEmpty() && tag.startsWith(name, Qt::CaseInsensitive);
}

// One <status> item: its fields, and its <subStatusList> items into `out`
// with their subChannel.
void readTaskItem(QXmlStreamReader &r, PtzTaskItem &item, QVector<PtzTaskItem> &out, bool top)
{
    while (r.readNextStartElement()) {
        const QString name = r.name().toString();
        if (top && sdkTag(name, QLatin1String("subStatusList"))) {
            while (r.readNextStartElement()) {
                if (!sdkTag(r.name(), QLatin1String("status"))) {
                    r.skipCurrentElement();
                    continue;
                }
                PtzTaskItem sub;
                sub.channel = item.channel;
                readTaskItem(r, sub, out, false);
                if (sub.channel < 0)
                    sub.channel = item.channel;
                out.append(sub);
            }
            continue;
        }
        const QString text = r.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
        if (sdkTag(name, QLatin1String("channelId")))
            item.channel = text.toInt();
        else if (sdkTag(name, QLatin1String("subChannel")))
            item.subChannel = text.toInt();
        else if (sdkTag(name, QLatin1String("deviceTaskStatus")))
            item.deviceStatus = qMax(0, ptzTaskFromWord(text));
        else if (sdkTag(name, QLatin1String("taskStatus")))
            item.taskStatus = qMax(0, ptzTaskFromWord(text));
    }
}
} // namespace

int ptzTaskFromWord(const QString &word)
{
    static const char *const kWords[] = {
        "none", "selfChecking", "panoramaSelfChecking", "panoramaGenerating", "manualPtz",
        "smartTracking", "autoPatrol", "cruisePointPatrol", "guarding", "focusing",
        "autoFocusing", "autoCalibration", "locked",
    };
    const QString w = word.trimmed();
    if (w.isEmpty())
        return TaskNone; // strncasecmp over no characters: the first word
    for (int i = 0; i < int(std::size(kWords)); ++i) {
        if (sdkTag(w, QLatin1String(kWords[i])))
            return i + 1;
    }
    return -1;
}

PtzTaskReport parsePtzTaskReport(const QByteArray &xml)
{
    PtzTaskReport out;
    QXmlStreamReader r(xml);
    if (!r.readNextStartElement())
        return out;
    // x2s gets the element under <body> (as cmd 723's coordinatePointList).
    if (r.name() == QLatin1String("body") && !r.readNextStartElement())
        return out;
    while (r.readNextStartElement()) {
        const QString name = r.name().toString();
        if (sdkTag(name, QLatin1String("statusList"))) {
            while (r.readNextStartElement()) {
                if (!sdkTag(r.name(), QLatin1String("status"))) {
                    r.skipCurrentElement();
                    continue;
                }
                PtzTaskItem item;
                QVector<PtzTaskItem> subs;
                readTaskItem(r, item, subs, true);
                item.subChannel = -1; // the list parser stores the item as the channel's
                if (item.deviceStatus || item.taskStatus)
                    out.items.append(item);
                out.items += subs;
            }
        } else if (sdkTag(name, QLatin1String("tag"))) {
            r.skipCurrentElement();
        } else if (sdkTag(name, QLatin1String("deviceTaskStatus"))
                   || sdkTag(name, QLatin1String("taskStatus"))) {
            out.deviceStatus = qMax(0, ptzTaskFromWord(r.readElementText().trimmed()));
        } else {
            r.skipCurrentElement();
        }
    }
    return out;
}

// ---- PTZ calibration ---------------------------------------------------------

namespace {
// The text of the first <tag> anywhere in the reply.
QHash<QString, QString> tagTexts(const QByteArray &xml, std::initializer_list<const char *> tags)
{
    QHash<QString, QString> out;
    QXmlStreamReader r(xml);
    while (!r.atEnd()) {
        if (r.readNext() != QXmlStreamReader::StartElement)
            continue;
        for (const char *tag : tags) {
            if (r.name() == QLatin1String(tag) && !out.contains(QLatin1String(tag))) {
                out.insert(QLatin1String(tag),
                           r.readElementText(QXmlStreamReader::SkipChildElements).trimmed());
                break;
            }
        }
    }
    return out;
}
} // namespace

CalibrationAbilities calibrationAbilities(const QHash<QString, int> &item,
                                          const QHash<QString, int> &host, bool hostIsIpc)
{
    CalibrationAbilities out;
    const quint32 control = quint32(item.value(QStringLiteral("ptzControl"), 0));
    out.selfTest = (control >> 3) & 1;
    out.posCalibration = (control >> 20) & 1;
    out.panoramaStitch = (control >> 18) & 1;
    const auto &adjustRecord = hostIsIpc ? host : item;
    out.autoCalibration = adjustRecord.value(QStringLiteral("ptAdjust"), 0) & 1;
    const int lenses = item.value(QStringLiteral("@subItems"), 0);
    for (int i = 0; i < lenses; ++i) {
        const QString own = QStringLiteral("@sub%1.ptzControl").arg(i);
        const quint32 c = item.contains(own) ? quint32(item.value(own)) : control;
        out.lensSelfTest.append((c >> 3) & 1);
        out.lensPosCalibration.append((c >> 20) & 1);
        out.lensPanoramaStitch.append((c >> 18) & 1);
    }
    return out;
}

void applyCalibrationAbilities(const QHash<QString, int> &item, const QHash<QString, int> &host,
                               bool hostIsIpc, api::ChannelCaps &caps)
{
    const CalibrationAbilities c = calibrationAbilities(item, host, hostIsIpc);
    caps.ptzSelfTest = c.selfTest;
    caps.ptzPosCalibration = c.posCalibration;
    caps.ptAutoCalibration = c.autoCalibration;
    caps.ptzPanoramaStitch = c.panoramaStitch;
    if (caps.lensPtz.size() == c.lensSelfTest.size()) {
        for (int i = 0; i < caps.lensPtz.size(); ++i) {
            caps.lensPtz[i].selfTest = c.lensSelfTest.at(i);
            caps.lensPtz[i].posCalibration = c.lensPosCalibration.at(i);
            caps.lensPtz[i].panoramaStitch = c.lensPanoramaStitch.at(i);
            caps.ptzPosCalibration = caps.ptzPosCalibration || c.lensPosCalibration.at(i);
        }
    }
}

QByteArray autoCalibControlXml(bool start)
{
    return head("PtAutoCalibCtrl") + leaf("action", start ? "start" : "stop")
           + tail("PtAutoCalibCtrl");
}

std::optional<bool> parseAutoCalibProcessing(const QByteArray &xml)
{
    const auto l = tagTexts(xml, { "status" });
    const auto it = l.constFind(QStringLiteral("status"));
    if (it == l.cend())
        return std::nullopt;
    return it->compare(QLatin1String("processing"), Qt::CaseInsensitive) == 0;
}

int AutoCalibProgress::percent() const
{
    if (total <= 0 || calibrated < 0)
        return -1;
    return qBound(0, qBound(0, calibrated, total) * 100 / total, 100);
}

AutoCalibProgress parseAutoCalibProgress(const QByteArray &xml)
{
    const auto l = tagTexts(xml, { "totalPointNum", "calibratedPointNum", "result", "failReason",
                                   "channelId" });
    AutoCalibProgress p;
    p.total = toInt(l.value(QStringLiteral("totalPointNum")));
    p.calibrated = toInt(l.value(QStringLiteral("calibratedPointNum")));
    const QString result = l.value(QStringLiteral("result")).toLower();
    if (result == QLatin1String("success") || result == QLatin1String("fail"))
        p.result = result;
    p.failReason = l.value(QStringLiteral("failReason"));
    p.channel = toInt(l.value(QStringLiteral("channelId")));
    return p;
}

int parseSelfTestState(const QByteArray &xml)
{
    return toInt(tagTexts(xml, { "testStat" }).value(QStringLiteral("testStat")));
}

PosCalibration parsePosCalibration(const QByteArray &xml)
{
    const auto l = tagTexts(xml, { "calibrated", "needRecalib" });
    return { toInt(l.value(QStringLiteral("calibrated"))),
             toInt(l.value(QStringLiteral("needRecalib"))) };
}

} // namespace rl::bcptz
