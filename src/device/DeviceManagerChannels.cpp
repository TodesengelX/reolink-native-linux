// DeviceManager: the cameras on an NVR or Home Hub ("Channel Device
// Management"; wire formats and gates in BaichuanFeaturesChannels.cpp).
#include "DeviceManager.h"
#include "core/Log.h"
#include "device/BcHostSession.h"
#include "device/BcJobSession.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QDateTime>
#include <QTimer>

namespace rl {

namespace {
// Wait this long before the channels are listed again.
constexpr int kSettleMs = 4000;
// A camera the recorder can't reach yet (406): asked again every second.
constexpr int kAddRetryMs = 1000;
constexpr qint64 kAddRetryForMs = 90000;

bool okStatus(quint16 s)
{
    return s == 200 || s == 201;
}

QString addError(quint16 status, const QVariantMap &reply)
{
    switch (status) {
    case 0: return DeviceManager::tr("The device didn't answer.");
    case 401: {
        const int unlock = reply.value(QStringLiteral("unlockTime")).toInt();
        if (unlock > 0)
            return DeviceManager::tr("The camera is locked after too many wrong passwords. It opens again in %1 minutes.").arg((unlock + 59) / 60);
        return reply.value(QStringLiteral("remainTimes")).toInt() > 0
            ? DeviceManager::tr("Wrong password. After too many wrong ones, the camera locks itself.")
            : DeviceManager::tr("Incorrect password. Please try again.");
    }
    case 406:
        return DeviceManager::tr("The camera can't be reached. Does it have power and a working network?");
    case 413: return DeviceManager::tr("There is no free channel left.");
    case 414: return DeviceManager::tr("The device limit has been reached.");
    case 415: return DeviceManager::tr("The limit of the network adapter has been reached.");
    default: return DeviceManager::tr("Failed to add the device (code %1).").arg(status);
    }
}
} // namespace

void DeviceManager::channelManage(qint64 hostId, const QString &action, const QVariantMap &args)
{
    const int row = rowForHostId(hostId);
    if (row < 0) {
        emit channelManageDone(hostId, action,
                               {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("couldn't connect to the device")}});
        return;
    }
    const Entry &e = m_entries.at(row);
    const bool write = action == QLatin1String("add") || action == QLatin1String("remove");
    if (write && !e.isAdmin) {
        emit channelManageDone(hostId, action,
                               {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("requires an administrator account")}});
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    p.replyTimeoutMs = write ? 30000 : 12000;
    if (action == QLatin1String("add")) {
        QVariantMap a = args;
        if (!a.contains(QStringLiteral("@since")))
            a.insert(QStringLiteral("@since"), QDateTime::currentMSecsSinceEpoch());
        addChannelDevice(hostId, p, a);
        return;
    }
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    runHostJob(row, write, p, [this, hostId, action, args, session](BcJobSession &bc) {
        QVariantMap r;
        quint16 st = 0;
        if (!bc.open()) {
            r.insert(QStringLiteral("ok"), false);
            r.insert(QStringLiteral("error"), tr("couldn't connect to the device"));
        } else if (action == QLatin1String("list")) {
            // The recorder pushes its channel table right after a login. After
            // a change that login is still to come: any request makes it.
            bc.get(bcfeatures::find(QStringLiteral("uiCfg"))->getCommand, -1);
            const QByteArray table = session ? session->channelList(4000) : QByteArray();
            const auto rows = [&table](QLatin1String element) {
                QVariantList slotList;
                for (const auto &c : BaichuanControl::parseChannelInfoList(table, element))
                    slotList << QVariantMap{{QStringLiteral("channel"), c.channel},
                                            {QStringLiteral("uid"), c.uid},
                                            {QStringLiteral("state"), c.state.toLower()},
                                            {QStringLiteral("loginState"), c.loginState},
                                            {QStringLiteral("name"), c.name},
                                            {QStringLiteral("wan"),
                                             c.networkSegment.compare(QLatin1String("wan"), Qt::CaseInsensitive) == 0},
                                            {QStringLiteral("downlink"),
                                             c.linkType.compare(QLatin1String("downlink"), Qt::CaseInsensitive) == 0}};
                return slotList;
            };
            const QVariantList slotList = rows(QLatin1String("ChannelInfo"));
            r.insert(QStringLiteral("others"), rows(QLatin1String("IOTInfo")));
            r.insert(QStringLiteral("ok"), !slotList.isEmpty());
            r.insert(QStringLiteral("slots"), slotList);
        } else if (action == QLatin1String("scan")) {
            // By UID, then by IP; failed only when both fail.
            QVariantList found[2];
            bool ok = false;
            for (const int netType : {1, 0}) {
                st = 0;
                const QByteArray x = bc.transact(bcfeatures::kCmdDeviceScan, -1, bcfeatures::buildDeviceScan(netType), &st);
                if (okStatus(st)) {
                    found[netType] = bcfeatures::parseDeviceScan(x, netType);
                    ok = true;
                }
            }
            r.insert(QStringLiteral("ok"), ok);
            r.insert(QStringLiteral("devices"), bcfeatures::mergeDeviceScans(found[1], found[0]));
        } else if (action == QLatin1String("remove")) {
            const int channel = args.value(QStringLiteral("channel"), -1).toInt();
            const int chnType = args.value(QStringLiteral("chnType")).toInt();
            QVariantMap d{{QStringLiteral("channel"), channel}, {QStringLiteral("chnType"), chnType}};
            // "Standalone use" on a hub: the camera's new admin password.
            const QString password = args.value(QStringLiteral("password")).toString();
            if (!password.isEmpty()) {
                d.insert(QStringLiteral("userName"), QStringLiteral("admin"));
                d.insert(QStringLiteral("password"), password);
            }
            if (channel >= 0)
                bc.transact(bcfeatures::kCmdDevManageRemove, -1, bcfeatures::buildDevManage(d), &st);
            qCInfo(lcProto) << "remove camera on channel" << channel << "status" << st;
            r.insert(QStringLiteral("channel"), channel);
            r.insert(QStringLiteral("chnType"), chnType);
            r.insert(QStringLiteral("ok"), okStatus(st));
            if (!okStatus(st))
                r.insert(QStringLiteral("error"), tr("Operation failed. Please try again."));
        }
        const bool changed = action == QLatin1String("remove") && r.value(QStringLiteral("ok")).toBool();
        QMetaObject::invokeMethod(this, [this, hostId, action, r, changed] { finishChannelManage(hostId, action, r, changed); },
                                  Qt::QueuedConnection);
    });
}

void DeviceManager::addChannelDevice(qint64 hostId, const BaichuanControl::Params &p, const QVariantMap &args)
{
    const int row = rowForHostId(hostId);
    if (row < 0) {
        emit channelManageDone(hostId, QStringLiteral("add"),
                               {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("couldn't connect to the device")}});
        return;
    }
    runHostJob(row, true, p, [this, hostId, p, args](BcJobSession &bc) {
        QVariantMap r;
        quint16 st = 0;
        bool again = false, changed = false;
        if (!bc.open()) {
            r.insert(QStringLiteral("ok"), false);
            r.insert(QStringLiteral("error"), tr("couldn't connect to the device"));
        } else {
            // The channel stays 0: the recorder picks one and answers with it.
            QVariantMap d{{QStringLiteral("userName"), QStringLiteral("admin")},
                          {QStringLiteral("password"), args.value(QStringLiteral("password"))}};
            for (const char *k : {"uid", "ip", "port", "proto"})
                d.insert(QString::fromLatin1(k), args.value(QString::fromLatin1(k)));
            const QVariantMap reply = bcfeatures::parseDevManageReply(
                bc.transact(bcfeatures::kCmdDevManageAdd, -1, bcfeatures::buildDevManage(d), &st));
            const int channel = reply.value(QStringLiteral("channel")).toInt();
            const qint64 waited = QDateTime::currentMSecsSinceEpoch() - args.value(QStringLiteral("@since")).toLongLong();
            // Only a hub is asked again; on an NVR the user decides.
            again = st == 406 && waited < kAddRetryForMs && args.value(QStringLiteral("hub")).toBool();
            qCInfo(lcProto) << "add camera: status" << st << "channel" << channel << (again ? "(trying again)" : "");
            // Without a channel in the reply it counts as failed.
            const bool ok = okStatus(st) && channel >= 0;
            // No answer, or one without a channel: it may be there after all.
            changed = okStatus(st) || (st == 0 && bc.requestSent());
            r.insert(QStringLiteral("ok"), ok);
            r.insert(QStringLiteral("status"), st);
            r.insert(QStringLiteral("changed"), changed);
            if (!ok)
                r.insert(QStringLiteral("error"), okStatus(st) ? tr("Operation failed. Please try again.") : addError(st, reply));
        }
        QMetaObject::invokeMethod(this, [this, hostId, p, args, r, again, changed] {
            if (again)
                QTimer::singleShot(kAddRetryMs, this, [this, hostId, p, args] { addChannelDevice(hostId, p, args); });
            else
                finishChannelManage(hostId, QStringLiteral("add"), r, changed);
        }, Qt::QueuedConnection);
    });
}

// After a change the recorder needs a moment; then a fresh login lists the
// channels as they are now, for the page and for our camera list.
void DeviceManager::finishChannelManage(qint64 hostId, const QString &action, const QVariantMap &result, bool changed)
{
    if (!changed) {
        emit channelManageDone(hostId, action, result);
        return;
    }
    QTimer::singleShot(kSettleMs, this, [this, hostId, action, result] {
        emit channelManageDone(hostId, action, result);
        for (int i = 0; i < m_entries.size(); ++i)
            if (m_entries.at(i).rec.id == hostId) {
                invalidateControlSession(hostId, true);
                reconnect(i);
                break;
            }
    });
}

} // namespace rl
