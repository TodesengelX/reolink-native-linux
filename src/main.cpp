#include "core/CredentialStore.h"
#include "core/Database.h"
#include "core/Language.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "core/SingleInstance.h"
#include "core/Updater.h"
#include "ui/SoftwarePicture.h"
#include "ui/SymbolFonts.h"
#include "ui/AppControl.h"
#include "ui/TrayIcon.h"
#include "ui/WindowExposure.h"
#include "ui/TimelineTrack.h"
#include "ui/ToastQueue.h"
#include "device/DeviceDiscovery.h"
#include "device/DeviceManager.h"
#include "device/EventManager.h"
#include "device/SavedLayouts.h"
#include "media/LivePreview.h"
#include "media/StreamPlayer.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QLibraryInfo>
#include <QLocale>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScreen>
#include <QSGRendererInterface>
#include <QSocketNotifier>
#include <QTimer>
#include <QTranslator>

#include <chrono>
#include <cerrno>
#include <csignal>
#include <atomic>
#include <thread>
#include <sys/socket.h>
#include <unistd.h>

// SIGTERM/SIGINT (logout, shutdown, `kill`) quit through the event loop like
// tray Quit does, instead of killing the process mid-stream. The handler only
// writes a byte to a socketpair; a QSocketNotifier picks it up on the GUI thread.
static int g_signalFds[2] = {-1, -1};

static void onQuitSignal(int)
{
    const char c = 1;
    [[maybe_unused]] const ssize_t n = ::write(g_signalFds[0], &c, 1);
}

// Runs on the render thread, with the window's OpenGL context current.
static void logGraphics(QQuickWindow *window)
{
    const auto api = window->rendererInterface()->graphicsApi();
    QString name;
    switch (api) {
    case QSGRendererInterface::Software: name = QStringLiteral("software (no graphics card; the processor draws the video)"); break;
    case QSGRendererInterface::OpenGL: name = QStringLiteral("OpenGL"); break;
    case QSGRendererInterface::Vulkan: name = QStringLiteral("Vulkan"); break;
    default: name = QStringLiteral("other (%1)").arg(int(api)); break;
    }
    QOpenGLContext *gl = api == QSGRendererInterface::OpenGL ? QOpenGLContext::currentContext()
                                                             : nullptr;
    if (gl) {
        auto text = [gl](GLenum what) {
            return QString::fromUtf8(
                reinterpret_cast<const char *>(gl->functions()->glGetString(what)));
        };
        name += QStringLiteral(" - %1 - %2 - %3")
                    .arg(text(GL_VENDOR), text(GL_RENDERER), text(GL_VERSION));
        if (gl->isOpenGLES() && !name.contains(QLatin1String("OpenGL ES")))
            name += QStringLiteral(" (ES)");
    }
    qCInfo(lcUi).noquote() << "graphics:" << name;
}

int main(int argc, char *argv[])
{
    // QApplication (not QGuiApplication): QSystemTrayIcon needs the widgets
    // layer for the tray icon + menu. The UI itself remains pure QML.
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("reolink-linux"));
    QCoreApplication::setApplicationName(QStringLiteral("reolink-client"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.4.5"));

    // Give the app a real identity in the taskbar/dock. setDesktopFileName
    // lets Wayland compositors match the window to the installed .desktop
    // file and pull its icon (the fix for the generic fallback glyph);
    // setWindowIcon supplies the icon directly for X11 and environments
    // without the install.
    QGuiApplication::setDesktopFileName(QStringLiteral("io.github.todesengelx.ReolinkLinux"));
    {
        QIcon icon;
        for (const int size : {16, 24, 32, 48, 64, 128, 256})
            icon.addFile(QStringLiteral(":/icons/reolink-%1.png").arg(size), QSize(size, size));
        if (!icon.isNull())
            QGuiApplication::setWindowIcon(icon);
    }

    rl::installLogging();
    rl::StreamPlayer::routeFfmpegLogs();
    rl::installSymbolFonts();

    // UI language: the one chosen in Settings → This PC → General, else the
    // system locale. The .qm files are compiled from i18n/*.ts by
    // qt_add_translations and embedded under :/i18n; without a match the
    // English source strings are shown. Qt's own strings (standard dialog
    // buttons etc.) come from the Qt installation. Both translators and the
    // default locale must be set before the QML engine is created. The
    // calendar's first weekday stays the system's either way (issue #46).
    const QLocale systemLocale = QLocale::system();
    const QString languageChoice = rl::languageChoice();
    const QLocale uiLocale = rl::uiLocale(languageChoice, systemLocale);
    if (!languageChoice.isEmpty())
        QLocale::setDefault(uiLocale);
    QTranslator appTranslator;
    if (appTranslator.load(uiLocale, QStringLiteral("reolink-client"), QStringLiteral("_"),
                           QStringLiteral(":/i18n")))
        QCoreApplication::installTranslator(&appTranslator);
    QTranslator qtTranslator;
    if (qtTranslator.load(uiLocale, QStringLiteral("qtbase"), QStringLiteral("_"),
                          QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QCoreApplication::installTranslator(&qtTranslator);

    // All Controls are custom-drawn against Theme.qml; Basic avoids
    // platform-style repaints fighting the dark palette.
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    // --smoke <png>: load the UI, wait for first frames, grab the window to a
    // file and exit — headless end-to-end verification for CI and agents.
    QCommandLineOption smokeOption(QStringLiteral("smoke"),
                                   QStringLiteral("Capture a screenshot then exit."),
                                   QStringLiteral("png-path"));
    QCommandLineOption smokeDelayOption(QStringLiteral("smoke-delay"),
                                        QStringLiteral("Delay before capture (ms)."),
                                        QStringLiteral("ms"), QStringLiteral("3000"));
    // Headless recording verification: --record <source> --record-out <file>.
    QCommandLineOption recordOption(QStringLiteral("record"),
                                    QStringLiteral("Record a source then exit (no UI)."),
                                    QStringLiteral("source-url"));
    QCommandLineOption recordOutOption(QStringLiteral("record-out"),
                                       QStringLiteral("Output MP4 path for --record."),
                                       QStringLiteral("path"));
    QCommandLineOption recordSecsOption(QStringLiteral("record-secs"),
                                        QStringLiteral("Seconds to record."),
                                        QStringLiteral("s"), QStringLiteral("4"));
    QCommandLineOption discoverOption(QStringLiteral("discover"),
                                      QStringLiteral("Scan the LAN, and any subnets given, for "
                                                     "Reolink devices then exit."));
    // Autostart entries launch with the window hidden — monitoring only.
    QCommandLineOption hiddenOption(QStringLiteral("start-hidden"),
                                    QStringLiteral("Start minimized to the system tray."));
    // Internal, for "Restart now": wait for the old process to exit before
    // the single-instance check, which it would otherwise hand this launch to.
    QCommandLineOption waitPidOption(QStringLiteral("wait-for-pid"),
                                     QStringLiteral("Wait for this process to exit first."),
                                     QStringLiteral("pid"));
    waitPidOption.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(smokeOption);
    parser.addOption(smokeDelayOption);
    parser.addOption(recordOption);
    parser.addOption(recordOutOption);
    parser.addOption(recordSecsOption);
    parser.addOption(discoverOption);
    parser.addOption(hiddenOption);
    parser.addOption(waitPidOption);
    parser.addPositionalArgument(QStringLiteral("subnets"),
                                 QStringLiteral("With --discover: other subnets to scan, "
                                                "e.g. 192.168.20 or 192.168.20.0/24. Used "
                                                "once; Settings has a list that is kept."),
                                 QStringLiteral("[subnets...]"));
    parser.process(app);

    if (parser.isSet(discoverOption)) {
        QStringList invalid;
        const QStringList subnets = rl::DeviceDiscovery::parseSubnets(
            parser.positionalArguments().join(u' '), &invalid);
        if (!invalid.isEmpty()) {
            qCCritical(lcUi).noquote() << "Not a private /24 subnet such as 192.168.20:"
                                       << invalid.join(QStringLiteral(", "));
            return 1;
        }
        auto *disc = new rl::DeviceDiscovery(&app);
        QObject::connect(disc, &rl::DeviceDiscovery::deviceFound, &app,
                         [](const QString &ip, const QString &info) {
                             qCInfo(lcUi) << "DISCOVERED Reolink device:" << ip << info;
                         });
        QObject::connect(disc, &rl::DeviceDiscovery::scanFinished, &app,
                         [] { qCInfo(lcUi) << "discovery finished"; QCoreApplication::exit(0); });
        // A subnet with nothing on it takes about 2 s; allow 5 s for each.
        const int count = disc->scan(subnets);
        QTimer::singleShot(std::chrono::seconds(25 + 5 * qMax(count, 1)), &app,
                           [] { QCoreApplication::exit(1); });
        return app.exec();
    }

    if (parser.isSet(recordOption)) {
        auto *player = new rl::StreamPlayer(&app);
        const QString out = parser.value(recordOutOption);
        const int secs = parser.value(recordSecsOption).toInt();
        QObject::connect(player, &rl::StreamPlayer::stateChanged, &app, [player, out] {
            if (player->state() == rl::StreamPlayer::State::Streaming && !player->recording())
                player->startRecording(out);
        });
        QObject::connect(player, &rl::StreamPlayer::recordingSaved, &app, [](const QString &p) {
            qCInfo(lcUi) << "Recording saved:" << p;
            QCoreApplication::exit(0);
        });
        QObject::connect(player, &rl::StreamPlayer::recordingFailed, &app, [](const QString &e) {
            qCCritical(lcUi) << "Recording failed:" << e;
            QCoreApplication::exit(1);
        });
        player->setSource(parser.value(recordOption));
        player->start();
        QTimer::singleShot(secs * 1000, player, [player] { player->stopRecording(); });
        QTimer::singleShot((secs + 15) * 1000, &app, [] {
            qCCritical(lcUi) << "Recording timed out";
            QCoreApplication::exit(2);
        });
        return app.exec();
    }

    // One client per session. Closing the window leaves the app monitoring in
    // the tray, so relaunching from the launcher is routine — without this
    // each relaunch built a second app (own tray icon, NVR login, decoder
    // set) and they accumulated. Later launches raise the running window and
    // exit. Skipped for --smoke so headless capture stays independent of any
    // running client; RL_ALLOW_MULTI is the escape hatch for deliberately
    // running two.
    rl::SingleInstance instance;
    const bool guardInstance = !parser.isSet(smokeOption)
                               && !qEnvironmentVariableIsSet("RL_ALLOW_MULTI");
    if (parser.isSet(waitPidOption)) {
        const pid_t old = static_cast<pid_t>(parser.value(waitPidOption).toLongLong());
        // Bounded: the old process's own quit watchdog ends it within ~3 s.
        for (int i = 0; i < 100 && old > 0 && (::kill(old, 0) == 0 || errno == EPERM); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (guardInstance && !instance.acquire(parser.isSet(hiddenOption))) {
        qCInfo(lcUi) << "another instance is already running; handed this launch to it";
        return 0;
    }
    // Only the primary keeps a log file; see startLogFile.
    if (guardInstance)
        rl::startLogFile(rl::Paths::logFile());

    rl::Database database(rl::Paths::databaseFile());
    if (!database.open()) {
        qCCritical(lcCore) << "Cannot open database:" << database.lastError();
        return 1;
    }
    rl::CredentialStore credentials;
    rl::DeviceManager devices(&database, &credentials);
    rl::EventManager events(&database, &devices);
    rl::SavedLayouts savedLayouts(&database);
    rl::DeviceDiscovery discovery;
    rl::Updater updater;
    rl::TrayIcon tray;
    rl::ToastQueue toasts;
    rl::AppControl appControl;

    qmlRegisterType<rl::StreamPlayer>("ReolinkApp.Core", 1, 0, "StreamPlayer");
    qmlRegisterType<rl::LivePreview>("ReolinkApp.Core", 1, 0, "LivePreview");
    qmlRegisterType<rl::WindowExposure>("ReolinkApp.Core", 1, 0, "WindowExposure");
    qmlRegisterType<rl::TimelineTrack>("ReolinkApp.Core", 1, 0, "TimelineTrack");
    qmlRegisterType<rl::SoftwarePicture>("ReolinkApp.Core", 1, 0, "SoftwarePicture");
    qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Devices", &devices);
    qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Events", &events);
    qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Discovery", &discovery);
    qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "SavedLayouts", &savedLayouts);
    qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Updater", &updater);
    qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Tray", &tray);
    // The main window's toast queue, shared so a page can claim a failure
    // it shows itself (no catch-all toast on top).
    qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Toasts", &toasts);
    qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "App", &appControl);
    qmlRegisterSingletonInstance("ReolinkApp.Core", 1, 0, "Logs", rl::LogStore::instance());

    QQmlApplicationEngine engine;
    // The calendar's week starts as the system's does, whatever the language.
    engine.rootContext()->setContextProperty(
        QStringLiteral("systemFirstDayOfWeek"), static_cast<int>(systemLocale.firstDayOfWeek()));
    // Lets tests/screenshots open a specific page (0=Live,1=Playback,2=Events,3=Settings,4=Saved layouts).
    engine.rootContext()->setContextProperty(
        QStringLiteral("initialPage"), qEnvironmentVariableIntValue("RL_INITIAL_PAGE"));
    // ...and switch tabs on a schedule: "3@4000,0@9000" = Settings at 4 s,
    // Live View at 9 s (for timing tab switches headless).
    engine.rootContext()->setContextProperty(
        QStringLiteral("tabScript"), qEnvironmentVariable("RL_TAB_SCRIPT"));
    // ...and a specific Settings section (image, network, storage, app, ...).
    engine.rootContext()->setContextProperty(
        QStringLiteral("initialSettingsSection"), qEnvironmentVariable("RL_SETTINGS_SECTION"));
    // ...on a given camera row (the Settings camera picker's index).
    engine.rootContext()->setContextProperty(
        QStringLiteral("initialSettingsRow"), qEnvironmentVariableIntValue("RL_SETTINGS_ROW"));
    // ...and Playback on a given camera row (the Playback camera picker's index).
    engine.rootContext()->setContextProperty(
        QStringLiteral("initialPlaybackRow"), qEnvironmentVariableIntValue("RL_PLAYBACK_ROW"));
    engine.rootContext()->setContextProperty(
        QStringLiteral("mockRecordings"), qEnvironmentVariableIsSet("RL_MOCK_RECORDINGS"));
    // ...and Playback's list mode (the cover grid) open.
    engine.rootContext()->setContextProperty(
        QStringLiteral("playbackListMode"), qEnvironmentVariableIsSet("RL_PLAYBACK_LIST"));
    // ...and the Events list scrolled to its end once loaded (paging check).
    engine.rootContext()->setContextProperty(
        QStringLiteral("eventsScrollEnd"), qEnvironmentVariableIsSet("RL_EVENTS_SCROLL_END"));
    // ...and the multi-day timeline's neighbour day (-1 / 1) loaded at start.
    engine.rootContext()->setContextProperty(
        QStringLiteral("playbackAdjacentDay"), qEnvironmentVariableIntValue("RL_PLAYBACK_ADJACENT"));
    engine.rootContext()->setContextProperty(
        QStringLiteral("mockDoorbell"), qEnvironmentVariableIsSet("RL_MOCK_DOORBELL"));
    engine.rootContext()->setContextProperty(
        QStringLiteral("playbackAutoplay"), qEnvironmentVariableIsSet("RL_PLAYBACK_AUTOPLAY"));
    engine.rootContext()->setContextProperty(
        QStringLiteral("playbackGrid"), qEnvironmentVariableIsSet("RL_PLAYBACK_GRID"));
    // The window's saved size and maximized state. A --smoke capture keeps
    // the default size (and saves nothing) so screenshots don't depend on
    // the copied profile; RL_RESTORE_GEOMETRY=1 restores it anyway, to test.
    engine.rootContext()->setContextProperty(
        QStringLiteral("restoreWindowState"),
        !parser.isSet(smokeOption) || qEnvironmentVariableIntValue("RL_RESTORE_GEOMETRY") == 1);
    // Started hidden at login before the panel is up: stay hidden while
    // waiting a little for the tray, then show the window if none came.
    const bool wantHidden = parser.isSet(hiddenOption) && !parser.isSet(smokeOption);
    if (wantHidden && !tray.available())
        tray.waitForTray(10000);
    engine.rootContext()->setContextProperty(
        QStringLiteral("openDeviceDrawer"), qEnvironmentVariableIsSet("RL_OPEN_DRAWER"));
    engine.rootContext()->setContextProperty(QStringLiteral("startHidden"),
                                             wantHidden && (tray.available() || tray.waitingForTray()));
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    savedLayouts.startAutomatic();
    engine.loadFromModule("ReolinkApp", "Main");
    // Those without a display of their own open where the app is. Wayland tells
    // which one that is only after the window has appeared.
    if (!engine.rootObjects().isEmpty())
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first())) {
            const auto known = [window, &savedLayouts] {
                if (const QScreen *screen = window->screen())
                    savedLayouts.setAppDisplay(screen->name());
            };
            // It changes when a display is connected after the app started
            // without one. Queued, so that the list of displays is updated first.
            const auto follow = [window, known] {
                known();
                QObject::connect(window, &QWindow::screenChanged, window, known,
                                 Qt::QueuedConnection);
            };
            if (window->isVisible())
                QTimer::singleShot(500, window, follow);
            else
                follow(); // started in the tray
        }

    // Tray -> window plumbing (QML handles close-to-tray via the Tray singleton).
    // Quit must be final: a worker blocked on an NVR socket can stall
    // teardown (the destructors join them), leaving a process with no tray
    // icon and no window. An independent watchdog makes every quit exit:
    // the tray's Quit, a signal, and closing the last window when there is no
    // tray (issue #59). SQLite writes are synchronous. Queued device writes
    // and keyring saves run during teardown; if the watchdog has to cut them
    // off it logs how many were left.
    static std::atomic_bool watchdogArmed{false};
    auto armQuitWatchdog = [] {
        if (watchdogArmed.exchange(true))
            return;
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::seconds(3));
            // Reached only when graceful teardown stalled — worth knowing.
            qCWarning(lcUi) << "shutdown stalled; forcing exit with"
                            << rl::HostWriteQueue::outstanding() << "device writes and"
                            << rl::DeviceManager::pendingKeyringWrites()
                            << "keyring saves or removals not done";
            ::_exit(0);
        }).detach();
    };
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, armQuitWatchdog);
    auto quitApp = [&app, armQuitWatchdog] {
        qCInfo(lcUi) << "quitting";
        armQuitWatchdog(); // now, in case the event loop never gets to aboutToQuit
        app.quit();
    };
    QObject::connect(&tray, &rl::TrayIcon::quitRequested, &app, quitApp);
    // "Restart now" (a new language or decoder setting): start a fresh copy that waits for this
    // one to exit, then quit. An AppImage is restarted through $APPIMAGE, since
    // its mounted image goes away with this process; a Flatpak's copy starts
    // inside the same sandbox.
    QObject::connect(&appControl, &rl::AppControl::restartRequested, &app, [quitApp] {
        const QString appImage = qEnvironmentVariable("APPIMAGE");
        const QString program = appImage.isEmpty() ? QCoreApplication::applicationFilePath() : appImage;
        const QStringList args{QStringLiteral("--wait-for-pid"),
                               QString::number(QCoreApplication::applicationPid())};
        qCInfo(lcUi) << "restarting to apply a settings change";
        if (QProcess::startDetached(program, args))
            quitApp();
        else
            qCWarning(lcUi) << "couldn't restart" << program;
    });
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, g_signalFds) == 0) {
        auto *notifier = new QSocketNotifier(g_signalFds[1], QSocketNotifier::Read, &app);
        QObject::connect(notifier, &QSocketNotifier::activated, &app, [notifier, quitApp] {
            char c;
            [[maybe_unused]] const ssize_t n = ::read(g_signalFds[1], &c, 1);
            notifier->setEnabled(false); // a second signal changes nothing
            qCInfo(lcUi) << "quit signal received; shutting down";
            quitApp();
        });
        struct sigaction sa {};
        sa.sa_handler = onQuitSignal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;
        ::sigaction(SIGTERM, &sa, nullptr);
        ::sigaction(SIGINT, &sa, nullptr);
    }
    auto raiseWindow = [&engine] {
        const QList<QObject *> roots = engine.rootObjects();
        if (roots.isEmpty())
            return;
        if (auto *w = qobject_cast<QQuickWindow *>(roots.first())) {
            w->show();
            w->raise();
            w->requestActivate();
        }
    };
    QObject::connect(&tray, &rl::TrayIcon::openRequested, &app, raiseWindow);
    QObject::connect(&tray, &rl::TrayIcon::trayWaitTimedOut, &app, raiseWindow);
    // A second launch (launcher click, notification) reaches us here instead of
    // starting its own app; it forwarded its activation token so this raise is
    // allowed rather than suppressed as focus stealing.
    QObject::connect(&instance, &rl::SingleInstance::activationRequested, &app, raiseWindow);
    QObject::connect(&events, &rl::EventManager::unreadChanged, &tray,
                     [&tray, &events] { tray.setUnread(events.unread()); });
    // Event pop-ups on/off: one setting (EventManager), toggled from the tray
    // menu or the Events page, each mirroring the other.
    tray.setPopupsChecked(events.popupsEnabled());
    QObject::connect(&tray, &rl::TrayIcon::popupsToggled, &events,
                     &rl::EventManager::setPopupsEnabled);
    QObject::connect(&events, &rl::EventManager::popupsEnabledChanged, &tray,
                     [&tray, &events] { tray.setPopupsChecked(events.popupsEnabled()); });
    // Closing the window keeps the app in the tray only when the tray's "Keep
    // running when closed" is on; otherwise it quits. This used to follow the
    // tray alone, so with the setting off the window closed and the process
    // stayed (issue #62). Main.qml hides instead of closing in the first
    // case.
    auto syncQuitOnClose = [&app, &tray] {
        app.setQuitOnLastWindowClosed(!tray.available() || !tray.closeToTray());
    };
    syncQuitOnClose();
    QObject::connect(&tray, &rl::TrayIcon::availableChanged, &app, syncQuitOnClose);
    QObject::connect(&tray, &rl::TrayIcon::closeToTrayChanged, &app, [&tray, syncQuitOnClose] {
        qCInfo(lcUi) << "keep running when closed:" << tray.closeToTray();
        syncQuitOnClose();
    });
    // The setup behind most "it won't quit" / "it quit" reports (#59, #62).
    qCInfo(lcUi).noquote() << "Reolink Client" << QCoreApplication::applicationVersion()
                           << "- Qt" << qVersion() << "-" << QGuiApplication::platformName()
                           << "- language" << uiLocale.name()
                           << "- tray" << (tray.available() ? "available" : "not available")
                           << "- keep running when closed:" << tray.closeToTray();

    // What draws the window, for "black picture" reports (#70). Known once the
    // window is first shown, and only on the render thread.
    if (!engine.rootObjects().isEmpty())
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()))
            QObject::connect(window, &QQuickWindow::sceneGraphInitialized, window,
                             [window] { logGraphics(window); }, Qt::DirectConnection);

    // Check GitHub for a newer release shortly after the UI is up (skipped in
    // the headless screenshot mode). Silent unless an update is found.
    if (!parser.isSet(smokeOption))
        QTimer::singleShot(3000, &updater, &rl::Updater::check);

    // TEST HOOK (local): RL_TEST_NOTIFY=1 fires a synthetic detection through
    // the full pipeline (event inbox -> desktop notification -> click-to-raise)
    // so the notification flow can be exercised without waiting for real motion.
    if (qEnvironmentVariableIsSet("RL_TEST_NOTIFY")) {
        QTimer::singleShot(6000, &devices, [&devices] {
            if (devices.rowCount() == 0)
                return;
            const QVariantMap c = devices.cameraInfo(0);
            QMetaObject::invokeMethod(&devices, "detectionEvent", Qt::DirectConnection,
                                      Q_ARG(qint64, c.value(QStringLiteral("hostId")).toLongLong()),
                                      Q_ARG(int, c.value(QStringLiteral("channel")).toInt()),
                                      Q_ARG(QString, QStringLiteral("person")),
                                      Q_ARG(QString, c.value(QStringLiteral("name")).toString()));
        });
    }

    if (parser.isSet(smokeOption)) {
        const QString outPath = parser.value(smokeOption);
        const int delayMs = parser.value(smokeDelayOption).toInt();
        // RL_SMOKE_HEIGHT=<px>: a taller window, to capture cards below the fold.
        if (const int h = qEnvironmentVariableIntValue("RL_SMOKE_HEIGHT"); h > 0)
            if (!engine.rootObjects().isEmpty())
                if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()))
                    window->resize(window->width(), h);
        // RL_SMOKE_WIDTH=<px>: a narrower or wider window, for layout checks.
        if (const int w = qEnvironmentVariableIntValue("RL_SMOKE_WIDTH"); w > 0)
            if (!engine.rootObjects().isEmpty())
                if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()))
                    window->resize(w, window->height());
        QTimer::singleShot(delayMs, &app, [&engine, outPath] {
            const QList<QObject *> roots = engine.rootObjects();
            int exitCode = 1;
            if (!roots.isEmpty()) {
                if (auto *window = qobject_cast<QQuickWindow *>(roots.first())) {
                    const QImage shot = window->grabWindow();
                    if (!shot.isNull() && shot.save(outPath)) {
                        qCInfo(lcUi) << "Smoke screenshot saved to" << outPath;
                        exitCode = 0;
                    }
                }
            }
            QCoreApplication::exit(exitCode);
        });
    }

    const int rc = app.exec();
    // Tear the UI down while the app still exists so every StreamPlayer stops
    // its session, then give the detached workers a moment to close cleanly
    // (RTSP TEARDOWN) rather than vanishing with the process. Bounded well
    // inside the quit watchdog.
    qDeleteAll(engine.rootObjects());
    if (!rl::StreamPlayer::waitForWorkers(1500))
        qCInfo(lcUi) << "exiting with stream workers still closing";
    return rc;
}
