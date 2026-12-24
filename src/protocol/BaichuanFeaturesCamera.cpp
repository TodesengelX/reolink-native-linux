#include "BaichuanFeaturesInternal.h"

#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QList>
#include <QMap>
#include <QTimeZone>
#include <QVariantList>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <QVector>

namespace rl::bcfeatures {
namespace detail {


// Parses `xml` and returns the first element named `root` (case-insensitive).
bool parseTree(const QByteArray &xml, QStringView root, Node *out)
{
    QXmlStreamReader r(xml);
    QList<Node> stack;
    while (!r.atEnd()) {
        const auto tok = r.readNext();
        if (tok == QXmlStreamReader::StartElement) {
            Node n;
            n.name = r.name().toString();
            stack.append(n);
        } else if (tok == QXmlStreamReader::Characters) {
            if (!stack.isEmpty())
                stack.last().text += r.text();
        } else if (tok == QXmlStreamReader::EndElement) {
            if (stack.isEmpty())
                continue;
            Node done = stack.takeLast();
            // The outermost match only: <Shelter> configs nest <Shelter> items.
            bool nested = false;
            for (const Node &anc : stack)
                nested = nested || anc.name.compare(root, Qt::CaseInsensitive) == 0;
            if (!nested && done.name.compare(root, Qt::CaseInsensitive) == 0) {
                *out = done;
                return true;
            }
            if (!stack.isEmpty())
                stack.last().children.append(done);
        }
    }
    return false;
}

QString esc(const QString &s)
{
    return s.toHtmlEscaped();
}

// Every request body goes out as an XML document with a <body> root; the bare
// element is refused with status 400.
QByteArray wrap(const QByteArray &element)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>" + element + "</body>\n";
}

QByteArray el(const char *name, qint64 v)
{
    return QByteArray("<") + name + ">" + QByteArray::number(v) + "</" + name + ">";
}

QByteArray el(const char *name, const QString &v)
{
    return QByteArray("<") + name + ">" + esc(v).toUtf8() + "</" + name + ">";
}

// ---- Day/night threshold (cmd 296 read, 297 write) ------------------------
// Request, element for element.
//   <DayNightThreshold
//   version="1.1"><channelId/><threshold>default|custom|schedule
//   </threshold><thresholdVal><cur/></thresholdVal>[<schedule><dayStartHour/>
//   <dayStartMinute/><nightStartHour/><nightStartMinute/></schedule>] The
//   schedule block is sent only when the config carries one. Replies add
//   <stat> (day|night, the camera's current state),
//   <thresholdVal><min/><max/> and, on models that offer them, <modeRange>
//   and <schedule>.

const QStringList kThresholdModes = {QStringLiteral("default"), QStringLiteral("custom"),
                                     QStringLiteral("schedule")};

QStringList listFrom(const Node &n)
{
    QStringList out;
    if (!n.children.isEmpty()) {
        for (const Node &c : n.children) {
            const QString t = c.text.trimmed();
            out << (t.isEmpty() ? c.name : t);
        }
    } else {
        for (const QString &p : n.text.split(QLatin1Char(','), Qt::SkipEmptyParts))
            out << p.trimmed();
    }
    return out;
}

// ---- Privacy masks (cmd 52 read, 53 write) --------------------------------
// Each coordinate is one 32-bit value: (value << 16) | reference, where the
// reference is the width (for topLeftX/width) or height (topLeftY/height) of
// the frame the rectangle was drawn on; the camera scales it to its own
// resolution. The editor's size is the reference and a mask with no area is
// all zeroes. Request.
//   <Shelter version="1.1"><logicChannel/><channelId/><enable/><ShelterList>
//   <Shelter><id/><enable/>[<topLeftX/><topLeftY/><width/><height/>]</Shelter>…
//   </ShelterList><trackEnable/><trackShelterList><trackShelter><name/><enable/>
//   <topLeftX/><topLeftY/><width/><height/><pPos/><tPos/><zPos/></trackShelter>…
//   </trackShelterList></Shelter> Replies list masks under <shelterList>
//   (lower case).
// The SET writer then emits exactly min <Shelter> slots, id = index: enable 1
// plus the packed rectangle when width and height are both non-zero,
// otherwise <enable>0. So with no <maxNum> an empty <ShelterList> is sent.


// The editor's own on-screen size is the reference; any size works, since the
// camera only uses the ratio. Ours when the caller gives none.
constexpr int kRefW = 1280;
constexpr int kRefH = 720;

struct Packed {
    int value = 0;
    int ref = 0;
};

Packed unpack(qint64 raw)
{
    if (raw >= 0x10000)
        return {int(raw >> 16), int(raw & 0xffff)};
    return {int(raw), 0};
}

qint64 pack(int value, int ref)
{
    return (qint64(value) << 16) | (ref & 0xffff);
}

double frac(const Packed &p, int fallbackRef)
{
    const int ref = p.ref > 0 ? p.ref : fallbackRef;
    return ref > 0 ? double(p.value) / ref : 0.0;
}

} // namespace detail

QVariantMap parseDayNightThreshold(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"DayNightThreshold", &n))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("mode"), n.str(u"threshold"));
    m.insert(QStringLiteral("state"), n.str(u"stat"));
    if (const Node *tv = n.child(u"thresholdVal")) {
        m.insert(QStringLiteral("min"), tv->num(u"min", 0));
        m.insert(QStringLiteral("max"), tv->num(u"max", 100));
        m.insert(QStringLiteral("cur"), tv->num(u"cur", 50));
    }
    QStringList modes;
    if (const Node *mr = n.child(u"modeRange"))
        modes = listFrom(*mr);
    if (modes.isEmpty())
        modes = {QStringLiteral("default"), QStringLiteral("custom")};
    m.insert(QStringLiteral("modes"), modes);
    if (const Node *s = n.child(u"schedule")) {
        QVariantMap sch;
        for (const char *k : {"dayStartHour", "dayStartMinute", "nightStartHour", "nightStartMinute"})
            sch.insert(QString::fromLatin1(k), s->num(QString::fromLatin1(k)));
        m.insert(QStringLiteral("schedule"), sch);
    }
    return m;
}

QByteArray buildDayNightThreshold(int channel, const QVariantMap &v)
{
    QString mode = v.value(QStringLiteral("mode")).toString();
    if (!kThresholdModes.contains(mode))
        mode = QStringLiteral("default");
    QByteArray x = "<DayNightThreshold version=\"1.1\">";
    x += el("channelId", channel);
    x += el("threshold", mode);
    x += "<thresholdVal>" + el("cur", v.value(QStringLiteral("cur"), 50).toLongLong()) + "</thresholdVal>";
    const QVariantMap sch = v.value(QStringLiteral("schedule")).toMap();
    if (!sch.isEmpty()) {
        x += "<schedule>";
        for (const char *k : {"dayStartHour", "dayStartMinute", "nightStartHour", "nightStartMinute"})
            x += el(k, sch.value(QString::fromLatin1(k)).toLongLong());
        x += "</schedule>";
    }
    x += "</DayNightThreshold>";
    return wrap(x);
}

QVariantMap parseShelter(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"Shelter", &n))
        return {};
    if (!n.child(u"channelId") && !n.child(u"shelterList"))
        return {};
    QVariantMap m;
    const bool enable = n.num(u"enable") != 0;
    const bool track = n.num(u"trackEnable") != 0;
    m.insert(QStringLiteral("mode"), track ? QStringLiteral("track")
                                           : enable ? QStringLiteral("normal")
                                                    : QStringLiteral("disable"));
    m.insert(QStringLiteral("logicChannel"), n.num(u"logicChannel"));
    m.insert(QStringLiteral("maxNum"), n.num(u"maxNum", 0));
    // range.separateCfg.shelter: each lens has its own masks.
    const Node *sep = n.child(u"separateCfg");
    m.insert(QStringLiteral("separate"), sep && sep->num(u"shelter") != 0);
    // range.mode is disable + normal, and track only when the track-shelter
    // ability says so (not from this reply), so not listed here.
    m.insert(QStringLiteral("modes"), QStringList{QStringLiteral("disable"), QStringLiteral("normal")});

    QVariantList masks;
    if (const Node *list = n.child(u"shelterList")) {
        for (const Node &it : list->children) {
            const Packed x = unpack(it.num(u"topLeftX")), y = unpack(it.num(u"topLeftY"));
            const Packed w = unpack(it.num(u"width")), h = unpack(it.num(u"height"));
            if (w.value <= 0 || h.value <= 0)
                continue;
            QVariantMap r;
            r.insert(QStringLiteral("x"), frac(x, w.ref));
            r.insert(QStringLiteral("y"), frac(y, h.ref));
            r.insert(QStringLiteral("w"), frac(w, x.ref));
            r.insert(QStringLiteral("h"), frac(h, y.ref));
            masks << r;
        }
    }
    m.insert(QStringLiteral("masks"), masks);

    // PTZ "track" masks (enable, layer, color, topLeftX/Y, width, height,
    // pPos, tPos, zPos). The raw fields are kept so a save echoes them
    // exactly; 0 when the reply has none.
    m.insert(QStringLiteral("maxTrackNum"), n.num(u"maxTrackShelterNum", 0));
    QVariantList tracks;
    if (const Node *list = n.child(u"trackShelterList")) {
        for (const Node &it : list->children) {
            QVariantMap t;
            for (const Node &c : it.children) {
                if (c.name == QLatin1String("name"))
                    t.insert(c.name, c.text.trimmed());
                else
                    t.insert(c.name, c.text.trimmed().toLongLong());
            }
            const Packed x = unpack(it.num(u"topLeftX")), y = unpack(it.num(u"topLeftY"));
            const Packed w = unpack(it.num(u"width")), h = unpack(it.num(u"height"));
            t.insert(QStringLiteral("x"), frac(x, w.ref));
            t.insert(QStringLiteral("y"), frac(y, h.ref));
            t.insert(QStringLiteral("w"), frac(w, x.ref));
            t.insert(QStringLiteral("h"), frac(h, y.ref));
            t.insert(QStringLiteral("valid"), x.value || y.value || w.value || h.value);
            tracks << t;
        }
    }
    m.insert(QStringLiteral("trackMasks"), tracks);
    return m;
}

namespace {
// One <trackShelter>'s rectangle: the raw packed values when the entry came
// from the camera, else packed from its fractions on the given reference.
void trackRect(const QVariantMap &t, int refW, int refH, qint64 out[4])
{
    if (t.contains(QStringLiteral("topLeftX"))) {
        out[0] = t.value(QStringLiteral("topLeftX")).toLongLong();
        out[1] = t.value(QStringLiteral("topLeftY")).toLongLong();
        out[2] = t.value(QStringLiteral("width")).toLongLong();
        out[3] = t.value(QStringLiteral("height")).toLongLong();
        return;
    }
    auto clamp01 = [](double d) { return d < 0 ? 0.0 : d > 1 ? 1.0 : d; };
    const double fx = clamp01(t.value(QStringLiteral("x")).toDouble());
    const double fy = clamp01(t.value(QStringLiteral("y")).toDouble());
    const double fw = qMin(clamp01(t.value(QStringLiteral("w")).toDouble()), 1 - fx);
    const double fh = qMin(clamp01(t.value(QStringLiteral("h")).toDouble()), 1 - fy);
    const int pw = int(std::lround(fw * refW)), ph = int(std::lround(fh * refH));
    const bool valid = pw > 0 && ph > 0;
    const int rw = valid ? refW : 0, rh = valid ? refH : 0;
    out[0] = pack(valid ? int(std::lround(fx * refW)) : 0, rw);
    out[1] = pack(valid ? int(std::lround(fy * refH)) : 0, rh);
    out[2] = pack(valid ? pw : 0, rw);
    out[3] = pack(valid ? ph : 0, rh);
}
} // namespace

QByteArray trackAreaBody(const QVariantMap &t)
{
    // 's cmd-545 writer: <trackShelter version="1.1"> pPos, tPos, zPos, then
    // the packed rectangle; no channel tag (the channel rides in the header).
    qint64 r[4];
    trackRect(t, kRefW, kRefH, r);
    QByteArray x = "<trackShelter version=\"1.1\">";
    for (const char *k : {"pPos", "tPos", "zPos"})
        x += el(k, t.value(QString::fromLatin1(k)).toLongLong());
    x += el("topLeftX", r[0]) + el("topLeftY", r[1]) + el("width", r[2]) + el("height", r[3]);
    x += "</trackShelter>";
    return wrap(x);
}

QByteArray buildShelter(int channel, const QVariantMap &v)
{
    const QString mode = v.value(QStringLiteral("mode")).toString();
    QByteArray x = "<Shelter version=\"1.1\">";
    x += el("logicChannel", v.value(QStringLiteral("logicChannel")).toLongLong());
    x += el("channelId", channel);
    x += el("enable", mode == QLatin1String("normal") ? 1 : 0);
    x += "<ShelterList>";
    const QVariantList masks = v.value(QStringLiteral("masks")).toList();
    const int slotCount = qBound(0, v.value(QStringLiteral("maxNum"), 0).toInt(), kWriterSlotCap);
    const int refW = qBound(1, v.value(QStringLiteral("refW"), kRefW).toInt(), 0xffff);
    const int refH = qBound(1, v.value(QStringLiteral("refH"), kRefH).toInt(), 0xffff);
    for (int id = 0; id < slotCount; ++id) {
        const QVariantMap r = id < masks.size() ? masks.at(id).toMap() : QVariantMap();
        auto clamp01 = [](double d) { return d < 0 ? 0.0 : d > 1 ? 1.0 : d; };
        const double fx = clamp01(r.value(QStringLiteral("x")).toDouble());
        const double fy = clamp01(r.value(QStringLiteral("y")).toDouble());
        double fw = clamp01(r.value(QStringLiteral("w")).toDouble());
        double fh = clamp01(r.value(QStringLiteral("h")).toDouble());
        // Keep the rectangle inside the frame.
        if (fx + fw > 1)
            fw = 1 - fx;
        if (fy + fh > 1)
            fh = 1 - fy;
        const int px = int(std::lround(fx * refW)), py = int(std::lround(fy * refH));
        const int pw = int(std::lround(fw * refW)), ph = int(std::lround(fh * refH));
        x += "<Shelter>";
        x += el("id", id);
        if (pw > 0 && ph > 0) {
            x += el("enable", 1);
            x += el("topLeftX", pack(px, refW));
            x += el("topLeftY", pack(py, refH));
            x += el("width", pack(pw, refW));
            x += el("height", pack(ph, refH));
        } else {
            x += el("enable", 0);
        }
        x += "</Shelter>";
    }
    x += "</ShelterList>";
    x += el("trackEnable", mode == QLatin1String("track") ? 1 : 0);
    // The cmd-53 writer emits min <trackShelter> slots, each with name,
    // enable, the packed rectangle, pPos, tPos, zPos; slots past the list are
    // zeroed.
    x += "<trackShelterList>";
    const QVariantList tracks = v.value(QStringLiteral("trackMasks")).toList();
    const int trackSlots = qBound(0, v.value(QStringLiteral("maxTrackNum"), 0).toInt(), kWriterSlotCap);
    for (int i = 0; i < trackSlots; ++i) {
        const QVariantMap t = i < tracks.size() ? tracks.at(i).toMap() : QVariantMap();
        qint64 r[4];
        trackRect(t, refW, refH, r);
        x += "<trackShelter>";
        x += el("name", t.value(QStringLiteral("name")).toString());
        x += el("enable", t.value(QStringLiteral("enable")).toLongLong() ? 1 : 0);
        x += el("topLeftX", r[0]) + el("topLeftY", r[1]) + el("width", r[2]) + el("height", r[3]);
        for (const char *k : {"pPos", "tPos", "zPos"})
            x += el(k, t.value(QString::fromLatin1(k)).toLongLong());
        x += "</trackShelter>";
    }
    x += "</trackShelterList>";
    x += "</Shelter>";
    return wrap(x);
}

//   request <NightVisionMode version="1.1"><mode/></NightVisionMode> (the
//   channel travels in the message header only); reply <mode/> and
//   <modeList><item/>…</modeList>, at most 8 items. Exactly the reply's
//   modeList is offered (range.mode). Known values: detect, fullColor,
//   infrared, custom.
QVariantMap parseNightVisionMode(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"NightVisionMode", &n))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("mode"), n.str(u"mode"));
    QStringList modes;
    if (const Node *list = n.child(u"modeList"))
        for (const Node &it : list->children)
            if (it.name.compare(QLatin1String("item"), Qt::CaseInsensitive) == 0 && modes.size() < 8)
                modes << it.text.trimmed();
    m.insert(QStringLiteral("modes"), modes);
    return m;
}

QByteArray buildNightVisionMode(int, const QVariantMap &v)
{
    QByteArray x = "<NightVisionMode version=\"1.1\">";
    x += el("mode", v.value(QStringLiteral("mode")).toString());
    x += "</NightVisionMode>";
    return wrap(x);
}

// Night vision scene (cmd 865/866): the light brightness, and in custom mode
// the picture (videoParamSet), for the default scene and the event-triggered
// ("detected") scene of one night vision mode.
//   GET body.
//     <NightVisionScene version="1.1"><mode/></NightVisionScene>
//   SET body.
//     <NightVisionScene version="1.1"><mode/><scene>
//       <defaultScene>[<videoParamSet/>]<lightBrightness><cur/></lightBrightness></defaultScene>
//       <detectedScene>…</detectedScene></scene></NightVisionScene>
//     videoParamSet goes out only when non-empty; filled only in custom mode.
//   reply: mode, and per scene videoParamSet and
//     lightBrightness cur/min/max. videoParamSet has the values nightBw and
//     nightColor (fixed, not from the reply).
namespace detail {

} // namespace detail

QVariantMap parseNightVisionScene(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"NightVisionScene", &n))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("mode"), n.str(u"mode"));
    const Node *scene = n.child(u"scene");
    for (const char *k : kScenes) {
        const QString key = QString::fromLatin1(k);
        const Node *sc = scene ? scene->child(key) : nullptr;
        if (!sc)
            continue;
        QVariantMap one;
        one.insert(QStringLiteral("videoParamSet"), sc->str(u"videoParamSet"));
        if (const Node *lb = sc->child(u"lightBrightness")) {
            one.insert(QStringLiteral("lightBrightness"), lb->num(u"cur"));
            one.insert(QStringLiteral("min"), lb->num(u"min"));
            one.insert(QStringLiteral("max"), lb->num(u"max"));
        }
        m.insert(key, one);
    }
    return m;
}

QByteArray queryNightVisionScene(int, const QVariantMap &args)
{
    QByteArray x = "<NightVisionScene version=\"1.1\">";
    x += el("mode", args.value(QStringLiteral("mode")).toString());
    x += "</NightVisionScene>";
    return wrap(x);
}

QByteArray buildNightVisionScene(int, const QVariantMap &v)
{
    const QString mode = v.value(QStringLiteral("mode")).toString();
    QByteArray x = "<NightVisionScene version=\"1.1\">";
    x += el("mode", mode);
    x += "<scene>";
    for (const char *k : kScenes) {
        const QVariantMap one = v.value(QString::fromLatin1(k)).toMap();
        x += QByteArray("<") + k + ">";
        const QString vps = one.value(QStringLiteral("videoParamSet")).toString();
        if (mode == QLatin1String("custom") && !vps.isEmpty())
            x += el("videoParamSet", vps);
        x += "<lightBrightness>" + el("cur", one.value(QStringLiteral("lightBrightness")).toLongLong())
             + "</lightBrightness>";
        x += QByteArray("</") + k + ">";
    }
    x += "</scene></NightVisionScene>";
    return wrap(x);
}

//   request <humanBlurCfg version="1.1"><enable/><current><width/><height/>
//     </current></humanBlurCfg> (channel in the header only).
//   reply <enable/>, <current><width/><height/></current> and
//     <options><item><width/><height/></item>…</options>, at most 8 items.
//     Supported only when range.options is non-empty; the mosaic size picker
//     offers exactly those options, labelled "W x H".
QVariantMap parseHumanBlur(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"humanBlurCfg", &n))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("enable"), n.num(u"enable") != 0);
    if (const Node *c = n.child(u"current")) {
        m.insert(QStringLiteral("width"), c->num(u"width"));
        m.insert(QStringLiteral("height"), c->num(u"height"));
    }
    QVariantList opts;
    if (const Node *list = n.child(u"options"))
        for (const Node &it : list->children)
            if (it.name.compare(QLatin1String("item"), Qt::CaseInsensitive) == 0 && opts.size() < 8)
                opts << QVariantMap{{QStringLiteral("width"), it.num(u"width")},
                                    {QStringLiteral("height"), it.num(u"height")}};
    m.insert(QStringLiteral("options"), opts);
    return m;
}

QByteArray buildHumanBlur(int, const QVariantMap &v)
{
    QByteArray x = "<humanBlurCfg version=\"1.1\">";
    x += el("enable", qint64(v.value(QStringLiteral("enable")).toBool() ? 1 : 0));
    x += "<current>" + el("width", v.value(QStringLiteral("width")).toLongLong())
         + el("height", v.value(QStringLiteral("height")).toLongLong()) + "</current>";
    x += "</humanBlurCfg>";
    return wrap(x);
}

//   reply <DoorbellLedRgbCfg><device/><LedNum/><ColorKey/><rgbArray>
//   request <DoorbellLedRgbCfg version="1.1"><ColorKey/><rgbArray><rgb
//           index="i">%u</rgb>… for i < LedNum, at most 19. A solid colour is
//           LedNum copies of one value with no ColorKey.
QVariantMap parseDoorbellLedRgb(const QByteArray &xml)
{
    QXmlStreamReader r(xml);
    bool found = false;
    QVariantMap m;
    QVariantList rgb;
    QMap<int, qint64> byIndex;
    while (!r.atEnd()) {
        if (r.readNext() != QXmlStreamReader::StartElement)
            continue;
        const auto n = r.name();
        if (n.compare(QLatin1String("DoorbellLedRgbCfg"), Qt::CaseInsensitive) == 0) {
            found = true;
        } else if (!found) {
            continue;
        } else if (n.compare(QLatin1String("device"), Qt::CaseInsensitive) == 0) {
            m.insert(QStringLiteral("device"), r.readElementText().trimmed().toLongLong());
        } else if (n.compare(QLatin1String("LedNum"), Qt::CaseInsensitive) == 0) {
            m.insert(QStringLiteral("ledNum"), r.readElementText().trimmed().toLongLong());
        } else if (n.compare(QLatin1String("ColorKey"), Qt::CaseInsensitive) == 0) {
            m.insert(QStringLiteral("colorKey"), r.readElementText().trimmed());
        } else if (n.compare(QLatin1String("rgb"), Qt::CaseInsensitive) == 0) {
            bool ok = false;
            const int idx = r.attributes().value(QLatin1String("index")).toInt(&ok);
            const qint64 v = r.readElementText().trimmed().toLongLong();
            if (ok && idx >= 0 && idx <= 19)
                byIndex.insert(idx, v & 0xffffff);
        }
    }
    if (!found)
        return {};
    for (auto it = byIndex.cbegin(); it != byIndex.cend(); ++it)
        rgb << it.value();
    m.insert(QStringLiteral("rgbArray"), rgb);
    return m;
}

QByteArray buildDoorbellLedRgb(int, const QVariantMap &v)
{
    const QVariantList rgb = v.value(QStringLiteral("rgbArray")).toList();
    QByteArray x = "<DoorbellLedRgbCfg version=\"1.1\">";
    x += el("ColorKey", v.value(QStringLiteral("colorKey")).toString());
    x += "<rgbArray>";
    for (int i = 0; i < rgb.size() && i < 19; ++i)
        x += "<rgb index=\"" + QByteArray::number(i) + "\">"
             + QByteArray::number(quint32(rgb.at(i).toLongLong() & 0xffffff)) + "</rgb>";
    x += "</rgbArray></DoorbellLedRgbCfg>";
    return wrap(x);
}

bool doorbellLedRgbSupported(const QHash<QString, int> *a)
{
    return a && (quint32(leaf(a, QStringLiteral("ledCtrl"))) & (1u << 21));
}

// IR lights / status LED / doorbell lights (cmd 208 read / 209 write). The
// reply's read-only tags are never sent back.
QVariantMap parseLedState(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"LedState", &n))
        return {};
    QVariantMap m;
    for (const char *k : {"state", "supportBaby", "ledVersion", "lightState", "doorbellLightState",
                          "IRLedBrightness", "doorbellAbility", "IRLedAbility", "IRLedBrightMode"}) {
        const QString key = QString::fromLatin1(k);
        if (n.child(key))
            m.insert(key, n.str(key));
    }
    return m;
}

QByteArray buildLedState(int channel, const QVariantMap &v)
{
    QByteArray x = "<LedState version=\"1.1\">";
    if (channel >= 0)
        x += el("channelId", qint64(channel));
    for (const char *k : {"state", "lightState", "doorbellLightState"})
        if (v.contains(QString::fromLatin1(k)))
            x += el(k, v.value(QString::fromLatin1(k)).toString());
    if (v.contains(QStringLiteral("IRLedBrightness")))
        x += el("IRLedBrightness", v.value(QStringLiteral("IRLedBrightness")).toLongLong());
    if (v.contains(QStringLiteral("mode"))) {
        const qint64 mode = v.value(QStringLiteral("mode")).toLongLong();
        x += el("mode", mode);
        const QString level = v.value(QStringLiteral("IRLedBrightMode")).toString();
        if (mode == 1 && (level == QLatin1String("low") || level == QLatin1String("medium")
                          || level == QLatin1String("high")))
            x += el("IRLedBrightMode", level);
    }
    x += "</LedState>";
    return wrap(x);
}

// The tasks a scene can control on a camera (record, ftp, email, push, audio,
// linkage, speaker, track, light).
QVariantMap parseSceneMode(const QByteArray &xml)
{
    const QString id = firstLeaf(xml, QLatin1String("curSceneId"));
    const QString en = firstLeaf(xml, QLatin1String("enable"));
    if (id.isEmpty() && en.isEmpty())
        return {};
    QStringList tasks, iot;
    for (const QString &t : firstLeaf(xml, QLatin1String("ipcTask")).split(u',', Qt::SkipEmptyParts))
        tasks << t.trimmed();
    for (const QString &t : firstLeaf(xml, QLatin1String("iotTask")).split(u',', Qt::SkipEmptyParts))
        iot << t.trimmed();
    // the JSON leaves them out when still -1, and range.supportKeyEnable /
    // supportEnterPrivateMode = "not -1".
    const QString key = firstLeaf(xml, QLatin1String("keyEnable"));
    const QString priv = firstLeaf(xml, QLatin1String("enterPrivateMode"));
    const int keyV = key.isEmpty() ? -1 : key.toInt(), privV = priv.isEmpty() ? -1 : priv.toInt();
    return {{QStringLiteral("enable"), en.toInt() != 0},
            {QStringLiteral("curSceneId"), id.toInt()},
            {QStringLiteral("baby"), en.toInt() != 0 && id.toInt() == 250},
            {QStringLiteral("ipcTask"), tasks},
            {QStringLiteral("iotTask"), iot},
            {QStringLiteral("keyEnable"), keyV},
            {QStringLiteral("enterPrivateMode"), privV},
            {QStringLiteral("supportKeyEnable"), keyV != -1},
            {QStringLiteral("supportEnterPrivateMode"), privV != -1}};
}

// ability.value.sceneMode.ver: the host record's <sceneModeCfg> bit 0; tells
// a standalone camera from a Home Hub one; anything else (NVR channels) never
// uses scene tasks.
bool sceneModeSupported(const QHash<QString, int> *a)
{
    return a && (a->value(QStringLiteral("sceneModeCfg")) & 1);
}

QVariantMap sceneModeRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    // Never set, so the Baby scene stays hidden.
    return {{QStringLiteral("supportSchedule"), ((a->value(QStringLiteral("sceneModeCfg")) >> 1) & 1) != 0},
            {QStringLiteral("supportSceneScheduleV2"), ((a->value(QStringLiteral("sceneModeCfg")) >> 2) & 1) != 0},
            {QStringLiteral("ipc"), isIpc(a)},
            {QStringLiteral("hub"), a->value(kDeviceTypeKey) == 13}};
}

// One entry per <ipc> element, entry i = the <switch> of the element whose
// <chn> is i, else 0.
QVariantMap parseSceneStatus(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"sceneCfg", &n))
        return {};
    QList<QPair<int, int>> ipc;
    int iot = 0;
    for (const Node &c : n.children) {
        if (c.name.compare(u"ipc", Qt::CaseInsensitive) == 0)
            ipc.append({int(c.num(u"chn", -1)), int(c.num(u"switch"))});
        else if (c.name.compare(u"iot", Qt::CaseInsensitive) == 0)
            ++iot;
    }
    // A 65th <ipc> or <iot> fails the read.
    if (ipc.size() > 64 || iot > 64)
        return {};
    QVariantList tasks;
    for (int i = 0; i < ipc.size(); ++i) {
        int v = 0;
        for (const auto &e : ipc)
            if (e.first == i) {
                v = e.second;
                break;
            }
        tasks.append(v);
    }
    return {{QStringLiteral("valid"), n.num(u"valid") != 0},
            {QStringLiteral("id"), int(n.num(u"id"))},
            {QStringLiteral("name"), n.str(u"name")},
            {QStringLiteral("ipcTask"), tasks}};
}

// ---- On-screen text (OSD), cmd 44 read / cmd 45 write ---------------------
// The reply's <OsdChannelName> (name, enable, topLeftX, topLeftY, enBgcolor,
// enWatermark, WMXPos, WMYPos) and <OsdDatetime> (enable, topLeftX, topLeftY,
// width, height, language) are copied as plain ints. Positions are's codes,
// x,y: 1,1 top left, 65537,1 top center, 65536,1 top right, 1,65536 /
// 65537,65536 / 65536,65536 the bottom row, 0,0 hidden. The write sends both
// elements in this order; Name, enable, topLeftX, topLeftY, enBgcolor,
// enWatermark, then the time's enable, topLeftX, topLeftY and language (0 =
// Chinese, else English). WMXPos/WMYPos and the time's width/height are never
// written.
QVariantMap parseOsd(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    const Node *nm = body.child(u"OsdChannelName");
    const Node *tm = body.child(u"OsdDatetime");
    if (!nm && !tm)
        return {};
    QVariantMap m;
    if (nm) {
        m.insert(QStringLiteral("name"), nm->str(u"name"));
        m.insert(QStringLiteral("nameEnable"), nm->num(u"enable") != 0);
        m.insert(QStringLiteral("nameX"), nm->num(u"topLeftX"));
        m.insert(QStringLiteral("nameY"), nm->num(u"topLeftY"));
        if (nm->child(u"enBgcolor"))
            m.insert(QStringLiteral("bgColor"), nm->num(u"enBgcolor"));
        if (nm->child(u"enWatermark"))
            m.insert(QStringLiteral("watermark"), nm->num(u"enWatermark"));
    }
    if (tm) {
        m.insert(QStringLiteral("timeEnable"), tm->num(u"enable") != 0);
        m.insert(QStringLiteral("timeX"), tm->num(u"topLeftX"));
        m.insert(QStringLiteral("timeY"), tm->num(u"topLeftY"));
        m.insert(QStringLiteral("language"), tm->str(u"language", QStringLiteral("English")));
    }
    return m;
}

QByteArray buildOsd(int channel, const QVariantMap &v)
{
    auto n = [&](const char *k) { return v.value(QString::fromLatin1(k)).toLongLong(); };
    auto b = [&](const char *k) { return qint64(v.value(QString::fromLatin1(k)).toBool() ? 1 : 0); };
    QByteArray x = "<OsdChannelName version=\"1.1\">";
    x += el("channelId", qint64(channel));
    x += el("name", v.value(QStringLiteral("name")).toString());
    x += el("enable", b("nameEnable")) + el("topLeftX", n("nameX")) + el("topLeftY", n("nameY"));
    x += el("enBgcolor", n("bgColor")) + el("enWatermark", n("watermark"));
    x += "</OsdChannelName><OsdDatetime version=\"1.1\">";
    x += el("channelId", qint64(channel));
    x += el("enable", b("timeEnable")) + el("topLeftX", n("timeX")) + el("topLeftY", n("timeY"));
    const QString lang = v.value(QStringLiteral("language")).toString();
    x += el("language", lang.compare(QLatin1String("Chinese"), Qt::CaseInsensitive) == 0
                            ? QStringLiteral("Chinese") : QStringLiteral("English"));
    x += "</OsdDatetime>";
    return wrap(x);
}

// ---- Default picture settings (Display -> More, "Restore Default Value")
// ----
// The reply is the same <VideoInput> + <InputAdvanceCfg> pair as cmd 26
// (probed on the RLN8-410 12-09), flattened like the cmd-26 settings ("leaf"
// and "parent/leaf").
QVariantMap parseIspDefaults(const QByteArray &xml)
{
    if (!xml.contains("<VideoInput") && !xml.contains("<InputAdvanceCfg"))
        return {};
    QVariantMap m;
    QXmlStreamReader r(xml);
    QStringList stack;
    while (!r.atEnd()) {
        const auto t = r.readNext();
        if (t == QXmlStreamReader::StartElement) {
            stack.append(r.name().toString());
        } else if (t == QXmlStreamReader::EndElement) {
            if (!stack.isEmpty())
                stack.removeLast();
        } else if (t == QXmlStreamReader::Characters && !r.isWhitespace() && !stack.isEmpty()) {
            const QString v = r.text().toString();
            if (!m.contains(stack.last()))
                m.insert(stack.last(), v);
            if (stack.size() >= 2) {
                const QString path = stack.at(stack.size() - 2) + QLatin1Char('/') + stack.last();
                if (!m.contains(path))
                    m.insert(path, v);
            }
            if (stack.size() >= 3) {
                const QString path = stack.at(stack.size() - 3) + QLatin1Char('/')
                                     + stack.at(stack.size() - 2) + QLatin1Char('/') + stack.last();
                if (!m.contains(path))
                    m.insert(path, v);
            }
        }
    }
    return r.hasError() ? QVariantMap() : m;
}

// Ability flags the Display -> More screens read that aren't in the reply.
// Each reads one bit of the channel block's word, <newIspCfg>, when it is
// listed
//   1 anti-flicker, 2 exposure, 3 white balance, 4 backlight, 5 3D DNR, 6
//   mirror, 7 flip, 8 brightness, 9 contrast, 10 saturation, 11 tint, 12
//   sharpness, 17 binning. Not listed: the getters fall back to the/ pair
//   (taken here as <ispCfg>), and with neither listed answer "supported"
//   unless the device is a DVR or BASE. ispBits = -1 means "no word listed":
//   every item counts as supported.
// Then swaps the gain/shutter range sliders for the shutter-level list.
QVariantMap ispDefaultsRange(const QHash<QString, int> *a)
{
    bool newListed = false, oldListed = false;
    const int nw = a ? leaf(a, QStringLiteral("newIspCfg"), &newListed) : 0;
    const int old = a ? leaf(a, QStringLiteral("ispCfg"), &oldListed) : 0;
    QVariantMap r;
    r.insert(QStringLiteral("ispBits"), newListed ? qint64(quint32(nw)) : oldListed ? qint64(quint32(old)) : qint64(-1));
    r.insert(QStringLiteral("ifttt"), linkageIpcSupported(a));
    return r;
}

} // namespace rl::bcfeatures

namespace rl::bcfeatures {
using namespace detail;

// ---- Scene picture settings -----------------------------------------------
// With a scene, which is sent as cmd 26
//   <VideoInput version="1.1"><channelId/>[<videoParamSet/>]<bright/>
//   <contrast/><saturation/><hue/><sharpen/></VideoInput> videoParamSet goes
//   out when set; nothing is written without one.
QVariantMap parseIspScene(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"VideoInput", &n))
        return {};
    const QString scene = n.str(u"videoParamSet");
    if (scene.isEmpty())
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("videoParamSet"), scene);
    for (const char *k : {"bright", "contrast", "saturation", "hue", "sharpen"})
        m.insert(QString::fromLatin1(k), n.num(QString::fromLatin1(k), 128));
    return m;
}

QByteArray queryIspScene(int, const QVariantMap &args)
{
    return wrap("<VideoInput>"
                + el("videoParamSet", args.value(QStringLiteral("videoParamSet")).toString())
                + "</VideoInput>");
}

QByteArray buildIspScene(int channel, const QVariantMap &v)
{
    QByteArray x = "<VideoInput version=\"1.1\">";
    x += el("channelId", qint64(channel));
    x += el("videoParamSet", v.value(QStringLiteral("videoParamSet")).toString());
    for (const char *k : {"bright", "contrast", "saturation", "hue", "sharpen"})
        x += el(k, v.value(QString::fromLatin1(k), 128).toLongLong());
    x += "</VideoInput>";
    return wrap(x);
}

} // namespace rl::bcfeatures
