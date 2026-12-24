#include "BaichuanFeaturesInternal.h"

// AI extended recording, AI detection enhancement and the post-recording
// duration list.

namespace rl::bcfeatures {

namespace detail {
// 126 never; the rest need the login <sdCard> or <diskNum> >= 1.
bool recordBlockGate(const QHash<QString, int> *a)
{
    const int type = a->value(kDeviceTypeKey);
    if (type == 1 || type == 3 || type == 5 || type == 8 || type == 13)
        return true;
    if (type == 126)
        return false;
    return a->value(kSdCardKey) != 0 || a->value(kDiskNumKey) >= 1;
}
} // namespace detail

// ---- AI extended recording (cmd 655 read, 656 write) ----------------------
//   <aiExtendRecord version="1.1"><enable>0|1</enable></aiExtendRecord>
//   (param; channel in the header only).
QVariantMap parseAiExtRec(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"aiExtendRecord", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0}};
}

QByteArray buildAiExtRec(int, const QVariantMap &v)
{
    return wrap("<aiExtendRecord version=\"1.1\">"
                + el("enable", qint64(v.value(QStringLiteral("enable")).toBool() ? 1 : 0))
                + "</aiExtendRecord>");
}

// The record gate, then bit 8 of the block's <recordCfg> when listed;
// unlisted is false. Battery info and mode are not read here, so those branches
// aren't here.
bool aiExtRecSupported(const QHash<QString, int> *a)
{
    if (!a || !recordBlockGate(a))
        return false;
    return ((leaf(a, QStringLiteral("recordCfg")) | leaf(a, QStringLiteral("host.recordCfg"))) & 0x100) != 0;
}

// ---- AI detection enhancement (cmd 739 read, 740 write) -------------------
//   <aiEnhanceDetect version="1.1"><mode>on|off</mode></aiEnhanceDetect> The
//   reply adds <supportMode>, a list the parser searches for "on"/"off" (JSON
//   range.mode).
QVariantMap parseAiEnhanceDetect(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"aiEnhanceDetect", &n))
        return {};
    QVariantList modes;
    const QString sm = n.str(u"supportMode");
    for (const char *m : {"off", "on"})
        if (sm.contains(QLatin1String(m), Qt::CaseInsensitive))
            modes << QString::fromLatin1(m);
    const bool on = n.str(u"mode").compare(QLatin1String("on"), Qt::CaseInsensitive) == 0;
    return {{QStringLiteral("mode"), on ? QStringLiteral("on") : QStringLiteral("off")},
            {QStringLiteral("supportMode"), modes}};
}

QByteArray buildAiEnhanceDetect(int, const QVariantMap &v)
{
    const bool on = v.value(QStringLiteral("mode")).toString() == QLatin1String("on");
    return wrap(QByteArray("<aiEnhanceDetect version=\"1.1\">") + el("mode", QString::fromLatin1(on ? "on" : "off"))
                + "</aiEnhanceDetect>");
}

// The host has no channel, so only the channel's item counts.
bool aiEnhanceDetectSupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("aitype")) & (1 << 24));
}

// ---- Post-recording duration (cmd 54 <recordDelayTime> + <timeList>) ------
// It lists BC/, copied from <timeList> (at most 32, the copy keeps 31). Types
// 2, 4, 6, 7, 10, 12, 13 (mask 0x34d4) get 15/30/60, the rest 60/120/300/600.
QVariantMap parsePostRecordTime(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"RecordCfg", &n))
        return {};
    QVariantList list;
    if (const Node *tl = n.child(u"timeList"))
        for (const Node &c : tl->children) {
            if (list.size() >= 31)
                break;
            if (c.name.compare(QLatin1String("time"), Qt::CaseInsensitive) == 0
                || c.name.compare(QLatin1String("item"), Qt::CaseInsensitive) == 0) {
                bool ok = false;
                const int v = c.text.trimmed().toInt(&ok);
                if (ok)
                    list << v;
            }
        }
    return {{QStringLiteral("postRecordTime"), int(n.num(u"recordDelayTime"))},
            {QStringLiteral("timeList"), list}};
}

// The record gate, then <recordCfg> bit 0 when listed; unlisted, false on a
// battery device, else true while the cmd-199 <battery> is < 1.
bool postRecordTimeSupported(const QHash<QString, int> *a)
{
    if (!a || !recordBlockGate(a))
        return false;
    const bool battery = leaf(a, QStringLiteral("battery")) > 0 || leaf(a, QStringLiteral("host.battery")) > 0;
    auto block = [a, battery](const QString &prefix) {
        bool listed = false;
        const int rec = leaf(a, prefix + QStringLiteral("recordCfg"), &listed);
        if (listed)
            return (rec & 0x1) != 0;
        return !battery && leaf(a, prefix + QStringLiteral("battery")) < 1;
    };
    // A host-scope hash (the NVR's own Record page) holds the host leaves
    // unprefixed; only a channel row also carries "host.<tag>". Checking a
    // missing "host." block there would fall through to the unlisted branch
    // and wrongly report support (audit 12-20).
    bool channelRow = false;
    for (auto it = a->constBegin(); it != a->constEnd() && !channelRow; ++it)
        channelRow = it.key().startsWith(QLatin1String("host."));
    return block(QString()) || (channelRow && block(QStringLiteral("host.")));
}

QVariantMap postRecordTimeRange(const QHash<QString, int> *a)
{
    const int type = a ? a->value(kDeviceTypeKey) : 127;
    const bool short_ = type >= 0 && type <= 13 && ((1 << type) & 0x34d4);
    const QVariantList fallback = short_ ? QVariantList{15, 30, 60} : QVariantList{60, 120, 300, 600};
    return {{QStringLiteral("fallback"), fallback},
            {QStringLiteral("supportAIExtendRecord"), aiExtRecSupported(a)}};
}

// ---- The NVR's Record page (NVR layout) -----------------------------------
// Main switch: RecordEnable, wire 308/309, the shape of
// EmailEnable/FtpEnable. Without it the page has no switch and its settings
// always show. With it, Settings and the channel list follow mainSwitch.
QVariantMap parseRecordEnable(const QByteArray &xml) { return parseMainSwitch(xml, u"RecordEnable"); }
QByteArray buildRecordEnable(int, const QVariantMap &v) { return buildMainSwitch("RecordEnable", v); }

QVariantMap parseNvrRecordCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"RecordCfg", &n))
        return {};
    QVariantMap v = parsePostRecordTime(xml);
    for (const char *k : {"cycle", "recordDelayTime", "batteryRecordTime", "preRecordTime", "packageTime",
                          "smartRecord", "talkRecord", "autoExtendRecord", "disapperTime", "stillnessTime",
                          "maxTime"})
        v.insert(QString::fromLatin1(k), n.num(QString::fromLatin1(k)));
    v.insert(QStringLiteral("tlpCycle"), n.child(u"tlpCycle") ? n.num(u"tlpCycle") : -1);
    return v;
}

//   <RecordCfg version="1.1"><cycle/><recordDelayTime/><batteryRecordTime/>
//   <preRecordTime>0|1</preRecordTime><packageTime/><tlpCycle/><smartRecord/>
//   <talkRecord/><autoExtendRecord/><disapperTime/><stillnessTime/><maxTime/>
QByteArray buildNvrRecordCfg(int, const QVariantMap &v)
{
    auto i = [&v](const char *k) { return v.value(QString::fromLatin1(k)).toLongLong(); };
    auto b = [&i](const char *k) { return qint64(i(k) != 0); };
    const qint64 tlp = i("tlpCycle");
    QByteArray x = "<RecordCfg version=\"1.1\">";
    x += el("cycle", i("cycle"));
    x += el("recordDelayTime", i("recordDelayTime"));
    x += el("batteryRecordTime", i("batteryRecordTime"));
    x += el("preRecordTime", b("preRecordTime"));
    x += el("packageTime", i("packageTime"));
    x += el("tlpCycle", qint64(tlp != 0 && tlp != -1));
    x += el("smartRecord", b("smartRecord"));
    x += el("talkRecord", b("talkRecord"));
    x += el("autoExtendRecord", b("autoExtendRecord"));
    x += el("disapperTime", i("disapperTime"));
    x += el("stillnessTime", i("stillnessTime"));
    x += el("maxTime", i("maxTime"));
    x += "</RecordCfg>";
    return wrap(x);
}

// Nvr (3) and wifi_nvr (5).
bool nvrRecordSupported(const QHash<QString, int> *a)
{
    if (!a)
        return false;
    const int type = a->value(kDeviceTypeKey);
    return type == 3 || type == 5;
}

// At channel -1: the record gate, then the host block's <recordCfg> bit 3
// when listed
static bool packDurationSupported(const QHash<QString, int> *a)
{
    if (!recordBlockGate(a))
        return false;
    bool listed = false;
    const int rec = leaf(a, QStringLiteral("recordCfg"), &listed);
    if (listed)
        return (rec & 0x8) != 0;
    if (leaf(a, QStringLiteral("battery")) >= 1)
        return false;
    return !isIpc(a);
}

// supportPackageTime = the pack gate (channel || -1, both the device here)
// with packageTime [30, 45, 60]; <timeList>, else the type fallback.
QVariantMap nvrRecordRange(const QHash<QString, int> *a)
{
    if (!a)
        return {};
    const bool battery = a->value(kBatteryDeviceKey) > 0;
    return {{QStringLiteral("supportPackageTime"), packDurationSupported(a)},
            {QStringLiteral("packageTimes"), QVariantList{30, 45, 60}},
            {QStringLiteral("supportPostRecordTime"), postRecordTimeSupported(a)},
            {QStringLiteral("fallback"), postRecordTimeRange(a).value(QStringLiteral("fallback"))},
            {QStringLiteral("batteryPostRecordTimes"), battery ? QVariantList{8, 15, 30} : QVariantList{}}};
}

} // namespace rl::bcfeatures
