#include "TrayIcon.h"

#include "Autostart.h"
#include "core/Log.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusObjectPath>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QMenu>
#include <QPointer>
#include <QSignalBlocker>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

namespace rl {

namespace {
bool inFlatpak() { return qEnvironmentVariableIsSet("FLATPAK_ID"); }
const QString kFlatpakAutostartKey = QStringLiteral("tray/flatpakAutostart");
} // namespace

TrayIcon::TrayIcon(QObject *parent) : QObject(parent)
{
    QSettings settings;
    m_closeToTray = settings.value(QStringLiteral("tray/closeToTray"), true).toBool();
    refreshAutostartEntry();
    if (QSystemTrayIcon::isSystemTrayAvailable())
        setupTray();
}

void TrayIcon::waitForTray(int timeoutMs)
{
    if (m_available || m_trayWatcher)
        return;
    // Wait for the panel's StatusNotifierWatcher before deciding there is no
    // tray.
    qCInfo(lcUi) << "no system tray yet; waiting up to" << timeoutMs << "ms for one";
    m_trayWatcher = new QDBusServiceWatcher(QStringLiteral("org.kde.StatusNotifierWatcher"),
                                            QDBusConnection::sessionBus(),
                                            QDBusServiceWatcher::WatchForRegistration, this);
    QPointer<QTimer> poll = new QTimer(this);
    poll->setInterval(500); // the watcher alone can miss a tray host that came up meanwhile
    auto check = [this, poll] {
        if (!m_trayWatcher || m_available || !QSystemTrayIcon::isSystemTrayAvailable())
            return;
        if (poll)
            poll->deleteLater();
        m_trayWatcher->deleteLater();
        m_trayWatcher = nullptr;
        qCInfo(lcUi) << "system tray is up";
        setupTray();
    };
    connect(m_trayWatcher, &QDBusServiceWatcher::serviceRegistered, this, check);
    connect(poll, &QTimer::timeout, this, check);
    poll->start();
    // After the wait the window is shown, but the watcher stays: a tray that
    // comes up later (a panel restarted, an extension turned on) still gets
    // the icon. Only the polling stops.
    QTimer::singleShot(timeoutMs, this, [this, poll] {
        if (poll)
            poll->deleteLater();
        if (m_available)
            return;
        m_trayWaitOver = true;
        qCInfo(lcUi) << "still no system tray; showing the window";
        emit trayWaitTimedOut();
    });
}

void TrayIcon::setupTray()
{
    m_available = true;
    QIcon icon;
    for (const int size : {16, 24, 32, 48, 64, 128})
        icon.addFile(QStringLiteral(":/icons/reolink-%1.png").arg(size), QSize(size, size));

    m_menu = new QMenu();
    QAction *open = m_menu->addAction(tr("Open Reolink Client"));
    connect(open, &QAction::triggered, this, &TrayIcon::openRequested);
    m_menu->addSeparator();

    m_closeToTrayAction = m_menu->addAction(tr("Keep running when closed"));
    m_closeToTrayAction->setCheckable(true);
    m_closeToTrayAction->setChecked(m_closeToTray);
    connect(m_closeToTrayAction, &QAction::toggled, this, &TrayIcon::setCloseToTray);

    m_autostartAction = m_menu->addAction(tr("Start on login"));
    m_autostartAction->setCheckable(true);
    m_autostartAction->setChecked(startOnLogin());
    connect(m_autostartAction, &QAction::toggled, this, &TrayIcon::setStartOnLogin);

    m_popups = m_menu->addAction(tr("Show event pop-ups"));
    m_popups->setCheckable(true);
    m_popups->setChecked(m_popupsChecked);
    connect(m_popups, &QAction::toggled, this, &TrayIcon::popupsToggled);

    m_menu->addSeparator();
    QAction *quit = m_menu->addAction(tr("Quit"));
    connect(quit, &QAction::triggered, this, [this] {
        // Hide immediately for feedback, and emit only after this menu
        // callback has unwound — quitting from inside the menu's own handler
        // (or its nested/D-Bus event loop) can tear down the icon without
        // ending the app's main loop.
        if (m_tray)
            m_tray->hide();
        QTimer::singleShot(0, this, [this] { emit quitRequested(); });
    });

    m_tray = new QSystemTrayIcon(icon, this);
    m_tray->setContextMenu(m_menu);
    m_tray->setToolTip(tr("Reolink Client"));
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](auto reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
            emit openRequested();
    });
    m_tray->show();
    emit availableChanged();
}

void TrayIcon::setCloseToTray(bool on)
{
    if (m_closeToTray == on)
        return;
    m_closeToTray = on;
    QSettings().setValue(QStringLiteral("tray/closeToTray"), on);
    // Also set from Settings → General: keep the menu's tick in step.
    if (m_closeToTrayAction && m_closeToTrayAction->isChecked() != on) {
        const QSignalBlocker block(m_closeToTrayAction);
        m_closeToTrayAction->setChecked(on);
    }
    emit closeToTrayChanged();
}

void TrayIcon::noteHiddenToTray()
{
    QSettings settings;
    const QString key = QStringLiteral("tray/hiddenNoticeShown");
    if (!m_tray || settings.value(key, false).toBool())
        return;
    settings.setValue(key, true);
    m_tray->showMessage(tr("Reolink Client is still running"),
                        tr("It keeps watching your cameras in the system tray. To quit, choose Quit "
                           "in its tray menu, or turn off \"Keep running when closed\" in "
                           "Settings → This computer → General."),
                        QSystemTrayIcon::Information, 10000);
}

void TrayIcon::setPopupsChecked(bool on)
{
    m_popupsChecked = on;
    if (m_popups && m_popups->isChecked() != on) {
        const QSignalBlocker block(m_popups);
        m_popups->setChecked(on);
    }
}

void TrayIcon::setUnread(int unread)
{
    if (m_tray)
        m_tray->setToolTip(unread > 0 ? tr("Reolink Client — %n new event(s)", nullptr, unread)
                                      : tr("Reolink Client"));
}

QString TrayIcon::autostartFile() const
{
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
           + QStringLiteral("/autostart/io.github.todesengelx.ReolinkLinux.desktop");
}

QString TrayIcon::launchCommand() const
{
    // The AppImage mount point is transient — autostart must point at the
    // .AppImage file itself, not the extracted binary inside it.
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    return appImage.isEmpty() ? QCoreApplication::applicationFilePath() : appImage;
}

bool TrayIcon::startOnLogin() const
{
    // Inside the sandbox the host's autostart folder can't be seen; the
    // portal's last answer is kept instead.
    if (inFlatpak())
        return QSettings().value(kFlatpakAutostartKey, false).toBool();
    QFile f(autostartFile());
    if (!f.open(QIODevice::ReadOnly))
        return false;
    // Hidden=true (the desktop's autostart settings turned it off) is off.
    return !autostart::parseDesktopEntry(QString::fromUtf8(f.readAll())).hidden;
}

void TrayIcon::refreshAutostartEntry()
{
    // An entry whose program is gone (the AppImage moved or was renamed, or
    // the old unquoted Exec= cut a path at its first space) is rewritten to
    // start this copy. Anything else is the user's or another copy's and is
    // left exactly as it is, including entries the desktop turned off.
    if (inFlatpak())
        return;
    QFile f(autostartFile());
    if (!f.open(QIODevice::ReadOnly))
        return;
    const autostart::Entry e = autostart::parseDesktopEntry(QString::fromUtf8(f.readAll()));
    f.close();
    if (!autostart::needsRewrite(e))
        return;
    qCInfo(lcUi) << "start on login: the autostart entry starts" << e.program
                 << "which is gone; pointing it at" << launchCommand();
    writeAutostartEntry();
}

bool TrayIcon::writeAutostartEntry()
{
    const QString path = autostartFile();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    const QByteArray data = autostart::desktopEntry(launchCommand()).toUtf8();
    return f.write(data) == data.size() && f.flush();
}

void TrayIcon::setStartOnLogin(bool on)
{
    if (inFlatpak()) {
        requestFlatpakAutostart(on);
        return;
    }
    const bool done = on ? writeAutostartEntry()
                         : (!QFile::exists(autostartFile()) || QFile::remove(autostartFile()));
    if (!done) {
        qCWarning(lcUi) << "start on login: couldn't" << (on ? "write" : "remove") << autostartFile();
        emit startOnLoginFailed(on ? tr("Couldn't turn on Start on login.")
                                   : tr("Couldn't turn off Start on login."));
    }
    syncAutostartAction();
    emit startOnLoginChanged();
}

void TrayIcon::subscribeResponse(const QString &path)
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    const QString iface = QStringLiteral("org.freedesktop.portal.Request");
    if (!m_portalRequestPath.isEmpty())
        bus.disconnect(QString(), m_portalRequestPath, iface, QStringLiteral("Response"), this,
                       SLOT(onBackgroundResponse(uint, QVariantMap)));
    m_portalRequestPath = path;
    if (!path.isEmpty())
        bus.connect(QString(), path, iface, QStringLiteral("Response"), this,
                    SLOT(onBackgroundResponse(uint, QVariantMap)));
}

void TrayIcon::setPortalPending(bool pending)
{
    if (m_portalPending == pending)
        return;
    m_portalPending = pending;
    emit startOnLoginPendingChanged();
}

void TrayIcon::requestFlatpakAutostart(bool on)
{
    if (m_portalPending) {
        syncAutostartAction(); // the tray menu's tick flipped: put it back
        return;
    }
    // org.freedesktop.portal.Background.RequestBackground. The answer comes
    // later as a Response signal on a request object whose path is known in
    // advance from the sender name and our handle token, so listen there
    // before asking (no race with a quick reply). An older portal may
    // answer with another path; then listen there instead.
    QDBusConnection bus = QDBusConnection::sessionBus();
    const QString token = QStringLiteral("reolink_")
                          + QUuid::createUuid().toString(QUuid::Id128).left(12);
    QString sender = bus.baseService().mid(1);
    sender.replace(u'.', u'_');
    subscribeResponse(QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token));
    m_portalWanted = on;
    setPortalPending(true);

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), token);
    options.insert(QStringLiteral("reason"),
                   tr("Start Reolink Client in the tray when you log in, to keep watching your cameras."));
    options.insert(QStringLiteral("autostart"), on);
    options.insert(QStringLiteral("commandline"), autostart::flatpakCommandLine());
    options.insert(QStringLiteral("dbus-activatable"), false);

    QDBusMessage msg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"), QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.Background"), QStringLiteral("RequestBackground"));
    msg << QString() << options;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(msg), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QDBusObjectPath> reply = *w;
        if (reply.isError()) {
            qCWarning(lcUi) << "start on login: Background portal unavailable:"
                            << reply.error().message();
            finishPortalRequest(false);
            return;
        }
        const QString path = reply.value().path();
        if (path != m_portalRequestPath)
            subscribeResponse(path);
    });
}

void TrayIcon::onBackgroundResponse(uint response, const QVariantMap &results)
{
    // 0 = the portal answered; the results say what it actually allowed.
    // 1 = the user said no, 2 = it failed.
    if (response == 0)
        QSettings().setValue(kFlatpakAutostartKey, results.value(QStringLiteral("autostart")).toBool());
    else
        qCInfo(lcUi) << "start on login: Background portal request ended without a change:"
                     << response;
    finishPortalRequest(response == 0
                        && results.value(QStringLiteral("autostart")).toBool() == m_portalWanted);
}

void TrayIcon::finishPortalRequest(bool ok)
{
    subscribeResponse(QString());
    setPortalPending(false);
    if (!ok)
        emit startOnLoginFailed(m_portalWanted ? tr("Couldn't turn on Start on login.")
                                               : tr("Couldn't turn off Start on login."));
    syncAutostartAction();
    emit startOnLoginChanged();
}

void TrayIcon::syncAutostartAction()
{
    const bool on = startOnLogin();
    if (m_autostartAction && m_autostartAction->isChecked() != on) {
        const QSignalBlocker block(m_autostartAction);
        m_autostartAction->setChecked(on);
    }
}

} // namespace rl
