#pragma once

#include <QSize>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>
#include <QVector>

namespace rl {

struct HostRecord {
    qint64 id = -1;
    QString kind;     // "camera" | "nvr" | "stream" (direct URL, for testing/generic RTSP)
    QString transport = QStringLiteral("http"); // "http" | "baichuan"
    QString name;
    QString addr;     // IP/hostname, or full URL when kind == "stream"
    int port = 443;
    bool https = true;
    QString username;
    QString model;
};

struct EventRecord {
    qint64 id = -1;
    qint64 hostId = -1;
    int channel = 0;
    qint64 timestamp = 0; // Unix seconds (UTC)
    QString type;         // "motion" | "person" | "vehicle" | "pet" | "visitor"
    QString camera;       // device name at event time
    QString thumbnail;    // optional JPEG path
};

// A display as the system describes it. Which fields are filled varies: X11
// often gives only the connector, and serial numbers are frequently missing.
struct LayoutDisplay {
    QString manufacturer;
    QString model;
    QString serial;
    QString connector; // "HDMI-2"
    QSize size;        // pixels, for the label
};

// A saved layout: named panes with their cameras.
struct LayoutRecord {
    qint64 id = -1;
    QString name;
    int preset = 1;         // panes, as in Live View
    QStringList cameras;    // "hostId:channel" per pane, "" = empty
    bool fullScreen = true; // else it opens in a window
    LayoutDisplay display;  // empty = the one the app is on
    bool autostart = false; // shown when the app starts
};

// SQLite-backed application store: devices, channels, saved layouts.
// Schema is versioned; open() runs pending migrations.
class Database
{
public:
    // connectionName lets tests open isolated databases.
    explicit Database(const QString &filePath,
                      const QString &connectionName = QStringLiteral("main"));
    ~Database();

    bool open();
    QString lastError() const { return m_lastError; }
    int schemaVersion() const;

    qint64 addHost(const HostRecord &rec);
    bool removeHost(qint64 id);
    bool updateHost(const HostRecord &rec);
    QVector<HostRecord> hosts() const;

    qint64 addLayout(const LayoutRecord &rec);
    bool updateLayout(const LayoutRecord &rec);
    bool removeLayout(qint64 id);
    QVector<LayoutRecord> layouts() const;

    // Events (motion / AI detections), newest first.
    qint64 addEvent(const EventRecord &rec);
    QVector<EventRecord> recentEvents(int limit = 500) const;
    bool clearEvents();
    // Retention cap: delete all but the newest `keep` events.
    bool trimEvents(int keep);
    // Age-based retention: delete events older than `cutoff` (Unix seconds).
    // Returns the thumbnail paths of the deleted rows so the caller can remove
    // the files.
    QStringList deleteEventsBefore(qint64 cutoff);
    bool setEventThumbnail(qint64 id, const QString &path);

private:
    bool migrate();
    bool writeLayout(const QString &sql, const LayoutRecord &rec, qint64 *newId);
    QSqlDatabase db() const;

    QString m_filePath;
    QString m_connectionName;
    QString m_lastError;
};

} // namespace rl
