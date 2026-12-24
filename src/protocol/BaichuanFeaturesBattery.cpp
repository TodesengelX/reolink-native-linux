#include "BaichuanFeaturesInternal.h"

// Battery state (AI extended recording's battery branches) and the Battery
// page. The Recording page reads the first three; the Battery
// page also writes the working mode (627 / 772) and the wired custom config
// (780).
// 1. <powerSupplyStatus> normal / lowChargeOnly / disconnected / tooLow /
//    tooHigh (else unknown), = the tag was there. Writes
//    value.powerSupplyStatus from the table (the same names, 0 = "unknown")
//    and in range
//    It needs the reply, so it's in the value. Read on a battery camera only
//    (cmd-199 <battery>, as elsewhere).
//    Presets batteryMode, pirSensitive, autoLongrun, aiExtendRecord,
//    longRunModeEnable, longRunModeFps, powerModeFps to -1 and reads the
//    ints, the strings supportBatteryMode, supportBatteryAovMode,
//    batteryModeStr, recommendMode, planTime and typeScheduleList.
//    <batteryMode> 0 optimizedMoniteringMode, 1 longrunMode, 2
//    balancedMoniteringMode, 3 diyMode, anything else the <batteryModeStr>
//    text. Value.mode = that name, value.aiExtendRecord only when not -1,
//    range.supportAiExtendRecord = aiExtendRecord != -1. Gate:
//    supportBatteryMode above.
// 3. Writes those names, else "unknown". Read instead of the battery mode
//    while the camera is on mains and supportAdapterMode.
namespace rl::bcfeatures {

using namespace detail;

namespace {

int batteryModeBits(const QHash<QString, int> *a)
{
    return leaf(a, QStringLiteral("batteryMode")) | leaf(a, QStringLiteral("host.batteryMode"));
}

QString oneOf(const QString &text, std::initializer_list<const char *> names, const char *fallback)
{
    for (const char *n : names)
        if (text.compare(QLatin1String(n), Qt::CaseInsensitive) == 0)
            return QString::fromLatin1(n);
    return QString::fromLatin1(fallback);
}

} // namespace

// Its "not an NVR / Home Hub" half is about the host's own settings; these
// features are only fetched for camera rows (a channel behind an NVR or hub
// counts its own <battery>, a lone camera its own or the host leaf).
bool batteryDeviceSupported(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    return leaf(a, QStringLiteral("battery")) > 0 || (isIpc(a) && leaf(a, QStringLiteral("host.battery")) > 0);
}

// Enum text out of range leaves the key out, as the responder skips it.
QVariantMap parseBatteryInfo(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"BatteryInfo", &n))
        return {};
    QVariantMap v;
    // Strncasecmp(value, literal, strlen(literal)) in this order, so the
    // value need only start with it.
    const Node *ps = n.child(u"powerSupplyStatus");
    QString supply = QStringLiteral("unknown");
    if (ps) {
        const QString t = ps->text.trimmed();
        for (const char *lit : {"normal", "lowChargeOnly", "disconnected", "tooLow", "tooHigh"})
            if (t.startsWith(QLatin1String(lit), Qt::CaseInsensitive)) {
                supply = QLatin1String(lit);
                break;
            }
    }
    v.insert(QStringLiteral("powerSupplyStatus"), supply);
    v.insert(QStringLiteral("hasPowerSupplyStatus"), ps != nullptr);
    static const char *const kTypes[] = {"unknown", "dry", "charge"};
    const qint64 ver = n.num(u"batteryVersion");
    v.insert(QStringLiteral("batteryType"), QString::fromLatin1(kTypes[ver >= 0 && ver <= 2 ? ver : 0]));
    v.insert(QStringLiteral("voltage"), n.num(u"voltage"));
    v.insert(QStringLiteral("current"), n.num(u"current"));
    v.insert(QStringLiteral("temperature"), n.num(u"temperature"));
    v.insert(QStringLiteral("batteryPercent"), n.num(u"batteryPercent"));
    v.insert(QStringLiteral("lowPower"), n.num(u"lowPower") == 1);
    const QString cs = n.str(u"chargeStatus");
    v.insert(QStringLiteral("chargeStatus"), cs.compare(u"charging", Qt::CaseInsensitive) == 0 ? QStringLiteral("charging")
                                             : cs.compare(u"chargeComplete", Qt::CaseInsensitive) == 0
                                                 ? QStringLiteral("completed")
                                                 : QStringLiteral("none"));
    static const char *const kAdapter[][2] = {{"adapter", "adapter"}, {"solarPanel", "solarPanels"},
                                              {"ACAdapter", "ACAdapter"}, {"DCAdapter", "DCAdapter"}};
    const QString as = n.str(u"adapterStatus");
    QString adapter = QStringLiteral("none");
    for (const auto &m : kAdapter)
        if (as.compare(QLatin1String(m[0]), Qt::CaseInsensitive) == 0)
            adapter = QString::fromLatin1(m[1]);
    v.insert(QStringLiteral("adapterStatus"), adapter);
    v.insert(QStringLiteral("exceptionCode"), n.num(u"batteryException"));
    v.insert(QStringLiteral("adcOfPartA"), n.num(u"batteryAadc"));
    v.insert(QStringLiteral("adcOfPartB"), n.num(u"batteryBadc"));
    return v;
}

bool channelRecordVer(const QHash<QString, int> *a)
{
    bool listed = false;
    const int v = leaf(a, QStringLiteral("recordCfg"), &listed);
    const bool cfg = listed ? ((v & 0xff) != 0 || (v & 0x20) || (v & 0x40))
                            : !(leaf(a, QStringLiteral("battery")) > 0);
    return (recordBlockGate(a) && cfg) || (supportRf(a) && !supportEmailTask(a));
}

QVariantMap batteryInfoRange(const QHash<QString, int> *a)
{
    const int bits = a ? batteryModeBits(a) : 0;
    const auto both = [a](const char *k) {
        return a ? (a->value(QString::fromLatin1(k)) | a->value(QStringLiteral("host.") + QString::fromLatin1(k))) : 0;
    };
    bool anaListed = false;
    const int ana = a ? leaf(a, QStringLiteral("batAnalysis"), &anaListed) : 0;
    return {{QStringLiteral("supportBatteryMode"), (bits & 0x21) != 0},
            {QStringLiteral("supportAdapterMode"), (bits & 0x40) != 0},
            // <largeBattery> bit 0, channel or device block.
            {QStringLiteral("supportLargeBattery"), (both("largeBattery") & 1) != 0},
            // Device ability, the host <IOTLink> byte (bit 3 = peripheral
            // list).
            {QStringLiteral("supportDongleLargeBattery"), a && (leaf(a, QStringLiteral("host.IOTLink")) & 0x10) != 0},
            // <largeBattery> bit 3.
            {QStringLiteral("supportNoBuiltInBattery"), (both("largeBattery") & 8) != 0},
            // <batteryVersion> bit 2.
            {QStringLiteral("supportBatteryType"), (both("batteryVersion") & 4) != 0},
            // <batteryMode> bit 8.
            {QStringLiteral("supportSwitchBatteryAdapterMode"), (bits & 0x100) != 0},
            // The channel block's <batAnalysis> listed and bit 0 (no host
            // fallback).
            {QStringLiteral("supportBatteryAnalysis"), anaListed && (ana & 1)},
            {QStringLiteral("doorbell"), a && isDoorbellDevice(a)},
            // The electric strike link the switch turns off (797).
            {QStringLiteral("supportDoorLock"), doorLockSupported(a)},
            // The preRecord / powerMode gates.
            {QStringLiteral("supportLongRunPreRecord"), a && preRecordSupported(a)},
            {QStringLiteral("supportPowerMode"), a && powerModeRange(a).value(QStringLiteral("supportPowerMode")).toBool()},
            {QStringLiteral("pir"), a && supportRf(a)},
            {QStringLiteral("record"), a && (isIpc(a) ? maintenanceRange(a).value(QStringLiteral("record")).toBool()
                                                      : channelRecordVer(a))}};
}

// ---- The Battery page's working mode --------------------------------------
// Value{mode, recommendMode = <recommendMode> split on ",", pirEnable (bool),
// pirCdSec, recEnable (bool), recordTimeSec, pirSensitive = 101 - wire (only
// when != -1), autoLongRun (bool, != -1), aiExtendRecord, longRunModeEnable
// (bool), longRunModeFps (each != -1), preRecordCfg{mode =
// ["alwaysOn","planTime"][usePlanList] (<= 1), planTime[] as the pre-record
// page's}, timeTable (typeScheduleList), powerModeFps (!= -1)};
// range{mode{normal = <supportBatteryMode> split, aov =
// <supportBatteryAovMode> split}, supportPirSensitive / supportAutoLongRun /
// supportAiExtendRecord / supportLongRunModeEnable / supportLongRunModeFps /
// supportPowerModeFps = field != -1, supportPlanTime / supportTimeTable =
// bits 0 / 1 of, which the parser sets on any <planTime> / a
// <typeScheduleList> tag}. Range keys ride in the value here.
// pirSensitive goes out as 101 - value when the value is non-zero, else 0;
// absent ints and bools stay 0. The writer: <BatteryMode
// version="1.1"><batteryMode>0-3</batteryMode> for the four V1 names, else
// <batteryModeStr>name; flag 1 stops there.
namespace {
const char *const kV1Modes[] = {"optimizedMoniteringMode", "longrunMode", "balancedMoniteringMode", "diyMode"};

QVariantList commaList(const QString &s)
{
    QVariantList out;
    for (const QString &t : s.split(QLatin1Char(','), Qt::SkipEmptyParts))
        if (!t.trimmed().isEmpty())
            out << t.trimmed();
    return out;
}
} // namespace

QVariantMap parseBatteryMode(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"BatteryMode", &n))
        return {};
    const qint64 m = n.num(u"batteryMode", -1);
    const QString mode = m >= 0 && m <= 3 ? QString::fromLatin1(kV1Modes[m]) : n.str(u"batteryModeStr");
    QVariantMap v{{QStringLiteral("mode"), mode},
                  {QStringLiteral("recommendMode"), commaList(n.str(u"recommendMode"))},
                  {QStringLiteral("pirEnable"), n.num(u"pirEnable") != 0},
                  {QStringLiteral("pirCdSec"), n.num(u"pirCdSec")},
                  {QStringLiteral("recEnable"), n.num(u"recEnable") != 0},
                  {QStringLiteral("recordTimeSec"), int(n.num(u"recordTimeSec"))}};
    const qint64 sens = n.num(u"pirSensitive", -1), autoLr = n.num(u"autoLongrun", -1),
                 ext = n.num(u"aiExtendRecord", -1), lrEn = n.num(u"longRunModeEnable", -1),
                 lrFps = n.num(u"longRunModeFps", -1), pmFps = n.num(u"powerModeFps", -1);
    if (sens != -1)
        v.insert(QStringLiteral("pirSensitive"), 101 - sens);
    if (autoLr != -1)
        v.insert(QStringLiteral("autoLongRun"), autoLr != 0);
    // aiExtendRecord stays in the value as -1 for the Recording page's
    // readers (supportAiExtendRecord says whether the JSON had it).
    v.insert(QStringLiteral("aiExtendRecord"), int(ext));
    if (lrEn != -1)
        v.insert(QStringLiteral("longRunModeEnable"), lrEn != 0);
    if (lrFps != -1)
        v.insert(QStringLiteral("longRunModeFps"), lrFps);
    if (pmFps != -1)
        v.insert(QStringLiteral("powerModeFps"), pmFps);
    QVariantList plans;
    for (const Node &c : n.children)
        if (c.name.compare(u"planTime", Qt::CaseInsensitive) == 0 && plans.size() < 24)
            plans << planTimeEntry(c);
    QVariantMap pre{{QStringLiteral("planTime"), plans}};
    const qint64 use = n.num(u"usePlanList");
    if (use >= 0 && use <= 1)
        pre.insert(QStringLiteral("mode"), QLatin1String(use ? "planTime" : "alwaysOn"));
    v.insert(QStringLiteral("preRecordCfg"), pre);
    v.insert(QStringLiteral("timeTable"), timeTableFromXml(n.child(u"typeScheduleList")));
    v.insert(QStringLiteral("rangeMode"), QVariantMap{{QStringLiteral("normal"), commaList(n.str(u"supportBatteryMode"))},
                                                      {QStringLiteral("aov"), commaList(n.str(u"supportBatteryAovMode"))}});
    v.insert(QStringLiteral("supportPirSensitive"), sens != -1);
    v.insert(QStringLiteral("supportAutoLongRun"), autoLr != -1);
    v.insert(QStringLiteral("supportAiExtendRecord"), ext != -1);
    v.insert(QStringLiteral("supportLongRunModeEnable"), lrEn != -1);
    v.insert(QStringLiteral("supportLongRunModeFps"), lrFps != -1);
    v.insert(QStringLiteral("supportPowerModeFps"), pmFps != -1);
    v.insert(QStringLiteral("supportPlanTime"), n.child(u"planTime") != nullptr);
    v.insert(QStringLiteral("supportTimeTable"), n.child(u"typeScheduleList") != nullptr);
    return v;
}

QByteArray buildBatteryMode(int, const QVariantMap &v)
{
    const QString mode = v.value(QStringLiteral("mode")).toString();
    QByteArray x = "<BatteryMode version=\"1.1\">";
    int idx = -1;
    for (int i = 0; i < 4; ++i)
        if (mode == QLatin1String(kV1Modes[i]))
            idx = i;
    x += idx >= 0 ? el("batteryMode", idx) : el("batteryModeStr", mode);
    if (v.value(QStringLiteral("modeOnly")).toBool() || !v.contains(QStringLiteral("pirEnable")))
        return wrap(x + "</BatteryMode>");
    const auto num = [&v](const char *k) { return v.value(QString::fromLatin1(k)).toLongLong(); };
    const auto flag = [&v](const char *k) { return v.value(QString::fromLatin1(k)).toBool() ? 1 : 0; };
    const qint64 sens = num("pirSensitive");
    x += el("pirCdSec", num("pirCdSec")) + el("recordTimeSec", num("recordTimeSec")) + el("pirEnable", flag("pirEnable"))
         + el("recEnable", flag("recEnable")) + el("pirSensitive", sens ? 101 - sens : 0)
         + el("autoLongrun", flag("autoLongRun"))
         // aiExtendRecord -1 = not in the JSON: the request leaves 0.
         + el("aiExtendRecord", qMax<qint64>(0, num("aiExtendRecord"))) + el("longRunModeEnable", flag("longRunModeEnable"))
         + el("longRunModeFps", num("longRunModeFps")) + el("powerModeFps", num("powerModeFps"));
    const QVariantMap pre = v.value(QStringLiteral("preRecordCfg")).toMap();
    x += el("usePlanList", pre.value(QStringLiteral("mode")).toString() == QLatin1String("planTime") ? 1 : 0);
    x += planTimesXml(pre.value(QStringLiteral("planTime")).toList());
    x += typeScheduleListXml(v.value(QStringLiteral("timeTable")).toList());
    return wrap(x + "</BatteryMode>");
}

bool batteryModeSupported(const QHash<QString, int> *a)
{
    return a && batteryDeviceSupported(a) && (batteryModeBits(a) & 0x21);
}

// A mode write: the mode must stick (a preset mode then sets the camera's
// own PIR / record values). Field writes: the written fields. pirSensitive
// 0 goes out as wire 0 (the request skips 101 - x) and reads back as 101.
bool batteryModeReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    if (wanted.contains(QStringLiteral("mode")))
        return wanted.value(QStringLiteral("mode")) == after.value(QStringLiteral("mode"));
    for (const char *k : {"pirEnable", "pirCdSec", "recEnable", "recordTimeSec", "pirSensitive", "autoLongRun",
                          "aiExtendRecord", "longRunModeEnable", "longRunModeFps", "powerModeFps"}) {
        const QString key = QString::fromLatin1(k);
        if (!wanted.contains(key) || !after.contains(key))
            continue;
        QVariant w = wanted.value(key);
        if (key == QLatin1String("pirSensitive") && w.toLongLong() == 0)
            w = 101;
        if (w.toLongLong() != after.value(key).toLongLong())
            return false;
    }
    return true;
}

// ---- Wired work mode ------------------------------------------------------
// <adapterWorkMode> alarm_based / continuous / custom,
// <supportAdapterWorkMode> and <recommendMode> comma lists (each token
// matched case-insensitively, whole) -> bit masks. Value{adapterWorkMode
// (else "unknown"), recommendMode = names of the recommend bits}, range
// {adapterWorkMode = names of the support bits}.
namespace {
const char *const kAdapterModes[] = {"alarm_based", "continuous", "custom"};

QVariantList adapterModeList(const QString &s)
{
    int mask = 0;
    for (const QString &t : s.split(QLatin1Char(',')))
        for (int i = 0; i < 3; ++i)
            if (t.trimmed().compare(QLatin1String(kAdapterModes[i]), Qt::CaseInsensitive) == 0)
                mask |= 1 << i;
    QVariantList out;
    for (int i = 0; i < 3; ++i)
        if (mask & (1 << i))
            out << QString::fromLatin1(kAdapterModes[i]);
    return out;
}
} // namespace

QVariantMap parseAdapterWorkMode(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"AdapterWorkModeCfg", &n))
        return {};
    return {{QStringLiteral("adapterWorkMode"),
             oneOf(n.str(u"adapterWorkMode"), {"alarm_based", "continuous", "custom"}, "unknown")},
            {QStringLiteral("recommendMode"), adapterModeList(n.str(u"recommendMode"))},
            {QStringLiteral("rangeAdapterWorkMode"), adapterModeList(n.str(u"supportAdapterWorkMode"))}};
}

QByteArray buildAdapterWorkMode(int, const QVariantMap &v)
{
    return wrap("<AdapterWorkModeCfg version=\"1.1\">" + el("adapterWorkMode", v.value(QStringLiteral("adapterWorkMode")).toString())
                + "</AdapterWorkModeCfg>");
}

bool adapterWorkModeSupported(const QHash<QString, int> *a)
{
    return a && batteryDeviceSupported(a) && (batteryModeBits(a) & 0x40);
}

// <recEnable> (bool), <typeScheduleList>.
QVariantMap parseAdapterWorkModeDiy(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"AdapterWorkModeDIYCfg", &n))
        return {};
    return {{QStringLiteral("recEnable"), n.num(u"recEnable") != 0},
            {QStringLiteral("typeScheduleList"), timeTableFromXml(n.child(u"typeScheduleList"))}};
}

QByteArray buildAdapterWorkModeDiy(int, const QVariantMap &v)
{
    return wrap("<AdapterWorkModeDIYCfg version=\"1.1\">" + el("recEnable", v.value(QStringLiteral("recEnable")).toBool() ? 1 : 0)
                + typeScheduleListXml(v.value(QStringLiteral("typeScheduleList")).toList()) + "</AdapterWorkModeDIYCfg>");
}

// The live view's online-time tip: a battery device that supports the
// preview/replay limit shows the tip only while <closeLimit> is 0; without
// that ability, or when the read fails, it always shows it.
// The writer sends <body><previewReplayLimit
// version="1.1"><closeLimit>N</closeLimit>. The set 470 has no app caller, so
// it is not offered.
QVariantMap parsePreviewReplayLimit(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"previewReplayLimit", &n))
        return {};
    const qint64 close = n.num(u"closeLimit");
    return {{QStringLiteral("closeLimit"), int(close)}, {QStringLiteral("isLimit"), close == 0}};
}

bool previewReplayLimitSupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("previewReplayLimit")) & 1);
}

} // namespace rl::bcfeatures
