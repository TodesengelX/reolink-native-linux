#include "Database.h"

#include "Log.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace rl {

// A null QString binds as SQL NULL, which violates our NOT NULL text columns;
// the schema wants empty strings.
static QString sqlText(const QString &value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

Database::Database(const QString &filePath, const QString &connectionName)
    : m_filePath(filePath), m_connectionName(connectionName)
{
}

Database::~Database()
{
    if (QSqlDatabase::contains(m_connectionName)) {
        QSqlDatabase::database(m_connectionName).close();
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

QSqlDatabase Database::db() const
{
    return QSqlDatabase::database(m_connectionName);
}

bool Database::open()
{
    QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    database.setDatabaseName(m_filePath);
    if (!database.open()) {
        m_lastError = database.lastError().text();
        qCCritical(lcCore) << "Failed to open database" << m_filePath << ":" << m_lastError;
        return false;
    }
    // Owner-only permissions: no secrets live here (credentials are in the
    // keyring), but the device list / event history is still private.
    QFile::setPermissions(m_filePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    QSqlQuery pragma(database);
    pragma.exec(QStringLiteral("PRAGMA journal_mode=WAL"));
    pragma.exec(QStringLiteral("PRAGMA foreign_keys=ON"));
    return migrate();
}

int Database::schemaVersion() const
{
    QSqlQuery q(db());
    if (q.exec(QStringLiteral("SELECT version FROM schema_version")) && q.next())
        return q.value(0).toInt();
    return 0;
}

bool Database::migrate()
{
    static const QStringList migrationsV1 = {
        QStringLiteral("CREATE TABLE IF NOT EXISTS schema_version (version INTEGER NOT NULL)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS hosts ("
                       " id INTEGER PRIMARY KEY AUTOINCREMENT,"
                       " kind TEXT NOT NULL,"
                       " name TEXT NOT NULL,"
                       " addr TEXT NOT NULL,"
                       " port INTEGER NOT NULL DEFAULT 443,"
                       " https INTEGER NOT NULL DEFAULT 1,"
                       " username TEXT NOT NULL DEFAULT '',"
                       " model TEXT NOT NULL DEFAULT '',"
                       " created_at TEXT NOT NULL DEFAULT (datetime('now')))"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS channels ("
                       " host_id INTEGER NOT NULL REFERENCES hosts(id) ON DELETE CASCADE,"
                       " idx INTEGER NOT NULL,"
                       " name TEXT NOT NULL DEFAULT '',"
                       " model TEXT NOT NULL DEFAULT '',"
                       " PRIMARY KEY (host_id, idx))"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS layouts ("
                       " id INTEGER PRIMARY KEY AUTOINCREMENT,"
                       " name TEXT NOT NULL,"
                       " preset INTEGER NOT NULL DEFAULT 4,"
                       " panes_json TEXT NOT NULL DEFAULT '[]')"),
    };

    static const QStringList migrationsV2 = {
        QStringLiteral("CREATE TABLE IF NOT EXISTS events ("
                       " id INTEGER PRIMARY KEY AUTOINCREMENT,"
                       " host_id INTEGER NOT NULL,"
                       " channel INTEGER NOT NULL DEFAULT 0,"
                       " ts INTEGER NOT NULL,"
                       " type TEXT NOT NULL,"
                       " camera TEXT NOT NULL DEFAULT '',"
                       " thumbnail TEXT NOT NULL DEFAULT '')"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_events_ts ON events(ts DESC)"),
    };

    static const QStringList migrationsV3 = {
        QStringLiteral("ALTER TABLE hosts ADD COLUMN transport TEXT NOT NULL DEFAULT 'http'"),
    };

    // Saved layouts use the layouts table, unused until now.
    static const QStringList migrationsV4 = {
        QStringLiteral("ALTER TABLE layouts ADD COLUMN full_screen INTEGER NOT NULL DEFAULT 1"),
    };

    static const QStringList migrationsV5 = {
        QStringLiteral("ALTER TABLE layouts ADD COLUMN display_json TEXT NOT NULL DEFAULT '{}'"),
        QStringLiteral("ALTER TABLE layouts ADD COLUMN autostart INTEGER NOT NULL DEFAULT 0"),
    };

    // Ordered migrations; each bumps the stored version by one.
    const QVector<QPair<int, const QStringList *>> steps = {
        {1, &migrationsV1},
        {2, &migrationsV2},
        {3, &migrationsV3},
        {4, &migrationsV4},
        {5, &migrationsV5},
    };

    const int current = schemaVersion();
    QSqlDatabase database = db();
    for (const auto &[version, stmts] : steps) {
        if (current >= version)
            continue;
        if (!database.transaction()) {
            m_lastError = database.lastError().text();
            return false;
        }
        for (const QString &stmt : *stmts) {
            QSqlQuery q(database);
            if (!q.exec(stmt)) {
                m_lastError = q.lastError().text();
                qCCritical(lcCore) << "Migration to v" << version << "failed:" << m_lastError;
                database.rollback();
                return false;
            }
        }
        QSqlQuery q(database);
        q.exec(QStringLiteral("DELETE FROM schema_version"));
        q.prepare(QStringLiteral("INSERT INTO schema_version (version) VALUES (:v)"));
        q.bindValue(QStringLiteral(":v"), version);
        q.exec();
        if (!database.commit()) {
            m_lastError = database.lastError().text();
            database.rollback();
            return false;
        }
        qCInfo(lcCore) << "Database migrated to schema v" << version;
    }
    return true;
}

bool Database::writeLayout(const QString &sql, const LayoutRecord &rec, qint64 *newId)
{
    const auto json = [](const QJsonDocument &doc) {
        return QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
    };
    const LayoutDisplay &d = rec.display;
    QJsonObject display;
    if (!d.model.isEmpty() || !d.connector.isEmpty())
        display = {{"manufacturer", d.manufacturer}, {"model", d.model}, {"serial", d.serial},
                   {"connector", d.connector}, {"width", d.size.width()}, {"height", d.size.height()}};
    QSqlQuery q(db());
    q.prepare(sql);
    q.bindValue(QStringLiteral(":name"), sqlText(rec.name));
    q.bindValue(QStringLiteral(":preset"), rec.preset);
    q.bindValue(QStringLiteral(":panes"),
                json(QJsonDocument(QJsonArray::fromStringList(rec.cameras))));
    q.bindValue(QStringLiteral(":display"), json(QJsonDocument(display)));
    q.bindValue(QStringLiteral(":auto"), rec.autostart ? 1 : 0);
    q.bindValue(QStringLiteral(":full"), rec.fullScreen ? 1 : 0);
    if (!newId)
        q.bindValue(QStringLiteral(":id"), rec.id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        qCWarning(lcCore) << "Saving layout failed:" << m_lastError;
        return false;
    }
    if (newId)
        *newId = q.lastInsertId().toLongLong();
    return true;
}

qint64 Database::addLayout(const LayoutRecord &rec)
{
    qint64 id = -1;
    writeLayout(QStringLiteral("INSERT INTO layouts (name, preset, panes_json, full_screen,"
                              " display_json, autostart)"
                              " VALUES (:name, :preset, :panes, :full, :display, :auto)"),
               rec, &id);
    return id;
}

bool Database::updateLayout(const LayoutRecord &rec)
{
    return writeLayout(QStringLiteral("UPDATE layouts SET name = :name, preset = :preset,"
                                     " panes_json = :panes, full_screen = :full,"
                                     " display_json = :display, autostart = :auto WHERE id = :id"),
                      rec, nullptr);
}

bool Database::removeLayout(qint64 id)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("DELETE FROM layouts WHERE id = :id"));
    q.bindValue(QStringLiteral(":id"), id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

QVector<LayoutRecord> Database::layouts() const
{
    QVector<LayoutRecord> out;
    QSqlQuery q(db());
    if (!q.exec(QStringLiteral("SELECT id, name, preset, panes_json, full_screen, display_json,"
                               " autostart FROM layouts ORDER BY id")))
        return out;
    while (q.next()) {
        LayoutRecord r;
        r.id = q.value(0).toLongLong();
        r.name = q.value(1).toString();
        r.preset = q.value(2).toInt();
        for (const QJsonValue v : QJsonDocument::fromJson(q.value(3).toByteArray()).array())
            r.cameras.append(v.toString());
        r.fullScreen = q.value(4).toBool();
        const QJsonObject d = QJsonDocument::fromJson(q.value(5).toByteArray()).object();
        r.display = {d["manufacturer"].toString(), d["model"].toString(), d["serial"].toString(),
                     d["connector"].toString(), QSize(d["width"].toInt(-1), d["height"].toInt(-1))};
        r.autostart = q.value(6).toBool();
        out.append(r);
    }
    return out;
}

qint64 Database::addEvent(const EventRecord &rec)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral(
        "INSERT INTO events (host_id, channel, ts, type, camera, thumbnail)"
        " VALUES (:host, :ch, :ts, :type, :cam, :thumb)"));
    q.bindValue(QStringLiteral(":host"), rec.hostId);
    q.bindValue(QStringLiteral(":ch"), rec.channel);
    q.bindValue(QStringLiteral(":ts"), rec.timestamp);
    q.bindValue(QStringLiteral(":type"), rec.type);
    q.bindValue(QStringLiteral(":cam"), sqlText(rec.camera));
    q.bindValue(QStringLiteral(":thumb"), sqlText(rec.thumbnail));
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toLongLong();
}

QVector<EventRecord> Database::recentEvents(int limit) const
{
    QVector<EventRecord> out;
    QSqlQuery q(db());
    q.prepare(QStringLiteral("SELECT id, host_id, channel, ts, type, camera, thumbnail"
                             " FROM events ORDER BY ts DESC, id DESC LIMIT :lim"));
    q.bindValue(QStringLiteral(":lim"), limit);
    if (!q.exec())
        return out;
    while (q.next()) {
        EventRecord r;
        r.id = q.value(0).toLongLong();
        r.hostId = q.value(1).toLongLong();
        r.channel = q.value(2).toInt();
        r.timestamp = q.value(3).toLongLong();
        r.type = q.value(4).toString();
        r.camera = q.value(5).toString();
        r.thumbnail = q.value(6).toString();
        out.append(r);
    }
    return out;
}

bool Database::clearEvents()
{
    QSqlQuery q(db());
    if (!q.exec(QStringLiteral("DELETE FROM events"))) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

bool Database::setEventThumbnail(qint64 id, const QString &path)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("UPDATE events SET thumbnail = :thumb WHERE id = :id"));
    q.bindValue(QStringLiteral(":thumb"), path);
    q.bindValue(QStringLiteral(":id"), id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

bool Database::trimEvents(int keep)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral(
        "DELETE FROM events WHERE id NOT IN "
        "(SELECT id FROM events ORDER BY ts DESC, id DESC LIMIT :keep)"));
    q.bindValue(QStringLiteral(":keep"), keep);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

QStringList Database::deleteEventsBefore(qint64 cutoff)
{
    QStringList thumbnails;
    QSqlQuery q(db());
    q.prepare(QStringLiteral("SELECT thumbnail FROM events WHERE ts < :cut AND thumbnail != ''"));
    q.bindValue(QStringLiteral(":cut"), cutoff);
    if (q.exec())
        while (q.next())
            thumbnails << q.value(0).toString();
    q.prepare(QStringLiteral("DELETE FROM events WHERE ts < :cut"));
    q.bindValue(QStringLiteral(":cut"), cutoff);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return {};
    }
    return thumbnails;
}

qint64 Database::addHost(const HostRecord &rec)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral(
        "INSERT INTO hosts (kind, transport, name, addr, port, https, username, model)"
        " VALUES (:kind, :transport, :name, :addr, :port, :https, :username, :model)"));
    q.bindValue(QStringLiteral(":kind"), rec.kind);
    q.bindValue(QStringLiteral(":transport"), rec.transport == QLatin1String("baichuan")
                                                   ? QStringLiteral("baichuan")
                                                   : QStringLiteral("http"));
    q.bindValue(QStringLiteral(":name"), sqlText(rec.name));
    q.bindValue(QStringLiteral(":addr"), rec.addr);
    q.bindValue(QStringLiteral(":port"), rec.port);
    q.bindValue(QStringLiteral(":https"), rec.https ? 1 : 0);
    q.bindValue(QStringLiteral(":username"), sqlText(rec.username));
    q.bindValue(QStringLiteral(":model"), sqlText(rec.model));
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toLongLong();
}

bool Database::removeHost(qint64 id)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("DELETE FROM hosts WHERE id = :id"));
    q.bindValue(QStringLiteral(":id"), id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

bool Database::updateHost(const HostRecord &rec)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral(
        "UPDATE hosts SET kind=:kind, transport=:transport, name=:name, addr=:addr, port=:port, https=:https,"
        " username=:username, model=:model WHERE id=:id"));
    q.bindValue(QStringLiteral(":kind"), rec.kind);
    q.bindValue(QStringLiteral(":transport"), rec.transport == QLatin1String("baichuan")
                                                   ? QStringLiteral("baichuan")
                                                   : QStringLiteral("http"));
    q.bindValue(QStringLiteral(":name"), sqlText(rec.name));
    q.bindValue(QStringLiteral(":addr"), rec.addr);
    q.bindValue(QStringLiteral(":port"), rec.port);
    q.bindValue(QStringLiteral(":https"), rec.https ? 1 : 0);
    q.bindValue(QStringLiteral(":username"), sqlText(rec.username));
    q.bindValue(QStringLiteral(":model"), sqlText(rec.model));
    q.bindValue(QStringLiteral(":id"), rec.id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

QVector<HostRecord> Database::hosts() const
{
    QVector<HostRecord> out;
    QSqlQuery q(db());
    if (!q.exec(QStringLiteral(
            "SELECT id, kind, transport, name, addr, port, https, username, model FROM hosts ORDER BY id")))
        return out;
    while (q.next()) {
        HostRecord r;
        r.id = q.value(0).toLongLong();
        r.kind = q.value(1).toString();
        r.transport = q.value(2).toString();
        r.name = q.value(3).toString();
        r.addr = q.value(4).toString();
        r.port = q.value(5).toInt();
        r.https = q.value(6).toInt() != 0;
        r.username = q.value(7).toString();
        r.model = q.value(8).toString();
        out.append(r);
    }
    return out;
}

} // namespace rl
