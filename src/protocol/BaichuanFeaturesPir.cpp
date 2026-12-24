#include "BaichuanFeaturesInternal.h"

// The PIR Motion Sensor page (schedule, trigger interval) and Out-of-View
// Detection (angle, zone sliders).

namespace rl::bcfeatures {
using namespace detail;

// ---- rfAlarmCfg: the whole RF alarm (cmd 212 read, 213 write) -------------
//   rfID, enable, interval, maxAlarmTime (0x4d8); <sensitivity> 2 -> level 1,
//   3 -> level 2, any other -> 0; <sensiValue> raw (0x90); either one sets
//   "sensitivity valid" (0x89); reduceFalseAlarm (0x94); sensiAbility
//   (0x564); sensiMode low/medium/ high -> 0/1/2 (0x568); <timeBlockList> (0
//   <= begin <= end <= 23, else the read fails, an hour is set to 0x100 when
//   the block is enabled, 0 when not); <intervalList> and <maxAlarmTimeList>:
//   up to 31 <value> children; intervalUseRange, intervalSecMin,
//   intervalSecMax; <alarmHandle> items. The page's values are derived in the
//   UI from these and the range below (PirSection.qml).
//   <rfAlarmCfg version="1.1"><rfID/><enable/><interval/><mode/>
//   [<sensiMode/> only for mode 1] [<sensitivity>level + 1</sensitivity>
//   <sensiValue/><reduceFalseAlarm/> when the JSON had a sensitivity object]
//   <maxAlarmTime/>[<timeBlockList/> when the JSON had a schedule]
//   <alarmHandle/></rfAlarmCfg> with <mode> from JSON sensitivity.mode, which
//   the read never gives (so 0, no sensiMode); sensiValue = 101 - JSON value
//   when the value is non-zero (else 0). A run of set hours is enable 1.
//   Makes it one item and the writer sends
//   <item><channel>0</channel><handleType/> ("none" when empty).
namespace {
bool timeBlocks(const Node *list, QString *cells)
{
    *cells = QString(168, QLatin1Char('0'));
    if (!list)
        return true;
    int count = 0;
    for (const Node &tb : list->children) {
        if (count++ == 168)
            break;
        if (tb.name.compare(QLatin1String("timeBlock"), Qt::CaseInsensitive) != 0)
            return false;
        const Node *en = tb.child(u"enable");
        const Node *wd = tb.child(u"weekDay");
        const Node *bh = tb.child(u"beginHour");
        const Node *eh = tb.child(u"endHour");
        if (!en || !wd || !bh || !eh)
            return false;
        int day = -1;
        for (int d = 0; d < 7; ++d)
            if (wd->text.trimmed().compare(QLatin1String(kWeekDays[d]), Qt::CaseInsensitive) == 0)
                day = d;
        bool ok1 = false, ok2 = false;
        const int begin = bh->text.trimmed().toInt(&ok1);
        const int end = eh->text.trimmed().toInt(&ok2);
        if (day < 0 || !ok1 || !ok2 || begin < 0 || end > 23 || end < begin)
            return false;
        const QChar on = en->text.trimmed().toInt() != 0 ? QLatin1Char('1') : QLatin1Char('0');
        for (int h = begin; h <= end; ++h)
            (*cells)[day * 24 + h] = on;
    }
    return true;
}

QVariantList valueList(const Node *list)
{
    QVariantList out;
    if (!list)
        return out;
    for (const Node &c : list->children) {
        if (c.name.compare(QLatin1String("value"), Qt::CaseInsensitive) != 0)
            continue;
        out << int(c.text.trimmed().toInt());
        if (out.size() == 31)
            break;
    }
    return out;
}

} // namespace

QVariantMap parseRfAlarmCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"rfAlarmCfg", &n))
        return {};
    QString cells;
    if (!timeBlocks(n.child(u"timeBlockList"), &cells))
        return {};
    QVariantMap v;
    v.insert(QStringLiteral("rfID"), int(n.num(u"rfID")));
    v.insert(QStringLiteral("enable"), n.num(u"enable") != 0);
    v.insert(QStringLiteral("interval"), int(n.num(u"interval")));
    v.insert(QStringLiteral("maxAlarmTime"), int(n.num(u"maxAlarmTime")));
    const int s = int(n.num(u"sensitivity"));
    v.insert(QStringLiteral("level"), s == 2 ? 1 : s == 3 ? 2 : 0);
    v.insert(QStringLiteral("sensiValue"), int(n.num(u"sensiValue")));
    v.insert(QStringLiteral("sensValid"), n.child(u"sensitivity") != nullptr || n.child(u"sensiValue") != nullptr);
    v.insert(QStringLiteral("reduceFalseAlarm"), n.num(u"reduceFalseAlarm") != 0);
    v.insert(QStringLiteral("sensiAbility"), int(n.num(u"sensiAbility")));
    const QString mode = n.str(u"sensiMode");
    int sm = 0;
    if (mode.compare(QLatin1String("medium"), Qt::CaseInsensitive) == 0)
        sm = 1;
    else if (mode.compare(QLatin1String("high"), Qt::CaseInsensitive) == 0)
        sm = 2;
    v.insert(QStringLiteral("sensiMode"), sm);
    v.insert(QStringLiteral("schedule"), cells);
    v.insert(QStringLiteral("intervalList"), valueList(n.child(u"intervalList")));
    v.insert(QStringLiteral("maxAlarmTimeList"), valueList(n.child(u"maxAlarmTimeList")));
    v.insert(QStringLiteral("intervalUseRange"), n.num(u"intervalUseRange") != 0);
    v.insert(QStringLiteral("intervalSecMin"), int(n.num(u"intervalSecMin")));
    v.insert(QStringLiteral("intervalSecMax"), int(n.num(u"intervalSecMax")));
    int ht = 0;
    if (const Node *ah = n.child(u"alarmHandle")) {
        const Node *first = nullptr;
        for (const Node &it : ah->children) {
            if (it.name.compare(QLatin1String("item"), Qt::CaseInsensitive) != 0)
                continue;
            if (!first || it.num(u"channel", -1) == 0)
                first = &it;
            if (it.num(u"channel", -1) == 0)
                break;
        }
        if (first)
            ht = handleTypeBits(first->str(u"handleType"));
    }
    // snap 0x2, rec 0x4, push 0x200, audio 0x400 are kept.
    v.insert(QStringLiteral("handleBits"), ht & 0x606);
    return v;
}

// The value map is the read merged with the page's edits; the page adds
// "sendValue" (when it has one) and "sendOldLevel" (when it has one): see
// PirSection.qml.
QByteArray buildRfAlarmCfg(int, const QVariantMap &v)
{
    QByteArray b = "<rfAlarmCfg version=\"1.1\">";
    b += el("rfID", v.value(QStringLiteral("rfID")).toInt());
    b += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    b += el("interval", v.value(QStringLiteral("interval")).toInt());
    b += el("mode", 0);
    if (v.value(QStringLiteral("sensValid")).toBool()) {
        const int level = v.value(QStringLiteral("sendOldLevel"), 0).toInt();
        if (level >= 0 && level <= 2)
            b += el("sensitivity", level + 1);
        const int value = v.value(QStringLiteral("sendValue"), 0).toInt();
        b += el("sensiValue", value != 0 ? 101 - value : 0);
        b += el("reduceFalseAlarm", v.value(QStringLiteral("reduceFalseAlarm")).toBool() ? 1 : 0);
    }
    b += el("maxAlarmTime", v.value(QStringLiteral("maxAlarmTime")).toInt());
    // The IoT light's MD page leaves the schedule out, so no <timeBlockList>
    // is sent.
    if (!v.value(QStringLiteral("noSchedule")).toBool())
        b += "<timeBlockList>" + mdTimeBlocks(v.value(QStringLiteral("schedule")).toString()) + "</timeBlockList>";
    b += "<alarmHandle><item>" + el("channel", 0)
         + el("handleType", handleTypeString(v.value(QStringLiteral("handleBits")).toInt() & 0x606))
         + "</item></alarmHandle>";
    b += "</rfAlarmCfg>";
    return wrap(b);
}

// The range parts that come from the ability.
QVariantMap rfAlarmCfgRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    const bool item = a->contains(QStringLiteral("rfVersion"));
    const int rf = item ? a->value(QStringLiteral("rfVersion")) : a->value(QStringLiteral("host.rfVersion"));
    const int nrc = leaf(a, QStringLiteral("newRfCfg"));
    return {{QStringLiteral("rfV4"), rf == 4},
            {QStringLiteral("supportInterval"), (nrc & 0x1) != 0},
            {QStringLiteral("supportMaxAlarmTime"), (nrc & 0x2) != 0},
            {QStringLiteral("supportRfSchedule"), !supportEmailTask(a)}};
}

// Pir.ver > 0.
bool rfAlarmCfgSupported(const QHash<QString, int> *a)
{
    return a && supportRf(a);
}

// RfID always, then <enable>; no <timeBlockList> (needs <iInvalid> and
// <iTimeTable>) and no <alarmHandle> (needs <channelNum> and
// <triggeredHandleType>). The <Extension> (rfId, channelId when >= 0) is
// rfAlarmExtension's.
QByteArray buildRfAlarmEnable(int rfId, bool on)
{
    return wrap("<rfAlarmCfg version=\"1.1\">" + el("rfID", rfId) + el("enable", on ? 1 : 0) + "</rfAlarmCfg>");
}

// For the device (channel < 0), the host's <rfVersion> is 2 or 4 and
// deviceInfo is below 2. That field is the login DeviceInfo <rfNumber>; with
// it 0 the other test gives true too. Reads the device's, a channel id the
// channel's.
bool rfConfigAbility(const QHash<QString, int> &item, const QHash<QString, int> &host, int loginRfNumber,
                     bool device)
{
    auto ok = [](int v) { return v == 2 || v == 4; };
    if (device)
        return loginRfNumber < 2 && ok(host.value(QStringLiteral("rfVersion")));
    return ok(item.value(QStringLiteral("rfVersion")));
}

// ---- pirMotion: Out-of-View Detection (cmd 694 read, 695 write) -----------
// Up to three <pirCfg> items, each <position> (strcasestr left -> 0, right ->
// 1, middle -> 2) and <sensitivity>; <range><min/><max/></range>;
// <panDegrees>; <degreesRange> with up to five <degrees>. Value {enable,
// pirCfg [{position, sensitivity}], panDegrees}, range {position: always the
// three names, sensitivity {min, max}, panDegrees [degrees]}. The read's root
// is taken to be the write's (pirDtectCfg).
QVariantMap parsePirMotion(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"pirDtectCfg", &n))
        return {};
    static const char *const kPos[] = {"left", "right", "middle"};
    QVariantList items;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("pirCfg"), Qt::CaseInsensitive) != 0)
            continue;
        if (items.size() == 3)
            break;
        const QString p = c.str(u"position");
        int pos = 0;
        if (p.contains(QLatin1String("left"), Qt::CaseInsensitive))
            pos = 0;
        else if (p.contains(QLatin1String("right"), Qt::CaseInsensitive))
            pos = 1;
        else if (p.contains(QLatin1String("middle"), Qt::CaseInsensitive))
            pos = 2;
        items << QVariantMap{{QStringLiteral("position"), QString::fromLatin1(kPos[pos])},
                             {QStringLiteral("sensitivity"), int(c.num(u"sensitivity"))}};
    }
    QVariantList degrees;
    if (const Node *dr = n.child(u"degreesRange"))
        for (const Node &d : dr->children)
            if (d.name.compare(QLatin1String("degrees"), Qt::CaseInsensitive) == 0 && degrees.size() < 5)
                degrees << int(d.text.trimmed().toInt());
    const Node *r = n.child(u"range");
    QVariantMap v;
    v.insert(QStringLiteral("enable"), n.num(u"enable") != 0);
    v.insert(QStringLiteral("pirCfg"), items);
    v.insert(QStringLiteral("panDegrees"), int(n.num(u"panDegrees")));
    v.insert(QStringLiteral("sensMin"), r ? int(r->num(u"min")) : 0);
    v.insert(QStringLiteral("sensMax"), r ? int(r->num(u"max")) : 0);
    v.insert(QStringLiteral("degreesRange"), degrees);
    return v;
}

QByteArray buildPirMotion(int, const QVariantMap &v)
{
    QByteArray b = "<pirDtectCfg version=\"1.1\">";
    b += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    b += el("panDegrees", v.value(QStringLiteral("panDegrees")).toInt());
    const QVariantList items = v.value(QStringLiteral("pirCfg")).toList();
    for (int i = 0; i < items.size() && i < 3; ++i) {
        const QVariantMap it = items.at(i).toMap();
        b += "<pirCfg>" + el("position", it.value(QStringLiteral("position")).toString())
             + el("sensitivity", it.value(QStringLiteral("sensitivity")).toInt()) + "</pirCfg>";
    }
    b += "</pirDtectCfg>";
    return wrap(b);
}

bool pirMotionSupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("newRfCfg")) & 0x4);
}
} // namespace rl::bcfeatures
