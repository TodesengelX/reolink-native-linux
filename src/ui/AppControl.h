#pragma once

#include <QObject>
#include <QSize>
#include <QString>

class QWindow;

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
    // Live view: the 1- and 2-camera layouts use the main (HD) stream when
    // their panes are big enough. Read by LiveViewPage, set in General.
    Q_PROPERTY(bool hdFewPanes READ hdFewPanes WRITE setHdFewPanes NOTIFY hdFewPanesChanged)
    // The window with the keyboard, or null. A shortcut also matches
    // while another of the app's windows (log, pop-outs, PTZ) is in front;
    // where they have the same key, Qt runs none, so each checks this.
    Q_PROPERTY(QObject *focusWindow READ focusWindow NOTIFY focusWindowChanged)

public:
    explicit AppControl(QObject *parent = nullptr);

    QString language() const { return m_language; }
    void setLanguage(const QString &code);
    // The language this run started with; differs from `language` until a restart.
    QString startLanguage() const { return m_startLanguage; }
    bool startHardwareDecode() const { return m_startHardwareDecode; }
    bool hdFewPanes() const { return m_hdFewPanes; }
    void setHdFewPanes(bool on);
    QObject *focusWindow() const;

    Q_INVOKABLE void restart() { emit restartRequested(); }
    // The usable size (without panels) of the screen `window` is on; an
    // empty size when unknown. QML's Screen only has the whole desktop's.
    Q_INVOKABLE QSize screenAvailableSize(QWindow *window) const;

signals:
    void languageChanged();
    void hdFewPanesChanged();
    void focusWindowChanged();
    void restartRequested();

private:
    QString m_language;
    QString m_startLanguage;
    bool m_startHardwareDecode = true;
    bool m_hdFewPanes = true;
};

} // namespace rl
