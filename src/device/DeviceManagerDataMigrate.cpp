// Hub device migration. One hub (the source) hands
// its cameras and settings to another (the target) over Baichuan: the
// source's device info file is checked by the target (781 / 782 type
// deviceInfo), the source's config file is moved across (781 / 782 type
// deviceConfig), and the target reports the switch (783) until it succeeds or
// fails; the source is then told the result (784) and resets itself. Not
// ported.
#include "DeviceManager.h"
#include "core/Log.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"
#include "protocol/BaichuanPtz.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QStandardPaths>
#include <QThread>
#include <QXmlStreamReader>
#include <QtConcurrent/QtConcurrent>

namespace rl {

namespace {

struct HubLogin {
    qint64 hostId = -1;
    QString name;
    QString model;
    bool isAdmin = false;
    BaichuanControl::Params p;
};

// The list is only pushed after login, so it is read before any RPC.
struct HubState {
    bool open = false;
    int type = 0;
    bool support = false;
    int slotCount = 0;
    int bound = 0;
    // Connected IoT channels: cmd-145 <IOTInfo> rows whose state is not
    // "none".
    int iotConnected = 0;
    bool dingDongSupport = false;
};

struct ChimeList {
    bool ok = false;
    int dingDong = 0;
    int doorbell = 0;
};

// Puts every <dingdongDeviceInfo> of <pairedList> and <scanList> into one
// list (max 32)
ChimeList chimeList(BaichuanControl &bc)
{
    ChimeList c;
    const QByteArray x = bc.get(484, -1);
    if (x.isEmpty())
        return c;
    c.ok = true;
    QXmlStreamReader r(x);
    bool inItem = false, battery = false;
    QString tag;
    while (!r.atEnd()) {
        const auto t = r.readNext();
        if (t == QXmlStreamReader::StartElement) {
            tag = r.name().toString();
            if (tag.compare(QLatin1String("dingdongDeviceInfo"), Qt::CaseInsensitive) == 0) {
                inItem = true;
                battery = false;
            }
        } else if (t == QXmlStreamReader::Characters && inItem && !r.isWhitespace()) {
            if (tag.compare(QLatin1String("deviceType"), Qt::CaseInsensitive) == 0)
                battery = r.text().trimmed().compare(QLatin1String("BatteryDB"), Qt::CaseInsensitive) == 0;
        } else if (t == QXmlStreamReader::EndElement) {
            if (inItem && r.name().compare(QLatin1String("dingdongDeviceInfo"), Qt::CaseInsensitive) == 0) {
                inItem = false;
                if (c.dingDong + c.doorbell < 32)
                    ++(battery ? c.doorbell : c.dingDong);
            }
            tag.clear();
        }
    }
    return c;
}

HubState probe(BaichuanControl &bc)
{
    HubState s;
    if (!bc.open())
        return s;
    s.open = true;
    s.type = bcfeatures::deviceTypeCode(bc.deviceType());
    const QByteArray list = bc.waitForPush(145, 2000);
    const auto chans = BaichuanControl::parseChannelInfoList(list);
    s.slotCount = chans.size();
    for (const auto &c : chans)
        if (!c.uid.isEmpty())
            ++s.bound;
    for (const auto &c : BaichuanControl::parseChannelInfoList(list, QLatin1String("IOTInfo")))
        if (c.state.compare(QLatin1String("none"), Qt::CaseInsensitive) != 0)
            ++s.iotConnected;
    const auto host = bcptz::parseAbilityHost(bc.get(bcptz::kCmdAbilities, -1));
    bool newExt = false;
    int newExtValue = 0, iotLink = 0;
    for (auto it = host.cbegin(); it != host.cend(); ++it) {
        if (it.key().compare(QLatin1String("systemAbility"), Qt::CaseInsensitive) == 0)
            s.support = (it.value() & 1) != 0;
        else if (it.key().compare(QLatin1String("newExtensionAbility"), Qt::CaseInsensitive) == 0) {
            newExt = true;
            newExtValue = it.value();
        } else if (it.key().compare(QLatin1String("IOTLink"), Qt::CaseInsensitive) == 0)
            iotLink = it.value();
    }
    s.dingDongSupport = newExt ? (newExtValue & 2) != 0 : (iotLink & 0x40) != 0;
    return s;
}

QString hubUid(BaichuanControl &bc)
{
    const QByteArray x = bc.get(114, -1);
    const int s = x.indexOf("<uid>"), t = x.indexOf("</uid>", s);
    return s >= 0 && t > s ? QString::fromUtf8(x.mid(s + 5, t - s - 5).trimmed()) : QString();
}

// Wire 781: the request on channel 0, then the session's replies.
bool exportFile(BaichuanControl &bc, const QString &type, const QString &path, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *error = f.errorString();
        return false;
    }
    bool ended = false;
    quint16 bad = 0;
    const bool ran = bc.transactStream(
        781, 0, bcfeatures::switchDeviceFileBody(type),
        [&](const BaichuanControl::StreamReply &r) {
            if (r.status == 201) {
                ended = true;
                return false;
            }
            if (r.status != 200) {
                bad = r.status;
                return false;
            }
            if (!r.binary.isEmpty())
                f.write(r.binary);
            return true;
        },
        180000);
    f.close();
    if (!ran || !ended || bad != 0) {
        *error = bad != 0 ? QStringLiteral("status %1").arg(bad) : QStringLiteral("no reply");
        return false;
    }
    return true;
}

// Wire 782: step 0 the <deviceSwitchFile> with <fileSize> and no Extension
// (channel -1), then the file in 2048-byte pieces, each waiting for a 200.
// Returns the failing wire status (0 = no reply), or 200.
int importFile(BaichuanControl &bc, const QString &type, const QByteArray &data,
               const std::function<void(qint64, qint64)> &progress = {})
{
    quint16 status = 0;
    const bool ok = bc.uploadBinary(782, -1, bcfeatures::switchDeviceFileBody(type, data.size()), data, progress,
                                    &status, {}, false);
    return ok ? 200 : status;
}

QString cacheDir()
{
    const QString d = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/migration");
    QDir().mkpath(d);
    return d;
}

// <cache>/<uid>-<type lower case>.
QString migrationFile(const QString &uid, const QString &type)
{
    return cacheDir() + QLatin1Char('/') + (uid.isEmpty() ? QStringLiteral("hub") : uid) + QLatin1Char('-')
        + type.toLower();
}

} // namespace

void DeviceManager::dataMigrate(int row, const QString &action, const QVariantMap &args)
{
    if (row < 0 || row >= m_entries.size())
        return;
    auto loginOf = [this](int r) {
        const Entry &e = m_entries.at(r);
        HubLogin h;
        h.hostId = e.rec.id;
        h.name = e.rec.name;
        h.model = e.rec.model;
        h.isAdmin = e.isAdmin;
        h.p.host = e.rec.addr;
        h.p.username = e.rec.username;
        h.p.password = e.password;
        return h;
    };
    const HubLogin self = loginOf(row);
    const bool exporting = args.value(QStringLiteral("type")).toString() != QLatin1String("import");
    auto done = [this, ref = rowRef(row), action, otherId = args.value(QStringLiteral("otherHostId"), -1).toLongLong()](QVariantMap r) {
        postToRow(ref, [this, action, r, otherId](int row) {
            // Cameras moved between hubs: both hubs' control sessions log
            // in afresh (new channel lists and abilities).
            if (r.value(QStringLiteral("ok")).toBool()) {
                invalidateControlSession(m_entries.at(row).rec.id, true);
                if (otherId >= 0)
                    invalidateControlSession(otherId, true);
            }
            emit dataMigrateDone(row, action, r);
        });
    };
    auto progress = [this, ref = rowRef(row)](const QString &stage, double f) {
        postToRow(ref, [this, stage, f](int row) { emit dataMigrateProgress(row, stage, f); });
    };
    HubLogin other;
    const qint64 otherId = args.value(QStringLiteral("otherHostId"), -1).toLongLong();
    if (otherId >= 0) {
        const int r = rowForHostId(otherId);
        if (r >= 0)
            other = loginOf(r);
    }

    if (action == QLatin1String("candidates")) {
        // The account's other hubs with the same admin flag, each logged in,
        // supporting the switch, with room (export: no bound cameras and at
        // least as many slots as this hub; import: no more slots than this
        // hub), and passing the device-info check.
        QList<HubLogin> others;
        for (const QVariant &v : hostIds()) {
            const qint64 id = v.toLongLong();
            const int r = rowForHostId(id);
            if (id != self.hostId && r >= 0 && m_entries.at(r).isAdmin == self.isAdmin)
                others << loginOf(r);
        }
        runRead(self.hostId, [self, others, exporting, done] {
            QVariantMap r;
            BaichuanControl cur(self.p);
            const HubState cs = probe(cur);
            if (!cs.open) {
                r.insert(QStringLiteral("page"), QStringLiteral("connectFailed"));
                done(r);
                return;
            }
            // Export from a hub with no cameras: noExistChannelDevice.
            const bool empty = exporting && cs.bound == 0;
            // Confirm dialog's "lose chime" line.
            if (exporting && self.isAdmin && cs.dingDongSupport)
                r.insert(QStringLiteral("chime"), chimeList(cur).dingDong > 0);
            QVariantList list;
            for (const HubLogin &h : others) {
                BaichuanControl bc(h.p);
                const HubState s = probe(bc);
                if (!s.open || s.type != 13)
                    continue;
                bool ok = s.support
                    && (exporting ? s.bound == 0 && s.slotCount >= cs.slotCount : s.slotCount <= cs.slotCount);
                if (ok) {
                    BaichuanControl &src = exporting ? cur : bc;
                    BaichuanControl &dst = exporting ? bc : cur;
                    const QString path = migrationFile(hubUid(src), QStringLiteral("deviceInfo"));
                    QString err;
                    ok = exportFile(src, QStringLiteral("deviceInfo"), path, &err);
                    if (ok) {
                        QFile f(path);
                        const QByteArray data = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
                        const int st = importFile(dst, QStringLiteral("deviceInfo"), data);
                        // Import lists a source the empty target answers with
                        // 124 too.
                        ok = st == 200 || (!exporting && bcfeatures::switchDeviceErrorCode(st) == 124);
                    }
                    qCDebug(lcProto) << "migration candidate" << h.name << "validated" << ok << err;
                }
                bc.close();
                if (ok && !h.name.isEmpty())
                    list << QVariantMap{{QStringLiteral("hostId"), h.hostId},
                                        {QStringLiteral("name"), h.name},
                                        {QStringLiteral("model"), h.model}};
            }
            cur.close();
            r.insert(QStringLiteral("hubs"), list);
            r.insert(QStringLiteral("page"), empty ? QStringLiteral("noExistChannelDevice")
                                         : list.isEmpty() ? QStringLiteral("noExistDevice")
                                                          : QStringLiteral("none"));
            done(r);
        });
        return;
    }

    if (other.hostId < 0 && action != QLatin1String("canImport")) {
        done({{QStringLiteral("error"), tr("the other hub is no longer in the device list")}});
        return;
    }
    const HubLogin oldHub = exporting ? self : other;
    const HubLogin newHub = exporting ? other : self;

    if (action == QLatin1String("check")) {
        // Start Migration.
        runRead(self.hostId, [oldHub, newHub, exporting, done] {
            QVariantMap r;
            BaichuanControl ob(oldHub.p), nb(newHub.p);
            const HubState os = probe(ob);
            const HubState ns = probe(nb);
            if (!os.open || !ns.open) {
                r.insert(QStringLiteral("toast"), QStringLiteral("connectFailed"));
                done(r);
                return;
            }
            if (!exporting && ns.bound > 0) {
                r.insert(QStringLiteral("dialog"), QStringLiteral("hasDevice"));
                done(r);
                return;
            }
            if (!os.support || !ns.support) {
                r.insert(QStringLiteral("toast"), QStringLiteral("unqualified"));
                if (exporting ? !ns.support : !os.support)
                    r.insert(QStringLiteral("itemError"), QStringLiteral("firmware"));
                done(r);
                return;
            }
            QString chanError;
            if (exporting) {
                if (ns.bound > 0)
                    chanError = QStringLiteral("deviceExists");
                else if (ns.slotCount < os.slotCount)
                    chanError = QStringLiteral("lessThan");
            } else if (os.slotCount > ns.slotCount) {
                chanError = QStringLiteral("moreThan");
            }
            if (!chanError.isEmpty()) {
                r.insert(QStringLiteral("toast"), QStringLiteral("unqualified"));
                r.insert(QStringLiteral("itemError"), chanError);
                done(r);
                return;
            }
            const QString path = migrationFile(hubUid(ob), QStringLiteral("deviceInfo"));
            QString err;
            if (!exportFile(ob, QStringLiteral("deviceInfo"), path, &err)) {
                qCWarning(lcProto) << "migration: device info export failed" << err;
                r.insert(QStringLiteral("toast"), QStringLiteral("failed"));
                done(r);
                return;
            }
            QFile f(path);
            const QByteArray data = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
            const int st = importFile(nb, QStringLiteral("deviceInfo"), data);
            if (st == 200) {
                r.insert(QStringLiteral("ok"), true);
            } else {
                const int code = bcfeatures::switchDeviceErrorCode(st);
                r.insert(QStringLiteral("toast"), QStringLiteral("unqualified"));
                r.insert(QStringLiteral("itemError"), code == 122 ? QStringLiteral("wifi")
                                                      : code == 124 ? QStringLiteral("deviceExists")
                                                                    : QStringLiteral("unknown"));
                r.insert(QStringLiteral("code"), code != 0 ? code : st);
            }
            ob.close();
            nb.close();
            done(r);
        });
        return;
    }

    if (action == QLatin1String("migrate")) {
        // The progress page: export the source's config (1/3), import it on
        // the target (2/3), then poll the target (3/3). A retry after an
        // import failure re-sends the file already exported.
        const bool fromImport = args.value(QStringLiteral("from")).toString() == QLatin1String("import");
        m_writes.enqueue(self.hostId, [this, self, oldHub, newHub, fromImport, done, progress] {
            QVariantMap r;
            // The queue runs writes during teardown; a migration isn't
            // started then.
            if (m_pending.quitting()) {
                r.insert(QStringLiteral("phase"), QStringLiteral("exportError"));
                done(r);
                return;
            }
            // The queue holds this hub's write slot; the other hub's sessions
            // count against its read slots (a read slot holder never waits on
            // another slot, so this can't deadlock).
            const qint64 otherHub = oldHub.hostId == self.hostId ? newHub.hostId : oldHub.hostId;
            HostSessionLimit::Slot otherSlot(&m_sessions, otherHub);
            QString path;
            {
                BaichuanControl ob(oldHub.p);
                if (!ob.open()) {
                    r.insert(QStringLiteral("phase"), QStringLiteral("exportError"));
                    done(r);
                    return;
                }
                path = migrationFile(hubUid(ob), QStringLiteral("deviceConfig"));
                if (!fromImport || !QFile::exists(path)) {
                    progress(QStringLiteral("export"), 0);
                    QString err;
                    if (!exportFile(ob, QStringLiteral("deviceConfig"), path, &err)) {
                        qCWarning(lcProto) << "migration: config export failed" << err;
                        r.insert(QStringLiteral("phase"), QStringLiteral("exportError"));
                        done(r);
                        return;
                    }
                }
                ob.close();
            }
            progress(QStringLiteral("exported"), 0);
            QFile f(path);
            const QByteArray data = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
            BaichuanControl nb(newHub.p);
            const int st = nb.open() ? importFile(nb, QStringLiteral("deviceConfig"), data,
                                                  [&progress](qint64 sent, qint64 total) {
                                                      progress(QStringLiteral("import"), double(sent) / qMax<qint64>(1, total));
                                                  })
                                     : 0;
            if (st != 200) {
                qCWarning(lcProto) << "migration: config import failed, status" << st;
                r.insert(QStringLiteral("phase"), QStringLiteral("importError"));
                r.insert(QStringLiteral("code"), bcfeatures::switchDeviceErrorCode(st));
                done(r);
                return;
            }
            progress(QStringLiteral("imported"), 0);
            // Every 2 s for up to 5 min; a failed read is retried 5 times, 1
            // s apart; success / fail end it, anything else (idle, running,
            // none) polls on.
            QElapsedTimer t;
            t.start();
            int retries = 0;
            QString phase = QStringLiteral("failure");
            while (t.elapsed() < 300000) {
                quint16 status = 0;
                const QByteArray x = nb.isOpen() ? nb.transact(783, 0, QByteArray(), &status) : QByteArray();
                if (status != 200) {
                    if (++retries > 5)
                        break;
                    nb.close();
                    QThread::msleep(1000);
                    nb.open();
                    continue;
                }
                retries = 0;
                const QString s = bcfeatures::parseSwitchDeviceStatus(x).value(QStringLiteral("status")).toString();
                if (s == QLatin1String("success") || s == QLatin1String("fail")) {
                    phase = s == QLatin1String("success") ? QStringLiteral("success") : QStringLiteral("failure");
                    break;
                }
                QThread::msleep(2000);
            }
            nb.close();
            r.insert(QStringLiteral("phase"), phase);
            done(r);
        });
        return;
    }

    if (action == QLatin1String("complete")) {
        // After a success the reset hub's default login is stored.
        const bool success = args.value(QStringLiteral("success")).toBool();
        const qint64 oldId = oldHub.hostId;
        m_writes.enqueue(self.hostId, [this, self, oldHub, success, oldId, done] {
            QVariantMap r;
            // The session goes to the source hub: when that's the other hub,
            // one of its read slots (see "migrate").
            HostSessionLimit::Slot otherSlot(oldHub.hostId != self.hostId ? &m_sessions : nullptr, oldHub.hostId);
            BaichuanControl bc(oldHub.p);
            quint16 status = 0;
            if (bc.open()) {
                bc.transact(784, 0, bcfeatures::switchDeviceResultBody(success), &status);
                bc.close();
            }
            r.insert(QStringLiteral("ok"), status == 200);
            if (success)
                QMetaObject::invokeMethod(this, [this, oldId] { markHostFactoryReset(oldId); }, Qt::QueuedConnection);
            done(r);
        });
        return;
    }

    if (action == QLatin1String("canImport")) {
        // An admin login on a hub that supports the switch and has no
        // cameras, and another admin hub that supports it.
        QList<HubLogin> others;
        for (const QVariant &v : hostIds()) {
            const qint64 id = v.toLongLong();
            const int r = rowForHostId(id);
            if (id != self.hostId && r >= 0 && m_entries.at(r).isAdmin)
                others << loginOf(r);
        }
        runRead(self.hostId, [self, others, done] {
            QVariantMap r;
            bool ok = false;
            if (self.isAdmin) {
                BaichuanControl cur(self.p);
                const HubState cs = probe(cur);
                // Empty hub: no camera uid, no connected IoT channel, and no
                // chime or battery doorbell when the hub supports them; a
                // failed list read throws there, which the caller treats as
                // "don't offer the import".
                bool empty = cs.open && cs.type == 13 && cs.support && cs.bound == 0 && cs.iotConnected == 0;
                if (empty && cs.dingDongSupport) {
                    const ChimeList cl = chimeList(cur);
                    empty = cl.ok && cl.dingDong == 0 && cl.doorbell == 0;
                }
                cur.close();
                if (empty) {
                    for (const HubLogin &h : others) {
                        BaichuanControl bc(h.p);
                        const HubState s = probe(bc);
                        bc.close();
                        if (s.open && s.type == 13 && s.support) {
                            ok = true;
                            break;
                        }
                    }
                }
            }
            r.insert(QStringLiteral("ok"), ok);
            done(r);
        });
        return;
    }
}

} // namespace rl
