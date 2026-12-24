#include "BaichuanFeaturesInternal.h"

// Customer Flow Analysis, three applications: Heatmap (switch + channel list),
// People
// Counting (flowCrossCfg) and Zone Crowd Monitoring (flowRegionCfg).
// The GETs carry no body (size 0).
// - Channel: 0 for a lone camera, -1 for the NVR / hub itself, written into
// <channelId>. The heatmap is always the host's (channel -1); its gate is the
// host's <heatMapAbility>.
// flowCrossCfg request:
//   <flowCrossCfg version="1.1"><channelId/><op>add|delete|modify|switch</op>
//   [<enable/> with switch only] up to 3 <flowCrossItem>: <location/><index/>
//   <name/> (31 chars) <aiType/> ("," joined, none when empty)
//   <startTime/><endTime/><uploadEnable/><uploadInterval/><osdEnable/>
//   <osdTypeMap/><direction>anticlockwise|clockwise</direction>
//   <uploadType>realTime|timer</uploadType> <crossPointList> and
//   <areaPointList>, each up to 8 <point><x/><y/></point> ("%e" floats).
//   Reply: <channelId/><maxNum/>
//   <areaPointMinNum/><areaPointMaxNum/><crossPointMaxNum/><crossPointMinNum/>
//   <enable/>, the items, and <defConfig><flowCrossItem> (upload and OSD
//   fields). aiType also takes "dog" / "cat" as dog_cat. flowRegionCfg
//   request: the same with <enableMap/> (switch only) and <flowRegionItem>:
//   location index name aiType startTime endTime <delayTime/> uploadEnable
//   uploadInterval osdEnable osdTypeMap uploadType <pointList/>
//   <regionAlarm><enable/><type>population|areaRatio|
//   stayDuration</type><countThreshold><level/></countThreshold>
//   <dutyThreshold><level/>...<durationThreshold><level/>...</regionAlarm>.
//   Reply adds <pointMinNum/> <pointMaxNum/>. startHour / endHour go out as
//   startTime / endTime. HeatmapEnableCfg: <mainEnable/> <enableBitmap/>
//   ("%lld", a 64-bit channel bitmap). flowDataDelete:
//   <channelId/><indexMap/><type>cross|
//   region|osdCross|osdRegion</type>; only type and channel are sent.

namespace rl::bcfeatures {
using namespace detail;

namespace {

QStringList parseFlowAiType(const QString &s)
{
    QStringList out;
    const QStringList parts = s.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const char *t : kSmartAiTypes)
        for (const QString &p0 : parts) {
            const QString p = p0.trimmed();
            const bool dogCat = QLatin1String(t) == QLatin1String("dog_cat")
                                && (p.compare(QLatin1String("dog"), Qt::CaseInsensitive) == 0
                                    || p.compare(QLatin1String("cat"), Qt::CaseInsensitive) == 0);
            if (dogCat || p.compare(QLatin1String(t), Qt::CaseInsensitive) == 0) {
                out << QString::fromLatin1(t);
                break;
            }
        }
    return out;
}

// The fields both item kinds share, in the reply's names.
void parseFlowCommon(const Node &n, QVariantMap &it)
{
    it.insert(QStringLiteral("location"), n.num(u"location"));
    it.insert(QStringLiteral("index"), n.num(u"index"));
    it.insert(QStringLiteral("name"), n.str(u"name"));
    it.insert(QStringLiteral("aiType"), parseFlowAiType(n.str(u"aiType")));
    it.insert(QStringLiteral("startHour"), n.num(u"startTime"));
    it.insert(QStringLiteral("endHour"), n.num(u"endTime"));
    it.insert(QStringLiteral("uploadEnable"), n.num(u"uploadEnable"));
    it.insert(QStringLiteral("uploadType"), n.str(u"uploadType"));
    it.insert(QStringLiteral("uploadInterval"), n.num(u"uploadInterval"));
    it.insert(QStringLiteral("osdEnable"), n.num(u"osdEnable"));
    it.insert(QStringLiteral("osdTypeMap"), n.num(u"osdTypeMap"));
}

QVariantMap parseCrossItem(const Node &n)
{
    QVariantMap it;
    parseFlowCommon(n, it);
    it.insert(QStringLiteral("direction"), n.str(u"direction"));
    it.insert(QStringLiteral("crossPoints"), parsePoints(n.child(u"crossPointList")));
    it.insert(QStringLiteral("areaPoints"), parsePoints(n.child(u"areaPointList")));
    return it;
}

QVariantMap parseRegionItem(const Node &n)
{
    QVariantMap it;
    parseFlowCommon(n, it);
    it.insert(QStringLiteral("delayTime"), n.num(u"delayTime"));
    it.insert(QStringLiteral("points"), parsePoints(n.child(u"pointList")));
    QVariantMap ra;
    if (const Node *r = n.child(u"regionAlarm")) {
        ra.insert(QStringLiteral("enable"), r->num(u"enable"));
        ra.insert(QStringLiteral("type"), r->str(u"type"));
        auto level = [r](QStringView tag) {
            const Node *c = r->child(tag);
            return c ? c->num(u"level") : 0;
        };
        ra.insert(QStringLiteral("countThreshold"), level(u"countThreshold"));
        ra.insert(QStringLiteral("dutyThreshold"), level(u"dutyThreshold"));
        ra.insert(QStringLiteral("durationThreshold"), level(u"durationThreshold"));
    }
    it.insert(QStringLiteral("regionAlarm"), ra);
    return it;
}

template <typename F>
QVariantMap parseFlow(const QByteArray &xml, QStringView root, QLatin1String item, F parseItem,
                      std::initializer_list<const char *> header)
{
    Node r;
    if (!parseTree(xml, root, &r))
        return {};
    QVariantMap v;
    for (const char *h : header)
        v.insert(QString::fromLatin1(h), r.num(QString::fromLatin1(h)));
    QVariantList items;
    for (const Node &n : r.children)
        if (n.name.compare(item, Qt::CaseInsensitive) == 0 && items.size() < 3)
            items << parseItem(n);
    v.insert(QStringLiteral("items"), items);
    QVariantMap initial;
    if (const Node *d = r.child(u"defConfig"))
        for (const Node &n : d->children)
            if (n.name.compare(item, Qt::CaseInsensitive) == 0) {
                initial = parseItem(n);
                break;
            }
    v.insert(QStringLiteral("initial"), initial);
    return v;
}

QByteArray pointList(const char *tag, const QVariantList &pts)
{
    QByteArray x = QByteArray("<") + tag + ">";
    for (int i = 0; i < pts.size() && i < 8; ++i) {
        const QVariantMap p = pts.at(i).toMap();
        x += "<point>" + floatEl("x", p.value(QStringLiteral("x")).toDouble())
             + floatEl("y", p.value(QStringLiteral("y")).toDouble()) + "</point>";
    }
    return x + "</" + tag + ">";
}

qint64 num(const QVariantMap &m, const char *k) { return m.value(QString::fromLatin1(k)).toLongLong(); }

// The s2x writes direction / uploadType only for the two known values.
QByteArray enumEl(const char *tag, const QString &v, QLatin1String a, QLatin1String b)
{
    return v == a || v == b ? el(tag, v) : QByteArray();
}

QByteArray commonHead(const QVariantMap &it)
{
    return el("location", num(it, "location")) + el("index", num(it, "index"))
           + el("name", it.value(QStringLiteral("name")).toString().left(31))
           + el("aiType", aiTypeString(it.value(QStringLiteral("aiType")).toList()))
           + el("startTime", num(it, "startHour")) + el("endTime", num(it, "endHour"));
}

QByteArray commonTail(const QVariantMap &it)
{
    return el("uploadEnable", num(it, "uploadEnable")) + el("uploadInterval", num(it, "uploadInterval"))
           + el("osdEnable", num(it, "osdEnable")) + el("osdTypeMap", num(it, "osdTypeMap"));
}

QByteArray crossItem(const QVariantMap &it)
{
    return "<flowCrossItem>" + commonHead(it) + commonTail(it)
           + enumEl("direction", it.value(QStringLiteral("direction")).toString(), QLatin1String("anticlockwise"),
                    QLatin1String("clockwise"))
           + enumEl("uploadType", it.value(QStringLiteral("uploadType")).toString(), QLatin1String("realTime"),
                    QLatin1String("timer"))
           + pointList("crossPointList", it.value(QStringLiteral("crossPoints")).toList())
           + pointList("areaPointList", it.value(QStringLiteral("areaPoints")).toList()) + "</flowCrossItem>";
}

QByteArray regionItem(const QVariantMap &it)
{
    const QVariantMap ra = it.value(QStringLiteral("regionAlarm")).toMap();
    auto level = [&ra](const char *tag) {
        return QByteArray("<") + tag + ">" + el("level", num(ra, tag)) + "</" + tag + ">";
    };
    const QString type = ra.value(QStringLiteral("type")).toString();
    QByteArray alarm = "<regionAlarm>" + el("enable", num(ra, "enable"));
    if (type == QLatin1String("population") || type == QLatin1String("areaRatio")
        || type == QLatin1String("stayDuration"))
        alarm += el("type", type);
    alarm += level("countThreshold") + level("dutyThreshold") + level("durationThreshold") + "</regionAlarm>";
    return "<flowRegionItem>" + commonHead(it) + el("delayTime", num(it, "delayTime")) + commonTail(it)
           + enumEl("uploadType", it.value(QStringLiteral("uploadType")).toString(), QLatin1String("realTime"),
                    QLatin1String("timer"))
           + pointList("pointList", it.value(QStringLiteral("points")).toList()) + alarm + "</flowRegionItem>";
}

bool validOp(const QString &op)
{
    return op == QLatin1String("add") || op == QLatin1String("delete") || op == QLatin1String("modify")
           || op == QLatin1String("switch");
}

QByteArray buildCross(int channel, const QVariantMap &v)
{
    const QString op = v.value(QStringLiteral("op")).toString();
    if (!validOp(op))
        return {};
    QByteArray x = "<flowCrossCfg version=\"1.1\">" + el("channelId", channel) + el("op", op);
    if (op == QLatin1String("switch"))
        x += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    const QVariantMap it = v.value(QStringLiteral("item")).toMap();
    if (!it.isEmpty())
        x += crossItem(it);
    return wrap(x + "</flowCrossCfg>");
}

QByteArray buildRegion(int channel, const QVariantMap &v)
{
    const QString op = v.value(QStringLiteral("op")).toString();
    if (!validOp(op))
        return {};
    QByteArray x = "<flowRegionCfg version=\"1.1\">" + el("channelId", channel) + el("op", op);
    if (op == QLatin1String("switch"))
        x += el("enableMap", num(v, "enableMap"));
    const QVariantMap it = v.value(QStringLiteral("item")).toMap();
    if (!it.isEmpty())
        x += regionItem(it);
    return wrap(x + "</flowRegionCfg>");
}

QByteArray buildDelete(int channel, const QVariantMap &v)
{
    const QString t = v.value(QStringLiteral("type")).toString();
    if (t != QLatin1String("cross") && t != QLatin1String("region") && t != QLatin1String("osdCross")
        && t != QLatin1String("osdRegion"))
        return {};
    return wrap("<flowDataDelete version=\"1.1\">" + el("channelId", channel) + el("indexMap", num(v, "indexMap"))
                + el("type", t) + "</flowDataDelete>");
}

bool smartAiFlowBit(const QHash<QString, int> *a, int bit)
{
    if (!a)
        return false;
    bool listed = false;
    const quint32 v = quint32(leaf(a, QStringLiteral("smartAI"), &listed));
    return listed && ((v >> bit) & 1u);
}

} // namespace

QVariantMap parseFlowCross(const QByteArray &xml)
{
    QVariantMap v = parseFlow(xml, u"flowCrossCfg", QLatin1String("flowCrossItem"), &parseCrossItem,
                              {"channelId", "maxNum", "areaPointMinNum", "areaPointMaxNum", "crossPointMinNum",
                               "crossPointMaxNum", "enable"});
    if (!v.isEmpty())
        v.insert(QStringLiteral("enable"), v.value(QStringLiteral("enable")).toLongLong() != 0);
    return v;
}

QVariantMap parseFlowRegion(const QByteArray &xml)
{
    return parseFlow(xml, u"flowRegionCfg", QLatin1String("flowRegionItem"), &parseRegionItem,
                     {"channelId", "maxNum", "pointMinNum", "pointMaxNum", "enableMap"});
}

QByteArray buildFlowCross(int channel, const QVariantMap &v) { return buildCross(channel, v); }
QByteArray buildFlowRegion(int channel, const QVariantMap &v) { return buildRegion(channel, v); }
QByteArray buildFlowCrossHost(int, const QVariantMap &v) { return buildCross(-1, v); }
QByteArray buildFlowRegionHost(int, const QVariantMap &v) { return buildRegion(-1, v); }
// flowDataDelete has no read command; nothing to parse.
QVariantMap parseNothingFlow(const QByteArray &) { return {}; }
QByteArray buildFlowDataDelete(int channel, const QVariantMap &v) { return buildDelete(channel, v); }
QByteArray buildFlowDataDeleteHost(int, const QVariantMap &v) { return buildDelete(-1, v); }

bool flowCrossSupported(const QHash<QString, int> *a) { return smartAiFlowBit(a, 6); }
bool flowRegionSupported(const QHash<QString, int> *a) { return smartAiFlowBit(a, 7); }

QVariantMap parseHeatmapCfg(const QByteArray &xml)
{
    Node r;
    if (!parseTree(xml, u"HeatmapEnableCfg", &r))
        return {};
    return {{QStringLiteral("mainEnable"), r.num(u"mainEnable") != 0},
            {QStringLiteral("enableBitmap"), r.num(u"enableBitmap")}};
}

QByteArray buildHeatmapCfg(int, const QVariantMap &v)
{
    return wrap("<HeatmapEnableCfg version=\"1.1\">"
                + el("mainEnable", v.value(QStringLiteral("mainEnable")).toBool() ? 1 : 0)
                + el("enableBitmap", num(v, "enableBitmap")) + "</HeatmapEnableCfg>");
}

bool heatmapSupported(const QHash<QString, int> *a)
{
    return a && (quint32(leaf(a, QStringLiteral("heatMapAbility"))) >> 3) & 1u;
}

// at most 8 channels; the list is the device's channels, bit n = the n-th
// channel.
QVariantMap heatmapRange(const QHash<QString, int> *a)
{
    const int n = a ? a->value(kChannelNumKey) : 0;
    return {{QStringLiteral("maxChannels"), 8}, {QStringLiteral("channelNum"), n > 0 ? n : 1}};
}

bool flowReadBackMatches(const QString &feature, const QVariantMap &wanted, const QVariantMap &after)
{
    if (feature == QLatin1String("heatmapCfg"))
        return after.value(QStringLiteral("mainEnable")).toBool() == wanted.value(QStringLiteral("mainEnable")).toBool()
               && num(after, "enableBitmap") == num(wanted, "enableBitmap");
    const bool cross = feature.startsWith(QLatin1String("flowCross"));
    const QString op = wanted.value(QStringLiteral("op")).toString();
    if (op == QLatin1String("switch"))
        return cross ? after.value(QStringLiteral("enable")).toBool() == wanted.value(QStringLiteral("enable")).toBool()
                     : num(after, "enableMap") == num(wanted, "enableMap");
    // One rule per write: an added or changed rule is listed at its location
    // with the name asked for, a deleted one is gone.
    const QVariantMap want = wanted.value(QStringLiteral("item")).toMap();
    const qint64 loc = num(want, "location");
    for (const QVariant &i : after.value(QStringLiteral("items")).toList()) {
        const QVariantMap it = i.toMap();
        if (num(it, "location") != loc)
            continue;
        return op != QLatin1String("delete")
               && it.value(QStringLiteral("name")).toString() == want.value(QStringLiteral("name")).toString().left(31);
    }
    return op == QLatin1String("delete");
}

} // namespace rl::bcfeatures
