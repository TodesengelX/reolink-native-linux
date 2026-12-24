#pragma once

#include <QObject>
#include <QSystemTrayIcon>

class QAction;
class QMenu;

namespace rl {

// System-tray presence: keeps the app monitoring (detection poll, desktop
// notifications) with the window closed, KDE StatusNotifier-style. Exposed to
// QML as the "Tray" singleton so Main.qml can route window-close to hide.
class TrayIcon : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool closeToTray READ closeToTray WRITE setCloseToTray NOTIFY closeToTrayChanged)

public:
    explicit TrayIcon(QObject *parent = nullptr);

    bool available() const { return m_available; }
    bool closeToTray() const { return m_closeToTray; }
    void setCloseToTray(bool on);

    bool startOnLogin() const;
    void setStartOnLogin(bool on);

    // Quit as the tray menu's Quit does (QML: closing the window with "Keep
    // running when closed" off). Waiting for Qt to quit when the last window
    // closes isn't enough: an open log or pop-out window keeps it running (#62).
    Q_INVOKABLE void quit() { emit quitRequested(); }
    // The window just closed to the tray: say so once, so a closed window that
    // keeps running doesn't look like a hang where the tray is easy to miss,
    // such as GNOME (#59).
    Q_INVOKABLE void noteHiddenToTray();

    void setUnread(int unread); // tooltip badge
    void setPopupsChecked(bool on); // mirror EventManager::popupsEnabled
    void setEventsEnabled(bool on); // greys the pop-ups item while events are off

signals:
    void closeToTrayChanged();
    void openRequested();
    void quitRequested();
    void popupsToggled(bool on);

private:
    QString autostartFile() const;
    QString launchCommand() const;

    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_menu = nullptr;
    QAction *m_popups = nullptr;
    QAction *m_closeToTrayAction = nullptr;
    bool m_available = false;
    bool m_closeToTray = true;
};

} // namespace rl
