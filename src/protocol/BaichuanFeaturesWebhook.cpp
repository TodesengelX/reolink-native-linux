// Webhook over Baichuan.
// The device's own page is host scope, a camera behind an NVR / hub ("...Ch"
// features) its channel.
// <webhookCfg version="1.1"><webhookItem><name/><url/><icon/>
// <schedule><enable/><week>Sunday,Monday</week><hour/><min/></schedule>...
// </webhookItem>...<webhookMaxNum/><scheduleMaxNum/></webhookCfg>. Struct: 10
// items of name[32], url[1024], icon[32] and 5 schedules of enable, 7 weekday
// ints, hour, min. Memsets the struct, so a write sends both maxima as 0.
// <webhookTrigger version="1.1"><webhookItem><url/></webhookItem>.
// <WebhookNotificationCfgList version="1.1">[<platformList><item/>...]
// [<notificationContentList><item/>...] <WebhookNotificationCfg
// version="1.1"><platform/><enable/>[<botToken/>]
// [<chatId/>][<webhookUrl/>]<notificationContent/><alarmType/>
// <channelBits/></WebhookNotificationCfg>... Lists of 8 x char[32], 16
// entries of platform[32], enable, botToken[128], chatId[128],
// webhookUrl[1024] (each sent only when non-empty), notificationContent[32],
// alarmType, channelBits (u64).
// <WebhookNotificationTest version="1.1"><platform/>[<botToken/>]
// [<chatId/>][<webhookUrl/>] (empty ones left out).
// The channel ability for a camera used by an NVR / hub, the device's own
// otherwise.
// loss (<smartAI> bits 1-5), cry (<aitype> bit 22), lmsg (<audioVersion>
// listed and bit 14).
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
using namespace detail;

namespace {
constexpr int kItemMax = 10;
constexpr int kScheduleMax = 5;
constexpr int kNotifyMax = 16;
constexpr int kNameMax = 31;
constexpr int kUrlMax = 1023;
constexpr int kIconMax = 31;
constexpr int kTokenMax = 127;
constexpr int kListMax = 8;

const char *const kJsonWeekdays[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};

// Strncasecmp with the token's own length.
int weekdayIndex(const QString &token)
{
    const QString t = token.trimmed();
    if (t.isEmpty())
        return -1;
    for (int i = 0; i < 7; ++i)
        if (QString::fromLatin1(kWeekDays[i]).startsWith(t, Qt::CaseInsensitive))
            return i;
    return -1;
}

QString cut(const QString &s, int max)
{
    // char[max + 1] fields: bytes, not characters.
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

// Bit -> name, in its order.
struct V2Name {
    int bit;
    const char *name;
};
const V2Name kV2Names[] = {
    {16, "Normal"},     {2, "io"},          {8, "RF"},          {1, "videoloss"},   {15, "pir"},
    {0, "md"},          {17, "people"},     {19, "vehicle"},    {18, "face"},       {20, "dog_cat"},
    {22, "visitor"},    {21, "other"},      {23, "package"},    {41, "answer"},     {24, "cry"},
    {25, "sound"},      {26, "crossline0"}, {27, "crossline1"}, {28, "crossline2"}, {29, "intrude0"},
    {30, "intrude1"},   {31, "intrude2"},   {32, "loitering0"}, {33, "loitering1"}, {34, "loitering2"},
    {35, "legacy0"},    {36, "legacy1"},    {37, "legacy2"},    {38, "loss0"},      {39, "loss1"},
    {40, "loss2"},      {46, "lmsg"},       {47, "unlock"},     {48, "periodicClip"},
};
// Strcasestr of each name in the text.
const V2Name kV2Read[] = {
    {2, "IO"},          {0, "MD"},          {8, "RF"},          {15, "pir"},        {1, "videoloss"},
    {17, "people"},     {18, "face"},       {19, "vehicle"},    {20, "dog_cat"},    {21, "other"},
    {16, "Normal"},     {22, "visitor"},    {23, "package"},    {41, "answer"},     {24, "cry"},
    {25, "sound"},      {26, "crossline0"}, {27, "crossline1"}, {28, "crossline2"}, {29, "intrude0"},
    {30, "intrude1"},   {31, "intrude2"},   {32, "loitering0"}, {33, "loitering1"}, {34, "loitering2"},
    {35, "legacy0"},    {36, "legacy1"},    {37, "legacy2"},    {38, "loss0"},      {39, "loss1"},
    {40, "loss2"},      {42, "nonmotorveh"}, {43, "movementDetect"}, {46, "lmsg"},  {47, "unlock"},
    {48, "periodicClip"},
};

} // namespace

namespace detail {
QString alarmBitsToWire(quint64 bits)
{
    QStringList names;
    for (const V2Name &n : kV2Names)
        if (bits & (1ull << n.bit))
            names << QString::fromLatin1(n.name);
    // An empty mask is written as "none" (the function's fallback).
    return names.isEmpty() ? QStringLiteral("none") : names.join(QLatin1Char(',')).left(255);
}

quint64 wireToAlarmBits(const QString &text)
{
    quint64 bits = 0;
    for (const V2Name &n : kV2Read)
        if (text.contains(QLatin1String(n.name), Qt::CaseInsensitive))
            bits |= 1ull << n.bit;
    return bits;
}
} // namespace detail

namespace {

QStringList children(const Node &n, QStringView name)
{
    QStringList out;
    for (const Node &c : n.children)
        if (c.name.compare(name, Qt::CaseInsensitive) == 0)
            out << c.text.trimmed();
    return out;
}

QVariantList channelsOf(quint64 bits)
{
    QVariantList out;
    for (int i = 0; i < 64; ++i)
        if (bits & (1ull << i))
            out << i;
    return out;
}

quint64 channelBitsOf(const QVariant &v)
{
    quint64 bits = 0;
    for (const QVariant &c : v.toList()) {
        const int ch = c.toInt();
        if (ch >= 0 && ch < 64)
            bits |= 1ull << ch;
    }
    return bits;
}

// One channel's ability (a host-scope ability's "ch<N>." leaves) with the
// host leaves as "host.<tag>", the shape the channel getters read.
QHash<QString, int> channelAbility(const QHash<QString, int> &a, const QString &prefix)
{
    QHash<QString, int> out;
    for (auto it = a.cbegin(); it != a.cend(); ++it) {
        const QString &k = it.key();
        if (k.startsWith(prefix))
            out.insert(k.mid(prefix.size()), it.value());
        else if (k.startsWith(QLatin1Char('@')))
            out.insert(k, it.value());
        else if (!k.startsWith(QLatin1String("ch")) || !k.contains(QLatin1Char('.')))
            out.insert(QStringLiteral("host.") + k, it.value());
    }
    return out;
}

QStringList alarmTypes(const QHash<QString, int> *a)
{
    QStringList t;
    auto add = [&t](const char *n) {
        const QString s = QString::fromLatin1(n);
        if (!t.contains(s))
            t << s;
    };
    if (a->value(QStringLiteral("@channelType"), -1) == 4)
        add("visitor");
    if (supportMd(a))
        add("md");
    const quint32 ai = quint32(leaf(a, QStringLiteral("aitype")));
    if (ai & (1u << 1))
        add("people");
    if (ai & (1u << 2))
        add("vehicle");
    if (leaf(a, QStringLiteral("aiAnimalType")) & 1)
        add("dogCat");
    if (ai & (1u << 4))
        add("dogCat");
    if (ai & (1u << 17))
        add("package");
    if (ai & (1u << 6))
        add("other");
    const int smart = leaf(a, QStringLiteral("smartAI"));
    const char *const kRules[] = {"crossline", "intrusion", "loitering", "legacy", "loss"};
    for (int i = 0; i < 5; ++i)
        if (smart & (1 << (i + 1)))
            add(kRules[i]);
    if (ai & (1u << 22))
        add("cry");
    bool avListed = false;
    const int av = leaf(a, QStringLiteral("audioVersion"), &avListed);
    if (avListed && (av & (1 << 14)))
        add("lmsg");
    return t;
}

QVariantMap parseSchedule(const Node &s)
{
    QVariantList week;
    for (const QString &tok : s.str(u"week").split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const int i = weekdayIndex(tok);
        if (i >= 0 && !week.contains(QString::fromLatin1(kJsonWeekdays[i])))
            week << QString::fromLatin1(kJsonWeekdays[i]);
    }
    return {{QStringLiteral("enable"), s.num(u"enable") != 0},
            {QStringLiteral("week"), week},
            {QStringLiteral("hour"), s.num(u"hour")},
            {QStringLiteral("min"), s.num(u"min")}};
}

QByteArray buildSchedule(const QVariantMap &s)
{
    QStringList days;
    for (const QVariant &d : s.value(QStringLiteral("week")).toList()) {
        const int i = weekdayIndex(d.toString());
        if (i >= 0 && days.size() < 7)
            days << QString::fromLatin1(kWeekDays[i]);
    }
    QByteArray b = "<schedule>";
    b += el("enable", qint64(s.value(QStringLiteral("enable")).toBool() ? 1 : 0));
    b += el("week", days.join(QLatin1Char(',')));
    b += el("hour", qBound(qint64(0), s.value(QStringLiteral("hour")).toLongLong(), qint64(23)));
    b += el("min", qBound(qint64(0), s.value(QStringLiteral("min")).toLongLong(), qint64(59)));
    b += "</schedule>";
    return b;
}

// Trimmed, line breaks removed.
QString normalizedUrl(const QString &u)
{
    QString s = u.trimmed();
    s.remove(QLatin1Char('\r'));
    s.remove(QLatin1Char('\n'));
    return s;
}

QVariantMap normalizedItem(const QVariantMap &it)
{
    QVariantList sch;
    for (const QVariant &s : it.value(QStringLiteral("schedules")).toList()) {
        if (sch.size() >= kScheduleMax)
            break;
        const QVariantMap m = s.toMap();
        QVariantList week;
        for (const QVariant &d : m.value(QStringLiteral("week")).toList()) {
            const int i = weekdayIndex(d.toString());
            if (i >= 0 && !week.contains(QString::fromLatin1(kJsonWeekdays[i])))
                week << QString::fromLatin1(kJsonWeekdays[i]);
        }
        sch << QVariantMap{{QStringLiteral("enable"), m.value(QStringLiteral("enable")).toBool()},
                           {QStringLiteral("week"), week},
                           {QStringLiteral("hour"), qBound(qint64(0), m.value(QStringLiteral("hour")).toLongLong(), qint64(23))},
                           {QStringLiteral("min"), qBound(qint64(0), m.value(QStringLiteral("min")).toLongLong(), qint64(59))}};
    }
    return {{QStringLiteral("name"), cut(it.value(QStringLiteral("name")).toString(), kNameMax)},
            {QStringLiteral("url"), cut(normalizedUrl(it.value(QStringLiteral("url")).toString()), kUrlMax)},
            {QStringLiteral("icon"), cut(it.value(QStringLiteral("icon")).toString(), kIconMax)},
            {QStringLiteral("schedules"), sch}};
}

QVariantMap normalizedNotify(const QVariantMap &n)
{
    quint64 bits = 0;
    for (const QVariant &t : n.value(QStringLiteral("alarmType")).toList())
        bits |= jsonTypeBit(t.toString());
    return {{QStringLiteral("platform"), cut(n.value(QStringLiteral("platform")).toString(), kNameMax)},
            {QStringLiteral("enable"), n.value(QStringLiteral("enable")).toBool()},
            {QStringLiteral("botToken"), cut(n.value(QStringLiteral("botToken")).toString().trimmed(), kTokenMax)},
            {QStringLiteral("chatId"), cut(n.value(QStringLiteral("chatId")).toString().trimmed(), kTokenMax)},
            {QStringLiteral("webhookUrl"), cut(normalizedUrl(n.value(QStringLiteral("webhookUrl")).toString()), kUrlMax)},
            {QStringLiteral("notificationContent"), cut(n.value(QStringLiteral("notificationContent")).toString(), kNameMax)},
            {QStringLiteral("alarmBits"), bits},
            {QStringLiteral("channelBits"), channelBitsOf(n.value(QStringLiteral("channelBits")))}};
}
} // namespace

QVariantMap parseWebhookCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"webhookCfg", &n))
        return {};
    QVariantList items;
    for (const Node &it : n.children) {
        if (it.name.compare(u"webhookItem", Qt::CaseInsensitive) != 0 || items.size() >= kItemMax)
            continue;
        QVariantList sch;
        for (const Node &s : it.children)
            if (s.name.compare(u"schedule", Qt::CaseInsensitive) == 0 && sch.size() < kScheduleMax)
                sch << parseSchedule(s);
        items << QVariantMap{{QStringLiteral("name"), it.str(u"name")},
                             {QStringLiteral("url"), it.str(u"url")},
                             {QStringLiteral("icon"), it.str(u"icon")},
                             {QStringLiteral("schedules"), sch}};
    }
    return {{QStringLiteral("items"), items},
            {QStringLiteral("webhookMaxNum"), n.num(u"webhookMaxNum")},
            {QStringLiteral("scheduleMaxNum"), n.num(u"scheduleMaxNum")}};
}

QByteArray buildWebhookCfg(int, const QVariantMap &v)
{
    QByteArray b = "<webhookCfg version=\"1.1\">";
    int count = 0;
    for (const QVariant &raw : v.value(QStringLiteral("items")).toList()) {
        if (count++ >= kItemMax)
            break;
        const QVariantMap it = normalizedItem(raw.toMap());
        b += "<webhookItem>";
        b += el("name", it.value(QStringLiteral("name")).toString());
        b += el("url", it.value(QStringLiteral("url")).toString());
        b += el("icon", it.value(QStringLiteral("icon")).toString());
        for (const QVariant &s : it.value(QStringLiteral("schedules")).toList())
            b += buildSchedule(s.toMap());
        b += "</webhookItem>";
    }
    b += el("webhookMaxNum", qint64(0));
    b += el("scheduleMaxNum", qint64(0));
    b += "</webhookCfg>";
    return wrap(b);
}

bool webhookReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    const QVariantList w = wanted.value(QStringLiteral("items")).toList().mid(0, kItemMax);
    const QVariantList a = after.value(QStringLiteral("items")).toList();
    if (w.size() != a.size())
        return false;
    for (int i = 0; i < w.size(); ++i)
        if (normalizedItem(w.at(i).toMap()) != normalizedItem(a.at(i).toMap()))
            return false;
    return true;
}

QByteArray buildWebhookTrigger(int, const QVariantMap &v)
{
    return wrap("<webhookTrigger version=\"1.1\"><webhookItem>"
                + el("url", cut(normalizedUrl(v.value(QStringLiteral("url")).toString()), kUrlMax))
                + "</webhookItem></webhookTrigger>");
}

QVariantMap parseWebhookNotifyCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"WebhookNotificationCfgList", &n))
        return {};
    QStringList platforms, contents;
    if (const Node *pl = n.child(u"platformList"))
        platforms = children(*pl, u"item").mid(0, kListMax);
    if (const Node *cl = n.child(u"notificationContentList"))
        contents = children(*cl, u"item").mid(0, kListMax);
    QVariantList items;
    for (const Node &c : n.children) {
        if (c.name.compare(u"WebhookNotificationCfg", Qt::CaseInsensitive) != 0 || items.size() >= kNotifyMax)
            continue;
        const quint64 bits = wireToAlarmBits(c.str(u"alarmType"));
        items << QVariantMap{{QStringLiteral("platform"), c.str(u"platform")},
                             {QStringLiteral("enable"), c.num(u"enable") != 0},
                             {QStringLiteral("botToken"), c.str(u"botToken")},
                             {QStringLiteral("chatId"), c.str(u"chatId")},
                             {QStringLiteral("webhookUrl"), c.str(u"webhookUrl")},
                             {QStringLiteral("notificationContent"), c.str(u"notificationContent")},
                             {QStringLiteral("alarmType"), jsonTypeNames(bits)},
                             {QStringLiteral("channelBits"), channelsOf(quint64(c.str(u"channelBits").toULongLong()))}};
    }
    return {{QStringLiteral("items"), items},
            {QStringLiteral("platforms"), platforms},
            {QStringLiteral("contents"), contents}};
}

QByteArray buildWebhookNotifyCfg(int, const QVariantMap &v)
{
    QByteArray b = "<WebhookNotificationCfgList version=\"1.1\">";
    int count = 0;
    for (const QVariant &raw : v.value(QStringLiteral("items")).toList()) {
        if (count++ >= kNotifyMax)
            break;
        const QVariantMap n = normalizedNotify(raw.toMap());
        b += "<WebhookNotificationCfg version=\"1.1\">";
        b += el("platform", n.value(QStringLiteral("platform")).toString());
        b += el("enable", qint64(n.value(QStringLiteral("enable")).toBool() ? 1 : 0));
        for (const char *k : {"botToken", "chatId", "webhookUrl"}) {
            const QString s = n.value(QLatin1String(k)).toString();
            if (!s.isEmpty())
                b += el(k, s);
        }
        b += el("notificationContent", n.value(QStringLiteral("notificationContent")).toString());
        b += el("alarmType", alarmBitsToWire(n.value(QStringLiteral("alarmBits")).toULongLong()));
        b += "<channelBits>" + QByteArray::number(n.value(QStringLiteral("channelBits")).toULongLong())
             + "</channelBits>";
        b += "</WebhookNotificationCfg>";
    }
    b += "</WebhookNotificationCfgList>";
    return wrap(b);
}

// Tokens and URLs are compared too: the device keeps them. Alarm types are
// compared as the wire carries them.
bool webhookNotifyReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    const QVariantList w = wanted.value(QStringLiteral("items")).toList().mid(0, kNotifyMax);
    const QVariantList a = after.value(QStringLiteral("items")).toList();
    if (w.size() != a.size())
        return false;
    for (int i = 0; i < w.size(); ++i) {
        QVariantMap wn = normalizedNotify(w.at(i).toMap());
        QVariantMap an = normalizedNotify(a.at(i).toMap());
        wn[QStringLiteral("alarmBits")] = wireToAlarmBits(alarmBitsToWire(wn.value(QStringLiteral("alarmBits")).toULongLong()));
        if (wn != an)
            return false;
    }
    return true;
}

QByteArray buildWebhookTest(int, const QVariantMap &v)
{
    const QVariantMap n = normalizedNotify(v);
    QByteArray b = "<WebhookNotificationTest version=\"1.1\">";
    b += el("platform", n.value(QStringLiteral("platform")).toString());
    for (const char *k : {"botToken", "chatId", "webhookUrl"}) {
        const QString s = n.value(QLatin1String(k)).toString();
        if (!s.isEmpty())
            b += el(k, s);
    }
    b += "</WebhookNotificationTest>";
    return wrap(b);
}

bool webhookSupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("webhook")) & 0x1);
}

bool webhookNotifySupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("webhook")) & 0x4);
}

// byChannel: an NVR's / hub's per-channel lists.
QVariantMap webhookNotifyRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    QVariantMap byChannel;
    for (auto it = a->cbegin(); it != a->cend(); ++it) {
        const QString &k = it.key();
        if (!k.startsWith(QLatin1String("ch")))
            continue;
        const int dot = k.indexOf(QLatin1Char('.'));
        bool ok = false;
        const int ch = k.mid(2, dot - 2).toInt(&ok);
        if (dot < 0 || !ok || byChannel.contains(QString::number(ch)))
            continue;
        const QHash<QString, int> sub = channelAbility(*a, k.left(dot + 1));
        byChannel.insert(QString::number(ch), alarmTypes(&sub));
    }
    const bool hostScope = !byChannel.isEmpty();
    QVariantMap r{{QStringLiteral("ipc"), !hostScope || isIpc(a)},
                  {QStringLiteral("byChannel"), byChannel}};
    if (hostScope)
        r.insert(QStringLiteral("alarmTypes"), byChannel.value(QStringLiteral("0")).toStringList());
    else
        r.insert(QStringLiteral("alarmTypes"), alarmTypes(a));
    return r;
}
} // namespace rl::bcfeatures
