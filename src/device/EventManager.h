#pragma once

#include "core/Database.h"
#include "core/Notifier.h"
#include "device/EventCameraFilter.h"

#include <QAbstractListModel>
#include <QHash>
#include <QSet>

class QTimer;

namespace rl {

class DeviceManager;

// The Events page model: one list, newest first, of
// - for hosts with an event log (NVR / Home Hub Event History, gate
//   hostEntryGates.eventLog): the device's own log, searched page by page as
//   the list scrolls (wire in protocol/BaichuanFeaturesEventLog.cpp).
// - for every other device: the detections this app recorded (database), and
//   connectivity alerts for all devices. A live detection on an event-log
//   host only raises the desktop pop-up and the unread count; the device logs
//   it itself.
class EventManager : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(int unread READ unread NOTIFY unreadChanged)
    // "" = all, else a type key (typeChoices).
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    // The camera filter as "hostId:channel" ("" = all; see EventCameraFilter.h)
    // and the filtered camera's current name for the chip.
    Q_PROPERTY(QString cameraFilter READ cameraFilter WRITE setCameraFilter NOTIFY cameraFilterChanged)
    Q_PROPERTY(QString cameraFilterLabel READ cameraFilterLabel NOTIFY cameraFilterLabelChanged)
    // "" = any date (up to now), else "yyyy-MM-dd": that day only.
    Q_PROPERTY(QString dayFilter READ dayFilter WRITE setDayFilter NOTIFY dayFilterChanged)
    // The type keys the chips offer: the app's own for devices without a log,
    // plus each event-log device's types.
    Q_PROPERTY(QStringList typeChoices READ typeChoices NOTIFY typeChoicesChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY searchStateChanged)
    Q_PROPERTY(bool loadFailed READ loadFailed NOTIFY searchStateChanged)
    Q_PROPERTY(bool canLoadMore READ canLoadMore NOTIFY searchStateChanged)
    Q_PROPERTY(bool hasLogHosts READ hasLogHosts NOTIFY typeChoicesChanged)
    // An event-log device reported a detection since the list was loaded.
    Q_PROPERTY(bool newEvents READ newEvents NOTIFY newEventsChanged)
    // An event-log device whose storage isn't usable: its advice text ("" =
    // none). Its log isn't searched.
    Q_PROPERTY(QString storageError READ storageError NOTIFY searchStateChanged)
    // Desktop pop-ups for new events. Persisted across runs.
    Q_PROPERTY(bool popupsEnabled READ popupsEnabled WRITE setPopupsEnabled NOTIFY popupsEnabledChanged)
    // An event-log device has Cross-Camera Events on (wire 795 <enable>): its
    // log is searched in cross-camera mode and the list offers the
    // "Cross-Camera Events" switch.
    Q_PROPERTY(bool crossCameraAvailable READ crossCameraAvailable NOTIFY crossCameraChanged)
    // The switch: only cross-camera clusters.
    Q_PROPERTY(bool crossCameraOnly READ crossCameraOnly WRITE setCrossCameraOnly NOTIFY crossCameraChanged)
    // Smart Security Summary hosts: Hubs and NVRs whose summary is supported
    // (Event History gate, or <AiBoost> for the structured report) and that
    // the login may play back: [{hostId, name, hub, nvr, eventLog, aiBoost,
    // crossEnable, eventBriefChannelAlarmCount}].
    Q_PROPERTY(QVariantList summaryHosts READ summaryHosts NOTIFY summaryHostsChanged)

public:
    enum Role {
        TypeRole = Qt::UserRole + 1,
        CameraRole,
        TimestampRole,
        TimeTextRole,
        ThumbnailRole,
        HostIdRole,
        ChannelRole,
        SourceRole,      // "app" (recorded here) or "log" (the device's event log)
        DayRole,         // section header: "Today", "Yesterday", or the date
        EndRole,         // log rows: end (Unix s), else = timestamp
        HasRecFileRole,
        EncryptedRole,
        CoverStateRole,  // log rows: "" | "locked" | "deleted" | "none"
        EventRole,       // log rows: the parsed event (clip player)
        TypesRole,       // log rows: every type of the event
        FramesRole, // Log rows: the cover's frames (local paths)
        LinkageRole, // Log rows: the linked device that raised it
        CrossTrackRole,  // log rows: a cross-camera cluster row (trackInfo, not isSingleTrackEvent)
        DetailImageRole, // cluster rows: the target's picture (local path, "" until loaded)
        DetailTagsRole, // Cluster rows: its feature tags
        DetailLoadedRole, // Cluster rows: the detail arrived
    };

    EventManager(Database *db, DeviceManager *devices, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int unread() const { return m_unread; }
    QString filter() const { return m_filter; }
    void setFilter(const QString &filter);
    QString cameraFilter() const { return m_cameraFilter; }
    void setCameraFilter(const QString &key);
    QString cameraFilterLabel() const;
    Q_INVOKABLE QString cameraKey(qint64 hostId, int channel) const { return eventfilter::cameraKey(hostId, channel); }
    QString dayFilter() const { return m_dayFilter; }
    void setDayFilter(const QString &day);
    QStringList typeChoices() const { return m_typeChoices; }
    bool loading() const;
    bool loadFailed() const;
    bool canLoadMore() const;
    bool hasLogHosts() const { return !m_logHosts.isEmpty(); }
    bool newEvents() const { return m_newEvents; }
    QString storageError() const;
    bool popupsEnabled() const { return m_popupsEnabled; }
    void setPopupsEnabled(bool on);
    bool crossCameraAvailable() const;
    bool crossCameraOnly() const { return m_crossOnly; }
    void setCrossCameraOnly(bool on);
    QVariantList summaryHosts() const;
    // false for a channel an authCode login's channelAbility leaves out
    // (known once the host's search reported its channels).
    Q_INVOKABLE bool cameraListed(qint64 hostId, int channel) const;
    // Smart Security Summary person events: the player items of a summary
    // cluster's events (as clusterPlayback).
    Q_INVOKABLE QVariantList summaryItems(qint64 hostId, const QVariantList &events) const
    {
        return clusterItems(hostId, events);
    }

    Q_INVOKABLE void markAllRead();
    // The page is shown (searches start / refresh) or hidden (they stop).
    Q_INVOKABLE void setActive(bool active);
    // The list is scrolled to its top: new events then load into it as the
    // devices report them; scrolled away, the "new events" pill shows.
    Q_INVOKABLE void setFollowing(bool following);
    // Fetch what's new since the list was read (the pill's click).
    Q_INVOKABLE void loadNew();
    // Reloads every event log from the newest event.
    Q_INVOKABLE void refresh();
    // The list reached its end: the next page of the log(s) holding it back.
    Q_INVOKABLE void loadMore();
    // A row became visible: fetch its cover (log rows).
    Q_INVOKABLE void requestThumbnail(int row);
    // A cluster row became visible: its target detail.
    Q_INVOKABLE void requestDetail(int row);
    // A tap on a cross-camera row: {hostId, trackId, following, items: [{row,
    // channel, event, start, end, camera}]}, items in the cluster's order
    // (the row alone when it's a single-track event). following: the cluster
    // isn't finished and the search pages on; clusterUpdated brings the whole
    // list.
    Q_INVOKABLE QVariantMap clusterPlayback(int row);
    // A clipInfoFeatureTags item as the row shows it.
    static QString featureTagText(const QVariantMap &tag);
    // This camera's inbox detections on the given day (dayStart = local midnight
    // epoch) as timeline markers [{ start, end, kinds }]. Playback's fallback
    // when the device's own event search isn't available.
    Q_INVOKABLE QVariantList eventMarkersFor(qint64 hostId, int channel, qint64 dayStart) const;
    // The inbox event at exactly this camera and time: {type, camera, thumbnail},
    // or an empty map. Lets Playback show an event's snapshot when no recording
    // covers it.
    Q_INVOKABLE QVariantMap eventAt(qint64 hostId, int channel, qint64 timestamp) const;
    // Keep an event's snapshot: copies it next to the app's other snapshots,
    // named after the camera and event time. Returns the new path, or "" on
    // failure.
    Q_INVOKABLE QString saveEventSnapshot(const QString &thumbnail, const QString &camera,
                                          qint64 timestamp) const;

    // Event Notifications (Settings > Notifications): which of a device's
    // events raise a desktop pop-up. Kept on this computer only; nothing is written to the device.
    //   { enabled, interval (s, 0 = no limit).
    //     cameras: { "<channel>": { enabled, timeTable: [{ type, valueTable
    //     }] } } } A camera missing from the map uses the defaults: on, every
    //     type all week. Schedule types: md (motion), people, vehicle,
    //     dogCat; valueTable is 168 hours, Sunday 00:00 first.
    Q_INVOKABLE QVariantMap notifySettings(qint64 hostId) const;
    Q_INVOKABLE void setNotifySettings(qint64 hostId, const QVariantMap &settings);
    Q_INVOKABLE QVariantList notifyIntervals() const;
    Q_INVOKABLE QVariantList defaultNotifyTable() const;
    // Shows a sample desktop notification (not clickable, not recorded), so
    // the user can check that pop-ups reach the desktop.
    Q_INVOKABLE void testNotification(const QString &device);

    // The type key an alarm type name is shown and filtered under.
    static QString typeKeyFor(const QString &rnType);

signals:
    void countChanged();
    void unreadChanged();
    void filterChanged();
    void cameraFilterChanged();
    void cameraFilterLabelChanged(); // the filter, or a rename / removal in the device list
    void dayFilterChanged();
    void typeChoicesChanged();
    void searchStateChanged();
    void newEventsChanged();
    void popupsEnabledChanged();
    void crossCameraChanged();
    void summaryHostsChanged();
    // The finished cluster's items (as clusterPlayback).
    void clusterUpdated(qint64 hostId, const QString &trackId, const QVariantList &items);
    void notifySettingsChanged(qint64 hostId);
    // The user clicked a desktop notification — jump to this event's playback.
    void eventActivated(qint64 hostId, int channel, qint64 timestamp);

private slots:
    void onDetection(qint64 hostId, int channel, const QString &type, const QString &camera);
    void onThumbnailReady(qint64 eventId, const QString &path);
    void onConnectivity(qint64 hostId, int channel, const QString &name, bool online);
    void onFeatureLoaded(int row, const QString &name, const QVariantMap &value, bool supported);
    void onEventTypes(int row, bool ok, const QStringList &types);
    void onEventLogs(int row, const QVariantMap &page);
    void onCoverDone(const QString &key, bool ok, bool locked);
    void onDetailLoaded(qint64 hostId, const QString &detailId, const QString &targetId, const QVariantMap &d);

private:
    struct LogRow {
        QString key;
        int channel = 0;
        QString type;      // type key of the main type
        QStringList types;
        qint64 start = 0;
        qint64 end = 0;
        QVariantMap event;
        QString coverKey;
        QString thumbnail; // local path (first frame)
        QStringList frames;
        QString linkage;
        bool coverLocked = false;
    };
    struct LogHost {
        QStringList types; // The alarm type names offered
        bool eventTypeList = false; // the list comes from wire 745
        bool typesLoaded = false;
        int seq = 0;
        bool searched = false;      // a search ran for the current filter
        bool loading = false;
        bool finished = false;
        bool failed = false;
        bool excluded = false;      // the filter leaves nothing to search here
        bool waiting = false;       // a search waits for the types / the device
        QString storage; // "" unknown, normal, none, not_format
        QStringList storageTypes;   // range.storageType (hardDisk / sdCard)
        bool hub = false;
        bool crossSupported = false; // <replayVersion> bit 14
        bool crossLoaded = false; // wire 795 read
        bool crossEnable = false;    // its <enable>: search in mode 4
        bool authCode = false;       // login <authMode> authCode: 511 decides playback
        int playback = -1;           // its playback permission: -1 unknown, 0 no, 1 yes
        bool supportFailed = false; // A support read (795 / 511) failed: rejects
        QString channelAbility;      // authCode login's 511 channelAbility ("" = not listed)
        bool allowedKnown = false; // The search reported its kept channels
        QSet<int> allowed;           // those channels
        QVector<LogRow> rows;       // newest first
        struct Cluster {
            bool finished = false;
            QVariantList events;
        };
        QHash<QString, Cluster> clusters; // trackId -> its events (cross-camera search)
        QSet<QString> keys;
        // The list is kept while the page is hidden. Shown again, a delta
        // search fetches only what's new since the newest kept row; past the
        // kept rows an older search goes on from the oldest one.
        enum class Fetch { Top, Delta, Older };
        Fetch fetch = Fetch::Top;
        QString cacheSig;           // the filter (minus its time range) the rows were searched with
        bool olderFinished = false; // the kept rows reach the end of the log
        qint64 deltaFrom = 0;       // the delta search's start
        QVector<LogRow> deltaRows;  // its rows, merged in when it finishes
        bool autoDelta = false;     // the delta search was started by a detection
        int autoRetries = 0;        // its retries when the event wasn't logged yet
    };
    struct ViewItem {
        bool log = false;
        qint64 host = -1;
        int idx = -1;          // into m_all, or the host's rows
        QString key;           // identity across rebuilds
        qint64 ts = 0;
        bool operator==(const ViewItem &o) const { return log == o.log && host == o.host && key == o.key; }
    };

    void reload();
    void rebuildView();
    bool isRepeat(qint64 hostId, int channel, const QString &type, qint64 now);
    void purgeExpired();
    void trimToCap();
    bool matchesLocal(const EventRecord &e) const;
    bool isLogHost(qint64 hostId) const { return m_logHosts.contains(hostId); }
    // Whether the device's Event Notifications allow a pop-up for this event
    // now; sets why when not. Records the pop-up for the interval.
    bool notifyAllowed(qint64 hostId, int channel, const QString &type, qint64 now,
                       QString *why);
    void popup(qint64 hostId, int channel, const QString &type, const QString &camera, qint64 when);
    // Hosts: ask each online one for its gates; drop log hosts that are gone.
    void scanHosts();
    void updateTypeChoices();
    void saveLogHosts() const;
    void startSearch(qint64 hostId, LogHost::Fetch fetch = LogHost::Fetch::Top);
    void startAllSearches();
    QString filterSig(const QVariantMap &filter) const;
    static QString rowStem(const LogRow &r);
    static void mergeDelta(LogHost &h);
    QVariantMap searchFilter(qint64 hostId, bool *excluded) const;
    QString cameraName(qint64 hostId, int channel) const;
    // EventManagerClusters.cpp
    void applyClusterPage(qint64 hostId, LogHost &h, const QVariantMap &page);
    QVariantList clusterItems(qint64 hostId, const QVariantList &events) const;
    int resolveChannel(qint64 hostId, const QVariantMap &ev) const;
    void pumpDetails();
    void clearDetails();
    struct Detail {
        bool loaded = false;
        QString imagePath;
        QStringList tags;
    };
    QHash<QString, Detail> m_details;   // "host|detailId|targetId"
    QStringList m_detailQueue;          // keys waiting, newest first
    QHash<QString, int> m_detailRows;   // key -> device row to ask
    bool m_detailBusy = false;
    QString m_detailInFlight;
    QString dayText(qint64 ts) const;

    Database *m_db;
    DeviceManager *m_devices;
    Notifier m_notifier;             // desktop notifications for new detections
    QVector<EventRecord> m_all; // This app's records, newest first
    QHash<qint64, LogHost> m_logHosts;
    struct SummaryHost {
        bool hub = false, nvr = false, aiBoost = false, briefChannelCount = false;
        bool authCode = false;
        int playback = -1; // -1 unknown, 0 no, 1 yes (authCode only)
        // 750, then 757 when boostAbility lists summaryReport; any failure
        // rejects the whole fetch (the entry stays hidden).
        bool structAsked = false, structDone = false, structFailed = false;
        bool structured = false;           // 757 ability lists alarmTypes
        QStringList ability;               // 757 range.ability
        bool crossSupported = false, crossEnable = false; // structured: crossCameraTrackCfg
        int row = -1;
    };
    QHash<qint64, SummaryHost> m_summaryHosts; // Hubs / NVRs from hostEntryGates
    QSet<qint64> m_gatesAsked;       // hosts whose gates arrived this run
    QHash<qint64, qint64> m_gatesPending; // host -> when its gates were asked (ms)
    QSet<qint64> m_otherHosts;       // configured hosts without an event log
    QVector<ViewItem> m_view;
    QString m_filter;
    QString m_cameraFilter;
    QString m_dayFilter;
    QStringList m_typeChoices;
    bool m_active = false;
    bool m_stale = false;            // a log host had a detection while hidden
    bool m_newEvents = false;
    bool m_following = true;          // the list sits at its top
    QSet<qint64> m_autoHosts;         // log hosts with a detection to load
    QTimer *m_autoTimer = nullptr;
    QHash<QString, int> m_coverRetries; // cover key -> retries of a recent event's cover (backoff step)
    void retryCover(const QString &key);
    void queueAutoDelta(qint64 hostId, int delayMs);
    void runAutoDeltas();
    int m_unread = 0;
    bool m_popupsEnabled = true;
    bool m_crossOnly = false;
    QHash<QString, qint64> m_lastSeen; // "host:channel:type" -> last detection (Unix s)
    QHash<QString, qint64> m_lastPopup; // "host:channel" -> last pop-up (Unix s)
};

} // namespace rl
