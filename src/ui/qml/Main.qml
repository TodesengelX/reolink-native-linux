import QtQuick
import QtCore
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

ApplicationWindow {
    id: window
    width: Theme.windowDefaultWidth
    height: Theme.windowDefaultHeight
    minimumWidth: Theme.windowMinWidth
    minimumHeight: Theme.windowMinHeight
    visible: typeof startHidden === "undefined" || !startHidden
    title: qsTr("Reolink Client")
    color: Theme.window

    // Theme colours for any stock control that isn't one of ours, so it is
    // never drawn in the Basic style's light palette.
    palette {
        window: Theme.surface; windowText: Theme.text
        base: Theme.surfaceAlt; alternateBase: Theme.surface; text: Theme.text
        button: Theme.surfaceAlt; buttonText: Theme.text
        light: Theme.navActive; midlight: Theme.border; mid: Theme.border
        dark: Theme.accentDim; shadow: Theme.paneBackground
        highlight: Theme.accent; highlightedText: Theme.text; brightText: Theme.text
        placeholderText: Theme.textMuted; toolTipBase: Theme.surfaceAlt; toolTipText: Theme.text
        link: Theme.accent
        disabled.text: Theme.textMuted; disabled.windowText: Theme.textMuted
        disabled.buttonText: Theme.textMuted
    }

    // Video fullscreen (grid fills the screen). F11 or the ⛶ buttons toggle;
    // Esc always exits. The pre-fullscreen visibility is saved and restored
    // so leaving fullscreen doesn't clobber a maximized window.
    property bool videoFullscreen: false
    property int _preFsVisibility: Window.AutomaticVisibility

    onVisibleChanged: {
        Logs.uiDebug(["window", visible ? "shown" : "hidden"].join(" "));
        // Started hidden in the tray: maximize when it is first opened.
        if (visible && _maximizeWhenShown) {
            _maximizeWhenShown = false;
            window.showMaximized();
        }
        if (visible && _keepWindowState && !_windowStateReady)
            windowStateSettle.start();
    }

    // The window's size and maximized state, kept between runs. Size only:
    // Wayland doesn't let an app place its window. Video fullscreen is never
    // saved as the window's state.
    Settings {
        id: windowStore
        category: "window"
        property int width: 0
        property int height: 0
        property bool maximized: false
    }
    property bool _maximizeWhenShown: false
    // Nothing is saved until the window has been up a moment: while it is
    // first mapped the compositor reports a plain window before the
    // maximize lands, which would otherwise clear the saved flag.
    property bool _windowStateReady: false
    Timer {
        id: windowStateSettle
        interval: 1500
        onTriggered: window._windowStateReady = true
    }
    readonly property bool _keepWindowState: typeof restoreWindowState === "undefined" || restoreWindowState
    function restoreWindowGeometry() {
        // A saved size larger than the screen the window opens on (another
        // monitor, a lower resolution) is shrunk to fit inside it, with a
        // margin; never below the minimum.
        const avail = App.screenAvailableSize(window);
        const availW = avail.width > 0 ? avail.width - Theme.windowScreenMargin : 1e6;
        const availH = avail.height > 0 ? avail.height - Theme.windowScreenMargin : 1e6;
        const w = windowStore.width > 0 ? windowStore.width : Theme.windowDefaultWidth;
        const h = windowStore.height > 0 ? windowStore.height : Theme.windowDefaultHeight;
        window.width = Math.max(Theme.windowMinWidth, Math.min(w, availW));
        window.height = Math.max(Theme.windowMinHeight, Math.min(h, availH));
        Logs.uiDebug("window size " + window.width + "x" + window.height
                     + (windowStore.maximized ? ", maximized" : ""));
        if (windowStore.maximized) {
            if (window.visible)
                window.showMaximized();
            else
                _maximizeWhenShown = true;
        }
    }
    // Size changes are saved a moment after they stop, and only while the
    // window is a normal window, so a maximized or fullscreen size never
    // replaces the size it goes back to.
    Timer {
        id: saveSizeTimer
        interval: 500
        onTriggered: {
            if (window._windowStateReady && window.visibility === Window.Windowed) {
                windowStore.width = window.width;
                windowStore.height = window.height;
            }
        }
    }
    onWidthChanged: saveSizeTimer.restart()
    onHeightChanged: saveSizeTimer.restart()

    onVideoFullscreenChanged: {
        Logs.uiDebug(["video fullscreen", videoFullscreen ? "on" : "off"].join(" "));
        if (videoFullscreen) {
            if (visibility !== Window.FullScreen)
                _preFsVisibility = visibility;
            visibility = Window.FullScreen;
        } else {
            visibility = _preFsVisibility === Window.FullScreen
                       ? Window.Windowed : _preFsVisibility;
        }
    }
    // Closing hides to the tray when enabled — monitoring and notifications
    // keep running; Quit lives in the tray menu.
    onClosing: (close) => {
        if (Tray.available && Tray.closeToTray) {
            console.info("window closed: still running in the tray");
            close.accepted = false;
            window.hide();
            Tray.noteHiddenToTray();
        } else {
            // Quit outright: another open window (the log, a pop-out) would
            // otherwise keep the app running with this one closed (#62).
            console.info("window closed: quitting");
            Tray.quit();
        }
    }

    // Keep the flag in sync if the compositor changes visibility out from under us.
    onVisibilityChanged: () => {
        if (window.visibility !== Window.FullScreen && videoFullscreen)
            videoFullscreen = false;
        if (!_windowStateReady)
            return;
        if (window.visibility === Window.Maximized)
            windowStore.maximized = true;
        else if (window.visibility === Window.Windowed)
            windowStore.maximized = false;
        // Minimized, hidden and fullscreen leave the saved state alone.
    }

    // Keyboard close and quit (issue #74): on a desktop with no title-bar
    // buttons and no tray (Sway), these were the only way out short of
    // killing the process. Ctrl+W closes this window as its close button
    // would (to the tray when "Keep running when closed" is on, else quit);
    // Ctrl+Q quits from any of the app's windows. The device list can be
    // hidden for more room for the video (issue #73); remembered between
    // runs.
    Settings {
        id: layoutStore
        category: "layout"
        property bool sidebarHidden: false
        property int sidebarWidth: Theme.sidebarWidth
    }
    // In a window too narrow for both, the device list steps aside so the
    // page keeps the width its layout needs (Playback's calendar column);
    // Ctrl+B and the nav button then open it as a drawer over the page.
    readonly property bool sidebarFits: width >= Theme.sidebarMinWidth + Theme.splitHandleWidth
                                                 + Theme.pageMinWidth
    readonly property bool sidebarShown: !videoFullscreen && !layoutStore.sidebarHidden && sidebarFits
    onSidebarFitsChanged: if (sidebarFits) deviceDrawer.close()
    function toggleSidebar() {
        if (!sidebarFits) {
            if (deviceDrawer.opened)
                deviceDrawer.close();
            else
                deviceDrawer.open();
            return;
        }
        layoutStore.sidebarHidden = !layoutStore.sidebarHidden;
        Logs.uiDebug("device list " + (layoutStore.sidebarHidden ? "hidden" : "shown"));
    }
    Shortcut {
        sequence: "Ctrl+B"
        onActivated: window.toggleSidebar()
    }
    // Keys the log, pop-out and PTZ windows have too: theirs when one of
    // those is in front.
    readonly property bool hasKeyboard: App.focusWindow === window
    Shortcut {
        sequences: [StandardKey.Close]
        enabled: window.hasKeyboard
        onActivated: window.close()
    }
    Shortcut {
        sequences: [StandardKey.Quit]
        context: Qt.ApplicationShortcut
        onActivated: {
            console.info("quit from the keyboard");
            Tray.quit();
        }
    }
    Shortcut {
        sequence: "F11"
        onActivated: window.videoFullscreen = !window.videoFullscreen
    }
    // Escape leaves fullscreen first; on Live View it then brings a camera
    // shown alone back to the grid.
    Shortcut {
        sequence: "Escape"
        enabled: window.hasKeyboard
        onActivated: {
            if (window.videoFullscreen)
                window.videoFullscreen = false;
            else if (nav.currentIndex === 0)
                liveViewPage.restoreGrid();
        }
    }
    // Ctrl+1..5 switch pages, F1 or Ctrl+/ lists the keys.
    Shortcut { sequence: "Ctrl+1"; onActivated: nav.currentIndex = 0 }
    Shortcut { sequence: "Ctrl+2"; onActivated: nav.currentIndex = 1 }
    Shortcut { sequence: "Ctrl+3"; onActivated: nav.currentIndex = 2 }
    Shortcut { sequence: "Ctrl+4"; onActivated: nav.currentIndex = 3 }
    Shortcut { sequence: "Ctrl+5"; onActivated: nav.currentIndex = 4 }
    Shortcut {
        sequences: ["F1", "Ctrl+/"]
        onActivated: shortcutsDialog.open()
    }
    ShortcutsDialog { id: shortcutsDialog }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        NavBar {
            id: nav
            Layout.fillWidth: true
            visible: !window.videoFullscreen
            onFullscreenRequested: window.videoFullscreen = true
            sidebarShown: window.sidebarShown || deviceDrawer.visible
            onSidebarToggleRequested: window.toggleSidebar()
            onCurrentIndexChanged: {
                Logs.uiDebug(["page:",
                    ["Live", "Playback", "Events", "Settings", "Saved layouts"][currentIndex] || currentIndex].join(" "));
                if (currentIndex === 3)
                    settingsLoader.opened = true;
            }
        }

        Rectangle { // divider
            Layout.fillWidth: true
            height: 1
            color: Theme.border
            visible: !window.videoFullscreen
        }

        // Update banner — checked against GitHub Releases on startup. Shows a
        // one-click "Update now" when running as an AppImage, else a download link.
        Rectangle {
            id: updateBanner
            property bool dismissed: false
            Layout.fillWidth: true
            visible: !window.videoFullscreen && !dismissed
                     && (Updater.available || Updater.downloading || Updater.failed)
            implicitHeight: 40
            color: Updater.failed ? Theme.danger : Theme.accentDim

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.spacing * 2
                anchors.rightMargin: Theme.spacing
                spacing: Theme.spacing

                Text { text: "\u2b06"; color: Theme.text; font.pixelSize: 14 }
                Text {
                    Layout.fillWidth: true
                    color: Theme.text; font.pixelSize: Theme.fontSmall; elide: Text.ElideRight
                    text: Updater.downloading
                            ? qsTr("Downloading update\u2026 %1%").arg(Updater.progress)
                        : Updater.failed
                            ? qsTr("Update failed: %1").arg(Updater.error)
                        : qsTr("Version %1 is available \u2014 you have %2")
                            .arg(Updater.latestVersion).arg(Updater.currentVersion)
                }

                component BannerBtn: Rectangle {
                    property string label: ""
                    signal clicked()
                    implicitWidth: bl.implicitWidth + 22; implicitHeight: 26; radius: Theme.radius
                    color: bh.hovered ? Qt.rgba(1, 1, 1, 0.18) : Qt.rgba(1, 1, 1, 0.08)
                    Text { id: bl; anchors.centerIn: parent; text: parent.label; color: Theme.text; font.pixelSize: Theme.fontSmall }
                    HoverHandler { id: bh }
                    TapHandler { onTapped: parent.clicked() }
                }

                BannerBtn {
                    visible: !Updater.downloading
                    label: Updater.failed ? qsTr("Retry") : qsTr("What's new")
                    onClicked: Updater.failed ? Updater.applyUpdate() : Updater.openReleasePage()
                }
                BannerBtn {
                    visible: Updater.available && !Updater.downloading && !Updater.failed
                    label: Updater.canSelfUpdate ? qsTr("Update now") : qsTr("Download")
                    onClicked: Updater.applyUpdate()
                }
                Rectangle {
                    visible: !Updater.downloading
                    implicitWidth: 24; implicitHeight: 24; radius: 12
                    color: xh.hovered ? Qt.rgba(1, 1, 1, 0.18) : "transparent"
                    Text { anchors.centerIn: parent; text: "\u2715"; color: Theme.text; font.pixelSize: 12 }
                    HoverHandler { id: xh }
                    TapHandler { onTapped: updateBanner.dismissed = true }
                }
            }
        }

        // The device list and the pages, with a handle between them to
        // drag the list wider for long camera names; the width is kept.
        SplitView {
            id: split
            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Horizontal

            handle: Item {
                implicitWidth: Theme.splitHandleWidth
                Rectangle { // the divider line, lit across the handle while in use
                    anchors.horizontalCenter: parent.horizontalCenter
                    height: parent.height
                    width: parent.SplitHandle.hovered || parent.SplitHandle.pressed ? parent.width : 1
                    color: parent.SplitHandle.pressed ? Theme.accent
                         : parent.SplitHandle.hovered ? Theme.accentDim : Theme.border
                }
                HoverHandler { cursorShape: Qt.SplitHCursor }
            }
            // Save once a drag ends, not on every step of it.
            onResizingChanged: {
                if (!resizing && sideBar.visible) {
                    layoutStore.sidebarWidth = Math.round(sideBar.width);
                    Logs.uiDebug("device list width " + layoutStore.sidebarWidth);
                }
            }

            SideBar {
                id: sideBar
                // Set once from the saved width: SplitView writes this itself
                // while the handle is dragged, which would break a binding.
                Component.onCompleted: SplitView.preferredWidth =
                    Math.max(Theme.sidebarMinWidth, Math.min(Theme.sidebarMaxWidth, layoutStore.sidebarWidth))
                SplitView.minimumWidth: Theme.sidebarMinWidth
                SplitView.maximumWidth: Math.max(Theme.sidebarMinWidth,
                    Math.min(Theme.sidebarMaxWidth, window.width * Theme.sidebarMaxShare,
                             window.width - Theme.pageMinWidth - Theme.splitHandleWidth))
                visible: window.sidebarShown
                onAddRequested: addDeviceDialog.open()
                // Clicking a camera jumps to Live View with it full-size.
                onDeviceClicked: (row) => {
                    nav.currentIndex = 0;
                    liveViewPage.showCamera(row);
                }
                onOpenSettings: (row) => window.openSettings(row)
                onCameraProperties: (row) => window.showCameraProperties(row)
                onToastRequested: (message) => toast.show(message, false)
                onNvrProperties: (host) => window.showNvrProperties(host)
            }

            StackLayout {
                SplitView.fillWidth: true
                SplitView.minimumWidth: window.sidebarShown ? Theme.pageMinWidth : 0
                currentIndex: nav.currentIndex

                // Pages stream only while the window is actually shown:
                // closed to the tray, the app keeps monitoring (events,
                // notifications) but stops pulling and decoding video nobody
                // can see, and frees the cameras' stream sessions. Reopening
                // resumes Live View.
                LiveViewPage {
                    id: liveViewPage
                    active: nav.currentIndex === 0 && window.visible
                    // Events, Settings and Saved layouts leave the NVR's stream sessions alone,
                    // so Live View stays connected behind them and comes back at
                    // once; Playback needs those sessions, so it still releases.
                    keepStreams: window.visible && nav.currentIndex >= 2
                    // Minimized (or on another desktop): streams stay up, but
                    // frames are no longer drawn. `visible` can't tell: it
                    // stays true when minimized.
                    windowExposed: mainExposure.exposed
                    fullscreen: window.videoFullscreen
                    onFullscreenToggled: window.videoFullscreen = !window.videoFullscreen
                    onPopOut: (row, lbl) => window.openPopout(row, lbl)
                    onOpenSettings: (row) => window.openSettings(row)
                    onToastRequested: (message) => toast.show(message, false)
                }
                PlaybackPage {
                    id: playbackPage
                    active: nav.currentIndex === 1 && window.visible
                    onOpenAutoTrackSettings: (row) => { nav.currentIndex = 0; liveViewPage.showTracking(row); }
                    onToastRequested: (message) => toast.show(message, false)
                }
                EventsPage {
                    active: nav.currentIndex === 2 && window.visible
                    onJumpToPlayback: (hostId, channel, timestamp) => {
                        nav.currentIndex = 1;
                        playbackPage.openAt(hostId, channel, timestamp);
                    }
                }
                // Device Settings is built the first time it's opened, then
                // kept: building it at start-up cost a third of a second and
                // sent the first camera's reads before anyone asked for them.
                Loader {
                    id: settingsLoader
                    property bool opened: false
                    active: opened
                    Component.onCompleted: opened = nav.currentIndex === 3
                    sourceComponent: Component {
                        DeviceSettingsPage {
                            onOpenLive: (row) => { nav.currentIndex = 0; liveViewPage.showCamera(row); }
                            onOpenLivePtz: (row, tab) => { nav.currentIndex = 0; liveViewPage.showPtz(row, tab); }
                            onToastRequested: (message) => toast.show(message, false)
                        }
                    }
                }
                SavedLayoutsPage {}
            }
        }
    }

    AddDeviceDialog {
        id: addDeviceDialog
        anchors.centerIn: parent
    }
    // a hub just added, empty, with another hub to take devices from, is
    // offered Device Migration (import) first.
    DataMigrateDialog { id: importMigrateDialog }
    Connections {
        target: Devices
        function onHostAdded(row) { Devices.dataMigrate(row, "canImport"); }
        function onDataMigrateDone(row, action, r) {
            if (action === "canImport" && r.ok === true && !importMigrateDialog.visible)
                importMigrateDialog.openFor(row, Devices.hostInfo(Devices.cameraInfo(row).hostId).name, "import");
        }
    }

    // Start on login couldn't be changed (file not writable, the Flatpak
    // portal refused or failed).
    Connections {
        target: Tray
        function onStartOnLoginFailed(message) { toast.show(message, true); }
    }

    // PTZ panorama results, wherever the PTZ panel is.
    Connections {
        target: Devices
        function onPanoramaSessionEvent(row, lens, type, data) {
            if (type === "completed")
                toast.show(qsTr("Panorama generated"), false);
            else if (type === "failed" || (type === "stopped" && data.cleared === true))
                toast.show(qsTr("Generation failed"), true);
        }
        function onPanoramaStitchControlDone(row, lens, action, ok, status, error) {
            if (!ok)
                toast.show(qsTr("Operation failed."), true);
        }
    }

    // Doorbell visitor-press surface (raised on a "visitor" detection).
    DoorbellOverlay {
        id: doorbell
        anchors.centerIn: parent
        z: 100
        onAnswered: {
            // Answering opens the doorbell's live view; talk wires in with M12.
            active = false;
            nav.currentIndex = 0;
        }
    }
    // Desktop-notification click: bring the window up and play the event back.
    Connections {
        target: Events
        function onEventActivated(hostId, channel, timestamp) {
            window.show();
            window.raise();
            window.requestActivate();
            nav.currentIndex = 1;
            playbackPage.openAt(hostId, channel, timestamp);
        }
    }

    Connections {
        target: Devices
        function onDetectionEvent(hostId, channel, type, camera) {
            if (type === "visitor") {
                doorbell.deviceRow = Devices.rowOfHost(hostId);
                doorbell.camera = camera;
                doorbell.active = true;
            }
        }
    }
    // Test hook (RL_TAB_SCRIPT): switch tabs on a schedule, "tab@ms,…".
    Timer {
        id: tabScriptTimer
        property var steps: []
        property double t0: 0
        interval: 50
        repeat: true
        running: false
        onTriggered: {
            var now = Date.now() - t0;
            while (steps.length > 0 && steps[0].at <= now) {
                var st = steps.shift();
                console.info("tab script: tab", st.tab, "at", Math.round(now), "ms");
                nav.currentIndex = st.tab;
            }
            if (steps.length === 0)
                stop();
        }
    }

    Component.onCompleted: {
        layoutWindows.sync(); // those already on when the app starts
        if (typeof openDeviceDrawer !== "undefined" && openDeviceDrawer)
            drawerTestTimer.start();
        if (_keepWindowState) {
            restoreWindowGeometry();
            if (window.visible)
                windowStateSettle.start();
        }
        if (typeof tabScript !== "undefined" && tabScript.length > 0) {
            tabScriptTimer.steps = tabScript.split(",").map((p) => {
                var a = p.split("@");
                return { tab: parseInt(a[0]), at: parseInt(a[1]) };
            });
            tabScriptTimer.t0 = Date.now();
            tabScriptTimer.start();
        }
        if (typeof mockDoorbell !== "undefined" && mockDoorbell) {
            doorbell.camera = "Front Door";
            doorbell.active = true;
        }
        // First run: no devices yet → open Add Device and scan the network.
        // Decide here (the DB count is stable at startup); don't re-check in
        // the timer, where an NVR mid-fan-out briefly reports 0 as its
        // placeholder row is swapped for channel rows.
        if (Devices.count === 0)
            firstRunTimer.start();
    }
    // Test hook (RL_OPEN_DRAWER): open the device drawer once the window is
    // up and sized, for screenshots of narrow windows.
    Timer {
        id: drawerTestTimer
        interval: 1500
        onTriggered: if (!window.sidebarFits) deviceDrawer.open()
    }
    // A short delay so the window is mapped before the modal + scan appear.
    Timer {
        id: firstRunTimer
        interval: 400
        onTriggered: addDeviceDialog.openAndScan()
    }

    // Device / camera "Properties" sheet, populated from the model.
    PropertiesDialog {
        id: propsDialog
        onOpenSettings: (row) => window.openSettings(row)
    }
    function showCameraProperties(row) {
        var c = Devices.cameraInfo(row);
        if (!c || c.name === undefined)
            return;
        var caps = [];
        if (c.capPtz) caps.push(qsTr("PTZ"));
        if (c.capZoom) caps.push(qsTr("Zoom"));
        if (c.capAudio) caps.push(qsTr("Audio"));
        if (c.capTalk) caps.push(qsTr("Two-way talk"));
        if (c.capSiren) caps.push(qsTr("Siren"));
        if (c.capLight)
            caps.push(c.lightType === "floodlight" ? qsTr("Floodlight")
                     : c.lightType === "spotlight" ? qsTr("Spotlight") : qsTr("Light"));
        if (c.capBattery) caps.push(qsTr("Battery"));
        propsDialog.heading = c.name;
        propsDialog.subheading = c.kind === "nvr" ? qsTr("Camera on %1").arg(c.hostName)
                                                  : qsTr("Camera");
        propsDialog.rows = [
            { label: qsTr("Status"), value: c.online ? qsTr("Online") : qsTr("Offline") },
            { label: qsTr("Channel"), value: String(c.channel) },
            { label: qsTr("Main stream"),
              value: String(c.codec).toUpperCase() + (c.mainSize ? " · " + c.mainSize : "") },
            { label: qsTr("Sub stream"), value: c.subSize || "—" },
            { label: qsTr("Features"), value: caps.length ? caps.join(", ") : "—" },
            { label: qsTr("UID"), value: c.uid || "—" }
        ];
        propsDialog.targetRow = row;
        propsDialog.isAdmin = c.isAdmin;
        propsDialog.showReboot = false;
        propsDialog.showRemove = c.kind !== "nvr"; // NVR channels are removed as a whole
        propsDialog.removeLabel = qsTr("Remove device");
        propsDialog.open();
    }
    function showNvrProperties(host) {
        if (!host || host.name === undefined)
            return;
        propsDialog.heading = host.name;
        propsDialog.subheading = host.kind === "nvr" ? qsTr("Reolink NVR") : qsTr("Camera");
        propsDialog.rows = [
            { label: qsTr("Model"), value: host.model || "—" },
            { label: qsTr("Address"),
              value: host.addr + ":" + host.port + (host.https ? qsTr(" (HTTPS)") : "") },
            { label: qsTr("Account"), value: host.username + (host.isAdmin ? qsTr(" · admin") : "") },
            { label: qsTr("Cameras"),
              value: host.onlineCount + " / " + host.channelCount + qsTr(" online") }
        ];
        propsDialog.targetRow = host.firstRow;
        propsDialog.isAdmin = host.isAdmin;
        propsDialog.showReboot = true;
        propsDialog.showRemove = true;
        propsDialog.removeLabel = host.kind === "nvr" ? qsTr("Remove NVR") : qsTr("Remove device");
        propsDialog.open();
    }

    // The device list as a drawer over the page, for windows too narrow to
    // show it beside the page. Built the first time it opens and then kept,
    // so a dialog it opened (credentials, privacy question) outlives the
    // drawer closing under it.
    Drawer {
        id: deviceDrawer
        edge: Qt.LeftEdge
        y: nav.height + 1 // below the nav bar and its divider
        height: window.height - y
        width: Math.min(Math.max(Theme.sidebarMinWidth, layoutStore.sidebarWidth),
                        Theme.sidebarMaxWidth, window.width * Theme.sidebarMaxShare)
        focus: true // Escape closes it
        Shortcut {
            sequences: [StandardKey.Close]
            enabled: deviceDrawer.opened
            onActivated: deviceDrawer.close()
        }
        interactive: !window.sidebarFits
        property bool built: false
        onAboutToShow: built = true
        background: Rectangle {
            color: Theme.rail
            Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.border }
        }
        Overlay.modal: Rectangle { color: Theme.modalDim }
        Loader {
            id: drawerSideBar
            anchors.fill: parent
            active: deviceDrawer.built
            sourceComponent: Component {
                SideBar {
                    onAddRequested: { deviceDrawer.close(); addDeviceDialog.open(); }
                    onDeviceClicked: (row) => {
                        deviceDrawer.close();
                        nav.currentIndex = 0;
                        liveViewPage.showCamera(row);
                    }
                    onOpenSettings: (row) => { deviceDrawer.close(); window.openSettings(row); }
                    onCameraProperties: (row) => { deviceDrawer.close(); window.showCameraProperties(row); }
                    onToastRequested: (message) => toast.show(message, false)
                    onNvrProperties: (host) => { deviceDrawer.close(); window.showNvrProperties(host); }
                }
            }
        }
    }

    // Over the whole window, taking the clicks.
    LoadingOverlay {
        z: 250
        busy: sideBar.switching || (drawerSideBar.item !== null && drawerSideBar.item.switching)
        text: ""
        MouseArea { anchors.fill: parent; enabled: parent.busy; hoverEnabled: true }
    }

    // Open Device Settings on a device row (building the page if needed).
    function openSettings(row) {
        // Pick the row before the page shows, so showing it loads that row
        // once rather than the previous one first.
        settingsLoader.opened = true;
        if (settingsLoader.item)
            settingsLoader.item.showDevice(row);
        nav.currentIndex = 3;
    }

    WindowExposure { id: mainExposure; target: window }

    // Detached camera windows for multi-monitor viewing.
    Component { id: popoutComponent; PoppedWindow {} }
    function openPopout(row, label) {
        var info = Devices.cameraInfo(row);
        if (info.hostId === undefined)
            return;
        var w = popoutComponent.createObject(window, {
            hostId: info.hostId, channel: info.channel, label: label });
        if (!w)
            return;
        w.settingsRequested.connect(function(r) {
            window.openSettings(r);
            window.raise();
            window.requestActivate();
        });
        w.toastRequested.connect(function(message) { toast.show(message, false); });
    }

    // One window per saved layout on screen. Only what changed is opened or closed, so
    // starting one doesn't restart the streams of another.
    Component { id: layoutComponent; SavedLayoutWindow {} }
    QtObject {
        id: layoutWindows
        property var open: ({}) // "layoutId@opening" -> window
        function sync() {
            var wanted = ({});
            var list = SavedLayouts.windows;
            for (var i = 0; i < list.length; ++i)
                wanted[list[i].layoutId + "@" + list[i].opening]
                    = { layoutId: list[i].layoutId, displayName: list[i].displayName };
            for (var old in open) {
                if (wanted[old])
                    continue;
                open[old].destroy();
                delete open[old];
            }
            for (var key in wanted) {
                if (open[key])
                    continue;
                var w = layoutComponent.createObject(layoutWindows, wanted[key]);
                w.settingsRequested.connect(function(row) {
                    window.openSettings(row);
                    window.show();
                    window.raise();
                    window.requestActivate();
                });
                w.toastRequested.connect(function(message) { toast.show(message, false); });
                open[key] = w;
            }
        }
    }
    Connections {
        target: SavedLayouts
        // Later: a layout closing itself is still inside its own window's handler.
        function onChanged() { Qt.callLater(layoutWindows.sync); }
    }

    // Transient status toast for one-shot camera actions (snapshot, siren,
    // controllable light) and failures. Messages queue (Toasts), so one
    // arriving while another shows waits its turn instead of replacing it.
    Rectangle {
        id: toast
        z: 300
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 48
        radius: Theme.radius
        color: Toasts.isError ? Theme.danger : Theme.surfaceAlt
        border.color: Toasts.isError ? Theme.danger : Theme.border
        width: Math.min(toastLabel.implicitWidth + 28, window.width - 80)
        height: toastLabel.implicitHeight + 18
        opacity: Toasts.showing ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        Text {
            id: toastLabel
            anchors.centerIn: parent
            width: Math.min(implicitWidth, window.width - 108)
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            color: Theme.text
            font.pixelSize: Theme.fontBody
            text: Toasts.text
        }
        function show(msg, err) { Toasts.show(msg, err === true); }
    }
    // A way out of video fullscreen without a keyboard (#37: a wall-mounted
    // touchscreen has no Esc or F11). Any touch or pointer movement shows an
    // exit button for a few seconds; it then fades so the cameras stay clean.
    // The handlers here only watch: taps still reach the panes underneath.
    Item {
        anchors.fill: parent
        z: 1000
        visible: window.videoFullscreen
        PointHandler { onActiveChanged: if (active) fsReveal.restart() }
        HoverHandler {
            property point last: Qt.point(-100, -100)
            // Qt re-sends hover at the same spot whenever the scene repaints,
            // which live video does all the time: only real movement counts.
            onPointChanged: {
                const p = point.position;
                if (Math.abs(p.x - last.x) + Math.abs(p.y - last.y) > 2) {
                    last = p;
                    fsReveal.restart();
                }
            }
        }
        Timer { id: fsReveal; interval: 3500 }
        Rectangle {
            id: fsExit
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: 16
            height: 44
            width: fsExitRow.implicitWidth + 32
            radius: height / 2
            color: fsExitArea.pressed ? Theme.accentDim : "#d90d141b"
            border.color: fsExitArea.containsMouse ? Theme.accent : Theme.border
            opacity: fsReveal.running || fsExitArea.containsMouse ? 1 : 0
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: 250 } }
            Row {
                id: fsExitRow
                anchors.centerIn: parent
                spacing: 8
                Text { text: "✕"; color: Theme.text; font.pixelSize: 16; anchors.verticalCenter: parent.verticalCenter }
                Text { text: qsTr("Exit full screen"); color: Theme.text; font.pixelSize: Theme.fontTitle; anchors.verticalCenter: parent.verticalCenter }
            }
            // A MouseArea, not a TapHandler, so the press stops here instead of
            // also landing on the pane under the button.
            MouseArea {
                id: fsExitArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: window.videoFullscreen = false
            }
        }
    }
    NoticeDialog {
        id: limitedNvrDialog
        title: qsTr("Some features are turned off on this NVR")
        steps: [
            qsTr("On the NVR's own screen, open Settings → Network → Advanced → Server Settings (called Port Settings on some firmware)."),
            qsTr("Turn on HTTPS and RTSP, then save."),
            qsTr("Back here, right-click the NVR, choose Remove NVR, then add it again with the + button so it connects over HTTPS.")
        ]
    }
    NoticeDialog {
        id: keyringDialog
        title: qsTr("Passwords can't be saved")
        steps: [
            qsTr("Make sure a keyring service is running and unlocked: GNOME Keyring on most desktops, or KDE Wallet on KDE Plasma (turn it on in System Settings → KDE Wallet)."),
            qsTr("Restart Reolink Client, then right-click each device and choose Update credentials… to save its password again.")
        ]
    }
    Connections {
        target: Devices
        function onKeyringProblem(reason) {
            keyringDialog.message = qsTr("Reolink Client stores device passwords in your system keyring, and the keyring isn't working (%1). Devices work for now, but you'll have to enter their passwords again after a restart.").arg(reason);
            keyringDialog.open();
        }
        function onLimitedNvrNotice(nvrName) {
            limitedNvrDialog.message = qsTr("%1 has its HTTPS and/or RTSP ports turned off, so PTZ controls and audio won't work for its cameras. Live view and playback still work.").arg(nvrName);
            limitedNvrDialog.open();
        }
        function onSnapshotSaved(row, path) { toast.show(qsTr("Snapshot saved"), false); }
        function onSnapshotFailed(row, error) { toast.show(qsTr("Snapshot failed: %1").arg(error), true); }
        function onSettingApplied(row, command, ok, error) {
            if (command === "AudioAlarmPlay")
                toast.show(ok ? qsTr("Siren triggered") : qsTr("Siren failed: %1").arg(error), !ok);
            else if (command === "SetWhiteLed") {
                var c = Devices.cameraInfo(row);
                var lightName = c && c.lightType === "floodlight" ? qsTr("Floodlight")
                              : c && c.lightType === "spotlight" ? qsTr("Spotlight") : qsTr("Light");
                toast.show(ok ? qsTr("%1 toggled").arg(lightName)
                              : qsTr("%1 failed: %2").arg(lightName).arg(error), !ok);
            }
            else if (!ok) {
                // The catch-all: the message users get everywhere else, with
                // the reason when it is one they can act on; the raw details
                // go to the log. It stays away when a page reports the same
                // write itself (an error toast, or Device Settings' inline
                // error claiming it).
                Logs.uiDebug("write failed: " + command + ": " + error);
                const reason = Toasts.reasonFor(error);
                Toasts.showFallback(reason.length > 0 ? qsTr("Operation failed: %1").arg(reason)
                                                      : qsTr("Operation failed."),
                                    true, row, command);
            }
        }
    }
}
