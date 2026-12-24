#include "BaichuanFeaturesInternal.h"

// Battery type and the battery doorbell's power switch.
// 1. <dryBatteryType> matched by prefix (strncasecmp) alkaline 1, other 2,
//    niMH 3, lithium 4, bp10 5 (preset 1 = alkaline when absent);
//    <supportDryBatteryType> a text where each name found (strstr) sets bit
//    1..5. <batteryType version="1.1"><dryBatteryType>name, the table for
//    2-5, anything else "alkaline". Gate: fetches it when
//    batteryInfo.range.supportBatteryType (<batteryVersion> bit 2,
//    batteryInfoRange).
// 2. doorLock: the electric strike link (<DoorLockCfg>). <lockType> ==
//    "selfReturning" -> 1 else 0, <unlock>, <enable> ints (-1 when absent).
//    The writer sends ONE field: <unlock> when it is >= 0, else <enable> when
//    >= 0. The power switch turns the link off before switching to wired
//    power.
namespace rl::bcfeatures {

using namespace detail;

namespace {
const char *const kDryTypes[] = {"alkaline", "other", "niMH", "lithium", "bp10"};
} // namespace

QVariantMap parseBatteryType(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"batteryType", &n))
        return {};
    QString type = QStringLiteral("alkaline");
    QVariantList range;
    for (const Node &c : n.children) {
        if (c.name.compare(u"dryBatteryType", Qt::CaseInsensitive) == 0) {
            const QString t = c.text.trimmed();
            for (const char *k : kDryTypes)
                if (t.startsWith(QLatin1String(k), Qt::CaseInsensitive)) {
                    type = QString::fromLatin1(k);
                    break;
                }
        } else if (c.name.compare(u"supportDryBatteryType", Qt::CaseInsensitive) == 0) {
            range.clear();
            for (const char *k : kDryTypes)
                if (c.text.contains(QLatin1String(k)))
                    range.append(QString::fromLatin1(k));
        }
    }
    return {{QStringLiteral("dryBatteryType"), type}, {QStringLiteral("rangeDryBatteryType"), range}};
}

QByteArray buildBatteryType(int, const QVariantMap &v)
{
    const QString t = v.value(QStringLiteral("dryBatteryType")).toString();
    QString name = QStringLiteral("alkaline");
    for (const char *k : {"other", "niMH", "lithium", "bp10"})
        if (t == QLatin1String(k))
            name = t;
    return wrap("<batteryType version=\"1.1\">" + el("dryBatteryType", name) + "</batteryType>");
}

bool batteryTypeSupported(const QHash<QString, int> *a)
{
    return batteryDeviceSupported(a)
        && ((leaf(a, QStringLiteral("batteryVersion")) | leaf(a, QStringLiteral("host.batteryVersion"))) & 4);
}

QVariantMap parseDoorLock(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"DoorLockCfg", &n))
        return {};
    const auto num = [&n](QStringView k) { return n.child(k) ? n.num(k) : -1; };
    return {{QStringLiteral("selfReturning"), n.str(u"lockType").compare(u"selfReturning", Qt::CaseInsensitive) == 0},
            {QStringLiteral("unlock"), num(u"unlock")},
            {QStringLiteral("enable"), num(u"enable")}};
}

QByteArray buildDoorLock(int, const QVariantMap &v)
{
    const qint64 unlock = v.value(QStringLiteral("unlock"), -1).toLongLong();
    const qint64 enable = v.value(QStringLiteral("enable"), -1).toLongLong();
    QByteArray body;
    if (unlock >= 0)
        body = el("unlock", unlock);
    else if (enable >= 0)
        body = el("enable", enable);
    return wrap("<DoorLockCfg version=\"1.1\">" + body + "</DoorLockCfg>");
}

bool doorLockSupported(const QHash<QString, int> *a)
{
    return a && (leaf(a, QStringLiteral("doorbellVersion")) & 0x40);
}

QByteArray buildSwitchBatteryAdapterMode(bool adapter, bool dryRun)
{
    return wrap("<SwitchBatteryAdapterMode version=\"1.1\">" + el("mode", QString::fromLatin1(adapter ? "adapter" : "battery"))
                + el("dryRun", qint64(dryRun ? 1 : 0)) + "</SwitchBatteryAdapterMode>");
}

int switchBatteryAdapterModeCode(int status)
{
    switch (status) {
    case 426: return 130;
    case 427: return 131;
    case 428: return 132;
    default: return 0;
    }
}

} // namespace rl::bcfeatures
