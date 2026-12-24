// Detection page features.
// mdSens (cmd 46 read / 47 write, <MD>): the motion sensitivity in either of
// the two shapes the device can send, the old motion switch and the old
// motion schedule. imageDetect (cmd 299 read / 300 write,
// <AiCfg><imageStatusDetect>): the Display page's Image Error Alert switch.

#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
namespace detail {
namespace {

// The app shows every motion sensitivity as 51 minus the wire value,
// both ways; range.sens is the constant {sensitivity {min 1, max 50}, maxNum
// 4}.
constexpr int kMdFlip = 51;
constexpr int kNewSensMax = 4;

// The <MD> element as the device sent it, kept so a write changes only the
// blocks the user edited (the cmd-47 body otherwise echoes the device's own).
QByteArray mdElement(const QByteArray &xml)
{
    const int a = xml.indexOf("<MD");
    const int b = xml.lastIndexOf("</MD>");
    if (a < 0 || b < a)
        return {};
    return xml.mid(a, b + 5 - a);
}

// Replaces the first <tag>…</tag> (or <tag/>, <tag />) in x with
// <tag>inner</tag>. False when there is none.
bool replaceElement(QByteArray *x, const QByteArray &tag, const QByteArray &inner)
{
    const QByteArray open = "<" + tag + ">";
    const QByteArray close = "</" + tag + ">";
    int a = x->indexOf(open);
    // A self-closed one first, if it comes before any open one.
    for (const QByteArray &self : {QByteArray("<" + tag + "/>"), QByteArray("<" + tag + " />")}) {
        const int s = x->indexOf(self);
        if (s >= 0 && (a < 0 || s < a)) {
            x->replace(s, self.size(), open + inner + close);
            return true;
        }
    }
    if (a < 0)
        return false;
    const int b = x->indexOf(close, a + open.size());
    if (b < 0)
        return false;
    x->replace(a + open.size(), b - a - open.size(), inner);
    return true;
}

int flip(qint64 v)
{
    return kMdFlip - int(v);
}

// <timeBlock> children with <enable>, <weekDay>, <beginHour>, <endHour> (0 <=
// begin <= end <= 23); an enabled block sets those hours of that day.
// Returned as 168 '0'/'1' chars, Sunday first.
QString mdTimeTable(const Node &list)
{
    QString cells(7 * 24, QLatin1Char('0'));
    for (const Node &tb : list.children) {
        if (tb.name.compare(QLatin1String("timeBlock"), Qt::CaseInsensitive) != 0
            || tb.num(u"enable") != 1)
            continue;
        int day = -1;
        for (int d = 0; d < 7; ++d)
            if (tb.str(u"weekDay").compare(QLatin1String(kWeekDays[d]), Qt::CaseInsensitive) == 0)
                day = d;
        const int begin = int(tb.num(u"beginHour", -1));
        const int end = int(tb.num(u"endHour", -1));
        if (day < 0 || begin < 0 || end > 23 || begin > end)
            continue;
        for (int h = begin; h <= end; ++h)
            cells[day * 24 + h] = QLatin1Char('1');
    }
    return cells;
}

QVariantMap sensItem(const Node &it, bool withPriority)
{
    QVariantMap m;
    if (withPriority)
        m.insert(QStringLiteral("priority"), it.num(u"priority"));
    m.insert(QStringLiteral("sensitivity"), flip(it.num(u"sensitivity")));
    m.insert(QStringLiteral("beginHour"), it.num(u"beginHour"));
    m.insert(QStringLiteral("beginMin"), it.num(u"beginMinute"));
    m.insert(QStringLiteral("endHour"), it.num(u"endHour"));
    m.insert(QStringLiteral("endMin"), it.num(u"endMinute"));
    return m;
}

QByteArray timesXml(const QVariantMap &m)
{
    return el("beginHour", m.value(QStringLiteral("beginHour")).toLongLong())
           + el("beginMinute", m.value(QStringLiteral("beginMin")).toLongLong())
           + el("endHour", m.value(QStringLiteral("endHour")).toLongLong())
           + el("endMinute", m.value(QStringLiteral("endMin")).toLongLong());
}

int wireSens(const QVariant &v)
{
    return kMdFlip - qBound(1, v.toInt(), 50);
}

} // namespace

// Per day, alternating runs that cover hours 0-23; a run of set hours is a
// <timeBlock> with <enable>1</enable>, a run of clear hours one with
// <enable>0</enable>.
QByteArray mdTimeBlocks(const QString &cells)
{
    QByteArray b;
    for (int d = 0; d < 7; ++d) {
        int start = 0;
        for (int h = 1; h <= 24; ++h) {
            const bool on = cells.mid(d * 24 + start, 1) == QLatin1String("1");
            if (h < 24 && (cells.mid(d * 24 + h, 1) == QLatin1String("1")) == on)
                continue;
            b += "<timeBlock>" + el("enable", on ? 1 : 0)
                 + el("weekDay", QString::fromLatin1(kWeekDays[d])) + el("beginHour", start)
                 + el("endHour", h - 1) + "</timeBlock>";
            start = h;
        }
    }
    return b;
}
} // namespace detail

// Four <sensitivityInfo> {id sensitivity beginHour beginMinute endHour
// endMinute}, <sensInfoNew> (new: <sensitivityDefault> and <sensInfoList> of
// <sensInfo> {priority sensitivity beginHour beginMinute endHour endMinute})
// and <timeBlockList>.
QVariantMap parseMdSens(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"MD", &n))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("raw"), QString::fromUtf8(mdElement(xml)));
    m.insert(QStringLiteral("enable"), n.num(u"enable") != 0);
    QString mode;
    if (const Node *nw = n.child(u"sensInfoNew")) {
        mode = QStringLiteral("new");
        m.insert(QStringLiteral("sensDef"), flip(nw->num(u"sensitivityDefault", 41)));
        QVariantList items;
        if (const Node *list = nw->child(u"sensInfoList"))
            for (const Node &it : list->children)
                if (it.name.compare(QLatin1String("sensInfo"), Qt::CaseInsensitive) == 0
                    && items.size() < kNewSensMax)
                    items << sensItem(it, true);
        m.insert(QStringLiteral("sens"), items);
    } else if (const Node *old = n.child(u"sensitivityInfoList")) {
        QVariantList segs;
        for (const Node &it : old->children)
            if (it.name.compare(QLatin1String("sensitivityInfo"), Qt::CaseInsensitive) == 0)
                segs << sensItem(it, false);
        if (!segs.isEmpty())
            mode = QStringLiteral("old");
        m.insert(QStringLiteral("segments"), segs);
    }
    m.insert(QStringLiteral("mode"), mode);
    if (const Node *tb = n.child(u"timeBlockList"))
        m.insert(QStringLiteral("timeTable"), mdTimeTable(*tb));
    m.insert(QStringLiteral("maxNum"), kNewSensMax);
    return m;
}

//   new: <sensInfoNew><sensitivityDefault/><sensInfoList>{<sensInfo>
//        <priority/><sensitivity/><beginHour/><beginMinute/><endHour/>
//        <endMinute/></sensInfo> per enabled
//        slot}</sensInfoList></sensInfoNew>
//   old: <sensitivityInfoList>{<sensitivityInfo><id/><sensitivity/>
//        <beginHour/><beginMinute/><endHour/><endMinute/>} x4 plus <enable>
//        and <timeBlockList>. A block is rebuilt only when its value differs
//        from what the device sent, so nothing else changes.
QByteArray buildMdSens(int, const QVariantMap &v)
{
    QByteArray x = v.value(QStringLiteral("raw")).toString().toUtf8();
    if (x.isEmpty())
        return {};
    const QVariantMap was = parseMdSens(wrap(x));
    auto changed = [&](const char *k) {
        const QString key = QString::fromLatin1(k);
        return v.contains(key) && v.value(key) != was.value(key);
    };
    if (changed("enable")) {
        // The first <enable> is <MD>'s own (separateCfg and the sensitivity
        // blocks hold none, the time blocks come after it).
        replaceElement(&x, "enable", QByteArray::number(v.value(QStringLiteral("enable")).toBool() ? 1 : 0));
    }
    const QString mode = was.value(QStringLiteral("mode")).toString();
    if (mode == QLatin1String("new") && (changed("sensDef") || changed("sens"))) {
        QByteArray inner = el("sensitivityDefault", wireSens(v.value(QStringLiteral("sensDef"))));
        inner += "<sensInfoList>";
        const QVariantList items = v.value(QStringLiteral("sens")).toList();
        for (int i = 0; i < items.size() && i < kNewSensMax; ++i) {
            const QVariantMap it = items.at(i).toMap();
            inner += "<sensInfo>" + el("priority", it.value(QStringLiteral("priority")).toLongLong())
                     + el("sensitivity", wireSens(it.value(QStringLiteral("sensitivity")))) + timesXml(it)
                     + "</sensInfo>";
        }
        inner += "</sensInfoList>";
        replaceElement(&x, "sensInfoNew", inner);
    } else if (mode == QLatin1String("old") && changed("segments")) {
        QByteArray inner;
        const QVariantList segs = v.value(QStringLiteral("segments")).toList();
        for (int i = 0; i < segs.size(); ++i) {
            const QVariantMap s = segs.at(i).toMap();
            inner += "<sensitivityInfo>" + el("id", i)
                     + el("sensitivity", wireSens(s.value(QStringLiteral("sensitivity")))) + timesXml(s)
                     + "</sensitivityInfo>";
        }
        replaceElement(&x, "sensitivityInfoList", inner);
    }
    if (changed("timeTable"))
        replaceElement(&x, "timeBlockList", mdTimeBlocks(v.value(QStringLiteral("timeTable")).toString()));
    return wrap(x);
}

// Only the tags the device sends are returned.
QVariantMap parseImageDetect(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"AiCfg", &n))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("imageDetectEnable"), false);
    if (const Node *d = n.child(u"imageStatusDetect"))
        for (const char *k : {"imageDetectEnable", "glareEnable", "exposeEnable", "binoDiffEnable"})
            if (d->child(QString::fromLatin1(k)))
                m.insert(QString::fromLatin1(k), d->num(QString::fromLatin1(k)) != 0);
    return m;
}

// The switch sets imageDetectEnable and, where supported, glareEnable /
// exposeEnable / binoDiffEnable to the same value. Only <imageStatusDetect>
// goes out here. The whole AiCfg value is sent; the device's other AI fields
// are left out of this body (untested on hardware: no owned camera has
// <imageDetectVersion>).
QByteArray buildImageDetect(int channel, const QVariantMap &v)
{
    QByteArray x = "<AiCfg version=\"1.1\">" + el("channelId", channel) + "<imageStatusDetect>";
    for (const char *k : {"imageDetectEnable", "glareEnable", "exposeEnable", "binoDiffEnable"})
        if (v.contains(QString::fromLatin1(k)))
            x += el(k, v.value(QString::fromLatin1(k)).toBool() ? 1 : 0);
    x += "</imageStatusDetect></AiCfg>";
    return wrap(x);
}

// Channel ability (cmd-199 <imageDetectVersion>) bit 0
bool imageDetectSupported(const QHash<QString, int> *a)
{
    return (leaf(a, QStringLiteral("imageDetectVersion")) & 0x1) != 0;
}

QVariantMap imageDetectRange(const QHash<QString, int> *a)
{
    const int v = leaf(a, QStringLiteral("imageDetectVersion"));
    return {{QStringLiteral("supportGlareDetectLevel"), (v & 0x2) != 0},
            {QStringLiteral("supportExposeDetectLevel"), (v & 0x4) != 0},
            {QStringLiteral("supportBinoDiffDetectLevel"), (v & 0x8) != 0}};
}

// cmd 299 <AiCfg> sound / cry detection: <cryDetectAbility> and
// <cryDetectLevel> are ints; <soundDetect><modelVersion> (64 chars) and
// <labelList> whose <id> children (up to 40) are the chosen sound labels.
QVariantMap parseSoundDetect(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"AiCfg", &n))
        return {};
    QVariantMap m;
    const int ability = int(n.num(u"cryDetectAbility"));
    m.insert(QStringLiteral("cryAbility"), ability);
    if (ability != 0)
        m.insert(QStringLiteral("level"), int(n.num(u"cryDetectLevel")));
    QString model;
    QStringList labels;
    if (const Node *d = n.child(u"soundDetect")) {
        model = d->str(u"modelVersion");
        if (const Node *l = d->child(u"labelList"))
            for (const Node &c : l->children)
                if (c.name.compare(u"id", Qt::CaseInsensitive) == 0 && labels.size() < 40)
                    labels << c.text.trimmed();
    }
    m.insert(QStringLiteral("modelVersion"), model);
    m.insert(QStringLiteral("labels"), labels);
    return m;
}

// As with imageDetect, only that field goes out. The label list is a separate
// write (cmd 765 <aiModelLabelList>) whose <content> is base64 of each
// label's entry in Reolink's cloud catalogue; with no such catalogue offline,
// labels are shown read-only.
QByteArray buildSoundDetect(int channel, const QVariantMap &v)
{
    return wrap("<AiCfg version=\"1.1\">" + el("channelId", channel)
                + el("cryDetectLevel", qBound(1, v.value(QStringLiteral("level")).toInt(), 5))
                + "</AiCfg>");
}

// ---- YOLO-World detection (the "large model" AI) --------------------------
// Channels whose cmd-199 <aitype> has bit 23 keep their AI sensitivity, alarm
// delay and object size in one document per lens instead of the per-type cmd
// 342/343 AiDetectCfg: cmd 628 read, cmd 629 write. Which patch one type and
// write the whole list back. Detection zones stay on the motion area (cmd 47)
// with no cmd-345 copy.
// Up to 32 <YoloWorldCfg> with <type> (78 chars),
// <detectCfg><sensitivity/><stayTime/> ints and
// <minTargetHeight/><minTargetWidth/><maxTargetHeight/><maxTargetWidth/>
// floats, <labelNum>, <labelList><id/> (up to 40); <detectArea><width/>
// (1-155) <height/> (1-100) <area/> (base64 bit grid); <separateCfg>
// <targetSize/>; <yoloVersion/> (64 chars); <supportLabel/>. Sensitivity
// 0-100, stayTime 0-8.
namespace {
const Node *yoloContainer(const QByteArray &xml, Node *body)
{
    if (!parseTree(xml, u"body", body))
        return nullptr;
    if (body->child(u"YoloWorldCfg"))
        return body;
    for (const Node &c : body->children)
        if (c.child(u"YoloWorldCfg") || c.child(u"detectArea"))
            return &c;
    return nullptr;
}
const char *const kYoloFloatKeys[] = {"minTargetHeight", "minTargetWidth", "maxTargetHeight",
                                      "maxTargetWidth"};
} // namespace

QVariantMap parseYoloWorld(const QByteArray &xml)
{
    Node body;
    const Node *n = yoloContainer(xml, &body);
    if (!n)
        return {};
    QVariantList items;
    for (const Node &c : n->children) {
        if (c.name.compare(u"YoloWorldCfg", Qt::CaseInsensitive) != 0 || items.size() >= 32)
            continue;
        QVariantMap it;
        it.insert(QStringLiteral("type"), c.str(u"type"));
        if (const Node *d = c.child(u"detectCfg")) {
            it.insert(QStringLiteral("sensitivity"), int(d->num(u"sensitivity")));
            it.insert(QStringLiteral("stayTime"), int(d->num(u"stayTime")));
            for (const char *k : kYoloFloatKeys)
                it.insert(QString::fromLatin1(k), d->str(QString::fromLatin1(k)).toDouble());
        }
        QStringList labels;
        if (const Node *l = c.child(u"labelList"))
            for (const Node &id : l->children)
                if (id.name.compare(u"id", Qt::CaseInsensitive) == 0 && labels.size() < 40)
                    labels << id.text.trimmed();
        it.insert(QStringLiteral("labels"), labels);
        items << it;
    }
    QVariantMap m;
    m.insert(QStringLiteral("items"), items);
    if (const Node *a = n->child(u"detectArea")) {
        m.insert(QStringLiteral("width"), int(a->num(u"width")));
        m.insert(QStringLiteral("height"), int(a->num(u"height")));
        m.insert(QStringLiteral("area"), a->str(u"area"));
    }
    const Node *sep = n->child(u"separateCfg");
    m.insert(QStringLiteral("targetSizeSeparate"), sep && sep->num(u"targetSize") == 1);
    m.insert(QStringLiteral("yoloVersion"), n->str(u"yoloVersion"));
    m.insert(QStringLiteral("supportLabel"), n->num(u"supportLabel") != 0);
    m.insert(QStringLiteral("range"), QVariantMap{{QStringLiteral("sensitivityMin"), 0},
                                                  {QStringLiteral("sensitivityMax"), 100},
                                                  {QStringLiteral("stayTimeMin"), 0},
                                                  {QStringLiteral("stayTimeMax"), 8}});
    return m;
}

// A type the camera didn't list is left out, as those setters skip it.
QVariantList yoloPatched(const QVariantMap &v)
{
    QVariantList items = v.value(QStringLiteral("items")).toList();
    const QVariantList patch = v.value(QStringLiteral("patch")).toList();
    for (const QVariant &pv : patch) {
        const QVariantMap p = pv.toMap();
        const QString type = p.value(QStringLiteral("type")).toString();
        for (QVariant &iv : items) {
            QVariantMap it = iv.toMap();
            if (it.value(QStringLiteral("type")).toString() != type)
                continue;
            for (auto k = p.constBegin(); k != p.constEnd(); ++k)
                if (k.key() != QLatin1String("type"))
                    it.insert(k.key(), k.value());
            iv = it;
        }
    }
    return items;
}

// <YoloWorldCfgList version="1.1"> with each
// <YoloWorldCfg><type/><detectCfg><sensitivity/>
// <stayTime/><minTargetHeight/><minTargetWidth/><maxTargetHeight/>
// <maxTargetWidth/></detectCfg></YoloWorldCfg>, then <detectArea><height/>
// <width/><area/></detectArea> (area only when width x height <= 17999 and
// the grid encodes). Labels, separateCfg and the version aren't written.
// Floats go out as "%e". The area is the read's base64 grid passed through:
// the same bit packing both ways.
QByteArray buildYoloWorld(int, const QVariantMap &v)
{
    QByteArray x = "<YoloWorldCfgList version=\"1.1\">";
    for (const QVariant &iv : yoloPatched(v)) {
        const QVariantMap it = iv.toMap();
        x += "<YoloWorldCfg>" + el("type", it.value(QStringLiteral("type")).toString()) + "<detectCfg>"
             + el("sensitivity", qBound(0, it.value(QStringLiteral("sensitivity")).toInt(), 100))
             + el("stayTime", qBound(0, it.value(QStringLiteral("stayTime")).toInt(), 8));
        for (const char *k : kYoloFloatKeys)
            x += QByteArray("<") + k + ">"
                 + QString::asprintf("%e", qBound(0.0, it.value(QString::fromLatin1(k)).toDouble(), 1.0)).toLatin1()
                 + "</" + k + ">";
        x += "</detectCfg></YoloWorldCfg>";
    }
    const int w = v.value(QStringLiteral("width")).toInt();
    const int h = v.value(QStringLiteral("height")).toInt();
    x += "<detectArea>" + el("height", qint64(h)) + el("width", qint64(w));
    const QString area = v.value(QStringLiteral("area")).toString();
    if (w * h <= 17999 && !area.isEmpty())
        x += el("area", area);
    x += "</detectArea></YoloWorldCfgList>";
    return wrap(x);
}

bool yoloWorldSupported(const QHash<QString, int> *a)
{
    return a && ((quint32(leaf(a, QStringLiteral("aitype"))) >> 23) & 1u);
}

} // namespace rl::bcfeatures
