#include "EventManager.h"

#include "core/Log.h"

#include "DeviceManager.h"

#include "core/Paths.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTimer>

namespace rl {

// Retention cap: the inbox keeps only the newest N events, discarding older ones
// from both the model and the database.
static constexpr int kMaxEvents = 100;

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

EventManager::EventManager(Database *db, DeviceManager *devices, QObject *parent)
    : QAbstractListModel(parent), m_db(db), m_devices(devices)
{
    QSettings settings;
    m_enabled = settings.value(QStringLiteral("events/enabled"), true).toBool();
    m_devices->setEventsEnabled(m_enabled);
    m_popupsEnabled = settings.value(QStringLiteral("notify/popups"), true).toBool();
    m_mergeSeconds = settings.value(QStringLiteral("events/mergeSeconds"), 60).toInt();
    m_motionEvents = settings.value(QStringLiteral("events/motion"), true).toBool();
    m_retentionDays = settings.value(QStringLiteral("events/retentionDays"), 7).toInt();
    m_db->trimEvents(kMaxEvents);   // enforce the cap on any pre-existing history
    purgeExpired();                 // and the age limit
    auto *hourly = new QTimer(this);
    connect(hourly, &QTimer::timeout, this, &EventManager::purgeExpired);
    connect(hourly, &QTimer::timeout, this, [this] { // "Today"/"Yesterday" after midnight
        if (!m_view.isEmpty())
            emit dataChanged(index(0), index(m_view.size() - 1), {TimeTextRole});
    });
    hourly->start(60 * 60 * 1000);
    reload();
    connect(m_devices, &DeviceManager::detectionEvent, this, &EventManager::onDetection);
    connect(&m_notifier, &Notifier::activated, this, &EventManager::eventActivated);
    connect(m_devices, &DeviceManager::eventThumbnailReady, this,
            &EventManager::onThumbnailReady);
    connect(m_devices, &DeviceManager::connectivityChanged, this,
            &EventManager::onConnectivity);

    // Test hook: RL_MOCK_EVENTS seeds in-memory events (no DB writes) so the
    // inbox UI can be verified without cameras.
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
        beginResetModel();
        m_all.clear();
        m_view.clear();
        for (const auto &m : mock) {
            EventRecord r;
            r.type = QString::fromUtf8(m.type);
            r.camera = QString::fromUtf8(m.cam);
            r.timestamp = now - m.ago;
            m_all.append(r);
        }
        for (int i = 0; i < m_all.size(); ++i)
            if (matches(m_all[i]))
                m_view.append(i);
        endResetModel();
        emit countChanged();
    }
}

bool EventManager::matches(const EventRecord &e) const
{
    const bool typeOk = m_filter.isEmpty() || e.type == m_filter;
    const bool camOk = m_cameraFilter.isEmpty() || e.camera == m_cameraFilter;
    return typeOk && camOk;
}

void EventManager::reload()
{
    beginResetModel();
    m_all = m_db->recentEvents(kMaxEvents);
    m_view.clear();
    for (int i = 0; i < m_all.size(); ++i)
        if (matches(m_all[i]))
            m_view.append(i);
    endResetModel();
    emit countChanged();
}

int EventManager::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_view.size();
}

QVariant EventManager::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_view.size())
        return {};
    const EventRecord &e = m_all.at(m_view.at(index.row()));
    switch (role) {
    case TypeRole:
        return e.type;
    case CameraRole:
        return e.camera;
    case TimestampRole:
        return e.timestamp;
    case TimeTextRole: {
        // The actual time, not "just now"/"N min ago": a relative label is
        // computed once when the row is drawn and the view never re-asks, so it
        // went stale (everything that arrived while the app ran stayed "just now").
        // Seconds included, since events often bunch within a minute; 12/24-hour
        // follows the system locale. Today/Yesterday turn over via the hourly
        // refresh in the constructor.
        const QDateTime dt = QDateTime::fromSecsSinceEpoch(e.timestamp);
        const QLocale locale;
        const bool twelveHour =
            locale.timeFormat(QLocale::ShortFormat).contains(QLatin1String("ap"), Qt::CaseInsensitive);
        const QString time = dt.toString(twelveHour ? QStringLiteral("h:mm:ss AP")
                                                    : QStringLiteral("HH:mm:ss"));
        const QDate day = dt.date(), today = QDate::currentDate();
        if (day == today)
            return tr("Today %1").arg(time);
        if (day == today.addDays(-1))
            return tr("Yesterday %1").arg(time);
        const QString date = locale.toString(day, day.year() == today.year()
                                                      ? QStringLiteral("ddd MMM d")
                                                      : QStringLiteral("MMM d yyyy"));
        return QStringLiteral("%1, %2").arg(date, time);
    }
    case ThumbnailRole:
        return e.thumbnail;
    case HostIdRole:
        return e.hostId;
    case ChannelRole:
        return e.channel;
    }
    return {};
}

QHash<int, QByteArray> EventManager::roleNames() const
{
    return {
        {TypeRole, "type"},         {CameraRole, "camera"}, {TimestampRole, "timestamp"},
        {TimeTextRole, "timeText"}, {ThumbnailRole, "thumbnail"}, {HostIdRole, "hostId"},
        {ChannelRole, "channel"},
    };
}

void EventManager::setFilter(const QString &filter)
{
    if (m_filter == filter)
        return;
    m_filter = filter;
    emit filterChanged();
    reload();
}

void EventManager::setCameraFilter(const QString &camera)
{
    if (m_cameraFilter == camera)
        return;
    m_cameraFilter = camera;
    emit cameraFilterChanged();
    reload();
}

bool EventManager::isRepeat(qint64 hostId, int channel, const QString &type, qint64 now)
{
    const QString cam = QStringLiteral("%1:%2:").arg(hostId).arg(channel);
    const qint64 last = m_lastSeen.value(cam + type, 0);
    m_lastSeen.insert(cam + type, now); // continuing activity keeps extending the window
    if (m_mergeSeconds <= 0)
        return false;
    if (now - last < m_mergeSeconds)
        return true;
    // Cameras report motion alongside every AI detection; it adds nothing then.
    if (type == QLatin1String("motion")) {
        for (const char *ai : {"person", "vehicle", "pet", "dog_cat", "visitor"})
            if (now - m_lastSeen.value(cam + QLatin1String(ai), 0) < m_mergeSeconds)
                return true;
    }
    return false;
}

void EventManager::onDetection(qint64 hostId, int channel, const QString &type,
                               const QString &camera)
{
    if (!m_enabled)
        return;
    if (type == QLatin1String("motion") && !m_motionEvents) {
        qCDebug(lcCore).noquote() << "event: motion on" << camera << "not kept (motion-only events off)";
        return;
    }
    if (isRepeat(hostId, channel, type, QDateTime::currentSecsSinceEpoch())) {
        qCDebug(lcCore).noquote() << "event:" << type << "on" << camera << "merged into the previous one";
        return; // same activity as an event already in the inbox
    }

    EventRecord rec;
    rec.hostId = hostId;
    rec.channel = channel;
    rec.timestamp = QDateTime::currentSecsSinceEpoch();
    rec.type = type;
    rec.camera = camera;
    rec.id = m_db->addEvent(rec);
    // Grab a frame from the camera for the inbox thumbnail (quiet; the row
    // updates in place when it lands).
    if (rec.id > 0)
        m_devices->captureEventThumbnail(hostId, channel, rec.id);

    m_all.prepend(rec);
    // Shift existing view indices (they point into m_all, which just grew at 0).
    for (int &idx : m_view)
        ++idx;
    if (matches(rec)) {
        beginInsertRows({}, 0, 0);
        m_view.prepend(0);
        endInsertRows();
        emit countChanged();
    }
    ++m_unread;
    emit unreadChanged();

    // Desktop notification for this detection, gated on the camera's Push
    // Notifications being enabled (mirrors how the official apps gate push).
    if (m_popupsEnabled && m_devices->pushEnabledFor(hostId, channel)) {
        QString what;
        if (type == QLatin1String("person"))       what = tr("Person detected");
        else if (type == QLatin1String("vehicle")) what = tr("Vehicle detected");
        else if (type == QLatin1String("pet") || type == QLatin1String("dog_cat"))
            what = tr("Pet detected");
        else if (type == QLatin1String("visitor")) what = tr("Visitor at the door");
        else                                        what = tr("Motion detected");
        m_notifier.notify(camera.isEmpty() ? tr("Camera") : camera, what,
                          QStringLiteral("io.github.todesengelx.ReolinkLinux"),
                          hostId, channel, rec.timestamp);
    } else {
        qCInfo(lcCore).noquote() << "event:" << type << "on" << camera << "- no pop-up ("
                                 << (m_popupsEnabled ? "the camera's push notifications are off"
                                                     : "event pop-ups are off")
                                 << ")";
    }

    // Enforce the retention cap: drop the oldest events beyond kMaxEvents from
    // the view (highest indices, since m_view is ascending), the in-memory list,
    // and the database. Normally this trims exactly one event per new arrival.
    if (m_all.size() > kMaxEvents) {
        for (int vi = m_view.size() - 1; vi >= 0 && m_view[vi] >= kMaxEvents; --vi) {
            beginRemoveRows({}, vi, vi);
            m_view.remove(vi);
            endRemoveRows();
        }
        for (int i = kMaxEvents; i < m_all.size(); ++i)
            removeThumbnail(m_all.at(i).thumbnail);
        m_all.resize(kMaxEvents);
        m_db->trimEvents(kMaxEvents);
        emit countChanged();
    }
}

void EventManager::setMergeSeconds(int seconds)
{
    seconds = qMax(0, seconds);
    if (m_mergeSeconds == seconds)
        return;
    m_mergeSeconds = seconds;
    QSettings().setValue(QStringLiteral("events/mergeSeconds"), seconds);
    emit cleanupChanged();
}

void EventManager::setMotionEvents(bool on)
{
    if (m_motionEvents == on)
        return;
    m_motionEvents = on;
    QSettings().setValue(QStringLiteral("events/motion"), on);
    emit cleanupChanged();
}

void EventManager::setRetentionDays(int days)
{
    days = qMax(0, days);
    if (m_retentionDays == days)
        return;
    m_retentionDays = days;
    QSettings().setValue(QStringLiteral("events/retentionDays"), days);
    emit cleanupChanged();
    purgeExpired(); // a shorter limit applies right away
}

void EventManager::purgeExpired()
{
    if (m_retentionDays <= 0)
        return;
    const qint64 cutoff = QDateTime::currentSecsSinceEpoch() - qint64(m_retentionDays) * 86400;
    bool any = false;
    for (const EventRecord &e : std::as_const(m_all))
        any = any || e.timestamp < cutoff;
    const QStringList thumbs = m_db->deleteEventsBefore(cutoff);
    for (const QString &t : thumbs)
        removeThumbnail(t);
    if (any || !thumbs.isEmpty())
        reload();
}

void EventManager::setEnabled(bool on)
{
    if (m_enabled == on)
        return;
    m_enabled = on;
    QSettings().setValue(QStringLiteral("events/enabled"), on);
    m_devices->setEventsEnabled(on);
    m_lastSeen.clear();
    if (!on)
        markAllRead(); // no badge for a feature that is off
    qCInfo(lcCore) << "events" << (on ? "turned on" : "turned off");
    emit enabledChanged();
}

void EventManager::setPopupsEnabled(bool on)
{
    if (m_popupsEnabled == on)
        return;
    m_popupsEnabled = on;
    QSettings().setValue(QStringLiteral("notify/popups"), on);
    emit popupsEnabledChanged();
}

void EventManager::onConnectivity(qint64 hostId, int channel, const QString &name, bool online)
{
    // Health alert: a camera (channel >= 0) or a whole host dropped or returned.
    // Recorded in the inbox and always notified — a dead camera can't announce
    // itself, so the client has to.
    if (!m_enabled)
        return;
    EventRecord rec;
    rec.hostId = hostId;
    rec.channel = qMax(0, channel);
    rec.timestamp = QDateTime::currentSecsSinceEpoch();
    rec.type = online ? QStringLiteral("online") : QStringLiteral("offline");
    rec.camera = name;
    rec.id = m_db->addEvent(rec);

    m_all.prepend(rec);
    for (int &idx : m_view)
        ++idx;
    if (matches(rec)) {
        beginInsertRows({}, 0, 0);
        m_view.prepend(0);
        endInsertRows();
        emit countChanged();
    }
    ++m_unread;
    emit unreadChanged();

    if (m_popupsEnabled)
        m_notifier.notify(name.isEmpty() ? tr("Device") : name,
                          online ? tr("Back online") : tr("Went offline \u26a0"),
                          QStringLiteral("io.github.todesengelx.ReolinkLinux"),
                          hostId, rec.channel, rec.timestamp);

    if (m_all.size() > kMaxEvents) {
        for (int vi = m_view.size() - 1; vi >= 0 && m_view[vi] >= kMaxEvents; --vi) {
            beginRemoveRows({}, vi, vi);
            m_view.remove(vi);
            endRemoveRows();
        }
        for (int i = kMaxEvents; i < m_all.size(); ++i)
            removeThumbnail(m_all.at(i).thumbnail);
        m_all.resize(kMaxEvents);
        m_db->trimEvents(kMaxEvents);
        emit countChanged();
    }
}

void EventManager::onThumbnailReady(qint64 eventId, const QString &path)
{
    m_db->setEventThumbnail(eventId, path);
    for (int i = 0; i < m_all.size(); ++i) {
        if (m_all.at(i).id != eventId)
            continue;
        m_all[i].thumbnail = path;
        const int vi = m_view.indexOf(i);
        if (vi >= 0)
            emit dataChanged(index(vi), index(vi), {ThumbnailRole});
        return;
    }
    // Event already trimmed away — don't keep an orphaned file.
    removeThumbnail(path);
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
        QString kind = QStringLiteral("other");
        if (e.type == QLatin1String("person") || e.type == QLatin1String("face"))
            kind = QStringLiteral("person");
        else if (e.type == QLatin1String("vehicle"))
            kind = QStringLiteral("vehicle");
        else if (e.type == QLatin1String("pet"))
            kind = QStringLiteral("animal");
        else if (e.type == QLatin1String("motion"))
            kind = QStringLiteral("motion");
        const double t = double(e.timestamp - dayStart);
        out.append(QVariantMap{{QStringLiteral("start"), t},
                               {QStringLiteral("end"), t},
                               {QStringLiteral("kinds"), QStringList{kind}}});
    }
    return out;
}

void EventManager::markAllRead()
{
    if (m_unread == 0)
        return;
    m_unread = 0;
    emit unreadChanged();
}

QVariantMap EventManager::eventAt(qint64 hostId, int channel, qint64 timestamp) const
{
    for (const EventRecord &e : m_all) {
        if (e.hostId == hostId && e.channel == channel && e.timestamp == timestamp) {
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

void EventManager::clear()
{
    // Drop the cached snapshot files along with the rows.
    QDir dir(Paths::thumbnailsDir());
    for (const QString &f : dir.entryList({QStringLiteral("event_*.jpg")}, QDir::Files))
        dir.remove(f);
    m_db->clearEvents();
    m_unread = 0;
    emit unreadChanged();
    reload();
}

} // namespace rl
