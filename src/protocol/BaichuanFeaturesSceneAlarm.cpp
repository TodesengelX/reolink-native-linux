// The camera Record page's Record switch and its scene-mode page (Recording
// settings).
// Record switch (fetch/set).
// The record schedule's enable (feature recordSchedule, cmds 81/82).
// - else unsupported. True on an IFTTT camera, else the source's value.
// Scene alarm types.
// Every child whose name matches "alarm" carries <task> (exact REC, FTP,
// EMAIL, PUSH, AUDIO, LINKAGE, SPEAKER, TRACK -> slots 0-7) and <type>, read
// into the slot's u64 (an empty type is skipped).
// The writer: <sceneAlarmCfg version="1.1"> with one
// <alarm><task/><type/></alarm> per slot 0-7, names from the table (same
// order), type ("none" for an empty mask).
// - JSON names: keys record, ftp, email, push, audio, linkage, speaker,
//   track; per slot the names in this order: visitor (bit 22), md 0, rf 8,
//   pir 15, timer 16, people 17, vehicle 19, dogCat 20, package 23, other 21,
//   crossline0-2 26-28, intrusion0-2 29-31, loitering0-2 32-34, legacy0-2
//   35-37, loss0-2 38-40, cry 24, lmsg 46. Maps the same names back (dogCat
//   and animal both bit 20), so bits without a name are dropped on a save, as
//   here.
// NVR channels never.

#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

#include <QRegularExpression>

namespace rl::bcfeatures {
using namespace detail;

namespace {
const char *const kTaskWire[] = {"REC", "FTP", "EMAIL", "PUSH", "AUDIO", "LINKAGE", "SPEAKER", "TRACK"};
const char *const kTaskKey[] = {"record", "ftp", "email", "push", "audio", "linkage", "speaker", "track"};

struct JsonName {
    int bit;
    const char *name;
};
// 's order (bit 20 handled separately).
const JsonName kJsonNames[] = {
    {22, "visitor"},    {0, "md"},          {8, "rf"},          {15, "pir"},        {16, "timer"},
    {17, "people"},     {19, "vehicle"},    {20, "dogCat"},     {23, "package"},    {21, "other"},
    {26, "crossline0"}, {27, "crossline1"}, {28, "crossline2"}, {29, "intrusion0"}, {30, "intrusion1"},
    {31, "intrusion2"}, {32, "loitering0"}, {33, "loitering1"}, {34, "loitering2"}, {35, "legacy0"},
    {36, "legacy1"},    {37, "legacy2"},    {38, "loss0"},      {39, "loss1"},      {40, "loss2"},
    {24, "cry"},        {46, "lmsg"},
};

QStringList bitsToNames(quint64 bits)
{
    QStringList out;
    for (const JsonName &n : kJsonNames)
        if (bits & (1ull << n.bit))
            out << QString::fromLatin1(n.name);
    return out;
}

quint64 namesToBits(const QVariantList &names)
{
    quint64 bits = 0;
    for (const QVariant &v : names) {
        const QString s = v.toString();
        if (s == QLatin1String("animal")) {
            bits |= 1ull << 20;
            continue;
        }
        for (const JsonName &n : kJsonNames)
            if (s == QLatin1String(n.name))
                bits |= 1ull << n.bit;
    }
    return bits;
}
} // namespace

QVariantMap parseSceneAlarm(const QByteArray &xml)
{
    if (!xml.contains("<sceneAlarmCfg") && !xml.contains("<alarm>"))
        return {};
    quint64 taskBits[8] = {};
    static const QRegularExpression alarmRx(QStringLiteral("<alarm>(.*?)</alarm>"),
                                            QRegularExpression::DotMatchesEverythingOption);
    const QString s = QString::fromUtf8(xml);
    for (auto it = alarmRx.globalMatch(s); it.hasNext();) {
        const QByteArray body = "<a>" + it.next().captured(1).toUtf8() + "</a>";
        const QString task = firstLeaf(body, QLatin1String("task")).trimmed();
        int slot = -1;
        for (int i = 0; i < 8; ++i)
            if (task == QLatin1String(kTaskWire[i]))
                slot = i;
        const QString type = firstLeaf(body, QLatin1String("type"));
        if (slot < 0 || type.isEmpty())
            continue;
        taskBits[slot] |= wireToAlarmBits(type);
    }
    QVariantMap v;
    for (int i = 0; i < 8; ++i)
        v.insert(QString::fromLatin1(kTaskKey[i]), bitsToNames(taskBits[i]));
    return v;
}

QByteArray buildSceneAlarm(int, const QVariantMap &v)
{
    QByteArray x = "<sceneAlarmCfg version=\"1.1\">";
    for (int i = 0; i < 8; ++i) {
        const quint64 bits = namesToBits(v.value(QString::fromLatin1(kTaskKey[i])).toList());
        x += "<alarm>" + el("task", QString::fromLatin1(kTaskWire[i])) + el("type", alarmBitsToWire(bits))
             + "</alarm>";
    }
    return wrap(x + "</sceneAlarmCfg>");
}

bool sceneAlarmSupported(const QHash<QString, int> *a)
{
    if (!a || !(a->value(QStringLiteral("host.sceneModeCfg")) & 0x2))
        return false;
    return isIpc(a) || a->value(kDeviceTypeKey) == 13;
}

QVariantMap sceneAlarmRange(const QHash<QString, int> *a)
{
    return {{QStringLiteral("animal"), a && (a->value(QStringLiteral("aiAnimalType")) & 1)}};
}

bool sceneAlarmReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    for (const char *k : kTaskKey) {
        const QString key = QString::fromLatin1(k);
        if (wanted.contains(key)
            && namesToBits(wanted.value(key).toList()) != namesToBits(after.value(key).toList()))
            return false;
    }
    return true;
}

// The Record switch's MD route: the channel's md.ver.
bool mdRecordSelfSupported(const QHash<QString, int> *a)
{
    return a && supportMd(a);
}

// The PIR route: pir.ver of the channel behind an NVR or hub, else of the
// device; supportRf reads the channel item's <rfVersion> when listed, else
// the host's for a one-channel device.
bool rfAlarmRecSupported(const QHash<QString, int> *a)
{
    return a && supportRf(a);
}

QVariantMap parseRfAlarmRec(const QByteArray &xml)
{
    return parseRfAlarmHandle(xml, QStringLiteral("rec"), 0x4);
}

QByteArray buildRfAlarmRec(int, const QVariantMap &v)
{
    return buildRfAlarmHandle(v, QStringLiteral("rec"), 0x4);
}

} // namespace rl::bcfeatures
