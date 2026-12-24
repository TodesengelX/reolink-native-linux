// Arming Rules ("Surveillance Rule"): the camera's IFTTT linkage rules over
// Baichuan. linakgeMaxNum / timeRangeMaxNum caps the rules at min(linakgeMaxNum
// (default 32), 31) and the time periods at timeRangeMaxNum (default 10).
// - 668 rules: body <IFTTTList version="1.1"> with one <id> per id; Up to 25
//   <linkage>.
// - 665 add / 667 update: writer (<IFTTTAdd>; 666 delete: <IFTTTDel
//   version="1.1"><id/>, one id).
// Valid 1, abandon, enable, id, name (31 bytes); description is never read
// (written empty); up to 10 timeRange slots, i = array position;
// dstActionType 1 with type "ipc" -> 1, channel, record / speaker / light /
// cloud / ftp / email / push / io {valid, bitmap} (light is never written to
// the device).
// The editor keeps what it doesn't show: the description, customAiDetectList,
// alarm bits it has no name for, and the push / cloud / io actions.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
namespace detail {
bool ftpGate(const QHash<QString, int> *a);
bool supportSpeaker(const QHash<QString, int> *a);
bool recScheduleBlock(const QHash<QString, int> *a, const QString &prefix);
} // namespace detail
using namespace detail;

namespace {
constexpr int kTimeSlots = 10;
constexpr int kOrSlots = 4;
constexpr int kAiSlots = 10;
constexpr int kCustomAiMax = 20;
constexpr int kNameMax = 31;

struct JsonBit {
    const char *name;
    int bit;
};
// The reply side names the same bits.
const JsonBit kJsonBits[] = {
    {"md", 0},          {"people", 17},     {"vehicle", 19},    {"dogCat", 20},     {"other", 21},
    {"visitor", 22},    {"package", 23},    {"crossline0", 26}, {"crossline1", 27}, {"crossline2", 28},
    {"intrusion0", 29}, {"intrusion1", 30}, {"intrusion2", 31}, {"loitering0", 32}, {"loitering1", 33},
    {"loitering2", 34}, {"legacy0", 35},    {"legacy1", 36},    {"legacy2", 37},    {"loss0", 38},
    {"loss1", 39},      {"loss2", 40},
};

quint64 knownMask()
{
    quint64 m = 0;
    for (const JsonBit &b : kJsonBits)
        m |= 1ull << b.bit;
    return m;
}

QStringList bitsToNames(quint64 bits)
{
    QStringList out;
    for (const JsonBit &b : kJsonBits)
        if (bits & (1ull << b.bit))
            out << QString::fromLatin1(b.name);
    return out;
}

quint64 namesToBits(const QVariant &names)
{
    quint64 bits = 0;
    for (const QVariant &v : names.toList()) {
        const QString n = v.toString();
        if (n == QLatin1String("animal")) {
            bits |= 1ull << 20;
            continue;
        }
        for (const JsonBit &b : kJsonBits)
            if (n == QLatin1String(b.name))
                bits |= 1ull << b.bit;
    }
    return bits;
}

// UTF-8 cut to max bytes without splitting a character.
QString cut(const QString &s, int max)
{
    QByteArray u = s.toUtf8();
    if (u.size() <= max)
        return s;
    u.truncate(max);
    while (!u.isEmpty() && (uchar(u.back()) & 0xC0) == 0x80)
        u.chop(1);
    if (!u.isEmpty() && (uchar(u.back()) & 0x80))
        u.chop(1);
    return QString::fromUtf8(u);
}

int valid(const Node &n)
{
    // The record / speaker readers take <v> or <valid>.
    if (n.child(u"valid"))
        return int(n.num(u"valid"));
    return int(n.num(u"v"));
}

QVariantMap parseLinkage(const Node &l)
{
    QVariantMap r;
    r.insert(QStringLiteral("abandon"), l.num(u"abandon") != 0);
    r.insert(QStringLiteral("enable"), l.num(u"enable") != 0);
    r.insert(QStringLiteral("id"), l.num(u"id"));
    r.insert(QStringLiteral("name"), l.str(u"name"));
    r.insert(QStringLiteral("description"), l.str(u"description"));
    QVariantMap byIndex;
    for (const Node &c : l.children) {
        if (c.name.compare(u"timeRange", Qt::CaseInsensitive) != 0)
            continue;
        const qint64 i = c.num(u"i", -1);
        if (i < 0 || i >= kTimeSlots)
            continue;
        byIndex.insert(QString::number(i).rightJustified(2, QLatin1Char('0')),
                     QVariantMap{{QStringLiteral("startHour"), c.num(u"startHour")},
                                 {QStringLiteral("startMin"), c.num(u"startMin")},
                                 {QStringLiteral("endHour"), c.num(u"endHour")},
                                 {QStringLiteral("endMin"), c.num(u"endMin")},
                                 {QStringLiteral("weekday"), c.num(u"weekday")}});
    }
    QVariantList times;
    for (auto it = byIndex.cbegin(); it != byIndex.cend(); ++it)
        times << it.value();
    r.insert(QStringLiteral("timeRange"), times);

    const int srcType = int(l.num(u"srcConditionType"));
    r.insert(QStringLiteral("timer"), srcType == 2);
    for (const Node &c : l.children) {
        if (c.name.compare(u"srcOrCondition", Qt::CaseInsensitive) != 0 || c.num(u"i", -1) != 0)
            continue;
        r.insert(QStringLiteral("srcType"), c.num(u"type"));
        r.insert(QStringLiteral("srcChannel"), c.num(u"channel"));
        r.insert(QStringLiteral("ioType"), c.num(u"ioType"));
        const quint64 bits = wireToAlarmBits(c.str(u"alarmType"));
        r.insert(QStringLiteral("alarmBits"), QString::number(bits));
        r.insert(QStringLiteral("alarmType"), bitsToNames(bits));
        QVariantMap ais;
        for (const Node &a : c.children) {
            if (a.name.compare(u"aiCondition", Qt::CaseInsensitive) != 0)
                continue;
            const qint64 i = a.num(u"i", -1);
            if (i < 0 || i >= kAiSlots)
                continue;
            ais.insert(QString::number(i).rightJustified(2, QLatin1Char('0')),
                       QVariantMap{{QStringLiteral("aiType"), a.str(u"aiType")},
                                   {QStringLiteral("aiName"), a.str(u"aiName")}});
        }
        QVariantList aiList;
        for (auto it = ais.cbegin(); it != ais.cend(); ++it)
            aiList << it.value();
        r.insert(QStringLiteral("aiCondition"), aiList);
        QVariantList models;
        if (const Node *cl = c.child(u"customAiDetectList"))
            for (const Node &it : cl->children)
                if (it.name.compare(u"item", Qt::CaseInsensitive) == 0 && models.size() < kCustomAiMax)
                    models << it.str(u"modelID");
        r.insert(QStringLiteral("customAi"), models);
    }
    QVariantMap actions;
    for (const Node &c : l.children) {
        if (c.name.compare(u"dstOrAction", Qt::CaseInsensitive) != 0 || c.num(u"i", -1) != 0)
            continue;
        r.insert(QStringLiteral("dstType"), c.num(u"type"));
        r.insert(QStringLiteral("dstChannel"), c.num(u"channel"));
        for (const char *k : {"record", "ftp", "email", "push", "speaker", "cloud"})
            if (const Node *a = c.child(QString::fromLatin1(k)))
                actions.insert(QString::fromLatin1(k), valid(*a) != 0);
        if (const Node *io = c.child(u"io")) {
            actions.insert(QStringLiteral("io"), io->num(u"valid") != 0);
            actions.insert(QStringLiteral("ioBitmap"), io->num(u"bitmap"));
        }
    }
    r.insert(QStringLiteral("actions"), actions);
    return r;
}

QByteArray validEl(const char *name, bool on)
{
    return QByteArray("<") + name + ">" + el("valid", on ? 1 : 0) + "</" + name + ">";
}

// The 665 / 667 <linkage>, in writer's order.
QByteArray linkageXml(const QVariantMap &r)
{
    QByteArray x = "<linkage>";
    x += el("valid", 1);
    x += el("abandon", r.value(QStringLiteral("abandon")).toBool() ? 1 : 0);
    x += el("enable", r.value(QStringLiteral("enable"), true).toBool() ? 1 : 0);
    x += el("id", r.value(QStringLiteral("id")).toLongLong());
    x += el("name", cut(r.value(QStringLiteral("name")).toString(), kNameMax));
    x += el("description", cut(r.value(QStringLiteral("description")).toString(), 31));
    const QVariantList times = r.value(QStringLiteral("timeRange")).toList();
    for (int i = 0; i < times.size() && i < kTimeSlots; ++i) {
        const QVariantMap t = times.at(i).toMap();
        x += "<timeRange>" + el("i", i) + el("startHour", t.value(QStringLiteral("startHour")).toLongLong())
             + el("startMin", t.value(QStringLiteral("startMin")).toLongLong())
             + el("endHour", t.value(QStringLiteral("endHour")).toLongLong())
             + el("endMin", t.value(QStringLiteral("endMin")).toLongLong())
             + el("weekday", t.value(QStringLiteral("weekday")).toLongLong()) + "</timeRange>";
    }
    const bool timer = r.value(QStringLiteral("timer")).toBool();
    x += el("srcConditionType", timer ? 2 : 1);
    if (!timer) {
        // Type "ipc" (1), channel 0.
        const int type = int(r.value(QStringLiteral("srcType"), 1).toLongLong());
        const quint64 kept = r.value(QStringLiteral("alarmBits")).toString().toULongLong() & ~knownMask();
        const quint64 bits = kept | namesToBits(r.value(QStringLiteral("alarmType")));
        for (int i = 0; i < kOrSlots; ++i) {
            x += "<srcOrCondition>" + el("type", i == 0 ? type : 0) + el("i", i);
            if (i == 0 && type == 1) {
                x += el("channel", r.value(QStringLiteral("srcChannel")).toLongLong() & 0xff);
                x += el("ioType", r.value(QStringLiteral("ioType")).toLongLong());
                x += el("alarmType", alarmBitsToWire(bits));
                const QVariantList ais = r.value(QStringLiteral("aiCondition")).toList();
                for (int a = 0; a < ais.size() && a < kAiSlots; ++a) {
                    const QVariantMap ai = ais.at(a).toMap();
                    x += "<aiCondition>" + el("i", a) + el("aiType", cut(ai.value(QStringLiteral("aiType")).toString(), 77))
                         + el("aiName", cut(ai.value(QStringLiteral("aiName")).toString(), 77)) + "</aiCondition>";
                }
                x += "<customAiDetectList>";
                const QVariantList models = r.value(QStringLiteral("customAi")).toList();
                for (int m = 0; m < models.size() && m < kCustomAiMax; ++m)
                    x += "<item>" + el("modelID", cut(models.at(m).toString(), 128)) + "</item>";
                x += "</customAiDetectList>";
            }
            x += "</srcOrCondition>";
        }
    }
    x += el("dstActionType", 1);
    const QVariantMap act = r.value(QStringLiteral("actions")).toMap();
    const int dstType = int(r.value(QStringLiteral("dstType"), 1).toLongLong());
    for (int i = 0; i < kOrSlots; ++i) {
        x += "<dstOrAction>" + el("type", i == 0 ? dstType : 0) + el("i", i);
        if (i == 0 && dstType == 1) {
            x += el("channel", r.value(QStringLiteral("dstChannel")).toLongLong() & 0xff);
            x += validEl("record", act.value(QStringLiteral("record")).toBool());
            x += validEl("ftp", act.value(QStringLiteral("ftp")).toBool());
            x += validEl("email", act.value(QStringLiteral("email")).toBool());
            x += validEl("push", act.value(QStringLiteral("push")).toBool());
            x += validEl("speaker", act.value(QStringLiteral("speaker")).toBool());
            x += validEl("cloud", act.value(QStringLiteral("cloud")).toBool());
            x += "<io>" + el("valid", act.value(QStringLiteral("io")).toBool() ? 1 : 0)
                 + el("bitmap", act.value(QStringLiteral("ioBitmap")).toLongLong()) + "</io>";
        }
        x += "</dstOrAction>";
    }
    return x + "</linkage>";
}
} // namespace

// The host block's = <linkages>, bit 1. A lone camera's leaves are its own.
bool detail::linkageIpcSupported(const QHash<QString, int> *a)
{
    return a && ((leaf(a, QStringLiteral("host.linkages")) | leaf(a, QStringLiteral("linkages"))) & 0x2) != 0;
}

bool iftttSupported(const QHash<QString, int> *a)
{
    return a && isIpc(a) && linkageIpcSupported(a);
}

QVariantMap parseIftttIdList(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"body", &n) || n.children.isEmpty())
        return {};
    const Node &root = n.children.first();
    QVariantList ids;
    for (const Node &c : root.children)
        if (c.name.compare(u"id", Qt::CaseInsensitive) == 0 && ids.size() < 32)
            ids << c.text.trimmed().toLongLong();
    QVariantMap v{{QStringLiteral("ids"), ids}};
    v.insert(QStringLiteral("linkageMaxNum"), root.num(u"linakgeMaxNum"));
    v.insert(QStringLiteral("timeRangeMaxNum"), root.num(u"timeRangeMaxNum"));
    return v;
}

// The page's options.
// Record (channel then host), email, ftp, speaker (alarmType
// range.supportSpeaker). push, cloud and io are left out (see the top).
// - md: the special type (md first).
// Replaced by the YOLO-World types when the camera has yoloWorld (the normal
// list then keeps only "sound", which the request can't carry).
// the "support label" variant comes from the cloud label list (excluded).
QVariantMap iftttRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    QStringList actions;
    if (recScheduleBlock(a, QString()) || recScheduleBlock(a, QStringLiteral("host.")))
        actions << QStringLiteral("record");
    if (supportEmailTask(a))
        actions << QStringLiteral("email");
    if (ftpGate(a))
        actions << QStringLiteral("ftp");
    if (supportSpeaker(a))
        actions << QStringLiteral("speaker");
    QStringList types;
    const quint32 ai = quint32(leaf(a, QStringLiteral("aitype")));
    const bool yolo = yoloWorldSupported(a);
    if (!yolo) {
        if (a->value(QStringLiteral("@channelType"), -1) == 4)
            types << QStringLiteral("visitor");
        if (ai & (1u << 1))
            types << QStringLiteral("people");
        if (ai & (1u << 2))
            types << QStringLiteral("vehicle");
        if ((leaf(a, QStringLiteral("aiAnimalType")) & 1) || (ai & (1u << 4)))
            types << QStringLiteral("dogCat");
        if (ai & (1u << 17))
            types << QStringLiteral("package");
        if (ai & (1u << 6))
            types << QStringLiteral("other");
    }
    QStringList smart;
    const int smartAi = leaf(a, QStringLiteral("smartAI"));
    const char *const kRules[] = {"crossline", "intrusion", "loitering", "legacy", "loss"};
    for (int i = 0; i < 5; ++i)
        if (smartAi & (1 << (i + 1)))
            smart << QString::fromLatin1(kRules[i]);
    return {{QStringLiteral("actions"), actions},
            {QStringLiteral("md"), supportMd(a)},
            {QStringLiteral("types"), types},
            {QStringLiteral("yolo"), yolo ? QStringList{QStringLiteral("person"), QStringLiteral("motor vehicle"),
                                                        QStringLiteral("non-motor vehicle"), QStringLiteral("animal"),
                                                        QStringLiteral("package")}
                                          : QStringList()},
            {QStringLiteral("smart"), smart}};
}

QByteArray queryIftttRules(int, const QVariantMap &args)
{
    QByteArray x = "<IFTTTList version=\"1.1\">";
    const QVariantList ids = args.value(QStringLiteral("ids")).toList();
    for (int i = 0; i < ids.size() && i < 2; ++i)
        x += el("id", ids.at(i).toLongLong());
    return wrap(x + "</IFTTTList>");
}

QVariantMap parseIftttRules(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"body", &n) || n.children.isEmpty())
        return {};
    QVariantList rules;
    for (const Node &c : n.children.first().children)
        if (c.name.compare(u"linkage", Qt::CaseInsensitive) == 0 && rules.size() < 25)
            rules << parseLinkage(c);
    return {{QStringLiteral("rules"), rules}};
}

QByteArray buildIftttAdd(int, const QVariantMap &v)
{
    return wrap("<IFTTTAdd version=\"1.1\">" + linkageXml(v) + "</IFTTTAdd>");
}

QByteArray buildIftttUpdate(int, const QVariantMap &v)
{
    return wrap("<IFTTTUpdate version=\"1.1\">" + linkageXml(v) + "</IFTTTUpdate>");
}

QByteArray buildIftttDelete(int, const QVariantMap &v)
{
    return wrap("<IFTTTDel version=\"1.1\">" + el("id", v.value(QStringLiteral("id")).toLongLong()) + "</IFTTTDel>");
}

} // namespace rl::bcfeatures
