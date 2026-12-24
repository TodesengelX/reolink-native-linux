#include "EventManager.h"

#include "protocol/BaichuanFeatures.h"
#include "protocol/BaichuanRecording.h"

#include "core/Log.h"

#include "DeviceManager.h"

#include "core/Paths.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QSettings>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <limits>

namespace rl {

// The newest N are kept (model and database), and none older than
// kRetentionDays. Consecutive detections of one type on one camera within
// kMergeSeconds stay one record. (Defaults of the old Cleanup menu, which
// went away when the device event log took over the Events page.)
static constexpr int kMaxEvents = 100;
static constexpr int kMergeSeconds = 60;
static constexpr int kRetentionDays = 7;
static const char kTimeFormat[] = "yyyy-MM-dd HH:mm:ss";

// Thumbnail paths come from the database, which can outlive the directory they
// were written in: a copied profile, or an AppImage database carried into the
// Flatpak, points at another install's files. Only ever delete our own.
static void removeThumbnail(const QString &path)
{
    if (path.isEmpty())
        return;
    const QString ours = QDir(Paths::thumbnailsDir()).canonicalPath();
    if (!ours.isEmpty() && QFileInfo(path).absoluteDir().canonicalPath() == ours)
        QFile::remove(path);
}

// A detection loads into an open list this long after it is reported, so
// the device has logged it; once more after the retry delay if it hadn't.
static constexpr int kAutoDeltaDelayMs = 5000;
static constexpr int kAutoDeltaRetryMs = 15000;
// A recent event's cover the device refused is asked for again, first after
// this long (backing off to 8x), while the event ended within the window.
static constexpr int kCoverRetryMs = 60000;
static constexpr qint64 kCoverRetryWindowSecs = 30 * 60;

static qint64 parseTime(const QString &s)
{
    const QDateTime t = QDateTime::fromString(s, QLatin1String(kTimeFormat));
    return t.isValid() ? t.toSecsSinceEpoch() : 0;
}

QString EventManager::typeKeyFor(const QString &rn)
{
    // Our chips' keys for the app's own records (person, vehicle, pet,
    // visitor, motion); the other type names are their own key.
    if (rn == QLatin1String("people"))
        return QStringLiteral("person");
    if (rn == QLatin1String("dogCat") || rn == QLatin1String("animal") || rn == QLatin1String("dog_cat"))
        return QStringLiteral("pet");
    if (rn == QLatin1String("md"))
        return QStringLiteral("motion");
    return rn;
}

EventManager::EventManager(Database *db, DeviceManager *devices, QObject *parent)
    : QAbstractListModel(parent), m_db(db), m_devices(devices)
{
    m_autoTimer = new QTimer(this);
    m_autoTimer->setSingleShot(true);
    connect(m_autoTimer, &QTimer::timeout, this, &EventManager::runAutoDeltas);
    QSettings settings;
    m_popupsEnabled = settings.value(QStringLiteral("notify/popups"), true).toBool();
    // Event-log hosts known from earlier runs, so a detection arriving before
    // this run's gates is already treated as logged by the device.
    const QJsonObject known =
        QJsonDocument::fromJson(settings.value(QStringLiteral("events/logHosts")).toByteArray()).object();
    for (auto it = known.constBegin(); it != known.constEnd(); ++it) {
        LogHost h;
        const QJsonObject o = it.value().toObject();
        for (const QJsonValue &t : o.value(QStringLiteral("types")).toArray())
            h.types << t.toString();
        h.eventTypeList = o.value(QStringLiteral("eventTypeList")).toBool();
        h.typesLoaded = !h.eventTypeList && !h.types.isEmpty(); // checked again when the gates arrive
        m_logHosts.insert(it.key().toLongLong(), h);
    }
    m_db->trimEvents(kMaxEvents);   // enforce the cap on any pre-existing history
    purgeExpired();                 // and the age limit
    auto *hourly = new QTimer(this);
    connect(hourly, &QTimer::timeout, this, &EventManager::purgeExpired);
    connect(hourly, &QTimer::timeout, this, [this] { // "Today"/"Yesterday" after midnight
        if (!m_view.isEmpty())
            emit dataChanged(index(0), index(m_view.size() - 1), {DayRole, TimeTextRole});
    });
    hourly->start(60 * 60 * 1000);
    connect(m_devices, &DeviceManager::detectionEvent, this, &EventManager::onDetection);
    connect(&m_notifier, &Notifier::activated, this, &EventManager::eventActivated);
    connect(m_devices, &DeviceManager::eventThumbnailReady, this,
            &EventManager::onThumbnailReady);
    connect(m_devices, &DeviceManager::connectivityChanged, this,
            &EventManager::onConnectivity);
    connect(m_devices, &DeviceManager::featureLoaded, this, &EventManager::onFeatureLoaded);
    connect(m_devices, &DeviceManager::eventTypesLoaded, this, &EventManager::onEventTypes);
    connect(m_devices, &DeviceManager::eventLogsLoaded, this, &EventManager::onEventLogs);
    connect(m_devices, &DeviceManager::playbackCoverDone, this, &EventManager::onCoverDone);
    connect(m_devices, &DeviceManager::eventLogDetailLoaded, this, &EventManager::onDetailLoaded);
    connect(m_devices, &DeviceManager::countChanged, this, &EventManager::scanHosts);
    // The camera chip shows the filtered camera's current name.
    const auto relabel = [this] {
        if (!m_cameraFilter.isEmpty())
            emit cameraFilterLabelChanged();
    };
    connect(m_devices, &QAbstractItemModel::dataChanged, this, relabel);
    connect(m_devices, &QAbstractItemModel::rowsInserted, this, relabel);
    connect(m_devices, &QAbstractItemModel::rowsRemoved, this, relabel);
    connect(m_devices, &QAbstractItemModel::modelReset, this, relabel);
    // Hosts come online after start; their gates are asked for then.
    auto *scan = new QTimer(this);
    connect(scan, &QTimer::timeout, this, &EventManager::scanHosts);
    scan->start(15 * 1000);
    QTimer::singleShot(0, this, &EventManager::scanHosts);
    reload();
    updateTypeChoices();

    // Test hook: RL_MOCK_EVENTS seeds in-memory events (no DB writes) so the
    // list UI can be verified without cameras.
    if (qEnvironmentVariableIsSet("RL_MOCK_EVENTS")) {
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        const struct {
            const char *type;
            const char *cam;
            qint64 ago;
        } mock[] = {
            {"person", "Front Door", 45},   {"vehicle", "Driveway", 600},
            {"pet", "Backyard", 3600},      {"visitor", "Front Door", 7200},
            {"motion", "Side Gate", 90000},
        };
        m_all.clear();
        qint64 id = -1;
        for (const auto &m : mock) {
            EventRecord r;
            r.id = id--;
            r.type = QString::fromUtf8(m.type);
            r.camera = QString::fromUtf8(m.cam);
            r.timestamp = now - m.ago;
            m_all.append(r);
        }
        rebuildView();
    }
}

// ---- view ----

bool EventManager::matchesLocal(const EventRecord &e) const
{
    // A detection from an event-log host is the device's to list (records
    // from before it had its log are hidden); connectivity alerts stay ours.
    const bool health = e.type == QLatin1String("online") || e.type == QLatin1String("offline");
    if (!health && isLogHost(e.hostId))
        return false;
    QString type = e.type;
    if (type == QLatin1String("dog_cat"))
        type = QStringLiteral("pet");
    if (!m_filter.isEmpty() && type != m_filter)
        return false;
    if (!m_cameraFilter.isEmpty()) {
        // Host-wide health records: channel -1, or (rows from before that)
        // channel 0 under the host's own name on an NVR / Hub.
        bool hostWide = false, standalone = false;
        if (health) {
            const QVariantMap hi = m_devices->cameraInfo(m_devices->rowOfHost(e.hostId));
            standalone = hi.value(QStringLiteral("kind")).toString() != QLatin1String("nvr")
                         && hi.value(QStringLiteral("deviceType")).toInt() != 13
                         && m_devices->rowsOfHost(e.hostId).size() <= 1;
            hostWide = e.channel < 0
                       || (e.channel == 0 && !standalone && !e.camera.isEmpty()
                           && e.camera == hi.value(QStringLiteral("hostName")).toString());
        }
        if (!eventfilter::cameraMatches(m_cameraFilter, e.hostId, e.channel, hostWide, standalone))
            return false;
    }
    if (!m_dayFilter.isEmpty()
        && QDateTime::fromSecsSinceEpoch(e.timestamp).date().toString(Qt::ISODate) != m_dayFilter)
        return false;
    return true;
}

void EventManager::reload()
{
    m_all = m_db->recentEvents(kMaxEvents);
    rebuildView();
}

void EventManager::rebuildView()
{
    // A log that isn't finished hides everything older than the oldest event
    // it has sent so far: those slots may still hold its own older events.
    qint64 horizon = std::numeric_limits<qint64>::min();
    for (auto it = m_logHosts.cbegin(); it != m_logHosts.cend(); ++it) {
        const LogHost &h = it.value();
        // A delta search adds at the top only: the kept rows' own state counts.
        const bool finished = h.fetch == LogHost::Fetch::Delta ? h.olderFinished : h.finished;
        if (h.searched && !h.excluded && !finished && !h.rows.isEmpty())
            horizon = qMax(horizon, h.rows.constLast().start);
    }
    QVector<ViewItem> nv;
    for (int i = 0; i < m_all.size(); ++i) {
        const EventRecord &e = m_all.at(i);
        if (e.timestamp >= horizon && matchesLocal(e))
            nv.append({false, e.hostId, i, QString::number(e.id), e.timestamp});
    }
    for (auto it = m_logHosts.cbegin(); it != m_logHosts.cend(); ++it) {
        const LogHost &h = it.value();
        if (!h.searched || h.excluded)
            continue;
        for (int i = 0; i < h.rows.size(); ++i)
            if (h.rows.at(i).start >= horizon)
                nv.append({true, it.key(), i, h.rows.at(i).key, h.rows.at(i).start});
    }
    std::stable_sort(nv.begin(), nv.end(), [](const ViewItem &a, const ViewItem &b) { return a.ts > b.ts; });

    // Smallest change: keep the common head and tail, replace the middle, so
    // a page appended at the end or a record at the top doesn't reset the
    // list (and its scroll position).
    int p = 0;
    while (p < m_view.size() && p < nv.size() && m_view.at(p) == nv.at(p))
        ++p;
    int t = 0;
    while (t < m_view.size() - p && t < nv.size() - p
           && m_view.at(m_view.size() - 1 - t) == nv.at(nv.size() - 1 - t))
        ++t;
    const int removeCount = m_view.size() - p - t;
    const int insertCount = nv.size() - p - t;
    if (removeCount > 0) {
        beginRemoveRows({}, p, p + removeCount - 1);
        m_view.remove(p, removeCount);
        endRemoveRows();
    }
    if (insertCount > 0) {
        beginInsertRows({}, p, p + insertCount - 1);
        for (int i = 0; i < insertCount; ++i)
            m_view.insert(p + i, nv.at(p + i));
        endInsertRows();
    }
    m_view = nv; // same rows; refreshes the indices
    if (removeCount != 0 || insertCount != 0)
        emit countChanged();
}

int EventManager::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_view.size();
}

QString EventManager::dayText(qint64 ts) const
{
    // The date alone in the short numeric format; here the system's short
    // date.
    return QLocale().toString(QDateTime::fromSecsSinceEpoch(ts).date(), QLocale::ShortFormat);
}

QVariant EventManager::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_view.size())
        return {};
    const ViewItem &v = m_view.at(index.row());
    if (role == DayRole)
        return dayText(v.ts);
    if (role == TimestampRole)
        return v.ts;
    if (role == TimeTextRole) {
        // The time of day (the section header carries the date). Seconds
        // included, since events often bunch within a minute; 12/24-hour
        // follows the system locale.
        const QLocale locale;
        const bool twelveHour =
            locale.timeFormat(QLocale::ShortFormat).contains(QLatin1String("ap"), Qt::CaseInsensitive);
        return QDateTime::fromSecsSinceEpoch(v.ts).toString(twelveHour ? QStringLiteral("h:mm:ss AP")
                                                                       : QStringLiteral("HH:mm:ss"));
    }
    if (role == HostIdRole)
        return v.host;
    if (role == SourceRole)
        return v.log ? QStringLiteral("log") : QStringLiteral("app");
    if (!v.log) {
        const EventRecord &e = m_all.at(v.idx);
        switch (role) {
        case TypeRole: return e.type == QLatin1String("dog_cat") ? QStringLiteral("pet") : e.type;
        case TypesRole: return QStringList{e.type};
        case CameraRole: return e.camera;
        case ThumbnailRole: return e.thumbnail;
        case ChannelRole: return qMax(0, e.channel); // a host-wide record opens channel 0
        case EndRole: return e.timestamp;
        case HasRecFileRole: return true; // Playback decides
        case EncryptedRole: return false;
        case CoverStateRole: return QString();
        case EventRole: return QVariantMap();
        case FramesRole: return QStringList();
        case LinkageRole: return QString();
        case CrossTrackRole: return false;
        case DetailImageRole: return QString();
        case DetailTagsRole: return QStringList();
        case DetailLoadedRole: return false;
        }
        return {};
    }
    const LogRow &r = m_logHosts.value(v.host).rows.at(v.idx);
    switch (role) {
    case TypeRole: return r.type;
    case TypesRole: return r.types;
    case CameraRole: return cameraName(v.host, r.channel);
    case ThumbnailRole: return r.thumbnail;
    case ChannelRole: return r.channel;
    case EndRole: return r.end;
    case HasRecFileRole: return r.event.value(QStringLiteral("hasRecFile")).toBool();
    case EncryptedRole: return r.event.value(QStringLiteral("encrypted")).toBool();
    case CoverStateRole:
        if (r.event.value(QStringLiteral("deleted")).toBool())
            return QStringLiteral("deleted");
        if (!r.event.value(QStringLiteral("hasRecFile")).toBool())
            return QStringLiteral("none");
        return r.coverLocked ? QStringLiteral("locked") : QString();
    case EventRole: return r.event;
    case FramesRole: return r.frames;
    case LinkageRole: return r.linkage;
    case CrossTrackRole: {
        // description + footer unless trackInfo.isSingleTrackEvent.
        const QVariant ti = r.event.value(QStringLiteral("trackInfo"));
        return ti.isValid() && !ti.toMap().value(QStringLiteral("isSingleTrackEvent")).toBool();
    }
    case DetailImageRole:
    case DetailTagsRole:
    case DetailLoadedRole: {
        const Detail d = m_details.value(
            QString::number(v.host) + QLatin1Char('|') + r.event.value(QStringLiteral("detailId")).toString()
            + QLatin1Char('|')
            + r.event.value(QStringLiteral("trackInfo")).toMap().value(QStringLiteral("targetId")).toString());
        if (role == DetailImageRole)
            return d.imagePath;
        if (role == DetailTagsRole)
            return d.tags;
        return d.loaded;
    }
    }
    return {};
}

QHash<int, QByteArray> EventManager::roleNames() const
{
    return {
        {TypeRole, "type"},           {CameraRole, "camera"},         {TimestampRole, "timestamp"},
        {TimeTextRole, "timeText"},   {ThumbnailRole, "thumbnail"},   {HostIdRole, "hostId"},
        {ChannelRole, "channel"},     {SourceRole, "source"},         {DayRole, "day"},
        {EndRole, "endTime"},         {HasRecFileRole, "hasRecFile"}, {EncryptedRole, "encrypted"},
        {CoverStateRole, "coverState"}, {EventRole, "event"},         {TypesRole, "types"},
        {FramesRole, "frames"},       {LinkageRole, "linkage"},       {CrossTrackRole, "crossTrack"},
        {DetailImageRole, "detailImage"}, {DetailTagsRole, "detailTags"}, {DetailLoadedRole, "detailLoaded"},
    };
}

QString EventManager::cameraName(qint64 hostId, int channel) const
{
    // The channel's device name, else the event's.
    const int row = m_devices->rowOfHostChannel(hostId, channel);
    if (row >= 0) {
        const QVariantMap ci = m_devices->cameraInfo(row);
        if (ci.value(QStringLiteral("channel")).toInt() == channel)
            return ci.value(QStringLiteral("name")).toString();
    }
    return tr("Channel %1").arg(channel + 1);
}

// ---- filters ----

QString EventManager::cameraFilterLabel() const
{
    qint64 host = 0;
    int channel = 0;
    if (!eventfilter::parseCameraKey(m_cameraFilter, &host, &channel))
        return {};
    return cameraName(host, channel);
}

void EventManager::setFilter(const QString &filter)
{
    if (m_filter == filter)
        return;
    m_filter = filter;
    emit filterChanged();
    rebuildView();
    startAllSearches();
}

void EventManager::setCameraFilter(const QString &key)
{
    // "hostId:channel"; anything else (an older build's camera name) means
    // all cameras.
    const QString k = eventfilter::parseCameraKey(key, nullptr, nullptr) ? key : QString();
    if (m_cameraFilter == k)
        return;
    m_cameraFilter = k;
    emit cameraFilterChanged();
    emit cameraFilterLabelChanged();
    rebuildView();
    startAllSearches();
}

void EventManager::setDayFilter(const QString &day)
{
    const QString d = QDate::fromString(day, Qt::ISODate).isValid() ? day : QString();
    if (m_dayFilter == d)
        return;
    m_dayFilter = d;
    emit dayFilterChanged();
    rebuildView();
    startAllSearches();
}

void EventManager::updateTypeChoices()
{
    // Visitor, md, people, vehicle, non-motor vehicle, animal, other, face,
    // package, sound, cry, lmsg, io, rf, pir, videoloss, crossline,
    // intrusion, loitering, legacy, loss, tamper, unlock (our keys).
    static const char *order[] = {"visitor", "motion", "person", "vehicle", "nonMotorVehicle", "pet",
                                  "other", "face", "package", "sound", "cry", "lmsg", "io", "rf",
                                  "pir", "videoloss", "crossline", "intrusion", "loitering",
                                  "legacy", "loss", "tamper", "unlock"};
    QSet<QString> have;
    // Devices without a log: the types this app records.
    if (!m_otherHosts.isEmpty() || m_logHosts.isEmpty())
        for (const char *t : {"person", "vehicle", "pet", "visitor", "motion", "face", "package"})
            have.insert(QString::fromLatin1(t));
    for (const LogHost &h : std::as_const(m_logHosts))
        for (const QString &t : h.types)
            have.insert(typeKeyFor(t));
    QStringList out;
    for (const char *t : order)
        if (have.remove(QString::fromLatin1(t)))
            out << QString::fromLatin1(t);
    QStringList rest = have.values();
    rest.sort();
    out += rest;
    if (out != m_typeChoices) {
        m_typeChoices = out;
        emit typeChoicesChanged();
    }
    if (!m_filter.isEmpty() && !m_typeChoices.contains(m_filter))
        setFilter(QString());
}

// ---- event-log hosts ----

void EventManager::saveLogHosts() const
{
    QJsonObject o;
    for (auto it = m_logHosts.cbegin(); it != m_logHosts.cend(); ++it)
        o.insert(QString::number(it.key()),
                 QJsonObject{{QStringLiteral("types"), QJsonArray::fromStringList(it.value().types)},
                             {QStringLiteral("eventTypeList"), it.value().eventTypeList}});
    QSettings().setValue(QStringLiteral("events/logHosts"), QJsonDocument(o).toJson(QJsonDocument::Compact));
}

void EventManager::scanHosts()
{
    QSet<qint64> present;
    QSet<qint64> others;
    for (int r = 0; r < m_devices->rowCount(); ++r) {
        const QVariantMap ci = m_devices->cameraInfo(r);
        if (ci.isEmpty() || ci.value(QStringLiteral("kind")).toString() == QLatin1String("stream"))
            continue;
        const qint64 host = ci.value(QStringLiteral("hostId")).toLongLong();
        if (present.contains(host))
            continue;
        present.insert(host);
        if (!isLogHost(host))
            others.insert(host);
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        if (!m_gatesAsked.contains(host) && ci.value(QStringLiteral("online")).toBool()
            && nowMs - m_gatesPending.value(host, 0) > 30000) { // one request in flight
            m_gatesPending.insert(host, nowMs);
            m_devices->fetchFeature(r, QStringLiteral("hostEntryGates"));
        }
    }
    bool changed = others != m_otherHosts;
    m_otherHosts = others;
    // A removed device takes its log with it.
    for (auto it = m_logHosts.begin(); it != m_logHosts.end();) {
        if (!present.contains(it.key()) && m_devices->rowCount() > 0) {
            it = m_logHosts.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) {
        saveLogHosts();
        updateTypeChoices();
        rebuildView();
    }
}

void EventManager::onFeatureLoaded(int row, const QString &name, const QVariantMap &value, bool supported)
{
    if (name == QLatin1String("storage")) {
        // No disk -> none, none formatted -> not_format, else normal.
        const qint64 host = m_devices->cameraInfo(row).value(QStringLiteral("hostId")).toLongLong();
        auto it = m_logHosts.find(host);
        if (it == m_logHosts.end() || !it->storage.isEmpty() || value.isEmpty())
            return; // empty: the device wasn't ready; the gates restart the search
        const QVariantList disks = value.value(QStringLiteral("hardDisk")).toList();
        bool formatted = false;
        for (const QVariant &d : disks)
            formatted = formatted || d.toMap().value(QStringLiteral("format")).toBool();
        it->storage = disks.isEmpty() ? QStringLiteral("none")
                      : formatted     ? QStringLiteral("normal")
                                      : QStringLiteral("not_format");
        it->storageTypes = value.value(QStringLiteral("range")).toMap().value(QStringLiteral("storageType")).toStringList();
        if (m_active)
            startSearch(host);
        return;
    }
    if (name == QLatin1String("aiBoostInfo") || name == QLatin1String("summaryReportInfo")) {
        // Not supported.
        const qint64 host = m_devices->cameraInfo(row).value(QStringLiteral("hostId")).toLongLong();
        auto sh = m_summaryHosts.find(host);
        if (sh == m_summaryHosts.end() || !sh->structAsked || sh->structDone)
            return;
        const QVariantMap range = value.value(QStringLiteral("range")).toMap();
        if (!supported) {
            sh->structDone = sh->structFailed = true;
        } else if (name == QLatin1String("aiBoostInfo")) {
            if (range.value(QStringLiteral("boostAbility")).toStringList().contains(QStringLiteral("summaryReport"))) {
                m_devices->fetchFeature(row, QStringLiteral("summaryReportInfo"));
                return;
            }
            sh->structDone = true;
        } else {
            sh->ability = range.value(QStringLiteral("ability")).toStringList();
            sh->structured = sh->ability.contains(QStringLiteral("alarmTypes"));
            sh->structDone = true;
            if (sh->structured && sh->crossSupported && !m_logHosts.contains(host))
                m_devices->fetchFeature(row, QStringLiteral("crossCameraTrack"));
        }
        emit summaryHostsChanged();
        return;
    }
    if (name == QLatin1String("crossCameraTrack")) {
        const qint64 host = m_devices->cameraInfo(row).value(QStringLiteral("hostId")).toLongLong();
        if (auto sh = m_summaryHosts.find(host); sh != m_summaryHosts.end() && sh->crossSupported) {
            const bool was = sh->crossEnable;
            sh->crossEnable = supported && value.value(QStringLiteral("enable")).toBool();
            if (was != sh->crossEnable)
                emit summaryHostsChanged();
        }
        auto it = m_logHosts.find(host);
        if (it == m_logHosts.end() || !it->crossSupported)
            return; // (also a read / write of the settings page: kept in step)
        const bool before = crossCameraAvailable();
        if (!supported && !it->crossLoaded) {
            // The support fetch's read failed (no catch, the whole fetch
            // rejects). A settings page read/write is not this.
            it->crossLoaded = true;
            it->crossEnable = false;
            it->supportFailed = true;
            if (before != crossCameraAvailable())
                emit crossCameraChanged();
            if (m_active)
                startSearch(host);
            return;
        }
        it->crossLoaded = true;
        const bool was = it->crossEnable;
        it->crossEnable = supported && value.value(QStringLiteral("enable")).toBool();
        emit summaryHostsChanged();
        if (before != crossCameraAvailable())
            emit crossCameraChanged();
        if (m_active && (it->waiting || was != it->crossEnable))
            startSearch(host);
        return;
    }
    if (name == QLatin1String("accessUserCfg")) {
        const qint64 host = m_devices->cameraInfo(row).value(QStringLiteral("hostId")).toLongLong();
        if (auto sh = m_summaryHosts.find(host); sh != m_summaryHosts.end() && sh->authCode) {
            const int was = sh->playback;
            sh->playback = !supported || value.isEmpty()
                               ? -1
                               : (bcfeatures::accessUserPlaybackAllowed(value, m_devices->loginUserName(row)) ? 1 : 0);
            if (was != sh->playback)
                emit summaryHostsChanged();
        }
        auto it = m_logHosts.find(host);
        if (it == m_logHosts.end() || !it->authCode)
            return;
        if (!supported || value.isEmpty()) {
            it->supportFailed = true;
            it->playback = -1;
            it->channelAbility.clear();
        } else {
            it->playback = bcfeatures::accessUserPlaybackAllowed(value, m_devices->loginUserName(row)) ? 1 : 0;
            // the same accessUser's channelAbility filters the search's
            // devices (DeviceManagerEventLog.cpp).
            it->channelAbility = bcfeatures::accessUserChannelAbility(value, m_devices->loginUserName(row));
            it->allowedKnown = false;
        }
        emit summaryHostsChanged();
        if (m_active)
            startSearch(host);
        return;
    }
    if (name != QLatin1String("hostEntryGates") || !supported)
        return;
    const QVariantMap ci = m_devices->cameraInfo(row);
    if (ci.isEmpty())
        return;
    const qint64 host = ci.value(QStringLiteral("hostId")).toLongLong();
    const QVariantMap g = value.value(QStringLiteral("range")).toMap();
    if (g.isEmpty())
        return;
    m_gatesAsked.insert(host);
    const bool log = g.value(QStringLiteral("eventLog")).toBool();
    {
        // Sits on the Hub and NVR profiles only.
        const int type = g.value(QStringLiteral("deviceType")).toInt();
        const bool hub = type == 13, nvr = ci.value(QStringLiteral("kind")).toString() == QLatin1String("nvr");
        if (hub || nvr) {
            SummaryHost &sh = m_summaryHosts[host];
            const bool auth = g.value(QStringLiteral("authCode")).toBool();
            if (auth && !sh.authCode && !log)
                m_devices->fetchFeature(row, QStringLiteral("accessUserCfg"));
            sh.hub = hub;
            sh.nvr = nvr;
            sh.aiBoost = g.value(QStringLiteral("aiBoost")).toBool();
            sh.crossSupported = g.value(QStringLiteral("crossCamera")).toBool();
            sh.row = row;
            if (sh.aiBoost && !sh.structAsked) {
                sh.structAsked = true;
                m_devices->fetchFeature(row, QStringLiteral("aiBoostInfo"));
            }
            sh.briefChannelCount = g.value(QStringLiteral("eventBriefChannelAlarmCount")).toBool();
            sh.authCode = auth;
            if (!auth)
                sh.playback = -1;
        } else {
            m_summaryHosts.remove(host);
        }
        emit summaryHostsChanged();
    }
    if (!log) {
        if (m_logHosts.remove(host)) {
            saveLogHosts();
            reload();
        }
        if (!m_otherHosts.contains(host)) {
            m_otherHosts.insert(host);
            updateTypeChoices();
        }
        return;
    }
    const bool fresh = !m_logHosts.contains(host);
    LogHost &h = m_logHosts[host];
    m_otherHosts.remove(host);
    const QStringList before = h.types;
    h.eventTypeList = g.value(QStringLiteral("eventTypeList")).toBool();
    h.hub = g.value(QStringLiteral("deviceType")).toInt() == 13;
    const bool crossBefore = crossCameraAvailable();
    h.crossSupported = g.value(QStringLiteral("crossCamera")).toBool();
    if (!h.crossSupported) {
        h.crossLoaded = false;
        h.crossEnable = false;
    } else if (!h.crossLoaded) {
        m_devices->fetchFeature(row, QStringLiteral("crossCameraTrack"));
    }
    if (crossBefore != crossCameraAvailable())
        emit crossCameraChanged();
    h.authCode = g.value(QStringLiteral("authCode")).toBool();
    if (!h.authCode)
        h.playback = -1;
    else if (h.playback < 0 && !h.supportFailed)
        m_devices->fetchFeature(row, QStringLiteral("accessUserCfg"));
    QStringList types;
    for (const QVariant &t : g.value(QStringLiteral("eventLogTypes")).toList())
        if (t.toString() != QLatin1String("answer") && t.toString() != QLatin1String("linkage"))
            types << t.toString();
    if (!h.eventTypeList) {
        h.types = types;
        h.typesLoaded = true;
    } else if (!h.typesLoaded) {
        m_devices->fetchEventTypes(row);
    }
    if (fresh || h.types != before)
        qCInfo(lcCore).noquote() << "events: host" << host << "has an event log, types"
                                 << h.types.join(QLatin1Char(',')) << (h.eventTypeList ? "(type list asked)" : "");
    saveLogHosts();
    updateTypeChoices();
    if (fresh)
        reload(); // its recorded detections leave the list
    if (m_active && h.typesLoaded && (fresh || !h.searched || h.waiting || h.failed || h.types != before))
        startSearch(host);
}

void EventManager::onEventTypes(int row, bool ok, const QStringList &types)
{
    const qint64 host = m_devices->cameraInfo(row).value(QStringLiteral("hostId")).toLongLong();
    auto it = m_logHosts.find(host);
    if (it == m_logHosts.end())
        return;
    if (!ok) {
        // No type list: the search can't start; Refresh asks again.
        it->typesLoaded = false;
        it->waiting = false;
        it->loading = false;
        it->failed = true;
        it->searched = true;
        emit searchStateChanged();
        return;
    }
    QStringList kept;
    for (const QString &t : types)
        if (t != QLatin1String("answer") && t != QLatin1String("linkage"))
            kept << t;
    it->types = kept;
    it->typesLoaded = true;
    saveLogHosts();
    updateTypeChoices();
    if (m_active)
        startSearch(host);
}

QVariantMap EventManager::searchFilter(qint64 hostId, bool *excluded) const
{
    // logTypeBits LINKAGE, desc, notSearchVideo; the date range (default
    // [none, now], today too); the alarm types (sent even when empty);
    // devices, resolved from the device by the search worker (scope.
    // DeviceManagerEventLog.cpp).
    *excluded = false;
    const LogHost &h = m_logHosts.value(hostId);
    QVariantList types;
    for (const QString &t : h.types)
        if (m_filter.isEmpty() || typeKeyFor(t) == m_filter)
            types << t;
    if (!m_filter.isEmpty() && types.isEmpty()) {
        *excluded = true; // a chip of another device's type
        return {};
    }
    const int hostRow = m_devices->rowOfHost(hostId);
    const QVariantMap hostInfo = m_devices->cameraInfo(hostRow);
    const int deviceType = hostInfo.value(QStringLiteral("deviceType")).toInt();
    QString kind = QStringLiteral("ipc");
    if (deviceType == 13)
        kind = QStringLiteral("hub");
    else if (hostInfo.value(QStringLiteral("kind")).toString() == QLatin1String("nvr"))
        kind = QStringLiteral("nvr");
    QVariantList known, channels;
    for (const QVariant &rv : m_devices->rowsOfHost(hostId)) {
        const QVariantMap ci = m_devices->cameraInfo(rv.toInt());
        known << QVariantMap{{QStringLiteral("channel"), ci.value(QStringLiteral("channel"))},
                             {QStringLiteral("uid"), ci.value(QStringLiteral("uid"))}};
        if (!m_cameraFilter.isEmpty()
            && eventfilter::cameraMatches(m_cameraFilter, hostId, ci.value(QStringLiteral("channel")).toInt()))
            channels << ci.value(QStringLiteral("channel"));
    }
    if (!m_cameraFilter.isEmpty() && channels.isEmpty()) {
        *excluded = true; // the camera isn't on this device
        return {};
    }
    const QVariantMap scope{{QStringLiteral("kind"), kind},
                            {QStringLiteral("channels"), channels},
                            {QStringLiteral("known"), known},
                            {QStringLiteral("multiChannel"), hostInfo.value(QStringLiteral("lensCount")).toInt() > 1}};
    QVariantMap scopeAuth = scope;
    if (h.authCode && !h.channelAbility.isEmpty() && kind != QLatin1String("ipc"))
        scopeAuth.insert(QStringLiteral("channelAbility"), h.channelAbility);
    QString start, end = QDateTime::currentDateTime().toString(QLatin1String(kTimeFormat));
    if (!m_dayFilter.isEmpty()) {
        const QDate d = QDate::fromString(m_dayFilter, Qt::ISODate);
        start = QDateTime(d, QTime(0, 0)).toString(QLatin1String(kTimeFormat));
        end = QDateTime(d, QTime(23, 59, 59)).toString(QLatin1String(kTimeFormat));
    }
    return {{QStringLiteral("scope"), scopeAuth},
            {QStringLiteral("alarmTypes"), types},
            {QStringLiteral("start"), start},
            {QStringLiteral("end"), end},
            {QStringLiteral("logTypeBits"), 1},
            {QStringLiteral("desc"), true},
            {QStringLiteral("notSearchVideo"), true},
            // mode and onlySearchCluster (the switch, default false).
            {QStringLiteral("mode"), h.crossEnable ? 4 : 0},
            {QStringLiteral("onlySearchCluster"), h.crossEnable && m_crossOnly}};
}

// A delta search reaches this far back past the newest kept row, so an
// event still running when the list was last read comes back with its new
// end; in cross-camera mode a track can grow for up to a cluster span.
static constexpr qint64 kDeltaOverlapSecs = 10 * 60;
static constexpr qint64 kDeltaOverlapCrossSecs = 30 * 60;

QString EventManager::filterSig(const QVariantMap &filter) const
{
    QVariantMap f = filter;
    f.remove(QStringLiteral("start"));
    f.remove(QStringLiteral("end"));
    f.remove(QStringLiteral("seq"));
    f.insert(QStringLiteral("day"), m_dayFilter);
    return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(f)).toJson(QJsonDocument::Compact));
}

// The same event seen twice (its end and types can grow while it runs).
QString EventManager::rowStem(const LogRow &r)
{
    return QStringLiteral("%1|%2|%3|%4")
        .arg(r.event.value(QStringLiteral("uid")).toString(),
             r.event.value(QStringLiteral("logicChn")).toString())
        .arg(r.channel)
        .arg(r.start);
}

// The finished delta search's rows replace the kept ones from its start on
// (and any kept row it returned again), newest first; a row seen again keeps
// its fetched cover.
void EventManager::mergeDelta(LogHost &h)
{
    QSet<QString> fresh;
    for (const LogRow &d : std::as_const(h.deltaRows))
        fresh.insert(rowStem(d));
    QHash<QString, LogRow> replaced;
    QVector<LogRow> merged = h.deltaRows;
    QVector<LogRow> kept;
    for (const LogRow &r : std::as_const(h.rows)) {
        const QString st = rowStem(r);
        if (r.start >= h.deltaFrom || fresh.contains(st)) {
            if (!replaced.contains(st))
                replaced.insert(st, r);
            continue;
        }
        kept.append(r);
    }
    for (LogRow &d : merged) {
        const auto o = replaced.constFind(rowStem(d));
        if (o != replaced.constEnd() && d.thumbnail.isEmpty()) {
            d.thumbnail = o->thumbnail;
            d.frames = o->frames;
            d.coverKey = o->coverKey;
            d.coverLocked = o->coverLocked;
        }
    }
    merged += kept;
    std::stable_sort(merged.begin(), merged.end(),
                     [](const LogRow &a, const LogRow &b) { return a.start > b.start; });
    h.keys.clear();
    for (LogRow &r : merged) {
        const QString base = r.key.section(QLatin1Char('#'), 0, 0);
        r.key = base;
        for (int n = 2; h.keys.contains(r.key); ++n)
            r.key = base + QLatin1Char('#') + QString::number(n);
        h.keys.insert(r.key);
    }
    h.rows = merged;
    h.deltaRows.clear();
}

void EventManager::startSearch(qint64 hostId, LogHost::Fetch fetch)
{
    auto it = m_logHosts.find(hostId);
    if (it == m_logHosts.end())
        return;
    LogHost &h = *it;
    const int row = m_devices->rowOfHost(hostId);
    if (fetch != LogHost::Fetch::Top) {
        // Go on from the kept rows only when they were searched with this
        // same filter and nothing stands in the search's way; else afresh.
        bool excl = true;
        QVariantMap f;
        const bool ready = row >= 0 && h.searched && !h.rows.isEmpty() && !h.failed && !h.waiting
                           && h.storage == QLatin1String("normal") && !h.supportFailed
                           && !(h.authCode && h.playback != 1) && h.typesLoaded
                           && !(h.crossSupported && !h.crossLoaded);
        if (ready)
            f = searchFilter(hostId, &excl);
        if (!ready || excl || filterSig(f) != h.cacheSig) {
            fetch = LogHost::Fetch::Top;
        } else {
            h.seq++;
            h.fetch = fetch;
            h.loading = true;
            qint64 newest = 0, oldest = std::numeric_limits<qint64>::max();
            for (const LogRow &r : std::as_const(h.rows)) {
                newest = qMax(newest, r.start);
                oldest = qMin(oldest, r.start);
            }
            if (fetch == LogHost::Fetch::Delta) {
                h.olderFinished = h.finished;
                h.finished = false;
                h.deltaRows.clear();
                h.deltaFrom = newest - (h.crossEnable ? kDeltaOverlapCrossSecs : kDeltaOverlapSecs);
                const qint64 from = parseTime(f.value(QStringLiteral("start")).toString());
                if (from > 0)
                    h.deltaFrom = qMax(h.deltaFrom, from); // a one-day filter's own start
                f.insert(QStringLiteral("start"), QDateTime::fromSecsSinceEpoch(h.deltaFrom)
                                                      .toString(QLatin1String(kTimeFormat)));
            } else {
                f.insert(QStringLiteral("end"), QDateTime::fromSecsSinceEpoch(oldest)
                                                    .toString(QLatin1String(kTimeFormat)));
            }
            qCInfo(lcCore).noquote() << "events: host" << hostId
                                     << (fetch == LogHost::Fetch::Delta ? "new events since" : "older events before")
                                     << f.value(fetch == LogHost::Fetch::Delta ? QStringLiteral("start")
                                                                                : QStringLiteral("end")).toString()
                                     << "(" << h.rows.size() << "kept )";
            f.insert(QStringLiteral("seq"), h.seq);
            m_devices->fetchEventLogs(row, f);
            rebuildView();
            emit searchStateChanged();
            return;
        }
    }
    h.fetch = LogHost::Fetch::Top;
    h.deltaRows.clear();
    h.seq++;
    h.failed = false;
    h.searched = true;
    h.rows.clear();
    h.keys.clear();
    h.clusters.clear();
    h.finished = false;
    if (row < 0) {
        h.waiting = true; // the device isn't listed yet: onFeatureLoaded starts it
        h.loading = false;
        h.excluded = false;
        rebuildView();
        emit searchStateChanged();
        return;
    }
    if (h.storage.isEmpty()) {
        h.waiting = true; // The storage status first
        h.loading = true;
        h.excluded = false;
        m_devices->fetchFeature(row, QStringLiteral("storage"));
        rebuildView();
        emit searchStateChanged();
        return;
    }
    if (h.storage != QLatin1String("normal")) {
        h.waiting = false;
        h.loading = false;
        h.excluded = true;
        h.finished = true;
        m_devices->cancelEventLogs(row);
        rebuildView();
        emit searchStateChanged();
        return;
    }
    if (h.supportFailed) {
        // A failed 795 / 511 read fails the whole support fetch; Refresh asks
        // again.
        h.waiting = false;
        h.loading = false;
        h.failed = true;
        h.excluded = false;
        rebuildView();
        emit searchStateChanged();
        return;
    }
    if (h.authCode && h.playback == 0) {
        h.waiting = false;
        h.loading = false;
        h.excluded = true;
        h.finished = true;
        m_devices->cancelEventLogs(row);
        rebuildView();
        emit searchStateChanged();
        return;
    }
    h.waiting = !h.typesLoaded || row < 0 || (h.crossSupported && !h.crossLoaded) || (h.authCode && h.playback < 0);
    if (h.waiting && !h.typesLoaded && h.eventTypeList && row >= 0)
        m_devices->fetchEventTypes(row); // asked again (Refresh after a failure)
    if (h.waiting) {
        // Types still on their way (gates / wire 745) or the device isn't
        // listed yet: onFeatureLoaded / onEventTypes start it.
        h.loading = row >= 0;
        h.excluded = false;
        rebuildView();
        emit searchStateChanged();
        return;
    }
    bool excluded = false;
    QVariantMap f = searchFilter(hostId, &excluded);
    h.excluded = excluded;
    if (excluded) {
        m_devices->cancelEventLogs(row);
        h.loading = false;
        h.finished = true;
    } else {
        h.loading = true;
        h.cacheSig = filterSig(f);
        f.insert(QStringLiteral("seq"), h.seq);
        m_devices->fetchEventLogs(row, f);
    }
    rebuildView();
    emit searchStateChanged();
}

void EventManager::startAllSearches()
{
    if (!m_active) {
        // Next time the page is shown.
        for (LogHost &h : m_logHosts)
            h.searched = false;
        return;
    }
    if (m_newEvents) {
        m_newEvents = false;
        emit newEventsChanged();
    }
    const QList<qint64> hosts = m_logHosts.keys();
    for (qint64 host : hosts)
        startSearch(host);
}

void EventManager::onEventLogs(int row, const QVariantMap &page)
{
    qint64 host = page.value(QStringLiteral("hostId"), -1).toLongLong();
    if (host < 0)
        host = m_devices->cameraInfo(row).value(QStringLiteral("hostId")).toLongLong();
    auto it = m_logHosts.find(host);
    if (it == m_logHosts.end())
        return;
    LogHost &h = *it;
    if (page.value(QStringLiteral("filter")).toMap().value(QStringLiteral("seq")).toInt() != h.seq)
        return;
    if (page.contains(QStringLiteral("clusterDone"))) {
        // The end of a cluster follow: no rows for the list, which keeps its
        // own page state; the search may have ended.
        if (page.value(QStringLiteral("finished")).toBool()) {
            h.finished = true;
            h.loading = false;
        }
        applyClusterPage(host, h, page);
        rebuildView();
        emit searchStateChanged();
        return;
    }
    if (page.contains(QStringLiteral("allowedChannels"))) {
        QSet<int> kept;
        for (const QVariant &c : page.value(QStringLiteral("allowedChannels")).toList())
            kept.insert(c.toInt());
        const bool changed = !h.allowedKnown || h.allowed != kept;
        h.allowedKnown = true;
        h.allowed = kept;
        if (changed)
            emit summaryHostsChanged(); // cameraListed readers re-read
    }
    if (!page.value(QStringLiteral("ok")).toBool() && h.fetch == LogHost::Fetch::Delta) {
        // The kept list stays as it was; the next showing asks again.
        qCWarning(lcCore).noquote() << "events: host" << host << "new-events search failed; the kept list stays";
        h.loading = false;
        h.finished = h.olderFinished;
        h.fetch = LogHost::Fetch::Top;
        h.deltaRows.clear();
        h.autoDelta = false;
        h.autoRetries = 0;
        emit searchStateChanged();
        rebuildView();
        return;
    }
    if (!page.value(QStringLiteral("ok")).toBool()) {
        h.loading = false;
        h.failed = true;
        emit searchStateChanged();
        rebuildView();
        return;
    }
    for (const QVariant &v : page.value(QStringLiteral("events")).toList()) {
        const QVariantMap ev = v.toMap();
        LogRow r;
        r.event = ev;
        r.channel = ev.value(QStringLiteral("channel")).toInt();
        // A device matched by uid takes its channel from the channel list.
        const QString evUid = ev.value(QStringLiteral("uid")).toString();
        if (!evUid.isEmpty())
            for (const QVariant &rv : m_devices->rowsOfHost(host)) {
                const QVariantMap ci = m_devices->cameraInfo(rv.toInt());
                if (ci.value(QStringLiteral("uid")).toString() == evUid) {
                    r.channel = ci.value(QStringLiteral("channel")).toInt();
                    r.event.insert(QStringLiteral("channel"), r.channel);
                    break;
                }
            }
        // The source uid's device name, else the uid.
        const QString source = ev.value(QStringLiteral("linkage")).toMap().value(QStringLiteral("source")).toString();
        if (!source.isEmpty()) {
            r.linkage = source;
            for (const QVariant &rv : m_devices->rowsOfHost(host)) {
                const QVariantMap ci = m_devices->cameraInfo(rv.toInt());
                if (ci.value(QStringLiteral("uid")).toString() == source) {
                    r.linkage = ci.value(QStringLiteral("name")).toString();
                    break;
                }
            }
        }
        r.start = parseTime(ev.value(QStringLiteral("start")).toString());
        r.end = qMax(r.start, parseTime(ev.value(QStringLiteral("end")).toString()));
        if (r.start <= 0)
            continue;
        r.types = bcfeatures::eventLogRnTypes(ev.value(QStringLiteral("alarmType")).toString());
        // The row's type: the first that isn't plain motion (an AI event
        // also carries md), else motion.
        QString main;
        for (const QString &t : std::as_const(r.types))
            if (t != QLatin1String("md") && t != QLatin1String("linkage")) {
                main = t;
                break;
            }
        if (main.isEmpty() && r.types.contains(QLatin1String("md")))
            main = QStringLiteral("md");
        r.type = main.isEmpty() ? QStringLiteral("other") : typeKeyFor(main);
        const QString uid = ev.value(QStringLiteral("uid")).toString();
        r.key = QStringLiteral("%1-%2_%3-%4-%5-%6")
                    .arg(uid.isEmpty() ? QStringLiteral("uid") : uid,
                         ev.contains(QStringLiteral("logicChn")) ? ev.value(QStringLiteral("logicChn")).toString()
                                                                 : QStringLiteral("logicChn"))
                    .arg(r.channel)
                    .arg(r.types.join(QString()))
                    .arg(r.start)
                    .arg(r.end);
        if (h.fetch == LogHost::Fetch::Delta) {
            h.deltaRows.append(r); // keyed when merged
            continue;
        }
        if (h.fetch == LogHost::Fetch::Older && h.keys.contains(r.key))
            continue; // the oldest kept second, listed already
        // Identical events are kept; the list's identity key gets a counter.
        for (int n = 2; h.keys.contains(r.key); ++n)
            r.key = r.key.section(QLatin1Char('#'), 0, 0) + QLatin1Char('#') + QString::number(n);
        h.keys.insert(r.key);
        h.rows.append(r);
    }
    if (h.fetch == LogHost::Fetch::Delta) {
        applyClusterPage(host, h, page);
        if (!page.value(QStringLiteral("finished")).toBool()) {
            // Page on to the end of the (short) new range, then merge.
            if (m_devices->moreEventLogs(row))
                return;
        }
        const int before = h.rows.size();
        mergeDelta(h);
        const int added = h.rows.size() - before;
        qCInfo(lcCore).noquote() << "events: host" << host << "list updated," << added << "rows added";
        h.loading = false;
        h.finished = h.olderFinished;
        h.fetch = LogHost::Fetch::Top;
        // A detection whose event wasn't in the log yet: look once more.
        if (h.autoDelta && added == 0 && h.autoRetries < 1) {
            ++h.autoRetries;
            queueAutoDelta(host, kAutoDeltaRetryMs);
        } else if (h.autoDelta) {
            h.autoRetries = 0;
        }
        h.autoDelta = false;
        rebuildView();
        emit searchStateChanged();
        return;
    }
    h.loading = false;
    if (page.value(QStringLiteral("finished")).toBool())
        h.finished = true;
    applyClusterPage(host, h, page);
    rebuildView();
    emit searchStateChanged();
}

void EventManager::loadMore()
{
    if (!m_active)
        return;
    // The log(s) whose oldest event is the newest among the unfinished ones
    // hold the list back: ask them for their next page.
    qint64 horizon = std::numeric_limits<qint64>::min();
    for (const LogHost &h : std::as_const(m_logHosts))
        if (h.searched && !h.excluded && !h.finished && !h.rows.isEmpty())
            horizon = qMax(horizon, h.rows.constLast().start);
    for (auto it = m_logHosts.begin(); it != m_logHosts.end(); ++it) {
        LogHost &h = *it;
        if (!h.searched || h.excluded || h.finished || h.loading || h.failed || h.rows.isEmpty()
            || h.rows.constLast().start != horizon)
            continue;
        const int row = m_devices->rowOfHost(it.key());
        if (row < 0)
            continue;
        if (m_devices->moreEventLogs(row))
            h.loading = true;
        else
            // Its search ended (the page was hidden, a delta search ran, or
            // the device reconnected): go on from the oldest kept row.
            startSearch(it.key(), LogHost::Fetch::Older);
    }
    emit searchStateChanged();
}

void EventManager::refresh()
{
    for (auto it = m_logHosts.begin(); it != m_logHosts.end(); ++it) {
        it->storage.clear(); // read again
        it->supportFailed = false;
        if (it->authCode) {
            it->playback = -1;
            const int row = m_devices->rowOfHost(it.key());
            if (row >= 0)
                m_devices->fetchFeature(row, QStringLiteral("accessUserCfg"));
        }
        if (it->crossSupported) {
            it->crossLoaded = false;
            const int row = m_devices->rowOfHost(it.key());
            if (row >= 0)
                m_devices->fetchFeature(row, QStringLiteral("crossCameraTrack"));
        }
    }
    startAllSearches();
}

void EventManager::queueAutoDelta(qint64 hostId, int delayMs)
{
    m_autoHosts.insert(hostId);
    // A burst of detections shares one search: the first one sets the time.
    if (!m_autoTimer->isActive())
        m_autoTimer->start(delayMs);
}

void EventManager::runAutoDeltas()
{
    if (!m_active) {
        m_autoHosts.clear();
        return;
    }
    const QSet<qint64> hosts = std::exchange(m_autoHosts, {});
    for (qint64 host : hosts) {
        auto it = m_logHosts.find(host);
        if (it == m_logHosts.end())
            continue;
        if (it->loading) {
            queueAutoDelta(host, kAutoDeltaDelayMs); // after the running search
            continue;
        }
        startSearch(host, LogHost::Fetch::Delta);
        it = m_logHosts.find(host);
        if (it != m_logHosts.end() && it->fetch == LogHost::Fetch::Delta)
            it->autoDelta = true;
    }
}

void EventManager::setFollowing(bool following)
{
    if (m_following == following)
        return;
    m_following = following;
    // Back at the top with new events waiting: load them.
    if (following && m_active && m_newEvents)
        loadNew();
}

void EventManager::loadNew()
{
    if (m_newEvents) {
        m_newEvents = false;
        emit newEventsChanged();
    }
    if (!m_active)
        return;
    const QList<qint64> hosts = m_logHosts.keys();
    for (qint64 host : hosts) {
        if (m_logHosts.value(host).loading)
            queueAutoDelta(host, kAutoDeltaDelayMs);
        else
            startSearch(host, LogHost::Fetch::Delta);
    }
}

void EventManager::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (!active) {
        // Free the devices' search handles.
        for (auto it = m_logHosts.begin(); it != m_logHosts.end(); ++it) {
            const int row = m_devices->rowOfHost(it.key());
            if (row >= 0)
                m_devices->cancelEventLogs(row);
            it->loading = false;
            if (it->fetch == LogHost::Fetch::Delta) {
                it->finished = it->olderFinished; // the kept list as it was
                it->deltaRows.clear();
            }
            it->fetch = LogHost::Fetch::Top;
            it->autoDelta = false;
            it->autoRetries = 0;
        }
        m_autoTimer->stop();
        m_autoHosts.clear();
        clearDetails(); // the details' cache dir goes with the list
        emit searchStateChanged();
        return;
    }
    // The list loads afresh each time its page opens. Ours keeps the list it
    // had and asks each device only for what's new since (a delta search),
    // unless the filter changed meanwhile; the searches themselves were
    // closed when the page was hidden.
    m_stale = false;
    // the list's filter starts without onlySearchCluster on each mount: the
    // switch is off again.
    if (m_crossOnly) {
        m_crossOnly = false;
        emit crossCameraChanged();
    }
    if (m_newEvents) {
        m_newEvents = false;
        emit newEventsChanged();
    }
    const QList<qint64> hosts = m_logHosts.keys();
    for (qint64 host : hosts)
        startSearch(host, LogHost::Fetch::Delta);
}

QString EventManager::storageError() const
{
    for (const LogHost &h : m_logHosts) {
        if (h.storage.isEmpty() || h.storage == QLatin1String("normal") || !h.searched)
            continue;
        QString text = tr("Storage medium is abnormal.") + QLatin1Char('\n');
        if (h.hub)
            text += h.storageTypes.contains(QLatin1String("hardDisk"))
                        ? tr("Turn %1 off, then:\n1. See if the hard drive or microSD card sits properly in its slot.\n2. See if it still works, for example in a computer.").arg(tr("Home Hub"))
                        : tr("Turn %1 off, then:\n1. See if the microSD card sits properly in its slot.\n2. See if the card still works, for example in a computer.").arg(tr("Home Hub"));
        else
            text += h.storageTypes.contains(QLatin1String("sdCard"))
                        ? tr("Turn %1 off, then:\n1. See if the hard drive or microSD card sits properly in its slot.\n2. See if it still works, for example in a computer.").arg(tr("NVR"))
                        : tr("Turn %1 off, then:\n1. See if the hard drive is seated and its cables are tight.\n2. See if the drive still works, for example in a computer.").arg(tr("NVR"));
        return text;
    }
    return {};
}

bool EventManager::loading() const
{
    for (const LogHost &h : m_logHosts)
        if (h.loading)
            return true;
    return false;
}

bool EventManager::loadFailed() const
{
    for (const LogHost &h : m_logHosts)
        if (h.failed)
            return true;
    return false;
}

bool EventManager::canLoadMore() const
{
    for (const LogHost &h : m_logHosts)
        if (h.searched && !h.excluded && !h.finished && !h.failed)
            return true;
    return false;
}

// ---- covers ----

void EventManager::requestThumbnail(int viewRow)
{
    if (viewRow < 0 || viewRow >= m_view.size() || !m_view.at(viewRow).log)
        return;
    const ViewItem &v = m_view.at(viewRow);
    auto it = m_logHosts.find(v.host);
    if (it == m_logHosts.end() || v.idx >= it->rows.size())
        return;
    LogRow &r = it->rows[v.idx];
    if (!r.thumbnail.isEmpty() || r.coverLocked)
        return;
    const int row = m_devices->rowOfHost(v.host);
    if (r.coverKey.isEmpty())
        r.coverKey = m_devices->requestEventCover(row, r.event);
    else
        m_devices->requestEventCover(row, r.event); // re-queued if it fell out
    if (r.coverKey.isEmpty())
        return;
    // Cached from an earlier run or request.
    const QVariantMap st = m_devices->playbackCoverState(r.coverKey);
    const QStringList frames = st.value(QStringLiteral("frames")).toStringList();
    if (!frames.isEmpty()) {
        r.frames.clear();
        for (const QString &f : frames)
            r.frames << QUrl(f).toLocalFile();
        r.thumbnail = r.frames.first();
        emit dataChanged(index(viewRow), index(viewRow), {ThumbnailRole, FramesRole});
    }
}

void EventManager::onCoverDone(const QString &key, bool ok, bool locked)
{
    if (!key.startsWith(QLatin1String("evt-")))
        return;
    QStringList paths;
    if (ok)
        for (const QString &f : m_devices->playbackCoverState(key).value(QStringLiteral("frames")).toStringList())
            paths << QUrl(f).toLocalFile();
    for (int i = 0; i < m_view.size(); ++i) {
        const ViewItem &v = m_view.at(i);
        if (!v.log)
            continue;
        auto it = m_logHosts.find(v.host);
        if (it == m_logHosts.end() || v.idx >= it->rows.size() || it->rows.at(v.idx).coverKey != key)
            continue;
        LogRow &r = it->rows[v.idx];
        r.frames = paths;
        r.thumbnail = paths.value(0);
        r.coverLocked = locked;
        emit dataChanged(index(i), index(i), {ThumbnailRole, FramesRole, CoverStateRole});
        // The NVR has an event's cover only once the camera's recording has
        // gone quiet (the RLN8-410 answered 400 for 1-4 min after a lone
        // event, over 10 min through steady activity). A recent event's
        // failed cover is asked for again, backing off 1, 1, 2, 2, 4, 4, 8
        // min..., while the event ended within the window.
        if (!ok && !locked && r.end >= QDateTime::currentSecsSinceEpoch() - kCoverRetryWindowSecs) {
            const int n = m_coverRetries.value(key, 0);
            m_coverRetries.insert(key, n + 1);
            const int delay = kCoverRetryMs * qMin(8, 1 << (n / 2));
            QTimer::singleShot(delay, this, [this, key] { retryCover(key); });
        } else {
            m_coverRetries.remove(key); // got it, or too old to keep asking
        }
    }
}

void EventManager::retryCover(const QString &key)
{
    for (auto it = m_logHosts.begin(); it != m_logHosts.end(); ++it)
        for (const LogRow &r : std::as_const(it->rows)) {
            if (r.coverKey != key || !r.thumbnail.isEmpty())
                continue;
            m_devices->forgetEventCoverFailure(key);
            m_devices->requestEventCover(m_devices->rowOfHost(it.key()), r.event);
            return;
        }
    m_coverRetries.remove(key); // the row is gone (replaced by a newer read of the event)
}

bool EventManager::isRepeat(qint64 hostId, int channel, const QString &type, qint64 now)
{
    const QString cam = QStringLiteral("%1:%2:").arg(hostId).arg(channel);
    const qint64 last = m_lastSeen.value(cam + type, 0);
    m_lastSeen.insert(cam + type, now); // continuing activity keeps extending the window
    if (now - last < kMergeSeconds)
        return true;
    // Cameras report motion alongside every AI detection; it adds nothing then.
    if (type == QLatin1String("motion")) {
        for (const char *ai : {"person", "vehicle", "pet", "dog_cat", "visitor", "face", "package"})
            if (now - m_lastSeen.value(cam + QLatin1String(ai), 0) < kMergeSeconds)
                return true;
    }
    return false;
}

void EventManager::popup(qint64 hostId, int channel, const QString &type, const QString &camera, qint64 when)
{
    // Desktop notification for this detection. The device's phone-push
    // switches belong to the phone app.
    QString why;
    if (m_popupsEnabled && notifyAllowed(hostId, channel, type, when, &why)) {
        QString what;
        if (type == QLatin1String("person"))       what = tr("Person detected");
        else if (type == QLatin1String("vehicle")) what = tr("Vehicle detected");
        else if (type == QLatin1String("pet") || type == QLatin1String("dog_cat"))
            what = tr("Pet detected");
        else if (type == QLatin1String("visitor")) what = tr("Visitor at the door");
        else if (type == QLatin1String("face"))    what = tr("Face detected");
        else if (type == QLatin1String("package")) what = tr("Package detected");
        else                                        what = tr("Motion detected");
        m_notifier.notify(camera.isEmpty() ? tr("Camera") : camera, what,
                          QStringLiteral("io.github.todesengelx.ReolinkLinux"),
                          hostId, channel, when);
    } else {
        qCInfo(lcCore).noquote() << "event:" << type << "on" << camera << "- no pop-up ("
                                 << (m_popupsEnabled ? why : QStringLiteral("event pop-ups are off"))
                                 << ")";
    }
}

void EventManager::onDetection(qint64 hostId, int channel, const QString &type,
                               const QString &camera)
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (isRepeat(hostId, channel, type, now)) {
        qCDebug(lcCore).noquote() << "event:" << type << "on" << camera << "merged into the previous one";
        return; // same activity as the event just reported
    }
    ++m_unread;
    emit unreadChanged();

    if (isLogHost(hostId)) {
        // The device logs it; the list shows it from there.
        if (m_active && m_following) {
            // Load it into the list once the device has logged it.
            queueAutoDelta(hostId, kAutoDeltaDelayMs);
        } else if (m_active) {
            if (!m_newEvents) {
                m_newEvents = true;
                emit newEventsChanged();
            }
        } else {
            m_stale = true;
        }
        popup(hostId, channel, type, camera, now);
        return;
    }

    EventRecord rec;
    rec.hostId = hostId;
    rec.channel = channel;
    rec.timestamp = now;
    rec.type = type;
    rec.camera = camera;
    rec.id = m_db->addEvent(rec);
    // Grab a frame from the camera for the row's thumbnail (quiet; the row
    // updates in place when it lands).
    if (rec.id > 0)
        m_devices->captureEventThumbnail(hostId, channel, rec.id);
    m_all.prepend(rec);
    trimToCap();
    rebuildView();
    popup(hostId, channel, type, camera, now);
}

void EventManager::trimToCap()
{
    // Drop the oldest records beyond kMaxEvents from the list and the database.
    if (m_all.size() <= kMaxEvents)
        return;
    for (int i = kMaxEvents; i < m_all.size(); ++i)
        removeThumbnail(m_all.at(i).thumbnail);
    m_all.resize(kMaxEvents);
    m_db->trimEvents(kMaxEvents);
}

void EventManager::purgeExpired()
{
    const qint64 cutoff = QDateTime::currentSecsSinceEpoch() - qint64(kRetentionDays) * 86400;
    bool any = false;
    for (const EventRecord &e : std::as_const(m_all))
        any = any || e.timestamp < cutoff;
    const QStringList thumbs = m_db->deleteEventsBefore(cutoff);
    for (const QString &t : thumbs)
        removeThumbnail(t);
    if (any || !thumbs.isEmpty())
        reload();
}

void EventManager::setPopupsEnabled(bool on)
{
    if (m_popupsEnabled == on)
        return;
    m_popupsEnabled = on;
    QSettings().setValue(QStringLiteral("notify/popups"), on);
    emit popupsEnabledChanged();
}

bool EventManager::cameraListed(qint64 hostId, int channel) const
{
    const auto it = m_logHosts.constFind(hostId);
    if (it == m_logHosts.constEnd() || !it->authCode || it->channelAbility.isEmpty() || !it->allowedKnown)
        return true;
    return it->allowed.contains(channel);
}

QVariantList EventManager::summaryHosts() const
{
    // The structure = 757 ability lists alarmTypes (a failed read hides the
    // entry).
    QVariantList out;
    for (auto it = m_summaryHosts.cbegin(); it != m_summaryHosts.cend(); ++it) {
        const SummaryHost &sh = it.value();
        const auto log = m_logHosts.constFind(it.key());
        const bool eventLog = log != m_logHosts.constEnd();
        if (sh.aiBoost && (!sh.structDone || sh.structFailed))
            continue;
        if (!sh.structured && !eventLog)
            continue;
        int playback = sh.authCode ? sh.playback : 1;
        if (eventLog && log->authCode)
            playback = log->playback;
        if (playback != 1)
            continue; // unknown yet or not allowed
        const int row = m_devices->rowOfHost(it.key());
        const QVariantMap ci = m_devices->cameraInfo(row);
        out << QVariantMap{{QStringLiteral("hostId"), it.key()},
                           {QStringLiteral("row"), row},
                           {QStringLiteral("name"), ci.value(QStringLiteral("hostName"))},
                           {QStringLiteral("model"), ci.value(QStringLiteral("model"))},
                           {QStringLiteral("hub"), sh.hub},
                           {QStringLiteral("nvr"), sh.nvr},
                           {QStringLiteral("eventLog"), eventLog},
                           {QStringLiteral("aiBoost"), sh.aiBoost},
                           {QStringLiteral("structured"), sh.structured},
                           {QStringLiteral("ability"), sh.ability},
                           {QStringLiteral("crossEnable"), eventLog ? log->crossEnable : sh.crossEnable},
                           {QStringLiteral("crossSupported"), sh.crossSupported},
                           {QStringLiteral("eventBriefChannelAlarmCount"), sh.briefChannelCount}};
    }
    return out;
}

bool EventManager::crossCameraAvailable() const
{
    for (const LogHost &h : m_logHosts)
        if (h.crossEnable)
            return true;
    return false;
}

void EventManager::setCrossCameraOnly(bool on)
{
    if (m_crossOnly == on)
        return;
    m_crossOnly = on;
    emit crossCameraChanged();
    // a filter change reloads the list (cross-camera hosts only).
    if (!m_active) {
        for (LogHost &h : m_logHosts)
            if (h.crossEnable)
                h.searched = false;
        return;
    }
    const QList<qint64> hosts = m_logHosts.keys();
    for (qint64 host : hosts)
        if (m_logHosts.value(host).crossEnable)
            startSearch(host);
}

void EventManager::onConnectivity(qint64 hostId, int channel, const QString &name, bool online)
{
    // Health alert: a camera (channel >= 0) or a whole host dropped or returned.
    // Recorded in the list and always notified — a dead camera can't announce
    // itself, so the client has to. (No device logs these.)
    EventRecord rec;
    rec.hostId = hostId;
    rec.channel = channel < 0 ? -1 : channel; // -1 = the whole host (camera filter)
    rec.timestamp = QDateTime::currentSecsSinceEpoch();
    rec.type = online ? QStringLiteral("online") : QStringLiteral("offline");
    rec.camera = name;
    rec.id = m_db->addEvent(rec);
    m_all.prepend(rec);
    trimToCap();
    rebuildView();
    ++m_unread;
    emit unreadChanged();

    if (m_popupsEnabled)
        m_notifier.notify(name.isEmpty() ? tr("Device") : name,
                          online ? tr("Back online") : tr("Went offline ⚠"),
                          QStringLiteral("io.github.todesengelx.ReolinkLinux"),
                          hostId, qMax(0, rec.channel), rec.timestamp);
    if (online)
        QTimer::singleShot(3000, this, &EventManager::scanHosts); // its gates, now it's back
}

void EventManager::onThumbnailReady(qint64 eventId, const QString &path)
{
    m_db->setEventThumbnail(eventId, path);
    for (int i = 0; i < m_all.size(); ++i) {
        if (m_all.at(i).id != eventId)
            continue;
        m_all[i].thumbnail = path;
        for (int vi = 0; vi < m_view.size(); ++vi)
            if (!m_view.at(vi).log && m_view.at(vi).idx == i)
                emit dataChanged(index(vi), index(vi), {ThumbnailRole});
        return;
    }
    // Event already trimmed away — don't keep an orphaned file.
    removeThumbnail(path);
}

void EventManager::markAllRead()
{
    if (m_unread == 0)
        return;
    m_unread = 0;
    emit unreadChanged();
}

static QString notifyKey(qint64 hostId)
{
    return QStringLiteral("notify/device%1").arg(hostId);
}

static QString scheduleType(const QString &eventType)
{
    if (eventType == QLatin1String("person")) return QStringLiteral("people");
    if (eventType == QLatin1String("vehicle")) return QStringLiteral("vehicle");
    if (eventType == QLatin1String("pet") || eventType == QLatin1String("dog_cat"))
        return QStringLiteral("dogCat");
    if (eventType == QLatin1String("motion")) return QStringLiteral("md");
    return {};
}

QVariantList EventManager::defaultNotifyTable() const
{
    QVariantList out;
    for (const char *t : {"md", "people", "vehicle", "dogCat"})
        out.append(QVariantMap{{QStringLiteral("type"), QString::fromLatin1(t)},
                               {QStringLiteral("valueTable"), QString(168, QLatin1Char('1'))}});
    return out;
}

void EventManager::testNotification(const QString &device)
{
    qCInfo(lcCore).noquote() << "event: test notification for" << device;
    m_notifier.notify(device.isEmpty() ? tr("Camera") : device,
                      tr("Test notification: event notifications are working."),
                      QStringLiteral("io.github.todesengelx.ReolinkLinux"));
}

QVariantList EventManager::notifyIntervals() const
{
    return {0, 10, 30, 60, 120, 300, 600};
}

QVariantMap EventManager::notifySettings(qint64 hostId) const
{
    const QByteArray raw = QSettings().value(notifyKey(hostId)).toByteArray();
    QVariantMap m = QJsonDocument::fromJson(raw).object().toVariantMap();
    if (!m.contains(QStringLiteral("enabled")))
        m[QStringLiteral("enabled")] = true;
    if (!m.contains(QStringLiteral("interval")))
        m[QStringLiteral("interval")] = 0;
    if (!m.contains(QStringLiteral("cameras")))
        m[QStringLiteral("cameras")] = QVariantMap();
    return m;
}

void EventManager::setNotifySettings(qint64 hostId, const QVariantMap &settings)
{
    QSettings().setValue(notifyKey(hostId),
                         QJsonDocument(QJsonObject::fromVariantMap(settings)).toJson(QJsonDocument::Compact));
    emit notifySettingsChanged(hostId);
}

bool EventManager::notifyAllowed(qint64 hostId, int channel, const QString &type, qint64 now,
                                 QString *why)
{
    const QVariantMap s = notifySettings(hostId);
    if (!s.value(QStringLiteral("enabled")).toBool()) {
        *why = QStringLiteral("this device's event notifications are off");
        return false;
    }
    const QVariantMap cam =
        s.value(QStringLiteral("cameras")).toMap().value(QString::number(channel)).toMap();
    if (cam.contains(QStringLiteral("enabled")) && !cam.value(QStringLiteral("enabled")).toBool()) {
        *why = QStringLiteral("this camera's event notifications are off");
        return false;
    }
    const QString st = scheduleType(type);
    if (!st.isEmpty() && cam.contains(QStringLiteral("timeTable"))) {
        const QDateTime t = QDateTime::fromSecsSinceEpoch(now);
        const int hour = (t.date().dayOfWeek() % 7) * 24 + t.time().hour(); // Sunday first
        bool on = false;
        for (const QVariant &v : cam.value(QStringLiteral("timeTable")).toList()) {
            const QVariantMap e = v.toMap();
            if (e.value(QStringLiteral("type")).toString() == st) {
                on = e.value(QStringLiteral("valueTable")).toString().mid(hour, 1)
                     == QLatin1String("1");
                break;
            }
        }
        if (!on) {
            *why = QStringLiteral("outside this camera's notification schedule");
            return false;
        }
    }
    const QString key = QStringLiteral("%1:%2").arg(hostId).arg(channel);
    const int interval = s.value(QStringLiteral("interval")).toInt();
    if (interval > 0 && now - m_lastPopup.value(key, 0) < interval) {
        *why = QStringLiteral("within the notification interval");
        return false;
    }
    m_lastPopup.insert(key, now);
    return true;
}

QVariantList EventManager::eventMarkersFor(qint64 hostId, int channel, qint64 dayStart) const
{
    // Same shape as DeviceManager::alarmEventsFound, so the timeline can fall
    // back to what the inbox caught when the device can't be searched.
    QVariantList out;
    const qint64 dayEnd = dayStart + 86400;
    for (const EventRecord &e : m_all) {
        if (e.hostId != hostId || e.channel != channel)
            continue;
        if (e.timestamp < dayStart || e.timestamp >= dayEnd)
            continue;
        if (e.type == QLatin1String("offline") || e.type == QLatin1String("online"))
            continue; // connectivity events aren't recordings
        // The playback filter's types (bcrecording::alarmKind); a type with
        // no filter row (face, io…) is "extra" and passes every filter.
        QString kind;
        if (e.type == QLatin1String("person"))
            kind = QStringLiteral("people");
        else if (e.type == QLatin1String("pet"))
            kind = QStringLiteral("animal");
        else if (e.type == QLatin1String("motion"))
            kind = QStringLiteral("md");
        else
            kind = bcrecording::alarmKind(e.type);
        const double t = double(e.timestamp - dayStart);
        out.append(QVariantMap{{QStringLiteral("start"), t},
                               {QStringLiteral("end"), t},
                               {QStringLiteral("kinds"), QStringList{kind}}});
    }
    return out;
}

QVariantMap EventManager::eventAt(qint64 hostId, int channel, qint64 timestamp) const
{
    for (const EventRecord &e : m_all) {
        if (e.hostId == hostId && qMax(0, e.channel) == channel && e.timestamp == timestamp) {
            QVariantMap m;
            m["type"] = e.type;
            m["camera"] = e.camera;
            m["thumbnail"] = QFile::exists(e.thumbnail) ? e.thumbnail : QString();
            return m;
        }
    }
    return {};
}

QString EventManager::saveEventSnapshot(const QString &thumbnail, const QString &camera,
                                       qint64 timestamp) const
{
    if (thumbnail.isEmpty() || !QFile::exists(thumbnail))
        return {};
    // Same place and naming as the toolbar snapshot button, with the event's time.
    QString safe = camera.isEmpty() ? QStringLiteral("camera") : camera;
    for (QChar &c : safe) // file-name safe: keep letters, digits, '-' and '_'
        if (!c.isLetterOrNumber() && c != u'-' && c != u'_')
            c = u'_';
    const QString stamp = QDateTime::fromSecsSinceEpoch(timestamp).toString(QStringLiteral("yyyyMMdd_hhmmss"));
    QString path = Paths::recordingsDir() + u'/' + safe + u'_' + stamp + QStringLiteral("_event.jpg");
    for (int n = 2; QFile::exists(path); ++n) // never overwrite an earlier save
        path = Paths::recordingsDir() + u'/' + safe + u'_' + stamp + QStringLiteral("_event-%1.jpg").arg(n);
    return QFile::copy(thumbnail, path) ? path : QString();
}

} // namespace rl
