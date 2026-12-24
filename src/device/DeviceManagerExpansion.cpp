// DeviceManager: expansion devices (wire formats in
// BaichuanFeaturesExpansion.cpp). A standalone battery camera's DK1 dongle
// kit and the RLA-BP1 battery packs paired to it; Every request is host
// level, except the upgrade state, which goes on the camera's channel.
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "core/Log.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"
#include "protocol/BaichuanPtz.h"

#include <QMutex>
#include <QtConcurrent/QtConcurrent>

#include <atomic>

namespace rl {

struct DeviceManager::ExpansionScan {
    std::atomic<bool> stop{false};
    QMutex lock;
    qint64 pairId = -1; // a pair request for the scan session, -1 = none
};

namespace {
bool okStatus(quint16 s)
{
    return s == 200 || s == 201;
}

BaichuanControl::Params paramsOf(const QString &addr, const QString &user, const QString &password)
{
    BaichuanControl::Params p;
    p.host = addr;
    p.username = user;
    p.password = password;
    return p;
}

QVariantMap loadAll(BcRpc &bc, int channel)
{
    QVariantMap r;
    const auto ab = bcfeatures::expansionAbility(bcptz::parseAbilityHost(bc.get(bcptz::kCmdAbilities, -1)));
    r.insert(QStringLiteral("supportUpgradeStat"), ab.upgradeStat);
    r.insert(QStringLiteral("supportPairBatteryPack"), ab.pairBatteryPack);
    if (!ab.peripheralList) {
        r.insert(QStringLiteral("support"), false);
        return r;
    }
    const QVariantList periph = bcfeatures::parsePeripheralList(bc.get(bcfeatures::kCmdPeripheralList, -1));
    r.insert(QStringLiteral("peripheralList"), periph);
    QVariantMap dongle;
    for (const QVariant &v : periph)
        if (v.toMap().value(QStringLiteral("deviceType")).toString() == QLatin1String("dongle")) {
            dongle = v.toMap(); // The first one
            break;
        }
    bool upgrading = false;
    if (ab.upgradeStat) {
        const QVariantList up = bcfeatures::parseDingDongUpgradeState(bc.get(bcfeatures::kCmdDingDongUpgradeStat, channel));
        r.insert(QStringLiteral("upgradeStateList"), up);
        for (const QVariant &v : up)
            upgrading = upgrading || v.toMap().value(QStringLiteral("state")).toString() == QLatin1String("upgrading");
    }
    // Each battery pack in the peripheral list, with its info and status when
    // it is online; no kit needed (the Battery page).
    QVariantList packs;
    for (const QVariant &v : periph) {
        const QVariantMap p = v.toMap();
        if (p.value(QStringLiteral("deviceType")).toString() != QLatin1String("batteryPack"))
            continue;
        QVariantMap pack{{QStringLiteral("dongle"), p}};
        if (p.value(QStringLiteral("netState")).toString() == QLatin1String("online")) {
            const qint64 id = p.value(QStringLiteral("deviceId")).toLongLong();
            const QVariantMap info = bcfeatures::parseLargeBatteryInfo(bc.transact(
                bcfeatures::kCmdLargeBatteryInfo, -1, bcfeatures::buildLargeBatteryQuery(id, QStringLiteral("batteryPack"))));
            if (!info.isEmpty())
                pack.insert(QStringLiteral("info"), info);
            const QVariantMap status = bcfeatures::parseLargeBatteryStatus(bc.transact(
                bcfeatures::kCmdLargeBatteryStatus, -1, bcfeatures::buildLargeBatteryStatusQuery(id)));
            if (!status.isEmpty())
                pack.insert(QStringLiteral("status"), status);
        }
        packs.append(pack);
    }
    r.insert(QStringLiteral("batteryPacks"), packs);
    r.insert(QStringLiteral("support"), !dongle.isEmpty() || upgrading);
    if (dongle.isEmpty())
        return r;
    const qint64 dongleId = dongle.value(QStringLiteral("deviceId")).toLongLong();
    r.insert(QStringLiteral("dongleId"), dongleId);
    r.insert(QStringLiteral("dongleKitInfo"),
             bcfeatures::parseLargeBatteryInfo(bc.transact(bcfeatures::kCmdLargeBatteryInfo, -1,
                                                           bcfeatures::buildLargeBatteryQuery(dongleId, QStringLiteral("dongle")))));
    r.insert(QStringLiteral("dongleSensorInfo"),
             bcfeatures::parseDongleSensorInfo(bc.get(bcfeatures::kCmdDongleSensorInfo, -1)));
    r.insert(QStringLiteral("pairedDongleList"),
             bcfeatures::parseDongleList(bc.get(bcfeatures::kCmdPairedDongleList, -1)));
    return r;
}
} // namespace

void DeviceManager::expansionDevice(int row, const QString &action, const QVariantMap &args)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const BaichuanControl::Params p = paramsOf(e.rec.addr, e.rec.username, e.password);
    const int channel = qMax(0, e.channel);
    auto done = [this, ref = rowRef(row), action](QVariantMap r) {
        postToRow(ref, [this, action, r](int row) { emit expansionDeviceDone(row, action, r); });
    };
    // Actions that change the device go through its write queue; the
    // others are reads.
    static const QStringList kExpansionWrites = {QStringLiteral("rename"), QStringLiteral("bpLight"), QStringLiteral("unpair"), QStringLiteral("reset")};
    runHostJob(row, kExpansionWrites.contains(action), p, [p, channel, action, args, done](BcJobSession &bc) {
        QVariantMap r;
        if (!bc.open()) {
            r.insert(QStringLiteral("error"), DeviceManager::tr("couldn't connect to the device"));
            done(r);
            return;
        }
        quint16 st = 0;
        const qint64 id = args.value(QStringLiteral("deviceId")).toLongLong();
        if (action == QLatin1String("load")) {
            r = loadAll(bc, channel);
            done(r);
            return;
        }
        if (action == QLatin1String("info")) {
            const QByteArray x = bc.transact(bcfeatures::kCmdLargeBatteryInfo, -1,
                                             bcfeatures::buildLargeBatteryQuery(id, args.value(QStringLiteral("deviceType")).toString()),
                                             &st);
            r = bcfeatures::parseLargeBatteryInfo(x);
            if (r.isEmpty())
                r.insert(QStringLiteral("error"), DeviceManager::tr("Load failed"));
        } else if (action == QLatin1String("rename")) {
            bc.transact(bcfeatures::kCmdSetLargeBatteryInfo, -1,
                        bcfeatures::buildLargeBatteryInfo(id, args.value(QStringLiteral("deviceType")).toString(),
                                                          args.value(QStringLiteral("name")).toString()),
                        &st);
            r.insert(QStringLiteral("ok"), okStatus(st));
        } else if (action == QLatin1String("bpLight")) {
            bc.transact(bcfeatures::kCmdSetLargeBatteryStatus, -1,
                        bcfeatures::buildBpLight(id, args.value(QStringLiteral("on")).toBool()), &st);
            r.insert(QStringLiteral("ok"), okStatus(st));
        } else if (action == QLatin1String("unpair")) {
            bc.transact(bcfeatures::kCmdDongleDevOpt, -1, bcfeatures::buildDongleDevOpt(false, id), &st);
            r.insert(QStringLiteral("ok"), okStatus(st));
        } else if (action == QLatin1String("reset")) {
            // dongleSub1gCtrl reset.
            bc.transact(bcfeatures::kCmdDongleSub1gCtrl, -1, bcfeatures::buildSub1gCtrl(QStringLiteral("reset")), &st);
            r.insert(QStringLiteral("ok"), okStatus(st));
        } else if (action == QLatin1String("upgradeState")) {
            const QByteArray x = bc.get(bcfeatures::kCmdDingDongUpgradeStat, channel, &st);
            if (x.isEmpty() || !okStatus(st))
                r.insert(QStringLiteral("error"), true);
            else
                r.insert(QStringLiteral("upgradeStateList"), bcfeatures::parseDingDongUpgradeState(x));
        }
        if (!okStatus(st) && !r.contains(QStringLiteral("error")))
            qCWarning(lcCore) << "expansion device" << action << "refused, status" << st;
        r.insert(QStringLiteral("deviceId"), id);
        done(r);
    });
}

void DeviceManager::expansionScan(int row, bool on)
{
    if (m_expScan) {
        m_expScan->stop = true;
        m_expScan.reset();
    }
    if (!on || row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const BaichuanControl::Params p = paramsOf(e.rec.addr, e.rec.username, e.password);
    auto scan = std::make_shared<ExpansionScan>();
    m_expScan = scan;
    auto update = [this, ref = rowRef(row)](QVariantMap m) {
        postToRow(ref, [this, m](int row) { emit expansionScanUpdate(row, m); });
    };
    auto paired = [this, ref = rowRef(row)](QVariantMap m) {
        postToRow(ref, [this, m](int row) { emit expansionDeviceDone(row, QStringLiteral("pair"), m); });
    };
    // Listen to the scan reports (wire 663), then enterPairingMode; a report
    // with timeout > 0 is a failed scan. Leaving the step sends
    // exitPairingMode (pairing store: only while in pairing mode). Runs on
    // the same session, and a paired device ends pairing mode.
    runRead(e.rec.id, [p, scan, update, paired] {
        BaichuanControl bc(p);
        if (!bc.open()) {
            update({{QStringLiteral("error"), QStringLiteral("enterFailed")}});
            return;
        }
        bc.setPushHandler([update](quint32 cmd, quint16, const QByteArray &xml) {
            if (cmd != bcfeatures::kCmdDongleScanReport)
                return;
            qCDebug(lcCore) << "dongle scan report" << xml;
            QVariantMap m = bcfeatures::parseDongleList(xml);
            if (!m.isEmpty())
                update(m);
        });
        quint16 st = 0;
        bc.transact(bcfeatures::kCmdDongleSub1gCtrl, -1, bcfeatures::buildSub1gCtrl(QStringLiteral("enterPairingMode")), &st);
        if (!okStatus(st)) {
            update({{QStringLiteral("error"), QStringLiteral("enterFailed")}});
            return;
        }
        bool pairing = true;
        while (!scan->stop) {
            qint64 id = -1;
            {
                QMutexLocker l(&scan->lock);
                std::swap(id, scan->pairId);
            }
            if (id >= 0) {
                quint16 ps = 0;
                bc.transact(bcfeatures::kCmdDongleDevOpt, -1, bcfeatures::buildDongleDevOpt(true, id), &ps);
                if (okStatus(ps)) {
                    quint16 xs = 0;
                    bc.transact(bcfeatures::kCmdDongleSub1gCtrl, -1,
                                bcfeatures::buildSub1gCtrl(QStringLiteral("exitPairingMode")), &xs);
                    pairing = false;
                    paired({{QStringLiteral("ok"), true}, {QStringLiteral("id"), id}});
                    break;
                }
                paired({{QStringLiteral("ok"), false}, {QStringLiteral("id"), id}});
            }
            if (!bc.pollPushes(250)) {
                update({{QStringLiteral("error"), QStringLiteral("scanFailed")}});
                return;
            }
        }
        if (pairing) {
            quint16 xs = 0;
            bc.transact(bcfeatures::kCmdDongleSub1gCtrl, -1,
                        bcfeatures::buildSub1gCtrl(QStringLiteral("exitPairingMode")), &xs);
        }
    });
}

void DeviceManager::expansionPair(qint64 id)
{
    if (!m_expScan)
        return;
    QMutexLocker l(&m_expScan->lock);
    m_expScan->pairId = id;
}

} // namespace rl
