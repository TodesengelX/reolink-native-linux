#pragma once

#include <QLoggingCategory>
#include <QMutex>
#include <QObject>
#include <QStringList>

#include <deque>

class QUrl;

Q_DECLARE_LOGGING_CATEGORY(lcCore)
Q_DECLARE_LOGGING_CATEGORY(lcProto)
Q_DECLARE_LOGGING_CATEGORY(lcMedia)
Q_DECLARE_LOGGING_CATEGORY(lcUi)

namespace rl {

// Format log lines and keep them in memory for the log window (LogStore), so a
// bug report needs no terminal (issue #63). Every line, the terminal's
// included, has passwords and tokens scrubbed first.
void installLogging();

// Also write the log to `path`, keeping the previous run's file as
// "<path>.1". Only the primary instance may call this: a launch that hands
// off to a running client would otherwise rotate that client's live log.
void startLogFile(const QString &path);

// The line with credentials removed: URL user:password@, password/token/user
// query parameters, and password/token values in JSON or XML.
QString scrubSecrets(const QString &line);

// The log lines of this run, for the log window. Lines can arrive on any
// thread; linesAdded is emitted on the GUI thread, a few times a second.
class LogStore : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString logDir READ logDir CONSTANT)
    // Debug lines too (every device command, every recording segment). Off by
    // default so the log stays readable; saved, and applies at once.
    Q_PROPERTY(bool detailed READ detailed WRITE setDetailed NOTIFY detailedChanged)

public:
    static constexpr int kMaxLines = 5000;

    static LogStore *instance();

    QString logDir() const;
    bool detailed() const { return m_detailed; }
    void setDetailed(bool on);
    void applyFilter(); // the category rules for the current `detailed`
    void setLogFile(const QString &path);

    Q_INVOKABLE QString text() const;     // the kept lines, oldest first
    Q_INVOKABLE void clear();             // empties the window, not the file
    Q_INVOKABLE void copyAll() const;     // to the clipboard
    Q_INVOKABLE bool saveTo(const QUrl &file) const;
    Q_INVOKABLE void openFolder() const;
    // A detail line from QML (page, layout, camera), as rl.ui debug. QML's own
    // LoggingCategory is unready while a page is being built, and Qt 6.7
    // rejects lines logged then with "provided without a valid name" (#62).
    Q_INVOKABLE void uiDebug(const QString &message) const;

    void append(const QString &line);     // thread-safe

signals:
    void linesAdded(const QString &lines); // newline-joined
    void cleared();
    void detailedChanged();

private:
    friend void installLogging(); // loads `detailed` without saving it back
    void flush();

    mutable QMutex m_mutex;
    std::deque<QString> m_lines;
    QStringList m_pending;
    bool m_flushScheduled = false;
    QString m_logFile;
    bool m_detailed = false;
};

} // namespace rl
