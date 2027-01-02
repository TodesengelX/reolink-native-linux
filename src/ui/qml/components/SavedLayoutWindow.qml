import QtCore
import QtQuick
import QtQuick.Window
import ReolinkApp
import ReolinkApp.Core
import "../pages/LiveGrid.js" as LiveGrid

// One saved layout, full screen or in a window. Main.qml opens and closes
// these to follow SavedLayouts.windows. Panes are the live grid's own, so
// reconnecting, PTZ, zoom and SD/HD work the same. Esc leaves an enlarged
// camera, then full screen: that closes a layout which starts full screen.
// F11 switches for the moment.
Window {
    id: win

    property var layoutId: -1
    property string displayName: "" // where to open
    // A pane's privacy-mode Disable button, as in Live View.
    signal settingsRequested(int row)
    signal toastRequested(string message)

    readonly property var saved: { SavedLayouts.layouts; return SavedLayouts.layout(win.layoutId); }
    // Panes count as on screen until their bindings are in place; without this
    // they would open streams while the window is being made.
    property bool ready: false
    readonly property int preset: saved.preset || 1
    // Always the classic shape, as drawn in its dialog.
    readonly property int cols: LiveGrid.classicShape(preset)[0]
    readonly property int rows: LiveGrid.classicShape(preset)[1]

    // Compared as text, so that a change to some other layout, which re-reads
    // this one too, doesn't look like a change of cameras.
    readonly property string cameraKeys: (saved.cameras || []).join(",")
    property int maximizedPane: -1
    onCameraKeysChanged: maximizedPane = -1
    onPresetChanged: maximizedPane = -1

    // Minimized or otherwise out of sight: stay connected, stop drawing.
    WindowExposure { id: exposure; target: win }

    // How each dual-lens camera shows its lenses in saved layouts: JSON
    // {"hostId:channel": "pip" | "side"}, picture in picture unless chosen.
    Settings {
        id: lensStore
        category: "savedLayouts"
        property string lensModes: ""
    }
    property var lensModes: {
        try { return JSON.parse(lensStore.lensModes || "{}"); } catch (e) { return ({}); }
    }
    function setLensMode(key, mode) {
        var m = Object.assign({}, lensModes);
        m[key] = mode;
        lensModes = m;
        lensStore.lensModes = JSON.stringify(m);
    }

    // Not the main window's child: closing that to the tray would hide this.
    transientParent: null
    title: (saved.name || "") + " — Reolink Client"
    color: "black"
    onClosing: SavedLayouts.stop(win.layoutId)

    Component.onCompleted: {
        var screens = Qt.application.screens;
        for (var i = 0; i < screens.length; ++i) {
            if (screens[i].name !== displayName)
                continue;
            // Wayland goes by the screen (and places windows itself, except
            // full-screen ones), X11 by the position.
            win.screen = screens[i];
            // The window's size: most of the display, without black bars.
            var w = screens[i].width * 0.7, h = screens[i].height * 0.7;
            var shape = (win.cols * 16) / (win.rows * 9);
            win.width = Math.round(Math.min(w, h * shape));
            win.height = Math.round(win.width / shape);
            windowSize = Qt.size(win.width, win.height);
            // Not right on top of another layout's window.
            var step = 32 * ((SavedLayouts.windows.length - 1) % 4);
            win.x = screens[i].virtualX + Math.round((screens[i].width - win.width) / 2) + step;
            win.y = screens[i].virtualY + Math.round((screens[i].height - win.height) / 2) + step;
        }
        applyMode();
        ready = true;
    }
    // Dragged to another display, or its display was disconnected. Full
    // screen, look again once Qt's list of displays is up to date.
    onScreenChanged: {
        if (!ready)
            return;
        if (visibility === Window.FullScreen)
            Qt.callLater(reportDisplay);
        else
            reportDisplay();
    }
    onVisibilityChanged: () => { // F11
        if (ready && (win.visibility === Window.FullScreen || win.visibility === Window.Windowed
                      || win.visibility === Window.Maximized))
            Qt.callLater(reportDisplay);
    }
    function reportDisplay() {
        SavedLayouts.placed(win.layoutId, win.screen.name, win.visibility === Window.FullScreen);
    }

    readonly property bool startsFullScreen: saved.fullScreen !== false
    onStartsFullScreenChanged: if (ready) applyMode() // edited while showing
    function applyMode() {
        if (startsFullScreen)
            win.showFullScreen();
        else if (!ready && saved.displayChosen && Qt.platform.pluginName.startsWith("wayland")) {
            // Wayland places windows itself, except full-screen ones: go through
            // full screen to open on the chosen display.
            win.showFullScreen();
            landing.start();
        } else {
            win.showNormal();
        }
    }
    property size windowSize
    Timer {
        id: landing
        interval: 300
        onTriggered: {
            if (win.startsFullScreen)
                return;
            if (win.visibility === Window.FullScreen) {
                win.showNormal();
                restart(); // the title bar has been taken off the size by then
            } else {
                win.width = win.windowSize.width;
                win.height = win.windowSize.height;
            }
        }
    }

    // Only while this window has the keyboard, as in PoppedWindow.
    readonly property bool hasKeyboard: App.focusWindow === win
    Shortcut { sequences: [StandardKey.Close]; enabled: win.hasKeyboard; onActivated: SavedLayouts.stop(win.layoutId) }
    Shortcut {
        sequence: "F11"
        enabled: win.hasKeyboard
        onActivated: win.visibility === Window.FullScreen ? win.showNormal() : win.showFullScreen()
    }

    Shortcut {
        sequence: "Escape"
        enabled: win.hasKeyboard
        onActivated: {
            if (win.maximizedPane >= 0)
                win.maximizedPane = -1;
            else if (win.visibility !== Window.FullScreen)
                return; // a window has its own close button
            else if (win.startsFullScreen)
                SavedLayouts.stop(win.layoutId);
            else
                win.showNormal();
        }
    }

    Item {
        id: grid
        anchors.fill: parent
        readonly property int gap: 2
        readonly property real cellWidth: (width - gap * (win.cols - 1)) / win.cols
        readonly property real cellHeight: (height - gap * (win.rows - 1)) / win.rows
        function slotX(slot) { return (slot % win.cols) * (cellWidth + gap); }
        function slotY(slot) { return Math.floor(slot / win.cols) * (cellHeight + gap); }

        Repeater {
            model: win.preset
            LivePane {
                id: pane
                required property int index
                readonly property bool isMaximized: win.maximizedPane === index

                // Found by the camera's own id: rows shift, and are rebuilt
                // whenever a device reconnects.
                property var info: ({})
                function refresh() {
                    if (deviceRow < 0)
                        return;
                    info = Devices.cameraInfo(deviceRow);
                    inPrivacy = Devices.privacyModeOn(deviceRow);
                }
                function find() {
                    var p = cameraKey.split(":");
                    var row = p.length === 2 ? Devices.rowOfHostChannel(Number(p[0]), Number(p[1])) : -1;
                    if (row >= 0)
                        info = Devices.cameraInfo(row);
                    deviceRow = row;
                    refresh();
                    retakeWatches();
                }
                Connections {
                    target: Devices
                    function onRowsAboutToBeInserted() { pane.dropWatches(); }
                    function onRowsAboutToBeRemoved() { pane.dropWatches(); }
                    function onModelAboutToBeReset() { pane.dropWatches(); }
                    function onRowsInserted() { pane.find(); }
                    function onRowsRemoved() { pane.find(); }
                    function onModelReset() { pane.find(); }
                    function onDataChanged(topLeft, bottomRight) {
                        if (pane.deviceRow >= topLeft.row && pane.deviceRow <= bottomRight.row)
                            pane.refresh();
                    }
                }
                onCameraKeyChanged: {
                    // Another camera, unlike a mere change of row: start over.
                    bcFallback = false; subViaBc = false; rtspDelivered = false; rtspRefused = false;
                    nativeMisses = 0; batteryAwake = false; hadPicture = false;
                    pipSwap = false; nativeSoundless = false; threeD = false; ptzOpen = false;
                    releaseStream();
                    find();
                    seedQuality();
                    updateSource();
                }

                cameraKey: win.cameraKeys.split(",")[index] || ""
                inSavedLayout: true
                // Playing as often as allowed in other open layouts: this copy rests.
                readonly property var playedBy: SavedLayouts.shownCameras[cameraKey]
                shownInLayout: playedBy && playedBy.ids.indexOf(win.layoutId) < 0 ? playedBy.name : ""
                pageActive: win.ready
                windowExposed: exposure.exposed
                statusBubbleRoom: isMaximized || win.preset <= 2
                inLayout: win.maximizedPane < 0 || isMaximized
                visible: inLayout
                width: isMaximized ? grid.width : grid.cellWidth
                height: isMaximized ? grid.height : grid.cellHeight
                x: isMaximized ? 0 : grid.slotX(index)
                y: isMaximized ? 0 : grid.slotY(index)
                paneIndex: index
                label: info.name || ""
                viewRotation: info.rotationOverride || 0
                // HD for a camera that has the display to itself, SD in a grid.
                forceMain: isMaximized || win.preset === 1
                capPtz: !!info.capPtz
                capZoom: !!info.capZoom
                capAudio: !!info.capAudio
                capSiren: !!info.capSiren
                capLight: !!info.capLight
                lightOn: !!info.lightOn
                lightType: info.lightType || "unknown"
                capTalk: !!info.capTalk
                capBattery: !!info.capBattery
                capNoVideo: !!info.noVideo
                standalone: !!info.standalone
                lensCount: info.viewLensCount || 1
                dualMode: win.lensModes[cameraKey] === "side" ? "side" : "pip"
                onDualModeChosen: (row, mode) => win.setLensMode(cameraKey, mode)
                onSettingsRequested: (row) => win.settingsRequested(row)
                onToastRequested: (message) => win.toastRequested(message)
                onToggleMaximize: {
                    if (win.preset > 1 && (isMaximized || !resting))
                        win.maximizedPane = isMaximized ? -1 : index;
                }
            }
        }
    }
}
