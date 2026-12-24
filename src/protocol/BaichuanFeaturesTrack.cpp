#include "BaichuanFeaturesInternal.h"

// Horizontal tracking range: the PTZ lens's left and right pan limits for AI
// auto tracking, each with a picture of the view at that end. Formats, cited
// per entry; replies checked read-only on an X16 behind an RLN8-410 (12-10).

namespace rl::bcfeatures {

using namespace detail;

// Reply of cmd 434: <trackLimit><channelId/><leftLimit/><leftImageName/>
// <rightLimit/><rightImageName/></trackLimit>. A limit below 0 is unset.
TrackLimit parseTrackLimit(const QByteArray &xml)
{
    TrackLimit t;
    Node n;
    if (!parseTree(xml, u"trackLimit", &n))
        return t;
    t.ok = true;
    t.left = int(n.num(u"leftLimit", -1));
    t.right = int(n.num(u"rightLimit", -1));
    t.leftImage = n.str(u"leftImageName");
    t.rightImage = n.str(u"rightImageName");
    return t;
}

// <trackLimit version="1.1"><channelId/><leftLimit/>
// <rightLimit/><leftImageName/><rightImageName/>.
QByteArray buildTrackLimit(int channel, const TrackLimit &t)
{
    QByteArray x = "<trackLimit version=\"1.1\">";
    x += el("channelId", qint64(channel)) + el("leftLimit", qint64(t.left))
         + el("rightLimit", qint64(t.right)) + el("leftImageName", t.leftImage)
         + el("rightImageName", t.rightImage);
    x += "</trackLimit>";
    return wrap(x);
}

// Reply of cmd 433:
// <ptzCurPos><pPos/><tPos/>[<zPos/><pMin/><pMax/><tMin/><tMax/>…]. The range
// screen keeps pPos. nullopt when absent.
std::optional<int> parsePtzPan(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"ptzCurPos", &n) || !n.child(u"pPos"))
        return std::nullopt;
    return int(n.num(u"pPos"));
}

QVariantMap parsePtzPosition(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"ptzCurPos", &n) || !n.child(u"pPos"))
        return {};
    return {{QStringLiteral("pPos"), n.num(u"pPos")},
            {QStringLiteral("tPos"), n.num(u"tPos")},
            {QStringLiteral("zPos"), n.num(u"zPos")}};
}

// Step 0 of cmd 420: <imageFileInfo
// version="1.1"><channelId/><fileSize/><imageName/>, plus <storageType/> and
// <delete>1</delete> only when the caller set them (path and size).
QByteArray importImageBody(int channel, qint64 fileSize, const QString &name)
{
    QByteArray x = "<imageFileInfo version=\"1.1\">";
    x += el("channelId", qint64(channel)) + el("fileSize", fileSize) + el("imageName", name);
    x += "</imageFileInfo>";
    return wrap(x);
}

// Request of cmd 421: <imageFileInfo
// version="1.1"><channelId/><imageName/>[<storageType/> when set].
// <channelId> only for a channel >= 0; a device-level export leaves it out.
QByteArray exportImageBody(int channel, const QString &name, const QString &storageType)
{
    QByteArray x = "<imageFileInfo version=\"1.1\">";
    if (channel >= 0)
        x += el("channelId", qint64(channel));
    x += el("imageName", name);
    if (!storageType.isEmpty())
        x += el("storageType", storageType);
    x += "</imageFileInfo>";
    return wrap(x);
}

// ---- AI auto-tracking settings --------------------------------------------
// Auto tracking (switch, type + priority order, method, schedule, object stops / disappears) reads and writes the channel's AiCfg (no <subChannel>) and, for the schedule, cmd
// 436 / 437.
// <AiCfg> with <smartTrack> (int), <smartTrackType> (a comma list parsed by
// name: people, vehicle, face, dog_cat, package, nonmotorveh,
// movementDetect), <smartTrackPT>, <smartTrackMode> (int), <trackMethod> (32
// chars), <smartTrackModeAbility> (bits), <smartTrackObjectDisappearDelay> /
// <smartTrackObjectStopDelay> (ints, -1 until the reply names them),
// <smartTrackVariant> (32 chars), <trackPriorities> / <supportPriorList>
// (<item> names: people 0, face 1, vehicle 2, animal 3, nonmotorveh 4; up to
// 5). Turns them into the page's value / range
//   value.smartTrack.enable <smartTrack> != 0, when the reply had it
//   value.smartTrack.type the type names, when <smartTrackType> was sent
//   value.smartTrack.mode none / onlyPt / onlyDigital / preferDigital /
//                            preferPt for 0..4 (else none), only when
//                            <smartTrackModeAbility> != 0
//                            (left out at -1), variant (sync | normal)
//                            bit 7): type (people <aitype> bit 1, vehicle bit
//                            2, named animal when <aiAnimalType> is set, else
//                            dogCat) when <smartTrackType> was sent; mode =
//                            none + onlyPt/onlyDigital/preferDigital/preferPt
//                            for <smartTrackModeAbility> bits 0..3;
//                            supportSchedule = <aitype> bit 14
//   <aitype> bit 21 Values here keep the wire's type names (dog_cat);
//   range.animalName says which name is shown and priorities are matched by.
namespace {
const char *const kTrackTypes[] = {"people", "vehicle", "face", "dog_cat", "package", "nonmotorveh",
                                   "movementDetect"};
const char *const kTrackModes[] = {"none", "onlyPt", "onlyDigital", "preferDigital", "preferPt"};
// The priority names cmd 300 can write.
const char *const kTrackPriorities[] = {"people", "face", "vehicle", "animal"};

QStringList trackTypeList(const QString &s)
{
    // A substring test per name.
    QStringList out;
    for (const char *t : kTrackTypes)
        if (s.contains(QLatin1String(t), Qt::CaseInsensitive))
            out << QString::fromLatin1(t);
    return out;
}

QStringList itemList(const Node *n, int cap)
{
    QStringList out;
    if (n)
        for (const Node &c : n->children)
            if (c.name.compare(u"item", Qt::CaseInsensitive) == 0 && out.size() < cap)
                out << c.text.trimmed();
    return out;
}
} // namespace

QVariantMap parseAiTrack(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"AiCfg", &n))
        return {};
    QVariantMap m;
    m.insert(QStringLiteral("hasEnable"), n.child(u"smartTrack") != nullptr);
    m.insert(QStringLiteral("enable"), n.num(u"smartTrack") != 0);
    m.insert(QStringLiteral("hasTypes"), n.child(u"smartTrackType") != nullptr);
    m.insert(QStringLiteral("types"), trackTypeList(n.str(u"smartTrackType")));
    const int modeAbility = int(n.num(u"smartTrackModeAbility"));
    m.insert(QStringLiteral("modeAbility"), modeAbility);
    QStringList modes;
    if (modeAbility != 0) {
        const int mode = int(n.num(u"smartTrackMode"));
        m.insert(QStringLiteral("mode"),
                 QString::fromLatin1(mode >= 0 && mode <= 4 ? kTrackModes[mode] : "none"));
        modes << QStringLiteral("none");
        for (int b = 0; b < 4; ++b)
            if (modeAbility & (1 << b))
                modes << QString::fromLatin1(kTrackModes[b + 1]);
    }
    m.insert(QStringLiteral("modes"), modes);
    m.insert(QStringLiteral("trackMethod"), n.str(u"trackMethod"));
    m.insert(QStringLiteral("disappearDelay"), int(n.num(u"smartTrackObjectDisappearDelay", -1)));
    m.insert(QStringLiteral("stopDelay"), int(n.num(u"smartTrackObjectStopDelay", -1)));
    const QString variant = n.str(u"smartTrackVariant");
    m.insert(QStringLiteral("variant"), variant == QLatin1String("sync") ? QStringLiteral("sync")
                                                                         : QStringLiteral("normal"));
    m.insert(QStringLiteral("priorities"), itemList(n.child(u"trackPriorities"), 5));
    m.insert(QStringLiteral("supportPriorList"), itemList(n.child(u"supportPriorList"), 5));
    return m;
}

bool aiTrackSupported(const QHash<QString, int> *a)
{
    return (quint32(leaf(a, QStringLiteral("aitype"))) >> 7) & 1u;
}

QVariantMap aiTrackRange(const QHash<QString, int> *a)
{
    const quint32 ai = quint32(leaf(a, QStringLiteral("aitype")));
    QStringList types;
    if (ai & (1u << 1))
        types << QStringLiteral("people");
    if (ai & (1u << 2))
        types << QStringLiteral("vehicle");
    if (ai & (1u << 12))
        types << QStringLiteral("dog_cat");
    return {{QStringLiteral("types"), types},
            {QStringLiteral("animalName"), leaf(a, QStringLiteral("aiAnimalType")) != 0
                                               ? QStringLiteral("animal") : QStringLiteral("dogCat")},
            {QStringLiteral("schedule"), ((ai >> 14) & 1u) != 0},
            {QStringLiteral("priority"), ((ai >> 21) & 1u) != 0},
            {QStringLiteral("delays"), QVariantList{10, 20, 30, 60}}};
}

// <AiCfg version="1.1"><channelId/>, then each field the request carries, in
// this order: <detectType/>, <smartTrack/>, <smartTrackType/>,
// <smartTrackPT/>, <smartTrackMode/>, <smartTrackObjectDisappearDelay/>,
// <smartTrackObjectStopDelay/> (not at -1), <imageStatusDetect>,
// <cryDetectLevel/>, <trackPriorities><item/>… (people/face/vehicle/animal).
// The whole AiCfg goes back; this sends its tracking fields as the reply had
// them (the image and cry fields have their own features).
QByteArray buildAiTrack(int channel, const QVariantMap &v)
{
    QByteArray x = "<AiCfg version=\"1.1\">" + el("channelId", channel);
    x += el("smartTrack", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    if (v.value(QStringLiteral("hasTypes")).toBool()) {
        const QStringList want = v.value(QStringLiteral("types")).toStringList();
        QStringList names;
        for (const char *t : kTrackTypes)
            if (want.contains(QLatin1String(t)))
                names << QString::fromLatin1(t);
        x += el("smartTrackType", names.isEmpty() ? QStringLiteral("none") : names.join(u','));
    }
    if (v.value(QStringLiteral("modeAbility")).toInt() != 0) {
        const QString mode = v.value(QStringLiteral("mode")).toString();
        int idx = 0;
        for (int i = 0; i < 5; ++i)
            if (mode == QLatin1String(kTrackModes[i]))
                idx = i;
        x += el("smartTrackMode", idx);
    }
    const int disappear = v.value(QStringLiteral("disappearDelay"), -1).toInt();
    if (disappear != -1)
        x += el("smartTrackObjectDisappearDelay", disappear);
    const int stop = v.value(QStringLiteral("stopDelay"), -1).toInt();
    if (stop != -1)
        x += el("smartTrackObjectStopDelay", stop);
    if (v.contains(QStringLiteral("priorities"))) {
        QByteArray items;
        int count = 0;
        for (const QString &p : v.value(QStringLiteral("priorities")).toStringList()) {
            bool known = false;
            for (const char *k : kTrackPriorities)
                known = known || p == QLatin1String(k);
            if (known && count < 4) {
                items += el("item", p);
                ++count;
            }
        }
        if (count > 0)
            x += "<trackPriorities>" + items + "</trackPriorities>";
    }
    return wrap(x + "</AiCfg>");
}

// The tracking schedule. A child <timeTable> of 168 '0'/'1' (7 days of 24
// hours; '1' marks the hour).
namespace {
QString normalizedTable(const QString &t)
{
    QString out(168, u'0');
    for (int i = 0; i < qMin(168, int(t.size())); ++i)
        if (t.at(i) == u'1')
            out[i] = u'1';
    return out;
}
} // namespace

QVariantMap parseTrackSchedule(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"trackSchedule", &n) || !n.child(u"timeTable"))
        return {};
    return {{QStringLiteral("timeTable"), normalizedTable(n.str(u"timeTable"))}};
}

bool trackScheduleSupported(const QHash<QString, int> *a)
{
    const quint32 ai = quint32(leaf(a, QStringLiteral("aitype")));
    return ((ai >> 7) & 1u) && ((ai >> 14) & 1u);
}

QByteArray buildTrackSchedule(int channel, const QVariantMap &v)
{
    return wrap("<trackSchedule version=\"1.1\">" + el("channelId", channel)
                + el("timeTable", normalizedTable(v.value(QStringLiteral("timeTable")).toString()))
                + "</trackSchedule>");
}


// ---- Auto Framing: feature-track cfg, cmd 803 read / 804 write ------------
namespace {
quint32 lensAitype(const QHash<QString, int> *a, int lens)
{
    const QString own = QStringLiteral("@sub%1.aitype").arg(lens);
    return quint32(a->value(a->contains(own) ? own : QStringLiteral("aitype")));
}
// The merged range's aitype bits: either lens of a multi-lens channel.
bool mergedAitypeBit(const QHash<QString, int> *a, int bit)
{
    if (a->value(QStringLiteral("@subItems")) > 1)
        return ((lensAitype(a, 0) | lensAitype(a, 1)) >> bit) & 1u;
    return (lensAitype(a, 0) >> bit) & 1u;
}
QStringList typeChildren(const Node *n)
{
    QStringList out;
    if (!n)
        return out;
    for (const Node &c : n->children)
        if (c.name.compare(u"type", Qt::CaseInsensitive) == 0 && out.size() < 8)
            out << c.text.trimmed();
    return out;
}
QByteArray typeList(const char *name, const QStringList &types)
{
    if (types.isEmpty())
        return {};
    QByteArray x = QByteArray("<") + name + ">";
    for (const QString &t : types.mid(0, 8))
        x += el("type", t);
    return x + "</" + name + ">";
}
} // namespace

bool featureTrackSupported(const QHash<QString, int> *a)
{
    return a && (mergedAitypeBit(a, 26) || mergedAitypeBit(a, 27));
}

//  A channel without subchannels -> -1; else NORMAL -> 0, SUB -> 1, when a
//  subchannel has that id (else -1).
//  -1, an IPC device or no such subchannel -> the channel's own flag, else
//  the subchannel's; the flag is <aitype> bit 26.
//  - replay: an IPC device asks the host, else the channel.
int replayFeatureTrackLenses(const QHash<QString, int> &item, const QHash<QString, int> &host,
                             bool ipcHost)
{
    const quint32 replay = quint32((ipcHost ? host : item).value(QStringLiteral("replayVersion")));
    if (!((replay >> 18) & 1u))
        return 0;
    const auto hasSub = [&item](int id) {
        const QString prefix = QStringLiteral("@sub%1.").arg(id);
        for (auto it = item.cbegin(); it != item.cend(); ++it)
            if (it.key().startsWith(prefix))
                return true;
        return false;
    };
    const auto cfg = [&](int group) {
        int sub = -1;
        if (item.value(QStringLiteral("@subItems")) > 0 && hasSub(group))
            sub = group;
        const QString key = sub < 0 || ipcHost ? QStringLiteral("aitype")
                                               : QStringLiteral("@sub%1.aitype").arg(sub);
        return ((quint32(item.value(key)) >> 26) & 1u) != 0;
    };
    return (cfg(0) ? 1 : 0) | (cfg(1) ? 2 : 0);
}

QVariantMap featureTrackRange(const QHash<QString, int> *a)
{
    return {{QStringLiteral("smartTrack"), a && aiTrackSupported(a)},
            {QStringLiteral("streamTypeListBit"), a && mergedAitypeBit(a, 27)}};
}

// <enable/>, <ability/> and four lists of up to 8 <type> children:
// trackTypeList, trackPriorityList, supportTrackType, streamTypeList. The
// app only passes trackTypeList / trackPriorityList on when their
// ability bit is set.
QVariantMap parseFeatureTrack(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"featureTrackCfg", &n))
        return {};
    const int ability = int(n.num(u"ability"));
    const bool supportType = ability & 1;
    const bool supportPriority = (ability >> 1) & 1;
    const QStringList streams = typeChildren(n.child(u"streamTypeList"));
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("supportType"), supportType},
            {QStringLiteral("supportPriority"), supportPriority},
            {QStringLiteral("types"), supportType ? typeChildren(n.child(u"trackTypeList")) : QStringList()},
            {QStringLiteral("priorities"),
             supportPriority ? typeChildren(n.child(u"trackPriorityList")) : QStringList()},
            {QStringLiteral("supportTypes"), typeChildren(n.child(u"supportTrackType"))},
            {QStringLiteral("streamTypes"), streams},
            // no list, or one naming featureTrack.
            {QStringLiteral("featureTrackStream"),
             streams.isEmpty() || streams.contains(QLatin1String("featureTrack"))}};
}

// <featureTrackCfg version="1.1"><enable/>, then <trackTypeList> and
// <trackPriorityList> (each <type>…, up to 8) when non-empty; no channelId
// (the header carries it, the Extension the lens). The read value goes back
// (trackTypeList, trackPriorityList), with only the lists their ability bits
// allow.
QByteArray buildFeatureTrack(int, const QVariantMap &v)
{
    QByteArray x = "<featureTrackCfg version=\"1.1\">";
    x += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    if (v.value(QStringLiteral("supportType")).toBool())
        x += typeList("trackTypeList", v.value(QStringLiteral("types")).toStringList());
    if (v.value(QStringLiteral("supportPriority")).toBool())
        x += typeList("trackPriorityList", v.value(QStringLiteral("priorities")).toStringList());
    return wrap(x + "</featureTrackCfg>");
}

} // namespace rl::bcfeatures
