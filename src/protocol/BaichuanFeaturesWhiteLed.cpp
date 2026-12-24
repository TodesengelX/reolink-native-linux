#include "BaichuanFeaturesInternal.h"

#include <QJsonValue>

// The floodlight / spotlight page and the Light Alarm page.

namespace rl::bcfeatures {
using namespace detail;

// ---- whiteLed: FloodlightTask (cmd 289 read, 290 write) -------------------
// Tags (case-insensitive).
//   <enable> and <alarmMode> both fill the same field (the later one wins).
//     The light mode, 0 off, 1 nightSmartMode, 2 alwaysOnAtNight, 3
//     timerMode, 4 scheduleMode, 5 smartMode, 6 autoMode, 7 lightingMode.
//     JSON enable = mode != 0, mode = that name; with mode 0 the JSON mode is
//     <lastAlarmMode>'s name (1-7; -1 when the tag is missing).
//   <auto_bright> 0 manual / 1 auto (0 when missing), <brightness_cur>,
//   <brightness_min>/<brightness_max> (range.brightness), <preview_auto>
//   (JSON autoByPreview = 1), <duration>, <schedule> startHour/startMin/
//   endHour/endMin (timerModeSchedule), <detectType> (vehicle 2, dog_cat 8,
//   package 0x10, nonmotorveh 0x20, movementDetect 0x40, missing = -1: no
//   JSON value and an empty range.detectType),
//   <customAiDetectList><item><modelID>, <lightSensThreshold> min/max (range)
//   lightCur/darkCur (value) lightDef/darkDef (range.initial),
//   <FloodlightScheduleList> maxNum + items enable/action/daymap/time/
//   timeStamp (scheduleModeSchedule), <nightLongViewMultiBrightness> enable,
//   alarmBrightness and alarmDelay {min max cur def}
//   (alwaysOnAtNightMultiBrightness), <lightAlarmSchedule> start/end H/M/S
//   (smartModeSchedule), <newColorTemperature> (colorTemperature),
//   <detectSmartAi><smartAiType><type/><index/> (type crossline 0, intrusion
//   1, loitering 2, legacy 3, loss 4; index is a bit mask, bit n = JSON
//   "<type><n>"), <configList><configItem><duration>...<defDuration>
//   (range.duration, range.initial.duration), <brightnessAlarmSL>,
//   <flickerDurationSL>, <alarmLightEnabledSL>, <alarmLightModeSL> flicker /
//   keepOn (alarmLightState), <flickerDurationListSL> (configItem durations,
//   range.flickerDurationList), <manualLightDuration> duration + durationList
//   "a,b,c".
// lastAlarmMode starts at -1; the rest is the read with one field changed.
// Order.
//   <FloodlightTask version="1.1"><channelId/><enable>mode</enable>
//   <alarmMode>mode</alarmMode><preview_auto/>[<auto_bright/> when >= 0]
//   [<brightness_cur/> unless auto_bright is 1]<duration/>[<detectType/>
//   unless -1][<lastAlarmMode/> unless -1]<newColorTemperature/>
//   <brightnessAlarmSL/><alarmLightEnabledSL/><alarmLightModeSL>flicker |
//   keepOn | unknown</alarmLightModeSL><flickerDurationSL/>
//   [<manualLightDuration><duration/></manualLightDuration>]
//   <Schedule>startHour startMin endHour endMin</Schedule>
//   <lightSensThreshold><lightCur/><darkCur/></lightSensThreshold>
//   <FloodlightScheduleList>[<item><enable/><timeStamp/><action/><daymap/>
//   <time>year month day hour minute second</time></item>]...
//   <nightLongViewMultiBrightness><enable/><alarmBrightness><cur/>
//   </alarmBrightness><alarmDelay><cur/></alarmDelay>
//   </nightLongViewMultiBrightness><lightAlarmSchedule>startHour startMin
//   endHour endMin</lightAlarmSchedule><detectSmartAi>[<smartAiType><type/>
//   <index/></smartAiType> per type with a bit set]</detectSmartAi>
//   <customAiDetectList>[<item><modelID/></item>]</customAiDetectList> The
//   JSON mode: enable false -> mode 0, lastAlarmMode = the mode's number;
//   enable true -> mode = the number (0 for an unknown name).
namespace {
const char *const kModes[] = {"", "nightSmartMode", "alwaysOnAtNight", "timerMode", "scheduleMode",
                              "smartMode", "autoMode", "lightingMode"};
const char *const kSmartTypes[] = {"crossline", "intrusion", "loitering", "legacy", "loss"};
const char *const kDays[] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};

int modeIndex(const QString &name)
{
    for (int i = 1; i < 8; ++i)
        if (name == QLatin1String(kModes[i]))
            return i;
    return 0;
}

// The comma list of kSmartAiTypes names, bit n = kSmartAiTypes[n].
int wireAiBits(const QString &s)
{
    int bits = 0;
    for (const QString &part : s.split(QLatin1Char(','), Qt::SkipEmptyParts))
        for (int i = 0; i < 7; ++i)
            if (part.trimmed().compare(QLatin1String(kSmartAiTypes[i]), Qt::CaseInsensitive) == 0)
                bits |= 1 << i;
    return bits;
}

QString wireAiString(int bits)
{
    QStringList out;
    for (int i = 0; i < 7; ++i)
        if (bits & (1 << i))
            out << QString::fromLatin1(kSmartAiTypes[i]);
    return out.join(QLatin1Char(','));
}

// The JSON detectType names -> the struct bits (Request: people bit 0,
// vehicle 1, dogCat or animal 3, nonMotorVehicle 5, movementDetect 6,
// package 4). The read gives the bits (detectBits); the UI names bit 3
// "animal" or "dogCat" by range.animalName as Respond does.
int detectBits(const QVariantList &names)
{
    int bits = 0;
    for (const QVariant &v : names) {
        const QString n = v.toString();
        if (n == QLatin1String("people"))
            bits |= 0x1;
        else if (n == QLatin1String("vehicle"))
            bits |= 0x2;
        else if (n == QLatin1String("dogCat") || n == QLatin1String("animal"))
            bits |= 0x8;
        else if (n == QLatin1String("nonMotorVehicle"))
            bits |= 0x20;
        else if (n == QLatin1String("movementDetect"))
            bits |= 0x40;
        else if (n == QLatin1String("package"))
            bits |= 0x10;
    }
    return bits;
}

QVariantList configDurations(const Node *list, int *def)
{
    QVariantList out;
    if (!list)
        return out;
    for (const Node &c : list->children) {
        if (c.name.compare(QLatin1String("configItem"), Qt::CaseInsensitive) == 0) {
            if (out.size() < 16)
                out << int(c.num(u"duration"));
        } else if (c.name.compare(QLatin1String("defDuration"), Qt::CaseInsensitive) == 0 && def) {
            *def = c.text.trimmed().toInt();
        }
    }
    return out;
}

QVariantMap hm(const Node *n, bool seconds)
{
    QVariantMap m{{QStringLiteral("startHour"), n ? int(n->num(u"startHour")) : 0},
                  {QStringLiteral("startMin"), n ? int(n->num(u"startMin")) : 0},
                  {QStringLiteral("endHour"), n ? int(n->num(u"endHour")) : 0},
                  {QStringLiteral("endMin"), n ? int(n->num(u"endMin")) : 0}};
    if (seconds) {
        m.insert(QStringLiteral("startSec"), n ? int(n->num(u"startSec")) : 0);
        m.insert(QStringLiteral("endSec"), n ? int(n->num(u"endSec")) : 0);
    }
    return m;
}

QByteArray hmXml(const char *root, const QVariantMap &m)
{
    return QByteArray("<") + root + ">" + el("startHour", m.value(QStringLiteral("startHour")).toInt())
           + el("startMin", m.value(QStringLiteral("startMin")).toInt())
           + el("endHour", m.value(QStringLiteral("endHour")).toInt())
           + el("endMin", m.value(QStringLiteral("endMin")).toInt()) + "</" + root + ">";
}
} // namespace

QVariantMap parseWhiteLed(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"FloodlightTask", &n))
        return {};
    // <enable> and <alarmMode> land in one field; the later tag wins.
    int mode = 0;
    int lastMode = -1;
    for (const Node &c : n.children) {
        if (c.name.compare(QLatin1String("enable"), Qt::CaseInsensitive) == 0
            || c.name.compare(QLatin1String("alarmMode"), Qt::CaseInsensitive) == 0)
            mode = c.text.trimmed().toInt();
        else if (c.name.compare(QLatin1String("lastAlarmMode"), Qt::CaseInsensitive) == 0)
            lastMode = c.text.trimmed().toInt();
    }
    QVariantMap v;
    v.insert(QStringLiteral("channelId"), int(n.num(u"channelId")));
    v.insert(QStringLiteral("alarmMode"), mode);
    v.insert(QStringLiteral("lastAlarmMode"), lastMode);
    if (mode >= 0 && mode < 8) {
        v.insert(QStringLiteral("enable"), mode != 0);
        const int shown = mode != 0 ? mode : lastMode;
        if (shown >= 1 && shown <= 7)
            v.insert(QStringLiteral("mode"), QString::fromLatin1(kModes[shown]));
    }
    // No <auto_bright>: the reader leaves -1, Respond omits autoBrightness
    // and the writer then omits the tag too.
    if (n.child(u"auto_bright"))
        v.insert(QStringLiteral("autoBrightness"),
                 n.num(u"auto_bright") != 0 ? QStringLiteral("auto") : QStringLiteral("manual"));
    v.insert(QStringLiteral("brightness"), int(n.num(u"brightness_cur")));
    v.insert(QStringLiteral("brightnessMin"), int(n.num(u"brightness_min")));
    v.insert(QStringLiteral("brightnessMax"), int(n.num(u"brightness_max")));
    v.insert(QStringLiteral("autoByPreview"), n.num(u"preview_auto") == 1);
    v.insert(QStringLiteral("duration"), int(n.num(u"duration")));
    v.insert(QStringLiteral("timerModeSchedule"), hm(n.child(u"schedule"), false));
    // -1 (no tag): no value, and the range offers no detection types.
    const Node *dt = n.child(u"detectType");
    v.insert(QStringLiteral("detectBits"), dt ? wireAiBits(dt->text) : -1);
    QVariantList models;
    if (const Node *cl = n.child(u"customAiDetectList"))
        for (const Node &it : cl->children)
            if (it.name.compare(QLatin1String("item"), Qt::CaseInsensitive) == 0 && models.size() < 20)
                models << it.str(u"modelID");
    v.insert(QStringLiteral("customAiDetectList"), models);
    const Node *th = n.child(u"lightSensThreshold");
    v.insert(QStringLiteral("lightSensThreshold"),
             QVariantMap{{QStringLiteral("light"), th ? int(th->num(u"lightCur")) : 0},
                         {QStringLiteral("dark"), th ? int(th->num(u"darkCur")) : 0}});
    v.insert(QStringLiteral("sensMin"), th ? int(th->num(u"min")) : 0);
    v.insert(QStringLiteral("sensMax"), th ? int(th->num(u"max")) : 0);
    v.insert(QStringLiteral("sensLightDef"), th ? int(th->num(u"lightDef")) : 0);
    v.insert(QStringLiteral("sensDarkDef"), th ? int(th->num(u"darkDef")) : 0);
    QVariantList sched;
    int maxNum = 0;
    if (const Node *sl = n.child(u"FloodlightScheduleList")) {
        maxNum = int(sl->num(u"maxNum"));
        for (const Node &it : sl->children) {
            if (it.name.compare(QLatin1String("item"), Qt::CaseInsensitive) != 0 || sched.size() >= 64)
                continue;
            const int days = int(it.num(u"daymap"));
            QVariantList dayMap;
            for (int d = 0; d < 7; ++d)
                if (days & (1 << d))
                    dayMap << QString::fromLatin1(kDays[d]);
            const Node *t = it.child(u"time");
            const auto tv = [t](QStringView a, QStringView b = {}) {
                if (!t)
                    return 0;
                if (t->child(a))
                    return int(t->num(a));
                return b.isEmpty() ? 0 : int(t->num(b));
            };
            sched << QVariantMap{{QStringLiteral("valid"), it.num(u"enable") != 0},
                                 {QStringLiteral("action"), it.num(u"action") != 0},
                                 {QStringLiteral("days"), days},
                                 {QStringLiteral("dayMap"), dayMap},
                                 {QStringLiteral("time"),
                                  QVariantMap{{QStringLiteral("year"), tv(u"year")},
                                              {QStringLiteral("month"), tv(u"month")},
                                              {QStringLiteral("day"), tv(u"day")},
                                              {QStringLiteral("hour"), tv(u"hour")},
                                              {QStringLiteral("min"), tv(u"minute", u"min")},
                                              {QStringLiteral("second"), tv(u"second")}}},
                                 {QStringLiteral("timeStamp"), int(it.num(u"timeStamp"))}};
        }
    }
    v.insert(QStringLiteral("scheduleModeSchedule"), sched);
    v.insert(QStringLiteral("scheduleModeScheduleMaxNum"), maxNum);
    const Node *mb = n.child(u"nightLongViewMultiBrightness");
    const Node *ab = mb ? mb->child(u"alarmBrightness") : nullptr;
    const Node *ad = mb ? mb->child(u"alarmDelay") : nullptr;
    v.insert(QStringLiteral("alwaysOnAtNightMultiBrightness"),
             QVariantMap{{QStringLiteral("enable"), mb && mb->num(u"enable") != 0},
                         {QStringLiteral("alarmBrightness"), ab ? int(ab->num(u"cur")) : 0},
                         {QStringLiteral("alarmDelay"), ad ? int(ad->num(u"cur")) : 0}});
    v.insert(QStringLiteral("multiMin"), ab ? int(ab->num(u"min")) : 0);
    v.insert(QStringLiteral("multiMax"), ab ? int(ab->num(u"max")) : 0);
    v.insert(QStringLiteral("multiDef"), ab ? int(ab->num(u"def")) : 0);
    v.insert(QStringLiteral("multiDelayDef"), ad ? int(ad->num(u"def")) : 0);
    v.insert(QStringLiteral("smartModeSchedule"), hm(n.child(u"lightAlarmSchedule"), true));
    // No tag: the reader's -1 is carried through Respond and written back as
    // -1.
    v.insert(QStringLiteral("colorTemperature"),
             n.child(u"newColorTemperature") ? int(n.num(u"newColorTemperature")) : -1);
    // Per type: the last <smartAiType> of a type wins.
    QVariantMap smart;
    if (const Node *ds = n.child(u"detectSmartAi")) {
        int count = 0;
        for (const Node &it : ds->children) {
            if (it.name.compare(QLatin1String("smartAiType"), Qt::CaseInsensitive) != 0 || count++ >= 16)
                continue;
            const QString t = it.str(u"type");
            for (int k = 0; k < 5; ++k)
                if (t.compare(QLatin1String(kSmartTypes[k]), Qt::CaseInsensitive) == 0)
                    smart.insert(QString::fromLatin1(kSmartTypes[k]), int(it.num(u"index")));
        }
    }
    QVariantList smartNames;
    for (int k = 0; k < 5; ++k) {
        const int bits = smart.value(QString::fromLatin1(kSmartTypes[k]), 0).toInt();
        for (int b = 0; b < 3; ++b)
            if (bits & (1 << b))
                smartNames << QString::fromLatin1(kSmartTypes[k]) + QString::number(b);
    }
    v.insert(QStringLiteral("detectSmartAi"), smartNames);
    int defDuration = 0;
    const Node *cfgList = n.child(u"configList");
    v.insert(QStringLiteral("durationList"), configDurations(cfgList, &defDuration));
    v.insert(QStringLiteral("hasDurationList"), cfgList != nullptr);
    v.insert(QStringLiteral("defDuration"), defDuration);
    v.insert(QStringLiteral("soundLightAlarmBrightness"), int(n.num(u"brightnessAlarmSL")));
    v.insert(QStringLiteral("soundLightFlickerDuration"), int(n.num(u"flickerDurationSL")));
    // Flicker 0, keepOn 1, other 2; no tag stays 0 (flicker). Respond gives a
    // mode only for 0 and 1.
    const QString alm = n.child(u"alarmLightModeSL") ? n.str(u"alarmLightModeSL") : QStringLiteral("flicker");
    QVariantMap als{{QStringLiteral("enable"), n.num(u"alarmLightEnabledSL") != 0}};
    if (alm.compare(QLatin1String("flicker"), Qt::CaseInsensitive) == 0)
        als.insert(QStringLiteral("mode"), QStringLiteral("flicker"));
    else if (alm.compare(QLatin1String("keepOn"), Qt::CaseInsensitive) == 0)
        als.insert(QStringLiteral("mode"), QStringLiteral("keepOn"));
    v.insert(QStringLiteral("alarmLightState"), als);
    v.insert(QStringLiteral("flickerDurationList"), configDurations(n.child(u"flickerDurationListSL"), nullptr));
    if (const Node *ml = n.child(u"manualLightDuration")) {
        QVariantList list;
        for (const QString &s : ml->str(u"durationList").split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            bool ok = false;
            const int d = s.trimmed().toInt(&ok);
            if (!ok)
                break;
            list << d;
        }
        v.insert(QStringLiteral("manualLightDuration"), QVariantMap{{QStringLiteral("duration"), int(ml->num(u"duration"))}});
        v.insert(QStringLiteral("manualDurationList"), list);
    }
    return v;
}

QByteArray buildWhiteLed(int channel, const QVariantMap &v)
{
    const int idx = modeIndex(v.value(QStringLiteral("mode")).toString());
    const bool on = v.value(QStringLiteral("enable")).toBool();
    const int mode = on ? idx : 0;
    const int last = on ? -1 : (idx > 0 ? idx : -1);
    // -1 = no autoBrightness: no <auto_bright>, brightness_cur still written.
    const int autoBright = !v.contains(QStringLiteral("autoBrightness")) ? -1
                           : v.value(QStringLiteral("autoBrightness")).toString() == QLatin1String("auto") ? 1 : 0;
    QByteArray b = "<FloodlightTask version=\"1.1\">";
    b += el("channelId", channel);
    b += el("enable", mode);
    b += el("alarmMode", mode);
    b += el("preview_auto", v.value(QStringLiteral("autoByPreview")).toBool() ? 1 : 0);
    if (autoBright >= 0)
        b += el("auto_bright", autoBright);
    if (autoBright != 1)
        b += el("brightness_cur", v.value(QStringLiteral("brightness")).toInt());
    b += el("duration", v.value(QStringLiteral("duration")).toInt());
    // detectType: the JSON names when the device has the field. Respond gives
    // no detectType for "none" (bits 0), so Request leaves -1 and the writer
    // omits the tag.
    if (v.value(QStringLiteral("detectBits"), -1).toInt() != -1) {
        const int bits = v.contains(QStringLiteral("detectType"))
                             ? detectBits(v.value(QStringLiteral("detectType")).toList())
                             : v.value(QStringLiteral("detectBits")).toInt();
        if (bits > 0)
            b += el("detectType", wireAiString(bits));
    }
    if (last != -1)
        b += el("lastAlarmMode", last);
    b += el("newColorTemperature", v.value(QStringLiteral("colorTemperature"), -1).toInt());
    b += el("brightnessAlarmSL", v.value(QStringLiteral("soundLightAlarmBrightness")).toInt());
    const QVariantMap als = v.value(QStringLiteral("alarmLightState")).toMap();
    b += el("alarmLightEnabledSL", als.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    const QString alm = als.value(QStringLiteral("mode")).toString();
    // Request only sets 0 (default) or 1: flicker unless keepOn.
    b += el("alarmLightModeSL", alm == QLatin1String("keepOn") ? QStringLiteral("keepOn") : QStringLiteral("flicker"));
    b += el("flickerDurationSL", v.value(QStringLiteral("soundLightFlickerDuration")).toInt());
    if (v.contains(QStringLiteral("manualLightDuration")))
        b += "<manualLightDuration>"
             + el("duration", v.value(QStringLiteral("manualLightDuration")).toMap().value(QStringLiteral("duration")).toInt())
             + "</manualLightDuration>";
    b += hmXml("Schedule", v.value(QStringLiteral("timerModeSchedule")).toMap());
    const QVariantMap th = v.value(QStringLiteral("lightSensThreshold")).toMap();
    b += "<lightSensThreshold>" + el("lightCur", th.value(QStringLiteral("light")).toInt())
         + el("darkCur", th.value(QStringLiteral("dark")).toInt()) + "</lightSensThreshold>";
    b += "<FloodlightScheduleList>";
    const QVariantList sched = v.value(QStringLiteral("scheduleModeSchedule")).toList();
    for (int i = 0; i < sched.size() && i < 64; ++i) {
        const QVariantMap it = sched.at(i).toMap();
        int days = 0;
        if (it.contains(QStringLiteral("dayMap"))) {
            for (const QVariant &d : it.value(QStringLiteral("dayMap")).toList())
                for (int k = 0; k < 7; ++k)
                    if (d.toString() == QLatin1String(kDays[k]))
                        days |= 1 << k;
        } else {
            days = it.value(QStringLiteral("days")).toInt();
        }
        const QVariantMap t = it.value(QStringLiteral("time")).toMap();
        b += "<item>" + el("enable", it.value(QStringLiteral("valid")).toBool() ? 1 : 0)
             + el("timeStamp", it.value(QStringLiteral("timeStamp")).toInt())
             + el("action", it.value(QStringLiteral("action")).toBool() ? 1 : 0) + el("daymap", days) + "<time>"
             + el("year", t.value(QStringLiteral("year")).toInt()) + el("month", t.value(QStringLiteral("month")).toInt())
             + el("day", t.value(QStringLiteral("day")).toInt()) + el("hour", t.value(QStringLiteral("hour")).toInt())
             + el("minute", t.value(QStringLiteral("min")).toInt())
             + el("second", t.value(QStringLiteral("second")).toInt()) + "</time></item>";
    }
    b += "</FloodlightScheduleList>";
    const QVariantMap mb = v.value(QStringLiteral("alwaysOnAtNightMultiBrightness")).toMap();
    b += "<nightLongViewMultiBrightness>" + el("enable", mb.value(QStringLiteral("enable")).toBool() ? 1 : 0)
         + "<alarmBrightness>" + el("cur", mb.value(QStringLiteral("alarmBrightness")).toInt()) + "</alarmBrightness>"
         + "<alarmDelay>" + el("cur", mb.value(QStringLiteral("alarmDelay")).toInt()) + "</alarmDelay>"
         + "</nightLongViewMultiBrightness>";
    b += hmXml("lightAlarmSchedule", v.value(QStringLiteral("smartModeSchedule")).toMap());
    // Request: a name ending in 0-2 after a known type sets that bit.
    int smart[5] = {0, 0, 0, 0, 0};
    for (const QVariant &s : v.value(QStringLiteral("detectSmartAi")).toList()) {
        const QString name = s.toString();
        if (name.size() < 2)
            continue;
        const QChar last = name.back();
        if (last < QLatin1Char('0') || last > QLatin1Char('2'))
            continue;
        for (int k = 0; k < 5; ++k)
            if (name.startsWith(QLatin1String(kSmartTypes[k])))
                smart[k] |= 1 << (last.unicode() - '0');
    }
    b += "<detectSmartAi>";
    for (int k = 0; k < 5; ++k)
        if (smart[k])
            b += "<smartAiType>" + el("type", QString::fromLatin1(kSmartTypes[k])) + el("index", smart[k])
                 + "</smartAiType>";
    b += "</detectSmartAi>";
    b += "<customAiDetectList>";
    const QVariantList models = v.value(QStringLiteral("customAiDetectList")).toList();
    for (int i = 0; i < models.size() && i < 20; ++i)
        b += "<item>" + el("modelID", models.at(i).toString()) + "</item>";
    b += "</customAiDetectList>";
    b += "</FloodlightTask>";
    return wrap(b);
}

// The ability half of the JSON range. All but two are the channel's
// <ledCtrl>.
//   bit 2 brightness, 3 supportAutoByPreview, 4 alwaysOnAtNight, 5 timerMode
//   (Schedule), (ledCtrl & 0x42) == 2 nightSmartMode, 7 lightSensThreshold
//   (Threshold), 8 scheduleMode, 9 alwaysOnAtNightMultiBrightness, 13
//   smartMode, 14 autoMode, 16 supportScheduleModeV2, 17 colorTemperature, 18
//   supportFloodlightAutoIndependent, 19 supportFloodlightFlicker, 20
//   supportFloodlightPerimeterProtection, 22 lightingMode. detectType: people
//   with <aitype> bit 1 or YOLO-World (<aitype> bit 23), vehicle bit 2 or
//   YOLO-World, then "animal" with <aiAnimalType> bit 0 or YOLO-World, else
//   "dogCat" with <aitype> bit 4; nonMotorVehicle and package with
//   YOLO-World; The JSON value names bit 3 "animal" when <aiAnimalType> bit
//   0, else "dogCat".
QVariantMap whiteLedRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    const quint32 led = quint32(leaf(a, QStringLiteral("ledCtrl")));
    const quint32 ai = quint32(leaf(a, QStringLiteral("aitype")));
    const bool yolo = (ai >> 23) & 1u;
    const bool animal = leaf(a, QStringLiteral("aiAnimalType")) & 1;
    const auto bit = [led](int n) { return ((led >> n) & 1u) != 0; };
    QVariantList modes;
    if ((led & 0x42) == 2)
        modes << QStringLiteral("nightSmartMode");
    if (bit(4))
        modes << QStringLiteral("alwaysOnAtNight");
    if (bit(5))
        modes << QStringLiteral("timerMode");
    if (bit(8))
        modes << QStringLiteral("scheduleMode");
    if (bit(13))
        modes << QStringLiteral("smartMode");
    if (bit(14))
        modes << QStringLiteral("autoMode");
    if (bit(22))
        modes << QStringLiteral("lightingMode");
    QVariantList types;
    if (((ai >> 1) & 1u) || yolo)
        types << QStringLiteral("people");
    if (((ai >> 2) & 1u) || yolo)
        types << QStringLiteral("vehicle");
    if (yolo)
        types << QStringLiteral("nonMotorVehicle");
    if (animal || yolo)
        types << QStringLiteral("animal");
    else if ((ai >> 4) & 1u)
        types << QStringLiteral("dogCat");
    if (yolo)
        types << QStringLiteral("package");
    if (leaf(a, QStringLiteral("newRfCfg")) & 0x4)
        types << QStringLiteral("movementDetect");
    // A device of type 11 gets this list first, then (falling through) the
    // <configList> durations too.
    QVariantList typeDurations;
    if (a->value(kDeviceTypeKey) == 11)
        for (int d : {5, 10, 20, 30, 45, 60, 120, 180, 240, 300, 600})
            typeDurations << d;
    return {{QStringLiteral("mode"), modes},
            {QStringLiteral("typeDurationList"), typeDurations},
            {QStringLiteral("supportBrightness"), bit(2)},
            {QStringLiteral("supportAutoByPreview"), bit(3)},
            {QStringLiteral("supportThreshold"), bit(7)},
            {QStringLiteral("supportMultiBrightness"), bit(9)},
            {QStringLiteral("supportScheduleModeV2"), bit(16)},
            {QStringLiteral("supportColorTemperature"), bit(17)},
            {QStringLiteral("supportFloodlightAutoIndependent"), bit(18)},
            {QStringLiteral("supportFloodlightFlicker"), bit(19)},
            {QStringLiteral("supportFloodlightPerimeterProtection"), bit(20)},
            {QStringLiteral("detectType"), types},
            {QStringLiteral("animalName"), animal},
            {QStringLiteral("yoloWorld"), yolo},
            {QStringLiteral("nightVisionMode"), nightVisionModeSupported(a)},
            {QStringLiteral("battery"), isIpc(a) && leaf(a, QStringLiteral("battery")) > 0}};
}

// Behind the light page's white-light module (<ledCtrl> bit 1).
bool whiteLedSupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("ledCtrl")) & 0x2);
}

// Read-back: every key written comes back the same.
bool whiteLedReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it) {
        // brightness_cur is left out while auto_bright is 1.
        if (it.key() == QLatin1String("brightness")
            && after.value(QStringLiteral("autoBrightness")).toString() == QLatin1String("auto"))
            continue;
        if (it.key() == QLatin1String("detectType")) {
            if (detectBits(it.value().toList()) != after.value(QStringLiteral("detectBits")).toInt())
                return false;
            continue;
        }
        if (QJsonValue::fromVariant(it.value()) != QJsonValue::fromVariant(after.value(it.key())))
            return false;
    }
    return true;
}

} // namespace rl::bcfeatures
