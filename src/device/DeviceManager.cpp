#include "DeviceManager.h"
#include "TalkSession.h"

#include "core/Log.h"
#include "core/Paths.h"
#include "media/BcMediaParser.h"
#include "media/ClipExporter.h"
#include "media/TimelapseMedia.h"
#include "media/StreamPlayer.h"
#include "protocol/BaichuanClient.h"
#include "protocol/BcLoginGuard.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"
#include "protocol/BaichuanPtz.h"
#include "device/ReadFailure.h"
#include "device/BcHostSession.h"
#include "device/BcJobSession.h"
#include "device/BcSearch.h"
#include "device/NativePtzLink.h"
#include "media/StreamRetry.h"
#include "device/PanoramaLink.h"
#include "device/PanoramaSession.h"
#include "protocol/BaichuanRecording.h"
#include "protocol/BaichuanSession.h"
#include "protocol/ReolinkHttpClient.h"

#include <QScopeGuard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLocale>
#include <QTimeZone>
#include <QRegularExpression>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QSet>
#include <QTcpSocket>
#include <QUrl>
#include <QVariant>
#include <QThread>
#include <QtConcurrent/QtConcurrent>

#include <memory>

namespace rl {

namespace {
// Firmware spells the codec several ways ("h265", "H265", "hevc") and newer
// builds sometimes omit the field entirely. Empty result = unknown, and an
// unknown codec is PROBED from the stream rather than assumed — assuming h264
// for an HEVC main stream is exactly issue #4.
QString normalizeCodec(const QString &vtype)
{
    const QString v = vtype.toLower();
    if (v.contains(QLatin1String("265")) || v.contains(QLatin1String("hevc")))
        return QStringLiteral("h265");
    if (v.contains(QLatin1String("264")) || v.contains(QLatin1String("avc")))
        return QStringLiteral("h264");
    return {};
}

// Per-camera manual view-rotation fix (issue #3), keyed by identity rather
// than row because rows shift when devices come and go.
QString rotationKey(qint64 hostId, int channel)
{
    return QStringLiteral("rotation/%1:%2").arg(hostId).arg(channel);
}
// Set while the device logs in with an empty password, which has no keyring
// entry: then a missing entry is no reason to ask for one.
QString blankPasswordKey(qint64 hostId)
{
    return QStringLiteral("blankPassword/%1").arg(hostId);
}
int loadRotation(qint64 hostId, int channel)
{
    return QSettings().value(rotationKey(hostId, channel), 0).toInt();
}

// One channel Get*, retrying only transient transport failures: NVRs (e.g.
// RLN8-410) intermittently return HTTP 502 when proxying a camera command
// under load. Retry a few times with a short backoff (the lighter action=0 on
// the 2nd try); a DEFINITIVE device error (rspCode set — e.g. -9 "not
// supported") stops immediately so we don't hammer the NVR for nothing.
api::CommandResult getWithRetry(ReolinkHttpClient &client, const QString &cmd, int channel,
                                int action = 1)
{
    api::CommandResult r;
    for (int attempt = 0; attempt < 3; ++attempt) {
        r = client.callOne(cmd, Json{{"channel", channel}}, attempt == 1 ? 0 : action);
        if (r.ok || r.rspCode != 0)
            break;
        QThread::msleep(400);
    }
    return r;
}

// A Get*'s value as a QVariant, with the device's optional range object kept
// beside it under "_range" so panels can honour model-specific bounds.
QVariant valueWithRange(const api::CommandResult &r)
{
    QVariant value = api::toVariant(r.value);
    if (!r.range.empty() && value.metaType().id() == QMetaType::QVariantMap) {
        QVariantMap map = value.toMap();
        map.insert(QStringLiteral("_range"), api::toVariant(r.range));
        value = map;
    }
    return value;
}
} // namespace


namespace {
// Declared display size of a GetEnc stream ("mainStream"/"subStream"), e.g.
// 7680x2160. Empty if absent/zero. Used to detect transmitted-rotated streams.
QSize encStreamSize(const Json &enc, const char *stream)
{
    const Json s = jsonObj(enc, stream);
    const int w = jsonInt(s, "width", 0);
    const int h = jsonInt(s, "height", 0);
    return (w > 0 && h > 0) ? QSize(w, h) : QSize();
}
} // namespace

namespace {
// Keyring saves and removals asked for but not done yet (see
// pendingKeyringWrites).
std::atomic<int> g_keyringWrites{0};
} // namespace

int DeviceManager::pendingKeyringWrites()
{
    return g_keyringWrites.load();
}

DeviceManager::DeviceManager(Database *db, CredentialStore *credentials, QObject *parent)
    : QAbstractListModel(parent), m_db(db), m_credentials(credentials)
{
    // Each host holds at most 3 of these at once (HostReadQueue hands a read
    // over only with a slot); the rest keep other hosts' reads moving while
    // one host is slow or offline.
    m_featurePool.setMaxThreadCount(8);
    m_eventLogPool.setMaxThreadCount(16); // one waiting search per host
    // One write at a time per host (HostWriteQueue); this many hosts at once.
    m_writePool.setMaxThreadCount(4);
    m_keyringPool.setMaxThreadCount(1); // keyring calls stay in order
    m_sinceStart.start();
    // Any login's answer that blocks an account (bc::LoginGuard) holds the
    // host here too, so panes, polls and pages stop asking.
    QPointer<DeviceManager> self(this);
    bc::LoginGuard::setBlockedHook([self](const bc::LoginGuard::Blocked &b) {
        QMetaObject::invokeMethod(self, [self, b] {
            if (self)
                self->onLoginBlocked(b.host, b.username, b.password, int(b.why));
        }, Qt::QueuedConnection);
    });
    const QVector<HostRecord> stored = m_db->hosts();
    m_entries.reserve(stored.size());
    for (const HostRecord &rec : stored) {
        Entry e;
        e.rec = rec;
        e.chanName = rec.name;
        e.rotationOverride = loadRotation(rec.id, 0);
        e.online = rec.kind == QLatin1String("stream");
        e.status = e.online ? tr("ready") : tr("connecting…");
        m_entries.append(e);
    }
    // Prime credentials + refresh status for stored camera/NVR devices on startup
    // (also enumerates NVR channels and loads passwords into memory).
    QSet<qint64> validated;
    for (const Entry &e : m_entries)
        if (!validated.contains(e.rec.id)) {
            validated.insert(e.rec.id);
            validateAsync(e.rec.id);
        }

    // 10s interval also delays the first poll to ~10s, so it doesn't compete with
    // the startup validation burst for the NVR's limited connection slots.
    m_pollTimer.setInterval(10000);
    connect(&m_pollTimer, &QTimer::timeout, this, &DeviceManager::pollDetections);
    m_pollTimer.start();

    installLogHooks();
    installPrivacyHooks();
    logStateChanges(0, static_cast<int>(m_entries.size()) - 1);
}

// "192.168.1.20 ch 3 \"Driveway\"": enough to tell devices apart in a log.
QString DeviceManager::logLabel(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return QStringLiteral("row %1").arg(row);
    const Entry &e = m_entries.at(row);
    const QString name = e.chanName.isEmpty() ? e.rec.name : e.chanName;
    return QStringLiteral("%1 ch %2 \"%3\"").arg(e.rec.addr).arg(e.channel).arg(name);
}

// Log a row when its state changes: online or not, why not (in English, for
// whoever reads the report), and the status text the sidebar shows.
void DeviceManager::logStateChanges(int first, int last)
{
    static const char *const problems[] = {"ok", "connecting", "unreachable",
                                           "sign-in rejected", "account locked",
                                           "protocol error", "login denied"};
    for (int row = qMax(0, first); row <= last && row < m_entries.size(); ++row) {
        const Entry &e = m_entries.at(row);
        const QString key = QStringLiteral("%1/%2").arg(e.rec.id).arg(e.channel);
        const QString state = e.online
            ? QStringLiteral("online (%1)").arg(e.status)
            : QStringLiteral("offline, %1 (%2)")
                  .arg(QLatin1String(problems[static_cast<int>(e.problem)]), e.status);
        if (m_loggedState.value(key) == state)
            continue;
        m_loggedState.insert(key, state);
        if (e.problem == Problem::Auth || e.problem == Problem::Locked || e.problem == Problem::Denied)
            qCWarning(lcCore).noquote() << logLabel(row) << "->" << state;
        else
            qCInfo(lcCore).noquote() << logLabel(row) << "->" << state;
    }
}

void DeviceManager::installLogHooks()
{
    connect(this, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex &a, const QModelIndex &b) { logStateChanges(a.row(), b.row()); });
    connect(this, &QAbstractItemModel::rowsInserted, this,
            [this](const QModelIndex &, int a, int b) { logStateChanges(a, b); });
    connect(this, &QAbstractItemModel::modelReset, this,
            [this] { logStateChanges(0, static_cast<int>(m_entries.size()) - 1); });

    // Failures the UI reports: the log shows the same, with which device.
    auto failed = [this](const char *what) {
        return [this, what](int row, const QString &error) {
            // A device still connecting fails everything; that's its state,
            // already logged, not news.
            // A stream URL has no recordings or settings to fail at.
            if (row >= 0 && row < m_entries.size()
                && (!m_entries.at(row).online || m_entries.at(row).rec.kind == QLatin1String("stream")))
                qCDebug(lcCore).noquote() << logLabel(row) << what << "failed:" << error;
            else
                qCWarning(lcCore).noquote() << logLabel(row) << what << "failed:" << error;
        };
    };
    connect(this, &DeviceManager::snapshotFailed, this, failed("snapshot"));
    connect(this, &DeviceManager::recordingsFailed, this,
            [failed](int row, const QString &error) { failed("recording search")(row, error); });
    connect(this, &DeviceManager::hdClipFailed, this, failed("HD clip"));
    connect(this, &DeviceManager::clipExportFailed, this, failed("clip export"));
    connect(this, &DeviceManager::settingsFailed, this, failed("reading settings"));
    connect(this, &DeviceManager::alarmEventsFailed, this,
            [this](int row, int y, int m, int d, const QString &error) {
                qCWarning(lcCore).noquote() << logLabel(row) << "event search for"
                                            << QDate(y, m, d).toString(Qt::ISODate)
                                            << "failed:" << error;
            });
    connect(this, &DeviceManager::settingApplied, this,
            [this](int row, const QString &command, bool ok, const QString &error) {
                if (ok)
                    qCInfo(lcCore).noquote() << logLabel(row) << command << "applied";
                else
                    qCWarning(lcCore).noquote() << logLabel(row) << command << "failed:" << error;
            });
    connect(this, &DeviceManager::ptzCommandDone, this,
            [this](int row, const QString &command, bool ok, const QString &error) {
                if (!ok)
                    qCWarning(lcCore).noquote() << logLabel(row) << "PTZ" << command << "failed:" << error;
            });
    connect(this, &DeviceManager::deviceError, this, [](const QString &addr, const QString &message) {
        qCWarning(lcCore).noquote() << addr << "error:" << message;
    });
    connect(this, &DeviceManager::testDeviceResult, this,
            [](bool ok, const QString &message, const QString &name, const QString &model,
               const QString &problem) {
                if (ok)
                    qCInfo(lcCore).noquote() << "add device: found" << model << name;
                else
                    qCWarning(lcCore).noquote() << "add device failed:" << problem << message;
            });
    connect(this, &DeviceManager::keyringProblem, this, [](const QString &reason) {
        qCWarning(lcCore).noquote() << "keyring unavailable:" << reason;
    });
    connect(this, &DeviceManager::limitedNvrNotice, this, [](const QString &nvr) {
        qCWarning(lcCore).noquote() << nvr << "has HTTPS and/or RTSP turned off; PTZ and audio unavailable";
    });

    // What the devices report: the first questions behind "I got no alert".
    connect(this, &DeviceManager::detectionEvent, this,
            [](qint64 hostId, int channel, const QString &type, const QString &camera) {
                qCInfo(lcCore).noquote() << "detection:" << type << "on" << camera
                                         << QStringLiteral("(host %1 ch %2)").arg(hostId).arg(channel);
            });
    connect(this, &DeviceManager::connectivityChanged, this,
            [](qint64, int, const QString &name, bool online) {
                qCInfo(lcCore).noquote() << name << (online ? "came back online" : "went offline");
            });
}

DeviceManager::~DeviceManager()
{
    bc::LoginGuard::setBlockedHook({});
    // Jobs still queued return without running, so exit waits only for the
    // ones already running; a firmware version wait stops too. A firmware
    // upload in progress is left to finish.
    m_pending.setQuitting();
    m_fwCancel = true;
    // Device writes and keyring saves still queued are not dropped: they run
    // now, within main's quit watchdog, which logs any it had to cut off.
    if (const int writes = HostWriteQueue::outstanding())
        qCInfo(lcCore) << "quitting: sending" << writes << "queued device writes first";
    // The keyring saves first, bounded: a lookup stuck on an unlock prompt
    // holds them (and the locked keyring couldn't take them anyway).
    if (!m_keyringPool.waitForDone(2000))
        qCWarning(lcCore) << "quitting: keyring still busy," << pendingKeyringWrites()
                          << "password saves or removals not done";
    cancelExport(); // don't hold app exit for a long export; the file is closed properly
    if (m_backupWatchStop)
        m_backupWatchStop->store(true);
    // Native PTZ sessions first: each finishes its current command and drops
    // the rest, so no job outlives this object.
    m_ptzLinks.clear();
    m_panoramaLinks.clear(); // each ends its stream and thread
    clearPlaybackCovers(); // the cover worker ends after the one in flight
    cancelEventLogs();     // event log searches close their handles and end
    delete m_talk; // closes talk and waits for its worker
    m_talk = nullptr;
    // The pairing scans loop until stopped (exitPairingMode on the way out).
    expansionScan(-1, false);
    chimeScan(-1, false);
    m_pending.waitForFinished();
    // The shared control sessions last: queued writes may have used them.
    // Each logs out, all at once, so quitting waits for the slowest only, and
    // each closes as soon as its answer comes. The quit watchdog allows 3 s
    // in all, so here 1.5 s at most (a declared deviation).
    constexpr int kQuitLogoutWaitMs = 1500;
    for (const auto &session : std::as_const(m_controlSessions))
        session->requestStop(kQuitLogoutWaitMs);
    m_controlSessions.clear();
}

void DeviceManager::dropNativeSessions(qint64 hostId)
{
    // NativePtzLink and PanoramaLink keep the Params (address, username,
    // password) they were made with and log in with them on every reconnect.
    // Drop the host's when its login or address changes or the host goes, so
    // a stale password never reaches the device's lockout counter. Their
    // destructors join a worker that may sit in a reply wait, so they end off
    // the GUI thread (m_pending drains them at teardown).
    std::shared_ptr<NativePtzLink> ptz = m_ptzLinks.take(hostId);
    std::shared_ptr<PanoramaLink> pano = m_panoramaLinks.take(hostId);
    std::shared_ptr<BcHostSession> control = m_controlSessions.take(hostId);
    for (auto it = m_ptzMotion.begin(); it != m_ptzMotion.end();)
        it = it.key().first == hostId ? m_ptzMotion.erase(it) : std::next(it);
    // The host's panorama sessions end with its session ("Generation failed",
    // Stopped).
    const QString prefix = QStringLiteral("%1:").arg(hostId);
    for (auto it = m_panoramaStartTokens.begin(); it != m_panoramaStartTokens.end();)
        it = it.key().startsWith(prefix) ? m_panoramaStartTokens.erase(it) : std::next(it);
    if (m_panoramaSessions)
        m_panoramaSessions->clearDevice(panoramaDeviceName(hostId));
    if (pano)
        pano->setToken(nullptr); // its queued reports are ignored from now
    // What the host's session reported goes with it.
    clearAlarmPush(hostId);
    m_alarmPush.remove(hostId);
    m_alarmListen.remove(hostId);
    if (control)
        control->requestStop(); // logs out; reads waiting on it fail now
    if (ptz || pano || control)
        m_pending.runAlways([ptz = std::move(ptz), pano = std::move(pano), control = std::move(control)]() mutable {
            ptz.reset();
            pano.reset();
            control.reset();
        });
}

// Each dual-lens channel's lens types (cmd 738 per lens), keyed by channel.
// Only lenses whose ability allows it are asked; the others stay empty and
// are named "Camera 1/2".
static QHash<int, QStringList> readLensTypes(BaichuanControl &bc,
                                             const QHash<int, QHash<QString, int>> &items)
{
    QHash<int, QStringList> out;
    for (auto it = items.cbegin(); it != items.cend(); ++it) {
        if (it->value(QStringLiteral("@subItems")) != 2)
            continue;
        QStringList types;
        for (int lens = 0; lens < 2; ++lens) {
            QString type;
            if (bcptz::lensTypeInfoSupported(*it, lens)) {
                bc.setSubChannel(lens);
                type = bcptz::effectiveLensType(bcptz::parseLensType(bc.get(bcptz::kCmdLensTypeInfo, it.key())),
                                                it->value(QStringLiteral("aitype"), -1));
            }
            types.append(type);
        }
        bc.setSubChannel(-1);
        qCInfo(lcProto) << "ch" << it.key() << "lens types" << types;
        if (!types.join(QString()).isEmpty())
            out.insert(it.key(), types);
    }
    return out;
}

bool DeviceManager::sirenAllowed(const Entry &e)
{
    return e.caps.siren
           && (e.isAdmin || e.caps.doorbell
               || (e.rec.kind == QLatin1String("camera") && bcfeatures::isDoorbellModel(e.rec.model)));
}

void DeviceManager::applyDetectionState(qint64 hostId, int channel, const api::DetectionState &reading,
                                        const QString &camera, DetectionSource source, qint64 gen)
{
    // The poll can't see face, package or visitor: it leaves what the alarm
    // reports said of them as it is.
    const bool push = source == DetectionSource::Push;
    const api::DetectionState state =
        push ? reading : withPushOnlyTypes(reading, m_detections.value(hostId, channel));
    // For comparing the two: when each source by itself saw a type start.
    const QString at = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz"));
    for (const QString &type : m_detectionsBySource[push ? 1 : 0].apply(hostId, channel, state))
        qCInfo(lcCore).noquote() << QStringLiteral("detection edge (%1): host %2 ch %3 %4 at %5")
                                        .arg(push ? QStringLiteral("push") : QStringLiteral("poll"))
                                        .arg(hostId).arg(channel).arg(type, at);
    // One table for the HTTP poll and the Baichuan alarm report: a detection
    // both of them see raises one event. A poll reading from before the
    // host's alarm reports started or stopped is dropped.
    const quint64 genAt = gen < 0 ? m_detections.generation(hostId) : quint64(gen);
    for (const QString &type : m_detections.applyAt(hostId, channel, state, genAt))
        emit detectionEvent(hostId, channel, type, camera);
}

void DeviceManager::applyConnectivity(qint64 hostId, bool transportOk,
                                      const QHash<int, bool> &chanOnline)
{
    // Host-level: three consecutive failed poll cycles (~30s) = unreachable;
    // one success after that = recovered. Fires exactly once per transition.
    int &fails = m_hostFails[hostId];
    QString hostName;
    for (const Entry &e : m_entries)
        if (e.rec.id == hostId) { hostName = e.rec.name; break; }

    if (!transportOk) {
        if (++fails != 3)
            return;
        for (int i = 0; i < m_entries.size(); ++i) {
            if (m_entries.at(i).rec.id != hostId || !m_entries.at(i).online)
                continue;
            m_entries[i].online = false;
            m_entries[i].status = tr("unreachable");
            emit dataChanged(index(i), index(i));
        }
        emit connectivityChanged(hostId, -1, hostName, false);
        updateAlarmListening(hostId);
        return;
    }
    if (fails >= 3) {
        for (int i = 0; i < m_entries.size(); ++i) {
            if (m_entries.at(i).rec.id != hostId || m_entries.at(i).online)
                continue;
            m_entries[i].online = true;
            m_entries[i].status = tr("online");
            emit dataChanged(index(i), index(i));
        }
        emit connectivityChanged(hostId, -1, hostName, true);
        fails = 0;
        updateAlarmListening(hostId);
    }
    fails = 0;
    applyChannelOnline(hostId, chanOnline);
}

void DeviceManager::applyChannelOnline(qint64 hostId, const QHash<int, bool> &chanOnline)
{
    // Channel-level (NVRs): flip individual cameras that dropped or returned.
    for (auto it = chanOnline.constBegin(); it != chanOnline.constEnd(); ++it) {
        for (int i = 0; i < m_entries.size(); ++i) {
            Entry &e = m_entries[i];
            if (e.rec.id != hostId || e.channel != it.key())
                continue;
            if (e.online != it.value()) {
                if (!it.value())
                    panoramaChannelOffline(hostId, e.channel);
                e.online = it.value();
                e.status = it.value() ? tr("online") : tr("offline");
                emit dataChanged(index(i), index(i));
                emit connectivityChanged(hostId, e.channel, e.chanName, it.value());
            }
            break;
        }
    }
}

// A login rejected outside validation (the detection poll): the host shows
// it and waits for Reconnect / Update credentials, as after a failed
// validation (applyValidation's badCredentials branch).
void DeviceManager::markLoginRejected(qint64 hostId, Problem problem, const QString &status)
{
    const int first = rowForHostId(hostId);
    if (first < 0)
        return;
    QString addr;
    for (int i = first; i < m_entries.size() && m_entries.at(i).rec.id == hostId; ++i) {
        Entry &e = m_entries[i];
        if (!e.primed && e.problem == problem)
            return; // already shown
        addr = e.rec.addr;
        e.online = false;
        e.status = status.isEmpty() ? (problem == Problem::Locked ? streamAuthStatus(streamretry::AuthLocked)
                                                                  : streamAuthStatus(streamretry::AuthPassword))
                                    : status;
        e.problem = problem;
        e.primed = false;
        e.client.reset();
        emit dataChanged(index(i), index(i));
        emit privacyModeChanged(i);
    }
    m_nextRetryAt.remove(hostId);
    m_retryDelaySecs.remove(hostId);
    dropNativeSessions(hostId);
    dropHostCovers(hostId);
    updateAlarmListening(hostId);
    emit deviceError(addr, m_entries.at(first).status);
}

void DeviceManager::pollDetections()
{
    // Recovery probes ride the poll tick: hosts that failed with a TRANSPORT
    // problem revalidate when their backoff expires, so an NVR that was off at
    // app launch appears by itself once it's back — previously a host with no
    // client was skipped by everything and stayed "connecting…" until restart.
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (auto it = m_nextRetryAt.begin(); it != m_nextRetryAt.end();) {
        if (it.value() <= now) {
            const qint64 hostId = it.key();
            it = m_nextRetryAt.erase(it);
            validateAsync(hostId);
        } else {
            ++it;
        }
    }
    pollHosts(-1);
}

void DeviceManager::pollHosts(qint64 onlyHost)
{
    // Poll each HOST with a SINGLE batched request covering all its online
    // channels — Reolink NVRs are connection-limited, so opening one connection
    // per channel (5+ at once) starves live/playback streams. One connection per
    // host per cycle keeps capacity free.
    struct HostPoll {
        std::shared_ptr<ReolinkHttpClient> client;
        QVector<int> channels;
        QVector<bool> wantAi;
        QVector<QString> names;
        DetectionPollPlan plan;
    };
    QHash<qint64, HostPoll> byHost;
    QVector<qint64> order;
    for (const Entry &e : m_entries) {
        // Offline entries stay in the poll: that's how we notice recovery.
        if (e.rec.kind == QLatin1String("stream")
            || e.rec.transport == QLatin1String("baichuan") || !e.client)
            continue;
        if (onlyHost >= 0 && e.rec.id != onlyHost)
            continue;
        // The device refused this login: polling would log in again.
        if (streamAuthStateOfHost(e.rec.id))
            continue;
        if (!byHost.contains(e.rec.id)) {
            // While the host's alarm reports come in, they replace the
            // detection reads; its camera state too once one came.
            const bool healthy = alarmPushHealthy(e.rec.id);
            const DetectionPollPlan plan =
                detectionPollPlan(healthy, healthy && m_alarmPush.value(e.rec.id).cameraState);
            byHost[e.rec.id] = HostPoll{e.client, {}, {}, {}, plan};
            order.append(e.rec.id);
        }
        HostPoll &hp = byHost[e.rec.id];
        hp.channels.append(e.channel);
        hp.wantAi.append(e.caps.ai);
        hp.names.append(e.chanName);
    }

    for (qint64 hostId : order) {
        const QString key = QString::number(hostId);
        if (m_pollInFlight.value(key, false)) {
            // Asked for this host now (its alarm reports stopped): the poll in
            // flight is from before and will be dropped, so poll again after it.
            if (onlyHost == hostId)
                m_pollAgain.insert(hostId);
            continue;
        }
        const HostPoll hp = byHost.value(hostId);
        const bool wantStatusAtAll = hp.channels.size() > 1 && hp.plan.channelStatus;
        if (!hp.plan.detections && !wantStatusAtAll)
            continue; // the push session covers everything this host would be asked
        m_pollInFlight[key] = true;
        // The table's generation when this poll starts: its readings are
        // dropped if the host's alarm reports start or stop meanwhile.
        const qint64 detGen = qint64(m_detections.generation(hostId));

        m_pending.run([this, hostId, key, hp, detGen] {
            // Build one ordered batch; remember what each entry maps to.
            struct Item { int channel; bool isAi; };
            QVector<Item> items;
            Json cmds = Json::array();
            for (int i = 0; i < hp.channels.size() && hp.plan.detections; ++i) {
                const int ch = hp.channels[i];
                items.append({ch, false});
                cmds.push_back(api::command(QStringLiteral("GetMdState"), Json{{"channel", ch}}));
                if (hp.wantAi[i]) {
                    items.append({ch, true});
                    cmds.push_back(
                        api::command(QStringLiteral("GetAiState"), Json{{"channel", ch}}));
                }
            }
            // One channel-status query per NVR cycle: notices cameras that
            // drop or return while the app is running.
            const bool wantStatus = hp.channels.size() > 1 && hp.plan.channelStatus;
            if (wantStatus)
                cmds.push_back(api::command(QStringLiteral("GetChannelstatus"), Json::object()));
            const api::BatchResult batch = hp.client->call(cmds, /*quietWhenOk=*/true);

            QHash<int, bool> chanOnline; // parsed channel -> online (NVRs only)
            if (batch.transportOk && wantStatus && batch.results.size() == items.size() + 1) {
                const api::CommandResult &cs = batch.results.last();
                if (cs.ok && cs.value.contains("status") && cs.value["status"].is_array())
                    for (const auto &c : cs.value["status"]) {
                        if (c.contains("channel"))
                            chanOnline[c["channel"].get<int>()] =
                                c.value("online", 1) != 0;
                    }
            }

            // Combine per-channel md/ai (results preserve request order).
            QHash<int, api::DetectionState> states;
            if (batch.transportOk) {
                for (int i = 0; i < batch.results.size() && i < items.size(); ++i) {
                    const api::CommandResult &r = batch.results[i];
                    if (!r.ok)
                        continue;
                    api::DetectionState &st = states[items[i].channel];
                    if (items[i].isAi) {
                        const api::DetectionState ai = api::parseAiState(r.value);
                        st.person = ai.person;
                        st.vehicle = ai.vehicle;
                        st.pet = ai.pet;
                    } else {
                        st.motion = api::parseMdState(r.value);
                    }
                }
            }

            const bool transportOk = batch.transportOk;
            const ReolinkHttpClient::FailKind fail = hp.client->lastFailKind();
            const QString failText = batch.error;
            QMetaObject::invokeMethod(
                this,
                [this, hostId, key, hp, states, transportOk, chanOnline, fail, failText, detGen] {
                    m_pollInFlight[key] = false;
                    if (m_pollAgain.remove(hostId))
                        QMetaObject::invokeMethod(this, [this, hostId] { pollHosts(hostId); },
                                                  Qt::QueuedConnection);
                    // The login itself was rejected (password changed on the
                    // device): the host waits for the user, as a failed
                    // validation does, instead of counting as unreachable.
                    if (!transportOk && (fail == ReolinkHttpClient::FailKind::Auth
                                         || fail == ReolinkHttpClient::FailKind::Locked)) {
                        markLoginRejected(hostId, fail == ReolinkHttpClient::FailKind::Locked
                                                      ? Problem::Locked : Problem::Auth,
                                          failText);
                        return;
                    }
                    applyConnectivity(hostId, transportOk, chanOnline);
                    if (!transportOk || !hp.plan.detections)
                        return;
                    for (int i = 0; i < hp.channels.size(); ++i)
                        applyDetectionState(hostId, hp.channels[i], states.value(hp.channels[i]),
                                            hp.names[i], DetectionSource::Poll, detGen);
                },
                Qt::QueuedConnection);
        });
    }
}

int DeviceManager::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_entries.size();
}

QVariant DeviceManager::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(index.row());
    switch (role) {
    case NameRole:
        return e.chanName.isEmpty() ? e.rec.name : e.chanName;
    case AddrRole:
        return e.rec.addr;
    case KindRole:
        return e.rec.kind;
    case TransportRole:
        return e.rec.transport;
    case ModelRole:
        return e.rec.model;
    case OnlineRole:
        return e.online;
    case StatusRole:
        if (const int auth = streamAuthStateOfHost(e.rec.id))
            return streamAuthStatus(auth);
        return e.status;
    case ProblemRole:
        if (const int auth = streamAuthStateOfHost(e.rec.id))
            return streamAuthProblem(auth);
        switch (e.problem) {
        case Problem::Connecting: return QStringLiteral("connecting");
        case Problem::Unreachable: return QStringLiteral("unreachable");
        case Problem::Auth: return QStringLiteral("auth");
        case Problem::Locked: return QStringLiteral("locked");
        case Problem::Denied: return QStringLiteral("denied");
        case Problem::Protocol: return QStringLiteral("protocol");
        case Problem::None: break;
        }
        return QString();
    case HostIdRole:
        return e.rec.id;
    case ChannelRole:
        return e.channel;
    case RotationRole:
        return e.rotationOverride;
    case HasPtzRole:
        return e.caps.ptz;
    case HasPtzPresetRole:
        return e.caps.ptzPreset;
    case HasZoomRole:
        return e.caps.zoom;
    case HasAudioRole:
        return e.caps.audio;
    case HasSirenRole:
        return sirenAllowed(e);
    case HasLightRole:
        return api::hasVisibleLight(e.caps.lightSupport);
    case LightOnRole:
        return e.lightState == 1;
    case LightTypeRole:
        return api::lightTypeKey(api::resolvedLightType(e.caps.lightSupport, e.caps.lightType));
    case HasLightBrightnessRole:
        return e.caps.lightBrightness;
    case HasBatteryRole:
        return e.caps.battery;
    case NoVideoRole:
        return e.caps.deviceType == 11 || e.caps.deviceType == 14;
    case IsStandaloneRole:
        // Not a channel behind an NVR / hub: the device type says so
        // (a dual-lens camera lists two channels); HTTP-only hosts by kind.
        return e.caps.hostIsIpc || e.rec.kind == QLatin1String("camera");
    case HasTalkRole:
        return e.talk;
    case IsAdminRole:
        return e.isAdmin;
    case PrivacyModeRole:
        return privacyButtonState(e);
    case PrivacyActionRole:
        return privacyAction(e);
    case PrivacyOnRole:
        return privacyModeOn(index.row());
    case BatteryPercentRole:
        return e.battery.present ? e.battery.percent : -1;
    case BatteryChargingRole:
        return e.battery.charging;
    }
    return {};
}

QHash<int, QByteArray> DeviceManager::roleNames() const
{
    return {
        {NameRole, "name"},
        {AddrRole, "addr"},
        {KindRole, "kind"},
        {ModelRole, "model"},
        {OnlineRole, "online"},
        {StatusRole, "status"},
        {HostIdRole, "hostId"},
        {ChannelRole, "channel"},
        {HasPtzRole, "hasPtz"},
        {HasPtzPresetRole, "hasPtzPreset"},
        {HasZoomRole, "hasZoom"},
        {HasAudioRole, "hasAudio"},
        {HasSirenRole, "hasSiren"},
        {HasLightRole, "hasLight"},
        {LightOnRole, "lightOn"},
        {LightTypeRole, "lightType"},
        {HasLightBrightnessRole, "hasLightBrightness"},
        {HasBatteryRole, "hasBattery"},
        {IsStandaloneRole, "isStandalone"},
        {NoVideoRole, "noVideo"},
        {HasTalkRole, "hasTalk"},
        {IsAdminRole, "isAdmin"},
        {BatteryPercentRole, "batteryPercent"},
        {BatteryChargingRole, "batteryCharging"},
        {ProblemRole, "problem"},
        {RotationRole, "rotationOverride"},
        {TransportRole, "transport"},
        {PrivacyModeRole, "privacyButton"},
        {PrivacyOnRole, "privacyOn"},
        {PrivacyActionRole, "privacyAction"},
    };
}

void DeviceManager::testDevice(const QString &addr, const QString &username,
                               const QString &password, bool https, int port)
{
    const int portv = port > 0 ? port : (https ? 443 : 80);
    m_pending.run([this, addr, username, password, https, portv] {
        if (portv == 9000) {
            const BaichuanSession::LoginResult result =
                BaichuanSession::login(addr, portv, username, password);
            QString problem;
            switch (result.failKind) {
            case BaichuanSession::FailKind::Transport: problem = QStringLiteral("transport"); break;
            case BaichuanSession::FailKind::Auth: problem = QStringLiteral("auth"); break;
            case BaichuanSession::FailKind::Locked: problem = QStringLiteral("locked"); break;
            case BaichuanSession::FailKind::Protocol: problem = QStringLiteral("protocol"); break;
            case BaichuanSession::FailKind::Denied: problem = QStringLiteral("denied"); break;
            case BaichuanSession::FailKind::Refused: problem = QStringLiteral("refused"); break;
            case BaichuanSession::FailKind::None: break;
            }
            QMetaObject::invokeMethod(
                this,
                [this, result, problem] {
                    emit testDeviceResult(result.ok, result.error, result.device.name,
                                          result.device.model, problem);
                },
                Qt::QueuedConnection);
            return;
        }
        const Json query = Json::array({api::command(QStringLiteral("GetDevInfo"))});
        auto client = std::make_unique<ReolinkHttpClient>(addr, portv, https, username, password);
        client->setIgnoreLoginBlock(true); // a test asked for by the user
        api::BatchResult b = client->call(query);
        // A device with HTTPS on answers plain HTTP with a redirect (#93).
        const int httpsPort = client->httpsRedirectPort();
        if (httpsPort > 0) {
            qCInfo(lcCore).noquote() << "add device:" << addr << "asks for HTTPS, port" << httpsPort;
            client = std::make_unique<ReolinkHttpClient>(addr, httpsPort, true, username, password);
            client->setIgnoreLoginBlock(true);
            b = client->call(query);
        }

        bool ok = false;
        QString name, model, message;
        if (b.transportOk && !b.results.isEmpty() && b.results.first().ok) {
            const Json info = jsonObj(b.results.first().value, "DevInfo");
            name = QString::fromStdString(jsonStr(info, "name"));
            model = QString::fromStdString(jsonStr(info, "model"));
            ok = true;
        } else if (!b.error.isEmpty()) {
            message = b.error;
        } else if (b.transportOk && !b.results.isEmpty()) {
            message = b.results.first().detail;
        }
        if (!ok && message.isEmpty())
            message = tr("the device did not answer like a Reolink camera or NVR");

        QString problem;
        switch (client->lastFailKind()) {
        case ReolinkHttpClient::FailKind::Transport: problem = QStringLiteral("transport"); break;
        case ReolinkHttpClient::FailKind::Auth: problem = QStringLiteral("auth"); break;
        case ReolinkHttpClient::FailKind::Locked: problem = QStringLiteral("locked"); break;
        case ReolinkHttpClient::FailKind::Protocol: problem = QStringLiteral("protocol"); break;
        case ReolinkHttpClient::FailKind::Refused: problem = QStringLiteral("refused"); break;
        case ReolinkHttpClient::FailKind::None: break;
        }
        if (!ok && problem.isEmpty())
            problem = QStringLiteral("protocol");

        QMetaObject::invokeMethod(
            this,
            [this, ok, message, name, model, problem, httpsPort] {
                if (ok && httpsPort > 0)
                    emit testDeviceUsesHttps(httpsPort);
                emit testDeviceResult(ok, message, name, model, problem);
            },
            Qt::QueuedConnection);
    });
}

void DeviceManager::reconnect(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const qint64 hostId = m_entries.at(row).rec.id;
    // Reset the backoff — this is the user saying "try NOW". A refused
    // stream login (streamAuthState) is cleared only once this validation
    // succeeds: clearing it now would have every pane log in again with the
    // same password while the validation runs.
    m_nextRetryAt.remove(hostId);
    m_retryDelaySecs.remove(hostId);
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].rec.id != hostId)
            continue;
        m_entries[i].status = tr("connecting…");
        m_entries[i].problem = Problem::Connecting;
        emit dataChanged(index(i), index(i));
    }
    validateAsync(hostId, QString(), false, false, /*userAsked=*/true);
}

bool DeviceManager::checkPassword(int row, const QString &password) const
{
    if (row < 0 || row >= m_entries.size())
        return false;
    return !password.isEmpty() && m_entries.at(row).password == password;
}

QString DeviceManager::loginUserAt(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    return m_entries.at(row).rec.username;
}

void DeviceManager::updateCredentials(int row, const QString &username, const QString &password)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const qint64 hostId = m_entries.at(row).rec.id;
    dropNativeSessions(hostId); // the old login must not be tried again
    dropHostCovers(hostId);     // queued covers carry the old login too
    // A refused stream login stays remembered until the new credentials
    // validate (applyValidation clears it and emits loginAccepted).
    if (!username.trimmed().isEmpty()) {
        for (int i = 0; i < m_entries.size(); ++i) {
            if (m_entries[i].rec.id == hostId)
                m_entries[i].rec.username = username.trimmed();
        }
        const int first = rowForHostId(hostId);
        if (first >= 0)
            m_db->updateHost(m_entries.at(first).rec);
    }
    m_nextRetryAt.remove(hostId);
    m_retryDelaySecs.remove(hostId);
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].rec.id != hostId)
            continue;
        m_entries[i].status = tr("connecting…");
        m_entries[i].problem = Problem::Connecting;
        // Until the validation answers, the entry holds the new username with
        // the old password: no native session may be made from that (the
        // validation primes it again, or keeps it unprimed on a bad login).
        m_entries[i].primed = false;
        emit dataChanged(index(i), index(i));
    }
    // A non-empty password is stored to the keyring and used; empty keeps the
    // stored one (username-only fix).
    validateAsync(hostId, password, /*storeNew=*/!password.isEmpty(), false, /*userAsked=*/true);
}

void DeviceManager::addDevice(const QString &addr, const QString &username,
                              const QString &password, bool https, int port)
{
    HostRecord rec;
    rec.kind = QStringLiteral("camera"); // refined to "nvr" after GetDevInfo
    rec.name = addr;
    rec.addr = addr;
    rec.https = https;
    rec.port = port > 0 ? port : (https ? 443 : 80);
    rec.transport = rec.port == 9000 ? QStringLiteral("baichuan") : QStringLiteral("http");
    rec.username = username;
    rec.id = m_db->addHost(rec);
    if (rec.id < 0) {
        emit deviceError(addr, m_db->lastError());
        return;
    }

    beginInsertRows({}, m_entries.size(), m_entries.size());
    Entry e;
    e.rec = rec;
    e.chanName = addr;
    e.status = tr("connecting…");
    e.rotationOverride = loadRotation(rec.id, 0);
    m_entries.append(e);
    endInsertRows();
    emit countChanged();

    m_justAdded.insert(rec.id);
    validateAsync(rec.id, password, /*storeNew=*/true, false, /*userAsked=*/true);
}

void DeviceManager::addStreamUrl(const QString &name, const QString &url)
{
    QUrl u(url);
    const QString user = u.userName();
    const QString pass = u.password();
    if (!user.isEmpty() || !pass.isEmpty()) {
        u.setUserName({});
        u.setPassword({});
    }
    const QString cleanUrl =
        u.isValid() && !u.scheme().isEmpty() ? u.toString(QUrl::FullyEncoded) : url;

    HostRecord rec;
    rec.kind = QStringLiteral("stream");
    rec.name = name.isEmpty() ? cleanUrl : name;
    rec.addr = cleanUrl;
    rec.https = false;
    rec.port = 0;
    rec.username = user;
    rec.id = m_db->addHost(rec);
    if (rec.id < 0) {
        emit deviceError(url, m_db->lastError());
        return;
    }
    // Off the GUI thread (a locked keyring can block on its prompt), in order
    // with the other keyring calls.
    if (!pass.isEmpty()) {
        ++g_keyringWrites;
        m_pending.runAlways(&m_keyringPool, [this, id = rec.id, pass] {
            QString keyringError;
            if (!m_credentials->store(id, pass, &keyringError))
                postKeyringProblem(keyringError);
            --g_keyringWrites;
        });
    }

    beginInsertRows({}, m_entries.size(), m_entries.size());
    Entry e;
    e.rec = rec;
    e.chanName = rec.name;
    e.online = true;
    e.status = tr("ready");
    e.password = pass;
    e.primed = true;
    m_entries.append(e);
    endInsertRows();
    emit countChanged();
}

void DeviceManager::removeDevice(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const qint64 id = m_entries.at(row).rec.id;
    // A talk with this host ends with it (before its rows go, so the view
    // hears which row went idle).
    if (m_talk && m_talkRef.hostId == id)
        setTalk(-1, false);
    // Remove every channel entry belonging to this host.
    for (int i = m_entries.size() - 1; i >= 0; --i) {
        if (m_entries.at(i).rec.id == id) {
            beginRemoveRows({}, i, i);
            m_entries.removeAt(i);
            endRemoveRows();
        }
    }
    dropHostCovers(id);
    dropNativeSessions(id);
    // Its stored panoramas go.
    panoramaSessions()->store().deleteDevice(panoramaDeviceName(id));
    m_db->removeHost(id);
    // Off the GUI thread, after any keyring call already asked for this host.
    // Host ids are never reused, so nothing later can mix with it.
    ++g_keyringWrites;
    m_pending.runAlways(&m_keyringPool, [cred = m_credentials, id] {
        cred->remove(id);
        --g_keyringWrites;
    });
    m_keyringParked.remove(id);
    QSettings().remove(blankPasswordKey(id));
    emit countChanged();
}

int DeviceManager::rowForHostId(qint64 hostId) const
{
    for (int i = 0; i < m_entries.size(); ++i)
        if (m_entries.at(i).rec.id == hostId)
            return i;
    return -1;
}

bool DeviceManager::sameChannels(int first, int count, const QVector<Entry> &fresh) const
{
    if (count != fresh.size() || first < 0 || first + count > m_entries.size())
        return false;
    for (int j = 0; j < count; ++j)
        if (m_entries.at(first + j).channel != fresh.at(j).channel)
            return false;
    return true;
}

void DeviceManager::applyValidation(qint64 hostId, const Validation &v)
{
    // Locate the contiguous block of rows for this host.
    int first = rowForHostId(hostId);
    if (first < 0)
        return;
    // A host added this session, signed in for the first time: the add flow's
    // hub checks run on it.
    if (v.online && m_justAdded.remove(hostId))
        QMetaObject::invokeMethod(this, [this, hostId] {
            const int r = rowForHostId(hostId);
            if (r >= 0)
                emit hostAdded(r);
        }, Qt::QueuedConnection);
    int oldCount = 0;
    for (int i = first; i < m_entries.size() && m_entries.at(i).rec.id == hostId; ++i)
        ++oldCount;

    HostRecord rec = m_entries.at(first).rec;

    m_validating.remove(hostId);

    if (!v.online || v.channels.isEmpty()) {
        // Only announce a CHANGE — the retry loop re-lands the same failure
        // every backoff interval, and repeating it would spam any listener.
        const bool changed = m_entries.at(first).status != v.status
                             || m_entries.at(first).problem != v.problem;
        // Failed/offline: keep the existing rows, just mark them. With the
        // credentials rejected (or unreadable) nothing else may log in with
        // them: live view, polling and settings would each burn an attempt
        // off the device's lockout counter. Update credentials re-primes.
        // No password yet (keyring still starting): the same, until it has one.
        const bool badCredentials = v.problem == Problem::Auth || v.problem == Problem::Locked
                                    || v.problem == Problem::Denied || v.keyringWait;
        for (int i = first; i < first + oldCount; ++i) {
            m_entries[i].online = false;
            m_entries[i].status = v.status;
            m_entries[i].problem = v.problem;
            m_entries[i].primed = !badCredentials;
            m_entries[i].password = v.password;
            if (badCredentials)
                m_entries[i].client.reset();
        }
        emit dataChanged(index(first), index(first + oldCount - 1));
        for (int i = first; i < first + oldCount; ++i)
            emit privacyModeChanged(i); // offline: no privacy overlay
        updatePrivacyBackground(hostId);
        updateAlarmListening(hostId);
        if (changed && (!v.keyringWait || v.problem == Problem::Auth))
            emit deviceError(rec.addr, v.status);
        // Schedule the recovery probe. Unreachable retries with doubling
        // backoff (15s..300s); Auth/Locked never auto-retry — every rejected
        // login burns the firmware's 10-attempt lockout counter, so recovery
        // there is Reconnect / Update credentials in the sidebar.
        // Parked for the keyring's sake (it couldn't be read after the
        // settling window): any later successful read revalidates it.
        if (v.keyringDown && !v.keyringWait)
            m_keyringParked.insert(hostId);
        else
            m_keyringParked.remove(hostId);
        if (v.keyringWait) {
            // A keyring check costs the device nothing: the next poll tick
            // (10 s). An unreadable keyring (locked) every 15 s, so its unlock
            // prompt isn't raised too often.
            m_nextRetryAt[hostId] = QDateTime::currentDateTimeUtc().addSecs(v.keyringDown ? 15 : 5);
        } else if (v.problem == Problem::Unreachable && v.loginRefused && v.refusalsEnded) {
            // The device refused the login; such a login is tried only
            // kRefusalAttempts times in all (counted per account by
            // bc::LoginGuard): wait for Reconnect now.
            m_nextRetryAt.remove(hostId);
            m_retryDelaySecs.remove(hostId);
            qCWarning(lcCore).noquote() << logLabel(first)
                                        << "login refused again; not retrying until Reconnect";
        } else if (v.problem == Problem::Unreachable || v.problem == Problem::Protocol) {
            // Protocol too: a device that is starting up or overloaded takes
            // the connection and doesn't answer. It was never retried, so the
            // device stayed offline until a restart (#99). No password went
            // out, so a retry costs nothing.
            const int delay = m_retryDelaySecs.value(hostId, 15);
            m_nextRetryAt[hostId] = QDateTime::currentDateTimeUtc().addSecs(delay);
            m_retryDelaySecs[hostId] = qMin(delay * 2, 300);
        } else {
            m_nextRetryAt.remove(hostId);
            m_retryDelaySecs.remove(hostId);
        }
        return;
    }
    // A blank password isn't saved in the keyring: remember that it works.
    if (v.password.isEmpty())
        QSettings().setValue(blankPasswordKey(hostId), true);
    else if (QSettings().contains(blankPasswordKey(hostId)))
        QSettings().remove(blankPasswordKey(hostId));
    m_nextRetryAt.remove(hostId);
    m_retryDelaySecs.remove(hostId);
    m_keyringParked.remove(hostId);
    clearStreamAuthRejected(hostId); // the login works again

    // Update the host record (name/model/kind), persist once.
    if (!v.hostName.isEmpty())
        rec.name = v.hostName;
    rec.model = v.model;
    // Re-evaluate the kind on every successful probe.  Older or temporarily
    // incorrect device-info responses can leave a standalone camera persisted
    // as an NVR; only setting the NVR case made that bad classification stick
    // forever and rendered a redundant one-camera parent in the sidebar.
    rec.kind = v.channelNum > 1 ? QStringLiteral("nvr") : QStringLiteral("camera");
    m_db->updateHost(rec);

    if (v.portsLimited) {
        const QString key = QStringLiteral("notices/limitedNvr/%1").arg(rec.id);
        QSettings settings;
        if (!settings.value(key, false).toBool()) {
            settings.setValue(key, true);
            emit limitedNvrNotice(rec.name);
        }
    }

    panoramaChannelsUpdated(hostId, v.channels);

    // A login that didn't bring the camera list keeps the camera IDs known so
    // far; a later list corrects them (onCameraStateReport).
    QHash<int, QString> knownUids;
    for (int i = first; i < first + oldCount; ++i)
        knownUids.insert(m_entries.at(i).channel, m_entries.at(i).uid);

    // Build the new per-channel entries.
    QVector<Entry> fresh;
    fresh.reserve(v.channels.size());
    for (const ChannelResult &ch : v.channels) {
        Entry e;
        e.rec = rec;
        e.channel = ch.channel;
        e.chanName = ch.name.isEmpty() ? rec.name : ch.name;
        e.chanModel = ch.model;
        e.online = ch.online;
        e.status = ch.online ? tr("online") : tr("offline");
        e.mainCodec = ch.codec; // may be empty = unknown -> probe
        e.mainSize = ch.mainSize;
        e.subSize = ch.subSize;
        e.uid = ch.uid.isEmpty() ? knownUids.value(ch.channel) : ch.uid;
        e.caps = ch.caps;
        e.lightState = ch.lightState;
        qCDebug(lcProto) << e.rec.addr << "channel" << e.channel
                         << "visible light support" << api::lightSupportKey(e.caps.lightSupport)
                         << "reported type" << api::lightTypeKey(e.caps.lightType)
                         << "effective type"
                         << api::lightTypeKey(api::resolvedLightType(e.caps.lightSupport,
                                                                    e.caps.lightType))
                         << "brightness" << e.caps.lightBrightness;
        e.talk = ch.caps.talk;
        e.isAdmin = v.isAdmin;
        e.password = v.password;
        e.primed = true;
        e.problem = Problem::None;
        e.rotationOverride = loadRotation(rec.id, ch.channel);
        e.client = v.client;
        if (ch.channel == 0)
            e.battery = v.battery;
        fresh.append(e);
    }

    // Replace the old block with the new channel entries. The same channels
    // as before (every reconnect of an unchanged device) are updated in place,
    // so the views keep their delegates: a live tile keeps its stream instead
    // of being torn down and rebuilt.
    if (sameChannels(first, oldCount, fresh)) {
        for (int j = 0; j < fresh.size(); ++j)
            m_entries[first + j] = fresh.at(j);
        emit dataChanged(index(first), index(first + oldCount - 1));
    } else {
        beginRemoveRows({}, first, first + oldCount - 1);
        m_entries.remove(first, oldCount);
        endRemoveRows();
        beginInsertRows({}, first, first + fresh.size() - 1);
        for (int j = 0; j < fresh.size(); ++j)
            m_entries.insert(first + j, fresh.at(j));
        endInsertRows();
    }
    // Also after an in-place update: listeners refresh on it (sidebar NVR
    // header, settings admin state, camera pickers).
    emit countChanged();
    // The login's DeviceInfo <sleep>: every channel's privacy state
    // (DeviceManagerPrivacyState.cpp). Views re-check after the rebuild.
    if (v.sdkChannelNum >= 0)
        m_privacyHosts.insert(hostId, {v.sdkChannelNum, v.sdkDeviceType});
    if (v.sleepMode >= 0)
        setHostPrivacyMode(hostId, v.sleepMode == 1);
    for (int j = 0; j < fresh.size(); ++j)
        emit privacyModeChanged(first + j);
    // Signed in again: a host the native session had marked unreachable
    // starts counting failures afresh.
    m_hostFails.remove(hostId);
    updatePrivacyBackground(hostId);
    updateAlarmListening(hostId);
    // The login works: native PTZ stopped by a refused login may log in again.
    // Before the probe, which uses the control session.
    if (const auto link = m_ptzLinks.value(hostId))
        link->clearLoginLatch();
    if (const auto session = m_controlSessions.value(hostId))
        session->clearLoginLatch();
    probePirHost(hostId);
    emit loginAccepted(hostId);
}

// The keyring gave a saved password: the hosts parked because it couldn't be
// read are signed in again now, without waiting for a manual Reconnect.
void DeviceManager::keyringAnswered(qint64 hostId)
{
    const QSet<qint64> parked = std::exchange(m_keyringParked, {});
    for (const qint64 id : parked) {
        if (id == hostId || rowForHostId(id) < 0)
            continue;
        qCInfo(lcCore) << "keyring readable again; reconnecting host" << id;
        m_nextRetryAt.remove(id);
        m_retryDelaySecs.remove(id);
        for (int i = 0; i < m_entries.size(); ++i) {
            if (m_entries[i].rec.id != id)
                continue;
            m_entries[i].status = tr("connecting…");
            m_entries[i].problem = Problem::Connecting;
            emit dataChanged(index(i), index(i));
        }
        validateAsync(id, QString(), false, /*fromKeyringRetry=*/true);
    }
}

void DeviceManager::postKeyringProblem(const QString &reason)
{
    QMetaObject::invokeMethod(
        this,
        [this, reason] {
            // Once per run: every device would otherwise raise its own.
            if (m_keyringProblemShown)
                return;
            m_keyringProblemShown = true;
            emit keyringProblem(reason);
        },
        Qt::QueuedConnection);
}

void DeviceManager::postValidation(qint64 hostId, const Validation &v)
{
    QMetaObject::invokeMethod(
        this, [this, hostId, v] { applyValidation(hostId, v); }, Qt::QueuedConnection);
}

void DeviceManager::validateAsync(qint64 hostId, const QString &newPassword, bool storeNew,
                                  bool fromKeyringRetry, bool userAsked)
{
    const int row = rowForHostId(hostId);
    if (row < 0)
        return;
    // One validation per host at a time — the retry tick and a user-driven
    // Reconnect must not stack logins on a struggling device.
    if (m_validating.contains(hostId))
        return;
    m_validating.insert(hostId);
    const HostRecord rec = m_entries.at(row).rec;
    const bool isStream = rec.kind == QLatin1String("stream");

    // Not primed: the entry has no password yet, or an old one. A page may
    // ask for something right away (About & maintenance opened at once after
    // start sent three empty logins); nothing logs in until the password is
    // known. The validation itself takes no turn.
    if (!isStream && !m_entries.at(row).primed)
        for (const auto &guard : loginGuards(rec))
            guard->awaitPassword();

    const bool isBaichuan = rec.transport == QLatin1String("baichuan");
    // At login the app can start before the desktop's keyring is up. Two
    // Secret Service providers (gnome-keyring, KWallet's ksecretd) may race
    // for org.freedesktop.secrets, and the one D-Bus starts first answers "no
    // such item" for a password the other holds. Logging in with no password
    // then burns a lockout attempt and parks the host as "invalid password"
    // for good. So for the first two minutes a missing entry means "ask the
    // keyring again", not "log in without a password". Nor does it later: an
    // empty password goes out only when the user asks, or when it worked before.
    const bool keyringSettling = m_sinceStart.isValid() && m_sinceStart.elapsed() < 120000;
    const bool tryBlank = userAsked || QSettings().value(blankPasswordKey(hostId), false).toBool();
    const bool typedBlank = storeNew && newPassword.isEmpty(); // just added without a password
    // The keyring calls go to the one-thread keyring pool, in the order they
    // were asked for (a new password's save before any later read), and off
    // the GUI thread: a locked keyring can sit on its unlock prompt. The
    // validation job waits for the answer.
    const bool saving = storeNew && !newPassword.isEmpty();
    if (saving)
        ++g_keyringWrites;
    QFuture<KeyringRead> keyring = QtConcurrent::run(&m_keyringPool, [this, hostId, newPassword, saving] {
        // A failed save used to go unnoticed: the session ran on the typed
        // password and only the next start found nothing saved (issue #49).
        if (saving) {
            QString err;
            if (!m_credentials->store(hostId, newPassword, &err))
                postKeyringProblem(err);
            --g_keyringWrites;
        }
        KeyringRead k;
        if (!newPassword.isEmpty()) {
            k.password = newPassword;
            k.have = true;
            return k;
        }
        k.password = m_credentials->lookup(hostId, &k.have, &k.down, &k.error, &k.open);
        if (k.have && !k.down)
            QMetaObject::invokeMethod(this, [this, hostId] { keyringAnswered(hostId); }, Qt::QueuedConnection);
        return k;
    });
    m_pending.addFuture(QFuture<void>(keyring));
    m_pending.run([this, rec, isStream, isBaichuan, hostId, keyringSettling, fromKeyringRetry, tryBlank,
                   typedBlank, keyring] {
        const KeyringRead k = keyring.result();
        const bool havePassword = k.have;
        const bool keyringDown = k.down;
        const QString keyringError = k.error;
        const QString password = k.password;

        if (keyringDown && !isStream && keyringSettling) {
            // A locked wallet or a dismissed unlock prompt at login: ask
            // again shortly, as for a missing entry, rather than park the
            // host until a manual Reconnect.
            qCInfo(lcCore) << rec.addr << "can't read the keyring yet (" << keyringError
                           << "); asking again shortly";
            Validation v;
            v.status = tr("waiting for the keyring…");
            v.problem = Problem::Unreachable;
            v.keyringWait = true;
            v.keyringDown = true;
            postValidation(hostId, v);
            return;
        }

        if (keyringDown && !isStream) {
            // Can't read the saved password: don't log in with an empty one
            // (every rejected login counts toward the device's lockout).
            postKeyringProblem(keyringError);
            Validation v;
            v.status = tr("can't read the saved password — keyring unavailable");
            v.problem = Problem::Auth; // needs the user, not a retry loop
            v.keyringDown = true;
            postValidation(hostId, v);
            return;
        }

        const bool noSavedPassword = !havePassword && !isStream && !rec.username.isEmpty();
        if (noSavedPassword && fromKeyringRetry) {
            // An automatic retry of a host parked for the keyring: the keyring
            // answers now but has no entry for it. Never spend a login on an
            // empty password without the user: it stays parked.
            qCInfo(lcCore) << rec.addr << "keyring has no saved password; staying parked";
            Validation v;
            v.status = tr("can't read the saved password — keyring unavailable");
            v.problem = Problem::Auth;
            v.keyringDown = true;
            postValidation(hostId, v);
            return;
        }
        if (noSavedPassword && !tryBlank && (k.open || !keyringSettling)) {
            // The keyring is open and has no entry (the password was saved in
            // another one, say): tell the user. While it settles it is still
            // asked again, in case the password turns up.
            qCInfo(lcCore) << rec.addr << "no saved password in the keyring; not logging in without one";
            Validation v;
            v.status = tr("no saved password found in the keyring — re-enter it with Update credentials");
            v.problem = Problem::Auth;
            v.keyringWait = keyringSettling;
            postValidation(hostId, v);
            return;
        }
        if (noSavedPassword && keyringSettling && !k.open && !typedBlank) {
            qCInfo(lcCore) << rec.addr << "no saved password in the keyring yet; checking again shortly";
            Validation v;
            v.status = tr("waiting for the keyring…");
            v.problem = Problem::Unreachable;
            v.keyringWait = true;
            postValidation(hostId, v);
            return;
        }

        if (isStream) {
            const QString pw = password;
            QMetaObject::invokeMethod(
                this,
                [this, hostId, pw] {
                    const int r = rowForHostId(hostId);
                    if (r >= 0) {
                        m_entries[r].password = pw;
                        m_entries[r].primed = true;
                    }
                    m_validating.remove(hostId);
                },
                Qt::QueuedConnection);
            return;
        }

        if (isBaichuan) {
            // Answers for any other password are old ones (bc::LoginGuard).
            for (const auto &guard : loginGuards(rec))
                guard->setPassword(password);
            const BaichuanSession::LoginResult result =
                BaichuanSession::login(rec.addr, rec.port, rec.username, password);
            // The login works: this validation's own sessions (abilities
            // below) may log in even if an earlier refusal blocked the host.
            if (result.ok)
                for (const auto &guard : loginGuards(rec))
                    guard->reset();
            Validation v;
            v.password = password;
            v.hostName = result.device.name;
            v.model = result.device.model;
            v.channelNum = 1;
            // Most camera login replies omit privilege metadata. Reolink's
            // canonical admin account is the only account with a stable name
            // across those Baichuan firmware variants.
            v.isAdmin = result.device.isAdmin
                        || rec.username.compare(QStringLiteral("admin"), Qt::CaseInsensitive) == 0;
            v.sleepMode = result.device.sleep == 1 ? 1 : 0;
            v.sdkChannelNum = result.device.rawChannelNum;
            v.sdkDeviceType = bcfeatures::deviceTypeCode(result.device.type);
            qCInfo(lcProto) << rec.addr << "Baichuan validation: username" << rec.username
                            << "loginOk" << result.ok << "deviceAdmin" << result.device.isAdmin
                            << "effectiveAdmin" << v.isAdmin << "type" << result.device.model
                            << "nvrType" << result.device.isNvr << "channels"
                            << result.device.channelNum;
            // A single camera: channel 0, named by its login reply or cmd 80.
            auto addAsCamera = [&] {
                v.online = true;
                v.status = tr("online");
                v.problem = Problem::None;
                // Some cameras' login reply has no name (a Duo 3 left the row
                // named by its IP, issue #57); cmd 80 has the name and model.
                if (result.device.name.isEmpty()) {
                    BaichuanControl bc({rec.addr, rec.port, rec.username, password});
                    if (bc.open()) {
                        const QVariantMap info = bc.getConfigFlat(80, -1);
                        bc.close();
                        if (!info.value(QStringLiteral("name")).toString().isEmpty())
                            v.hostName = info.value(QStringLiteral("name")).toString();
                        if (!info.value(QStringLiteral("type")).toString().isEmpty())
                            v.model = info.value(QStringLiteral("type")).toString();
                    }
                }
                ChannelResult ch;
                ch.channel = 0;
                ch.name = v.hostName;
                ch.online = true;
                ch.codec = normalizeCodec(result.device.mainCodec);
                ch.mainSize = result.device.mainSize;
                ch.subSize = result.device.subSize;
                ch.caps.deviceType = bcfeatures::deviceTypeCode(result.device.type);
                v.channels.append(ch);
            };
            if (result.ok && (result.device.isNvr || result.device.channelNum > 1)) {
                // NVR with HTTP disabled (RLN8-410 v3.6.5 ships that way): its
                // cameras come from the cmd-145 ChannelInfoList it pushes after
                // login, names/models from cmd 318, its own from cmd 80.
                v.online = true;
                v.status = tr("online");
                v.problem = Problem::None;
                v.channelNum = qMax(2, result.device.channelNum);
                BaichuanControl bc({rec.addr, rec.port, rec.username, password});
                if (bc.open()) {
                    QVector<BaichuanControl::ChannelSlot> chanSlots =
                        BaichuanControl::parseChannelInfoList(bc.waitForPush(145, 4000));
                    const bool fromPush = !chanSlots.isEmpty();
                    if (!fromPush) {
                        // No push: probe each slot; an empty one answers 400.
                        for (int c = 0; c < result.device.channelNum && c < 64; ++c)
                            chanSlots.append({c, true, QString()});
                    }
                    const QVariantMap host = bc.getConfigFlat(80, -1);
                    if (!host.value(QStringLiteral("name")).toString().isEmpty())
                        v.hostName = host.value(QStringLiteral("name")).toString();
                    if (!host.value(QStringLiteral("type")).toString().isEmpty())
                        v.model = host.value(QStringLiteral("type")).toString();
                    for (const auto &slot : std::as_const(chanSlots)) {
                        if (!slot.connected)
                            continue;
                        const QVariantMap info = bc.getConfigFlat(318, slot.channel);
                        if (!fromPush && !info.contains(QStringLiteral("channelId")))
                            continue;
                        ChannelResult ch;
                        ch.channel = slot.channel;
                        ch.name = info.value(QStringLiteral("name")).toString();
                        ch.model = info.value(QStringLiteral("type")).toString();
                        if (ch.name.isEmpty())
                            ch.name = tr("Channel %1").arg(slot.channel + 1);
                        ch.online = true;
                        ch.uid = slot.uid;
                        v.channels.append(ch);
                    }
                    bc.close();
                }
                // A quick look at the HTTP and RTSP ports (closed ports refuse
                // at once on a LAN; 400 ms caps a filtered one).
                auto portOpen = [&](quint16 port) {
                    QTcpSocket s;
                    s.connectToHost(rec.addr, port);
                    const bool open = s.waitForConnected(400);
                    s.abort();
                    return open;
                };
                const bool web443 = portOpen(443), web80 = portOpen(80);
                const bool httpOpen = web443 || web80;
                const bool rtspOpen = portOpen(554);
                v.portsLimited = !httpOpen || !rtspOpen;
                qCInfo(lcProto) << rec.addr << "Baichuan NVR: channelNum" << result.device.channelNum
                                << "connected cameras" << v.channels.size() << "http" << httpOpen
                                << "rtsp" << rtspOpen;
                // A Home Hub finds recordings by the camera's UID. It doesn't
                // always send its camera list after a login (#108): ask its
                // web server then.
                const auto noUid = [](const ChannelResult &c) { return c.uid.isEmpty(); };
                if (httpOpen && bcfeatures::deviceTypeCode(result.device.type) == 13
                    && std::any_of(v.channels.cbegin(), v.channels.cend(), noUid)) {
                    QList<std::pair<int, bool>> web;
                    if (web443)
                        web.append({443, true});
                    if (web80)
                        web.append({80, false});
                    const QHash<int, QString> uids = fetchChannelUids(rec.addr, rec.username, password, web);
                    for (ChannelResult &c : v.channels)
                        if (c.uid.isEmpty())
                            c.uid = uids.value(c.channel);
                    qCInfo(lcProto) << rec.addr << "no camera list on port 9000; camera IDs over HTTP:"
                                    << uids.size() << "- still missing"
                                    << std::count_if(v.channels.cbegin(), v.channels.cend(), noUid);
                }
                if (v.channels.isEmpty() && !result.device.isNvr) {
                    // A camera with more than one lens (TrackFlex, issue #64)
                    // reports several channels but isn't an NVR and lists no
                    // cameras: it is one camera, as before 0.3.0.
                    qCInfo(lcProto) << rec.addr << "reports" << result.device.channelNum
                                    << "channels but no NVR cameras; adding it as a camera";
                    v.channelNum = 0;
                    v.portsLimited = false;
                    addAsCamera();
                } else if (v.channels.isEmpty()) {
                    v.online = false;
                    v.status = tr("NVR reports no connected cameras");
                    v.problem = Problem::Unreachable; // retry: cameras may still be booting
                }
            } else if (result.ok) {
                addAsCamera();
            } else {
                v.status = result.error;
                if (noSavedPassword && result.failKind == BaichuanSession::FailKind::Auth)
                    v.status = tr("no saved password found in the keyring — re-enter it with Update credentials");
                switch (result.failKind) {
                case BaichuanSession::FailKind::Auth: v.problem = Problem::Auth; break;
                case BaichuanSession::FailKind::Locked: v.problem = Problem::Locked; break;
                case BaichuanSession::FailKind::Denied: v.problem = Problem::Denied; break;
                case BaichuanSession::FailKind::Protocol: v.problem = Problem::Protocol; break;
                default: v.problem = Problem::Unreachable; break;
                }
                v.loginRefused = result.failKind == BaichuanSession::FailKind::Refused;
                v.refusalsEnded = v.loginRefused
                    && bc::LoginGuard::of(rec.addr, rec.username)->blocked() != bc::LoginRefusal::None;
            }
            // There's no HTTP ability list to say what each camera can do, so
            // read the native one (cmd 199). Without it a PTZ camera reached
            // only this way, such as an E1, had no PTZ controls (issue #65).
            if (v.online && !v.channels.isEmpty()) {
                BaichuanControl bc({rec.addr, rec.port, rec.username, password});
                if (bc.open()) {
                    const QByteArray support = bc.get(bcptz::kCmdAbilities, -1);
                    const auto items = bcptz::parseAbilityItems(support);
                    const auto hostAbility = bcptz::parseAbilityHost(support);
                    const bool replayExtern =
                        hostAbility.value(QStringLiteral("replayVersion")) & 0x80;
                    const int replayWord = hostAbility.value(QStringLiteral("replayVersion"));
                    const bool multiStreamReplay = replayWord & 0x200; // bit 9 (ChannelCaps)
                    const bool deleteRecord = replayWord & 0x400;      // bit 10 (ChannelCaps)
                    const bool replayIpc = hostAbility.value(QStringLiteral("replayIpcVersion")) & 0x1;
                    const auto lensTypes = readLensTypes(bc, items);
                    // A second lens on a channel of its own, as in the HTTP
                    // path below: listed as one camera here too, so the lens
                    // would go unseen (issue #93).
                    if (const int ch2 = bcptz::secondLensChannel(result.device.type,
                                                                 result.device.rawChannelNum, items);
                        ch2 >= 0 && v.channels.size() == 1 && v.channels.constFirst().channel == 0) {
                        const bool found = bcfeatures::encodeCfgHasMain(bc.get(56, ch2), ch2);
                        if (found)
                            v.channels.first().caps.lens2Channel = ch2;
                        qCInfo(lcProto) << rec.addr << "second lens on channel" << ch2
                                        << (found ? "found" : "has no stream");
                    }
                    bc.close();
                    for (ChannelResult &ch : v.channels) {
                        auto it = items.constFind(ch.channel);
                        // A lone camera may number its one record differently.
                        if (it == items.cend() && items.size() == 1 && v.channels.size() == 1)
                            it = items.cbegin();
                        if (it == items.cend())
                            continue;
                        bcptz::applyPtzAbilities(
                            *it, ch.caps,
                            {result.device.ptzMode,
                             bcptz::isIpcHost(result.device.type, result.device.rawChannelNum)});
                        ch.caps.subItems = it->value(QStringLiteral("@subItems"), 0);
                        // A binocular channel (two cmd-199 subItems) on an
                        // NVR or Home Hub carries its second lens on the same
                        // channel. A dual-lens camera on its own lists each
                        // lens as a channel instead, so it needs nothing
                        // here.
                        bcptz::applyCalibrationAbilities(
                            *it, hostAbility,
                            bcptz::isIpcHost(result.device.type, result.device.rawChannelNum), ch.caps);
                        bcptz::applyFocusAbilities(*it, ch.caps);
                        ch.caps.aiTypes = it->value(QStringLiteral("aitype"), -1);
                        ch.caps.trackLimitLens = bcptz::trackLimitLens(*it);
                        ch.caps.sportRecord = bcfeatures::sportRecordAbilityBit(
                            hostAbility, bc.deviceType(), bc.sdCard(), bc.diskNum());
                        // Battery camera from cmd 199 too (battery cameras rarely
                        // answer CGI): its <battery>, or the host's on a
                        // standalone camera.
                        if (it->value(QStringLiteral("battery"), 0) > 0
                            || (bcptz::isIpcHost(result.device.type, result.device.rawChannelNum)
                                && hostAbility.value(QStringLiteral("battery"), 0) > 0))
                            ch.caps.battery = true;
                        ch.caps.previewReplayLimit = hostAbility.value(QStringLiteral("previewReplayLimit"), 0) & 1;
                        ch.caps.sleepMode = it->value(QStringLiteral("remoteAbility"), 0) & 1;
                        // A standalone device, or a binocular one listed as
                        // two channels, is one list item: the device's
                        // ability.
                        const int bcType = bcfeatures::deviceTypeCode(result.device.type);
                        ch.caps.rfConfig = bcfeatures::rfConfigAbility(
                            *it, hostAbility, result.device.rfNumber,
                            v.channelNum <= 1
                                || (result.device.rawChannelNum == 2 && bcType != 8 && bcType != 9));
                        // The item's <ipcAudioTalk> bit 0.
                        if (it->contains(QStringLiteral("ipcAudioTalk")))
                            ch.caps.talk = it->value(QStringLiteral("ipcAudioTalk")) & 1;
                        // The same field's bit 1.
                        ch.caps.voiceChanger = (it->value(QStringLiteral("ipcAudioTalk"), 0) & 2) != 0;
                        ch.caps.siren = bcfeatures::supportManualRingDown(*it);
                        ch.caps.multiStreamReplay = multiStreamReplay;
                        ch.caps.deleteRecord = deleteRecord;
                        ch.caps.replayIpc = replayIpc;
                        ch.caps.replayFeatureTrack = bcfeatures::replayFeatureTrackLenses(
                            *it, hostAbility,
                            bcptz::isIpcHost(result.device.type, result.device.rawChannelNum));
                        ch.caps.playbackCover = bcfeatures::playbackCoverCaps(
                            *it, hostAbility, bcfeatures::deviceTypeCode(result.device.type));
                        ch.caps.fishEye = it->value(QStringLiteral("fishEye"), 0) & 1;
                        ch.caps.evtFileFaster = bcfeatures::evtFileFasterCaps(*it, hostAbility);
                        ch.caps.replaySpeed = bcfeatures::replaySpeedCaps(*it, hostAbility);
                        ch.caps.replayV2 = bcfeatures::replayV2Caps(*it, hostAbility);
                        ch.caps.homeHubHost = bcfeatures::deviceTypeCode(result.device.type) == 13;
                        ch.caps.previewSubStream = bcfeatures::previewSubStream(
                            *it, hostAbility,
                            bcptz::isIpcHost(result.device.type, result.device.rawChannelNum));
                        ch.caps.doorbell = ch.caps.doorbell || bcfeatures::isDoorbellChannelType(*it);
                        if (it->value(QStringLiteral("@subItems")) == 2 && v.channelNum > 1) {
                            ch.caps.lensCount = 2;
                            ch.caps.replayExternStream = replayExtern;
                            ch.caps.lensTypes = lensTypes.value(ch.channel);
                        }
                        qCInfo(lcProto) << rec.addr << "ch" << ch.channel << "native PTZ type"
                                        << it->value(QStringLiteral("ptzType"), 0) << "control"
                                        << it->value(QStringLiteral("ptzControl"), 0) << "-> ptz"
                                        << ch.caps.ptz << "zoom" << ch.caps.zoom << "presets"
                                        << ch.caps.ptzPreset << "speed" << ch.caps.ptzSpeed
                                        << "diagonal" << ch.caps.ptzDiagonal;
                    }
                }
            }
            postValidation(hostId, v);
            return;
        }

        auto client = std::make_shared<ReolinkHttpClient>(rec.addr, rec.port, rec.https,
                                                          rec.username, password);
        client->setIgnoreLoginBlock(true); // the validation login itself
        for (const auto &guard : loginGuards(rec))
            guard->setPassword(password);
        // Phase 1: device info, ch0 encoding, abilities, spotlight state, battery,
        // and the NVR channel list.  GetWhiteLed is also a capability probe because
        // several camera firmwares under-report the feature in GetAbility.
        const api::BatchResult b1 = client->call(Json::array({
            api::command(QStringLiteral("GetDevInfo")),
            api::command(QStringLiteral("GetEnc"), Json{{"channel", 0}}, 1),
            api::command(QStringLiteral("GetAbility"),
                         Json{{"User", {{"userName", rec.username.toStdString()}}}}),
            api::getWhiteLed(0),
            api::command(QStringLiteral("GetBatteryInfo"), Json{{"channel", 0}}),
            api::command(QStringLiteral("GetChannelstatus")),
        }));

        Validation v;
        v.password = password;
        v.status = tr("unreachable");
        api::Capabilities caps;
        QVector<api::ChannelInfo> channels;
        QString ch0codec = QStringLiteral("h264");
        QSize ch0MainSize, ch0SubSize;
        api::WhiteLedInfo ch0WhiteLed;

        if (b1.transportOk) {
            for (const api::CommandResult &r : b1.results) {
                if (r.cmd == QLatin1String("GetDevInfo") && r.ok) {
                    const Json info = jsonObj(r.value, "DevInfo");
                    v.hostName = QString::fromStdString(jsonStr(info, "name"));
                    v.model = QString::fromStdString(jsonStr(info, "model"));
                    v.channelNum = jsonInt(info, "channelNum", 1);
                    v.online = true;
                    v.status = tr("online");
                    v.client = client;
                } else if (r.cmd == QLatin1String("GetEnc") && r.ok) {
                    const Json enc = jsonObj(r.value, "Enc");
                    ch0codec = normalizeCodec(QString::fromStdString(
                        jsonStr(jsonObj(enc, "mainStream"), "vType")));
                    ch0MainSize = encStreamSize(enc, "mainStream");
                    ch0SubSize = encStreamSize(enc, "subStream");
                } else if (r.cmd == QLatin1String("GetAbility") && r.ok) {
                    caps = api::parseAbility(r.value);
                } else if (r.cmd == QLatin1String("GetWhiteLed") && r.ok) {
                    ch0WhiteLed = api::parseWhiteLed(r.value, r.range, 0);
                } else if (r.cmd == QLatin1String("GetBatteryInfo") && r.ok) {
                    v.battery = api::parseBatteryInfo(r.value);
                } else if (r.cmd == QLatin1String("GetChannelstatus") && r.ok) {
                    channels = api::parseChannelStatus(r.value);
                }
            }
        }
        if (v.online) {
            for (const auto &guard : loginGuards(rec)) // as for a native validation
                guard->reset();
            client->setIgnoreLoginBlock(false); // it becomes the host's client
        }
        if (!v.online) {
            if (!b1.error.isEmpty())
                v.status = b1.error;
            // The client knows WHY: transport failures are retried with
            // backoff; auth failures wait for the user (lockout counter).
            if (noSavedPassword && client->lastFailKind() == ReolinkHttpClient::FailKind::Auth)
                v.status = tr("no saved password found in the keyring — re-enter it with Update credentials");
            switch (client->lastFailKind()) {
            case ReolinkHttpClient::FailKind::Auth: v.problem = Problem::Auth; break;
            case ReolinkHttpClient::FailKind::Locked: v.problem = Problem::Locked; break;
            default: v.problem = Problem::Unreachable; break;
            }
            v.loginRefused = client->lastFailKind() == ReolinkHttpClient::FailKind::Refused;
            v.refusalsEnded = v.loginRefused
                && bc::LoginGuard::of(rec.addr, rec.username)->blocked() != bc::LoginRefusal::None;
            postValidation(hostId, v);
            return;
        }
        v.problem = Problem::None;
        v.isAdmin = caps.isAdmin;

        auto capsFor = [&](int ch) {
            return ch >= 0 && ch < caps.channels.size() ? caps.channels[ch] : api::ChannelCaps{};
        };

        // The light's type is a value of its own, apart from the older
        // floodlight-named support and control calls. Treat native cmd 199 as
        // an independent discovery source, not a fallback gated by HTTP:
        // older and NVR-proxied firmware can omit the HTTP aliases entirely.
        // Cache the one native probe per validation so standalone/NVR paths
        // never duplicate it.
        QHash<int, BaichuanControl::LightAbility> nativeLightsCache;
        bool nativeLightsRead = false;
        QHash<int, int> nativeSubItems; // channel -> cmd-199 subItem count
        QHash<int, QVector<api::LensPtz>> nativeLensPtz; // channel -> its lenses' PTZ
        QHash<int, int> nativeAiTypes; // channel -> cmd-199 <aitype> (see ChannelCaps)
        QHash<int, QHash<QString, int>> nativeItems; // channel -> its cmd-199 item
        QHash<int, QStringList> nativeLensTypes; // channel -> its lenses' cmd-738 types
        bool nativeReplayExtern = false; // host <replayVersion> bit 7 (see ChannelCaps)
        bool nativeMultiStreamReplay = false; // bit 9
        bool nativeDeleteRecord = false;      // bit 10
        bool nativeReplayIpc = false;         // host <replayIpcVersion> bit 0
        QHash<QString, int> nativeHost;  // the cmd-199 host record
        int nativeDeviceType = 0;
        bool nativeIpcHost = false;      // bcptz::isIpcHost of the login DeviceInfo
        QString nativeDeviceTypeName;    // login DeviceInfo <type>, <sdCard>, <diskNum>
        bool nativeSdCard = false;
        int nativeDiskNum = 0;
        int nativeRfNumber = 0;
        int nativeChannelNum = 0;
        auto readNativeLights = [&]() {
            if (nativeLightsRead)
                return nativeLightsCache;
            nativeLightsRead = true;
            BaichuanControl::Params p{rec.addr, 9000, rec.username, password};
            // Capability discovery must never add multi-second latency to cameras
            // that expose HTTP normally but have native TCP/9000 disabled. LAN
            // Baichuan replies are normally near-instant; fail soft and let the
            // conservative HTTP ability evidence cover slow edge cases. Generic
            // WhiteLed/type/brightness metadata never promotes Unknown.
            p.connectTimeoutMs = 300;
            p.replyTimeoutMs = 700;
            BaichuanControl bc(p);
            if (bc.open()) {
                // One cmd-199 read serves the lights and the lens counts.
                const QByteArray support = bc.get(bcptz::kCmdAbilities, -1);
                nativeLightsCache = BaichuanControl::parseLightAbilities(support);
                nativeHost = bcptz::parseAbilityHost(support);
                nativeDeviceType = bcfeatures::deviceTypeCode(bc.deviceType());
                nativeIpcHost = bcptz::isIpcHost(bc.deviceType(), bc.channelNum());
                nativeDeviceTypeName = bc.deviceType();
                nativeSdCard = bc.sdCard();
                nativeDiskNum = bc.diskNum();
                nativeRfNumber = bc.rfNumber();
                nativeChannelNum = bc.channelNum();
                v.sdkChannelNum = bc.channelNum();
                v.sdkDeviceType = nativeDeviceType;
                v.sleepMode = bc.sleepMode() == 1 ? 1 : 0;
                const int replayVersion = nativeHost.value(QStringLiteral("replayVersion"), -1);
                nativeReplayExtern = replayVersion > 0 && (replayVersion & 0x80);
                nativeMultiStreamReplay = replayVersion > 0 && (replayVersion & 0x200);
                nativeDeleteRecord = replayVersion > 0 && (replayVersion & 0x400);
                nativeReplayIpc = nativeHost.value(QStringLiteral("replayIpcVersion"), 0) & 0x1;
                qCInfo(lcProto) << rec.addr << "host replayVersion" << replayVersion
                                << "-> replay externStream" << nativeReplayExtern;
                const auto items = bcptz::parseAbilityItems(support);
                for (auto it = items.cbegin(); it != items.cend(); ++it)
                {
                    nativeSubItems.insert(it.key(), it->value(QStringLiteral("@subItems")));
                    nativeItems.insert(it.key(), *it);
                    nativeLensPtz.insert(it.key(), bcptz::lensPtzAbilities(*it));
                    if (it->contains(QStringLiteral("aitype")))
                        nativeAiTypes.insert(it.key(), it->value(QStringLiteral("aitype")));
                }
                nativeLensTypes = readLensTypes(bc, items);
                bc.close();
            }
            return nativeLightsCache;
        };

        if (v.channelNum <= 1) {
            // Standalone camera: a single channel 0.
            ChannelResult cr;
            cr.channel = 0;
            cr.name = v.hostName;
            cr.online = true;
            cr.codec = ch0codec;
            cr.mainSize = ch0MainSize;
            cr.subSize = ch0SubSize;
            cr.caps = capsFor(0);
            // GetWhiteLed is configuration metadata only. Real RLC-510A firmware
            // returns a complete WhiteLed object despite having no physical lamp.
            if (ch0WhiteLed.supported) {
                if (ch0WhiteLed.type != api::LightType::Unknown)
                    cr.caps.lightType = ch0WhiteLed.type;
            }
            const auto nativeLights = readNativeLights();
            cr.caps.deviceType = nativeDeviceType;
            if (!nativeItems.isEmpty())
                cr.caps.subItems = (nativeItems.size() == 1 ? nativeItems.cbegin().value() : nativeItems.value(0))
                                       .value(QStringLiteral("@subItems"), 0);
            // A lone camera may number its one cmd-199 record differently.
            cr.caps.aiTypes = nativeAiTypes.size() == 1 ? nativeAiTypes.cbegin().value()
                                                        : nativeAiTypes.value(0, -1);
            if (!nativeItems.isEmpty())
                cr.caps.trackLimitLens = bcptz::trackLimitLens(
                    nativeItems.size() == 1 ? nativeItems.cbegin().value() : nativeItems.value(0));
            cr.caps.sportRecord =
                bcfeatures::sportRecordAbilityBit(nativeHost, nativeDeviceTypeName, nativeSdCard, nativeDiskNum);
            if (nativeHost.value(QStringLiteral("battery"), 0) > 0
                || (!nativeItems.isEmpty()
                    && (nativeItems.size() == 1 ? nativeItems.cbegin().value() : nativeItems.value(0))
                               .value(QStringLiteral("battery"), 0) > 0))
                cr.caps.battery = true;
            cr.caps.previewReplayLimit = nativeHost.value(QStringLiteral("previewReplayLimit"), 0) & 1;
            if (!nativeItems.isEmpty())
                cr.caps.sleepMode = (nativeItems.size() == 1 ? nativeItems.cbegin().value() : nativeItems.value(0))
                                        .value(QStringLiteral("remoteAbility"), 0) & 1;
            cr.caps.rfConfig = bcfeatures::rfConfigAbility({}, nativeHost, nativeRfNumber, true);
            // The siren button follows bcfeatures::supportManualRingDown
            // whenever cmd 199 answered.
            if (!nativeItems.isEmpty()) {
                const auto &item = nativeItems.size() == 1 ? nativeItems.cbegin().value()
                                                           : nativeItems.value(0);
                cr.caps.siren = bcfeatures::supportManualRingDown(item);
                cr.caps.doorbell = cr.caps.doorbell || bcfeatures::isDoorbellChannelType(item);
                bcptz::applyCalibrationAbilities(item, nativeHost, true, cr.caps);
                bcptz::applyFocusAbilities(item, cr.caps);
            }
            const auto it = nativeLights.constFind(0);
            if (it != nativeLights.cend()) {
                cr.caps.lightSupport =
                    api::resolvedLightSupport(cr.caps.lightSupport, it->support);
                if (it->type != api::LightType::Unknown)
                    cr.caps.lightType = it->type;
            }
            if (api::hasVisibleLight(cr.caps.lightSupport)) {
                cr.caps.lightBrightness = cr.caps.lightBrightness || ch0WhiteLed.brightnessSupported;
                if (ch0WhiteLed.stateKnown)
                    cr.lightState = ch0WhiteLed.on ? 1 : 0;
            } else {
                // Do not publish generic/stale WhiteLed metadata for unsupported or
                // still-unknown hardware.
                cr.caps.lightBrightness = false;
                cr.lightState = -1;
            }
            // A second lens on a channel of its own, which HTTP's channelNum
            // (1) leaves out. Its GetEnc confirms there is a stream.
            if (const int ch2 = bcptz::secondLensChannel(nativeDeviceTypeName, nativeChannelNum, nativeItems);
                ch2 >= 0) {
                const api::BatchResult b2 = client->call(
                    Json::array({api::command(QStringLiteral("GetEnc"), Json{{"channel", ch2}}, 1)}));
                for (const api::CommandResult &r : b2.results) {
                    const Json enc = r.ok ? jsonObj(r.value, "Enc") : Json();
                    if (r.ok && jsonInt(enc, "channel", -1) == ch2 && encStreamSize(enc, "mainStream").isValid())
                        cr.caps.lens2Channel = ch2;
                }
                qCInfo(lcProto) << rec.addr << "second lens on channel" << ch2
                                << (cr.caps.lens2Channel >= 0 ? "found" : "has no stream");
            }
            v.talk = cr.caps.talk;
            v.channels.append(cr);
        } else {
            // NVR: one entry per ONLINE channel. Phase 2 fetches each channel's
            // main-stream codec (main can be h265 while sub is h264).
            QVector<api::ChannelInfo> online;
            for (const api::ChannelInfo &c : channels)
                if (c.online)
                    online.append(c);

            QHash<int, QString> codecByChannel;
            QHash<int, QSize> mainSizeByChannel;
            QHash<int, QSize> subSizeByChannel;
            QHash<int, int> lightStateByChannel;
            QSet<int> lightBrightnessSupported;
            QHash<int, api::LightType> explicitLightType;
            if (ch0WhiteLed.supported) {
                if (ch0WhiteLed.brightnessSupported)
                    lightBrightnessSupported.insert(0);
                if (ch0WhiteLed.type != api::LightType::Unknown)
                    explicitLightType[0] = ch0WhiteLed.type;
                if (ch0WhiteLed.stateKnown)
                    lightStateByChannel[0] = ch0WhiteLed.on ? 1 : 0;
            }
            if (!online.isEmpty()) {
                Json encCmds = Json::array();
                for (const api::ChannelInfo &c : online) {
                    encCmds.push_back(
                        api::command(QStringLiteral("GetEnc"), Json{{"channel", c.channel}}, 1));
                    // ch0 was already probed in phase 1.  Probe every other online
                    // channel directly so a missing GetAbility alias cannot hide a
                    // real spotlight control.
                    if (c.channel != 0)
                        encCmds.push_back(api::getWhiteLed(c.channel));
                }
                const api::BatchResult b2 = client->call(encCmds);
                if (b2.transportOk)
                    for (const api::CommandResult &r : b2.results) {
                        if (r.cmd == QLatin1String("GetEnc") && r.ok) {
                            const Json enc = jsonObj(r.value, "Enc");
                            const int ch = jsonInt(enc, "channel", 0);
                            codecByChannel[ch] = normalizeCodec(QString::fromStdString(
                                jsonStr(jsonObj(enc, "mainStream"), "vType")));
                            mainSizeByChannel[ch] = encStreamSize(enc, "mainStream");
                            subSizeByChannel[ch] = encStreamSize(enc, "subStream");
                        } else if (r.cmd == QLatin1String("GetWhiteLed") && r.ok) {
                            const api::WhiteLedInfo wl = api::parseWhiteLed(r.value, r.range, -1);
                            if (wl.supported && wl.channel >= 0) {
                                if (wl.brightnessSupported)
                                    lightBrightnessSupported.insert(wl.channel);
                                if (wl.type != api::LightType::Unknown)
                                    explicitLightType[wl.channel] = wl.type;
                                if (wl.stateKnown)
                                    lightStateByChannel[wl.channel] = wl.on ? 1 : 0;
                            }
                        }
                    }
            }
            const auto nativeLights = readNativeLights();

            for (const api::ChannelInfo &c : online) {
                ChannelResult cr;
                cr.channel = c.channel;
                cr.name = c.name;
                cr.model = c.model;
                cr.online = true;
                cr.codec = codecByChannel.value(c.channel, QStringLiteral("h264"));
                cr.mainSize = mainSizeByChannel.value(c.channel);
                cr.subSize = subSizeByChannel.value(c.channel);
                cr.uid = c.uid;
                cr.caps = capsFor(c.channel);
                if (explicitLightType.contains(c.channel))
                    cr.caps.lightType = explicitLightType.value(c.channel);
                const auto native = nativeLights.constFind(c.channel);
                if (native != nativeLights.cend()) {
                    cr.caps.lightSupport =
                        api::resolvedLightSupport(cr.caps.lightSupport, native->support);
                    if (native->type != api::LightType::Unknown)
                        cr.caps.lightType = native->type;
                }
                if (api::hasVisibleLight(cr.caps.lightSupport)) {
                    if (lightBrightnessSupported.contains(c.channel))
                        cr.caps.lightBrightness = true;
                    cr.lightState = lightStateByChannel.value(c.channel, -1);
                } else {
                    cr.caps.lightBrightness = false;
                    cr.lightState = -1;
                }
                cr.caps.aiTypes = nativeAiTypes.value(c.channel, -1);
                if (nativeItems.contains(c.channel))
                    cr.caps.trackLimitLens = bcptz::trackLimitLens(nativeItems[c.channel]);
                cr.caps.sportRecord =
                    bcfeatures::sportRecordAbilityBit(nativeHost, nativeDeviceTypeName, nativeSdCard, nativeDiskNum);
                if (nativeItems.value(c.channel).value(QStringLiteral("battery"), 0) > 0
                    || (nativeIpcHost && nativeHost.value(QStringLiteral("battery"), 0) > 0))
                    cr.caps.battery = true;
                cr.caps.previewReplayLimit = nativeHost.value(QStringLiteral("previewReplayLimit"), 0) & 1;
                cr.caps.sleepMode = nativeItems.value(c.channel).value(QStringLiteral("remoteAbility"), 0) & 1;
                // A two-channel camera is one list item with the device's
                // ability.
                cr.caps.rfConfig = bcfeatures::rfConfigAbility(
                    nativeItems.value(c.channel), nativeHost, nativeRfNumber,
                    nativeChannelNum == 2 && nativeDeviceType != 8 && nativeDeviceType != 9);
                cr.caps.multiStreamReplay = nativeMultiStreamReplay;
                cr.caps.deleteRecord = nativeDeleteRecord;
                cr.caps.replayIpc = nativeReplayIpc;
                if (nativeItems.contains(c.channel)) {
                    cr.caps.replayFeatureTrack = bcfeatures::replayFeatureTrackLenses(
                        nativeItems[c.channel], nativeHost, nativeIpcHost);
                    cr.caps.fishEye = nativeItems[c.channel].value(QStringLiteral("fishEye"), 0) & 1;
                }
                if (!nativeHost.isEmpty()) {
                    cr.caps.playbackCover = bcfeatures::playbackCoverCaps(
                        nativeItems.value(c.channel), nativeHost, nativeDeviceType);
                    cr.caps.evtFileFaster = bcfeatures::evtFileFasterCaps(nativeItems.value(c.channel), nativeHost);
                    cr.caps.replaySpeed = bcfeatures::replaySpeedCaps(nativeItems.value(c.channel), nativeHost);
                    cr.caps.replayV2 = bcfeatures::replayV2Caps(nativeItems.value(c.channel), nativeHost);
                    cr.caps.homeHubHost = nativeDeviceType == 13;
                    cr.caps.previewSubStream =
                        bcfeatures::previewSubStream(nativeItems.value(c.channel), nativeHost, nativeIpcHost);
                }
                if (nativeItems.contains(c.channel)) {
                    const auto &item = nativeItems[c.channel];
                    cr.caps.siren = bcfeatures::supportManualRingDown(item);
                    cr.caps.doorbell = cr.caps.doorbell || bcfeatures::isDoorbellChannelType(item);
                }
                cr.caps.subItems = nativeSubItems.value(c.channel);
                // A dual-lens camera on this NVR (see the Baichuan-only path).
                if (nativeSubItems.value(c.channel) == 2) {
                    cr.caps.lensCount = 2;
                    cr.caps.lensPtz = nativeLensPtz.value(c.channel);
                    // The NVR's HTTP GetAbility reports the X16's ptzPreset /
                    // ptzPatrol as 0; its lenses' cmd-199 records have them
                    // (and they're edited natively), as applyPtzAbilities
                    // folds them on the Baichuan path.
                    for (const api::LensPtz &lens : std::as_const(cr.caps.lensPtz)) {
                        cr.caps.ptzPreset = cr.caps.ptzPreset || lens.preset;
                        cr.caps.ptzPatrol = cr.caps.ptzPatrol || lens.patrol;
                        cr.caps.ptzPresetImage = cr.caps.ptzPresetImage || lens.presetImage;
                        cr.caps.ptzPatrolSettings = cr.caps.ptzPatrolSettings || lens.patrolSettings;
                    }
                    cr.caps.replayExternStream = nativeReplayExtern;
                    cr.caps.lensTypes = nativeLensTypes.value(c.channel);
                }
                if (nativeItems.contains(c.channel)) {
                    bcptz::applyCalibrationAbilities(nativeItems[c.channel], nativeHost, false, cr.caps);
                    bcptz::applyFocusAbilities(nativeItems[c.channel], cr.caps);
                }
                v.talk = v.talk || cr.caps.talk;
                v.channels.append(cr);
            }
            if (v.channels.isEmpty()) {
                // NVR reachable but no online cameras yet — keep a placeholder.
                ChannelResult cr;
                cr.channel = 0;
                cr.name = v.hostName;
                cr.online = false;
                v.channels.append(cr);
            }
        }
        postValidation(hostId, v);
    });
}

std::shared_ptr<ReolinkHttpClient> DeviceManager::clientFor(int row)
{
    if (row < 0 || row >= m_entries.size())
        return {};
    Entry &e = m_entries[row];
    if (e.rec.kind == QLatin1String("stream") || !e.primed)
        return {};
    if (!e.client)
        e.client = std::make_shared<ReolinkHttpClient>(e.rec.addr, e.rec.port, e.rec.https,
                                                       e.rec.username, e.password);
    return e.client;
}

namespace {
// Whether a single-command batch succeeded; otherwise why not, for the UI.
bool singleOk(const api::BatchResult &b, QString *error)
{
    if (b.transportOk && !b.results.isEmpty() && b.results.first().ok)
        return true;
    if (!b.transportOk)
        *error = b.error.isEmpty() ? QObject::tr("no reply") : b.error;
    else if (b.results.isEmpty())
        *error = QObject::tr("no reply");
    else
        *error = b.results.first().detail.isEmpty()
                     ? QObject::tr("device error %1").arg(b.results.first().rspCode)
                     : b.results.first().detail;
    return false;
}

// One PTZ action: the native command first, then the HTTP one when the
// device has HTTP. Returns whether either worked; *error says why not.
bool ptzNativeThenHttp(NativePtzLink *link, quint32 cmdId, int channel, const QByteArray &body,
                       ReolinkHttpClient *http, const Json &httpCommand, QString *error)
{
    error->clear();
    if (link) {
        const NativePtzLink::Reply r = link->call(cmdId, channel, body);
        if (r.ok())
            return true;
        *error = r.sent ? QObject::tr("device refused (status %1)").arg(r.status)
                        : QObject::tr("no answer over the native protocol");
    }
    if (http && !httpCommand.is_null()) {
        if (link)
            qCDebug(lcProto) << "PTZ cmd" << cmdId << "native failed (" << *error
                             << "), trying HTTP";
        return singleOk(http->call(Json::array({httpCommand})), error);
    }
    if (error->isEmpty())
        *error = QObject::tr("device not ready");
    return false;
}

// The lens positions, native first: the GetZoomFocus value (with _range) or
// an invalid QVariant.
QVariant readZoomFocus(NativePtzLink *link, ReolinkHttpClient *http, int channel)
{
    if (link) {
        const NativePtzLink::Reply r = link->call(bcptz::kCmdZoomFocusRead, channel);
        if (r.ok()) {
            const QVariantMap v = bcptz::zoomFocusState(r.body);
            if (!v.isEmpty())
                return v;
        }
    }
    if (http) {
        const api::CommandResult r = getWithRetry(*http, QStringLiteral("GetZoomFocus"), channel);
        if (r.ok)
            return valueWithRange(r);
    }
    return {};
}

// `lens` is a second lens on a channel of its own (a camera added directly):
// that channel's plain main / sub streams, recordings and events are its.
bool onOwnChannel(const api::ChannelCaps &caps, int lens)
{
    return lens == 1 && caps.lensCount <= 1 && caps.lens2Channel >= 0;
}

// The lens a click on aims the other one (pinpoint), or -1: exactly one of a
// dual-lens camera's two lenses must report it.
int pinpointLens(const api::ChannelCaps &caps)
{
    if (caps.lensCount < 2 || caps.lensPtz.size() != 2)
        return -1;
    const bool a = caps.lensPtz.at(0).pinpoint, b = caps.lensPtz.at(1).pinpoint;
    return a == b ? -1 : (a ? 0 : 1);
}

bool isDiagonal(const QString &op)
{
    return (op.startsWith(QLatin1String("Left")) || op.startsWith(QLatin1String("Right")))
           && (op.endsWith(QLatin1String("Up")) || op.endsWith(QLatin1String("Down")));
}
} // namespace

void DeviceManager::setPtzLens(int row, int lens)
{
    if (row < 0 || row >= m_entries.size() || m_entries.at(row).caps.lensCount < 2)
        return;
    m_entries[row].ptzLens = lens;
    const int ch = m_entries.at(row).channel;
    if (const auto link = ptzLinkFor(row))
        link->post([ch, lens](NativePtzLink &l) { l.setSubChannel(ch, lens); });
}

std::shared_ptr<NativePtzLink> DeviceManager::ptzLinkFor(int row)
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed)
        return {};
    BaichuanControl::Params p{e.rec.addr, 9000, e.rec.username, e.password};
    // Short waits: a move that waits is a camera that overshoots.
    p.connectTimeoutMs = 1500;
    p.replyTimeoutMs = 3000;
    // The session is held while it listens (privacy, alarms): notice a
    // device that vanished without a word.
    p.tcpKeepAlive = true;
    std::shared_ptr<NativePtzLink> &link = m_ptzLinks[e.rec.id];
    if (link && (link->params().host != p.host || link->params().username != p.username
                 || link->params().password != p.password)) {
        // New address or login: start over. The old session's queued moves
        // are dropped, so its cameras' move queues start over too.
        link.reset();
        for (auto it = m_ptzMotion.begin(); it != m_ptzMotion.end();)
            it = it.key().first == e.rec.id ? m_ptzMotion.erase(it) : std::next(it);
    }
    if (!link) {
        link = std::make_shared<NativePtzLink>(p);
        // Pushes come on the session thread; they're handled on ours.
        QPointer<DeviceManager> self(this);
        const qint64 hostId = e.rec.id;
        const quint64 gen = ++m_ptzLinkGen;
        clearAlarmPush(hostId); // a new session: nothing heard on it yet
        m_alarmPush[hostId].gen = gen;
        link->setPushHandler([self, hostId, gen](quint32 cmdId, quint16, const QByteArray &xml) {
            if (cmdId == bcalarm::kCmdAlarmReport || cmdId == bcalarm::kCmdCameraState) {
                QMetaObject::invokeMethod(self, [self, hostId, gen, cmdId, xml] {
                    if (self)
                        self->onAlarmSessionPush(hostId, gen, cmdId, xml);
                }, Qt::QueuedConnection);
                return;
            }
            if (cmdId != bcptz::kCmdCoordinateReport && cmdId != bcptz::kCmdPtzTaskStatusReport
                && cmdId != bcptz::kCmdPtAutoCalibProgress && cmdId != bcfeatures::kCmdSportRecordStatus
                && cmdId != bcfeatures::kCmdSleepStatusReport)
                return;
            QMetaObject::invokeMethod(self, [self, hostId, cmdId, xml] {
                if (self)
                    self->onPtzPush(hostId, cmdId, xml);
            }, Qt::QueuedConnection);
        });
        // Each login's DeviceInfo <sleep> is the privacy state of every
        // channel.
        link->setLoginHandler([self, hostId](const BaichuanControl &bc) {
            const bool on = bc.sleepMode() == 1;
            const PrivacyHost host{bc.channelNum(), bcfeatures::deviceTypeCode(bc.deviceType())};
            QMetaObject::invokeMethod(self, [self, hostId, on, host] {
                if (!self)
                    return;
                self->m_privacyHosts.insert(hostId, host);
                self->setHostPrivacyMode(hostId, on);
            }, Qt::QueuedConnection);
        });
        link->setSessionHandler([self, hostId, gen](NativePtzLink::SessionEvent ev, int subscribe) {
            QMetaObject::invokeMethod(self, [self, hostId, gen, ev, subscribe] {
                if (self)
                    self->onAlarmSessionEvent(hostId, gen, ev, subscribe);
            }, Qt::QueuedConnection);
        });
        updatePinpointListening(hostId);
    }
    return link;
}

std::shared_ptr<BcHostSession> DeviceManager::controlSessionFor(int row)
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed)
        return {};
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    std::shared_ptr<BcHostSession> &session = m_controlSessions[e.rec.id];
    if (session && (session->params().host != p.host || session->params().username != p.username
                    || session->params().password != p.password)) {
        // New address or login: the old session must never log in again.
        std::shared_ptr<BcHostSession> old = std::move(session);
        old->requestStop();
        m_pending.runAlways([old = std::move(old)]() mutable { old.reset(); });
    }
    if (!session) {
        // While open it holds one of the host's session slots.
        BcHostSession::Options o;
        o.limit = &m_sessions;
        o.hostId = e.rec.id;
        session = std::make_shared<BcHostSession>(p, o);
    }
    return session;
}

std::function<bool()> DeviceManager::sessionGate(const std::shared_ptr<BcHostSession> &session)
{
    return [session] { return session->reserveSlot(); };
}

std::function<void()> DeviceManager::sessionUngate(const std::shared_ptr<BcHostSession> &session)
{
    return [session] { session->releaseReservation(); };
}

void DeviceManager::invalidateControlSession(qint64 hostId, bool reconnect)
{
    if (const auto session = m_controlSessions.value(hostId))
        session->invalidate(reconnect);
}

void DeviceManager::runHostJob(int row, bool write, const BaichuanControl::Params &params,
                               std::function<void(BcJobSession &)> job)
{
    if (row < 0 || row >= m_entries.size())
        return;
    runHostJob(m_entries.at(row).rec.id, controlSessionFor(row), write, params, std::move(job));
}

void DeviceManager::runHostJob(qint64 hostId, const std::shared_ptr<BcHostSession> &session, bool write,
                               const BaichuanControl::Params &params, std::function<void(BcJobSession &)> job)
{
    auto run = [session, params, write, job = std::move(job)] {
        BcJobSession bc(session, params, write ? BcJobSession::Kind::Write : BcJobSession::Kind::Read);
        job(bc);
    };
    if (write)
        m_writes.enqueue(hostId, std::move(run));
    else if (session)
        runSharedRead(hostId, session, std::move(run));
    else
        runRead(hostId, std::move(run));
}

std::shared_ptr<ReolinkHttpClient> DeviceManager::ptzHttpFor(int row)
{
    if (row < 0 || row >= m_entries.size()
        || m_entries.at(row).rec.transport == QLatin1String("baichuan"))
        return {};
    return clientFor(row);
}

// PTZ jobs (live moves, and the native PTZ config reads and writes: guard
// and home, focus area and settings, zoom multiples, track masks,
// calibration, PTZ config commands) run on the host's NativePtzLink, its own
// persistent session that sends one request at a time in order. They don't
// go through m_writes: a move must not wait behind a settings write, and the
// link is already serial per device. Its HTTP fallbacks for preset and patrol
// changes do go through m_writes (runPtzCommand).
void DeviceManager::runPtzJob(int row, std::function<void(NativePtzLink *)> job)
{
    // The job gets the link as a plain pointer: a link must never own a
    // reference to itself, or the last one could be dropped on its own
    // thread, which can't join itself.
    if (const auto link = ptzLinkFor(row))
        link->post([job = std::move(job)](NativePtzLink &l) { job(&l); });
    else
        m_pending.run([job = std::move(job)] { job(nullptr); });
}

void DeviceManager::ptzMove(int row, const QString &op, int speed)
{
    if (row < 0 || row >= m_entries.size())
        return;
    QString move = op;
    // A left/right-only lens gets the sideways part of a diagonal, an
    // up/down-only one the vertical part, a four-way one the sideways part.
    const Entry &e = m_entries.at(row);
    int direction = e.caps.ptzDirection;
    if (e.ptzLens >= 0 && e.ptzLens < e.caps.lensPtz.size())
        direction = e.caps.lensPtz.at(e.ptzLens).direction;
    const bool horizontal = move.startsWith(QLatin1String("Left")) || move.startsWith(QLatin1String("Right"));
    const bool vertical = move.endsWith(QLatin1String("Up")) || move.endsWith(QLatin1String("Down"));
    if (direction == 9 && horizontal) {
        if (!vertical)
            return;
        move = move.endsWith(QLatin1String("Up")) ? QStringLiteral("Up") : QStringLiteral("Down");
    } else if (direction == 192 && vertical) {
        if (!horizontal)
            return;
        move = move.startsWith(QLatin1String("Left")) ? QStringLiteral("Left") : QStringLiteral("Right");
    } else if ((direction == 201 || (direction < 0 && !e.caps.ptzDiagonal)) && isDiagonal(move)) {
        move = move.startsWith(QLatin1String("Left")) ? QStringLiteral("Left") : QStringLiteral("Right");
    }
    sendPtzMotion(row, move, speed);
}

void DeviceManager::ptzStop(int row)
{
    sendPtzMotion(row, QStringLiteral("Stop"), 0);
}

void DeviceManager::sendPtzMotion(int row, const QString &op, int speed)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const auto link = ptzLinkFor(row);
    const auto http = ptzHttpFor(row);
    if (!link && !http)
        return;
    const Entry &e = m_entries.at(row);
    std::shared_ptr<PtzMotion> &slot = m_ptzMotion[qMakePair(e.rec.id, e.channel)];
    if (!slot)
        slot = std::make_shared<PtzMotion>();
    const std::shared_ptr<PtzMotion> motion = slot;
    {
        QMutexLocker lock(&motion->mutex);
        motion->op = op; // replaces any move not yet sent
        motion->speed = speed;
        motion->hasPending = true;
        if (motion->sending)
            return;
        motion->sending = true;
    }
    const int ch = e.channel;
    const bool speedNative = e.caps.ptzSpeed;
    runPtzJob(row, [http, motion, ch, speedNative](NativePtzLink *link) {
        for (;;) {
            QString op;
            int speed = 0;
            {
                QMutexLocker lock(&motion->mutex);
                if (!motion->hasPending) {
                    motion->sending = false;
                    return;
                }
                op = motion->op;
                speed = motion->speed;
                motion->hasPending = false;
            }
            const bool stop = op == QLatin1String("Stop");
            QString error;
            if (!ptzNativeThenHttp(link, bcptz::kCmdControl, ch,
                                   bcptz::controlXml(ch, op, stop || !speedNative ? 0 : speed),
                                   http.get(),
                                   stop ? api::ptzCtrl(ch, op) : api::ptzCtrl(ch, op, speed),
                                   &error))
                qCWarning(lcProto) << "PTZ" << op << "failed:" << error;
        }
    });
}

void DeviceManager::ptzPreset(int row, int presetId)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const auto http = ptzHttpFor(row);
    const int ch = m_entries.at(row).channel;
    runPtzJob(row, [http, ch, presetId](NativePtzLink *link) {
        QString error;
        if (!ptzNativeThenHttp(link, bcptz::kCmdPresetGo, ch, bcptz::presetGoXml(ch, presetId),
                               http.get(), api::ptzCtrl(ch, QStringLiteral("ToPos"), 32, presetId),
                               &error))
            qCWarning(lcProto) << "PTZ preset" << presetId << "failed:" << error;
    });
}

void DeviceManager::runPtzCommand(int row, const QString &label, const Json &command)
{
    auto client = ptzHttpFor(row);
    if (!client) {
        emit ptzCommandDone(row, label, false,
                            row >= 0 && row < m_entries.size() && m_entries.at(row).primed
                                ? tr("not available without the device's HTTP API")
                                : tr("device not ready"));
        return;
    }
    // A preset or patrol change over HTTP: in the host's write queue.
    m_writes.enqueue(rowRef(row).hostId, [this, client, ref = rowRef(row), label, command] {
        QString error;
        const bool ok = singleOk(client->call(Json::array({command})), &error);
        if (!ok)
            qCWarning(lcProto) << "PTZ" << label << "failed:" << error;
        postToRow(ref, [this, label, ok, error](int row) { emit ptzCommandDone(row, label, ok, error); });
    });
}

void DeviceManager::fetchPtzState(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const auto http = ptzHttpFor(row);
    const Entry &e = m_entries.at(row);
    const int ch = e.channel;
    const bool lens = e.caps.zoom || e.caps.focus || e.caps.zoomFocusPos;
    const bool presets = e.caps.ptzPreset;
    // Presets and patrol on the lens that has them (the X16's PTZ lens).
    int presetLens = NativePtzLink::kSelectedLens;
    if (e.caps.lensPtz.size() > 1) {
        presetLens = -1;
        if (e.ptzLens >= 0 && e.ptzLens < e.caps.lensPtz.size() && e.caps.lensPtz.at(e.ptzLens).preset)
            presetLens = e.ptzLens;
        else
            for (int i = 0; i < e.caps.lensPtz.size() && presetLens < 0; ++i)
                if (e.caps.lensPtz.at(i).preset)
                    presetLens = i;
    }
    const bool patrol = presetLens >= 0 ? e.caps.lensPtz.at(presetLens).patrol : e.caps.ptzPatrol;
    // What HTTP adds: what the native reads didn't give, and what has no
    // native form (patrols, AI tracking). On the thread pool, not the PTZ
    // session's thread: a move pressed meanwhile mustn't wait behind it.
    auto finish = [this, http, ch](int row, QVariantMap values) {
        if (values.contains(QStringLiteral("GetPtzPreset")))
            syncPresetImages(row, values.value(QStringLiteral("GetPtzPreset"))
                                      .toMap()
                                      .value(QStringLiteral("PtzPreset"))
                                      .toList());
        if (!http) {
            emit ptzStateLoaded(row, values);
            return;
        }
        m_pending.run([this, http, ref = rowRef(row), ch, values]() mutable {
            static const QStringList cmds = {
                QStringLiteral("GetZoomFocus"), QStringLiteral("GetPtzPreset"),
                QStringLiteral("GetPtzPatrol"), QStringLiteral("GetPtzGuard")};
            for (const QString &c : cmds) {
                if (values.contains(c))
                    continue;
                const api::CommandResult r = getWithRetry(*http, c, ch);
                if (r.ok)
                    values.insert(c, valueWithRange(r));
            }
            postToRow(ref, [this, values](int row) { emit ptzStateLoaded(row, values); });
        });
    };
    runPtzJob(row, [this, finish, ref = rowRef(row), ch, lens, presets, presetLens, patrol](NativePtzLink *link) {
        QVariantMap values;
        if (link) {
            if (lens) {
                const QVariant zf = readZoomFocus(link, nullptr, ch);
                if (zf.isValid())
                    values.insert(QStringLiteral("GetZoomFocus"), zf);
            }
            if (presets) {
                const NativePtzLink::Reply r = link->call(bcptz::kCmdPresetList, ch, {}, presetLens);
                const QVariantMap v = r.ok() ? bcptz::presetsState(r.body) : QVariantMap();
                if (!v.isEmpty())
                    values.insert(QStringLiteral("GetPtzPreset"), v);
            }
            if (patrol) {
                const NativePtzLink::Reply r = link->call(bcptz::kCmdCruiseRead, ch, {}, presetLens);
                const QVariantMap v =
                    r.ok() ? bcptz::cruiseState(bcptz::parseCruises(r.body), bcptz::parseCruise(r.body))
                           : QVariantMap();
                if (!v.isEmpty())
                    values.insert(QStringLiteral("GetPtzPatrol"), v);
            }
            const NativePtzLink::Reply r = link->call(bcptz::kCmdGuardRead, ch);
            const QVariantMap v = r.ok() ? bcptz::guardState(r.body) : QVariantMap();
            if (!v.isEmpty())
                values.insert(QStringLiteral("GetPtzGuard"), v);
        }
        postToRow(ref, [finish, values](int row) { finish(row, values); });
    });
}

void DeviceManager::fetchZoomFocus(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const auto http = ptzHttpFor(row);
    const int ch = m_entries.at(row).channel;
    // Native on the PTZ session; the HTTP fallback on the thread pool, so a
    // move pressed meanwhile doesn't wait behind it.
    auto viaHttp = [this, http, ch](int row) {
        if (!http)
            return;
        m_pending.run([this, http, ref = rowRef(row), ch] {
            const QVariant zf = readZoomFocus(nullptr, http.get(), ch);
            if (!zf.isValid())
                return;
            const QVariantMap values{{QStringLiteral("GetZoomFocus"), zf}};
            postToRow(ref, [this, values](int row) { emit ptzStateLoaded(row, values); });
        });
    };
    runPtzJob(row, [this, viaHttp, ref = rowRef(row), ch](NativePtzLink *link) {
        const QVariant zf = link ? readZoomFocus(link, nullptr, ch) : QVariant();
        postToRow(ref, [this, viaHttp, zf](int row) {
            if (!zf.isValid())
                viaHttp(row);
            else
                emit ptzStateLoaded(row, QVariantMap{{QStringLiteral("GetZoomFocus"), zf}});
        });
    });
}

void DeviceManager::ptzZoomFocusTo(int row, const QString &what, int pos)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const auto http = ptzHttpFor(row);
    const int ch = m_entries.at(row).channel;
    const bool focus = what == QLatin1String("focus");
    runPtzJob(row, [this, http, ref = rowRef(row), ch, focus, pos](NativePtzLink *link) {
        QString error;
        const bool ok = ptzNativeThenHttp(
            link, bcptz::kCmdZoomFocusSet, ch, bcptz::zoomFocusXml(ch, focus, pos), http.get(),
            api::startZoomFocus(ch, focus ? QStringLiteral("FocusPos") : QStringLiteral("ZoomPos"),
                                pos),
            &error);
        if (!ok)
            qCWarning(lcProto) << "PTZ StartZoomFocus failed:" << error;
        postToRow(ref, [this, ok, error](int row) {
            emit ptzCommandDone(row, QStringLiteral("StartZoomFocus"), ok, error);
        });
    });
}

void DeviceManager::ptzAutoFocus(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const auto http = ptzHttpFor(row);
    const int ch = m_entries.at(row).channel;
    runPtzJob(row, [this, http, ref = rowRef(row), ch](NativePtzLink *link) {
        // Through an RLN8-410 every autofocus command is refused (Baichuan
        // 224/225: 405). The camera does refocus after any zoom move, landing
        // back on the sharp position (verified: focus defocused to 300
        // returned to 678 after zoom 0 -> 1 -> 0), so trigger it with a
        // one-step nudge and back.
        QString error;
        bool ok = false;
        const QVariantMap zf = readZoomFocus(link, http.get(), ch).toMap();
        const int pos = zf.value(QStringLiteral("ZoomFocus")).toMap().value(QStringLiteral("zoom"))
                            .toMap().value(QStringLiteral("pos"), -1).toInt();
        const int max = zf.value(QStringLiteral("_range")).toMap().value(QStringLiteral("ZoomFocus"))
                            .toMap().value(QStringLiteral("zoom")).toMap().value(QStringLiteral("pos"))
                            .toMap().value(QStringLiteral("max"), pos + 1).toInt();
        auto zoomTo = [&](int target) {
            return ptzNativeThenHttp(link, bcptz::kCmdZoomFocusSet, ch,
                                     bcptz::zoomFocusXml(ch, false, target), http.get(),
                                     api::startZoomFocus(ch, QStringLiteral("ZoomPos"), target),
                                     &error);
        };
        if (pos < 0) {
            error = tr("couldn't read the lens position");
        } else {
            ok = zoomTo(pos < max ? pos + 1 : pos - 1);
            if (ok) {
                QThread::msleep(1200);
                ok = zoomTo(pos);
            }
        }
        if (!ok)
            qCWarning(lcProto) << "PTZ auto focus failed:" << error;
        postToRow(ref, [this, ok, error](int row) {
            emit ptzCommandDone(row, QStringLiteral("AutoFocus"), ok, error);
        });
    });
}

void DeviceManager::ptz3D(int row, double left, double top, double w, double h, int speed,
                          bool mainStream)
{
    if (row < 0 || row >= m_entries.size())
        return;
    // Baichuan cmd 445, box as fractions of the picture; through an NVR the
    // HTTP Set3DPos is refused, so this is the one route (see
    // ptz3DLocationXml).
    const QString stream = mainStream ? QStringLiteral("mainStream") : QStringLiteral("subStream");
    runBaichuanPtzCommand(row, QStringLiteral("Set3DPos"), 445,
                          BaichuanControl::ptz3DLocationXml(left, top, w, h, speed, stream));
}

void DeviceManager::ptzPinpoint(int row, int lens, double x, double y, int speed, bool mainStream)
{
    if (row < 0 || row >= m_entries.size() || m_entries.at(row).caps.lensCount < 2)
        return;
    // Gives the NORMAL stream group (our lens 0, the wide view) sub-channel
    // 0, the other group 1. Which lens is the pinpoint view: the one whose
    // ability has ptzControl bit 15.
    if (lens == pinpointLens(m_entries.at(row).caps)) {
        runBaichuanPtzCommand(row, QStringLiteral("Pinpoint"), 724,
                              BaichuanControl::coordinatePointXml(x, y, speed), lens);
    } else {
        const QString stream = mainStream ? QStringLiteral("mainStream") : QStringLiteral("subStream");
        runBaichuanPtzCommand(row, QStringLiteral("Pinpoint"), 445,
                              BaichuanControl::ptz3DLocationXml(x, y, 0, 0, speed, stream), lens);
    }
}

void DeviceManager::runBaichuanPtzCommand(int row, const QString &label, quint32 cmdId,
                                          const QByteArray &body, int lens)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const int ch = m_entries.at(row).channel;
    if (!ptzLinkFor(row)) {
        emit ptzCommandDone(row, label, false, tr("device not ready"));
        return;
    }
    runPtzJob(row, [this, ref = rowRef(row), ch, label, cmdId, body, lens](NativePtzLink *link) {
        QString error;
        bool ok = false;
        if (!link) {
            error = tr("device not ready");
        } else {
            const NativePtzLink::Reply r = link->call(cmdId, ch, body, lens);
            ok = r.ok();
            if (!ok)
                error = r.sent ? tr("device refused (status %1)").arg(r.status)
                               : tr("couldn't reach the device's native port");
        }
        if (!ok)
            qCWarning(lcProto) << "PTZ" << label << "failed:" << error;
        postToRow(ref, [this, label, ok, error](int row) { emit ptzCommandDone(row, label, ok, error); });
    });
}

QString DeviceManager::ptzPresetImagePath(int row, int presetId) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const QString dir = Paths::dataDir() + QStringLiteral("/ptz-presets");
    QDir().mkpath(dir);
    const Entry &e = m_entries.at(row);
    return dir + QStringLiteral("/%1_%2_%3.jpg").arg(e.rec.id).arg(e.channel).arg(presetId);
}

void DeviceManager::ptzGuard(int row, const QString &cmdStr)
{
    if (row < 0 || row >= m_entries.size()
        || (cmdStr != QLatin1String("toPos") && cmdStr != QLatin1String("setPos")))
        return;
    const auto http = ptzHttpFor(row);
    const int ch = m_entries.at(row).channel;
    runPtzJob(row, [this, http, ref = rowRef(row), ch, cmdStr](NativePtzLink *link) {
        // The native command takes the whole home record: read it, send it
        // back with the command (reolink_aio does the same).
        bool enable = true;
        int timeout = 60;
        QString image;
        bcptz::FocusArea area;
        if (link) {
            const NativePtzLink::Reply r = link->call(bcptz::kCmdGuardRead, ch);
            const QVariantMap g = r.ok() ? bcptz::guardState(r.body).value(QStringLiteral("PtzGuard")).toMap()
                                         : QVariantMap();
            if (!g.isEmpty()) {
                enable = g.value(QStringLiteral("benable")).toInt() != 0;
                timeout = g.value(QStringLiteral("timeout")).toInt();
                image = g.value(QStringLiteral("imageName")).toString();
                area = bcptz::focusAreaFrom(g);
            }
        }
        const bool setPos = cmdStr == QLatin1String("setPos");
        QString error;
        const bool ok = ptzNativeThenHttp(
            link, bcptz::kCmdGuardSet, ch,
            bcptz::guardXml(ch, setPos ? QStringLiteral("setGrd") : QStringLiteral("toGrd"), enable,
                            timeout, setPos, image, area),
            http.get(), api::ptzGuardCommand(ch, cmdStr), &error);
        if (!ok)
            qCWarning(lcProto) << "PTZ home" << cmdStr << "failed:" << error;
        postToRow(ref, [this, ok, error](int row) {
            emit ptzCommandDone(row, QStringLiteral("SetPtzGuard"), ok, error);
        });
    });
}

void DeviceManager::ptzGuardOptions(int row, bool enable, int timeoutSecs)
{
    if (row < 0 || row >= m_entries.size())
        return;
    // Baichuan, not HTTP: an RLN8-410 answers HTTP SetPtzGuard with success
    // but keeps the old options. The device takes the whole home record, so
    // its picture name and focus area go back as read.
    const QString label = QStringLiteral("SetPtzGuard");
    if (!ptzLinkFor(row)) {
        emit ptzCommandDone(row, label, false, tr("device not ready"));
        return;
    }
    const int ch = m_entries.at(row).channel;
    runPtzJob(row, [this, ref = rowRef(row), label, ch, enable, timeoutSecs](NativePtzLink *link) {
        NativePtzLink::Reply w;
        if (link) {
            const NativePtzLink::Reply r = link->call(bcptz::kCmdGuardRead, ch);
            const QVariantMap g = r.ok() ? bcptz::guardState(r.body).value(QStringLiteral("PtzGuard")).toMap()
                                         : QVariantMap();
            w = link->call(bcptz::kCmdGuardSet, ch,
                           bcptz::guardXml(ch, QStringLiteral("setGrd"), enable, timeoutSecs, false,
                                           g.value(QStringLiteral("imageName")).toString(),
                                           bcptz::focusAreaFrom(g)));
        }
        const bool ok = w.ok();
        const QString error = !link    ? tr("device not ready")
                              : ok     ? QString()
                              : w.sent ? tr("device refused (status %1)").arg(w.status)
                                       : tr("couldn't reach the device's native port");
        if (!ok)
            qCWarning(lcProto) << "PTZ" << label << "failed:" << error;
        postToRow(ref, [this, label, ok, error](int row) { emit ptzCommandDone(row, label, ok, error); });
    });
}

void DeviceManager::snapshot(int row)
{
    auto client = clientFor(row);
    if (!client) {
        emit snapshotFailed(row, tr("device not ready"));
        return;
    }
    const int ch = m_entries.at(row).channel;
    const QString name = m_entries.at(row).chanName;
    m_pending.run([this, client, ch, ref = rowRef(row), name] {
        QString error;
        const QByteArray jpeg = client->fetchSnapshot(ch, &error);
        QString path;
        if (!jpeg.isEmpty()) {
            const QString safe =
                QString(name).replace(QRegularExpression(QStringLiteral("[^\\w-]")),
                                      QStringLiteral("_"));
            const QString stamp =
                QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss"));
            path = Paths::recordingsDir() + u'/' + safe + u'_' + stamp + QStringLiteral(".jpg");
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly) || f.write(jpeg) != jpeg.size()) {
                error = f.errorString();
                path.clear();
            }
        }
        postToRow(ref, [this, path, error](int row) {
            if (!path.isEmpty())
                emit snapshotSaved(row, path);
            else
                emit snapshotFailed(row, error.isEmpty() ? tr("snapshot failed") : error);
        });
    });
}

void DeviceManager::captureEventThumbnail(qint64 hostId, int channel, qint64 eventId)
{
    const int row = rowOfHostChannel(hostId, channel);
    auto client = clientFor(row);
    if (!client)
        return; // silent: an event without a thumbnail still shows its placeholder
    const int ch = channel;
    m_pending.run([this, client, ch, eventId] {
        QString error;
        const QByteArray jpeg = client->fetchSnapshot(ch, &error);
        if (jpeg.isEmpty())
            return;
        // Keep the camera's own full-resolution JPEG, byte for byte: it is the
        // event's picture (shown in Playback when no recording covers the event,
        // and savable from there), so no downscale or re-encode. Lists load it
        // at thumbnail size via Image.sourceSize; the inbox cap and age limit
        // bound the disk use (~1.5 MB per 4K snapshot).
        const QString path = Paths::thumbnailsDir() + QStringLiteral("/event_%1.jpg").arg(eventId);
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(jpeg) != jpeg.size())
            return;
        f.close();
        QMetaObject::invokeMethod(
            this, [this, eventId, path] { emit eventThumbnailReady(eventId, path); },
            Qt::QueuedConnection);
    });
}

QString DeviceManager::recordingDayKey(int row, const QDate &date, int lens, bool hd) const
{
    if (row < 0 || row >= m_entries.size())
        return QString();
    const Entry &e = m_entries.at(row);
    const bool secondLens = lens == 1 && e.caps.lensCount > 1;
    const QString stream = trackStreamActive(e, secondLens ? 1 : 0) ? QStringLiteral("featureTrack")
        : !secondLens                             ? QStringLiteral("main")
        : hd && e.caps.replayExternStream         ? QStringLiteral("extern")
                                                  : QStringLiteral("mobile");
    const bool sd = e.caps.replayIpc && e.playSdRecord && !secondLens;
    return date.toString(Qt::ISODate) + QLatin1Char('/') + QString::number(lens) + QLatin1Char('/')
        + stream + (sd ? QStringLiteral("/sd") : QStringLiteral("/disk"));
}

void DeviceManager::searchRecordingDay(int row, int year, int month, int day, int lens, bool hd)
{
    searchRecordings(row, year, month, day, lens, hd, false, true);
}

void DeviceManager::clearRecordingDayCache(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    m_entries[row].dayCache.clear();
    ++m_entries[row].dayCacheGen;
}

// The cached day becomes the one playback resolves files against.
QVariantMap DeviceManager::activateRecordingDay(int row, int year, int month, int day, int lens, bool hd)
{
    QVariantMap out;
    out[QStringLiteral("ok")] = false;
    const QDate date(year, month, day);
    if (row < 0 || row >= m_entries.size() || !date.isValid())
        return out;
    Entry &e = m_entries[row];
    const auto it = e.dayCache.constFind(recordingDayKey(row, date, lens, hd));
    if (it == e.dayCache.constEnd())
        return out;
    const Entry::DaySnapshot &snap = it.value();
    // Lens 2's playback opens by time alone; the first lens's state is what
    // a day search would have set.
    if (!(lens == 1 && (e.caps.lensCount > 1 || onOwnChannel(e.caps, lens)))) {
        if (snap.haveOffset)
            e.playbackOffsetSecs = snap.playbackOffsetSecs;
        e.recordingFiles = snap.files;
        e.sdFiles = snap.sdFiles;
        if (snap.baichuan)
            e.baichuanPlayback = true;
    }
    out[QStringLiteral("ok")] = true;
    out[QStringLiteral("segments")] = snap.segments;
    return out;
}

void DeviceManager::searchRecordings(int row, int year, int month, int day, int lens, bool hd, bool grid,
                                     bool background)
{
    // The grid's searches go over Baichuan like the single view's.
    Q_UNUSED(grid);
    const QDate date(year, month, day);
    if (background) {
        startRecordingSearch(row, year, month, day, lens, hd, true, QString(), 0);
        return;
    }
    if (row < 0 || row >= m_entries.size() || !date.isValid()) {
        if (lens == 1)
            emit lensRecordingsFailed(row, 1, tr("device not ready"), year, month, day);
        else
            emit recordingsFailed(row, tr("device not ready"), year, month, day);
        return;
    }
    // One search per camera lens in flight; the newest click waits for it and
    // the older result is dropped (PlaybackSearchGate).
    const Entry &e = m_entries.at(row);
    const QString slot = QString::number(e.rec.id) + QLatin1Char(':') + QString::number(e.channel)
        + QLatin1Char('/') + QString::number(lens == 1 ? 1 : 0);
    const QString ident = recordingDayKey(row, date, lens, hd);
    m_searchGate.request(slot, ident, [this, ref = rowRef(row), year, month, day, lens, hd, slot](quint64 token) {
        const int r = rowOfExact(ref);
        if (r < 0) {
            finishDaySearch(slot, token);   // the camera is gone: nothing to report
            return;
        }
        startRecordingSearch(r, year, month, day, lens, hd, false, slot, token);
    });
}

bool DeviceManager::finishDaySearch(const QString &slot, quint64 token)
{
    return token == 0 || m_searchGate.finish(slot, token);
}

void DeviceManager::startRecordingSearch(int row, int year, int month, int day, int lens, bool hd,
                                         bool background, const QString &slot, quint64 token)
{
    const QDate date(year, month, day);
    if (background && (row < 0 || row >= m_entries.size() || !date.isValid() || !m_entries.at(row).primed)) {
        emit recordingDayFailed(row, lens, year, month, day, tr("device not ready"));
        return;
    }
    if (row < 0 || row >= m_entries.size() || !date.isValid()) {
        if (!finishDaySearch(slot, token))
            return;
        if (lens == 1)
            emit lensRecordingsFailed(row, 1, tr("device not ready"), year, month, day);
        else
            emit recordingsFailed(row, tr("device not ready"), year, month, day);
        return;
    }
    const Entry &entry = m_entries.at(row);
    // A dual-lens camera's second lens has its own recordings, listed per
    // stream type (probed 12-12 on NVR ch 6: mobileStream and externStream
    // files differ from main/sub). There is no HTTP search for those streams,
    // so it goes over Baichuan whatever the host's transport, like lens 2's
    // playback.
    // On a channel of its own it is that channel's plain search.
    const bool ownChannel = onOwnChannel(entry.caps, lens);
    const bool secondLens = lens == 1 && (entry.caps.lensCount > 1 || ownChannel);
    if (lens == 1 && !secondLens) {
        if (background) {
            emit recordingDayFailed(row, lens, year, month, day, tr("this camera has one lens"));
        } else if (finishDaySearch(slot, token)) {
            emit lensRecordingsFailed(row, 1, tr("this camera has one lens"), year, month, day);
        }
        return;
    }
    const QString dayKey = recordingDayKey(row, date, lens, hd);
    const quint64 dayGen = entry.dayCacheGen;
    // Auto Framing (playbackTrackStream): the lens's group searches its
    // tracking stream.
    const bool track = trackStreamActive(entry, secondLens ? 1 : 0);
    const QByteArray streamName = track ? QByteArrayLiteral("featureTrack")
        : !secondLens || ownChannel ? QByteArrayLiteral("mainStream")
        : hd && entry.caps.replayExternStream ? QByteArrayLiteral("externStream")
                                              : QByteArrayLiteral("mobileStream");
    const bool sd = entry.caps.replayIpc && entry.playSdRecord && !secondLens;
    const bool zipSearch = (entry.caps.evtFileFaster & (sd ? 2 : 1)) != 0;
    // Searching and playing go over Baichuan only. So does this client for
    // every device it holds a password for, whatever port it was added on;
    // the web interface's search is the fallback when Baichuan can't connect.
    const bool httpHost = entry.rec.transport != QLatin1String("baichuan");
    // The grid too: an RLN8-410 serves four Baichuan playback sessions at once
    // (12-20) and refuses /flv over HTTPS, so its panes play over Baichuan.
    if (secondLens || sd || track || !httpHost || background || entry.primed) {
        if (!entry.primed) {
            if (!finishDaySearch(slot, token))
                return;
            if (secondLens)
                emit lensRecordingsFailed(row, 1, tr("device not ready"), year, month, day);
            else
                emit recordingsFailed(row, tr("device not ready"), year, month, day);
            return;
        }
        BaichuanControl::Params params{entry.rec.addr, 9000, entry.rec.username,
                                       entry.password};
        const int ch = ownChannel ? entry.caps.lens2Channel : entry.channel;
        const QString cameraName = entry.chanName.isEmpty() ? entry.rec.name : entry.chanName;
        // The channel's camera UID (base of "<uid>_<n>"); sent only to a Home
        // Hub, see below.
        const QByteArray channelUid = entry.uid.section(QLatin1Char('_'), 0, 0).toUtf8();
        const QDateTime dayStart(date, QTime(0, 0, 0));
        // The day as the search body's <startTime>/<endTime> lines.
        auto stamp = [&](const char *tag, int h, int mi, int sec) {
            return QByteArray("<") + tag + ">\n<year>" + QByteArray::number(year) + "</year>\n<month>"
                + QByteArray::number(month) + "</month>\n<day>" + QByteArray::number(day) + "</day>\n<hour>"
                + QByteArray::number(h) + "</hour>\n<minute>" + QByteArray::number(mi) + "</minute>\n<second>"
                + QByteArray::number(sec) + "</second>\n</" + tag + ">\n";
        };
        const QByteArray time = stamp("startTime", 0, 0, 0) + stamp("endTime", 23, 59, 59);
        // The search goes on the host's shared control session (one login for
        // the page), whose search sessions are queued on the device's one
        // connection. The faster search (808) streams its pages
        // (transactStream) and keeps a session of its own.
        const std::shared_ptr<BcHostSession> session = zipSearch ? nullptr : controlSessionFor(row);
        const qint64 hostId = entry.rec.id;
        auto job =
            [this, ref = rowRef(row), ch, date, year, month, day, dayStart, cameraName, channelUid, params,
             time, secondLens, streamName, sd, zipSearch, track, httpHost, background, lens, hd, dayKey, dayGen,
             slot, token, session] {
                // Main 0, sub 1, mobile 2, extern 4, featureTrack 6.
                const int streamType = streamName == "featureTrack" ? 6
                    : streamName == "externStream" ? 4
                    : streamName == "mobileStream"                  ? 2
                                                                    : 0;
                QVariantList segments;
                QVariantList days;
                QVector<std::pair<qint64, qint64>> files;
                QList<std::tuple<QString, qint64, qint64>> sdFiles;
                // The host's own disk: none.
                const int searchChannel = sd ? ch : -1;
                QString error;
                qint64 playbackOffset = 0;
                // The shared session if it can be had (runSharedRead holds
                // its slot for this job); a session of its own when the
                // shared one couldn't be used before anything went out
                // (no login sent), and for the faster search.
                std::unique_ptr<BcLease> lease;
                std::unique_ptr<BaichuanControl> own;
                BcRpc *rpc = nullptr;
                QString deviceType;
                const auto openOwn = [&] {
                    own = std::make_unique<BaichuanControl>(params);
                    rpc = own.get();
                    const bool ok = own->open();
                    deviceType = own->deviceType();
                    return ok;
                };
                bool opened = false;
                if (session) {
                    lease = std::make_unique<BcLease>(session);
                    rpc = lease.get();
                    opened = lease->open();
                    deviceType = lease->deviceType();
                    if (!opened && lease->unusedFailure())
                        opened = openOwn();
                } else {
                    opened = openOwn();
                }
                quint16 status = 0;
                bool connectFailed = false;
                if (!opened) {
                    connectFailed = true;
                    error = tr("couldn't connect to the Baichuan device");
                } else {
                    // <uid> goes only to a Home Hub (its camera's UID); an
                    // NVR or a standalone camera gets none.
                    const QByteArray uid =
                        bcfeatures::deviceTypeCode(deviceType) == 13 ? channelUid : QByteArray();
                    const QByteArray openRequest = bcrecording::recordSearchXml(ch, uid, streamName, time);
                    // The faster search (wire 808): one request, the pages as
                    // the device's (LZ4) reports. Falls back to 14/15 when it
                    // yields nothing usable.
                    bcrecording::SearchResult parsed;
                    bool zipDone = false;
                    if (zipSearch && own) {
                        bcrecording::SearchResult zipResult;
                        zipResult.ok = true;
                        bool gotPage = false;
                        QString zipError;
                        own->transactStream(
                            808, searchChannel, openRequest,
                            [&](const BaichuanControl::StreamReply &r) {
                                status = r.status;
                                if (r.status != 200)
                                    return false;
                                QByteArray xml = r.xml;
                                if (!r.binary.isEmpty()) {
                                    const bcrecording::ZipPayload z = bcrecording::decodeZipPayload(r.ext, r.binary);
                                    if (!z.ok) {
                                        zipError = z.error;
                                        return false;
                                    }
                                    xml = z.xml;
                                }
                                if (xml.isEmpty())
                                    return true;   // the request's acceptance
                                const bcrecording::SearchResult page = bcrecording::parseSearch(xml);
                                if (page.ok) {
                                    gotPage = true;
                                    zipResult.segments.append(page.segments);
                                }
                                return !bcrecording::recordPageFinished(xml) && page.ok;
                            },
                            60000); // The session's 60 s
                        qCInfo(lcProto) << params.host << "Baichuan zip recording search (808): status" << status
                                        << "pages" << gotPage << "segments" << zipResult.segments.size()
                                        << zipError;
                        if (gotPage) {
                            parsed = zipResult;
                            zipDone = true;
                        }
                    }
                    if (!zipDone) {
                        // 14, its pages (15) and the close (16) of every
                        // handle it opened, on every path (BcSearch.h).
                        const RecordSearchRun run =
                            runRecordSearch(*rpc, searchChannel, ch, uid, openRequest, params.host);
                        status = run.status;
                        parsed = run.parsed;
                        if (!run.handle && !parsed.ok)
                            error = parsed.error.isEmpty()
                                ? tr("camera returned no recording search handle (status %1)").arg(status)
                                : parsed.error;
                    }
                    if (own)
                        own->close();
                    if (!parsed.ok)
                        error = parsed.error.isEmpty() ? tr("recording search failed") : parsed.error;
                    else {
                        qCInfo(lcProto) << params.host << "Baichuan recording search: channel"
                                        << ch << "status" << status << "segments"
                                        << parsed.segments.size() << "zip" << zipDone
                                        << "offset" << playbackOffset;
                        bool haveOffset = false;
                        for (const bcrecording::Segment &segment : parsed.segments) {
                            qCDebug(lcProto) << params.host << "Segment:" << segment.start.toString() << "to" << segment.end.toString() << "pbStart" << segment.playbackStart.toString() << "name" << segment.name;
                            if (!haveOffset && segment.playbackStart.isValid()) {
                                playbackOffset = segment.start.secsTo(segment.playbackStart);
                                haveOffset = true;
                            }
                            const qint64 startEpoch = bcrecording::wallClockToEpoch(segment.start);
                            const qint64 endEpoch = bcrecording::wallClockToEpoch(segment.end);
                            const qint64 localStart = dayStart.toSecsSinceEpoch();
                            const qint64 clippedStart = qMax(startEpoch, localStart);
                            const qint64 clippedEnd = qMin(endEpoch, localStart + 86400);
                            if (clippedEnd <= clippedStart)
                                continue;
                            QVariantMap item;
                            item[QStringLiteral("start")] = static_cast<double>(clippedStart - localStart);
                            item[QStringLiteral("end")] = static_cast<double>(clippedEnd - localStart);
                            item[QStringLiteral("type")] = segment.type.isEmpty() ? QStringLiteral("timer") : segment.type;
                            item[QStringLiteral("name")] = segment.name.isEmpty() ? cameraName : segment.name;
                            item[QStringLiteral("startEpoch")] = static_cast<double>(clippedStart);
                            item[QStringLiteral("encrypted")] = segment.encrypted;
                            item[QStringLiteral("animalTypes")] = segment.animalTypes;
                            // What a delete sends.
                            item[QStringLiteral("fileStart")] = segment.start.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
                            item[QStringLiteral("fileEnd")] = segment.end.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
                            item[QStringLiteral("streamType")] = streamType;
                            segments.append(item);
                            files.append({startEpoch, endEpoch});
                            if (sd && !segment.name.isEmpty())
                                sdFiles.append({segment.name, startEpoch, endEpoch});
                        }
                        if (!segments.isEmpty())
                            days.append(date.day());
                    }
                }
                postToRowAlways(ref, [this, segments, days, date, year, month, day, error, playbackOffset,
                                      files, secondLens, sdFiles, connectFailed,
                                      plain = !secondLens && !sd && !track, httpHost, background, lens, hd,
                                      dayKey, dayGen, slot, token](int row) {
                    if (row < 0) {
                        // The camera is gone; free its search slot.
                        finishDaySearch(slot, token);
                        return;
                    }
                    const bool current = row < m_entries.size() && m_entries.at(row).dayCacheGen == dayGen;
                    // A host whose Baichuan search already worked only ran
                    // out of sessions for a moment (an NVR serving a
                    // grid's searches at once): try again rather than
                    // move it to the web interface's search and /flv.
                    // A newer click waiting behind it wins instead.
                    if (connectFailed && plain && httpHost && current
                        && m_entries.at(row).baichuanPlayback
                        && (background || !m_searchGate.hasWaiting(slot))) {
                        int &tries = m_searchRetries[dayKey];
                        if (tries < 3) {
                            ++tries;
                            QTimer::singleShot(1500 * tries, this,
                                               [this, ref = rowRef(row), year, month, day, lens, hd, background,
                                                dayKey, slot, token] {
                                // The retry keeps its token: a click made
                                // meanwhile waits for it, then replaces it.
                                const int r = rowOfExact(ref);
                                if (!background && (r < 0 || m_searchGate.hasWaiting(slot))) {
                                    m_searchRetries.remove(dayKey);
                                    finishDaySearch(slot, token);
                                    return;
                                }
                                startRecordingSearch(r, year, month, day, lens, hd, background, slot, token);
                            });
                            return;
                        }
                    }
                    m_searchRetries.remove(dayKey);
                    // A web-interface host whose Baichuan port didn't
                    // answer: its own search, for a background day too.
                    if (background) {
                        if (connectFailed && plain && httpHost) {
                            searchRecordingsHttp(row, date, true);
                            return;
                        }
                        if (!current)
                            return;   // the timeline window was reset meanwhile
                        if (!error.isEmpty()) {
                            emit recordingDayFailed(row, lens, year, month, day, error);
                            return;
                        }
                        Entry::DaySnapshot snap;
                        snap.segments = segments;
                        snap.files = files;
                        snap.sdFiles = sdFiles;
                        snap.playbackOffsetSecs = playbackOffset;
                        snap.haveOffset = true;
                        snap.baichuan = plain;
                        m_entries[row].dayCache.insert(dayKey, snap);
                        emit recordingDayFound(row, lens, year, month, day, segments);
                        return;
                    }
                    // A web-interface host whose Baichuan port didn't
                    // answer: its own search (and FLV playback) instead,
                    // under the same token.
                    if (connectFailed && plain && httpHost) {
                        if (m_searchGate.hasWaiting(slot)) {
                            finishDaySearch(slot, token);   // superseded: the newer day runs
                            return;
                        }
                        m_entries[row].baichuanPlayback = false;
                        searchRecordingsHttp(row, date, false, slot, token);
                        return;
                    }
                    if (current && error.isEmpty()) {
                        Entry::DaySnapshot snap;
                        snap.segments = segments;
                        snap.files = files;
                        snap.sdFiles = sdFiles;
                        snap.playbackOffsetSecs = playbackOffset;
                        snap.haveOffset = !secondLens;
                        snap.baichuan = plain;
                        m_entries[row].dayCache.insert(dayKey, snap);
                    }
                    // A day no longer wanted: kept in the day cache above,
                    // but the shown day's files, offset and timeline stay.
                    if (!finishDaySearch(slot, token))
                        return;
                    if (secondLens) {
                        if (error.isEmpty())
                            emit lensRecordingsFound(row, 1, segments, year, month, day);
                        else
                            emit lensRecordingsFailed(row, 1, error, year, month, day);
                        return;
                    }
                    m_entries[row].playbackOffsetSecs = playbackOffset;
                    m_entries[row].recordingFiles = files;
                    m_entries[row].sdFiles = sdFiles;
                    if (plain && error.isEmpty())
                        m_entries[row].baichuanPlayback = true;
                    // The month's days come from wire 142
                    // (searchRecordingDays); a day search's single day
                    // would replace them.
                    if (error.isEmpty()) {
                        emit recordingsFound(row, segments, year, month, day);
                    } else {
                        emit recordingsFailed(row, error, year, month, day);
                    }
                });
            };
        if (session)
            runSharedRead(hostId, session, std::move(job));
        else
            m_pending.run(std::move(job));
        return;
    }
    searchRecordingsHttp(row, date, background, slot, token);
}

// The web interface's day search (sub stream, main-only time added), the
// fallback for hosts added on an HTTP(S) port whose Baichuan port is closed.
void DeviceManager::searchRecordingsHttp(int row, const QDate &date, bool background, const QString &slot,
                                         quint64 token)
{
    const int year = date.year(), month = date.month(), day = date.day();
    if (row < 0 || row >= m_entries.size()) {
        if (!background)
            finishDaySearch(slot, token);
        return;
    }
    auto client = clientFor(row);
    if (!client) {
        if (background)
            emit recordingDayFailed(row, 0, year, month, day, tr("device not ready"));
        else if (finishDaySearch(slot, token))
            emit recordingsFailed(row, tr("device not ready"), year, month, day);
        return;
    }
    const int ch = m_entries.at(row).channel;
    const QString dayKey = recordingDayKey(row, date, 0, false);
    const quint64 dayGen = m_entries.at(row).dayCacheGen;
    const QDateTime start(date, QTime(0, 0, 0));
    const QDateTime end(date, QTime(23, 59, 59));
    m_pending.run([this, client, ch, ref = rowRef(row), start, end, date, year, month, day, background, dayKey, dayGen,
                   slot, token] {
        // Both streams in one request. The timeline and the SD (FLV) file
        // boundaries come from the sub stream, but a camera can stop recording
        // its sub stream while the main keeps going: seen on the X16 (NVR ch 6)
        // 2026-12-07, whose sub files ended at 15:23:57 while main files ran
        // on to the present. The main list fills those gaps on the timeline,
        // and the page plays them in HD (playbackUrl has no SD file there).
        // Two requests: the RLN8-410 fails a second Search in the same batch
        // (-17 "rcv failed").
        const api::BatchResult batch =
            client->call(Json::array({api::searchBody(ch, start, end, QStringLiteral("sub"))}));
        QVariantList segments;
        QVariantList days;
        QString error;
        qint64 playbackOffsetSecs = 0;
        bool haveOffset = false;
        QVector<std::pair<qint64, qint64>> files; // (start,end) wall-clock epochs
        if (batch.transportOk && !batch.results.isEmpty() && batch.results.first().ok) {
            const api::SearchResult sr = api::parseSearch(batch.results.first().value);
            for (const api::RecordingFile &f : sr.files) {
                if (!f.start.isValid())
                    continue;
                const qint64 dayStart = date.startOfDay().secsTo(f.start);
                const qint64 dayEnd = date.startOfDay().secsTo(f.end);
                const qint64 s = qBound(qint64(0), dayStart, qint64(86400));
                const qint64 e = qBound(s, dayEnd, qint64(86400));
                QVariantMap seg;
                seg["start"] = static_cast<double>(s);
                seg["end"] = static_cast<double>(e);
                seg["type"] = QStringLiteral("timer");
                seg["startEpoch"] = static_cast<double>(f.start.toSecsSinceEpoch());
                seg["fileStart"] = f.start.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
                seg["fileEnd"] = f.end.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
                seg["streamType"] = 1; // The sub-stream search
                segments.append(seg);
                files.append({f.start.toSecsSinceEpoch(),
                              f.end.isValid() ? f.end.toSecsSinceEpoch()
                                              : f.start.toSecsSinceEpoch() + 3600});
                // Learn the NVR's playback-clock offset from the first valid file:
                // the FLV endpoint seeks by PlaybackTime, not wall-clock StartTime.
                if (!haveOffset && f.playbackTime.isValid()) {
                    playbackOffsetSecs = f.start.secsTo(f.playbackTime);
                    haveOffset = true;
                }
            }
            for (int d : sr.recordingDays)
                days.append(d);
            const int subSegments = segments.size();
            // Main-stream time with no sub file over it, as extra segments.
            const api::BatchResult mainBatch = client->call(
                Json::array({api::searchBody(ch, start, end, QStringLiteral("main"))}));
            if (mainBatch.transportOk && !mainBatch.results.isEmpty()
                && mainBatch.results.first().ok) {
                const api::SearchResult mr = api::parseSearch(mainBatch.results.first().value);
                const qint64 day0 = date.startOfDay().toSecsSinceEpoch();
                QVector<std::pair<qint64, qint64>> sub = files;
                std::sort(sub.begin(), sub.end());
                for (const api::RecordingFile &f : mr.files) {
                    if (!f.start.isValid() || !f.end.isValid())
                        continue;
                    qint64 from = qMax(f.start.toSecsSinceEpoch(), day0);
                    const qint64 to = qMin(f.end.toSecsSinceEpoch(), day0 + 86400);
                    const auto addPiece = [&](qint64 a, qint64 b) {
                        if (b - a < 2) // sub files' own boundaries jitter by a second or two
                            return;
                        QVariantMap seg;
                        seg["start"] = static_cast<double>(a - day0);
                        seg["end"] = static_cast<double>(b - day0);
                        seg["type"] = QStringLiteral("timer");
                        seg["startEpoch"] = static_cast<double>(a);
                        seg["fileStart"] = f.start.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
                        seg["fileEnd"] = f.end.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
                        seg["streamType"] = 0; // a main-stream file
                        segments.append(seg);
                    };
                    for (const auto &sf : sub) {
                        if (sf.second <= from || sf.first >= to)
                            continue;
                        addPiece(from, qMin(sf.first, to));
                        from = qMax(from, sf.second);
                        if (from >= to)
                            break;
                    }
                    if (from < to)
                        addPiece(from, to);
                }
                for (int d : mr.recordingDays)
                    if (!days.contains(d))
                        days.append(d);
                qCDebug(lcProto) << "recording search ch" << ch << "sub files" << subSegments
                                 << "main files" << mr.files.size() << "main-only pieces"
                                 << segments.size() - subSegments;
            }
        } else {
            error = batch.error.isEmpty() ? tr("search failed") : batch.error;
        }
        postToRowAlways(ref, [this, segments, days, year, month, day, error, playbackOffsetSecs, haveOffset,
                              files, background, dayKey, dayGen, slot, token](int row) {
            if (row < 0) {
                if (!background)
                    finishDaySearch(slot, token);   // the camera is gone
                return;
            }
            const bool current = row < m_entries.size() && m_entries.at(row).dayCacheGen == dayGen;
            if (current && error.isEmpty()) {
                Entry::DaySnapshot snap;
                snap.segments = segments;
                snap.files = files;
                snap.playbackOffsetSecs = playbackOffsetSecs;
                snap.haveOffset = haveOffset;
                m_entries[row].dayCache.insert(dayKey, snap);
            }
            if (background) {
                if (!current)
                    return;
                if (error.isEmpty())
                    emit recordingDayFound(row, 0, year, month, day, segments);
                else
                    emit recordingDayFailed(row, 0, year, month, day, error);
                return;
            }
            // A day no longer wanted leaves the shown day's state alone.
            if (!finishDaySearch(slot, token))
                return;
            // Store the offset + file boundaries BEFORE emitting recordingsFound
            // so a QML handler that immediately calls playbackUrl() sees them.
            if (haveOffset)
                m_entries[row].playbackOffsetSecs = playbackOffsetSecs;
            m_entries[row].recordingFiles = files;
            if (error.isEmpty()) {
                emit recordingsFound(row, segments, year, month, day);
                emit recordingDaysFound(row, year, month, days);
            } else {
                emit recordingsFailed(row, error, year, month, day);
            }
        });
    });
}

void DeviceManager::searchRecordingDays(int row, int year, int month)
{
    const QDate first(year, month, 1);
    if (row < 0 || row >= m_entries.size() || !first.isValid())
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream"))
        return;
    if (!e.primed) {
        searchRecordingDaysHttp(row, year, month);
        return;
    }
    BaichuanControl::Params params{e.rec.addr, 9000, e.rec.username, e.password};
    const int ch = e.channel;
    const QByteArray uid = e.uid.section(QLatin1Char('_'), 0, 0).toUtf8();
    const bool sd = e.caps.replayIpc && e.playSdRecord;
    const bool httpHost = e.rec.transport != QLatin1String("baichuan");
    // On the host's shared control session (runSharedRead holds its slot for
    // the job); its own session only if the shared one couldn't be used
    // before anything went out. Sent when the page asks: on entry, retry,
    // storage switch and for each calendar month shown, never for a day
    // picked; the page keeps the months it has (PlaybackPage refresh()).
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    if (!session)
        return;
    runSharedRead(e.rec.id, session, [this, ref = rowRef(row), year, month, params, ch, uid, sd, httpHost, session] {
        QVariantList days;
        bool ok = false;
        BcLease lease(session);
        std::unique_ptr<BaichuanControl> own;
        BcRpc *bc = &lease;
        bool opened = lease.open();
        QString deviceType = lease.deviceType();
        if (!opened && lease.unusedFailure()) {
            own = std::make_unique<BaichuanControl>(params);
            bc = own.get();
            opened = own->open();
            deviceType = own->deviceType();
        }
        if (opened) {
            quint16 status = 0;
            // A Home Hub's camera only.
            const QByteArray reqUid = bcfeatures::deviceTypeCode(deviceType) == 13 ? uid : QByteArray();
            const QByteArray reply = bc->transact(142, sd ? ch : -1,
                                                  bcrecording::recordDaysXml(ch, reqUid, year, month), &status);
            if (own)
                own->close();
            const QList<int> list = bcrecording::parseRecordDays(reply, ch, &ok);
            ok = ok && status == 200;
            for (int d : list)
                days.append(d);
            qCInfo(lcProto) << params.host << "record days (142) ch" << ch << "status" << status
                            << "days" << list;
        }
        postToRow(ref, [this, year, month, days, ok, sd, httpHost](int row) {
            if (ok)
                emit recordingDaysFound(row, year, month, days);
            else if (httpHost && !sd)
                searchRecordingDaysHttp(row, year, month);
        });
    });
}

void DeviceManager::searchRecordingDaysHttp(int row, int year, int month)
{
    const QDate first(year, month, 1);
    if (row < 0 || row >= m_entries.size() || m_entries.at(row).rec.transport == QLatin1String("baichuan"))
        return;
    // The web interface's month search reads the host's own disk; the SD
    // card's days come from its day searches.
    if (m_entries.at(row).caps.replayIpc && m_entries.at(row).playSdRecord)
        return;
    auto client = clientFor(row);
    if (!client)
        return;
    const int ch = m_entries.at(row).channel;
    const QDateTime start(first, QTime(0, 0, 0));
    const QDateTime end(first.addDays(first.daysInMonth() - 1), QTime(23, 59, 59));
    m_pending.run([this, client, ch, ref = rowRef(row), start, end, year, month] {
        const api::BatchResult batch = client->call(
            Json::array({api::searchBody(ch, start, end, QStringLiteral("sub"), true)}));
        if (!batch.transportOk || batch.results.isEmpty() || !batch.results.first().ok)
            return; // the calendar keeps what it had; a day search still fills it
        QVariantList days;
        for (int d : api::parseSearch(batch.results.first().value).recordingDays)
            days.append(d);
        postToRow(ref, [this, year, month, days](int row) {
            emit recordingDaysFound(row, year, month, days);
        });
    });
}

bool DeviceManager::playbackOverBaichuan(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return false;
    const Entry &e = m_entries.at(row);
    return e.rec.transport == QLatin1String("baichuan") || e.baichuanPlayback;
}

void DeviceManager::setPlaybackSdCard(int row, bool sdCard)
{
    if (row < 0 || row >= m_entries.size())
        return;
    Entry &e = m_entries[row];
    // Only where replayIpc allows.
    e.playSdRecord = sdCard && e.caps.replayIpc;
    e.sdFiles.clear();
}

namespace {
QString trackStreamKey(qint64 hostId, int channel)
{
    return QStringLiteral("playbackFeatureTrack/%1:%2").arg(hostId).arg(channel);
}
} // namespace

bool DeviceManager::trackStreamActive(const Entry &e, int lens)
{
    return (e.caps.replayFeatureTrack >> lens) & 1
        && QSettings().value(trackStreamKey(e.rec.id, e.channel), false).toBool();
}

void DeviceManager::setPlaybackFeatureTrack(int row, bool on)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    QSettings().setValue(trackStreamKey(e.rec.id, e.channel), on);
}

bool DeviceManager::playbackFeatureTrack(int row) const
{
    return row >= 0 && row < m_entries.size()
        && QSettings().value(trackStreamKey(m_entries.at(row).rec.id, m_entries.at(row).channel), false)
               .toBool();
}

// The fish mode picker's choice (phone-local, default 0 / 0), saved per
// channel.
void DeviceManager::setFishEyeLocalTypes(int row, int installType, int expandType)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    QSettings st;
    const QString k = QStringLiteral("fishEyeLocal/%1:%2/").arg(e.rec.id).arg(e.channel);
    st.setValue(k + QStringLiteral("install"), installType);
    st.setValue(k + QStringLiteral("expand"), expandType);
}

QVariantMap DeviceManager::fishEyeLocalTypes(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    QSettings st;
    const QString k = QStringLiteral("fishEyeLocal/%1:%2/").arg(e.rec.id).arg(e.channel);
    return {{QStringLiteral("install"), st.value(k + QStringLiteral("install"), 0).toInt()},
            {QStringLiteral("expand"), st.value(k + QStringLiteral("expand"), 0).toInt()}};
}

bool DeviceManager::playbackTrackStream(int row, int lens) const
{
    return row >= 0 && row < m_entries.size() && (lens == 0 || lens == 1)
        && trackStreamActive(m_entries.at(row), lens);
}

bool DeviceManager::playbackSdCard(int row) const
{
    return row >= 0 && row < m_entries.size() && m_entries.at(row).caps.replayIpc
        && m_entries.at(row).playSdRecord;
}

void DeviceManager::searchAlarmEvents(int row, int year, int month, int day, int lens, bool hd)
{
    const QDate date(year, month, day);
    if (row < 0 || row >= m_entries.size() || !date.isValid())
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit alarmEventsFailed(row, year, month, day, tr("device not ready"));
        return;
    }
    BaichuanControl::Params params{e.rec.addr, 9000, e.rec.username, e.password};
    const bool ownChannel = onOwnChannel(e.caps, lens);
    const int ch = ownChannel ? e.caps.lens2Channel : e.channel;
    // The channel's camera UID ("<uid>_<n>" on dual-lens cameras: the
    // search wants the base); only a Home Hub gets it.
    const QByteArray knownUid = e.uid.section(QLatin1Char('_'), 0, 0).toUtf8();
    const int destination = e.caps.replayIpc && e.playSdRecord ? ch : -1;
    const bool zipSearch = (e.caps.evtFileFaster & (destination >= 0 ? 2 : 1)) != 0;
    // The second lens (SUB group) searches with its selected stream, as its
    // playback plays it.
    const bool secondLens = lens == 1 && (e.caps.lensCount > 1 || ownChannel);
    const int streamType = !secondLens || ownChannel ? 0
        : trackStreamActive(e, 1) ? 6
        : (hd && e.caps.replayExternStream) ? 4 : 2;
    // On the host's shared control session, like the record search; the
    // faster search (809) streams its reports and keeps a session of its own.
    const std::shared_ptr<BcHostSession> session = zipSearch ? nullptr : controlSessionFor(row);
    const qint64 hostId = e.rec.id;
    auto job = [this, row, ref = rowRef(row), ch, date, year, month, day, params, knownUid, destination,
                zipSearch, secondLens, streamType, session] {
        QVariantList events;
        QString error;
        std::unique_ptr<BcLease> lease;
        std::unique_ptr<BaichuanControl> own;
        BcRpc *rpc = nullptr;
        QString deviceType;
        bool opened = false;
        const auto openOwn = [&] {
            own = std::make_unique<BaichuanControl>(params);
            rpc = own.get();
            const bool ok = own->open();
            deviceType = own->deviceType();
            return ok;
        };
        if (session) {
            lease = std::make_unique<BcLease>(session);
            rpc = lease.get();
            opened = lease->open();
            deviceType = lease->deviceType();
            if (!opened && lease->unusedFailure())
                opened = openOwn();
        } else {
            opened = openOwn();
        }
        if (!opened) {
            error = tr("couldn't open a Baichuan session");
        } else {
            BcRpc &bc = *rpc;
            // <uid> only for a Home Hub's camera.
            const QByteArray uid =
                bcfeatures::deviceTypeCode(deviceType) == 13 ? knownUid : QByteArray();
            quint16 status = 0;
            const QDateTime dayStart(date, QTime(0, 0));
            auto addClips = [&](const QList<bcrecording::AlarmClip> &clips) {
                for (const bcrecording::AlarmClip &c : clips) {
                    const qint64 a = qBound(qint64(0), dayStart.secsTo(c.start), qint64(86400));
                    const qint64 b = qBound(a, dayStart.secsTo(c.end), qint64(86400));
                    // fileStart/fileEnd/streamType/encrypted: the clip as a
                    // file (the timeline thumbnail's cover request); the
                    // alarm search is a main-stream one (streamType 0).
                    events.append(QVariantMap{{QStringLiteral("start"), double(a)},
                                              {QStringLiteral("end"), double(b)},
                                              {QStringLiteral("kinds"), c.kinds},
                                              {QStringLiteral("fileStart"), c.start.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"))},
                                              {QStringLiteral("fileEnd"), c.end.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"))},
                                              {QStringLiteral("streamType"), streamType},
                                              {QStringLiteral("fileName"), c.fileName},
                                              {QStringLiteral("encrypted"), c.encrypted}});
                }
            };
            // The faster search (wire 809): the 272 body once, then the clips
            // as the device's (LZ4) reports, up to 130 a report, the last
            // flagged finished. Falls back to 272/273 when it yields nothing
            // usable.
            bool zipDone = false;
            if (zipSearch && own) {
                QString zipError;
                bool gotPage = false;
                own->transactStream(
                    809, ch, bcrecording::alarmSearchOpenXml(ch, uid, date, destination, streamType),
                    [&](const BaichuanControl::StreamReply &r) {
                        status = r.status;
                        if (r.status != 200)
                            return false;
                        QByteArray xml = r.xml;
                        if (!r.binary.isEmpty()) {
                            const bcrecording::ZipPayload z = bcrecording::decodeZipPayload(r.ext, r.binary);
                            if (!z.ok) {
                                zipError = z.error;
                                return false;
                            }
                            xml = z.xml;
                        }
                        if (xml.isEmpty())
                            return true;   // the request's acceptance
                        const bcrecording::AlarmPage p = bcrecording::parseAlarmPage(xml);
                        if (!p.ok) {
                            zipError = p.error;
                            return false;
                        }
                        gotPage = true;
                        addClips(p.clips);
                        return !p.finished;
                    },
                    60000); // The session's 60 s
                qCInfo(lcProto) << params.host << "Baichuan zip event search (809): status" << status
                                << "clips" << events.size() << zipError;
                zipDone = gotPage;
            }
            std::unique_lock<std::mutex> turn; // until the 274 (closer, below)
            if (lease) {
                // One search at a time on a login.
                turn = std::unique_lock(lease->sharedSession()->alarmSearchMutex());
                // Nothing of a search is sent twice, nor on another login;
                // a 272 answered after its timeout is closed (274) by the
                // session.
                lease->setIdempotent(false);
                lease->setLoginBound(true);
                lease->setLateReply(lateSearchClose(274, ch, lease->subChannel(), [ch](const QByteArray &openXml) {
                    return bcrecording::alarmSearchHandle(openXml).isEmpty()
                        ? QByteArray()
                        : bcrecording::alarmSearchFetchXml(ch, openXml);
                }));
            }
            const QByteArray openReply = zipDone ? QByteArray()
                : bc.transact(272, ch, bcrecording::alarmSearchOpenXml(ch, uid, date, destination, streamType), &status);
            if (lease)
                lease->setLateReply({});
            const QByteArray handle = bcrecording::alarmSearchHandle(openReply);
            if (zipDone) {
                // done: events filled from the reports
            } else if (handle.isEmpty()) {
                error = tr("the device refused the event search (status %1)").arg(status);
            } else {
                const QByteArray fetch = bcrecording::alarmSearchFetchXml(ch, openReply);
                // Released (274, the fetch body) on every path below.
                BcSearchHandle closer(bc, 274, ch);
                closer.arm(fetch);
                // ~60 clips a page; 50 pages is far beyond any real day.
                for (int page = 0; page < 50; ++page) {
                    const bcrecording::AlarmPage p = bcrecording::parseAlarmPage(bc.transact(273, ch, fetch, &status));
                    if (!p.ok) {
                        // Keep what earlier pages gave; only an empty result is a failure.
                        if (events.isEmpty())
                            error = p.error;
                        else
                            qCWarning(lcProto) << "Event search page" << page << "unreadable:" << p.error;
                        break;
                    }
                    addClips(p.clips);
                    if (p.finished || p.clips.isEmpty())
                        break;
                }
                closer.close(); // release the device's search handle
            }
            if (own)
                own->close();
        }
        if (!error.isEmpty())
            qCWarning(lcProto) << "Event search failed for row" << row << date << ":" << error;
        postToRow(ref, [this, year, month, day, events, error, secondLens](int row) {
            if (secondLens && error.isEmpty())
                emit lensAlarmEventsFound(row, 1, year, month, day, events);
            else if (secondLens)
                emit lensAlarmEventsFailed(row, 1, year, month, day, error);
            else if (error.isEmpty())
                emit alarmEventsFound(row, year, month, day, events);
            else
                emit alarmEventsFailed(row, year, month, day, error);
        });
    };
    if (session)
        runSharedRead(hostId, session, std::move(job));
    else
        m_pending.run(std::move(job));
}

QSize DeviceManager::declaredSize(int row, bool mainStream) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    return mainStream ? e.mainSize : e.subSize;
}

QString DeviceManager::playbackUrl(int row, qint64 startEpoch, bool mainStream)
{
    if (row < 0 || row >= m_entries.size() || startEpoch <= 0)
        return {};
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed || streamAuthStateOfHost(e.rec.id))
        return {};
    // The FLV endpoint only accepts a start on a recording-file boundary and uses
    // `seek` for the offset into that file — a mid-file start time is rejected. Snap
    // to the sub file containing startEpoch.
    qint64 fileStart = -1;
    qint64 fileEnd = 0;
    for (const auto &f : e.recordingFiles) {
        if (startEpoch >= f.first && startEpoch <= f.second) {
            fileStart = f.first;
            fileEnd = f.second;
            break;
        }
    }
    if (fileStart < 0) {
        // A second or two between back-to-back files: start the next one.
        for (const auto &f : e.recordingFiles) {
            if (f.first > startEpoch && f.first - startEpoch <= 3
                && (fileStart < 0 || f.first < fileStart)) {
                fileStart = f.first;
                fileEnd = f.second;
            }
        }
        if (fileStart >= 0)
            startEpoch = fileStart;
    }
    // No sub file here: either no footage at all, or main-only footage (the
    // camera stopped recording its sub stream). Empty tells the page to play
    // the moment in HD rather than snapping back to an earlier SD file.
    if (fileStart < 0)
        return {};
    const int seekSecs = static_cast<int>(qBound<qint64>(0, startEpoch - fileStart,
                                                         qMax<qint64>(0, fileEnd - fileStart)));
    // `start` is the file's PlaybackTime (its wall-clock start + the device's UTC
    // offset), which the NVR requires as a boundary.
    const QDateTime start = QDateTime::fromSecsSinceEpoch(fileStart + e.playbackOffsetSecs);
    // Reuse the existing session token so the NVR doesn't reject a second
    // login for the playback stream. Falls back to user/password if no token
    // yet.
    const QString token = e.client ? e.client->token() : QString();
    return api::playbackFlvUrl(e.rec.addr, e.rec.port, e.rec.https, e.channel, mainStream, start,
                               e.rec.username, e.password, token, seekSecs);
}

void DeviceManager::requestHdClip(int row, qint64 startEpoch, int durationSecs)
{
    auto client = clientFor(row);
    if (!client || row < 0 || row >= m_entries.size() || startEpoch <= 0) {
        emit hdClipFailed(row, tr("device not ready"));
        return;
    }
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit hdClipFailed(row, tr("no recordings on this device"));
        return;
    }
    const int ch = e.channel;
    const QString host = e.rec.addr;
    const int port = e.rec.port;
    const bool https = e.rec.https;
    // NvrDownload takes wall-clock local times (like Search), not the FLV
    // playback clock — no offset applied here.
    const QDateTime start = QDateTime::fromSecsSinceEpoch(startEpoch);
    const QDateTime end = start.addSecs(qBound(2, durationSecs, 120));
    const QString startStamp = start.toString(QStringLiteral("yyyyMMddHHmmss"));

    m_pending.run([this, client, ch, ref = rowRef(row), host, port, https, start, end, startStamp, startEpoch] {
        QString error;
        QString localPath;
        const api::BatchResult b =
            client->call(Json::array({api::nvrDownloadBody(ch, start, end, QStringLiteral("main"))}));
        if (b.transportOk && !b.results.isEmpty() && b.results.first().ok) {
            const QVector<api::DownloadFile> files = api::parseNvrDownload(b.results.first().value);
            // Prefer the clip named for the requested start; otherwise the largest.
            api::DownloadFile pick;
            for (const api::DownloadFile &f : files)
                if (f.fileName.contains(startStamp)) {
                    pick = f;
                    break;
                }
            if (pick.fileName.isEmpty())
                for (const api::DownloadFile &f : files)
                    if (f.size > pick.size)
                        pick = f;

            if (pick.fileName.isEmpty()) {
                error = tr("no clip available for this moment");
            } else {
                const QString url =
                    api::downloadUrl(host, port, https, pick.fileName, client->token());
                const QString dir = Paths::dataDir() + QStringLiteral("/hdcache");
                QDir().mkpath(dir);
                // Keep only the current clip — these files are large.
                for (const QFileInfo &fi : QDir(dir).entryInfoList(QDir::Files))
                    QFile::remove(fi.absoluteFilePath());
                const QString path = dir + QStringLiteral("/clip_") + startStamp + QStringLiteral(".mp4");
                QString dlErr;
                if (client->downloadToFile(url, path, 120, &dlErr)) // slow NVR download
                    localPath = path;
                else
                    error = dlErr.isEmpty() ? tr("clip download failed") : dlErr;
            }
        } else {
            error = b.error.isEmpty() ? tr("clip request failed") : b.error;
        }
        postToRow(ref, [this, localPath, startEpoch, error](int row) {
            if (!localPath.isEmpty())
                emit hdClipReady(row, localPath, startEpoch);
            else
                emit hdClipFailed(row, error);
        });
    });
}

void DeviceManager::exportClip(int row, qint64 startEpoch, int durationSecs)
{
    // Over Baichuan rather than the web server's cmd=Download: Download saves a
    // single recording file (a longer clip came back cut at the file boundary)
    // and some firmware drops the HTTPS request.
    exportRange(row, startEpoch, startEpoch + qBound(2, durationSecs, 86400), true);
}

QString DeviceManager::defaultExportFolder() const
{
    return Paths::recordingsDir();
}

bool DeviceManager::exportRange(int row, qint64 startEpoch, qint64 endEpoch, bool mainStream,
                                const QString &folder, int recordedSecs)
{
    if (row < 0 || row >= m_entries.size() || startEpoch <= 0 || endEpoch <= startEpoch) {
        emit clipExportFailed(row, tr("nothing to export"));
        return true;
    }
    if (m_exportCancel)
        return false;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit clipExportFailed(row, tr("device not ready"));
        return true;
    }
    endEpoch = qMin(endEpoch, startEpoch + 86400);

    ClipExporter::Request req;
    req.params.host = e.rec.addr;
    req.params.port = 9000;
    req.params.username = e.rec.username;
    req.params.password = e.password;
    req.params.channel = e.channel;
    req.params.uid = e.uid;
    req.params.mainStream = mainStream;
    req.params.startEpoch = baichuanPlaybackEpoch(row, startEpoch);
    if (m_recordKeys.contains(e.rec.addr)) {
        req.params.decryptCode = m_recordKeys.value(e.rec.addr).first;
        req.params.decryptFileName = m_recordKeys.value(e.rec.addr).second;
    }
    req.startEpoch = startEpoch;
    req.endEpoch = endEpoch;
    req.declaredSize = mainStream ? e.mainSize : e.subSize;
    // The tracking stream while Auto Framing is on (playbackTrackStream).
    if (trackStreamActive(e, 0)) {
        req.params.streamType = 6;
        req.params.mainStream = true;
        req.declaredSize = QSize();
    }
    req.rotationOverride = e.rotationOverride;
    req.recordedSecs = recordedSecs;

    const QString safe = QString(e.chanName.isEmpty() ? e.rec.name : e.chanName)
                             .replace(QRegularExpression(QStringLiteral("[^\\w-]")),
                                      QStringLiteral("_"));
    const QDateTime start = QDateTime::fromSecsSinceEpoch(startEpoch);
    const QDateTime end = QDateTime::fromSecsSinceEpoch(endEpoch);
    QString dir = folder.trimmed();
    if (dir.startsWith(QLatin1String("~/")))
        dir = QDir::homePath() + dir.mid(1);
    if (dir.isEmpty() || !QDir().mkpath(dir) || !QFileInfo(dir).isWritable()) {
        if (!dir.isEmpty()) {
            emit clipExportFailed(row, tr("can't write to %1").arg(dir));
            return true;
        }
        dir = Paths::recordingsDir();
    }
    const bool ownChannel = onOwnChannel(e.caps, 1);
    const bool dual = e.caps.lensCount > 1 || ownChannel;
    QVector<ClipExporter::Request> reqs;
    reqs.append(req);
    if (dual) {
        ClipExporter::Request r2 = req;
        if (ownChannel) {
            r2.params.channel = e.caps.lens2Channel;
            r2.params.streamType = -1;
            r2.params.mainStream = mainStream;
        } else {
            r2.params.streamType = trackStreamActive(e, 1) ? 6
                : mainStream && e.caps.replayExternStream ? 4 : 2;
            r2.params.mainStream = r2.params.streamType == 4 || r2.params.streamType == 6;
        }
        r2.declaredSize = QSize();   // no declared size for the second lens's streams
        r2.rotationOverride = 0;     // the manual rotation is lens 1's view
        reqs.append(r2);
    }
    const QString base = dir + u'/' + safe + u'_'
                         + start.toString(QStringLiteral("yyyyMMdd_HHmmss")) + u'-'
                         + end.toString(QStringLiteral("HHmmss"))
                         + (mainStream ? QString() : QStringLiteral("_SD"));
    for (int k = 0; k < reqs.size(); ++k) {
        // "Camera 1" / "Camera 2": the lens titles.
        const QString b = dual ? base + QStringLiteral("_Camera%1").arg(k + 1) : base;
        reqs[k].path = b + QStringLiteral(".mp4");
        for (int i = 2; QFile::exists(reqs[k].path); ++i)
            reqs[k].path = b + QStringLiteral("_%1.mp4").arg(i);
    }

    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_exportCancel = cancel;
    m_exportHostId = m_entries.at(row).rec.id;
    m_pending.run([this, ref = rowRef(row), reqs, cancel] {
        QStringList saved;
        QString error;
        const int n = reqs.size();
        for (int k = 0; k < n && !cancel->load(); ++k) {
            const ClipExporter::Result r =
                ClipExporter::run(reqs.at(k), *cancel, [this, ref, k, n](double f) {
                    const double total = (k + f) / n;
                    postToRow(ref, [this, total](int row) { emit clipExportProgress(row, total); });
                });
            if (r.ok) {
                saved.append(reqs.at(k).path);
            } else {
                error = n > 1 ? tr("Camera %1: %2").arg(k + 1).arg(r.error) : r.error;
                break;
            }
        }
        postToRowAlways(ref, [this, saved, error](int row) {
            m_exportCancel.reset();
            if (error.isEmpty() && !saved.isEmpty())
                emit clipExported(row, saved.first(), saved.mid(1));
            else
                emit clipExportFailed(row, error.isEmpty() ? tr("export cancelled") : error);
        });
    });
    return true;
}

void DeviceManager::onlineTip(int row, bool showing)
{
    if (row >= 0 && row < m_entries.size())
        emit onlineTipChanged(m_entries.at(row).rec.id, row, showing);
}

void DeviceManager::onlineStream(int row, const QString &key, bool streaming)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const qint64 hostId = m_entries.at(row).rec.id;
    OnlineTiming &t = m_onlineTiming[hostId];
    if (!t.timer) {
        t.timer = new QTimer(this);
        t.timer->setSingleShot(true);
        t.timer->setInterval(20 * 60 * 1000);
        connect(t.timer, &QTimer::timeout, this, [this, hostId] {
            const auto it = m_onlineTiming.constFind(hostId);
            if (it == m_onlineTiming.cend() || it->streams.isEmpty())
                return;
            QStringList keys(it->streams.cbegin(), it->streams.cend());
            keys.sort();
            emit onlineTimingDue(hostId, keys.first());
        });
    }
    const bool had = t.streams.contains(key);
    if (streaming)
        t.streams.insert(key);
    else
        t.streams.remove(key);
    t.armed = true; // Any status change re-arms
    if (t.streams.isEmpty()) {
        t.timer->stop();
        if (had)
            emit onlineTipChanged(hostId, -1, false); // nobody left to show a tip
    } else if (!t.timer->isActive()) {
        t.timer->start();
    }
}

void DeviceManager::onlineTimingRestart(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    auto it = m_onlineTiming.find(m_entries.at(row).rec.id);
    if (it != m_onlineTiming.end() && it->timer && !it->streams.isEmpty()) {
        it->armed = true;
        it->timer->start();
    }
}

void DeviceManager::onlineTimingDisarm(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    auto it = m_onlineTiming.find(m_entries.at(row).rec.id);
    if (it != m_onlineTiming.end() && it->timer) {
        it->armed = false;
        it->timer->stop();
    }
}

void DeviceManager::onlineTimeout(int row, bool closeAll)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const qint64 hostId = m_entries.at(row).rec.id;
    if (closeAll) {
        // Without the limit ability downloads stop too and the connection is
        // dropped. Our LAN event listener isn't part of that, so it stays.
        if (m_exportCancel && m_exportHostId == hostId)
            m_exportCancel->store(true);
        if (m_talk && m_talkRef.hostId == hostId)
            setTalk(talkRow(), false);
        if (m_tlFetchStop && m_tlFetchHostId == hostId)   // the time-lapse download
            m_tlFetchStop->store(true);
        // Every download, the motion track's too.
        if (m_motionTrackCancel && m_motionTrackHostId == hostId)
            m_motionTrackCancel->store(true);
    }
    emit onlineTimedOut(hostId, closeAll);
}

void DeviceManager::cancelExport()
{
    if (m_exportCancel)
        m_exportCancel->store(true);
}

void DeviceManager::startBaichuan(int row, qint64 startEpoch, StreamPlayer *player,
                                  bool mainStream, int lens, StreamPlayer *second)
{
    if (row < 0 || row >= m_entries.size() || !player)
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        // The caller isn't told, so say it here: the player stays as it was.
        qCInfo(lcCore) << e.rec.addr << "ch" << e.channel << (startEpoch > 0 ? "playback" : "live")
                       << "native stream not started:"
                       << (e.primed ? "a plain stream URL" : "the login isn't ready yet")
                       << "- status" << e.status;
        return;
    }
    // The device already refused this login for a stream: don't log in again
    // (each attempt counts towards its lockout). The player shows why.
    if (const int auth = streamAuthStateOfHost(e.rec.id)) {
        player->rejectForLogin(auth);
        if (second)
            second->rejectForLogin(auth);
        return;
    }

    BaichuanClient::Params p;
    p.host = e.rec.addr;
    p.port = 9000; // Baichuan is a separate port from the HTTP API
    p.username = e.rec.username;
    p.password = e.password;
    // A second lens on its own channel has the plain main / sub streams there.
    const bool lensChannel = onOwnChannel(e.caps, lens);
    p.channel = lensChannel ? e.caps.lens2Channel : e.channel;
    p.uid = e.uid;
    p.mainStream = mainStream;
    p.startEpoch = startEpoch > 0 ? baichuanPlaybackEpoch(row, startEpoch) : 0; // <= 0 = live (cmd 3 Preview), else by-time playback
    // the NORMAL group (first lens) keeps 0 main / 1 sub.
    const bool secondLens = lens == 1 && e.caps.lensCount > 1;
    if (secondLens) {
        // Live clear has no such gate.
        if (startEpoch > 0 && !e.caps.replayExternStream)
            mainStream = false;
        p.streamType = mainStream ? 4 : 2;
    }
    // Auto Framing: the group plays its tracking stream whatever the clarity.
    // supportSub stays 0 for featureTrack (see BaichuanClient's V1 replay).
    // The Event History player (setEventClip) picks by clarity alone, from
    // the host's disk (sdRecord false), always over V2 (no V2 check).
    const bool eventClip = startEpoch > 0 && m_eventClips.contains(row);
    if (startEpoch > 0 && !eventClip && trackStreamActive(e, secondLens ? 1 : 0)) {
        p.streamType = 6;
        p.mainStream = true;
    }

    // The camera's SD card: V1 replay by file name (see
    // BaichuanClient::Params::sdRecord), over the SD search's files. Those
    // carry the search's own epochs, so no playback-clock offset applies.
    if (startEpoch > 0 && !eventClip && e.caps.replayIpc && e.playSdRecord && !secondLens) {
        p.sdRecord = true;
        p.startEpoch = startEpoch;
        for (const auto &[name, a, b] : e.sdFiles)
            p.sdFiles.append({name, a, b});
    }

    // Playback by time V2 when the device has it, for the host's disk or the
    // channel's SD card.
    if (startEpoch > 0 && (eventClip || (e.caps.replayV2 & (p.sdRecord ? 2 : 1)))) {
        p.replayV2 = true;
        p.replayFiles = replaySpans(row);
        if (eventClip) {
            const EventClip c = m_eventClips.value(row);
            p.clip = {baichuanPlaybackEpoch(row, c.start), baichuanPlaybackEpoch(row, c.end)};
            if (e.caps.lensCount <= 1 && c.logicChn >= 0 && c.logicChn < 64)
                p.logicChnBitmap = quint64(1) << c.logicChn;
        }
        if (e.caps.homeHubHost)
            p.replayUid = e.uid;
    }

    // Binocular: the second lens rides the same V2 request as its own
    // <duration>, on the SUB group's stream type. Auto Framing gives the SUB
    // group its featureTrack stream. The two must differ in stream type, the
    // only thing that tells their frames apart on one channel.
    const int secondType = trackStreamActive(e, 1) ? 6 : (mainStream && e.caps.replayExternStream) ? 4 : 2;
    const bool dual = second && p.replayV2 && !p.sdRecord && !secondLens && e.caps.lensCount > 1
        && p.streamType != secondType;
    if (dual) {
        p.secondStreamType = secondType;
        p.secondFiles = spansOf(row, m_secondPlaybackFiles.value(row));
    }

    // BaichuanClient takes its turn with the account's other stream logins
    // (bc::LoginGuard): one in flight at a time, none once blocked.

    if (startEpoch > 0 && m_recordKeys.contains(e.rec.addr)) {
        p.decryptCode = m_recordKeys.value(e.rec.addr).first;
        p.decryptFileName = m_recordKeys.value(e.rec.addr).second;
    }

    auto client = std::make_shared<BaichuanClient>(p);
    // The frames' TLV picture type, for the fish mode, only on a channel with
    // <fishEye>.
    if (startEpoch > 0 && e.caps.fishEye) {
        QPointer<StreamPlayer> target(player);
        client->setPicTypeHandler([this, target](int picType) {
            QMetaObject::invokeMethod(
                this, [target, picType] { if (target) target->setPicType(picType); }, Qt::QueuedConnection);
        });
    }
    if (startEpoch > 0) {
        QPointer<StreamPlayer> target(player);
        client->setEncryptedHandler([this, target](const QString &prompt, const QString &fileName) {
            QMetaObject::invokeMethod(
                this,
                [target, prompt, fileName] {
                    if (target)
                        target->setEncryptInfo({{QStringLiteral("prompt"), prompt},
                                                {QStringLiteral("fileName"), fileName}});
                },
                Qt::QueuedConnection);
        });
    }
    // The packet source carries video only; route the stream's audio to the
    // player separately so HD live/playback can be heard too.
    client->setAudioSink(player->sideAudioSink());
    client->start();
    if (startEpoch > 0) {
        m_playbackClient = client; // weak — for in-place seek; StreamPlayer owns lifetime
        m_playbackRow = row;
        m_playbackLens = secondLens || lensChannel ? 1 : 0;
        m_lensClient[m_playbackLens] = client;
        m_lensRow[m_playbackLens] = row;
    }
    // The sub stream is always H.264; the main stream's codec is per-channel.
    // An UNKNOWN main codec (firmware omitted/mangled GetEnc vType — issue #4)
    // passes an empty format so avformat probes the stream instead: forcing
    // h264 onto an HEVC bitstream yields "Could not find codec parameters".
    QString format = QStringLiteral("h264");
    if (secondLens || (lensChannel && mainStream))
        format.clear(); // no declared codec for these streams: let avformat probe
    else if (mainStream)
        format = e.mainCodec.isEmpty()
                     ? QString()
                     : (e.mainCodec == QLatin1String("h265") ? QStringLiteral("hevc")
                                                             : QStringLiteral("h264"));
    player->setExpectedSize(secondLens || lensChannel ? QSize() : mainStream ? e.mainSize : e.subSize);
    player->setPacketSource(
        [client](unsigned char *buf, int size) { return client->read(buf, size); },
        format,
        [client] { client->stop(); },
        // Named in the log like the device lines: address, then channel.
        QStringLiteral("%1 ch %2 %3 (native%4)")
            .arg(e.rec.addr)
            .arg(p.channel)
            .arg(secondLens ? (mainStream ? QStringLiteral("lens 2 extern") : QStringLiteral("lens 2 mobile"))
                 : mainStream ? QStringLiteral("main") : QStringLiteral("sub"),
                 startEpoch > 0 ? QStringLiteral(" playback") : QString()));
    if (dual) {
        second->setExpectedSize(QSize());
        second->setPacketSource(
            [client](unsigned char *buf, int size) { return client->readSecond(buf, size); },
            QString(), // no declared codec for the second lens: let avformat probe
            [client] { client->detachSecond(); },
            QStringLiteral("%1 ch %2 %3 (native playback)")
                .arg(e.rec.addr)
                .arg(e.channel)
                .arg(p.secondStreamType == 4 ? QStringLiteral("lens 2 extern") : QStringLiteral("lens 2 mobile")));
    }
    if (startEpoch > 0) {
        std::weak_ptr<BaichuanClient> weak = client;
        player->setSpeedListener([weak](double speed) {
            if (auto c = weak.lock())
                c->setSpeed(speed);
        });
    }
    player->start();
    if (dual)
        second->start();
}

void DeviceManager::decryptRecording(int row, const QString &code, const QString &fileName)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const QString host = e.rec.addr;
    runHostJob(row, false, p, [this, ref = rowRef(row), p, host, code, fileName](BcJobSession &bc) {
        quint16 status = 0;
        if (bc.open()) {
            bc.transact(508, -1, bcfeatures::buildRecDecKey(code, fileName, 0), &status);
            bc.close();
        }
        qCInfo(lcProto) << host << "recording decryption key status" << status;
        postToRow(ref, [this, host, code, fileName, status](int row) {
            if (status == 200)
                m_recordKeys.insert(host, {code, fileName});
            emit recordingDecryptDone(row, status == 200, status == 431);
        });
    });
}

void DeviceManager::startBaichuanPlayback(int row, qint64 startEpoch, StreamPlayer *player,
                                          bool mainStream, int lens)
{
    if (startEpoch <= 0)
        return;
    startBaichuan(row, startEpoch, player, mainStream, lens);
}

void DeviceManager::startBaichuanLive(int row, StreamPlayer *player, bool mainStream, int lens)
{
    startBaichuan(row, /*startEpoch=*/0, player, mainStream, lens);
}

void DeviceManager::startBaichuanPlaybackDual(int row, qint64 startEpoch, StreamPlayer *player,
                                              StreamPlayer *second, bool mainStream)
{
    if (startEpoch <= 0 || !second)
        return;
    startBaichuan(row, startEpoch, player, mainStream, 0, second);
}

QList<bcreplay::Span> DeviceManager::spansOf(int row, const QList<QPair<qint64, qint64>> &files) const
{
    QList<bcreplay::Span> out;
    out.reserve(files.size());
    for (const auto &[a, b] : files)
        out.append({baichuanPlaybackEpoch(row, a), baichuanPlaybackEpoch(row, b)});
    return out;
}

QList<bcreplay::Span> DeviceManager::replaySpans(int row) const
{
    return spansOf(row, m_playbackFiles.value(row));
}

QList<QPair<qint64, qint64>> DeviceManager::filePairs(const QVariantList &files)
{
    QList<QPair<qint64, qint64>> list;
    list.reserve(files.size());
    for (const QVariant &f : files) {
        const QVariantList pair = f.toList();
        if (pair.size() == 2 && pair.at(1).toLongLong() > pair.at(0).toLongLong())
            list.append({pair.at(0).toLongLong(), pair.at(1).toLongLong()});
    }
    return list;
}

void DeviceManager::setPlaybackFiles(int row, const QVariantList &files)
{
    if (row < 0 || row >= m_entries.size())
        return;
    m_playbackFiles.insert(row, filePairs(files));
    if (row == m_playbackRow)
        if (auto client = m_playbackClient.lock())
            client->setReplayFiles(replaySpans(row));
}

void DeviceManager::setEventClip(int row, qint64 startEpoch, qint64 endEpoch, int logicChn)
{
    if (row < 0 || row >= m_entries.size() || endEpoch <= startEpoch)
        return;
    m_eventClips.insert(row, {startEpoch, endEpoch, logicChn});
}

void DeviceManager::clearEventClip(int row)
{
    m_eventClips.remove(row);
}

void DeviceManager::setSecondPlaybackFiles(int row, const QVariantList &files)
{
    if (row < 0 || row >= m_entries.size())
        return;
    m_secondPlaybackFiles.insert(row, filePairs(files));
    if (row == m_playbackRow)
        if (auto client = m_playbackClient.lock())
            client->setSecondReplayFiles(spansOf(row, m_secondPlaybackFiles.value(row)));
}

bool DeviceManager::seekBaichuanPlayback(int row, qint64 startEpoch, int lens)
{
    // The session must be this lens's too: a grid can hold both lenses of a
    // dual-lens camera.
    if (lens < 0 || lens > 1 || row != m_lensRow[lens])
        return false;
    auto client = m_lensClient[lens].lock();
    return client && client->seek(baichuanPlaybackEpoch(row, startEpoch));
}

bool DeviceManager::baichuanPlaybackSeeking(int row) const
{
    if (row != m_playbackRow)
        return false;
    // The first lens's session when a binocular view runs two.
    auto client = row == m_lensRow[0] && !m_lensClient[0].expired() ? m_lensClient[0].lock()
                                                                    : m_playbackClient.lock();
    return client && client->seeking();
}

qint64 DeviceManager::baichuanPlaybackTime(int row, int lens) const
{
    if (lens < 0 || lens > 1 || row != m_lensRow[lens])
        return 0;
    auto client = m_lensClient[lens].lock();
    const qint64 t = client ? client->playTime() : 0;
    // baichuanPlaybackEpoch's shift, undone.
    return t > 0 ? t - (baichuanPlaybackEpoch(row, t) - t) : 0;
}

qint64 DeviceManager::baichuanPlaybackEpoch(int row, qint64 epoch) const
{
    if (row < 0 || row >= m_entries.size())
        return epoch;
    // A Baichuan-only host learns its playback-clock offset from its own
    // Baichuan recording search, and cmd 143 needs it. An HTTP host's offset
    // is the FLV endpoint's (the NVR's PlaybackTime is UTC) and doesn't apply:
    // cmd 143 takes local time there, and a request shifted by the UTC offset
    // asks for footage hours in the future, which the NVR refuses with 400.
    const Entry &e = m_entries.at(row);
    if (e.caps.replayIpc && e.playSdRecord)
        return epoch; // SD files carry the search's own epochs (startBaichuan)
    return e.rec.transport == QLatin1String("baichuan") ? epoch + e.playbackOffsetSecs : epoch;
}

void DeviceManager::fetchSettings(int row, const QStringList &getCommands)
{
    auto client = clientFor(row);
    if (!client || getCommands.isEmpty()) {
        emit settingsFailed(row, tr("device not ready"));
        return;
    }
    const int ch = m_entries.at(row).channel;
    m_pending.run([this, client, ref = rowRef(row), ch, getCommands] {
        QVariantMap values;
        QStringList failed;
        QString lastError;
        // GetWhiteLed only answers action=0; everything else asks for its range too.
        auto fetchOne = [&](const QString &cmd) {
            return getWithRetry(*client, cmd, ch, cmd == QLatin1String("GetWhiteLed") ? 0 : 1);
        };
        // Newer firmware renamed several commands with a "V20" suffix (a different
        // schedule shape). If the device says the legacy name isn't supported, try
        // the V20 variant and store it under the legacy key so panels bind uniformly.
        static const QHash<QString, QString> v20Alt = {
            {QStringLiteral("GetEmail"), QStringLiteral("GetEmailV20")},
            {QStringLiteral("GetFtp"), QStringLiteral("GetFtpV20")},
            {QStringLiteral("GetRec"), QStringLiteral("GetRecV20")}};
        for (const QString &c : getCommands) {
            api::CommandResult r = fetchOne(c);
            if (!r.ok && r.rspCode != 0 && v20Alt.contains(c))
                r = fetchOne(v20Alt.value(c));
            if (r.ok) {
                values.insert(c, valueWithRange(r));
            } else {
                failed.append(c);
                if (!r.detail.isEmpty())
                    lastError = r.detail;
            }
        }
        postToRow(ref, [this, values, failed, lastError](int row) {
            if (values.isEmpty()) {
                emit settingsFailed(row, lastError.isEmpty() ? tr("settings fetch failed")
                                                             : lastError);
                return;
            }
            // Report which commands the device refused so panels can show an
            // honest "unavailable" state instead of misleading defaults.
            QVariantMap v = values;
            if (!failed.isEmpty()) {
                QVariantList f;
                for (const QString &c : failed)
                    f.append(c);
                v.insert(QStringLiteral("_failed"), f);
            }
            emit settingsLoaded(row, v);
        });
    });
}

void DeviceManager::applySetting(int row, const QString &setCommand, const QVariantMap &param)
{
    auto client = clientFor(row);
    if (!client) {
        emit settingApplied(row, setCommand, false, tr("device not ready"));
        return;
    }
    if (row < m_entries.size() && !m_entries.at(row).isAdmin) {
        emit settingApplied(row, setCommand, false, tr("requires an administrator account"));
        return;
    }
    const Json p = api::toJson(param);
    m_writes.enqueue(m_entries.at(row).rec.id, [this, client, ref = rowRef(row), setCommand, p] {
        const api::CommandResult r = client->callOne(setCommand, p, /*action=*/0);
        const bool ok = r.ok;
        const QString error = ok ? QString() : (r.detail.isEmpty() ? tr("failed") : r.detail);
        postToRow(ref, [this, setCommand, ok, error](int row) {
            emit settingApplied(row, setCommand, ok, error);
        });
    });
}

QVariantMap DeviceManager::hostInfo(qint64 hostId) const
{
    QVariantMap m;
    int channelCount = 0, onlineCount = 0, firstRow = -1;
    const Entry *host = nullptr;
    for (int i = 0; i < m_entries.size(); ++i) {
        const Entry &e = m_entries.at(i);
        if (e.rec.id != hostId)
            continue;
        if (!host) { host = &e; firstRow = i; }
        ++channelCount;
        if (e.online)
            ++onlineCount;
    }
    if (!host)
        return m;
    m["name"] = host->rec.name;
    m["kind"] = host->rec.kind;
    m["transport"] = host->rec.transport;
    m["model"] = host->rec.model;
    m["addr"] = host->rec.addr;
    m["port"] = host->rec.port;
    m["https"] = host->rec.https;
    m["username"] = host->rec.username;
    m["online"] = onlineCount > 0;
    m["channelCount"] = channelCount;
    m["onlineCount"] = onlineCount;
    m["isAdmin"] = host->isAdmin;
    m["firstRow"] = firstRow;
    m["status"] = host->status;
    if (const int auth = streamAuthStateOfHost(host->rec.id)) {
        m["status"] = streamAuthStatus(auth);
        m["problem"] = streamAuthProblem(auth);
        return m;
    }
    switch (host->problem) {
    case Problem::Connecting: m["problem"] = QStringLiteral("connecting"); break;
    case Problem::Unreachable: m["problem"] = QStringLiteral("unreachable"); break;
    case Problem::Auth: m["problem"] = QStringLiteral("auth"); break;
    case Problem::Locked: m["problem"] = QStringLiteral("locked"); break;
    case Problem::Denied: m["problem"] = QStringLiteral("denied"); break;
    case Problem::Protocol: m["problem"] = QStringLiteral("protocol"); break;
    case Problem::None: m["problem"] = QString(); break;
    }
    return m;
}

QString DeviceManager::lensName(int row, int lens) const
{
    const QString type = row >= 0 && row < m_entries.size()
                             ? m_entries.at(row).caps.lensTypes.value(lens)
                             : QString();
    if (type == QLatin1String("wide"))
        return tr("Wide-Angle Image");
    if (type == QLatin1String("telephoto"))
        return tr("Telephoto Image");
    if (type == QLatin1String("track"))
        return tr("Tracking Image");
    return lens == 1 ? tr("Camera 2") : tr("Camera 1");
}

QVariantMap DeviceManager::cameraInfo(int row) const
{
    QVariantMap m;
    if (row < 0 || row >= m_entries.size())
        return m;
    const Entry &e = m_entries.at(row);
    const auto dim = [](const QSize &s) {
        return s.isValid() ? QStringLiteral("%1×%2").arg(s.width()).arg(s.height()) : QString();
    };
    m["name"] = e.chanName.isEmpty() ? e.rec.name : e.chanName;
    m["hostName"] = e.rec.name;
    m["hostId"] = e.rec.id;
    m["username"] = e.rec.username;
    m["addr"] = e.rec.addr;
    m["channel"] = e.channel;
    m["kind"] = e.rec.kind;
    m["model"] = e.rec.model;
    m["codec"] = e.mainCodec;
    m["mainSize"] = dim(e.mainSize);
    m["subSize"] = dim(e.subSize);
    m["uid"] = e.uid;
    m["online"] = e.online;
    m["isAdmin"] = e.isAdmin;
    m["deviceType"] = e.caps.deviceType;
    m["noVideo"] = data(index(row), NoVideoRole);
    m["capPtz"] = e.caps.ptz;
    m["capPreviewSubStream"] = e.caps.previewSubStream;
    m["capZoom"] = e.caps.zoom;
    m["capFocus"] = e.caps.focus;
    m["capPtzPreset"] = e.caps.ptzPreset;
    // Saved, renamed and deleted natively (cmd 19).
    m["capPtzPresetEdit"] = e.caps.ptzPreset;
    m["capPtzSpeed"] = e.caps.ptzSpeed;
    m["capPtzDiagonal"] = e.caps.ptzDiagonal;
    m["capPtz3D"] = e.caps.ptz3D;
    m["capAutoFocus"] = e.caps.autoFocus;
    m["capFocusDefaultMode"] = e.caps.focusDefaultMode;
    m["capFocusAlgorithm"] = e.caps.focusAlgorithm;
    m["capZoomFocusPos"] = e.caps.zoomFocusPos;
    m["capPtzPatrol"] = e.caps.ptzPatrol;
    m["capPtzPatrolSettings"] = e.caps.ptzPatrolSettings;
    m["capPtzSelfTest"] = e.caps.ptzSelfTest;
    m["capPtzPosCalibration"] = e.caps.ptzPosCalibration;
    m["capPanoramaStitch"] = e.caps.ptzPanoramaStitch;
    m["capPtAutoCalibration"] = e.caps.ptAutoCalibration;
    m["capAudio"] = e.caps.audio;
    m["capSiren"] = sirenAllowed(e);
    m["capLight"] = api::hasVisibleLight(e.caps.lightSupport);
    m["capLightBrightness"] = e.caps.lightBrightness;
    m["lightOn"] = e.lightState == 1;
    m["reportedLightType"] = api::lightTypeKey(e.caps.lightType);
    m["lightType"] =
        api::lightTypeKey(api::resolvedLightType(e.caps.lightSupport, e.caps.lightType));
    m["capBattery"] = e.caps.battery;
    // Not a channel behind an NVR / hub (device type; HTTP-only by kind).
    m["standalone"] = e.caps.hostIsIpc || e.rec.kind == QLatin1String("camera");
    m["previewReplayLimit"] = e.caps.previewReplayLimit;
    m["capPrivacyMode"] = e.caps.sleepMode;
    m["replayV2"] = e.caps.replayV2; // bit 0 the host's disk, bit 1 the camera's SD card
    m["capTalk"] = e.talk;
    // The channel's doorbell ability, else the model list.
    m["capDoorbell"] = e.caps.doorbell
                       || (e.rec.kind == QLatin1String("camera") && bcfeatures::isDoorbellModel(e.rec.model));
    m["rotationOverride"] = e.rotationOverride;
    m["lensCount"] = e.caps.lensCount;
    // The lenses the views show: also a second one on its own channel.
    m["viewLensCount"] = e.caps.lens2Channel >= 0 ? 2 : e.caps.lensCount;
    m["lens2Channel"] = e.caps.lens2Channel;
    m["lensTypes"] = e.caps.lensTypes;
    m["replayExternStream"] = e.caps.replayExternStream;
    m["multiStreamReplay"] = e.caps.multiStreamReplay;
    m["capDeleteRecord"] = e.caps.deleteRecord;
    m["capPlaybackCover"] = (e.caps.playbackCover & 1) != 0;
    m["capReplayIpc"] = e.caps.replayIpc;
    m["capReplaySpeed"] = e.caps.replaySpeed;
    m["capReplayFeatureTrack"] = e.caps.replayFeatureTrack;
    m["capFishEye"] = e.caps.fishEye;
    m["aiTypes"] = e.caps.aiTypes;
    m["trackLimitLens"] = e.caps.trackLimitLens;
    m["capSportRecord"] = e.caps.sportRecord;
    m["ptzDirection"] = e.caps.ptzDirection;
    QVariantList lenses;
    for (const api::LensPtz &l : e.caps.lensPtz)
        lenses.append(QVariantMap{{"pt", l.pt}, {"zoom", l.zoom}, {"speed", l.speed},
                                  {"preset", l.preset}, {"patrol", l.patrol}, {"presetImage", l.presetImage}, {"patrolSettings", l.patrolSettings},
                                  {"pinpoint", l.pinpoint}, {"direction", l.direction},
                                  {"selfTest", l.selfTest}, {"posCalibration", l.posCalibration},
                                  {"panoramaStitch", l.panoramaStitch},
                                  {"manualFocus", l.manualFocus}, {"location3D", l.location3D},
                                  {"roiConfig", l.roiConfig}, {"zoomMultiple", l.zoomMultiple}});
    m["lensPtz"] = lenses;
    m["ptzManualFocus"] = e.caps.ptzManualFocus;
    m["ptzRoiConfig"] = e.caps.ptzRoiConfig;
    m["ptzZoomMultiple"] = e.caps.ptzZoomMultiple;
    m["capTrackMask"] = e.caps.trackShelter;
    m["pinpointLens"] = pinpointLens(e.caps);
    return m;
}

void DeviceManager::setRotationOverride(int row, int degrees)
{
    if (row < 0 || row >= m_entries.size())
        return;
    Entry &e = m_entries[row];
    const int deg = ((degrees % 360) + 360) % 360;
    if (e.rotationOverride == deg)
        return;
    e.rotationOverride = deg;
    QSettings().setValue(rotationKey(e.rec.id, e.channel), deg);
    emit dataChanged(index(row), index(row), {RotationRole});
}

QVariantList DeviceManager::hostIds() const
{
    QVariantList ids;
    for (const Entry &e : m_entries)
        if (!ids.contains(e.rec.id))
            ids.append(e.rec.id);
    return ids;
}

void DeviceManager::toggleLight(int row)
{
    const QString cmd = QStringLiteral("SetWhiteLed");
    if (row < 0 || row >= m_entries.size() || !m_entries.at(row).primed
        || m_entries.at(row).rec.kind == QLatin1String("stream")) {
        emit settingApplied(row, cmd, false, tr("device not ready"));
        return;
    }
    if (!m_entries.at(row).isAdmin) {
        emit settingApplied(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    if (!api::hasVisibleLight(m_entries.at(row).caps.lightSupport)) {
        emit settingApplied(row, cmd, false, tr("visible light not supported"));
        return;
    }
    // No HTTP client on a native-only device: go straight to Baichuan.
    auto client = m_entries.at(row).rec.transport == QLatin1String("baichuan")
                      ? std::shared_ptr<ReolinkHttpClient>() : clientFor(row);
    const int ch = m_entries.at(row).channel;
    const qint64 hostId = m_entries.at(row).rec.id;
    const int knownState = m_entries.at(row).lightState; // -1 unknown, 0 off, 1 on
    const BaichuanControl::Params bcParams{m_entries.at(row).rec.addr, 9000,
                                           m_entries.at(row).rec.username,
                                           m_entries.at(row).password};
    runHostJob(row, true, bcParams, [this, client, ref = rowRef(row), ch, cmd, knownState](BcJobSession &bc) {
        bool ok = false;
        QString error;
        int newState = -1;
        bool tryNative = false;
        if (client) {
            // Read the actual state at click time (another client may have changed it).
            const api::BatchResult getResult = client->call(Json::array({api::getWhiteLed(ch)}));
            const api::CommandResult got = getResult.results.isEmpty()
                                               ? api::CommandResult{}
                                               : getResult.results.first();
            if (got.ok) {
                const api::WhiteLedInfo wl = api::parseWhiteLed(got.value, got.range, ch);
                if (!wl.supported || !wl.stateKnown) {
                    error = tr("light state unavailable");
                } else {
                    newState = wl.on ? 0 : 1;
                    const api::BatchResult setResult =
                        client->call(Json::array({api::setWhiteLedState(ch, newState == 1)}));
                    const api::CommandResult put = setResult.results.isEmpty()
                                                       ? api::CommandResult{}
                                                       : setResult.results.first();
                    ok = setResult.transportOk && put.ok;
                    error = ok ? QString()
                               : (!put.detail.isEmpty() ? put.detail
                                  : (!setResult.error.isEmpty() ? setResult.error : tr("failed")));
                    // Refused over HTTP ("param error"): switch it natively.
                    tryNative = !ok && setResult.transportOk;
                }
            } else {
                // A Solar Floodlight Cam behind an RLN8-410 already refuses the
                // HTTP *read* with "param error" (issue #39), so the native
                // fallback has to cover a failed GetWhiteLed too. Toggle from
                // the state we know; unknown counts as off.
                error = got.detail.isEmpty() ? tr("light not supported") : got.detail;
                tryNative = getResult.transportOk;
                newState = knownState == 1 ? 0 : 1;
            }
        } else {
            tryNative = true;
            newState = knownState == 1 ? 0 : 1;
        }
        if (tryNative && newState >= 0) {
            // Baichuan cmd 288 FloodlightManual, as reolink_aio switches it.
            quint16 status = 0;
            if (bc.open()) {
                bc.transact(288, ch, BaichuanControl::floodlightManualXml(ch, newState == 1), &status);
                bc.close();
            }
            qCInfo(lcProto) << "light: HTTP" << (client ? error : QStringLiteral("not used"))
                            << "; Baichuan cmd 288 status" << status;
            if (status == 200) {
                ok = true;
                error.clear();
            } else if (!client || error.isEmpty()) {
                error = status ? tr("the device refused the change (%1)").arg(status)
                               : tr("couldn't connect to the device");
            }
        }
        // `row` is this camera's row now (postToRow found it by host and channel).
        postToRow(ref, [this, cmd, ok, error, newState](int row) {
            if (ok) {
                m_entries[row].lightState = newState;
                emit dataChanged(index(row), index(row), {LightOnRole});
            }
            emit settingApplied(row, cmd, ok, error);
        });
    });
}

void DeviceManager::setLightBrightness(int row, int brightness)
{
    const QString cmd = QStringLiteral("SetLightBrightness");
    if (row < 0 || row >= m_entries.size()) {
        emit settingApplied(row, cmd, false, tr("device not ready"));
        return;
    }
    const Entry snapshot = m_entries.at(row);
    if (!snapshot.isAdmin) {
        emit settingApplied(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    if (!api::hasVisibleLight(snapshot.caps.lightSupport)) {
        emit settingApplied(row, cmd, false, tr("light not supported"));
        return;
    }
    // The settings UI honors device-reported bounds. Keep the backend free of a
    // model-specific upper limit; direct callers still reject negative intensity
    // and the camera validates its own supported maximum.
    if (brightness < 0) {
        emit settingApplied(row, cmd, false, tr("brightness must not be negative"));
        return;
    }

    auto client = clientFor(row);
    const int ch = snapshot.channel;
    const qint64 hostId = snapshot.rec.id;
    const BaichuanControl::Params p{snapshot.rec.addr, 9000,
                                    snapshot.rec.username, snapshot.password};
    runHostJob(row, true, p,
        [this, client, ref = rowRef(row), ch, brightness, cmd](BcJobSession &bc) {
            bool ok = false;
            QString error;

            // Reolink Client's classic cross-model path: GET the complete native
            // FloodlightTask then SET it back with only brightness_cur modified.
            // requireMatch avoids a false-positive SET on task variants that do
            // not expose brightness_cur; those fall through to HTTP instead.
            if (bc.open())
                ok = bc.writeFields(289, 290, ch,
                                    {{QStringLiteral("brightness_cur"), brightness}},
                                    {}, /*requireMatch=*/true);
            bc.close();

            // Compatibility fallback for devices where the native task is absent,
            // unavailable behind an NVR, or temporarily blocked by another BC
            // session. The HTTP write is intentionally partial: channel+bright.
            if (!ok && client) {
                const api::BatchResult result =
                    client->call(Json::array({api::setWhiteLedBrightness(ch, brightness)}));
                const api::CommandResult put = result.results.isEmpty()
                                                   ? api::CommandResult{}
                                                   : result.results.first();
                ok = result.transportOk && put.ok;
                if (!ok)
                    error = !put.detail.isEmpty() ? put.detail
                            : (!result.error.isEmpty() ? result.error : tr("failed"));
            }
            if (!ok && error.isEmpty())
                error = tr("brightness control not supported");

            postToRow(ref, [this, cmd, ok, error](int row) {
                if (ok) {
                    m_entries[row].caps.lightBrightness = true;
                    emit dataChanged(index(row), index(row), {HasLightBrightnessRole});
                }
                emit settingApplied(row, cmd, ok, error);
            });
        });
}

namespace {
const QStringList kPortServices = {QStringLiteral("http"), QStringLiteral("https"),
                                   QStringLiteral("rtsp"), QStringLiteral("rtmp"),
                                   QStringLiteral("onvif")};

// cmd 37 reply: <HttpsPort><httpsPort>443</httpsPort><enable>1</enable></HttpsPort>…
QVariantMap readPorts(BcRpc &bc)
{
    const QVariantMap flat = bc.getConfigFlat(37, -1);
    QVariantMap out;
    for (const QString &svc : kPortServices) {
        const QString el = svc.left(1).toUpper() + svc.mid(1) + QStringLiteral("Port");
        const QVariant enable = flat.value(el + QStringLiteral("/enable"));
        if (!enable.isValid())
            continue;
        out.insert(svc, QVariantMap{{QStringLiteral("enable"), enable.toInt() == 1},
                                    {QStringLiteral("port"),
                                     flat.value(el + u'/' + svc + QStringLiteral("Port")).toInt()}});
    }
    return out;
}
} // namespace

void DeviceManager::fetchPorts(int row)
{
    // pageRead's scope and description are this call's alone: taken before
    // anything is emitted, so a read a handler asks for doesn't inherit them.
    const QString scope = std::exchange(m_readScope, QString());
    const QVariantMap readDesc = std::exchange(m_readDesc, QVariantMap());
    if (row < 0 || row >= m_entries.size() || !m_entries.at(row).primed
        || m_entries.at(row).rec.kind == QLatin1String("stream")) {
        emit portsLoaded(row, {});
        return;
    }
    const Entry &e = m_entries.at(row);
    // On the host's shared control session, as fetchFeature.
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    const bool baichuanHost = e.rec.transport == QLatin1String("baichuan");
    runSharedRead(e.rec.id, session, [this, ref = rowRef(row), session, baichuanHost, desc = readDesc] {
        QVariantMap ports;
        ReadAttempt attempt;
        attempt.baichuanHost = baichuanHost;
        BcLease bc(session);
        attempt.opened = bc.open();
        attempt.openFailure = bc.lastFailure();
        attempt.loginSent = bc.loginSent();
        if (attempt.opened) {
            ports = readPorts(bc);
            attempt.readSent = true;
            noteLeaseOutcome(attempt, bc);
            bc.close();
        }
        const bool unreachable = ports.isEmpty() && readUnreachable(attempt);
        postToRow(ref, [this, ports, desc, unreachable](int row) {
            emit portsLoaded(row, ports);
            if (!desc.isEmpty())
                emit pageReadDone(row, desc, unreachable);
        });
    }, scope);
}

void DeviceManager::setPortEnabled(int row, const QString &service, bool enable)
{
    const QString cmd = QStringLiteral("SetNetPort");
    if (row < 0 || row >= m_entries.size() || !m_entries.at(row).primed
        || !kPortServices.contains(service)) {
        emit settingApplied(row, cmd, false, tr("device not ready"));
        return;
    }
    if (!m_entries.at(row).isAdmin) {
        emit settingApplied(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    const Entry &e = m_entries.at(row);
    const BaichuanControl::Params p{e.rec.addr, 9000, e.rec.username, e.password};
    emit settingStarted(row, cmd);
    runHostJob(row, true, p, [this, ref = rowRef(row), p, service, enable, cmd](BcJobSession &bc) {
        // reolink_aio's form: one service per request, only its <enable>.
        const QByteArray el = (service.left(1).toUpper() + service.mid(1)).toUtf8() + "Port";
        const QByteArray xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<" + el
                               + " version=\"1.1\">\n<enable>" + (enable ? "1" : "0")
                               + "</enable>\n</" + el + ">\n</body>\n";
        quint16 status = 0;
        QVariantMap ports;
        bool opened = false;
        if (bc.open()) {
            opened = true;
            bc.transact(36, -1, xml, &status);
            ports = readPorts(bc);
            bc.close();
        }
        const bool ok = status == 200;
        const QString error = !opened ? tr("couldn't connect to the device")
                              : ok ? QString() : tr("the device refused the change (%1)").arg(status);
        qCInfo(lcProto) << p.host << "SetNetPort" << service << enable << "status" << status;
        postToRow(ref, [this, cmd, ok, error, ports](int row) {
            emit settingApplied(row, cmd, ok, error);
            emit portsLoaded(row, ports);
        });
    });
}

void DeviceManager::playDeviceAudio(int row, const QString &kind, int id)
{
    const bool siren = kind == QLatin1String("siren");
    const QString cmd = siren ? QStringLiteral("AudioAlarmPlay") : QStringLiteral("action:playAudio");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (siren ? !sirenAllowed(e) : !e.isAdmin) {
        emit settingApplied(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    const bool button = kind == QLatin1String("button");
    // Enable true, duration 10, times 1}.
    const bool volume = kind == QLatin1String("volume");
    if (!button && !volume && !siren && (kind != QLatin1String("file") || id < 0)) {
        emit settingApplied(row, cmd, false, tr("no audio to play"));
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int ch = e.channel;
    const QByteArray body = siren  ? bcfeatures::audioAlarmPlayBody(qMax(ch, 0), 0, 1)
                            : button ? bcfeatures::audioAlarmPlayBody(qMax(ch, 0), 5, 1)
                            : volume ? bcfeatures::audioAlarmPlayBody(qMax(ch, 0), id == 1 ? 6 : 0, 1, 10, 1)
                                     : bcfeatures::playAudioFileBody(qMax(ch, 0), id, 10);
    const quint32 wire = (button || volume || siren) ? 263 : 349;
    runHostJob(row, true, p, [this, ref = rowRef(row), cmd, p, ch, body, wire](BcJobSession &bc) {
        bool ok = false;
        QString error = QStringLiteral("couldn't open Baichuan session");
        if (bc.open()) {
            quint16 status = 0;
            bc.transact(wire, ch, body, &status);
            ok = status == 200;
            error = ok ? QString() : QStringLiteral("status %1").arg(status);
            bc.close();
        }
        qCDebug(lcProto) << p.host << "play audio cmd" << wire << "channel" << ch << "ok" << ok << error;
        postToRow(ref, [this, cmd, ok, error](int row) { emit settingApplied(row, cmd, ok, error); });
    });
}

// The Wi-Fi test's result. The reply's status is the answer: 200 connected,
// 433 still testing, 431 wrong name or password, anything else failed.
// Reported as "action:wifiTestRet", the status in the error field (0 when no
// session opened: the device is still away while it tries the network).
void DeviceManager::fetchWifiTestResult(int row)
{
    const QString cmd = QStringLiteral("action:wifiTestRet");
    if (row < 0 || row >= m_entries.size())
        return;
    // Every role of the light template sends it; the device decides.
    const Entry &e = m_entries.at(row);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    p.replyTimeoutMs = 8000;
    const int ch = e.channel;
    // A session of its own per read: the device leaves the network to try
    // the new one, which leaves the shared session's connection dead, and a
    // fresh connection is what tells that it is back.
    runRead(e.rec.id, [this, ref = rowRef(row), cmd, p, ch] {
        quint16 status = 0;
        BaichuanControl bc(p);
        if (bc.open()) {
            bc.transact(553, ch, QByteArray(), &status);
            bc.close();
        }
        qCDebug(lcProto) << p.host << "wifi test result channel" << ch << "status" << status;
        const bool ok = status == 200;
        postToRow(ref, [this, cmd, ok, status](int row) {
            emit settingApplied(row, cmd, ok, QString::number(status));
        });
    });
}

void DeviceManager::iotLinkBind(int cameraRow, int iotRow, bool bind)
{
    const QString cmd = bind ? QStringLiteral("action:iotBind") : QStringLiteral("action:iotUnbind");
    if (cameraRow < 0 || cameraRow >= m_entries.size())
        return;
    if (iotRow < 0 || iotRow >= m_entries.size()) {
        emit settingApplied(cameraRow, cmd, false, tr("device not found"));
        return;
    }
    const Entry &cam = m_entries.at(cameraRow);
    const Entry &iot = m_entries.at(iotRow);
    if (!cam.isAdmin) {
        emit settingApplied(cameraRow, cmd, false, tr("requires an administrator account"));
        return;
    }
    auto params = [](const Entry &e) {
        BaichuanControl::Params p;
        p.host = e.rec.addr;
        p.username = e.rec.username;
        p.password = e.password;
        p.replyTimeoutMs = 8000;
        return p;
    };
    auto name = [](const Entry &e) { return e.chanName.isEmpty() ? e.rec.name : e.chanName; };
    // IOTBindUnBind carries the other device's login (passes the IoT device's
    // cached password; the unbind on the IoT device the camera's).
    const QByteArray toCam = bcfeatures::iotBindBody(name(iot), iot.uid, iot.rec.username, iot.password,
                                                     iot.caps.deviceType, bind);
    const QByteArray toIot = bcfeatures::iotBindBody(name(cam), cam.uid, cam.rec.username, cam.password,
                                                     cam.caps.deviceType, false);
    const BaichuanControl::Params pc = params(cam);
    const BaichuanControl::Params pi = params(iot);
    runHostJob(cameraRow, true, pc, [this, ref = rowRef(cameraRow), cmd, bind, pi, toCam, toIot,
                                     iotSession = controlSessionFor(iotRow)](BcJobSession &bc) {
        quint16 status = 0;
        if (bc.open()) {
            bc.transact(bind ? 391 : 392, -1, toCam, &status);
            bc.close();
        }
        qCDebug(lcProto) << "iot" << (bind ? "bind" : "unbind") << "on camera status" << status;
        if (!bind) {
            quint16 other = 0;
            BcJobSession dev(iotSession, pi, BcJobSession::Kind::Write);
            if (dev.open()) {
                dev.transact(392, -1, toIot, &other);
                dev.close();
            }
            qCDebug(lcProto) << "iot unbind on device status" << other;
        }
        const bool ok = status == 200;
        const QString err = status == 0 ? tr("no session") : tr("device rejected the change (status %1)").arg(status);
        postToRow(ref, [this, cmd, ok, err](int cameraRow) {
            emit settingApplied(cameraRow, cmd, ok, ok ? QString() : err);
        });
    });
}

void DeviceManager::reboot(int row, int channel)
{
    const QString cmd = QStringLiteral("action:reboot");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit settingApplied(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const bool http = e.rec.transport != QLatin1String("baichuan");
    runHostJob(row, true, p, [this, ref = rowRef(row), cmd, p, channel, http](BcJobSession &bc) {
        bool ok = false;
        bool opened = false;
        QString error;
        if (bc.open()) {
            opened = true;
            // Channel >= 0 goes through that channel's configurator, else the
            // device's.
            quint16 status = 0;
            bc.transact(23, channel, {}, &status);
            ok = status == 200;
            if (!ok)
                error = QStringLiteral("status %1").arg(status);
            bc.close();
        }
        qCDebug(lcProto) << p.host << "reboot channel" << channel << "ok" << ok << error;
        postToRow(ref, [this, cmd, ok, error, opened, http, channel](int row) {
            // The host goes down: the next request logs in afresh rather
            // than waiting on the old connection.
            if (ok && channel < 0)
                invalidateControlSession(m_entries.at(row).rec.id, true);
            if (!opened && http && channel < 0) {
                applySetting(row, QStringLiteral("Reboot"), {});
                return;
            }
            emit settingApplied(row, cmd, ok,
                                opened ? error : QStringLiteral("couldn't open Baichuan session"));
        });
    });
}

void DeviceManager::restoreDevice(int row, bool keepPassword)
{
    const QString cmd = QStringLiteral("action:restore");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit settingApplied(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const qint64 hostId = e.rec.id;
    runHostJob(row, true, p, [this, ref = rowRef(row), cmd, p, keepPassword, hostId](BcJobSession &bc) {
        bool ok = false;
        QString error;
        if (!bc.open()) {
            error = QStringLiteral("couldn't open Baichuan session");
        } else {
            quint16 status = 0;
            bc.transact(99, -1, bcfeatures::buildRestore(keepPassword), &status);
            // A disconnect or timeout (no reply: status 0) continues as if it
            // worked. Done even when it couldn't connect; ours (a declared
            // deviation) reports a restore that never went out as failed.
            ok = status == 200 || (status == 0 && bc.requestSent());
            if (!ok)
                error = status ? QStringLiteral("status %1").arg(status)
                               : QStringLiteral("couldn't open Baichuan session");
            bc.close();
        }
        qCDebug(lcProto) << p.host << "restore keepPassword" << keepPassword << "ok" << ok << error;
        postToRow(ref, [this, cmd, ok, error, keepPassword, hostId](int row) {
            if (ok && !keepPassword)
                markHostFactoryReset(hostId);
            else if (ok) // it restarts: log in afresh
                invalidateControlSession(hostId, true);
            emit settingApplied(row, cmd, ok, error);
        });
    });
}

void DeviceManager::markHostFactoryReset(qint64 hostId)
{
    // A blank password can't go to the keyring, so mark the host as needing
    // credentials: nothing logs in with the old ones.
    dropHostCovers(hostId);
    dropNativeSessions(hostId);
    for (int i = 0; i < m_entries.size(); ++i)
        if (m_entries[i].rec.id == hostId)
            m_entries[i].rec.username = QStringLiteral("admin");
    const int first = rowForHostId(hostId);
    if (first >= 0)
        m_db->updateHost(m_entries.at(first).rec);
    Validation v;
    v.status = tr("factory reset: set the device up again, then update its credentials");
    v.problem = Problem::Auth;
    applyValidation(hostId, v);
}

static bool alertCmds(const QString &kind, quint32 &getCmd, quint32 &setCmd)
{
    if (kind == QLatin1String("email")) { getCmd = 217; setCmd = 216; return true; }
    if (kind == QLatin1String("ftp")) { getCmd = 70; setCmd = 71; return true; }
    return false;
}

void DeviceManager::fetchAlerts(int row)
{
    // pageRead's scope and description are this call's alone: taken before
    // anything is emitted, so a read a handler asks for doesn't inherit them.
    const QString scope = std::exchange(m_readScope, QString());
    const QVariantMap readDesc = std::exchange(m_readDesc, QVariantMap());
    if (row < 0 || row >= m_entries.size()) {
        emit alertsLoaded(row, {});
        return;
    }
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit alertsLoaded(row, {});
        return;
    }
    // On the host's shared control session, as fetchFeature.
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    const int ch = e.channel;
    const bool baichuanHost = e.rec.transport == QLatin1String("baichuan");
    runSharedRead(e.rec.id, session, [this, ref = rowRef(row), session, ch, baichuanHost, desc = readDesc] {
        QVariantMap m;
        ReadAttempt attempt;
        attempt.baichuanHost = baichuanHost;
        BcLease bc(session);
        attempt.opened = bc.open();
        attempt.openFailure = bc.lastFailure();
        attempt.loginSent = bc.loginSent();
        if (attempt.opened) {
            const int email = bc.readEnable(217, ch);
            const int ftp = bc.readEnable(70, ch);
            attempt.readSent = true;
            noteLeaseOutcome(attempt, bc);
            bc.close();
            m[QStringLiteral("ok")] = (email >= 0 || ftp >= 0);
            m[QStringLiteral("email")] = email;
            m[QStringLiteral("ftp")] = ftp;
        } else {
            m[QStringLiteral("ok")] = false;
        }
        const bool unreachable = !m.value(QStringLiteral("ok")).toBool() && readUnreachable(attempt);
        postToRow(ref, [this, m, desc, unreachable](int row) {
            emit alertsLoaded(row, m);
            if (!desc.isEmpty())
                emit pageReadDone(row, desc, unreachable);
        });
    }, scope);
}

QString DeviceManager::mdZoneBits(const QString &valueTable, int cells) const
{
    const QByteArray raw = QByteArray::fromBase64(valueTable.toLatin1());
    QString out;
    out.reserve(cells);
    for (int i = 0; i < cells; ++i) {
        const int byte = i / 8;
        const bool on = byte < raw.size()
                        && ((static_cast<quint8>(raw[byte]) >> (7 - (i % 8))) & 1);
        out += on ? QLatin1Char('1') : QLatin1Char('0');
    }
    return out;
}

QString DeviceManager::mdZoneTable(const QString &bits) const
{
    const int cells = bits.size();
    QByteArray raw((cells + 7) / 8, '\0');
    for (int i = 0; i < cells; ++i)
        if (bits.at(i) == QLatin1Char('1'))
            raw[i / 8] = static_cast<char>(static_cast<quint8>(raw[i / 8])
                                           | (1 << (7 - (i % 8))));
    return QString::fromLatin1(raw.toBase64());
}

void DeviceManager::setAlertEnable(int row, const QString &kind, bool enable)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit settingApplied(row, kind, false, tr("requires an administrator account"));
        return;
    }
    quint32 getCmd = 0, setCmd = 0;
    if (!alertCmds(kind, getCmd, setCmd))
        return;
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int ch = e.channel;
    runHostJob(row, true, p, [this, ref = rowRef(row), p, ch, kind, getCmd, setCmd, enable](BcJobSession &bc) {
        const bool ok = bc.open() && bc.writeEnable(getCmd, setCmd, ch, enable);
        bc.close();
        postToRow(ref, [this, kind, ok, enable](int row) {
            emit settingApplied(row, kind, ok,
                                ok ? QString() : tr("couldn't reach the device"));
        });
    });
}



void DeviceManager::fetchBcConfig(int row, int cmdId, const QString &reqBody, int lens)
{
    // pageRead's scope and description are this call's alone: taken before
    // anything is emitted, so a read a handler asks for doesn't inherit them.
    const QString scope = std::exchange(m_readScope, QString());
    const QVariantMap readDesc = std::exchange(m_readDesc, QVariantMap());
    if (row < 0 || row >= m_entries.size()) {
        emit bcConfigLoaded(row, cmdId, {}, lens);
        return;
    }
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit bcConfigLoaded(row, cmdId, {}, lens);
        return;
    }
    // The host's shared control session (one login for a page's reads), as
    // fetchFeature; the request bytes are unchanged (BcRpc).
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    const QString hostAddr = e.rec.addr;
    const int subChannel = e.caps.lensCount > 1 ? lens : -1;
    const int ch = e.channel;
    const bool isBaichuan = e.rec.transport == QLatin1String("baichuan");
    const QByteArray body = reqBody.toUtf8();
    runSharedRead(e.rec.id, session, [this, ref = rowRef(row), cmdId, session, hostAddr, subChannel, ch, body,
                                      isBaichuan, lens, desc = readDesc] {
        QVariantMap m;
        bcsettings::Result structured;
        const bcsettings::Schema *schema = bcsettings::schemaFor(static_cast<quint32>(cmdId));
        ReadAttempt attempt;
        attempt.baichuanHost = isBaichuan;
        BcLease bc(session, subChannel);
        attempt.opened = bc.open();
        attempt.openFailure = bc.lastFailure();
        attempt.loginSent = bc.loginSent();
        if (attempt.opened) {
            attempt.readSent = true;
            if (schema && body.isEmpty()) {
                structured = bc.getConfig(*schema, ch);
                m = structured.fields;
            } else if (!schema) {
                // Commands without a schema (FloodlightTask 289, say) keep the
                // flat read: there is nothing to parse into `structured`, and
                // leaving m empty blanked their settings section.
                m = bc.getConfigFlat(static_cast<quint32>(cmdId), ch, body);
            } else {
                // AI detection GETs carry a type-specific request body and use
                // the same schema with a caller-supplied request body.
                quint16 status = 0;
                const QByteArray xml = bc.transact(static_cast<quint32>(cmdId), ch, body, &status);
                structured = bcsettings::parse(xml, status, *schema);
                m = structured.fields;
            }
            noteLeaseOutcome(attempt, bc);
            bc.close();
        } else if (schema) {
            structured.transport = true;
            structured.error = QStringLiteral("couldn't open Baichuan session");
        }
        if (isBaichuan) {
            if (structured.ok) {
                qCDebug(lcProto) << hostAddr << "Baichuan settings received: cmd" << cmdId
                                << "channel" << ch << "status" << structured.status
                                << "fields" << structured.fields
                                << "unknownFields" << structured.unknownFields.keys();
            } else {
                qCWarning(lcProto) << hostAddr << "Baichuan settings failed: cmd" << cmdId
                                   << "channel" << ch << "transport" << structured.transport
                                   << "protocol" << structured.protocol << "status"
                                   << structured.status << structured.error;
            }
        }
        const bool unreachable = m.isEmpty() && readUnreachable(attempt);
        postToRowAlways(ref, [this, ref, cmdId, m, structured, isBaichuan, lens, unreachable, desc](int row) {
            // A Baichuan-only host learns its name from device info. HTTP
            // hosts already have one from GetDevInfo; never rename those.
            // The host is the one the request went to, found by its id: the
            // row it had then may belong to another host by now.
            if (isBaichuan && cmdId == 80 && m.contains(QStringLiteral("name")))
                renameBaichuanHost(ref.hostId, m.value(QStringLiteral("name")).toString().trimmed());
            if (row < 0)
                return; // the camera is gone
            emit bcConfigLoaded(row, cmdId, m, lens);
            if (structured.status != 0 || !structured.error.isEmpty())
                emit bcSettingsLoaded(row, cmdId, structured.ok, structured.transport,
                                      structured.protocol, structured.status,
                                      structured.fields, structured.unknownFields);
            if (!desc.isEmpty())
                emit pageReadDone(row, desc, unreachable);
        });
    }, scope);
}

// Names a host and its cameras after the device's own name (cmd 80), and
// stores it. A camera row still showing the old host name or the address
// takes the new name too.
void DeviceManager::renameBaichuanHost(qint64 hostId, const QString &name)
{
    const int first = rowForHostId(hostId);
    if (name.isEmpty() || first < 0)
        return;
    const QString oldName = m_entries.at(first).rec.name;
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).rec.id != hostId)
            continue;
        if (m_entries.at(i).chanName.isEmpty() || m_entries.at(i).chanName == oldName
            || m_entries.at(i).chanName == m_entries.at(i).rec.addr)
            m_entries[i].chanName = name;
        m_entries[i].rec.name = name;
    }
    m_db->updateHost(m_entries.at(first).rec);
    emit dataChanged(index(0), index(m_entries.size() - 1));
}

void DeviceManager::writeAlarmAreas(int row, int detectTypes, int width, int height,
                                    const QString &bits, int lens)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const QString label = QStringLiteral("Set345");
    if (!e.isAdmin) {
        emit settingApplied(row, label, false, tr("requires an administrator account"));
        return;
    }
    const QByteArray body = bcsettings::alarmAreasXml(e.channel, detectTypes, width, height, bits);
    if (body.isEmpty()) {
        emit settingApplied(row, label, false, tr("invalid detection area"));
        return;
    }
    emit settingStarted(row, label);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    p.subChannel = e.caps.lensCount > 1 ? lens : -1;
    const int ch = e.channel;
    runHostJob(row, true, p, [this, ref = rowRef(row), p, ch, body, label](BcJobSession &bc) {
        bool ok = false;
        QString error;
        if (!bc.open()) {
            error = QStringLiteral("couldn't open Baichuan session");
        } else {
            quint16 status = 0;
            bc.transact(345, ch, body, &status);
            ok = status == 200 || status == 201 || status == 300;
            if (!ok)
                error = QStringLiteral("device rejected the detection areas (status %1)").arg(status);
        }
        bc.close();
        postToRow(ref, [this, label, ok, error](int row) { emit settingApplied(row, label, ok, error); });
    });
}

void DeviceManager::writeBcConfig(int row, int getCmd, int setCmd, const QVariantMap &changes,
                                  const QString &reqBody, int lens)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    const QString label = QStringLiteral("Set%1").arg(setCmd);
    if (!e.isAdmin) {
        emit settingApplied(row, label, false, tr("requires an administrator account"));
        return;
    }
    emit settingStarted(row, label);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    p.subChannel = e.caps.lensCount > 1 ? lens : -1;
    const int ch = e.channel;
    const QByteArray body = reqBody.toUtf8();
    runHostJob(row, true, p, [this, ref = rowRef(row), getCmd, setCmd, p, ch, changes, body, label](BcJobSession &bc) {
            const bcsettings::Schema *known =
                bcsettings::schemaFor(static_cast<quint32>(getCmd));
            bcsettings::WriteResult result;
            if (!known) {
                result.protocol = true;
                result.error = QStringLiteral("unsupported Baichuan settings command");
            } else if (!bc.open()) {
                switch (bc.lastFailure()) {
                case BaichuanControl::FailureKind::Auth:
                    result.auth = true;
                    result.error = QStringLiteral("invalid Baichuan username or password");
                    break;
                case BaichuanControl::FailureKind::Locked:
                    result.locked = true;
                    result.error = QStringLiteral("Baichuan login is locked");
                    break;
                case BaichuanControl::FailureKind::Denied:
                    result.auth = true;
                    result.error = QStringLiteral("Baichuan login denied by the device");
                    break;
                case BaichuanControl::FailureKind::Refused:
                    result.transport = true;
                    result.error = QStringLiteral("the device refused the Baichuan login");
                    break;
                case BaichuanControl::FailureKind::Protocol:
                    result.protocol = true;
                    result.error = QStringLiteral("unexpected Baichuan reply");
                    break;
                default:
                    result.transport = true;
                    result.error = QStringLiteral("couldn't open Baichuan session");
                    break;
                }
            } else {
                result = bc.writeConfig(*known, ch, changes, body);
            }
            bc.close();
            postToRow(ref, [this, label, result](int row) {
                emit settingApplied(row, label, result.ok,
                                    result.ok ? QString() : result.error);
            });
        });
}

namespace {
// Feature values and bodies for the debug log, passwords masked.
QVariantMap maskedFeature(QVariantMap v)
{
    for (auto it = v.begin(); it != v.end(); ++it) {
        // Webhook bot tokens, chat ids and URLs are credentials too.
        if (it.key().contains(QLatin1String("password"), Qt::CaseInsensitive)
            || it.key() == QLatin1String("key") || it.key() == QLatin1String("cert")
            || it.key() == QLatin1String("prompt")
            || it.key() == QLatin1String("botToken") || it.key() == QLatin1String("chatId")
            || it.key() == QLatin1String("webhookUrl") || it.key() == QLatin1String("url")) {
            it.value() = QStringLiteral("***");
        } else if (it.value().typeId() == QMetaType::QVariantList) {
            // The user list: mask each entry's password too.
            QVariantList list = it.value().toList();
            for (QVariant &item : list)
                if (item.typeId() == QMetaType::QVariantMap)
                    item = maskedFeature(item.toMap());
            it.value() = list;
        }
    }
    return v;
}
QByteArray maskedBody(QByteArray b)
{
    // Passwords, an HTTPS certificate's private key and certificate, the
    // file-encryption code hash and hint, and webhook tokens and URLs.
    static const QRegularExpression re(
        QStringLiteral("(<[A-Za-z]*[Pp]assword>|<key>|<prompt>|<cert>|<botToken>|<chatId>|<webhookUrl>|<url>)[^<]*"));
    return QString::fromUtf8(b).replace(re, QStringLiteral("\\1***")).toUtf8();
}
} // namespace

void DeviceManager::fetchFeature(int row, const QString &name, const QVariantMap &args)
{
    // pageRead's scope and description are this call's alone: taken before
    // anything is emitted, so a read a handler asks for doesn't inherit them.
    const QString scope = std::exchange(m_readScope, QString());
    const QVariantMap readDesc = std::exchange(m_readDesc, QVariantMap());
    const bcfeatures::Feature *f = bcfeatures::find(name);
    if (!f || row < 0 || row >= m_entries.size()) {
        emit featureLoaded(row, name, {}, false);
        return;
    }
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit featureLoaded(row, name, {}, false);
        return;
    }
    // The host's shared control session: one login for all of a page's
    // reads, and the abilities (cmd 199), DeviceInfo, channel list (145)
    // and user abilities (151) it already has.
    const std::shared_ptr<BcHostSession> session = controlSessionFor(row);
    const QString loginUser = e.rec.username;
    const QString hostAddr = e.rec.addr;
    const int ch = f->hostScope ? -1 : (f->fixedChannel >= 0 ? f->fixedChannel : e.channel);
    const int camCh = e.channel;
    // args["lens"]: a dual-lens camera's lens, sent as the Extension
    // <subChannel>; echoed back as value["@lens"].
    const int lens = e.caps.lensCount > 1 ? args.value(QStringLiteral("lens"), -1).toInt() : -1;
    // isDoorbellDevice's model fallback, on a lone camera's own model.
    const bool doorbellModel = e.rec.kind == QLatin1String("camera")
                               && bcfeatures::isDoorbellModel(e.rec.model);
    const QByteArray query = f->query ? f->query(ch, args) : QByteArray();
    const bool baichuanHost = e.rec.transport == QLatin1String("baichuan");
    runSharedRead(e.rec.id, session, [this, ref = rowRef(row), name, f, session, loginUser, hostAddr, ch, camCh, query, args,
                             doorbellModel, lens, baichuanHost, desc = readDesc] {
        QVariantMap value;
        quint16 status = 0;
        ReadAttempt attempt;
        attempt.baichuanHost = baichuanHost;
        BcLease bc(session, lens);
        attempt.opened = bc.open();
        attempt.openFailure = bc.lastFailure();
        attempt.loginSent = bc.loginSent();
        if (attempt.opened) {
            // A fixed-channel feature on an NVR / hub needs that channel's
            // cmd-145 <streamSupport>: the list is only pushed, so read it
            // before any RPC.
            int externStream = 0;
            if (f->fixedChannel >= 0 && (f->supported || f->range)) {
                const int t = bcfeatures::deviceTypeCode(bc.deviceType());
                if (t == 1 || t == 3 || t == 5 || t == 8 || t == 13) {
                    const auto chanList = BaichuanControl::parseChannelInfoList(bc.channelList(2000));
                    for (const auto &s : chanList)
                        if (s.channel == ch)
                            externStream = s.streamSupport.contains(QLatin1String("externStream"), Qt::CaseInsensitive) ? 1 : 0;
                }
            }
            // The support check first, on the cmd-199 Support item for this
            // channel (a lone camera may number its one item differently).
            // Host-scope features check the host leaves instead, with the
            // login DeviceInfo <type> added.
            bool supported = true;
            QHash<QString, int> host;
            const QHash<QString, int> *ability = nullptr;
            if (f->supported || f->range) {
                attempt.abilityAsked = true;
                const auto support = bc.abilities();
                attempt.abilityStatus = support->status;
                if (ch >= 0) {
                    const auto &items = support->items;
                    auto it = items.constFind(ch);
                    if (it == items.cend() && items.size() == 1)
                        it = items.cbegin();
                    if (it != items.cend()) {
                        host = *it;
                        ability = &host;
                    }
                    if (f->fixedChannel >= 0) {
                        auto cam = items.constFind(camCh);
                        if (cam == items.cend() && items.size() == 1)
                            cam = items.cbegin();
                        if (cam != items.cend())
                            for (auto c = cam->cbegin(); c != cam->cend(); ++c)
                                host.insert(QStringLiteral("cam.") + c.key(), c.value());
                        host.insert(bcfeatures::kExternStreamKey, externStream);
                        ability = &host;
                    }
                    // Some channel features gate on host-wide abilities.
                    const auto &hostLeaves = support->host;
                    for (auto h = hostLeaves.cbegin(); h != hostLeaves.cend(); ++h)
                        host.insert(QStringLiteral("host.") + h.key(), h.value());
                    host.insert(bcfeatures::kDeviceTypeKey, bcfeatures::deviceTypeCode(bc.deviceType()));
                    host.insert(bcfeatures::kUserVerKey, bc.userVer());
                    host.insert(bcfeatures::kSdCardKey, bc.sdCard() ? 1 : 0);
                    host.insert(bcfeatures::kDiskNumKey, bc.diskNum());
                    host.insert(bcfeatures::kIoInPortsKey, bc.ioInputPorts());
                    host.insert(bcfeatures::kBinoTypeKey, bc.binoType());
                    host.insert(bcfeatures::kOsKey, bc.operatingSystem());
                    host.insert(bcfeatures::kChannelNumKey, bc.channelNum());
                    host.insert(bcfeatures::kAuthTypeKey, bc.authType());
                    host.insert(bcfeatures::kAuthModeKey, bc.authMode());
                    host.insert(bcfeatures::kBatteryDeviceKey, bc.supportBatteryDevice());
                    if (doorbellModel)
                        host.insert(bcfeatures::kDoorbellModelKey, 1);
                    // A repeater may list no cmd-199 record at all; its
                    // gate is the login device type alone.
                    if (ability == nullptr && (!hostLeaves.isEmpty() || f->supported == &bcfeatures::repeaterSupported))
                        ability = &host;
                } else {
                    host = support->host;
                    // Each channel's leaves too, as "ch<N>.<tag>", for host
                    // pages that check per channel (hub camera reboot).
                    const auto &chItems = support->items;
                    for (auto c = chItems.cbegin(); c != chItems.cend(); ++c)
                        for (auto l = c->cbegin(); l != c->cend(); ++l)
                            host.insert(QStringLiteral("ch%1.").arg(c.key()) + l.key(), l.value());
                    host.insert(bcfeatures::kDeviceTypeKey, bcfeatures::deviceTypeCode(bc.deviceType()));
                    host.insert(bcfeatures::kUserVerKey, bc.userVer());
                    host.insert(bcfeatures::kSdCardKey, bc.sdCard() ? 1 : 0);
                    host.insert(bcfeatures::kDiskNumKey, bc.diskNum());
                    host.insert(bcfeatures::kIoInPortsKey, bc.ioInputPorts());
                    host.insert(bcfeatures::kBinoTypeKey, bc.binoType());
                    host.insert(bcfeatures::kOsKey, bc.operatingSystem());
                    host.insert(bcfeatures::kChannelNumKey, bc.channelNum());
                    host.insert(bcfeatures::kAuthTypeKey, bc.authType());
                    host.insert(bcfeatures::kAuthModeKey, bc.authMode());
                    host.insert(bcfeatures::kBatteryDeviceKey, bc.supportBatteryDevice());
                    ability = &host;
                }
                if (f->userAbility) {
                    const QByteArray user = bc.userAbility(loginUser, bcfeatures::userAbilityExtension(loginUser));
                    bcfeatures::addUserAbility(host, bcfeatures::parseUserAbility(user), ch);
                    if (ability == nullptr)
                        ability = &host;
                }
                if (f->supported)
                    supported = f->supported(ability);
            }
            if (supported && f->getCommand == 0) {
                // Ability-only: the range is the whole answer.
                value.insert(QStringLiteral("ok"), true);
                if (f->range)
                    value.insert(QStringLiteral("range"), f->range(ability));
            } else if (supported) {
                QVariantMap extArgs = args;
                extArgs.insert(QStringLiteral("@loginUser"), loginUser);
                attempt.readSent = true;
                const QByteArray xml = f->extension
                                           ? bc.transactExt(f->getCommand, ch, query, f->extension(ch, extArgs), &status)
                                           : bc.transact(f->getCommand, ch, query, &status);
                // 300 carries a full reply too (cmd 730's encode table on an
                // RLN8-410); parse rejects bodies that aren't the feature's.
                if (status == 200 || status == 300)
                    value = f->parse(xml);
                if (!value.isEmpty() && f->range)
                    value.insert(QStringLiteral("range"), f->range(ability));
                // The online-time tip branches on the ability, not on whether
                // this read worked: keep "supported" and flag the failure.
                if (value.isEmpty() && name == QLatin1String("previewReplayLimit"))
                    value.insert(QStringLiteral("readFailed"), true);
            }
            // A request that timed out fails alone on the shared session:
            // offer Retry rather than taking the feature for unsupported.
            noteLeaseOutcome(attempt, bc);
        }
        if (lens >= 0 && !value.isEmpty())
            value.insert(QStringLiteral("@lens"), lens);
        // Only a read that brought nothing back can count as unreachable
        // (the online-time tip's "readFailed" value is an answer).
        const bool unreachable = value.isEmpty() && readUnreachable(attempt);
        qCDebug(lcProto) << hostAddr << "feature" << name << "channel" << ch << "status" << status
                         << "value" << maskedFeature(value) << (unreachable ? "(unreachable)" : "");
        postToRow(ref, [this, name, value, unreachable, desc](int row) {
            emit featureLoaded(row, name, value, !value.isEmpty());
            if (!desc.isEmpty())
                emit pageReadDone(row, desc, unreachable);
        });
    }, scope);
}

void DeviceManager::pageRead(const QString &scope, int row, const QVariantMap &read)
{
    QVariantMap desc = read;
    desc.insert(QStringLiteral("scope"), scope);
    if (row >= 0 && row < m_entries.size()) {
        desc.insert(QStringLiteral("hostId"), m_entries.at(row).rec.id);
        desc.insert(QStringLiteral("channel"), m_entries.at(row).channel);
    }
    // Each fetch below takes (and clears) these first thing.
    m_readScope = scope;
    m_readDesc = desc;
    const QString kind = read.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("feature"))
        fetchFeature(row, read.value(QStringLiteral("name")).toString(),
                     read.value(QStringLiteral("args")).toMap());
    else if (kind == QLatin1String("bc"))
        fetchBcConfig(row, read.value(QStringLiteral("cmdId")).toInt(),
                      read.value(QStringLiteral("reqBody")).toString(),
                      read.value(QStringLiteral("lens"), -1).toInt());
    else if (kind == QLatin1String("alerts"))
        fetchAlerts(row);
    else if (kind == QLatin1String("ports"))
        fetchPorts(row);
    // An unknown kind called no fetch: don't leave them for the next one.
    m_readScope.clear();
    m_readDesc.clear();
}

void DeviceManager::writeFeature(int row, const QString &name, const QVariantMap &wanted)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const QString label = QStringLiteral("feature:%1").arg(name);
    const bcfeatures::Feature *f = bcfeatures::find(name);
    const Entry &e = m_entries.at(row);
    if (!f) {
        emit settingApplied(row, label, false, QStringLiteral("unknown feature"));
        return;
    }
    if (f->setCommand == 0) {
        emit settingApplied(row, label, false, QStringLiteral("read-only feature"));
        return;
    }
    // A user who isn't an administrator may still change their own password;
    // the device decides. The light's Wi-Fi page is in every role's template;
    // its writes go out and the device decides.
    if (!e.isAdmin && name != QLatin1String("userCfg") && name != QLatin1String("wifiCfgSet")
        && name != QLatin1String("wifiTest")) {
        emit settingApplied(row, label, false, tr("requires an administrator account"));
        return;
    }
    emit settingStarted(row, label);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const QString loginUser = e.rec.username;
    const QString hostAddr = e.rec.addr;
    int replyTimeoutMs = 12000;
    // A webhook trigger / notification test answers once the device has
    // called the third-party URL: wait as long as the email test does.
    // A hub camera's Wi-Fi test answers after the camera tried the network.
    if (name.startsWith(QLatin1String("webhookTrigger")) || name.startsWith(QLatin1String("webhookTest"))
        || name == QLatin1String("hubIpcWifiTest") || name == QLatin1String("wifiTest"))
        replyTimeoutMs = 30000;
    p.replyTimeoutMs = replyTimeoutMs;
    const int ch = f->hostScope ? -1 : (f->fixedChannel >= 0 ? f->fixedChannel : e.channel);
    // wanted["lens"]: as in fetchFeature.
    const int lens = e.caps.lensCount > 1 ? wanted.value(QStringLiteral("lens"), -1).toInt() : -1;
    if (lens >= 0)
        p.subChannel = lens;
    runHostJob(row, true, p, [this, ref = rowRef(row), name, label, f, loginUser, hostAddr, ch, wanted,
                              lens](BcJobSession &bc) {
        QString error;
        QVariantMap after;
        bool ok = false;
        if (!bc.open()) {
            error = QStringLiteral("couldn't open Baichuan session");
        } else {
            // Start from what the device holds so fields the caller didn't
            // pass (PTZ track masks, logicChannel, …) survive the write.
            quint16 status = 0;
            const QByteArray query = f->query ? f->query(ch, wanted) : QByteArray();
            // The RF alarm's requests carry their own <Extension> (rfId).
            auto send = [&](quint32 cmd, const QByteArray &body, QVariantMap v) {
                v.insert(QStringLiteral("@loginUser"), loginUser);
                return f->extension ? bc.transactExt(cmd, ch, body, f->extension(ch, v), &status)
                                    : bc.transact(cmd, ch, body, &status);
            };
            // A write-only feature (no read command, e.g. chPassword) sends
            // the caller's value as it is.
            const QVariantMap before = f->getCommand ? f->parse(send(f->getCommand, query, wanted)) : QVariantMap();
            QVariantMap merged = before;
            for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it)
                merged.insert(it.key(), it.value());
            const QList<QByteArray> parts = f->buildParts ? f->buildParts(ch < 0 ? 0 : ch, merged)
                                                          : QList<QByteArray>{f->build(ch < 0 ? 0 : ch, merged)};
            QByteArray body;
            // Without the current streams the save would be an empty one: the
            // camera is offline, or restarting after a resolution change.
            const bool noStreams = name == QLatin1String("encodeCfg")
                                   && !merged.value(QStringLiteral("mainStream/present")).toBool();
            for (const QByteArray &part : parts) {
                if (noStreams)
                    break;
                body += part;
                status = 0;
                send(f->setCommand, part, merged);
                if (status != 200 && status != 201 && status != 300)
                    break;
            }
            if (noStreams) {
                error = tr("the camera isn't answering; it may be restarting. Try again in a minute");
            } else if (status != 200 && status != 201 && status != 300) {
                // (the reply's response code) 401 on the person blur writes.
                if (name == QLatin1String("humanBlur") && status == 401)
                    error = tr("Unavailable while High Frame Rate is active.");
                else
                    error = QStringLiteral("device rejected the change (status %1)").arg(status);
            } else if (f->getCommand == 0) {
                ok = true;
            } else {
                // After a format the disks are read again up to 4 times, 4 s
                // apart, until a read succeeds.
                const int reads = name == QLatin1String("storage") ? 4 : 1;
                for (int i = 0; i < reads; ++i) {
                    if (i > 0)
                        QThread::msleep(4000);
                    status = 0;
                    after = f->parse(send(f->getCommand, query, wanted));
                    if (!after.isEmpty())
                        break;
                }
                // A camera restarts for a new resolution, often before this
                // read. The settings page reads it again once it's back.
                if (name == QLatin1String("encodeCfg"))
                    after = bcfeatures::encodeReadBack(wanted, merged, after);
                ok = bcfeatures::readBackMatches(name, wanted, after)
                     && !(name == QLatin1String("encodeCfg")
                          && bcfeatures::encodeSizeIgnored(wanted, before, after));
                if (!ok)
                    error = tr("the camera didn't keep the new setting");
            }
            qCDebug(lcProto) << hostAddr << "feature write" << name << "channel" << ch << "ok" << ok
                             << "wanted" << maskedFeature(wanted) << "sent" << maskedBody(body)
                             << "now" << maskedFeature(after);
        }
        postToRow(ref, [this, name, label, ok, error, after, lens](int row) {
            if (!after.isEmpty()) {
                QVariantMap a = after;
                if (lens >= 0)
                    a.insert(QStringLiteral("@lens"), lens);
                emit featureLoaded(row, name, a, true);
            }
            emit settingApplied(row, label, ok, error);
        });
    });
}

// The email and FTP pages' Test buttons: the page's current, possibly
// unsaved, settings are sent (email cmd 141, FTP cmd 194) at host scope, with
// up to 30 s for the result.
void DeviceManager::testFeature(int row, const QString &name, const QVariantMap &values)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const bool email = name == QLatin1String("email");
    if (!email && name != QLatin1String("ftp")) {
        emit featureTested(row, name, {{QStringLiteral("ok"), false}});
        return;
    }
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit featureTested(row, name, {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("requires an administrator account")}});
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    p.replyTimeoutMs = 30000;
    runHostJob(row, true, p, [this, ref = rowRef(row), name, p, email, values](BcJobSession &bc) {
        QVariantMap result;
        if (!bc.open()) {
            result.insert(QStringLiteral("error"), QStringLiteral("couldn't open Baichuan session"));
        } else {
            // Start from the saved config so fields the page doesn't show survive.
            quint16 status = 0;
            const bcfeatures::Feature *f = bcfeatures::find(name);
            QVariantMap merged = f->parse(bc.transact(f->getCommand, -1, {}, &status));
            for (auto it = values.constBegin(); it != values.constEnd(); ++it)
                merged.insert(it.key(), it.value());
            const QByteArray body = email ? bcfeatures::buildEmailTest(merged) : bcfeatures::buildFtpTest(merged);
            status = 0;
            const QByteArray reply = bc.transact(email ? 141 : 194, -1, body, &status);
            result = email ? bcfeatures::parseEmailTest(reply) : bcfeatures::parseFtpTest(reply);
            result.insert(QStringLiteral("status"), status);
            // The call succeeds when the reply can be read; a failure carries
            // the reply's rspCode (the header status when the body has none)
            // for the error dialog.
            const bool ok = status == 200;
            if (!ok && result.value(QStringLiteral("code")).toInt() == -1)
                result.insert(QStringLiteral("code"), status ? int(status) : 400);
            result.insert(QStringLiteral("ok"), ok);
            bc.close();
        }
        qCDebug(lcProto) << p.host << "feature test" << name << result;
        postToRow(ref, [this, name, result](int row) { emit featureTested(row, name, result); });
    });
}

void DeviceManager::shutdownDevice(int row)
{
    const QString cmd = QStringLiteral("action:shutdown");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit settingApplied(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    runHostJob(row, true, p, [this, ref = rowRef(row), cmd, p](BcJobSession &bc) {
        bool ok = false;
        QString error;
        if (!bc.open()) {
            error = QStringLiteral("couldn't open Baichuan session");
        } else {
            // 0x839, wire cmd 24, header only, host channel.
            quint16 status = 0;
            bc.transact(24, -1, {}, &status);
            ok = status == 200;
            if (!ok)
                error = QStringLiteral("status %1").arg(status);
            bc.close();
        }
        qCDebug(lcProto) << p.host << "shutdown" << ok << error;
        postToRow(ref, [this, cmd, ok, error](int row) {
            if (ok)
                invalidateControlSession(m_entries.at(row).rec.id, true);
            emit settingApplied(row, cmd, ok, error);
        });
    });
}

// The Video Export calls (see BaichuanFeatures' Video Export notes for the
// wire side): wire command and request body per action.
static bool videoExportRequest(const QString &action, const QVariantMap &args, quint32 *cmd, QByteArray *body)
{
    if (action == QLatin1String("usbInfo")) *cmd = 500;
    else if (action == QLatin1String("devices")) *cmd = 281;
    else if (action == QLatin1String("state")) *cmd = 502;
    else if (action == QLatin1String("cancel")) *cmd = 503;
    else if (action == QLatin1String("search")) { *cmd = 533; *body = bcfeatures::buildBackupSearch(args); }
    else if (action == QLatin1String("start")) { *cmd = 501; *body = bcfeatures::buildBackupStart(args); }
    else if (action == QLatin1String("resume")) { *cmd = 539; *body = bcfeatures::buildBackupResume(args); }
    else if (action == QLatin1String("format")) { *cmd = 557; *body = bcfeatures::buildUsbFormat(args); }
    else return false;
    return true;
}

static QVariantMap videoExportReply(const QString &action, const QByteArray &reply)
{
    if (action == QLatin1String("usbInfo")) return bcfeatures::parseUsbDeviceInfo(reply);
    if (action == QLatin1String("devices")) return bcfeatures::parseRecordDeviceList(reply);
    if (action == QLatin1String("state")) return bcfeatures::parseBackupState(reply);
    if (action == QLatin1String("search")) return bcfeatures::parseBackupSearchResult(reply);
    return {};
}

void DeviceManager::videoExport(int row, const QString &action, const QVariantMap &args)
{
    if (row < 0 || row >= m_entries.size())
        return;
    quint32 cmd = 0;
    QByteArray body;
    if (!videoExportRequest(action, args, &cmd, &body)) {
        emit videoExportDone(row, action, {{QStringLiteral("ok"), false}});
        return;
    }
    const Entry &e = m_entries.at(row);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    p.replyTimeoutMs = 30000;
    // Starting, resuming or cancelling a backup and formatting the USB disk
    // go through the write queue; the queries are reads.
    static const QStringList kVideoExportWrites = {QStringLiteral("start"), QStringLiteral("resume"),
                                                   QStringLiteral("cancel"), QStringLiteral("format")};
    runHostJob(row, kVideoExportWrites.contains(action), p, [this, ref = rowRef(row), action, cmd, body, p](BcJobSession &bc) {
        QVariantMap result;
        if (!bc.open()) {
            result.insert(QStringLiteral("error"), QStringLiteral("couldn't open Baichuan session"));
        } else {
            quint16 status = 0;
            const QByteArray reply = bc.transact(cmd, -1, body, &status);
            result = videoExportReply(action, reply);
            result.insert(QStringLiteral("status"), status);
            result.insert(QStringLiteral("ok"), status == 200);
            bc.close();
        }
        qCDebug(lcProto) << p.host << "video export" << action << result.value(QStringLiteral("ok"))
                         << result.value(QStringLiteral("status"));
        postToRow(ref, [this, action, result](int row) { emit videoExportDone(row, action, result); });
    });
}

void DeviceManager::timeLapse(int row, const QString &action, const QVariantMap &args)
{
    if (row < 0 || row >= m_entries.size())
        return;
    static const QStringList kActions = {
        QStringLiteral("tasks"),      QStringLiteral("dates"),      QStringLiteral("videoFiles"),
        QStringLiteral("photos"),     QStringLiteral("photoCount"), QStringLiteral("fetch"),
        QStringLiteral("cover"),      QStringLiteral("deleteTask"), QStringLiteral("deleteFiles"),
        QStringLiteral("decrypt"),    QStringLiteral("usbInfo"),    QStringLiteral("exportUsb")};
    if (!kActions.contains(action)) {
        emit timeLapseDone(row, action, {{QStringLiteral("ok"), false}});
        return;
    }
    const Entry &e = m_entries.at(row);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int ch = e.channel;
    const QString uid = e.uid;
    std::shared_ptr<std::atomic<bool>> stop;
    if (action == QLatin1String("fetch")) {
        if (m_tlFetchStop)
            m_tlFetchStop->store(true);
        stop = std::make_shared<std::atomic<bool>>(false);
        m_tlFetchStop = stop;
        m_tlFetchHostId = e.rec.id;
    }
    // Deleting and exporting change the device: the write queue. The rest
    // (lists, downloads, the decryption check) are reads.
    static const QStringList kTimeLapseWrites = {QStringLiteral("deleteTask"), QStringLiteral("deleteFiles"),
                                                 QStringLiteral("exportUsb")};
    // A session of its own for the file downloads (long, large) and the
    // file searches (323-325, a device handle that must not outlive them).
    static const QStringList kTimeLapseOwn = {QStringLiteral("fetch"), QStringLiteral("videoFiles"), QStringLiteral("photos"),
                                              QStringLiteral("photoCount")};
    const auto run = [this, ref = rowRef(row), action, args, host = p.host, ch, uid, stop](
                         BcRpc &bc, BaichuanControl *own, bool opened) {
        QVariantMap result;
        auto progress = [this, ref](const QString &id, qint64 bytes, qint64 total) {
            postToRow(ref, [this, id, bytes, total](int row) {
                emit timeLapseProgress(row, id, bytes, total);
            });
        };
        if (!opened) {
            result.insert(QStringLiteral("error"), QStringLiteral("couldn't open Baichuan session"));
            result.insert(QStringLiteral("ok"), false);
        } else {
            result = timeLapseRun(bc, own, action, args, ch, uid, stop.get(), progress);
        }
        // The caller's tag, to match a result to its request.
        if (args.contains(QStringLiteral("tag")))
            result.insert(QStringLiteral("tag"), args.value(QStringLiteral("tag")));
        qCDebug(lcProto) << host << "time lapse" << action << "channel" << ch
                         << result.value(QStringLiteral("status"));
        postToRow(ref, [this, action, result](int row) { emit timeLapseDone(row, action, result); });
    };
    if (kTimeLapseOwn.contains(action)) {
        runRead(e.rec.id, [run, p] {
            BaichuanControl bc(p);
            const bool opened = bc.open();
            run(bc, &bc, opened);
        });
    } else {
        runHostJob(row, kTimeLapseWrites.contains(action), p, [run](BcJobSession &bc) {
            const bool opened = bc.open();
            run(bc, nullptr, opened);
        });
    }
}

// The worker side of timeLapse(): one open session, the calls in order.
// `own`: the same session when it is the job's own, for the downloads.
QVariantMap DeviceManager::timeLapseRun(BcRpc &bc, BaichuanControl *own, const QString &action,
                                        const QVariantMap &args, int ch, const QString &uid,
                                        const std::atomic<bool> *stop,
                                        const std::function<void(const QString &, qint64, qint64)> &progress)
{
    namespace f = bcfeatures;
    QVariantMap result;
    quint16 status = 0;
    const QString taskId = args.value(QStringLiteral("taskId")).toString();
    auto done = [&](QVariantMap r) {
        r.insert(QStringLiteral("status"), status);
        if (!r.contains(QStringLiteral("ok")))
            r.insert(QStringLiteral("ok"), status == 200);
        return r;
    };

    // Channel = the camera's, param.uid = its uid.
    if (action == QLatin1String("tasks"))
        return done(f::parseTimelapseTasks(bc.transact(321, ch, f::buildTimelapseTaskSearch(ch, uid), &status)));

    if (action == QLatin1String("dates")) {
        result = f::parseTimelapseDates(bc.transact(322, ch, f::buildTimelapseDateSearch(ch, uid, taskId), &status));
        result.insert(QStringLiteral("taskId"), taskId);
        return done(result);
    }

    // 323 open, then 324 with the reply's handle and fromWhere while it isn't
    // finished.
    if (action == QLatin1String("videoFiles")) {
        QVariantMap r = f::parseTimelapseFiles(
            bc.transact(323, ch, f::buildTimelapseFileSearch(ch, uid, taskId, true, -1, 0, {}, {}), &status));
        QVariantList files = r.value(QStringLiteral("files")).toList();
        const bool openOk = status == 200;
        for (int i = 0; openOk && i < 64 && !r.value(QStringLiteral("finished")).toBool()
                        && r.value(QStringLiteral("totalNum")).toInt() >= 1
                        && r.value(QStringLiteral("handle")).toInt() >= 0;
             ++i) {
            quint16 st = 0;
            r = f::parseTimelapseFiles(bc.transact(
                324, ch,
                f::buildTimelapseFileSearch(ch, uid, taskId, true, r.value(QStringLiteral("handle")).toInt(),
                                            r.value(QStringLiteral("fromWhere")).toInt(), {}, {}),
                &st));
            const QVariantList more = r.value(QStringLiteral("files")).toList();
            if (st != 200 || more.isEmpty())
                break;
            files += more;
        }
        status = openOk ? 200 : status;
        return done({{QStringLiteral("taskId"), taskId}, {QStringLiteral("files"), files}});
    }

    // Items without an original id or file are dropped.
    if (action == QLatin1String("photos") || action == QLatin1String("photoCount")) {
        QDateTime start, end;
        if (action == QLatin1String("photos")) {
            const QDate day = QDate::fromString(args.value(QStringLiteral("date")).toString(), Qt::ISODate);
            start = QDateTime(day, QTime(0, 0, 0));
            end = QDateTime(day, QTime(23, 59, 59));
        } else {
            start = QDateTime::fromString(args.value(QStringLiteral("start")).toString(), Qt::ISODate);
            end = QDateTime::fromString(args.value(QStringLiteral("end")).toString(), Qt::ISODate);
        }
        const QVariantMap open = f::parseTimelapseFiles(
            bc.transact(323, ch, f::buildTimelapseFileSearch(ch, uid, taskId, false, -1, 0, start, end), &status));
        const int handle = open.value(QStringLiteral("handle")).toInt();
        const int total = open.value(QStringLiteral("totalNum")).toInt();
        if (status != 200)
            return done({{QStringLiteral("taskId"), taskId}});
        QVariantList files;
        const int from = args.value(QStringLiteral("from")).toInt();
        const int count = action == QLatin1String("photos") ? args.value(QStringLiteral("count"), 48).toInt() : 0;
        for (int at = from; files.size() < count && at < total && handle >= 0;) {
            quint16 st = 0;
            const QVariantMap r = f::parseTimelapseFiles(bc.transact(
                324, ch, f::buildTimelapseFileSearch(ch, uid, taskId, false, handle, at, {}, {}), &st));
            const QVariantList got = r.value(QStringLiteral("files")).toList();
            if (st != 200 || got.isEmpty())
                break;
            for (const QVariant &v : got) {
                const QVariantMap o = v.toMap().value(QStringLiteral("original")).toMap();
                if (!o.value(QStringLiteral("id")).toString().isEmpty()
                    && !o.value(QStringLiteral("file")).toString().isEmpty() && files.size() < count)
                    files.append(v);
            }
            at += got.size();
        }
        if (handle >= 0)
            bc.transact(325, ch, f::buildTimelapseFileSearch(ch, uid, QString(), false, handle, 0, {}, {}));
        return done({{QStringLiteral("taskId"), taskId},
                     {QStringLiteral("date"), args.value(QStringLiteral("date"))},
                     {QStringLiteral("from"), from},
                     {QStringLiteral("totalNum"), total},
                     {QStringLiteral("files"), files}});
    }

    // The key for an encrypted file.
    if (action == QLatin1String("decrypt")) {
        const QByteArray reply = bc.transact(
            508, -1,
            f::buildRecDecKey(args.value(QStringLiteral("password")).toString(),
                              args.value(QStringLiteral("fileName")).toString(),
                              args.value(QStringLiteral("type")).toInt()),
            &status);
        result = f::parseRecordPrompt(reply);
        result.insert(QStringLiteral("mismatch"), status == 431);
        return done(result);
    }

    // The USB partitions (500, host), as Video Export reads them.
    if (action == QLatin1String("usbInfo")) {
        result = f::parseUsbDeviceInfo(bc.transact(500, -1, {}, &status));
        return done(result);
    }

    // This channel's tasks {taskId, type} with its uid, to partition partId.
    if (action == QLatin1String("exportUsb")) {
        QVariantList tasks;
        for (const QVariant &v : args.value(QStringLiteral("tasks")).toList()) {
            QVariantMap t = v.toMap();
            t.insert(QStringLiteral("uid"), uid);
            tasks.append(t);
        }
        bc.transact(540, -1, f::buildBackupTimelapse(args.value(QStringLiteral("partId")).toInt(), tasks),
                    &status);
        return done({});
    }

    if (action == QLatin1String("deleteTask")) {
        bc.transact(329, -1, f::buildTimelapseTaskDelete(uid, taskId), &status);
        return done({{QStringLiteral("taskId"), taskId}});
    }

    if (action == QLatin1String("deleteFiles")) {
        bc.transact(330, -1,
                    f::buildTimelapseFileDelete(args.value(QStringLiteral("mp4")).toBool(),
                                                args.value(QStringLiteral("ids")).toStringList()),
                    &status);
        return done({{QStringLiteral("ids"), args.value(QStringLiteral("ids"))}});
    }

    // The reply is a media stream; the first key frame is the cover (saved as
    // an image file).
    if (action == QLatin1String("cover")) {
        const QString fileId = args.value(QStringLiteral("fileId")).toString();
        const QString dst = args.value(QStringLiteral("dst")).toString();
        BcMediaParser parser;
        QImage img;
        parser.onVideo = [&](const BcMediaParser::VideoFrame &v) {
            if (img.isNull() && v.keyFrame)
                img = timelapse::decodeKeyFrame(v);
        };
        QVariantMap prompt;
        bc.transactStream(326, -1, f::buildTimelapseCover(fileId), [&](const BaichuanControl::StreamReply &r) {
            status = r.status;
            if (r.status == 431) {
                prompt = f::parseRecordPrompt(r.xml);
                return false;
            }
            if (r.status != 200)
                return false;
            if (!r.binary.isEmpty())
                parser.append(r.binary);
            return img.isNull();
        }, 30000);
        QVariantMap out{{QStringLiteral("fileId"), fileId}, {QStringLiteral("taskId"), taskId}};
        if (!prompt.isEmpty() || status == 431) {
            out.insert(prompt);
            out.insert(QStringLiteral("encrypted"), true);
            out.insert(QStringLiteral("ok"), false);
            return done(out);
        }
        QDir().mkpath(QFileInfo(dst).absolutePath());
        const bool saved = !img.isNull() && img.save(dst, "JPG", 90);
        out.insert(QStringLiteral("ok"), saved);
        out.insert(QStringLiteral("path"), saved ? dst : QString());
        return done(out);
    }

    // Resume from the partial file's size, done when it reaches the file's
    // size; the executor's first 200 reply starts the transfer, each later
    // one carries data, a 300 (or the size reached) ends it, then needMuxMp4
    // files are muxed and the rest moved into place.
    if (own && action == QLatin1String("fetch")) {
        const QVariantMap dec = args.value(QStringLiteral("decrypt")).toMap();
        if (!dec.isEmpty()) {
            quint16 st = 0;
            bc.transact(508, -1,
                        f::buildRecDecKey(dec.value(QStringLiteral("password")).toString(),
                                          dec.value(QStringLiteral("fileName")).toString(),
                                          dec.value(QStringLiteral("type")).toInt()),
                        &st);
        }
        QVariantList saved;
        bool allOk = true;
        for (const QVariant &fv : args.value(QStringLiteral("files")).toList()) {
            if (stop && stop->load()) {
                allOk = false;
                result.insert(QStringLiteral("cancelled"), true);
                break;
            }
            const QVariantMap file = fv.toMap();
            const QString id = file.value(QStringLiteral("id")).toString();
            const QString dst = file.value(QStringLiteral("dst")).toString();
            const qint64 size = file.value(QStringLiteral("size")).toLongLong();
            const bool mp4 = file.value(QStringLiteral("mp4")).toBool();
            const bool mux = file.value(QStringLiteral("needMux")).toBool();
            const QString part = dst + QStringLiteral(".part");
            QDir().mkpath(QFileInfo(dst).absolutePath());
            QFile out(part);
            if (!out.open(QIODevice::ReadWrite)) {
                allOk = false;
                result.insert(QStringLiteral("error"), out.errorString());
                break;
            }
            qint64 have = out.size();
            out.seek(have);
            bool started = false, finished = size > 0 && have >= size;
            QVariantMap prompt;
            quint16 st = 0;
            if (!finished) {
                own->transactStream(327, -1, f::buildTimelapseDownload(id, have, mp4),
                                  [&](const BaichuanControl::StreamReply &r) {
                    st = r.status;
                    if (r.status == 431) {
                        prompt = f::parseRecordPrompt(r.xml);
                        return false;
                    }
                    if (!started) {
                        started = r.status == 200;
                        return started;
                    }
                    if (r.status == 200 && !r.binary.isEmpty()) {
                        out.write(r.binary);
                        have += r.binary.size();
                        progress(id, have, size);
                    }
                    if (r.status == 300 || (size > 0 && have >= size)) {
                        finished = true;
                        return false;
                    }
                    return r.status == 200;
                }, 30000, stop);
            }
            out.close();
            if (stop && stop->load() && !finished) {
                own->sendOnly(328, -1);
                allOk = false;
                result.insert(QStringLiteral("cancelled"), true);
                break;
            }
            if (st == 431 || !prompt.isEmpty()) {
                result.insert(prompt);
                result.insert(QStringLiteral("encrypted"), true);
                result.insert(QStringLiteral("fileId"), id);
                allOk = false;
                break;
            }
            if (!finished) {
                allOk = false;
                result.insert(QStringLiteral("error"), QStringLiteral("download stopped"));
                result.insert(QStringLiteral("fileId"), id);
                break;
            }
            QFile::remove(dst);
            bool placed = false;
            QString err;
            if (mux)
                placed = timelapse::muxBcMediaToMp4(part, dst, file.value(QStringLiteral("frameRate")).toInt(), &err);
            else
                placed = QFile::rename(part, dst);
            if (!placed) {
                allOk = false;
                result.insert(QStringLiteral("error"), err.isEmpty() ? QStringLiteral("cannot write file") : err);
                result.insert(QStringLiteral("fileId"), id);
                break;
            }
            QFile::remove(part);
            saved.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("path"), dst}});
            progress(id, size, size);
        }
        result.insert(QStringLiteral("taskId"), taskId);
        result.insert(QStringLiteral("saved"), saved);
        result.insert(QStringLiteral("ok"), allOk);
        status = allOk ? 200 : status;
        return done(result);
    }
    return done({{QStringLiteral("ok"), false}});
}

void DeviceManager::timeLapseCancel()
{
    if (m_tlFetchStop)
        m_tlFetchStop->store(true);
}

QString DeviceManager::timeLapseCachePath(int row, const QString &kind, const QString &taskId,
                                          const QString &file) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                  + QStringLiteral("/timelapse/%1-%2/%3/%4").arg(e.rec.id).arg(e.channel).arg(kind, taskId);
    return file.isEmpty() ? dir : dir + QLatin1Char('/') + QFileInfo(file).fileName();
}

qint64 DeviceManager::localFileSize(const QString &path) const
{
    const QFileInfo fi(path);
    return fi.exists() ? fi.size() : 0;
}

void DeviceManager::removeLocalPath(const QString &path)
{
    // Only inside our own time lapse cache.
    const QString root = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/timelapse/");
    const QString abs = QFileInfo(path).absoluteFilePath();
    if (!abs.startsWith(root))
        return;
    QFileInfo(abs).isDir() ? (void)QDir(abs).removeRecursively() : (void)QFile::remove(abs);
}

void DeviceManager::timeLapseSave(int row, const QStringList &sources, const QString &dst)
{
    m_pending.run(&m_featurePool, [this, ref = rowRef(row), sources, dst] {
        QString err;
        bool ok = false;
        QString to = dst.startsWith(QLatin1String("file:")) ? QUrl(dst).toLocalFile() : dst;
        QFile::remove(to);
        if (sources.size() == 1)
            ok = QFile::copy(sources.first(), to);
        else
            ok = timelapse::concatMp4(sources, to, &err);
        const QVariantMap r{{QStringLiteral("ok"), ok}, {QStringLiteral("path"), to}, {QStringLiteral("error"), err}};
        postToRow(ref, [this, r](int row) { emit timeLapseDone(row, QStringLiteral("save"), r); });
    });
}

void DeviceManager::videoExportWatch(int row, bool on)
{
    if (m_backupWatchStop) {
        m_backupWatchStop->store(true);
        m_backupWatchStop.reset();
    }
    if (!on || row < 0 || row >= m_entries.size())
        return;
    auto stop = std::make_shared<std::atomic<bool>>(false);
    m_backupWatchStop = stop;
    const Entry &e = m_entries.at(row);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    runHostJob(row, false, p, [this, ref = rowRef(row), p, stop](BcJobSession &bc) {
        if (!bc.open())
            return;
        // The timer stops once a read says the export isn't running.
        while (!stop->load()) {
            quint16 status = 0;
            if (!bc.isOpen())
                bc.open(); // the connection dropped: log in again
            const QByteArray reply = bc.transact(502, -1, {}, &status);
            if (stop->load())
                break;
            QVariantMap result = bcfeatures::parseBackupState(reply);
            result.insert(QStringLiteral("ok"), status == 200);
            result.insert(QStringLiteral("status"), status);
            postToRow(ref, [this, result](int row) {
                emit videoExportDone(row, QStringLiteral("state"), result);
            });
            if (status == 200 && !result.value(QStringLiteral("isRunning")).toBool())
                break;
            for (int i = 0; i < 10 && !stop->load(); ++i)
                QThread::msleep(100);
        }
        bc.close();
    });
}

QString DeviceManager::nameAt(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    return e.chanName.isEmpty() ? e.rec.name : e.chanName;
}

QString DeviceManager::liveUrl(int row, bool mainStream)
{
    if (row < 0 || row >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(row);
    if (streamAuthStateOfHost(e.rec.id))
        return {}; // the login was refused: no URL to log in with again

    if (e.rec.kind == QLatin1String("stream")) {
        if (e.rec.username.isEmpty() && e.password.isEmpty())
            return e.rec.addr;
        QUrl u(e.rec.addr);
        u.setUserName(e.rec.username);
        u.setPassword(e.password);
        return u.toString(QUrl::FullyEncoded);
    }

    if (!e.primed)
        return {};
    // Sub stream ("Fluent") is h264 on all models; main ("Clear") may be h265.
    const QString codec = (mainStream && !e.mainCodec.isEmpty()) ? e.mainCodec
                                                                 : QStringLiteral("h264");
    return api::rtspUrl(e.rec.addr, e.rec.username, e.password, e.channel, mainStream, codec);
}

QVariantMap DeviceManager::computerTimeSync(const QVariantMap &deviceDst) const
{
    const QLocale loc = QLocale::system();
    const QString timeFmt = loc.timeFormat(QLocale::ShortFormat);
    const bool use24 = !timeFmt.contains(QLatin1Char('a'), Qt::CaseInsensitive);
    return bcfeatures::localTimeSync(QDateTime::currentDateTimeUtc(), QTimeZone::systemTimeZone(), deviceDst,
                                     bcfeatures::boardDateFormat(loc.dateFormat(QLocale::ShortFormat)), use24);
}

QVariantMap DeviceManager::readFileBase64(const QUrl &file, int maxBytes) const
{
    const QString path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    QFile f(path);
    QVariantMap m{{QStringLiteral("ok"), false}, {QStringLiteral("name"), QFileInfo(path).fileName()}};
    if (!f.open(QIODevice::ReadOnly)) {
        m.insert(QStringLiteral("error"), tr("Couldn't read the file."));
        return m;
    }
    if (f.size() > maxBytes) {
        m.insert(QStringLiteral("error"), tr("The file is too large."));
        return m;
    }
    m.insert(QStringLiteral("value"), QString::fromLatin1(f.readAll().toBase64()));
    m.insert(QStringLiteral("ok"), true);
    return m;
}

// The task's Smart AI types are kept only when a rule read for this channel
// has that alarmType (prefix + location); the rest of the types always stay.
QStringList DeviceManager::scheduleEditorTypes(const QStringList &types, const QStringList &smartAiValid) const
{
    QStringList out;
    for (const QString &t : types)
        if (!bcfeatures::isSmartAiScheduleType(t) || smartAiValid.contains(t))
            out << t;
    return bcfeatures::sortScheduleTypes(out);
}

} // namespace rl
