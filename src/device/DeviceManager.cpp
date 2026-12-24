#include "DeviceManager.h"

#include "core/Log.h"
#include "core/Paths.h"
#include "media/ClipExporter.h"
#include "media/StreamPlayer.h"
#include "protocol/BaichuanClient.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanPtz.h"
#include "device/NativePtzLink.h"
#include "protocol/BaichuanRecording.h"
#include "protocol/BaichuanSession.h"
#include "protocol/ReolinkHttpClient.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QRegularExpression>
#include <QSettings>
#include <QSet>
#include <QTcpSocket>
#include <QUrl>
#include <QVariant>
#include <QThread>
#include <QtConcurrent/QtConcurrent>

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

DeviceManager::DeviceManager(Database *db, CredentialStore *credentials, QObject *parent)
    : QAbstractListModel(parent), m_db(db), m_credentials(credentials)
{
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
                                           "protocol error"};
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
        if (e.problem == Problem::Auth || e.problem == Problem::Locked)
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
    connect(this, &DeviceManager::recordingsFailed, this, failed("recording search"));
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
    cancelExport(); // don't hold app exit for a long export; the file is closed properly
    // Native PTZ sessions first: each finishes its current command and drops
    // the rest, so no job outlives this object.
    m_ptzLinks.clear();
    m_pending.waitForFinished();
}

static QString detKey(qint64 hostId, int channel)
{
    return QString::number(hostId) + u':' + QString::number(channel);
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
    }
    fails = 0;

    // Channel-level (NVRs): flip individual cameras that dropped or returned.
    for (auto it = chanOnline.constBegin(); it != chanOnline.constEnd(); ++it) {
        for (int i = 0; i < m_entries.size(); ++i) {
            Entry &e = m_entries[i];
            if (e.rec.id != hostId || e.channel != it.key())
                continue;
            if (e.online != it.value()) {
                e.online = it.value();
                e.status = it.value() ? tr("online") : tr("offline");
                emit dataChanged(index(i), index(i));
                emit connectivityChanged(hostId, e.channel, e.chanName, it.value());
            }
            break;
        }
    }
}

void DeviceManager::setEventsEnabled(bool on)
{
    m_eventsEnabled = on;
    if (!on) // whatever is active when events come back counts as new
        m_lastDetection.clear();
}

void DeviceManager::pollDetections()
{
    if (m_eventsEnabled && !m_pushWarmed)
        warmPushCache();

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

    // Poll each HOST with a SINGLE batched request covering all its online
    // channels — Reolink NVRs are connection-limited, so opening one connection
    // per channel (5+ at once) starves live/playback streams. One connection per
    // host per cycle keeps capacity free.
    struct HostPoll {
        std::shared_ptr<ReolinkHttpClient> client;
        QVector<int> channels;
        QVector<bool> wantAi;
        QVector<QString> names;
    };
    QHash<qint64, HostPoll> byHost;
    QVector<qint64> order;
    for (const Entry &e : m_entries) {
        // Offline entries stay in the poll: that's how we notice recovery.
        if (e.rec.kind == QLatin1String("stream")
            || e.rec.transport == QLatin1String("baichuan") || !e.client)
            continue;
        if (!byHost.contains(e.rec.id)) {
            byHost[e.rec.id] = HostPoll{e.client, {}, {}, {}};
            order.append(e.rec.id);
        }
        HostPoll &hp = byHost[e.rec.id];
        hp.channels.append(e.channel);
        hp.wantAi.append(e.caps.ai);
        hp.names.append(e.chanName);
    }

    for (qint64 hostId : order) {
        const QString key = QString::number(hostId);
        if (m_pollInFlight.value(key, false))
            continue;
        m_pollInFlight[key] = true;
        const HostPoll hp = byHost.value(hostId);

        m_pending.addFuture(QtConcurrent::run([this, hostId, key, hp,
                                               detect = m_eventsEnabled] {
            // Build one ordered batch; remember what each entry maps to.
            struct Item { int channel; bool isAi; };
            QVector<Item> items;
            Json cmds = Json::array();
            for (int i = 0; detect && i < hp.channels.size(); ++i) {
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
            const bool wantStatus = hp.channels.size() > 1;
            if (wantStatus)
                cmds.push_back(api::command(QStringLiteral("GetChannelstatus"), Json::object()));
            else if (!detect) // events off: still one request, to know it's reachable
                cmds.push_back(api::command(QStringLiteral("GetDevInfo"), Json::object()));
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
            QMetaObject::invokeMethod(
                this,
                [this, hostId, key, hp, states, transportOk, chanOnline, detect] {
                    m_pollInFlight[key] = false;
                    applyConnectivity(hostId, transportOk, chanOnline);
                    // Also drops a reply that was in flight when events went off.
                    if (!transportOk || !detect || !m_eventsEnabled)
                        return;
                    for (int i = 0; i < hp.channels.size(); ++i) {
                        const int channel = hp.channels[i];
                        const QString ckey = detKey(hostId, channel);
                        const api::DetectionState st = states.value(channel);
                        const api::DetectionState prev = m_lastDetection.value(ckey);
                        const QString camera = hp.names[i];
                        auto edge = [&](bool now, bool was, const char *type) {
                            if (now && !was)
                                emit detectionEvent(hostId, channel, QString::fromUtf8(type),
                                                    camera);
                        };
                        edge(st.person, prev.person, "person");
                        edge(st.vehicle, prev.vehicle, "vehicle");
                        edge(st.pet, prev.pet, "pet");
                        const bool aiActive = st.person || st.vehicle || st.pet;
                        const bool prevAi = prev.person || prev.vehicle || prev.pet;
                        if (!aiActive)
                            edge(st.motion, prev.motion || prevAi, "motion");
                        m_lastDetection[ckey] = st;
                    }
                },
                Qt::QueuedConnection);
        }));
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
        return e.status;
    case ProblemRole:
        switch (e.problem) {
        case Problem::Connecting: return QStringLiteral("connecting");
        case Problem::Unreachable: return QStringLiteral("unreachable");
        case Problem::Auth: return QStringLiteral("auth");
        case Problem::Locked: return QStringLiteral("locked");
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
        return e.caps.siren;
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
    case HasTalkRole:
        return e.talk;
    case IsAdminRole:
        return e.isAdmin;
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
        {HasTalkRole, "hasTalk"},
        {IsAdminRole, "isAdmin"},
        {BatteryPercentRole, "batteryPercent"},
        {BatteryChargingRole, "batteryCharging"},
        {ProblemRole, "problem"},
        {RotationRole, "rotationOverride"},
        {TransportRole, "transport"},
    };
}

void DeviceManager::testDevice(const QString &addr, const QString &username,
                               const QString &password, bool https, int port)
{
    const int portv = port > 0 ? port : (https ? 443 : 80);
    m_pending.addFuture(QtConcurrent::run([this, addr, username, password, https, portv] {
        if (portv == 9000) {
            const BaichuanSession::LoginResult result =
                BaichuanSession::login(addr, portv, username, password);
            QString problem;
            switch (result.failKind) {
            case BaichuanSession::FailKind::Transport: problem = QStringLiteral("transport"); break;
            case BaichuanSession::FailKind::Auth: problem = QStringLiteral("auth"); break;
            case BaichuanSession::FailKind::Locked: problem = QStringLiteral("locked"); break;
            case BaichuanSession::FailKind::Protocol: problem = QStringLiteral("protocol"); break;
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
        ReolinkHttpClient client(addr, portv, https, username, password);
        const api::BatchResult b =
            client.call(Json::array({api::command(QStringLiteral("GetDevInfo"))}));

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
        switch (client.lastFailKind()) {
        case ReolinkHttpClient::FailKind::Transport: problem = QStringLiteral("transport"); break;
        case ReolinkHttpClient::FailKind::Auth: problem = QStringLiteral("auth"); break;
        case ReolinkHttpClient::FailKind::Locked: problem = QStringLiteral("locked"); break;
        case ReolinkHttpClient::FailKind::Protocol: problem = QStringLiteral("protocol"); break;
        case ReolinkHttpClient::FailKind::None: break;
        }
        if (!ok && problem.isEmpty())
            problem = QStringLiteral("protocol");

        QMetaObject::invokeMethod(
            this,
            [this, ok, message, name, model, problem] {
                emit testDeviceResult(ok, message, name, model, problem);
            },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::reconnect(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const qint64 hostId = m_entries.at(row).rec.id;
    // Reset the backoff — this is the user saying "try NOW".
    m_nextRetryAt.remove(hostId);
    m_retryDelaySecs.remove(hostId);
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].rec.id != hostId)
            continue;
        m_entries[i].status = tr("connecting…");
        m_entries[i].problem = Problem::Connecting;
        emit dataChanged(index(i), index(i));
    }
    validateAsync(hostId);
}

void DeviceManager::updateCredentials(int row, const QString &username, const QString &password)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const qint64 hostId = m_entries.at(row).rec.id;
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
        emit dataChanged(index(i), index(i));
    }
    // A non-empty password is stored to the keyring and used; empty keeps the
    // stored one (username-only fix).
    validateAsync(hostId, password, /*storeNew=*/!password.isEmpty());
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

    validateAsync(rec.id, password, /*storeNew=*/true);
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
    QString keyringError;
    if (!pass.isEmpty() && !m_credentials->store(rec.id, pass, &keyringError))
        postKeyringProblem(keyringError);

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
    // Remove every channel entry belonging to this host.
    for (int i = m_entries.size() - 1; i >= 0; --i) {
        if (m_entries.at(i).rec.id == id) {
            beginRemoveRows({}, i, i);
            m_entries.removeAt(i);
            endRemoveRows();
        }
    }
    m_db->removeHost(id);
    m_credentials->remove(id);
    emit countChanged();
}

int DeviceManager::rowForHostId(qint64 hostId) const
{
    for (int i = 0; i < m_entries.size(); ++i)
        if (m_entries.at(i).rec.id == hostId)
            return i;
    return -1;
}

void DeviceManager::applyValidation(qint64 hostId, const Validation &v)
{
    // Locate the contiguous block of rows for this host.
    int first = rowForHostId(hostId);
    if (first < 0)
        return;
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
        const bool badCredentials = v.problem == Problem::Auth || v.problem == Problem::Locked;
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
        if (changed)
            emit deviceError(rec.addr, v.status);
        // Schedule the recovery probe. Unreachable retries with doubling
        // backoff (15s..300s); Auth/Locked never auto-retry — every rejected
        // login burns the firmware's 10-attempt lockout counter, so recovery
        // there is Reconnect / Update credentials in the sidebar.
        if (v.problem == Problem::Unreachable) {
            const int delay = m_retryDelaySecs.value(hostId, 15);
            m_nextRetryAt[hostId] = QDateTime::currentDateTimeUtc().addSecs(delay);
            m_retryDelaySecs[hostId] = qMin(delay * 2, 300);
        } else {
            m_nextRetryAt.remove(hostId);
            m_retryDelaySecs.remove(hostId);
        }
        return;
    }
    m_nextRetryAt.remove(hostId);
    m_retryDelaySecs.remove(hostId);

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

    // Build the new per-channel entries.
    QVector<Entry> fresh;
    fresh.reserve(v.channels.size());
    for (const ChannelResult &ch : v.channels) {
        Entry e;
        e.rec = rec;
        e.channel = ch.channel;
        e.chanName = ch.name.isEmpty() ? rec.name : ch.name;
        e.online = ch.online;
        e.status = ch.online ? tr("online") : tr("offline");
        e.mainCodec = ch.codec; // may be empty = unknown -> probe
        e.mainSize = ch.mainSize;
        e.subSize = ch.subSize;
        e.uid = ch.uid;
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

    // Replace the old block with the new channel entries.
    beginRemoveRows({}, first, first + oldCount - 1);
    m_entries.remove(first, oldCount);
    endRemoveRows();
    beginInsertRows({}, first, first + fresh.size() - 1);
    for (int j = 0; j < fresh.size(); ++j)
        m_entries.insert(first + j, fresh.at(j));
    endInsertRows();
    emit countChanged();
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

void DeviceManager::validateAsync(qint64 hostId, const QString &newPassword, bool storeNew)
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

    const bool isBaichuan = rec.transport == QLatin1String("baichuan");
    m_pending.addFuture(QtConcurrent::run([this, rec, newPassword, storeNew, isStream,
                                            isBaichuan, hostId] {
        // A failed save used to go unnoticed: the session ran on the typed
        // password and only the next start found nothing saved (issue #49).
        if (storeNew && !newPassword.isEmpty()) {
            QString err;
            if (!m_credentials->store(hostId, newPassword, &err))
                postKeyringProblem(err);
        }

        bool havePassword = false;
        bool keyringDown = false;
        QString keyringError;
        QString password = newPassword;
        if (password.isEmpty())
            password = m_credentials->lookup(hostId, &havePassword, &keyringDown, &keyringError);
        else
            havePassword = true;

        if (keyringDown && !isStream) {
            // Can't read the saved password: don't log in with an empty one
            // (every rejected login counts toward the device's lockout).
            postKeyringProblem(keyringError);
            Validation v;
            v.status = tr("can't read the saved password — keyring unavailable");
            v.problem = Problem::Auth; // needs the user, not a retry loop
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
            const BaichuanSession::LoginResult result =
                BaichuanSession::login(rec.addr, rec.port, rec.username, password);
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
                const bool httpOpen = portOpen(80) || portOpen(443);
                const bool rtspOpen = portOpen(554);
                v.portsLimited = !httpOpen || !rtspOpen;
                qCInfo(lcProto) << rec.addr << "Baichuan NVR: channelNum" << result.device.channelNum
                                << "connected cameras" << v.channels.size() << "http" << httpOpen
                                << "rtsp" << rtspOpen;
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
                v.problem = result.failKind == BaichuanSession::FailKind::Auth
                                ? Problem::Auth
                                : result.failKind == BaichuanSession::FailKind::Locked
                                    ? Problem::Locked
                                    : result.failKind == BaichuanSession::FailKind::Protocol
                                        ? Problem::Protocol
                                        : Problem::Unreachable;
            }
            // There's no HTTP ability list to say what each camera can do, so
            // read the native one (cmd 199). Without it a PTZ camera reached
            // only this way, such as an E1, had no PTZ controls (issue #65).
            if (v.online && !v.channels.isEmpty()) {
                BaichuanControl bc({rec.addr, rec.port, rec.username, password});
                if (bc.open()) {
                    const auto items = bcptz::parseAbilityItems(bc.get(bcptz::kCmdAbilities, -1));
                    bc.close();
                    for (ChannelResult &ch : v.channels) {
                        auto it = items.constFind(ch.channel);
                        // A lone camera may number its one record differently.
                        if (it == items.cend() && items.size() == 1 && v.channels.size() == 1)
                            it = items.cbegin();
                        if (it == items.cend())
                            continue;
                        bcptz::applyPtzAbilities(*it, ch.caps);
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
        if (!v.online) {
            if (!b1.error.isEmpty())
                v.status = b1.error;
            // The client knows WHY: transport failures are retried with
            // backoff; auth failures wait for the user (lockout counter).
            switch (client->lastFailKind()) {
            case ReolinkHttpClient::FailKind::Auth: v.problem = Problem::Auth; break;
            case ReolinkHttpClient::FailKind::Locked: v.problem = Problem::Locked; break;
            default: v.problem = Problem::Unreachable; break;
            }
            postValidation(hostId, v);
            return;
        }
        v.problem = Problem::None;
        v.isAdmin = caps.isAdmin;

        auto capsFor = [&](int ch) {
            return ch >= 0 && ch < caps.channels.size() ? caps.channels[ch] : api::ChannelCaps{};
        };

        // BCSDK exposes semantic light type separately from the historical
        // floodlight-named support/control APIs. Treat native cmd 199 as an
        // independent discovery source, not a fallback gated by HTTP: older and
        // NVR-proxied firmware can omit the HTTP aliases entirely. Cache the one
        // native probe per validation so standalone/NVR paths never duplicate it.
        QHash<int, BaichuanControl::LightAbility> nativeLightsCache;
        bool nativeLightsRead = false;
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
                nativeLightsCache = bc.lightAbilities();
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
    }));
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

bool isDiagonal(const QString &op)
{
    return (op.startsWith(QLatin1String("Left")) || op.startsWith(QLatin1String("Right")))
           && (op.endsWith(QLatin1String("Up")) || op.endsWith(QLatin1String("Down")));
}
} // namespace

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
    std::shared_ptr<NativePtzLink> &link = m_ptzLinks[e.rec.id];
    if (link && (link->params().host != p.host || link->params().username != p.username
                 || link->params().password != p.password)) {
        // New address or login: start over. The old session's queued moves
        // are dropped, so its cameras' move queues start over too.
        link.reset();
        for (auto it = m_ptzMotion.begin(); it != m_ptzMotion.end();)
            it = it.key().first == e.rec.id ? m_ptzMotion.erase(it) : std::next(it);
    }
    if (!link)
        link = std::make_shared<NativePtzLink>(p);
    return link;
}

std::shared_ptr<ReolinkHttpClient> DeviceManager::ptzHttpFor(int row)
{
    if (row < 0 || row >= m_entries.size()
        || m_entries.at(row).rec.transport == QLatin1String("baichuan"))
        return {};
    return clientFor(row);
}

void DeviceManager::runPtzJob(int row, std::function<void(NativePtzLink *)> job)
{
    // The job gets the link as a plain pointer: a link must never own a
    // reference to itself, or the last one could be dropped on its own
    // thread, which can't join itself.
    if (const auto link = ptzLinkFor(row))
        link->post([job = std::move(job)](NativePtzLink &l) { job(&l); });
    else
        m_pending.addFuture(QtConcurrent::run([job = std::move(job)] { job(nullptr); }));
}

void DeviceManager::ptzMove(int row, const QString &op, int speed)
{
    if (row < 0 || row >= m_entries.size())
        return;
    QString move = op;
    // A camera that can't move diagonally gets the sideways part of it.
    if (!m_entries.at(row).caps.ptzDiagonal && isDiagonal(move))
        move = move.startsWith(QLatin1String("Left")) ? QStringLiteral("Left")
                                                       : QStringLiteral("Right");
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
    m_pending.addFuture(QtConcurrent::run([this, client, row, label, command] {
        QString error;
        const bool ok = singleOk(client->call(Json::array({command})), &error);
        if (!ok)
            qCWarning(lcProto) << "PTZ" << label << "failed:" << error;
        QMetaObject::invokeMethod(
            this, [this, row, label, ok, error] { emit ptzCommandDone(row, label, ok, error); },
            Qt::QueuedConnection);
    }));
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
    // What HTTP adds: what the native reads didn't give, and what has no
    // native form (patrols, AI tracking). On the thread pool, not the PTZ
    // session's thread: a move pressed meanwhile mustn't wait behind it.
    auto finish = [this, http, row, ch](QVariantMap values) {
        if (!http) {
            emit ptzStateLoaded(row, values);
            return;
        }
        m_pending.addFuture(QtConcurrent::run([this, http, row, ch, values]() mutable {
            static const QStringList cmds = {
                QStringLiteral("GetZoomFocus"), QStringLiteral("GetPtzPreset"),
                QStringLiteral("GetPtzPatrol"), QStringLiteral("GetPtzGuard"),
                QStringLiteral("GetAiCfg")};
            for (const QString &c : cmds) {
                if (values.contains(c))
                    continue;
                const api::CommandResult r = getWithRetry(*http, c, ch);
                if (r.ok)
                    values.insert(c, valueWithRange(r));
            }
            QMetaObject::invokeMethod(
                this, [this, row, values] { emit ptzStateLoaded(row, values); },
                Qt::QueuedConnection);
        }));
    };
    runPtzJob(row, [this, finish, row, ch, lens, presets](NativePtzLink *link) {
        QVariantMap values;
        if (link) {
            if (lens) {
                const QVariant zf = readZoomFocus(link, nullptr, ch);
                if (zf.isValid())
                    values.insert(QStringLiteral("GetZoomFocus"), zf);
            }
            if (presets) {
                const NativePtzLink::Reply r = link->call(bcptz::kCmdPresetList, ch);
                const QVariantMap v = r.ok() ? bcptz::presetsState(r.body) : QVariantMap();
                if (!v.isEmpty())
                    values.insert(QStringLiteral("GetPtzPreset"), v);
            }
            const NativePtzLink::Reply r = link->call(bcptz::kCmdGuardRead, ch);
            const QVariantMap v = r.ok() ? bcptz::guardState(r.body) : QVariantMap();
            if (!v.isEmpty())
                values.insert(QStringLiteral("GetPtzGuard"), v);
        }
        QMetaObject::invokeMethod(
            this, [finish, values] { finish(values); }, Qt::QueuedConnection);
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
    auto viaHttp = [this, http, row, ch] {
        if (!http)
            return;
        m_pending.addFuture(QtConcurrent::run([this, http, row, ch] {
            const QVariant zf = readZoomFocus(nullptr, http.get(), ch);
            if (!zf.isValid())
                return;
            const QVariantMap values{{QStringLiteral("GetZoomFocus"), zf}};
            QMetaObject::invokeMethod(
                this, [this, row, values] { emit ptzStateLoaded(row, values); },
                Qt::QueuedConnection);
        }));
    };
    runPtzJob(row, [this, viaHttp, row, ch](NativePtzLink *link) {
        const QVariant zf = link ? readZoomFocus(link, nullptr, ch) : QVariant();
        QMetaObject::invokeMethod(
            this,
            [this, viaHttp, row, zf] {
                if (!zf.isValid())
                    viaHttp();
                else
                    emit ptzStateLoaded(row, QVariantMap{{QStringLiteral("GetZoomFocus"), zf}});
            },
            Qt::QueuedConnection);
    });
}

void DeviceManager::ptzZoomFocusTo(int row, const QString &what, int pos)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const auto http = ptzHttpFor(row);
    const int ch = m_entries.at(row).channel;
    const bool focus = what == QLatin1String("focus");
    runPtzJob(row, [this, http, row, ch, focus, pos](NativePtzLink *link) {
        QString error;
        const bool ok = ptzNativeThenHttp(
            link, bcptz::kCmdZoomFocusSet, ch, bcptz::zoomFocusXml(ch, focus, pos), http.get(),
            api::startZoomFocus(ch, focus ? QStringLiteral("FocusPos") : QStringLiteral("ZoomPos"),
                                pos),
            &error);
        if (!ok)
            qCWarning(lcProto) << "PTZ StartZoomFocus failed:" << error;
        QMetaObject::invokeMethod(
            this,
            [this, row, ok, error] {
                emit ptzCommandDone(row, QStringLiteral("StartZoomFocus"), ok, error);
            },
            Qt::QueuedConnection);
    });
}

void DeviceManager::ptzAutoFocus(int row)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const auto http = ptzHttpFor(row);
    const int ch = m_entries.at(row).channel;
    runPtzJob(row, [this, http, row, ch](NativePtzLink *link) {
        // Through an RLN8-410 every autofocus command is refused (HTTP Get/
        // SetAutoFocus, Baichuan 224/225: 405). The camera does refocus after
        // any zoom move, landing back on the sharp position (verified: focus
        // defocused to 300 returned to 678 after zoom 0 -> 1 -> 0), so trigger
        // it with a one-step nudge and back.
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
        QMetaObject::invokeMethod(
            this, [this, row, ok, error] { emit ptzCommandDone(row, QStringLiteral("AutoFocus"), ok, error); },
            Qt::QueuedConnection);
    });
}

void DeviceManager::ptz3D(int row, double left, double top, double w, double h, int speed,
                          bool mainStream)
{
    if (row < 0 || row >= m_entries.size())
        return;
    // Baichuan cmd 445 in the official app's form; through an NVR the HTTP
    // Set3DPos is refused, so this is the one route (see ptz3DLocationXml).
    const QString stream = mainStream ? QStringLiteral("mainStream") : QStringLiteral("subStream");
    runBaichuanPtzCommand(row, QStringLiteral("Set3DPos"), 445,
                          BaichuanControl::ptz3DLocationXml(left, top, w, h, speed, stream));
}

void DeviceManager::runBaichuanPtzCommand(int row, const QString &label, quint32 cmdId,
                                          const QByteArray &body)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const int ch = m_entries.at(row).channel;
    if (!ptzLinkFor(row)) {
        emit ptzCommandDone(row, label, false, tr("device not ready"));
        return;
    }
    runPtzJob(row, [this, row, ch, label, cmdId, body](NativePtzLink *link) {
        QString error;
        bool ok = false;
        if (!link) {
            error = tr("device not ready");
        } else {
            const NativePtzLink::Reply r = link->call(cmdId, ch, body);
            ok = r.ok();
            if (!ok)
                error = r.sent ? tr("device refused (status %1)").arg(r.status)
                               : tr("couldn't reach the device's native port");
        }
        if (!ok)
            qCWarning(lcProto) << "PTZ" << label << "failed:" << error;
        QMetaObject::invokeMethod(
            this, [this, row, label, ok, error] { emit ptzCommandDone(row, label, ok, error); },
            Qt::QueuedConnection);
    });
}

void DeviceManager::ptzPatrol(int row, int patrolId, bool start)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const QString op = start ? QStringLiteral("StartPatrol") : QStringLiteral("StopPatrol");
    runPtzCommand(row, op, api::ptzCtrl(m_entries.at(row).channel, op, 32, patrolId));
}

void DeviceManager::ptzPresetSave(int row, int presetId, const QString &name)
{
    if (row < 0 || row >= m_entries.size())
        return;
    runPtzCommand(row, QStringLiteral("SetPtzPreset"),
                  api::setPtzPreset(m_entries.at(row).channel, presetId, true, name));
}

void DeviceManager::ptzPresetDelete(int row, int presetId)
{
    if (row < 0 || row >= m_entries.size())
        return;
    QFile::remove(ptzPresetImagePath(row, presetId));
    runPtzCommand(row, QStringLiteral("SetPtzPreset"),
                  api::setPtzPreset(m_entries.at(row).channel, presetId, false));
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
    runPtzJob(row, [this, http, row, ch, cmdStr](NativePtzLink *link) {
        // The native command takes the whole home record: read it, send it
        // back with the command (reolink_aio does the same).
        bool enable = true;
        int timeout = 60;
        if (link) {
            const NativePtzLink::Reply r = link->call(bcptz::kCmdGuardRead, ch);
            const QVariantMap g = r.ok() ? bcptz::guardState(r.body).value(QStringLiteral("PtzGuard")).toMap()
                                         : QVariantMap();
            if (!g.isEmpty()) {
                enable = g.value(QStringLiteral("benable")).toInt() != 0;
                timeout = g.value(QStringLiteral("timeout")).toInt();
            }
        }
        const bool setPos = cmdStr == QLatin1String("setPos");
        QString error;
        const bool ok = ptzNativeThenHttp(
            link, bcptz::kCmdGuardSet, ch,
            bcptz::guardXml(ch, setPos ? QStringLiteral("setGrd") : QStringLiteral("toGrd"), enable,
                            timeout, setPos),
            http.get(), api::ptzGuardCommand(ch, cmdStr), &error);
        if (!ok)
            qCWarning(lcProto) << "PTZ home" << cmdStr << "failed:" << error;
        QMetaObject::invokeMethod(
            this,
            [this, row, ok, error] { emit ptzCommandDone(row, QStringLiteral("SetPtzGuard"), ok, error); },
            Qt::QueuedConnection);
    });
}

void DeviceManager::ptzGuardOptions(int row, bool enable, int timeoutSecs)
{
    if (row < 0 || row >= m_entries.size())
        return;
    // Baichuan, not HTTP: an RLN8-410 answers HTTP SetPtzGuard with success
    // but keeps the old options (see ptzGuardOptionsXml).
    runBaichuanPtzCommand(row, QStringLiteral("SetPtzGuard"), 331,
                          BaichuanControl::ptzGuardOptionsXml(m_entries.at(row).channel, enable,
                                                              timeoutSecs));
}

void DeviceManager::setAiTracking(int row, const QVariantMap &fields)
{
    if (row < 0 || row >= m_entries.size() || fields.isEmpty())
        return;
    runPtzCommand(row, QStringLiteral("SetAiCfg"),
                  api::setAiCfg(m_entries.at(row).channel, api::toJson(fields)));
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
    m_pending.addFuture(QtConcurrent::run([this, client, ch, row, name] {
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
        QMetaObject::invokeMethod(
            this,
            [this, row, path, error] {
                if (!path.isEmpty())
                    emit snapshotSaved(row, path);
                else
                    emit snapshotFailed(row, error.isEmpty() ? tr("snapshot failed") : error);
            },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::captureEventThumbnail(qint64 hostId, int channel, qint64 eventId)
{
    const int row = rowOfHostChannel(hostId, channel);
    auto client = clientFor(row);
    if (!client)
        return; // silent: an event without a thumbnail still shows its placeholder
    const int ch = channel;
    m_pending.addFuture(QtConcurrent::run([this, client, ch, eventId] {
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
    }));
}

void DeviceManager::searchRecordings(int row, int year, int month, int day)
{
    const QDate date(year, month, day);
    if (row < 0 || row >= m_entries.size() || !date.isValid()) {
        emit recordingsFailed(row, tr("device not ready"));
        return;
    }
    const Entry &entry = m_entries.at(row);
    if (entry.rec.transport == QLatin1String("baichuan")) {
        if (!entry.primed) {
            emit recordingsFailed(row, tr("device not ready"));
            return;
        }
        BaichuanControl::Params params{entry.rec.addr, 9000, entry.rec.username,
                                       entry.password};
        const int ch = entry.channel;
        const QString cameraName = entry.chanName.isEmpty() ? entry.rec.name : entry.chanName;
        const QDateTime dayStart(date, QTime(0, 0, 0));
        const QByteArray time = QByteArrayLiteral("<startTime><year>") + QByteArray::number(year)
            + QByteArrayLiteral("</year><month>") + QByteArray::number(month)
            + QByteArrayLiteral("</month><day>") + QByteArray::number(day)
            + QByteArrayLiteral("</day><hour>0</hour><minute>0</minute><second>0</second></startTime>")
            + QByteArrayLiteral("<endTime><year>") + QByteArray::number(year)
            + QByteArrayLiteral("</year><month>") + QByteArray::number(month)
            + QByteArrayLiteral("</month><day>") + QByteArray::number(day)
            + QByteArrayLiteral("</day><hour>23</hour><minute>59</minute><second>59</second></endTime>");
        m_pending.addFuture(QtConcurrent::run(
            [this, row, ch, date, year, month, dayStart, cameraName, params, time] {
                QVariantList segments;
                QVariantList days;
                QVector<std::pair<qint64, qint64>> files;
                QString error;
                qint64 playbackOffset = 0;
                BaichuanControl control(params);
                quint16 status = 0;
                QByteArray uidXml;
                if (!control.open()) {
                    error = tr("couldn't connect to the Baichuan device");
                } else {
                    uidXml = control.get(114, -1, &status);
                    const int uidStart = uidXml.indexOf("<uid>");
                    const int uidEnd = uidXml.indexOf("</uid>", uidStart);
                    const QByteArray uid = uidStart >= 0 && uidEnd > uidStart
                        ? uidXml.mid(uidStart + 5, uidEnd - uidStart - 5) : QByteArray();
                    const QByteArray openRequest =
                        QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n"
                                          "<FileInfoList version=\"1.1\"><FileInfo><uid>")
                        + uid + QByteArrayLiteral("</uid><searchAITrack>1</searchAITrack><channelId>")
                        + QByteArray::number(ch)
                        + QByteArrayLiteral("</channelId><logicChnBitmap>255</logicChnBitmap>"
                                           "<streamType>mainStream</streamType><recordType>manual,sched,io,md,people,face,vehicle,dog_cat,visitor,other,package</recordType>")
                        + time + QByteArrayLiteral("</FileInfo></FileInfoList></body>");
                    const QByteArray openXml = control.transact(14, -1, openRequest, &status);
                    qCDebug(lcProto) << params.host << "Baichuan recording search open: cmd" << 14
                                    << "status" << status << "bytes" << openXml.size()
                                    << "uidPresent" << !uid.isEmpty();
                    int handleStart = openXml.indexOf("<fileHandle>");
                    int tagLen = 12;
                    if (handleStart < 0) {
                        handleStart = openXml.indexOf("<handle>");
                        tagLen = 8;
                    }
                    const int handleEnd = handleStart >= 0 ? openXml.indexOf("</", handleStart) : -1;
                    const QByteArray handle = handleStart >= 0 && handleEnd > handleStart
                        ? openXml.mid(handleStart + tagLen, handleEnd - handleStart - tagLen).trimmed()
                        : QByteArray();
                    bcrecording::SearchResult parsed;
                    bcrecording::SearchResult totalParsed;
                    totalParsed.ok = true;

                    // Check if the initial openXml had recordings
                    bcrecording::SearchResult openParsed = bcrecording::parseSearch(openXml);
                    if (openParsed.ok && !openParsed.segments.isEmpty()) {
                        totalParsed.segments.append(openParsed.segments);
                    }

                    if (handle.isEmpty()) {
                        parsed = openParsed;
                        if (!parsed.ok) {
                            error = parsed.error.isEmpty()
                                ? tr("camera returned no recording search handle (status %1)")
                                      .arg(status)
                                : parsed.error;
                        }
                    } else {
                        QByteArray currentHandle = handle;
                        for (int page = 0; page < 100; ++page) {
                            const QByteArray listRequest =
                                QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>"
                                                  "<FileInfoList version=\"1.1\"><FileInfo><channelId>")
                                + QByteArray::number(ch) + QByteArrayLiteral("</channelId><uid>")
                                + uid + QByteArrayLiteral("</uid><searchAITrack>1</searchAITrack><handle>")
                                + currentHandle + QByteArrayLiteral("</handle></FileInfo></FileInfoList></body>");

                            QByteArray listXml = control.transact(15, -1, listRequest, &status);
                            parsed = bcrecording::parseSearch(listXml);
                            qCDebug(lcProto) << params.host << "Baichuan search page" << page << "ok" << parsed.ok << "segments" << parsed.segments.size();

                            if (parsed.ok && !parsed.segments.isEmpty()) {
                                totalParsed.segments.append(parsed.segments);
                            } else {
                                if (!parsed.ok) {
                                    totalParsed.ok = false;
                                    totalParsed.error = parsed.error;
                                }
                                break;
                            }

                            const int finishedStart = listXml.indexOf("<bFinished>");
                            const int finishedEnd = listXml.indexOf("</bFinished>", finishedStart);
                            if (finishedStart >= 0 && finishedEnd > finishedStart
                                && listXml.mid(finishedStart + 11, finishedEnd - finishedStart - 11).trimmed() == "1")
                                break;

                            // Update handle for next page
                            int hStart = listXml.indexOf("<handle>");
                            if (hStart < 0) hStart = listXml.indexOf("<fileHandle>");
                            if (hStart >= 0) {
                                int hEnd = listXml.indexOf("</", hStart);
                                if (hEnd > hStart) {
                                    int tagLen = listXml.at(hStart + 1) == 'f' ? 12 : 8;
                                    currentHandle = listXml.mid(hStart + tagLen, hEnd - hStart - tagLen).trimmed();
                                }
                            }

                            // If we got fewer than 40 segments, it's likely the last page
                            if (parsed.segments.size() < 40)
                                break;
                        }
                        parsed = totalParsed;
                    }
                    control.close();
                    if (!parsed.ok)
                        error = parsed.error.isEmpty() ? tr("recording search failed") : parsed.error;
                    else {
                        qCInfo(lcProto) << params.host << "Baichuan recording search: channel"
                                        << ch << "status" << status << "segments"
                                        << parsed.segments.size() << "directReply"
                                        << handle.isEmpty() << "offset" << playbackOffset;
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
                            segments.append(item);
                            files.append({startEpoch, endEpoch});
                        }
                        if (!segments.isEmpty())
                            days.append(date.day());
                    }
                }
                QMetaObject::invokeMethod(
                    this,
                    [this, row, segments, days, date, year, month, error, playbackOffset, files] {
                        if (row >= 0 && row < m_entries.size()) {
                            m_entries[row].playbackOffsetSecs = playbackOffset;
                            m_entries[row].recordingFiles = files;
                        }
                        if (error.isEmpty()) {
                            emit recordingsFound(row, segments);
                            emit recordingDaysFound(row, year, month, days);
                        } else {
                            emit recordingsFailed(row, error);
                        }
                    },
                    Qt::QueuedConnection);
            }));
        return;
    }
    auto client = clientFor(row);
    if (!client) {
        emit recordingsFailed(row, tr("device not ready"));
        return;
    }
    const int ch = m_entries.at(row).channel;
    const QDateTime start(date, QTime(0, 0, 0));
    const QDateTime end(date, QTime(23, 59, 59));
    m_pending.addFuture(QtConcurrent::run([this, client, ch, row, start, end, date, year, month] {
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
        } else {
            error = batch.error.isEmpty() ? tr("search failed") : batch.error;
        }
        QMetaObject::invokeMethod(
            this,
            [this, row, segments, days, year, month, error, playbackOffsetSecs, haveOffset, files] {
                // Store the offset + file boundaries BEFORE emitting recordingsFound
                // so a QML handler that immediately calls playbackUrl() sees them.
                if (row >= 0 && row < m_entries.size()) {
                    if (haveOffset)
                        m_entries[row].playbackOffsetSecs = playbackOffsetSecs;
                    m_entries[row].recordingFiles = files;
                }
                if (error.isEmpty()) {
                    emit recordingsFound(row, segments);
                    emit recordingDaysFound(row, year, month, days);
                } else {
                    emit recordingsFailed(row, error);
                }
            },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::searchRecordingDays(int row, int year, int month)
{
    const QDate first(year, month, 1);
    if (row < 0 || row >= m_entries.size() || !first.isValid()
        || m_entries.at(row).rec.transport == QLatin1String("baichuan"))
        return;
    auto client = clientFor(row);
    if (!client)
        return;
    const int ch = m_entries.at(row).channel;
    const QDateTime start(first, QTime(0, 0, 0));
    const QDateTime end(first.addDays(first.daysInMonth() - 1), QTime(23, 59, 59));
    m_pending.addFuture(QtConcurrent::run([this, client, ch, row, start, end, year, month] {
        const api::BatchResult batch = client->call(
            Json::array({api::searchBody(ch, start, end, QStringLiteral("sub"), true)}));
        if (!batch.transportOk || batch.results.isEmpty() || !batch.results.first().ok)
            return; // the calendar keeps what it had; a day search still fills it
        QVariantList days;
        for (int d : api::parseSearch(batch.results.first().value).recordingDays)
            days.append(d);
        QMetaObject::invokeMethod(
            this, [this, row, year, month, days] { emit recordingDaysFound(row, year, month, days); },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::searchAlarmEvents(int row, int year, int month, int day)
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
    const int ch = e.channel;
    // An NVR channel's camera UID ("<uid>_<n>" on dual-lens cameras: the
    // search wants the base). Baichuan-only hosts may not have one stored yet;
    // the worker asks the device (cmd 114) then.
    const QByteArray knownUid = e.uid.section(QLatin1Char('_'), 0, 0).toUtf8();
    m_pending.addFuture(QtConcurrent::run([this, row, ch, date, year, month, day, params, knownUid] {
        QVariantList events;
        QString error;
        BaichuanControl bc(params);
        if (!bc.open()) {
            error = tr("couldn't open a Baichuan session");
        } else {
            QByteArray uid = knownUid;
            if (uid.isEmpty()) {
                const QByteArray x = bc.get(114, -1);
                const int s = x.indexOf("<uid>"), t = x.indexOf("</uid>", s);
                if (s >= 0 && t > s)
                    uid = x.mid(s + 5, t - s - 5).trimmed();
            }
            quint16 status = 0;
            const QByteArray handle = bcrecording::alarmSearchHandle(
                bc.transact(272, ch, bcrecording::alarmSearchOpenXml(ch, uid, date), &status));
            if (handle.isEmpty()) {
                error = tr("the device refused the event search (status %1)").arg(status);
            } else {
                const QByteArray fetch = bcrecording::alarmSearchFetchXml(ch, handle);
                const QDateTime dayStart(date, QTime(0, 0));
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
                    for (const bcrecording::AlarmClip &c : p.clips) {
                        const qint64 a = qBound(qint64(0), dayStart.secsTo(c.start), qint64(86400));
                        const qint64 b = qBound(a, dayStart.secsTo(c.end), qint64(86400));
                        events.append(QVariantMap{{QStringLiteral("start"), double(a)},
                                                  {QStringLiteral("end"), double(b)},
                                                  {QStringLiteral("kinds"), c.kinds}});
                    }
                    if (p.finished || p.clips.isEmpty())
                        break;
                }
                bc.transact(274, ch, fetch, &status); // release the device's search handle
            }
            bc.close();
        }
        if (!error.isEmpty())
            qCWarning(lcProto) << "Event search failed for row" << row << date << ":" << error;
        QMetaObject::invokeMethod(
            this,
            [this, row, year, month, day, events, error] {
                if (error.isEmpty())
                    emit alarmEventsFound(row, year, month, day, events);
                else
                    emit alarmEventsFailed(row, year, month, day, error);
            },
            Qt::QueuedConnection);
    }));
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
    if (e.rec.kind == QLatin1String("stream") || !e.primed)
        return {};
    // The FLV endpoint only accepts a start on a recording-file boundary and uses
    // `seek` for the offset into that file — a mid-file start time is rejected. Snap
    // to the file containing startEpoch (or the nearest earlier one for a gap).
    qint64 fileStart = -1;
    qint64 fileEnd = 0;
    for (const auto &f : e.recordingFiles) {
        if (startEpoch >= f.first && startEpoch <= f.second) {
            fileStart = f.first;
            fileEnd = f.second;
            break;
        }
        if (f.first <= startEpoch && f.first > fileStart) { // nearest earlier start
            fileStart = f.first;
            fileEnd = f.second;
        }
    }
    if (fileStart < 0)
        return {}; // no recording covers this moment
    const int seekSecs = static_cast<int>(qBound<qint64>(0, startEpoch - fileStart,
                                                         qMax<qint64>(0, fileEnd - fileStart)));
    // `start` is the file's PlaybackTime (its wall-clock start + the device's UTC
    // offset), which the NVR requires as a boundary.
    const QDateTime start = QDateTime::fromSecsSinceEpoch(fileStart + e.playbackOffsetSecs);
    // Reuse the app's existing session token so the NVR doesn't reject a second
    // login for the playback stream. Falls back to user/password if no token yet.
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

    m_pending.addFuture(QtConcurrent::run([this, client, ch, row, host, port, https, start, end,
                                           startStamp, startEpoch] {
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
        QMetaObject::invokeMethod(
            this,
            [this, row, localPath, startEpoch, error] {
                if (!localPath.isEmpty())
                    emit hdClipReady(row, localPath, startEpoch);
                else
                    emit hdClipFailed(row, error);
            },
            Qt::QueuedConnection);
    }));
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
    req.startEpoch = startEpoch;
    req.endEpoch = endEpoch;
    req.declaredSize = mainStream ? e.mainSize : e.subSize;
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
    const QString base = dir + u'/' + safe + u'_'
                         + start.toString(QStringLiteral("yyyyMMdd_HHmmss")) + u'-'
                         + end.toString(QStringLiteral("HHmmss"))
                         + (mainStream ? QString() : QStringLiteral("_SD"));
    req.path = base + QStringLiteral(".mp4");
    for (int i = 2; QFile::exists(req.path); ++i)
        req.path = base + QStringLiteral("_%1.mp4").arg(i);

    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_exportCancel = cancel;
    m_pending.addFuture(QtConcurrent::run([this, row, req, cancel] {
        const ClipExporter::Result r = ClipExporter::run(req, *cancel, [this, row](double f) {
            QMetaObject::invokeMethod(
                this, [this, row, f] { emit clipExportProgress(row, f); }, Qt::QueuedConnection);
        });
        QMetaObject::invokeMethod(
            this,
            [this, row, r, path = req.path] {
                m_exportCancel.reset();
                if (r.ok)
                    emit clipExported(row, path);
                else
                    emit clipExportFailed(row, r.error);
            },
            Qt::QueuedConnection);
    }));
    return true;
}

void DeviceManager::cancelExport()
{
    if (m_exportCancel)
        m_exportCancel->store(true);
}

void DeviceManager::startBaichuan(int row, qint64 startEpoch, StreamPlayer *player,
                                  bool mainStream)
{
    if (row < 0 || row >= m_entries.size() || !player)
        return;
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed)
        return;

    BaichuanClient::Params p;
    p.host = e.rec.addr;
    p.port = 9000; // Baichuan is a separate port from the HTTP API
    p.username = e.rec.username;
    p.password = e.password;
    p.channel = e.channel;
    p.uid = e.uid;
    p.mainStream = mainStream;
    p.startEpoch = startEpoch > 0 ? baichuanPlaybackEpoch(row, startEpoch) : 0; // <= 0 = live (cmd 3 Preview), else by-time playback

    auto client = std::make_shared<BaichuanClient>(p);
    // The packet source carries video only; route the stream's audio to the
    // player separately so HD live/playback can be heard too.
    client->setAudioSink(player->sideAudioSink());
    client->start();
    if (startEpoch > 0) {
        m_playbackClient = client; // weak — for in-place seek; StreamPlayer owns lifetime
        m_playbackRow = row;
    }
    // The sub stream is always H.264; the main stream's codec is per-channel.
    // An UNKNOWN main codec (firmware omitted/mangled GetEnc vType — issue #4)
    // passes an empty format so avformat probes the stream instead: forcing
    // h264 onto an HEVC bitstream yields "Could not find codec parameters".
    QString format = QStringLiteral("h264");
    if (mainStream)
        format = e.mainCodec.isEmpty()
                     ? QString()
                     : (e.mainCodec == QLatin1String("h265") ? QStringLiteral("hevc")
                                                             : QStringLiteral("h264"));
    player->setExpectedSize(mainStream ? e.mainSize : e.subSize);
    player->setPacketSource(
        [client](unsigned char *buf, int size) { return client->read(buf, size); },
        format,
        [client] { client->stop(); },
        // Named in the log like the device lines: address, then channel.
        QStringLiteral("%1 ch %2 %3 (native%4)")
            .arg(e.rec.addr)
            .arg(e.channel)
            .arg(mainStream ? QStringLiteral("main") : QStringLiteral("sub"),
                 startEpoch > 0 ? QStringLiteral(" playback") : QString()));
    if (startEpoch > 0) {
        std::weak_ptr<BaichuanClient> weak = client;
        player->setSpeedListener([weak](double speed) {
            if (auto c = weak.lock())
                c->setSpeed(speed);
        });
    }
    player->start();
}

void DeviceManager::startBaichuanPlayback(int row, qint64 startEpoch, StreamPlayer *player,
                                          bool mainStream)
{
    if (startEpoch <= 0)
        return;
    startBaichuan(row, startEpoch, player, mainStream);
}

void DeviceManager::startBaichuanLive(int row, StreamPlayer *player, bool mainStream)
{
    startBaichuan(row, /*startEpoch=*/0, player, mainStream);
}

bool DeviceManager::seekBaichuanPlayback(int row, qint64 startEpoch)
{
    if (row != m_playbackRow)
        return false;
    auto client = m_playbackClient.lock();
    return client && client->seek(baichuanPlaybackEpoch(row, startEpoch));
}

bool DeviceManager::baichuanPlaybackSeeking(int row) const
{
    if (row != m_playbackRow)
        return false;
    auto client = m_playbackClient.lock();
    return client && client->seeking();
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
    m_pending.addFuture(QtConcurrent::run([this, client, row, ch, getCommands] {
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
            {QStringLiteral("GetPush"), QStringLiteral("GetPushV20")},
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
        QMetaObject::invokeMethod(
            this,
            [this, row, values, failed, lastError] {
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
            },
            Qt::QueuedConnection);
    }));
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
    m_pending.addFuture(QtConcurrent::run([this, client, row, setCommand, p] {
        const api::CommandResult r = client->callOne(setCommand, p, /*action=*/0);
        const bool ok = r.ok;
        const QString error = ok ? QString() : (r.detail.isEmpty() ? tr("failed") : r.detail);
        QMetaObject::invokeMethod(
            this,
            [this, row, setCommand, ok, error] {
                emit settingApplied(row, setCommand, ok, error);
            },
            Qt::QueuedConnection);
    }));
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
    switch (host->problem) {
    case Problem::Connecting: m["problem"] = QStringLiteral("connecting"); break;
    case Problem::Unreachable: m["problem"] = QStringLiteral("unreachable"); break;
    case Problem::Auth: m["problem"] = QStringLiteral("auth"); break;
    case Problem::Locked: m["problem"] = QStringLiteral("locked"); break;
    case Problem::Protocol: m["problem"] = QStringLiteral("protocol"); break;
    case Problem::None: m["problem"] = QString(); break;
    }
    return m;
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
    m["capPtz"] = e.caps.ptz;
    m["capZoom"] = e.caps.zoom;
    m["capFocus"] = e.caps.focus;
    m["capPtzPreset"] = e.caps.ptzPreset;
    m["capPtzPresetEdit"] = e.caps.ptzPreset && e.rec.transport != QLatin1String("baichuan");
    m["capPtzSpeed"] = e.caps.ptzSpeed;
    m["capPtz3D"] = e.caps.ptz3D;
    m["capAutoFocus"] = e.caps.autoFocus;
    m["capZoomFocusPos"] = e.caps.zoomFocusPos;
    m["capPtzPatrol"] = e.caps.ptzPatrol;
    m["capAiTrack"] = e.caps.aiTrack;
    m["capAudio"] = e.caps.audio;
    m["capSiren"] = e.caps.siren;
    m["capLight"] = api::hasVisibleLight(e.caps.lightSupport);
    m["capLightBrightness"] = e.caps.lightBrightness;
    m["lightOn"] = e.lightState == 1;
    m["reportedLightType"] = api::lightTypeKey(e.caps.lightType);
    m["lightType"] =
        api::lightTypeKey(api::resolvedLightType(e.caps.lightSupport, e.caps.lightType));
    m["capBattery"] = e.caps.battery;
    m["capTalk"] = e.talk;
    m["rotationOverride"] = e.rotationOverride;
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
    m_pending.addFuture(QtConcurrent::run([this, client, row, ch, hostId, cmd, bcParams, knownState] {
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
            BaichuanControl bc(bcParams);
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
        QMetaObject::invokeMethod(
            this,
            [this, row, hostId, ch, cmd, ok, error, newState] {
                int actualRow = -1;
                for (int i = 0; i < m_entries.size(); ++i) {
                    if (m_entries.at(i).rec.id == hostId && m_entries.at(i).channel == ch) {
                        actualRow = i;
                        break;
                    }
                }
                if (ok && actualRow >= 0) {
                    Entry &e = m_entries[actualRow];
                    e.lightState = newState;
                    emit dataChanged(index(actualRow), index(actualRow),
                                     {LightOnRole});
                }
                emit settingApplied(actualRow >= 0 ? actualRow : row, cmd, ok, error);
            },
            Qt::QueuedConnection);
    }));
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
    m_pending.addFuture(QtConcurrent::run(
        [this, client, p, row, ch, hostId, brightness, cmd] {
            bool ok = false;
            QString error;

            // Reolink Client's classic cross-model path: GET the complete native
            // FloodlightTask then SET it back with only brightness_cur modified.
            // requireMatch avoids a false-positive SET on task variants that do
            // not expose brightness_cur; those fall through to HTTP instead.
            BaichuanControl bc(p);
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

            QMetaObject::invokeMethod(
                this,
                [this, row, hostId, ch, cmd, ok, error] {
                    int actualRow = row;
                    for (int i = 0; i < m_entries.size(); ++i) {
                        if (m_entries.at(i).rec.id == hostId
                            && m_entries.at(i).channel == ch) {
                            actualRow = i;
                            break;
                        }
                    }
                    if (ok && actualRow >= 0 && actualRow < m_entries.size()) {
                        m_entries[actualRow].caps.lightBrightness = true;
                        emit dataChanged(index(actualRow), index(actualRow),
                                         {HasLightBrightnessRole});
                    }
                    emit settingApplied(actualRow, cmd, ok, error);
                },
                Qt::QueuedConnection);
        }));
}

namespace {
const QStringList kPortServices = {QStringLiteral("http"), QStringLiteral("https"),
                                   QStringLiteral("rtsp"), QStringLiteral("rtmp"),
                                   QStringLiteral("onvif")};

// cmd 37 reply: <HttpsPort><httpsPort>443</httpsPort><enable>1</enable></HttpsPort>…
QVariantMap readPorts(BaichuanControl &bc)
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
    if (row < 0 || row >= m_entries.size() || !m_entries.at(row).primed
        || m_entries.at(row).rec.kind == QLatin1String("stream")) {
        emit portsLoaded(row, {});
        return;
    }
    const Entry &e = m_entries.at(row);
    const BaichuanControl::Params p{e.rec.addr, 9000, e.rec.username, e.password};
    m_pending.addFuture(QtConcurrent::run([this, row, p] {
        QVariantMap ports;
        BaichuanControl bc(p);
        if (bc.open()) {
            ports = readPorts(bc);
            bc.close();
        }
        QMetaObject::invokeMethod(
            this, [this, row, ports] { emit portsLoaded(row, ports); }, Qt::QueuedConnection);
    }));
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
    m_pending.addFuture(QtConcurrent::run([this, row, p, service, enable, cmd] {
        // reolink_aio's form: one service per request, only its <enable>.
        const QByteArray el = (service.left(1).toUpper() + service.mid(1)).toUtf8() + "Port";
        const QByteArray xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<" + el
                               + " version=\"1.1\">\n<enable>" + (enable ? "1" : "0")
                               + "</enable>\n</" + el + ">\n</body>\n";
        quint16 status = 0;
        QVariantMap ports;
        bool opened = false;
        BaichuanControl bc(p);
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
        QMetaObject::invokeMethod(
            this,
            [this, row, cmd, ok, error, ports] {
                emit settingApplied(row, cmd, ok, error);
                emit portsLoaded(row, ports);
            },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::reboot(int row)
{
    applySetting(row, QStringLiteral("Reboot"), {});
}

// Baichuan cmd_id pairs for the alert toggles (verified on the RLN8-410).
static bool alertCmds(const QString &kind, quint32 &getCmd, quint32 &setCmd)
{
    if (kind == QLatin1String("push")) { getCmd = 219; setCmd = 218; return true; }
    if (kind == QLatin1String("email")) { getCmd = 217; setCmd = 216; return true; }
    if (kind == QLatin1String("ftp")) { getCmd = 70; setCmd = 71; return true; }
    return false;
}

void DeviceManager::fetchAlerts(int row)
{
    if (row < 0 || row >= m_entries.size()) {
        emit alertsLoaded(row, {});
        return;
    }
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit alertsLoaded(row, {});
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int ch = e.channel;
    m_pending.addFuture(QtConcurrent::run([this, row, p, ch] {
        QVariantMap m;
        BaichuanControl bc(p);
        if (bc.open()) {
            const int push = bc.readEnable(219, ch);
            const int email = bc.readEnable(217, ch);
            const int ftp = bc.readEnable(70, ch);
            bc.close();
            m[QStringLiteral("ok")] = (push >= 0 || email >= 0 || ftp >= 0);
            m[QStringLiteral("push")] = push;
            m[QStringLiteral("email")] = email;
            m[QStringLiteral("ftp")] = ftp;
        } else {
            m[QStringLiteral("ok")] = false;
        }
        QMetaObject::invokeMethod(
            this, [this, row, m] {
                if (m.contains(QStringLiteral("push")))
                    m_pushEnabled[row] = m.value(QStringLiteral("push")).toInt();
                emit alertsLoaded(row, m);
            }, Qt::QueuedConnection);
    }));
}

bool DeviceManager::pushEnabledFor(qint64 hostId, int channel) const
{
    const int row = rowOfHostChannel(hostId, channel);
    // Unknown (cache cold, or push not reported by the device) => allow the
    // notification; only an explicit disabled (0) suppresses it.
    return m_pushEnabled.value(row, 1) != 0;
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

void DeviceManager::warmPushCache()
{
    int i = 0;
    for (int row = 0; row < m_entries.size(); ++row) {
        const Entry &e = m_entries.at(row);
        if (e.rec.kind == QLatin1String("stream") || !e.primed)
            continue;
        m_pushWarmed = true;   // a camera is ready; don't re-warm every poll cycle
        // Stagger so we never open several Baichuan settings sessions at once.
        QTimer::singleShot(i++ * 1200, this, [this, row] { fetchAlerts(row); });
    }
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
    m_pending.addFuture(QtConcurrent::run([this, row, p, ch, kind, getCmd, setCmd, enable] {
        BaichuanControl bc(p);
        const bool ok = bc.open() && bc.writeEnable(getCmd, setCmd, ch, enable);
        bc.close();
        QMetaObject::invokeMethod(
            this,
            [this, row, kind, ok, enable] {
                if (ok && kind == QLatin1String("push"))
                    m_pushEnabled[row] = enable ? 1 : 0;
                emit settingApplied(row, kind, ok,
                                    ok ? QString() : tr("couldn't reach the device"));
            },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::fetchRecSchedule(int row)
{
    if (row < 0 || row >= m_entries.size()) {
        emit recScheduleLoaded(row, {});
        return;
    }
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit recScheduleLoaded(row, {});
        return;
    }
    BaichuanControl::Params p{e.rec.addr, 9000, e.rec.username, e.password};
    const int ch = e.channel;
    m_pending.addFuture(QtConcurrent::run([this, row, p, ch] {
        QVariantMap m;
        BaichuanControl bc(p);
        if (bc.open()) {
            const QByteArray xml = bc.get(81, ch);
            bc.close();
            // Parse <item><type>T</type><valueTable>V</valueTable></item> pairs.
            int pos = 0;
            while (true) {
                const int t0 = xml.indexOf("<type>", pos);
                if (t0 < 0)
                    break;
                const int t1 = xml.indexOf("</type>", t0);
                const int v0 = xml.indexOf("<valueTable>", t1);
                const int v1 = xml.indexOf("</valueTable>", v0);
                if (t1 < 0 || v0 < 0 || v1 < 0)
                    break;
                m.insert(QString::fromLatin1(xml.mid(t0 + 6, t1 - t0 - 6)),
                         QString::fromLatin1(xml.mid(v0 + 12, v1 - v0 - 12)));
                pos = v1;
            }
            const int e0 = xml.indexOf("<enable>");
            if (e0 >= 0)
                m.insert(QStringLiteral("enable"), xml.mid(e0 + 8, 1) == "1");
        }
        QMetaObject::invokeMethod(
            this, [this, row, m] { emit recScheduleLoaded(row, m); }, Qt::QueuedConnection);
    }));
}

void DeviceManager::writeRecSchedule(int row, const QString &type, const QString &table)
{
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit settingApplied(row, QStringLiteral("SetRecSchedule"), false,
                            tr("requires an administrator account"));
        return;
    }
    BaichuanControl::Params p{e.rec.addr, 9000, e.rec.username, e.password};
    const int ch = e.channel;
    const QByteArray typeTag = "<type>" + type.toLatin1() + "</type>";
    const QByteArray newTable = table.toLatin1();
    m_pending.addFuture(QtConcurrent::run([this, row, p, ch, typeTag, newTable] {
        bool ok = false;
        QString err;
        BaichuanControl bc(p);
        if (bc.open()) {
            QByteArray xml = bc.get(81, ch);
            const int t = xml.indexOf(typeTag);
            const int v0 = t >= 0 ? xml.indexOf("<valueTable>", t) : -1;
            const int v1 = v0 >= 0 ? xml.indexOf("</valueTable>", v0) : -1;
            if (v1 > 0) {
                const QByteArray mutated =
                    xml.left(v0 + 12) + newTable + xml.mid(v1);
                quint16 st = 0;
                bc.transact(82, ch, mutated, &st);
                ok = st == 200 || st == 201 || st == 300;
                if (!ok)
                    err = tr("device rejected the schedule (status %1)").arg(st);
            } else {
                err = tr("schedule type not found on this device");
            }
            bc.close();
        } else {
            err = tr("couldn't reach the device");
        }
        QMetaObject::invokeMethod(
            this,
            [this, row, ok, err] {
                emit settingApplied(row, QStringLiteral("SetRecSchedule"), ok, err);
            },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::fetchBcConfig(int row, int cmdId, const QString &reqBody)
{
    if (row < 0 || row >= m_entries.size()) {
        emit bcConfigLoaded(row, cmdId, {});
        return;
    }
    const Entry &e = m_entries.at(row);
    if (e.rec.kind == QLatin1String("stream") || !e.primed) {
        emit bcConfigLoaded(row, cmdId, {});
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int ch = e.channel;
    const bool isBaichuan = e.rec.transport == QLatin1String("baichuan");
    const QByteArray body = reqBody.toUtf8();
    m_pending.addFuture(QtConcurrent::run([this, row, cmdId, p, ch, body, isBaichuan] {
        QVariantMap m;
        bcsettings::Result structured;
        const bcsettings::Schema *schema = bcsettings::schemaFor(static_cast<quint32>(cmdId));
        BaichuanControl bc(p);
        if (bc.open()) {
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
            bc.close();
        } else if (schema) {
            structured.transport = true;
            structured.error = QStringLiteral("couldn't open Baichuan session");
        }
        if (isBaichuan) {
            if (structured.ok) {
                qCDebug(lcProto) << p.host << "Baichuan settings received: cmd" << cmdId
                                << "channel" << ch << "status" << structured.status
                                << "fields" << structured.fields
                                << "unknownFields" << structured.unknownFields.keys();
            } else {
                qCWarning(lcProto) << p.host << "Baichuan settings failed: cmd" << cmdId
                                   << "channel" << ch << "transport" << structured.transport
                                   << "protocol" << structured.protocol << "status"
                                   << structured.status << structured.error;
            }
        }
        QMetaObject::invokeMethod(
            this, [this, row, cmdId, m, structured, isBaichuan] {
                // A Baichuan-only host learns its name from device info. HTTP
                // hosts already have one from GetDevInfo; never rename those.
                if (isBaichuan && cmdId == 80 && m.contains(QStringLiteral("name"))) {
                    const QString name = m.value(QStringLiteral("name")).toString().trimmed();
                    if (!name.isEmpty() && row >= 0 && row < m_entries.size()) {
                        const qint64 hostId = m_entries.at(row).rec.id;
                        const QString oldName = m_entries.at(row).rec.name;
                        for (int i = 0; i < m_entries.size(); ++i) {
                            if (m_entries.at(i).rec.id != hostId)
                                continue;
                            if (m_entries.at(i).chanName.isEmpty()
                                || m_entries.at(i).chanName == oldName
                                || m_entries.at(i).chanName == m_entries.at(i).rec.addr)
                                m_entries[i].chanName = name;
                            m_entries[i].rec.name = name;
                        }
                        HostRecord updated = m_entries.at(row).rec;
                        m_db->updateHost(updated);
                        emit dataChanged(index(0), index(m_entries.size() - 1));
                    }
                }
                emit bcConfigLoaded(row, cmdId, m);
                if (structured.status != 0 || !structured.error.isEmpty())
                    emit bcSettingsLoaded(row, cmdId, structured.ok, structured.transport,
                                          structured.protocol, structured.status,
                                          structured.fields, structured.unknownFields);
            },
            Qt::QueuedConnection);
    }));
}

void DeviceManager::writeBcConfig(int row, int getCmd, int setCmd, const QVariantMap &changes,
                                  const QString &reqBody)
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
    const int ch = e.channel;
    const QByteArray body = reqBody.toUtf8();
    m_pending.addFuture(QtConcurrent::run(
        [this, row, getCmd, setCmd, p, ch, changes, body, label] {
            QMutexLocker locker(&m_bcWriteMutex);
            BaichuanControl bc(p);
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
            QMetaObject::invokeMethod(
                this,
                [this, row, label, result] {
                    emit settingApplied(row, label, result.ok,
                                        result.ok ? QString() : result.error);
                },
                Qt::QueuedConnection);
        }));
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

} // namespace rl
