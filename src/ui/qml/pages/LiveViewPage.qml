import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "LiveGrid.js" as LiveGrid

// The live grid: 1/2/4/6/8/9/12/16 presets, double-click a pane to maximize/restore,
// fullscreen hides all chrome (handled by Main).
Item {
    id: page

    property bool fullscreen: false
    property bool active: true      // true only while Live View is the shown page
    // Behind a tab that doesn't need the NVR's stream sessions: keep streaming.
    property bool keepStreams: false
    // The main window can be seen (not minimized or on another desktop):
    // out of sight, the panes stay connected but stop drawing.
    property bool windowExposed: true
    signal fullscreenToggled()
    signal popOut(int deviceRow, string label)
    // A pane's privacy-mode Disable button (admin) and its toast.
    signal openSettings(int deviceRow)
    signal toastRequested(string message)

    property int preset: layoutStore.preset
    property int maximizedIndex: -1
    // Detailed log (Settings → General): what the user did, so a log shows
    // which page or camera was up when something went wrong.
    function camName(row) { return row >= 0 ? (Devices.cameraInfo(row).name || ("row " + row)) : "none"; }
    onPresetChanged: {
        Logs.uiDebug(["live: layout", preset, "panes"].join(" "));
        updateShape();
    }
    onMaximizedIndexChanged: Logs.uiDebug(["live:", maximizedIndex >= 0
        ? "showing " + camName(maximizedIndex) + " alone" : "back to the grid"].join(" "))
    property int selectedIndex: -1

    // Keyboard: Return shows the selected camera alone or goes back to the
    // grid; Main's Escape calls restoreGrid. Both leave a pane alone while
    // it steers PTZ or is in pinpoint (those keys are its own), and Return
    // stays with a focused field or button.
    // row: a device row, or lens2 + row for a split-out second lens.
    function _paneBusy(row) {
        var p = (row >= lens2 ? (lensPanes.itemAt(row - lens2) as Loader)?.item
                              : devicePanes.itemAt(row)) as LivePane;
        return !!p && (p.ptzOpen || p.pinpoint);
    }
    function restoreGrid() {
        if (maximizedIndex >= 0 && !_paneBusy(maximizedIndex))
            maximizedIndex = -1;
    }
    Shortcut {
        sequences: ["Return", "Enter"]
        autoRepeat: false
        enabled: page.active && page.selectedIndex >= 0
                 && !(page.Window.activeFocusItem instanceof TextInput)
                 && !(page.Window.activeFocusItem instanceof TextEdit)
                 && !(page.Window.activeFocusItem && page.Window.activeFocusItem.Accessible.role === Accessible.Button)
        onActivated: {
            if (page._paneBusy(page.selectedIndex))
                return;
            page.maximizedIndex = page.maximizedIndex === page.selectedIndex ? -1 : page.selectedIndex;
        }
    }
    property int audioIndex: -1  // device row being listened to (-1 = all muted)

    // A maximized pane is effectively the single ("1") view, so light that button
    // up in the layout toolbar rather than the underlying grid preset.
    readonly property int activePreset: maximizedIndex >= 0 ? 1 : preset

    // Sidebar click: show this camera alone, full-size (the maximized pane —
    // same as double-clicking it — which also defaults it to HD).
    function showCamera(row) {
        if (row < 0 || row >= Devices.count)
            return;
        maximizedIndex = row;
        selectedIndex = row;
    }
    // The camera alone with its PTZ panel open on `tab`: Playback's Auto
    // Framing "Go to Settings" (openAutoTrackSettings) goes to Tracking, the
    // settings' PTZ section to Tracking or Patrol.
    // On a dual-lens camera the pane steers the lens that has it.
    signal ptzRequested(int row, int lens, string tab)
    function showTracking(row) { showPtz(row, "tracking"); }
    function showPtz(row, tab) {
        var ci = Devices.cameraInfo(row), lens = -1;
        if ((ci.lensCount || 1) > 1) {
            if (tab === "tracking" && ci.trackLimitLens >= 0)
                lens = ci.trackLimitLens;
            for (var i = 0; lens < 0 && i < (ci.lensPtz || []).length; i++)
                if (tab === "patrol" ? ci.lensPtz[i].patrol === true : ci.lensPtz[i].direction === true)
                    lens = i;
        }
        showCamera(row);
        if (lens === 1 && isSplit(row))
            maximizedIndex = selectedIndex = lens2 + row; // that lens's own pane
        ptzRequested(row, lens, tab);
    }
    // Column/row counts: the preset's classic shape, widened when the window
    // gives each 16:9 picture clearly more room that way (an ultrawide shows
    // the 12-grid as 6x2, not 3x4). Only where each pane is drawn changes;
    // paneSlots keeps the arrangement. 2 stays side by side (issue #51).
    readonly property var presets: [1, 2, 4, 6, 8, 9, 12, 16]
    // Kept between window sizes, so a size near the point where two shapes
    // are equally good doesn't flip back and forth (LiveGrid hysteresis).
    property var shape: LiveGrid.classicShape(preset)
    property int shapePreset: preset
    function updateShape() {
        var keep = shapePreset === preset ? shape : null;
        var next = LiveGrid.shapeFor(preset, gridArea.width, gridArea.height, gridArea.gap, keep);
        shapePreset = preset;
        if (!shape || next[0] !== shape[0] || next[1] !== shape[1])
            shape = next;
    }
    readonly property int cols: shape[0]
    readonly property int rows: shape[1]
    // Grid cells beyond the preset (9 cameras in 5x2 leave one): drawn as
    // empty panes, and a camera dropped there goes to the first free pane.
    readonly property int cellCount: cols * rows
    function dropOnCell(cell, row) {
        if (cell >= preset) {
            cell = -1;
            for (var i = 0; i < preset; ++i)
                if (rowAt(i) < 0) { cell = i; break; }
            if (cell < 0)
                return;
        }
        assignPane(cell, row);
    }

    // Settings → General → "HD in the 1- and 2-camera layouts": the single
    // layout opens a camera like a maximized one (main stream, the saved
    // "maximized" choice), and the 2-camera layout uses the main stream when
    // its pictures are big enough for it. Panes fall back to the sub stream if
    // the main one won't start (an NVR may not serve two at once).
    readonly property bool hdFewPanes: App.hdFewPanes

    // ---- Which camera sits in which pane -----------------------------------
    // paneSlots[pane] = device row (-1 = empty). Without this the grid is a
    // straight 1:1 map of model order, so a camera can only ever appear in the
    // pane matching its position in the sidebar. Always kept at maxPanes long so
    // an arrangement made in the 16-grid survives a trip through the 4-grid.
    readonly property int maxPanes: 16
    property var paneSlots: []

    function rowAt(pane) {
        return pane >= 0 && pane < paneSlots.length ? paneSlots[pane] : -1;
    }
    function paneOfRow(row) { return row < 0 ? -1 : paneSlots.indexOf(row); }

    // Put `row` in `pane`. If it is already on the grid the two panes trade
    // places, so a drag can never quietly drop a camera off the layout.
    function assignPane(pane, row) {
        if (pane < 0 || pane >= maxPanes || row < 0
            || (row >= lens2 ? !isSplit(row - lens2) : row >= Devices.count))
            return;
        var s = paneSlots.slice();
        while (s.length < maxPanes) s.push(-1);
        var from = s.indexOf(row);
        if (from === pane)
            return;
        var displaced = s[pane];
        s[pane] = row;
        if (from >= 0)
            s[from] = displaced;   // swap
        paneSlots = s;
        saveLayout();
    }

    // Repair the mapping against the current model: drop rows that no longer
    // exist, remove duplicates, then fill gaps with cameras that aren't placed.
    // Runs whenever devices are added or removed.
    function syncSlots() {
        var s = [];
        var seen = ({});
        for (var i = 0; i < maxPanes; ++i) {
            var r = i < paneSlots.length ? paneSlots[i] : -1;
            if (r < 0 || (r >= lens2 ? !isSplit(r - lens2) : r >= Devices.count) || seen[r])
                r = -1;
            else
                seen[r] = true;
            s.push(r);
        }
        var free = [];
        for (var d = 0; d < Devices.count; ++d) {
            if (!seen[d]) free.push(d);
            if (isSplit(d) && !seen[lens2 + d]) free.push(lens2 + d);
        }
        for (i = 0; i < s.length && free.length > 0; ++i)
            if (s[i] < 0) s[i] = free.shift();
        paneSlots = s;
    }

    // ---- Layout persistence -------------------------------------------------
    // Stored as "hostId:channel" per pane, because model rows shift whenever a
    // device is added or removed — a saved row index would point at the wrong
    // camera after the next change.
    Settings {
        id: layoutStore
        category: "liveGrid"
        property int preset: 4
        property string arrangement: ""
        // The camera being listened to ("hostId:channel", "" = muted), restored
        // at the next start (issue #45). One camera at a time, as in the grid.
        property string audioCamera: ""
        // How each dual-lens camera shows its lenses: JSON {"hostId:channel":
        // "pip" | "side" | "split"}; absent = picture in picture.
        property string lensModes: ""
    }

    // ---- Dual-lens cameras --------------------------------------------------
    // A split-out second lens sits in the slots as 1000 + its camera's row.
    readonly property int lens2: 1000
    function rowOfSlot(id) { return id >= lens2 ? id - lens2 : id; }
    property var lensModes: ({})
    // Device row -> lens count, re-read when the model changes (cameraInfo is
    // not a model role, so bindings can't follow it themselves).
    property var lensCounts: ({})
    property var pinpointLenses: ({}) // device row -> its pinpoint lens, -1 none
    // Returns whether the lens counts changed. Each map is only replaced
    // when something in it differs: a new object re-runs every pane's
    // binding on it, and the model changes often (status, battery, ...).
    function refreshLensCounts() {
        var m = ({});
        var pp = ({});
        for (var r = 0; r < Devices.count; ++r) {
            var info = Devices.cameraInfo(r);
            m[r] = info.viewLensCount || 1;
            pp[r] = info.pinpointLens !== undefined ? info.pinpointLens : -1;
        }
        var countsChanged = !sameRowMap(m, lensCounts);
        if (countsChanged)
            lensCounts = m;
        if (!sameRowMap(pp, pinpointLenses))
            pinpointLenses = pp;
        return countsChanged;
    }
    function sameRowMap(a, b) {
        var ka = Object.keys(a), kb = Object.keys(b);
        if (ka.length !== kb.length)
            return false;
        for (var i = 0; i < ka.length; ++i)
            if (a[ka[i]] !== b[ka[i]])
                return false;
        return true;
    }
    function lensModeOf(row) {
        var mode = lensModes[keyOfRow(row)];
        return mode === "side" || mode === "split" ? mode : "pip";
    }
    // Cameras in pinpoint mode (device row -> true): one state per camera,
    // shared by both of its panes when its lenses are split.
    property var pinpointRows: ({})
    function setPinpoint(row, on) {
        var m = Object.assign({}, pinpointRows);
        if (on) m[row] = true; else delete m[row];
        pinpointRows = m;
    }
    function isSplit(row) {
        return row >= 0 && row < Devices.count && (lensCounts[row] || 1) > 1 && lensModeOf(row) === "split";
    }
    function setLensMode(row, mode) {
        var k = keyOfRow(row);
        if (k === "-")
            return;
        var m = Object.assign({}, lensModes);
        m[k] = mode;
        lensModes = m;
        layoutStore.lensModes = JSON.stringify(m);
        var s = paneSlots.slice();
        var at = s.indexOf(lens2 + row);
        if (mode === "split" && at < 0) {
            refreshLensCounts();
            // Right after its camera; whatever sat there moves to the first
            // free cell (a free cell elsewhere was usually off the grid).
            var own = s.indexOf(row);
            var spot = own >= 0 && own + 1 < maxPanes ? own + 1 : s.indexOf(-1);
            if (spot >= 0) {
                var displaced = s[spot];
                s[spot] = lens2 + row;
                if (displaced >= 0) {
                    var free = s.indexOf(-1);
                    if (free >= 0)
                        s[free] = displaced;
                }
            }
        } else if (mode !== "split" && at >= 0) {
            s[at] = -1;
            if (maximizedIndex === lens2 + row)
                maximizedIndex = -1;
        }
        paneSlots = s;
        syncSlots();
        saveLayout();
        if (mode === "split") {
            // Show both: leave the maximized view and grow the grid until
            // the second lens's cell is in it.
            if (rowOfSlot(maximizedIndex) === row)
                maximizedIndex = -1;
            var idx = paneSlots.indexOf(lens2 + row);
            if (idx >= preset) {
                for (var k = 0; k < presets.length; ++k)
                    if (presets[k] > idx) { layoutStore.preset = presets[k]; break; }
            }
        }
    }

    // Audio follows a camera, not a row: rows are rebuilt at start-up and when
    // an NVR reconnects, so the saved camera is re-applied when its row appears.
    // The one camera on screen in single view (the 1-camera layout, or a
    // maximized camera); -1 in a multi-camera grid. With sound on, switching
    // that camera takes the sound along: the camera you were listening to is
    // no longer on screen.
    readonly property int singleViewRow: maximizedIndex >= 0 ? rowOfSlot(maximizedIndex)
                                        : (preset === 1 ? rowOfSlot(rowAt(0)) : -1)
    function followSingleView() {
        if (audioIndex >= 0 && singleViewRow >= 0 && singleViewRow !== audioIndex)
            setAudio(singleViewRow);
    }
    onSingleViewRowChanged: followSingleView()

    property string pendingAudio: ""
    function applyPendingAudio() {
        if (pendingAudio === "")
            return;
        var parts = pendingAudio.split(":");
        var row = parts.length === 2 ? Devices.rowOfHostChannel(Number(parts[0]), Number(parts[1])) : -1;
        if (row >= 0) {
            audioIndex = row;
            pendingAudio = "";
            followSingleView(); // restored onto a camera that isn't the one on screen
        }
    }
    function setAudio(row) {
        audioIndex = row;
        pendingAudio = "";
        var c = row >= 0 ? Devices.cameraInfo(row) : null;
        layoutStore.audioCamera = c && c.hostId !== undefined ? c.hostId + ":" + c.channel : "";
    }
    property bool layoutRestored: false

    // Remembered SD/HD choice per camera, separately for the grid and the
    // maximized view, so a camera the user watches in HD starts in HD next time.
    // Keyed by host id + channel like the arrangement (rows shift); read with
    // value() rather than bound properties so it is valid even for panes created
    // before this object finished loading.
    Settings {
        id: qualityStore
        category: "streamQuality"
    }
    function qualityKey(row, big) {
        var c = Devices.cameraInfo(row);
        if (!c || c.hostId === undefined)
            return "";
        return "h" + c.hostId + "c" + c.channel + (big ? "max" : "grid");
    }
    function savedQuality(row, big) {
        var k = qualityKey(row, big);
        if (k === "")
            return undefined;
        var v = qualityStore.value(k, "");
        // INI storage hands booleans back as strings.
        return v === "" ? undefined : (v === true || v === "true");
    }
    function rememberQuality(row, big, main) {
        var k = qualityKey(row, big);
        if (k !== "")
            qualityStore.setValue(k, main);
    }

    // The arrangement the user made, one "hostId:channel" (or "-") per pane. It
    // is the source of truth: rows are rebuilt at start-up (an NVR first shows
    // as one placeholder row, then its real camera list) and whenever an NVR
    // reconnects, so the panes are re-derived from it on every row change
    // instead of being shifted along. Only a user rearrangement changes and
    // saves it; saving on row changes used to store the half-built grid and
    // wipe the layout at every start.
    property var wantedKeys: []
    function keyOfRow(r) {
        if (r >= lens2) {
            var k = keyOfRow(r - lens2);
            return k === "-" ? k : k + ":lens2";
        }
        var c = r >= 0 ? Devices.cameraInfo(r) : null;
        return c && c.hostId !== undefined ? c.hostId + ":" + c.channel : "-";
    }
    function applyWanted() {
        var byKey = ({});
        refreshLensCounts();
        for (var r = 0; r < Devices.count; ++r) {
            var k = keyOfRow(r);
            if (k !== "-") {
                byKey[k] = r;
                if (isSplit(r))
                    byKey[k + ":lens2"] = lens2 + r;
            }
        }
        var s = [];
        var used = ({});
        for (var i = 0; i < maxPanes; ++i) {
            var key = i < wantedKeys.length ? wantedKeys[i] : "-";
            var row = (key !== "-" && byKey[key] !== undefined) ? byKey[key] : -1;
            if (row >= 0 && used[row]) row = -1;
            if (row >= 0) used[row] = true;
            s.push(row);
        }
        paneSlots = s;
        syncSlots();   // place any camera the saved layout didn't cover
    }

    // The saved layout a camera rests for: open ones play it as many times as
    // allowed ("" = there is room for this grid's copy).
    function layoutPlaying(row) {
        var shown = SavedLayouts.shownCameras[keyOfRow(row)];
        return shown && shown.full ? shown.name : "";
    }

    // What is on screen, as a saved layout's cameras ("" = empty pane).
    readonly property var camerasOnScreen:
        LiveGrid.rowsOnScreen(paneSlots, preset, maximizedIndex, lens2).map((row) => {
            var key = keyOfRow(row);
            return key === "-" ? "" : key;
        })
    SavedLayoutDialog {
        id: layoutDialog
        anchors.centerIn: parent
        onSaved: (name) => page.toastRequested(qsTr("Layout “%1” saved. Show it from the Saved layouts page.").arg(name))
    }

    function saveLayout() {
        if (!layoutRestored)
            return;
        var out = [];
        for (var i = 0; i < maxPanes; ++i)
            out.push(keyOfRow(rowAt(i)));
        wantedKeys = out;
        layoutStore.arrangement = out.join(",");
    }

    function restoreLayout() {
        if (layoutRestored || Devices.count === 0)
            return;
        layoutRestored = true;
        pendingAudio = layoutStore.audioCamera;
        try {
            lensModes = layoutStore.lensModes ? JSON.parse(layoutStore.lensModes) : ({});
        } catch (e) {
            lensModes = ({});
        }
        var saved = layoutStore.arrangement;
        wantedKeys = saved.length > 0 ? saved.split(",") : [];
        applyWanted();
        applyPendingAudio();
    }

    // Removing a device shifts row indices; keep maximized/selected pointing at the
    // right pane (or clear them) so the grid never blanks or maximizes the wrong cam.
    Connections {
        target: Devices
        function onRowsRemoved(parent, first, last) {
            const removed = last - first + 1;
            // Slot ids: a row, or lens2 + row for a split-out second lens.
            const shift = (id) => {
                const base = id >= page.lens2 ? page.lens2 : 0;
                const r = id - base;
                return id < 0 ? id : r > last ? id - removed : r >= first ? -1 : id;
            };
            page.maximizedIndex = shift(page.maximizedIndex);
            page.selectedIndex = shift(page.selectedIndex);
            if (page.audioIndex > last) {
                page.audioIndex -= removed;
            } else if (page.audioIndex >= first) {
                // Its row is going (an NVR reconnecting rebuilds them): pick the
                // camera up again when it comes back.
                page.audioIndex = -1;
                page.pendingAudio = layoutStore.audioCamera;
            }
            // Re-derive the panes from the user's arrangement. Not saved: the
            // rows may be mid-rebuild, and their cameras come back.
            page.applyWanted();
        }
        function onRowsInserted(parent, first, last) {
            const added = last - first + 1;
            if (page.audioIndex >= first)
                page.audioIndex += added;
            // First devices to arrive are the cue to apply the saved layout;
            // later ones (an NVR's real camera list) re-apply it.
            if (!page.layoutRestored)
                page.restoreLayout();
            else
                page.applyWanted();
            page.applyPendingAudio();
        }
        // A camera's lens count arrives with its validation, after its row.
        function onDataChanged() {
            if (page.refreshLensCounts())
                page.applyWanted();
        }
        function onModelReset() {
            page.audioIndex = -1; // restoreLayout() picks the saved camera up again
            page.paneSlots = [];
            page.layoutRestored = false;
            page.restoreLayout();
        }
    }

    Component.onCompleted: restoreLayout()

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: page.fullscreen ? 0 : Theme.spacing
        spacing: Theme.spacing

        RowLayout { // grid toolbar
            Layout.fillWidth: true
            spacing: Theme.spacing / 2
            visible: !page.fullscreen

            Repeater {
                model: page.presets
                Rectangle {
                    required property int modelData
                    width: 34
                    height: 26
                    radius: Theme.radius
                    color: page.activePreset === modelData ? Theme.accentDim
                         : presetArea.containsMouse ? Theme.surfaceAlt : Theme.surface
                    border.color: Theme.border
                    Text {
                        anchors.centerIn: parent
                        text: parent.modelData
                        color: page.activePreset === parent.modelData ? Theme.text : Theme.textMuted
                        font.pixelSize: 12
                    }
                    MouseArea {
                        id: presetArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            layoutStore.preset = parent.modelData;
                            page.maximizedIndex = -1;
                        }
                    }
                    ToolTip {
                        visible: presetArea.containsMouse
                        delay: 500
                        x: (parent.width - width) / 2
                        y: parent.height + 6
                        contentItem: Text {
                            text: modelData === 1 ? qsTr("Single pane")
                                : qsTr("%1-pane grid").arg(modelData)
                            color: Theme.text; font.pixelSize: 11
                        }
                        background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                    }
                }
            }

            Item { Layout.fillWidth: true }

            ActionButton {
                text: qsTr("Save layout")
                implicitHeight: 26 // as the layout buttons
                font.pixelSize: 12
                enabled: page.camerasOnScreen.some((k) => k !== "")
                onClicked: layoutDialog.openNew(page.activePreset, page.camerasOnScreen)
            }

            // Full screen: the ⛶ in the top bar or F11 (one button, not two; #54).
        }

        Item {
            id: gridArea
            Layout.fillWidth: true
            Layout.fillHeight: true
            onWidthChanged: page.updateShape()
            onHeightChanged: page.updateShape()

            readonly property real cellWidth:
                (width - gap * (page.cols - 1)) / page.cols
            readonly property real cellHeight:
                (height - gap * (page.rows - 1)) / page.rows

            // Panes are placed by their assigned slot rather than by model order,
            // so a camera can sit in any cell. Positioning is explicit (not a
            // Grid) because the slot, not the child order, decides the cell.
            readonly property int gap: 4
            function slotX(slot) { return (slot % page.cols) * (cellWidth + gap); }
            function slotY(slot) { return Math.floor(slot / page.cols) * (cellHeight + gap); }

            // Empty slots: drawn under the camera panes so they are drop targets
            // for the cells no camera occupies.
            Repeater {
                model: page.cellCount
                LivePane {
                    required property int index
                    visible: page.maximizedIndex === -1 && (index >= page.preset || page.rowAt(index) < 0)
                    width: gridArea.cellWidth
                    height: gridArea.cellHeight
                    x: gridArea.slotX(index)
                    y: gridArea.slotY(index)
                    paneIndex: index
                    deviceRow: -1
                    onCameraDropped: (pane, row) => page.dropOnCell(pane, row)
                }
            }

            // Device-backed panes (model gives live name/status/caps updates).
            Repeater {
                id: devicePanes
                model: Devices
                LivePane {
                    id: pane
                    required property int index
                    required property string name
                    required property bool hasPtz
                    required property bool hasZoom
                    required property bool hasAudio
                    required property bool hasSiren
                    required property bool hasLight
                    required property bool lightOn
                    required property string lightType
                    required property bool hasTalk
                    required property bool hasBattery
                    required property bool isStandalone
                    required property bool noVideo
                    required property bool privacyOn
                    required property int rotationOverride
                    required property bool online

                    readonly property int slot: page.paneOfRow(index)
                    // A pane on its way out has index -1, like "none maximized": without
                    // the check it asked for the HD stream as its camera reconnected.
                    readonly property bool isMaximized: index >= 0 && page.maximizedIndex === index
                    Connections {
                        target: page
                        function onPtzRequested(row, lens, tab) {
                            if (row !== pane.index || (lens === 1 && page.isSplit(row)))
                                return;
                            pane.steerLens(lens);
                            pane.openPtz(tab);
                        }
                    }

                    // A maximized pane shows even when its slot is beyond the grid
                    // preset (e.g. camera 5 clicked while in the 4-grid).
                    inLayout: isMaximized ||
                              (page.maximizedIndex === -1 && slot >= 0 && slot < page.preset)
                    visible: inLayout
                    keepInBackground: page.keepStreams
                    windowExposed: page.windowExposed
                    shownInLayout: page.layoutPlaying(index)
                    width: isMaximized ? gridArea.width : gridArea.cellWidth
                    height: isMaximized ? gridArea.height : gridArea.cellHeight
                    x: isMaximized || slot < 0 ? 0 : gridArea.slotX(slot)
                    y: isMaximized || slot < 0 ? 0 : gridArea.slotY(slot)
                    paneIndex: slot
                    deviceRow: index
                    statusBubbleRoom: isMaximized || page.preset <= 2
                    label: name
                    viewRotation: rotationOverride
                    selected: page.selectedIndex === index
                    pageActive: page.active && page.visible
                    // Sub-stream in the grid, main stream when maximized (DESIGN §5.7)
                    // — unless the user picked otherwise for this camera before.
                    forceMain: isMaximized
                    qualityBig: isMaximized || (page.hdFewPanes && page.preset === 1)
                    fewPaneMain: page.hdFewPanes && page.preset <= 2
                    fewPaneSizeGate: page.preset === 2
                    mainAllowed: isMaximized || page.preset <= 2
                    deviceOnline: online
                    qualityFor: (big) => page.savedQuality(index, big)
                    onQualityChosen: (big, main) => page.rememberQuality(index, big, main)
                    capPtz: hasPtz
                    capZoom: hasZoom
                    capAudio: hasAudio
                    capSiren: hasSiren
                    capLight: hasLight
                    lightOn: lightOn
                    lightType: lightType
                    capTalk: hasTalk
                    capBattery: hasBattery
                    capNoVideo: noVideo
                    inPrivacy: privacyOn
                    onSettingsRequested: (row) => page.openSettings(row)
                    onToastRequested: (message) => page.toastRequested(message)
                    standalone: isStandalone
                    lensCount: page.lensCounts[index] || 1
                    dualMode: page.lensModeOf(index)
                    onDualModeChosen: (row, mode) => page.setLensMode(row, mode)
                    audioOn: page.audioIndex === index
                    // idx is the device row: maximizedIndex/selectedIndex track
                    // cameras, not cells, so they survive a rearrange.
                    onToggleMaximize: (idx) => {
                        page.maximizedIndex = page.maximizedIndex === idx ? -1 : idx;
                    }
                    onClicked: (idx) => page.selectedIndex = idx
                    pinpoint: !!page.pinpointRows[index]
                    pinpointLens: page.pinpointLenses[index] !== undefined ? page.pinpointLenses[index] : -1
                    onPinpointToggled: (row, on) => page.setPinpoint(row, on)
                    onAudioToggled: (idx) => page.setAudio(page.audioIndex === idx ? -1 : idx)
                    onPopOut: (row, lbl) => page.popOut(row, lbl)
                    onCameraDropped: (targetPane, row) => page.assignPane(targetPane, row)

                    // Slide to the new cell so a swap reads as movement rather
                    // than two panes blinking into each other's places.
                    Behavior on x {
                        enabled: !pane.isMaximized
                        NumberAnimation { duration: 130; easing.type: Easing.OutCubic }
                    }
                    Behavior on y {
                        enabled: !pane.isMaximized
                        NumberAnimation { duration: 130; easing.type: Easing.OutCubic }
                    }
                }
            }

            // A dual-lens camera's second lens in a pane of its own ("Separate
            // panes" in its lens menu). Only the video controls apply here;
            // the camera's own buttons (light, siren, talk) stay on its pane.
            // Built only while its camera is split: most cameras have one lens,
            // and a full pane per camera doubled the grid's start-up cost.
            Repeater {
                id: lensPanes
                model: Devices
                Loader {
                    id: lensSlot
                    required property int index
                    required property string name
                    required property int rotationOverride
                    required property bool hasPtz
                    required property bool hasZoom
                    required property bool privacyOn
                    required property bool online
                    active: page.isSplit(index)
                    sourceComponent: Component {
                        LivePane {
                            id: lensPane
                            readonly property int index: lensSlot.index
                            readonly property string name: lensSlot.name
                            readonly property int rotationOverride: lensSlot.rotationOverride
                            readonly property bool hasPtz: lensSlot.hasPtz
                            readonly property bool hasZoom: lensSlot.hasZoom
                            readonly property bool privacyOn: lensSlot.privacyOn
                            readonly property bool online: lensSlot.online

                            readonly property bool split: page.isSplit(index)
                            readonly property int slot: split ? page.paneOfRow(page.lens2 + index) : -1
                            readonly property bool isMaximized: split && page.maximizedIndex === page.lens2 + index

                            inLayout: isMaximized ||
                                      (split && page.maximizedIndex === -1 && slot >= 0 && slot < page.preset)
                            visible: inLayout
                            keepInBackground: page.keepStreams
                            windowExposed: page.windowExposed
                            shownInLayout: page.layoutPlaying(index)
                            width: isMaximized ? gridArea.width : gridArea.cellWidth
                            height: isMaximized ? gridArea.height : gridArea.cellHeight
                            x: isMaximized || slot < 0 ? 0 : gridArea.slotX(slot)
                            y: isMaximized || slot < 0 ? 0 : gridArea.slotY(slot)
                            paneIndex: slot
                            // No stream at all unless this camera is split.
                            deviceRow: split ? index : -1
                            fixedLens: 1
                            inPrivacy: privacyOn
                            onSettingsRequested: (row) => page.openSettings(row)
                            onToastRequested: (message) => page.toastRequested(message)
                            capPtz: hasPtz
                            capZoom: hasZoom
                            lensCount: page.lensCounts[index] || 1
                            dualMode: page.lensModeOf(index)
                            onDualModeChosen: (row, mode) => page.setLensMode(row, mode)
                            label: name
                            viewRotation: rotationOverride
                            selected: page.selectedIndex === page.lens2 + index
                            pageActive: page.active && page.visible
                            forceMain: isMaximized
                            qualityBig: isMaximized || (page.hdFewPanes && page.preset === 1)
                            fewPaneMain: page.hdFewPanes && page.preset <= 2
                            fewPaneSizeGate: page.preset === 2
                            mainAllowed: isMaximized || page.preset <= 2
                            deviceOnline: online
                            qualityFor: (big) => page.savedQuality(index, big)
                            onQualityChosen: (big, main) => page.rememberQuality(index, big, main)
                            onToggleMaximize: (idx) => {
                                page.maximizedIndex = page.maximizedIndex === idx ? -1 : idx;
                            }
                            onClicked: (idx) => page.selectedIndex = idx
                            pinpoint: !!page.pinpointRows[index]
                            pinpointLens: page.pinpointLenses[index] !== undefined ? page.pinpointLenses[index] : -1
                            onPinpointToggled: (row, on) => page.setPinpoint(row, on)
                            onCameraDropped: (targetPane, row) => page.assignPane(targetPane, row)
                            Connections {
                                target: page
                                function onPtzRequested(row, lens, tab) {
                                    if (row === lensPane.index && lens === 1)
                                        lensPane.openPtz(tab);
                                }
                            }

                            Behavior on x {
                                enabled: !lensPane.isMaximized
                                NumberAnimation { duration: 130; easing.type: Easing.OutCubic }
                            }
                            Behavior on y {
                                enabled: !lensPane.isMaximized
                                NumberAnimation { duration: 130; easing.type: Easing.OutCubic }
                            }
                        }
                    }
                }
            }
        }
    }
}
