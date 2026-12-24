// DeviceManager: the battery doorbell's power switch (Battery page row
// "Switch to Wired Power" / "Switch to Battery Power", wire formats in
// BaichuanFeaturesBatteryPower.cpp).
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "core/Log.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"
#include "protocol/BaichuanPtz.h"

#include <QThread>
#include <QtConcurrent/QtConcurrent>

namespace rl {

namespace {
bool okStatus(quint16 s)
{
    return s == 200 || s == 201;
}

// False when a request fails.
bool doorLockOff(BcRpc &bc, int channel)
{
    quint16 st = 0;
    const QVariantMap cfg = bcfeatures::parseDoorLock(bc.get(bcfeatures::kCmdDoorLockGet, channel, &st));
    if (!okStatus(st) || cfg.isEmpty())
        return false;
    if (cfg.value(QStringLiteral("enable")).toLongLong() != 1)
        return true;
    bc.transact(bcfeatures::kCmdDoorLockSet, channel,
                bcfeatures::buildDoorLock(channel, {{QStringLiteral("enable"), 0}}), &st);
    return okStatus(st);
}

// Switch, wait 2 s, read the battery info again. Returns the reply status of
// the switch.
quint16 switchAndRefetch(BcRpc &bc, int channel, bool adapter, QVariantMap *r)
{
    quint16 st = 0;
    bc.transact(bcfeatures::kCmdSwitchBatteryAdapterMode, channel,
                bcfeatures::buildSwitchBatteryAdapterMode(adapter, false), &st);
    if (!okStatus(st))
        return st;
    QThread::msleep(2000);
    // The flow toasts and stays.
    quint16 bs = 0;
    const QVariantMap bi = bcfeatures::parseBatteryInfo(bc.get(bcfeatures::kCmdBatteryInfo, channel, &bs));
    if (!okStatus(bs) || bi.isEmpty())
        return 0;
    r->insert(QStringLiteral("batteryInfo"), bi);
    return st;
}

// The channel's cmd-199 item with the host leaves as "host.<tag>" (as
// fetchFeature builds it), for batteryInfoRange and doorLockSupported. Empty
// when the read fails.
QHash<QString, int> readAbility(BcJobSession &bc, int channel)
{
    quint16 st = 0;
    const QByteArray support = bc.get(bcptz::kCmdAbilities, -1, &st);
    if (!okStatus(st))
        return {};
    const auto items = bcptz::parseAbilityItems(support);
    auto it = items.constFind(channel);
    if (it == items.cend() && items.size() == 1)
        it = items.cbegin();
    QHash<QString, int> a = it != items.cend() ? *it : QHash<QString, int>{};
    const auto host = bcptz::parseAbilityHost(support);
    for (auto h = host.cbegin(); h != host.cend(); ++h)
        a.insert(QStringLiteral("host.") + h.key(), h.value());
    a.insert(bcfeatures::kDeviceTypeKey, bcfeatures::deviceTypeCode(bc.deviceType()));
    return a;
}
} // namespace

void DeviceManager::batteryPower(int row, const QString &action, const QVariantMap &args)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int channel = qMax(0, e.channel);
    auto done = [this, ref = rowRef(row), action](QVariantMap r) {
        postToRow(ref, [this, action, r](int row) { emit batteryPowerDone(row, action, r); });
    };
    // All of them write (prepareWired may turn the door lock link off).
    runHostJob(row, true, p, [p, channel, action, args, done](BcJobSession &bc) {
        QVariantMap r;
        if (!bc.open()) {
            r.insert(QStringLiteral("error"), true);
            done(r);
            return;
        }
        const bool doorLock = args.value(QStringLiteral("supportDoorLock")).toBool();
        if (action == QLatin1String("prepareWired")) {
            // Te, before the Switch to Wired Power screen opens.
            if (doorLock && !doorLockOff(bc, channel))
                r.insert(QStringLiteral("error"), true);
        } else if (action == QLatin1String("toWired")) {
            // The ability again, then the battery info.
            const QHash<QString, int> ability = readAbility(bc, channel);
            if (ability.isEmpty()) {
                r.insert(QStringLiteral("error"), true);
                done(r);
                return;
            }
            const QVariantMap range = bcfeatures::batteryInfoRange(&ability);
            const bool lock = bcfeatures::doorLockSupported(&ability);
            quint16 st = 0;
            const QVariantMap bi = bcfeatures::parseBatteryInfo(bc.get(bcfeatures::kCmdBatteryInfo, channel, &st));
            if (!okStatus(st) || bi.isEmpty()) {
                r.insert(QStringLiteral("error"), true);
                done(r);
                return;
            }
            r.insert(QStringLiteral("batteryInfo"), bi);
            // With supportAdapterMode and the tag in the reply:
            // powerSupplyStatus normal / lowChargeOnly, else adapterStatus
            // ACAdapter / DCAdapter.
            const bool statusKnown = range.value(QStringLiteral("supportAdapterMode")).toBool()
                                  && bi.value(QStringLiteral("hasPowerSupplyStatus")).toBool();
            const QString ps = bi.value(QStringLiteral("powerSupplyStatus")).toString();
            const QString ad = bi.value(QStringLiteral("adapterStatus")).toString();
            const bool hasPower = statusKnown ? (ps == QLatin1String("normal") || ps == QLatin1String("lowChargeOnly"))
                                              : (ad == QLatin1String("ACAdapter") || ad == QLatin1String("DCAdapter"));
            if (!hasPower) {
                r.insert(QStringLiteral("state"), QStringLiteral("notPowered"));
            } else if (!range.value(QStringLiteral("supportSwitchBatteryAdapterMode")).toBool()) {
                r.insert(QStringLiteral("state"), QStringLiteral("typeChoose"));
            } else {
                // The dry run; 130 / 131 = not switchable.
                bc.transact(bcfeatures::kCmdSwitchBatteryAdapterMode, channel,
                            bcfeatures::buildSwitchBatteryAdapterMode(true, true), &st);
                const int code = bcfeatures::switchBatteryAdapterModeCode(st);
                if (code == 130 || code == 131) {
                    r.insert(QStringLiteral("state"), QStringLiteral("insufficient"));
                } else if (!okStatus(st) || (lock && !doorLockOff(bc, channel))) {
                    r.insert(QStringLiteral("error"), true);
                } else if (!okStatus(switchAndRefetch(bc, channel, true, &r))) {
                    r.insert(QStringLiteral("error"), true);
                } else {
                    r.insert(QStringLiteral("state"), QStringLiteral("switched"));
                }
            }
        } else if (action == QLatin1String("toBattery")) {
            // 132 = Battery Not Detected.
            const quint16 st = switchAndRefetch(bc, channel, false, &r);
            if (okStatus(st))
                r.insert(QStringLiteral("state"), QStringLiteral("switched"));
            else if (bcfeatures::switchBatteryAdapterModeCode(st) == 132)
                r.insert(QStringLiteral("state"), QStringLiteral("noBattery"));
            else
                r.insert(QStringLiteral("error"), true);
        }
        if (r.value(QStringLiteral("error")).toBool())
            qCWarning(lcCore) << "battery power" << action << "failed";
        done(r);
    });
}

} // namespace rl
