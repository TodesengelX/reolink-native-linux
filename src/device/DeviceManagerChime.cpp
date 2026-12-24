// DeviceManager: the doorbell's Chime page (wire formats and gates in
// BaichuanFeaturesChime.cpp). Every request is the channel configurator's, on
// the doorbell's channel.
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "core/Log.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QMutex>
#include <QtConcurrent/QtConcurrent>

#include <atomic>

namespace rl {

struct DeviceManager::ChimeScan {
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

QVariantMap readOption(BcRpc &bc, int channel, qint64 id, quint16 *st = nullptr)
{
    return bcfeatures::parseChimeOption(
        bc.transact(bcfeatures::kCmdChimeDevOpt, channel, bcfeatures::buildChimeOptionQuery(id), st));
}

// One that answers is online (with its volume and light), else offline.
QVariantMap loadAll(BcRpc &bc, int channel)
{
    QVariantMap r;
    quint16 st = 0;
    const QByteArray cfg = bc.get(bcfeatures::kCmdChimeCfg, channel, &st);
    if (!okStatus(st)) {
        r.insert(QStringLiteral("error"), true);
        return r;
    }
    r.insert(QStringLiteral("cfg"), bcfeatures::parseChimeCfg(cfg));
    const QVariantMap list = bcfeatures::parseChimeList(bc.get(bcfeatures::kCmdChimeList, channel, &st));
    if (!okStatus(st)) {
        r.insert(QStringLiteral("error"), true);
        return r;
    }
    r.insert(QStringLiteral("maxPairedNum"), list.value(QStringLiteral("maxPairedNum")));
    QVariantList paired;
    for (const QVariant &v : list.value(QStringLiteral("dingDong")).toList()) {
        QVariantMap c = v.toMap();
        quint16 os = 0;
        const QVariantMap o = readOption(bc, channel, c.value(QStringLiteral("id")).toLongLong(), &os);
        const bool online = okStatus(os) && !o.isEmpty();
        c.insert(QStringLiteral("netState"), online ? QStringLiteral("online") : QStringLiteral("offline"));
        if (online) {
            for (const char *k : {"volume", "volumeMin", "volumeMax", "ledState"})
                c.insert(QString::fromLatin1(k), o.value(QString::fromLatin1(k)));
            if (!o.value(QStringLiteral("name")).toString().isEmpty())
                c.insert(QStringLiteral("optionName"), o.value(QStringLiteral("name")));
        }
        paired.append(c);
    }
    r.insert(QStringLiteral("paired"), paired);
    return r;
}
} // namespace

void DeviceManager::chime(int row, const QString &action, const QVariantMap &args)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const BaichuanControl::Params p = paramsOf(e.rec.addr, e.rec.username, e.password);
    const int channel = qMax(0, e.channel);
    auto done = [this, ref = rowRef(row), action](QVariantMap r) {
        postToRow(ref, [this, action, r](int row) { emit chimeDone(row, action, r); });
    };
    // Actions that change the device go through its write queue; the
    // others are reads.
    static const QStringList kChimeWrites = {QStringLiteral("setOption"), QStringLiteral("ring"),
                                             QStringLiteral("unpair"),    QStringLiteral("setCfg"),
                                             QStringLiteral("setSilent"), QStringLiteral("ctrl")};
    runHostJob(row, kChimeWrites.contains(action), p, [p, channel, action, args, done](BcJobSession &bc) {
        QVariantMap r;
        if (!bc.open()) {
            r.insert(QStringLiteral("error"), DeviceManager::tr("couldn't connect to the device"));
            done(r);
            return;
        }
        quint16 st = 0;
        const qint64 id = args.value(QStringLiteral("id")).toLongLong();
        r.insert(QStringLiteral("id"), id);
        if (action == QLatin1String("load")) {
            r = loadAll(bc, channel);
        } else if (action == QLatin1String("option")) {
            const QVariantMap o = readOption(bc, channel, id, &st);
            if (o.isEmpty() || !okStatus(st))
                r.insert(QStringLiteral("error"), true);
            else
                r.insert(QStringLiteral("option"), o);
        } else if (action == QLatin1String("setOption")) {
            // The whole option value is sent with the one field changed.
            QVariantMap o = readOption(bc, channel, id, &st);
            if (o.isEmpty() || !okStatus(st)) {
                r.insert(QStringLiteral("ok"), false);
            } else {
                for (const char *k : {"volume", "ledState", "name"})
                    if (args.contains(QString::fromLatin1(k)))
                        o.insert(QString::fromLatin1(k), args.value(QString::fromLatin1(k)));
                bc.transact(bcfeatures::kCmdChimeDevOpt, channel,
                            bcfeatures::buildChimeOption(id, o.value(QStringLiteral("volume")).toInt(),
                                                         o.value(QStringLiteral("ledState")).toString() == QLatin1String("on"),
                                                         o.value(QStringLiteral("name")).toString()),
                            &st);
                r.insert(QStringLiteral("ok"), okStatus(st));
                r.insert(QStringLiteral("option"), o);
                // After a new volume the chime plays its ringtone (music 0).
                if (okStatus(st) && args.value(QStringLiteral("ringAfter")).toBool()) {
                    quint16 rs = 0;
                    bc.transact(bcfeatures::kCmdChimeDevOpt, channel, bcfeatures::buildChimeRing(id, 0), &rs);
                    r.insert(QStringLiteral("rang"), okStatus(rs));
                }
            }
        } else if (action == QLatin1String("ring")) {
            // test: in silent mode (enable and time left) it is refused.
            if (args.value(QStringLiteral("checkSilent")).toBool()) {
                const QVariantMap s = bcfeatures::parseChimeSilent(
                    bc.transact(bcfeatures::kCmdChimeSilent, channel, bcfeatures::buildChimeSilentQuery(id), &st));
                if (s.value(QStringLiteral("enable")).toBool() && s.value(QStringLiteral("remainTime")).toLongLong() > 0) {
                    r.insert(QStringLiteral("silent"), true);
                    done(r);
                    return;
                }
            }
            bc.transact(bcfeatures::kCmdChimeDevOpt, channel,
                        bcfeatures::buildChimeRing(id, args.value(QStringLiteral("musicId")).toInt()), &st);
            r.insert(QStringLiteral("ok"), okStatus(st));
        } else if (action == QLatin1String("unpair")) {
            bc.transact(bcfeatures::kCmdChimeDevOpt, channel, bcfeatures::buildChimePair(false, id), &st);
            r.insert(QStringLiteral("ok"), okStatus(st));
        } else if (action == QLatin1String("setCfg")) {
            // The whole paired list.
            bc.transact(bcfeatures::kCmdSetChimeCfg, channel,
                        bcfeatures::buildChimeCfg(args.value(QStringLiteral("paired")).toList()), &st);
            r.insert(QStringLiteral("ok"), okStatus(st));
            if (okStatus(st))
                r.insert(QStringLiteral("cfg"), bcfeatures::parseChimeCfg(bc.get(bcfeatures::kCmdChimeCfg, channel)));
        } else if (action == QLatin1String("silent") || action == QLatin1String("setSilent")) {
            if (action == QLatin1String("setSilent")) {
                bc.transact(bcfeatures::kCmdSetChimeSilent, channel,
                            bcfeatures::buildChimeSilent(id, args.value(QStringLiteral("enable")).toBool(),
                                                         args.value(QStringLiteral("duration")).toInt()),
                            &st);
                r.insert(QStringLiteral("ok"), okStatus(st));
            }
            quint16 gs = 0;
            const QVariantMap s = bcfeatures::parseChimeSilent(
                bc.transact(bcfeatures::kCmdChimeSilent, channel, bcfeatures::buildChimeSilentQuery(id), &gs));
            if (!s.isEmpty())
                r.insert(QStringLiteral("silentMode"), s);
            else if (action == QLatin1String("silent"))
                r.insert(QStringLiteral("error"), true);
        } else if (action == QLatin1String("ctrl")) {
            // Machine chime state (get / set), one-way pairing.
            const QByteArray body = bcfeatures::buildChimeCtrl(
                args.value(QStringLiteral("ctrl")).toString(), args.value(QStringLiteral("type")).toString(),
                args.value(QStringLiteral("open")).toBool(), args.value(QStringLiteral("time")).toInt());
            const QByteArray x = bc.transact(bcfeatures::kCmdChimeCtrl, channel, body, &st);
            r.insert(QStringLiteral("ok"), okStatus(st));
            r.insert(QStringLiteral("ctrl"), args.value(QStringLiteral("ctrl")));
            if (okStatus(st))
                r.insert(QStringLiteral("value"), bcfeatures::parseChimeCtrl(x));
        } else if (action == QLatin1String("upgradeState")) {
            const QByteArray x = bc.get(bcfeatures::kCmdDingDongUpgradeStat, channel, &st);
            if (x.isEmpty() || !okStatus(st))
                r.insert(QStringLiteral("error"), true);
            else
                r.insert(QStringLiteral("upgradeStateList"), bcfeatures::parseDingDongUpgradeState(x));
        }
        if (!okStatus(st) && st != 0)
            qCWarning(lcCore) << "chime" << action << "refused, status" << st;
        if (!r.contains(QStringLiteral("id")))
            r.insert(QStringLiteral("id"), id);
        done(r);
    });
}

void DeviceManager::chimeScan(int row, bool on)
{
    if (m_chimeScan) {
        m_chimeScan->stop = true;
        m_chimeScan.reset();
    }
    if (!on || row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const BaichuanControl::Params p = paramsOf(e.rec.addr, e.rec.username, e.password);
    const int channel = qMax(0, e.channel);
    auto scan = std::make_shared<ChimeScan>();
    m_chimeScan = scan;
    auto update = [this, ref = rowRef(row)](QVariantMap m) {
        postToRow(ref, [this, m](int row) { emit chimeScanUpdate(row, m); });
    };
    auto paired = [this, ref = rowRef(row)](QVariantMap m) {
        postToRow(ref, [this, m](int row) { emit chimeDone(row, QStringLiteral("pair"), m); });
    };
    // A refused enter (status 4xx) or a report without a scanned list fails
    // the scan. Leaving the page sends exitPairingMode.
    runRead(e.rec.id, [p, channel, scan, update, paired] {
        BaichuanControl bc(p);
        if (!bc.open()) {
            update({{QStringLiteral("error"), QStringLiteral("enterFailed")}});
            return;
        }
        bc.setPushHandler([update](quint32 cmd, quint16, const QByteArray &xml) {
            if (cmd != bcfeatures::kCmdChimeScanReport)
                return;
            qCDebug(lcCore) << "chime scan report" << xml;
            const QVariantMap m = bcfeatures::parseChimeList(xml);
            update({{QStringLiteral("scanned"), m.value(QStringLiteral("scanned"))}});
        });
        quint16 st = 0;
        bc.transact(bcfeatures::kCmdChimeCtrl, channel, bcfeatures::buildChimeCtrl(QStringLiteral("enterPairingMode")), &st);
        if (!okStatus(st)) {
            update({{QStringLiteral("error"), st == 400 || st == 409 ? QStringLiteral("busy") : QStringLiteral("enterFailed")}});
            return;
        }
        while (!scan->stop) {
            qint64 id = -1;
            {
                QMutexLocker l(&scan->lock);
                std::swap(id, scan->pairId);
            }
            if (id >= 0) {
                quint16 ps = 0;
                bc.transact(bcfeatures::kCmdChimeDevOpt, channel, bcfeatures::buildChimePair(true, id), &ps);
                paired({{QStringLiteral("ok"), okStatus(ps)}, {QStringLiteral("id"), id}});
            }
            if (!bc.pollPushes(250)) {
                update({{QStringLiteral("error"), QStringLiteral("scanFailed")}});
                return;
            }
        }
        quint16 xs = 0;
        bc.transact(bcfeatures::kCmdChimeCtrl, channel, bcfeatures::buildChimeCtrl(QStringLiteral("exitPairingMode")), &xs);
    });
}

void DeviceManager::chimePair(qint64 id)
{
    if (!m_chimeScan)
        return;
    QMutexLocker l(&m_chimeScan->lock);
    m_chimeScan->pairId = id;
}

} // namespace rl
