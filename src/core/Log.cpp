#include "Log.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QUrl>

#include <cstdio>

Q_LOGGING_CATEGORY(lcCore, "rl.core")
Q_LOGGING_CATEGORY(lcProto, "rl.proto")
Q_LOGGING_CATEGORY(lcMedia, "rl.media")
Q_LOGGING_CATEGORY(lcUi, "rl.ui")

namespace rl {

namespace {

QtMessageHandler g_previous = nullptr;
QMutex g_fileMutex;
QFile *g_file = nullptr;
qint64 g_fileBytes = 0;
// A runaway reconnect loop must not fill the disk: stop writing past this.
constexpr qint64 kMaxFileBytes = 5 * 1024 * 1024;
// Set while this thread is inside the handler, so a message logged by the
// handler's own work (a file error, say) can't recurse into it.
thread_local bool t_inHandler = false;

void writeToFile(const QString &line)
{
    QMutexLocker lock(&g_fileMutex);
    if (!g_file || g_fileBytes > kMaxFileBytes)
        return;
    QByteArray bytes = line.toUtf8() + '\n';
    g_fileBytes += bytes.size();
    if (g_fileBytes > kMaxFileBytes)
        bytes += "[log file size limit reached; later lines are only in the log window]\n";
    g_file->write(bytes);
    g_file->flush(); // a crash right after must still leave the line on disk
}

void handler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (t_inHandler) {
        if (g_previous)
            g_previous(type, context, message);
        return;
    }
    t_inHandler = true;
    const QString clean = scrubSecrets(message);
    const QString line = qFormatLogMessage(type, context, clean);
    writeToFile(line);
    LogStore::instance()->append(line);
    t_inHandler = false;
    if (g_previous)
        g_previous(type, context, clean);
    else
        std::fprintf(stderr, "%s\n", qPrintable(line));
}

} // namespace

void installLogging()
{
    qSetMessagePattern(
        QStringLiteral("%{time hh:mm:ss.zzz} %{category} "
                       "%{if-debug}D%{endif}%{if-info}I%{endif}%{if-warning}W%{endif}"
                       "%{if-critical}C%{endif}%{if-fatal}F%{endif} %{message}"));
    LogStore *store = LogStore::instance(); // created on this (the GUI) thread
    store->m_detailed = QSettings().value(QStringLiteral("log/detailed"), false).toBool();
    store->applyFilter();
    // Once only: a second install would make the handler its own "previous"
    // and recurse until the stack runs out.
    static bool installed = false;
    if (!installed) {
        installed = true;
        g_previous = qInstallMessageHandler(handler);
    }
}

void startLogFile(const QString &path)
{
    QMutexLocker lock(&g_fileMutex);
    if (g_file || path.isEmpty())
        return;
    // Keep the previous run: after a crash, that is the log worth reading.
    const QString previous = path + QStringLiteral(".1");
    if (QFile::exists(path)) {
        QFile::remove(previous);
        QFile::rename(path, previous);
    }
    auto *file = new QFile(path);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        delete file;
        return;
    }
    g_file = file;
    g_fileBytes = 0;
    LogStore::instance()->setLogFile(path);
}

QString scrubSecrets(const QString &line)
{
    // Cheap pre-check: most lines carry nothing that could be a secret.
    if (!line.contains(QLatin1String("://")) && !line.contains(QLatin1Char('='))
        && !line.contains(QLatin1String("assword"), Qt::CaseInsensitive)
        && !line.contains(QLatin1String("token"), Qt::CaseInsensitive)
        && !line.contains(QLatin1String("pwd"), Qt::CaseInsensitive))
        return line;

    static const QRegularExpression urlUserInfo(
        QStringLiteral(R"re(([a-zA-Z][a-zA-Z0-9+.\-]*://)[^\s/@"'<>]+@)re"));
    // Secret keys anywhere ("password=x" in a message too); user names only
    // as URL parameters, where they come with a password.
    static const QRegularExpression queryParam(
        QStringLiteral(R"re(((?:[?&;](?:user|username)|\b(?:password|passwd|pwd|token))=)[^&\s"'<>]*)re"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression jsonValue(
        QStringLiteral(R"re(("(?:password|passwd|pwd|token)"\s*:\s*")[^"]*("))re"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression xmlValue(
        QStringLiteral(R"re((<(password|passwd|pwd|token)>)[^<]*(</\2>))re"),
        QRegularExpression::CaseInsensitiveOption);

    QString out = line;
    out.replace(urlUserInfo, QStringLiteral("\\1<redacted>@"));
    out.replace(queryParam, QStringLiteral("\\1<redacted>"));
    out.replace(jsonValue, QStringLiteral("\\1<redacted>\\2"));
    out.replace(xmlValue, QStringLiteral("\\1<redacted>\\3"));
    return out;
}

LogStore *LogStore::instance()
{
    // Never deleted: messages can still arrive from static destructors.
    static LogStore *store = new LogStore;
    return store;
}

QString LogStore::logDir() const
{
    QMutexLocker lock(&m_mutex);
    return m_logFile.isEmpty() ? QString() : QFileInfo(m_logFile).absolutePath();
}

void LogStore::setDetailed(bool on)
{
    if (on == m_detailed)
        return;
    m_detailed = on;
    QSettings().setValue(QStringLiteral("log/detailed"), on);
    applyFilter();
    qCInfo(lcCore) << "detailed logging" << (on ? "on" : "off");
    emit detailedChanged();
}

// Our categories' debug lines follow the switch; Qt's own stay off. Rules set
// here sit below QT_LOGGING_RULES, so a developer's environment still wins.
void LogStore::applyFilter()
{
    QLoggingCategory::setFilterRules(m_detailed ? QStringLiteral("rl.*.debug=true")
                                                : QStringLiteral("rl.*.debug=false"));
}

void LogStore::setLogFile(const QString &path)
{
    QMutexLocker lock(&m_mutex);
    m_logFile = path;
}

QString LogStore::text() const
{
    QMutexLocker lock(&m_mutex);
    QStringList lines;
    lines.reserve(static_cast<qsizetype>(m_lines.size()));
    for (const QString &line : m_lines)
        lines.append(line);
    return lines.join(QLatin1Char('\n'));
}

void LogStore::clear()
{
    {
        QMutexLocker lock(&m_mutex);
        m_lines.clear();
        m_pending.clear();
    }
    emit cleared();
}

void LogStore::copyAll() const
{
    if (QClipboard *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text());
}

bool LogStore::saveTo(const QUrl &url) const
{
    QFile file(url.isLocalFile() ? url.toLocalFile() : url.toString());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    return file.write(text().toUtf8() + '\n') > 0;
}

void LogStore::openFolder() const
{
    const QString dir = logDir();
    if (!dir.isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void LogStore::uiDebug(const QString &message) const
{
    qCDebug(lcUi).noquote() << message;
}

void LogStore::append(const QString &line)
{
    bool schedule = false;
    {
        QMutexLocker lock(&m_mutex);
        m_lines.push_back(line);
        while (m_lines.size() > static_cast<size_t>(kMaxLines))
            m_lines.pop_front();
        m_pending.append(line);
        if (m_pending.size() > kMaxLines)
            m_pending.removeFirst();
        if (!m_flushScheduled) {
            m_flushScheduled = true;
            schedule = true;
        }
    }
    // Batch: one signal per ~150 ms rather than one per line, from whatever
    // thread logged, delivered on this object's (the GUI) thread.
    if (schedule)
        QMetaObject::invokeMethod(
            this, [this] { QTimer::singleShot(150, this, &LogStore::flush); },
            Qt::QueuedConnection);
}

void LogStore::flush()
{
    QStringList lines;
    {
        QMutexLocker lock(&m_mutex);
        lines.swap(m_pending);
        m_flushScheduled = false;
    }
    if (!lines.isEmpty())
        emit linesAdded(lines.join(QLatin1Char('\n')));
}

} // namespace rl
