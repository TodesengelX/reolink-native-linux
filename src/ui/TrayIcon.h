#pragma once

#include <QObject>
#include <QSystemTrayIcon>

class QAction;
class QMenu;
class QDBusServiceWatcher;

namespace rl {

// Exposed to QML as the "Tray" singleton so Main.qml can route window-close
// to hide.
class TrayIcon : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool closeToTray READ closeToTray WRITE setCloseToTray NOTIFY closeToTrayChanged)
    // Start hidden in the tray at login: an XDG autostart entry, or under
    // Flatpak a request to the Background portal (which writes the entry on
    // the host and may ask the user first).
    Q_PROPERTY(bool startOnLogin READ startOnLogin WRITE setStartOnLogin NOTIFY startOnLoginChanged)
    // A portal request is waiting for its answer (its dialog may be open).
    Q_PROPERTY(bool startOnLoginPending READ startOnLoginPending NOTIFY startOnLoginPendingChanged)

public:
    explicit TrayIcon(QObject *parent = nullptr);

    bool available() const { return m_available; }
    bool closeToTray() const { return m_closeToTray; }
    void setCloseToTray(bool on);

    bool startOnLogin() const;
    void setStartOnLogin(bool on);
    bool startOnLoginPending() const { return m_portalPending; }

    // No tray yet (started at login before the panel): watch for one for
    // up to `timeoutMs`; trayWaitTimedOut() if none turns up.
    void waitForTray(int timeoutMs);
    bool waitingForTray() const { return m_trayWatcher != nullptr && !m_trayWaitOver; }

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

signals:
    void availableChanged();
    void closeToTrayChanged();
    void startOnLoginChanged();
    void startOnLoginPendingChanged();
    void startOnLoginFailed(const QString &message);
    void trayWaitTimedOut();
    void openRequested();
    void quitRequested();
    void popupsToggled(bool on);

private slots:
    void onBackgroundResponse(uint response, const QVariantMap &results);

private:
    QString autostartFile() const;
    QString launchCommand() const;
    void setupTray();
    void refreshAutostartEntry();
    bool writeAutostartEntry();
    void requestFlatpakAutostart(bool on);
    void subscribeResponse(const QString &path);
    void setPortalPending(bool pending);
    void finishPortalRequest(bool ok);
    void syncAutostartAction();

    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_menu = nullptr;
    QAction *m_popups = nullptr;
    QAction *m_closeToTrayAction = nullptr;
    QAction *m_autostartAction = nullptr;
    QString m_portalRequestPath; // the Background portal request in flight
    QDBusServiceWatcher *m_trayWatcher = nullptr;
    bool m_portalPending = false;
    bool m_trayWaitOver = false;
    bool m_portalWanted = false;
    bool m_popupsChecked = true;
    bool m_available = false;
    bool m_closeToTray = true;
};

} // namespace rl
