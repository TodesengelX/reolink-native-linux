import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

ApplicationWindow {
    id: window
    width: 1400
    height: 860
    visible: typeof startHidden === "undefined" || !startHidden
    title: qsTr("Reolink Client")
    color: Theme.window

    // Video fullscreen (official client: chrome disappears, grid fills the
    // screen). F11 or the ⛶ buttons toggle; Esc always exits. The pre-fullscreen
    // visibility is saved and restored so leaving fullscreen doesn't clobber a
    // maximized window.
    property bool videoFullscreen: false
    property int _preFsVisibility: Window.AutomaticVisibility

    // The user's choice to hide the Devices sidebar (#73). Fullscreen hides it
    // on top of this without changing it.
    property bool sidebarHidden: false
    Settings {
        category: "window"
        property alias sidebarHidden: window.sidebarHidden
    }

    onVisibleChanged: Logs.uiDebug(["window", visible ? "shown" : "hidden"].join(" "))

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
    }

    Shortcut {
        sequence: "F11"
        onActivated: window.videoFullscreen = !window.videoFullscreen
    }
    Shortcut {
        sequence: "Escape"
        onActivated: if (window.videoFullscreen) window.videoFullscreen = false
    }

    // Off in fullscreen: the sidebar isn't on screen, so a press would only
    // change what comes back on exit, unseen.
    Shortcut {
        sequence: "Ctrl+B"
        enabled: !window.videoFullscreen
        onActivated: window.sidebarHidden = !window.sidebarHidden
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        NavBar {
            id: nav
            Layout.fillWidth: true
            visible: !window.videoFullscreen
            sidebarHidden: window.sidebarHidden
            onSidebarToggleRequested: window.sidebarHidden = !window.sidebarHidden
            onFullscreenRequested: window.videoFullscreen = true
            onCurrentIndexChanged: Logs.uiDebug(["page:",
                ["Live", "Playback", "Events", "Settings"][currentIndex] || currentIndex].join(" "))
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
                    color: Theme.text; font.pixelSize: 12; elide: Text.ElideRight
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
                    Text { id: bl; anchors.centerIn: parent; text: parent.label; color: Theme.text; font.pixelSize: 12 }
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

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            SideBar {
                Layout.fillHeight: true
                Layout.preferredWidth: Theme.sidebarWidth
                Layout.minimumWidth: Theme.sidebarWidth
                Layout.maximumWidth: Theme.sidebarWidth
                visible: !window.videoFullscreen && !window.sidebarHidden
                onAddRequested: addDeviceDialog.open()
                // Clicking a camera jumps to Live View with it full-size.
                onDeviceClicked: (row) => {
                    nav.currentIndex = 0;
                    liveViewPage.showCamera(row);
                }
                onOpenSettings: (row) => {
                    nav.currentIndex = 3;
                    settingsPage.showDevice(row);
                }
                onCameraProperties: (row) => window.showCameraProperties(row)
                onNvrProperties: (host) => window.showNvrProperties(host)
            }

            Rectangle { // divider
                Layout.fillHeight: true
                width: 1
                color: Theme.border
                visible: !window.videoFullscreen && !window.sidebarHidden
            }

            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: nav.currentIndex

                // Pages stream only while the window is actually shown: closed to
                // the tray, the app keeps monitoring (events, notifications) but
                // stops pulling and decoding video nobody can see, and frees the
                // cameras' stream sessions. Reopening resumes Live View.
                LiveViewPage {
                    id: liveViewPage
                    active: nav.currentIndex === 0 && window.visible
                    // Events and Settings leave the NVR's stream sessions alone,
                    // so Live View stays connected behind them and comes back at
                    // once; Playback needs those sessions, so it still releases.
                    keepStreams: window.visible && (nav.currentIndex === 2 || nav.currentIndex === 3)
                    fullscreen: window.videoFullscreen
                    onFullscreenToggled: window.videoFullscreen = !window.videoFullscreen
                    onPopOut: (row, lbl) => window.openPopout(row, lbl)
                }
                PlaybackPage { id: playbackPage; active: nav.currentIndex === 1 && window.visible }
                EventsPage {
                    onJumpToPlayback: (hostId, channel, timestamp) => {
                        nav.currentIndex = 1;
                        playbackPage.openAt(hostId, channel, timestamp);
                    }
                }
                DeviceSettingsPage { id: settingsPage }
            }
        }
    }

    AddDeviceDialog {
        id: addDeviceDialog
        anchors.centerIn: parent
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
        // First run: no devices yet → open Add Device and scan the network, like
        // the official client on install. Decide here (the DB count is stable at
        // startup); don't re-check in the timer, where an NVR mid-fan-out briefly
        // reports 0 as its placeholder row is swapped for channel rows.
        if (Devices.count === 0)
            firstRunTimer.start();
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
        onOpenSettings: (row) => { nav.currentIndex = 3; settingsPage.showDevice(row); }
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

    // Detached camera windows for multi-monitor viewing.
    Component { id: popoutComponent; PoppedWindow {} }
    function openPopout(row, label) {
        popoutComponent.createObject(window, { deviceRow: row, label: label });
    }

    // Transient status toast for one-shot camera actions (snapshot, siren,
    // controllable light). These fire on the device but gave no on-screen confirmation,
    // so they felt like dead buttons; this surfaces success/failure.
    Rectangle {
        id: toast
        z: 300
        property bool isError: false
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 48
        radius: Theme.radius
        color: isError ? Theme.danger : Theme.surfaceAlt
        border.color: isError ? Theme.danger : Theme.border
        width: Math.min(toastLabel.implicitWidth + 28, window.width - 80)
        height: toastLabel.implicitHeight + 18
        opacity: 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        Text {
            id: toastLabel
            anchors.centerIn: parent
            width: Math.min(implicitWidth, window.width - 108)
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            color: Theme.text
            font.pixelSize: 13
        }
        Timer { id: toastTimer; interval: 2600; onTriggered: toast.opacity = 0 }
        function show(msg, err) {
            toastLabel.text = msg;
            toast.isError = err === true;
            toast.opacity = 1.0;
            toastTimer.restart();
        }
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
                Text { text: qsTr("Exit full screen"); color: Theme.text; font.pixelSize: 14; anchors.verticalCenter: parent.verticalCenter }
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
            qsTr("On the NVR's screen, or in the official Reolink app, open Settings → Network → Advanced → Server Settings (called Port Settings on some firmware)."),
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
            else if (!ok)
                toast.show(qsTr("%1 failed: %2").arg(command).arg(error), true);
        }
    }
}
