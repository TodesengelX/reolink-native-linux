import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The live grid: 1/4/6/9/12/16 presets, double-click a pane to maximize/restore,
// fullscreen hides all chrome (handled by Main).
Item {
    id: page

    property bool fullscreen: false
    property bool active: true      // true only while Live View is the shown page
    // Behind a tab that doesn't need the NVR's stream sessions: keep streaming.
    property bool keepStreams: false
    signal fullscreenToggled()
    signal popOut(int deviceRow, string label)

    property int preset: layoutStore.preset
    property int maximizedIndex: -1
    property int selectedIndex: -1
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
    // Column/row counts per preset. 6 is 3x2; 12 is 3x4.
    readonly property int cols: preset === 1 ? 1 : preset === 4 ? 2 : (preset === 6 || preset === 9 || preset === 12) ? 3 : 4
    readonly property int rows: preset === 1 ? 1 : (preset === 4 || preset === 6) ? 2 : preset === 9 ? 3 : 4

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
        if (pane < 0 || pane >= maxPanes || row < 0 || row >= Devices.count)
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
            if (r < 0 || r >= Devices.count || seen[r])
                r = -1;
            else
                seen[r] = true;
            s.push(r);
        }
        var free = [];
        for (var d = 0; d < Devices.count; ++d)
            if (!seen[d]) free.push(d);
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
    }

    // Audio follows a camera, not a row: rows are rebuilt at start-up and when
    // an NVR reconnects, so the saved camera is re-applied when its row appears.
    // The one camera on screen in single view (the 1-camera layout, or a
    // maximized camera); -1 in a multi-camera grid. With sound on, switching
    // that camera takes the sound along: the camera you were listening to is
    // no longer on screen.
    readonly property int singleViewRow: maximizedIndex >= 0 ? maximizedIndex
                                        : (preset === 1 ? rowAt(0) : -1)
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
        var c = r >= 0 ? Devices.cameraInfo(r) : null;
        return c && c.hostId !== undefined ? c.hostId + ":" + c.channel : "-";
    }
    function applyWanted() {
        var byKey = ({});
        for (var r = 0; r < Devices.count; ++r) {
            var k = keyOfRow(r);
            if (k !== "-")
                byKey[k] = r;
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
            if (page.maximizedIndex > last)
                page.maximizedIndex -= removed;
            else if (page.maximizedIndex >= first)
                page.maximizedIndex = -1;
            if (page.selectedIndex > last)
                page.selectedIndex -= removed;
            else if (page.selectedIndex >= first)
                page.selectedIndex = -1;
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
                model: [1, 4, 6, 9, 12, 16]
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

            Rectangle {
                width: 34
                height: 26
                radius: Theme.radius
                color: fsArea.containsMouse ? Theme.surfaceAlt : Theme.surface
                border.color: Theme.border
                Text {
                    anchors.centerIn: parent
                    text: "⛶"
                    color: Theme.textMuted
                    font.pixelSize: 13
                }
                MouseArea {
                    id: fsArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: page.fullscreenToggled()
                }
                ToolTip {
                    visible: fsArea.containsMouse
                    delay: 500
                    x: (parent.width - width) / 2
                    y: parent.height + 6
                    contentItem: Text { text: qsTr("Fullscreen (F11)"); color: Theme.text; font.pixelSize: 11 }
                    background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                }
            }
        }

        Item {
            id: gridArea
            Layout.fillWidth: true
            Layout.fillHeight: true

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
                model: page.preset
                LivePane {
                    required property int index
                    visible: page.maximizedIndex === -1 && page.rowAt(index) < 0
                    width: gridArea.cellWidth
                    height: gridArea.cellHeight
                    x: gridArea.slotX(index)
                    y: gridArea.slotY(index)
                    paneIndex: index
                    deviceRow: -1
                    onCameraDropped: (pane, row) => page.assignPane(pane, row)
                }
            }

            // Device-backed panes (model gives live name/status/caps updates).
            Repeater {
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
                    required property int rotationOverride

                    readonly property int slot: page.paneOfRow(index)
                    readonly property bool isMaximized: page.maximizedIndex === index

                    // A maximized pane shows even when its slot is beyond the grid
                    // preset (e.g. camera 5 clicked while in the 4-grid).
                    inLayout: isMaximized ||
                              (page.maximizedIndex === -1 && slot >= 0 && slot < page.preset)
                    visible: inLayout
                    keepInBackground: page.keepStreams
                    width: isMaximized ? gridArea.width : gridArea.cellWidth
                    height: isMaximized ? gridArea.height : gridArea.cellHeight
                    x: isMaximized || slot < 0 ? 0 : gridArea.slotX(slot)
                    y: isMaximized || slot < 0 ? 0 : gridArea.slotY(slot)
                    paneIndex: slot
                    deviceRow: index
                    label: name
                    viewRotation: rotationOverride
                    selected: page.selectedIndex === index
                    pageActive: page.active && page.visible
                    // Sub-stream in the grid, main stream when maximized (DESIGN §5.7)
                    // — unless the user picked otherwise for this camera before.
                    forceMain: isMaximized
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
                    audioOn: page.audioIndex === index
                    // idx is the device row: maximizedIndex/selectedIndex track
                    // cameras, not cells, so they survive a rearrange.
                    onToggleMaximize: (idx) => {
                        page.maximizedIndex = page.maximizedIndex === idx ? -1 : idx;
                    }
                    onClicked: (idx) => page.selectedIndex = idx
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
        }
    }
}
