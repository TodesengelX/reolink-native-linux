#pragma once

#include <QObject>
#include <QString>

namespace rl {

// App-wide preferences for Settings → This PC → General (issue #63), exposed
// to QML as the App singleton. The language is read once at start, so a
// change waits for restart(), which main() carries out.
class AppControl : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QString startLanguage READ startLanguage CONSTANT)
    // Hardware decoding as this run started: video already open keeps its
    // decoder, so a change shows "Restart now" until the next start.
    Q_PROPERTY(bool startHardwareDecode READ startHardwareDecode CONSTANT)

public:
    explicit AppControl(QObject *parent = nullptr);

    QString language() const { return m_language; }
    void setLanguage(const QString &code);
    // The language this run started with; differs from `language` until a restart.
    QString startLanguage() const { return m_startLanguage; }
    bool startHardwareDecode() const { return m_startHardwareDecode; }

    Q_INVOKABLE void restart() { emit restartRequested(); }

signals:
    void languageChanged();
    void restartRequested();

private:
    QString m_language;
    QString m_startLanguage;
    bool m_startHardwareDecode = true;
};

} // namespace rl
