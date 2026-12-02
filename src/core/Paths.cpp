#include "Paths.h"

#include <QDir>
#include <QStandardPaths>

namespace rl {

static QString ensured(const QString &path)
{
    QDir().mkpath(path);
    return path;
}

QString Paths::dataDir()
{
    return ensured(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
}

QString Paths::configDir()
{
    return ensured(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
}

QString Paths::databaseFile()
{
    return dataDir() + QStringLiteral("/reolink.db");
}

QString Paths::thumbnailsDir()
{
    return ensured(dataDir() + QStringLiteral("/thumbnails"));
}

// Logs are state, not data (XDG): ~/.local/state. Resolved by hand because
// QStandardPaths only knows StateLocation from Qt 6.7 and we support 6.5.
QString Paths::logDir()
{
    QString base = qEnvironmentVariable("XDG_STATE_HOME");
    if (base.isEmpty() || !QDir::isAbsolutePath(base))
        base = QDir::homePath() + QStringLiteral("/.local/state");
    return ensured(base + QStringLiteral("/reolink-client"));
}

QString Paths::logFile()
{
    return logDir() + QStringLiteral("/reolink-client.log");
}

QString Paths::recordingsDir()
{
    return ensured(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)
                   + QStringLiteral("/Reolink"));
}

} // namespace rl
