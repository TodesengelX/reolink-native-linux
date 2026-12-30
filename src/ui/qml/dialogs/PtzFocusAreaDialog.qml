import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Global Focus, Center Focus or Area Focus, each with its description; Area
// Focus shows "Focus Area", "Drag to resize and reposition the focus area."
// and the preset's (or home's) picture, 16:9, with the area on it (the inside
// moves it, width and height stay within cmd 707's <range>, and the first
// time a drag hits a bound it says "Minimum focus area reached." / "Maximum
// focus area reached."). Leaving with changes asks "The content has changed.
// Do you need to save?" (or Area Focus with another rect).
// Devices.ptzFocusAreaLoad / ptzFocusAreaSave do the device side.
AppDialog {
    id: dlg
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 560) - 80)
    title: qsTr("Focus Mode")
    closePolicy: Popup.NoAutoClose
    keyCloses: true
    closeAction: () => dlg.tryClose()

    property int deviceRow: -1
    property string kind: "preset"   // "preset" | "guard"
    property int presetId: -1
    property string subject: ""      // the preset's name, or "Home position"
    property bool loading: false
    property bool loadFailed: false
    property bool saving: false
    property bool askSave: false
    property string error: ""
    property string notice: ""
    property string image: ""
    // As loaded (orig) and as edited: mode 0 global, 1 center, 2 area; the
    // rect in picture fractions; min / max bound its width and height.
    property var orig: ({ mode: 0, x: 0.4, y: 0.4, width: 0.2, height: 0.2 })
    property int mode: 0
    property real rx: 0.4
    property real ry: 0.4
    property real rw: 0.2
    property real rh: 0.2
    property real minSize: 0
    property real maxSize: 1
    // The bound notices show once per page.
    property bool shownMin: false
    property bool shownMax: false

    function openFor(row, k, id, label) {
        deviceRow = row;
        kind = k;
        presetId = id;
        subject = label;
        image = "";
        error = "";
        notice = "";
        askSave = false;
        saving = false;
        shownMin = false;
        shownMax = false;
        load();
        open();
    }
    function load() {
        loading = true;
        loadFailed = false;
        Devices.ptzFocusAreaLoad(deviceRow, kind, presetId);
    }
    function changed() {
        if (loading || loadFailed)
            return false;
        if (mode !== orig.mode)
            return true;
        return mode === 2 && (rx !== orig.x || ry !== orig.y || rw !== orig.width || rh !== orig.height);
    }
    function tryClose() {
        if (saving)
            return;
        if (changed()) {
            askSave = true;
            return;
        }
        close();
    }
    function save() {
        askSave = false;
        error = "";
        saving = true;
        Devices.ptzFocusAreaSave(deviceRow, kind, presetId, mode, rx, ry, rw, rh);
    }
    function clamp(v, lo, hi) { return Math.max(lo, Math.min(hi, v)); }
    function showNotice(text) {
        notice = text;
        noticeTimer.restart();
    }
    // A corner drag: the moved edges stay inside the picture, and width /
    // height within [minSize, maxSize].
    function dragCorner(left, top, s, dx, dy) {
        var right0 = s.x + s.width, bottom0 = s.y + s.height;
        var l = s.x, t = s.y, r = right0, b = bottom0;
        if (left)
            l = clamp(s.x + dx, Math.max(right0 - maxSize, 0), Math.min(right0 - minSize, 1));
        else
            r = clamp(right0 + dx, Math.max(s.x + minSize, 0), Math.min(s.x + maxSize, 1));
        if (top)
            t = clamp(s.y + dy, Math.max(bottom0 - maxSize, 0), Math.min(bottom0 - minSize, 1));
        else
            b = clamp(bottom0 + dy, Math.max(s.y + minSize, 0), Math.min(s.y + maxSize, 1));
        var w = clamp(r - l, minSize, maxSize), h = clamp(b - t, minSize, maxSize);
        var moved = w !== rw || h !== rh;
        rx = l; ry = t; rw = w; rh = h;
        if (!moved)
            return;
        if (!s.minHit && (w <= minSize || h <= minSize)) {
            s.minHit = true;
            if (!shownMin) {
                shownMin = true;
                showNotice(qsTr("Minimum focus area reached."));
            }
        }
        if (!s.maxHit && (w >= maxSize || h >= maxSize)) {
            s.maxHit = true;
            if (!shownMax) {
                shownMax = true;
                showNotice(qsTr("Maximum focus area reached."));
            }
        }
    }

    Timer { id: noticeTimer; interval: 2500; onTriggered: dlg.notice = "" }
    Shortcut { sequence: "Escape"; enabled: dlg.opened; onActivated: dlg.tryClose() }

    Connections {
        target: Devices
        function onPtzFocusAreaLoaded(row, k, id, state) {
            if (row !== dlg.deviceRow || k !== dlg.kind || id !== dlg.presetId || !dlg.opened)
                return;
            dlg.loading = false;
            if (!state.ok) {
                dlg.loadFailed = true;
                dlg.error = qsTr("Operation failed.");
                return;
            }
            dlg.orig = { mode: state.mode, x: state.x, y: state.y, width: state.width, height: state.height };
            dlg.mode = state.mode;
            dlg.minSize = dlg.clamp(state.min, 0, 1);
            dlg.maxSize = dlg.clamp(state.max, 0, 1);
            if (dlg.maxSize <= 0)
                dlg.maxSize = 1;
            dlg.rx = dlg.clamp(state.x, 0, 1);
            dlg.ry = dlg.clamp(state.y, 0, 1);
            dlg.rw = dlg.clamp(dlg.clamp(state.width, 0, 1), dlg.minSize, dlg.maxSize);
            dlg.rh = dlg.clamp(dlg.clamp(state.height, 0, 1), dlg.minSize, dlg.maxSize);
            dlg.image = state.image || "";
        }
        function onPtzCommandDone(row, command, ok, err) {
            if (row !== dlg.deviceRow || command !== "SetPtzFocusArea" || !dlg.saving)
                return;
            dlg.saving = false;
            if (ok)
                dlg.close();
            else
                dlg.error = qsTr("Operation failed.");
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacing

        Text {
            visible: dlg.subject !== ""
            text: dlg.subject
            color: Theme.textMuted
            font.pixelSize: 12
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        component ModeItem: Rectangle {
            id: item
            property int value: 0
            property string title: ""
            property string desc: ""
            readonly property bool selected: dlg.mode === value
            Layout.fillWidth: true
            implicitHeight: col.implicitHeight + 16
            radius: Theme.radius
            color: hov.hovered ? Theme.surfaceAlt : "transparent"
            border.color: selected ? Theme.accent : Theme.border
            opacity: dlg.loading || dlg.loadFailed ? 0.5 : 1
            Rectangle { // radio mark
                id: mark
                anchors.left: parent.left
                anchors.leftMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                width: 16; height: 16; radius: 8
                color: "transparent"
                border.color: item.selected ? Theme.accent : Theme.textMuted
                border.width: 2
                Rectangle {
                    anchors.centerIn: parent
                    visible: item.selected
                    width: 8; height: 8; radius: 4
                    color: Theme.accent
                }
            }
            ColumnLayout {
                id: col
                anchors.left: mark.right
                anchors.leftMargin: 10
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                Text { text: item.title; color: Theme.text; font.pixelSize: 13 }
                Text {
                    text: item.desc
                    color: Theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
            HoverHandler { id: hov; cursorShape: Qt.PointingHandCursor }
            TapHandler {
                enabled: !dlg.loading && !dlg.loadFailed && !dlg.saving
                onTapped: dlg.mode = item.value
            }
        }

        ModeItem {
            value: 0
            title: qsTr("Global Focus")
            desc: qsTr("Keeps the whole picture as sharp as possible.")
        }
        ModeItem {
            value: 1
            title: qsTr("Center Focus")
            desc: qsTr("Keeps the middle of the picture sharp.")
        }
        ModeItem {
            value: 2
            title: qsTr("Area Focus")
            desc: qsTr("Keeps the part you choose sharp.")
        }

        // Only for Area Focus.
        ColumnLayout {
            visible: dlg.mode === 2 && !dlg.loadFailed
            Layout.fillWidth: true
            spacing: 4
            Text { text: qsTr("Focus Area"); color: Theme.text; font.pixelSize: 13; font.bold: true }
            Text {
                text: qsTr("Drag the box to move it, or its edges to resize it.")
                color: Theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Rectangle {
                id: frame
                Layout.fillWidth: true
                Layout.preferredHeight: width * 9 / 16
                radius: Theme.radius
                color: Theme.paneBackground
                border.color: Theme.border
                clip: true
                Item {
                    id: stage
                    anchors.fill: parent
                    anchors.margins: 1
                    Image {
                        id: pic
                        anchors.fill: parent
                        fillMode: Image.Stretch
                        cache: false
                        asynchronous: true
                        source: dlg.image ? "file://" + dlg.image : ""
                    }
                    Text { // No picture on the device
                        anchors.centerIn: parent
                        visible: !dlg.loading && pic.status !== Image.Ready
                        text: qsTr("No picture")
                        color: Theme.textMuted
                        font.pixelSize: 12
                    }
                    Rectangle {
                        visible: !dlg.loading && pic.status !== Image.Ready
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 6
                        width: 26; height: 26; radius: 13
                        color: retryHover.hovered ? Theme.accent : "#cc0d141b"
                        Text { anchors.centerIn: parent; text: "↻"; color: Theme.text; font.pixelSize: 14 }
                        HoverHandler { id: retryHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: dlg.load() }
                    }
                    // The picture dimmed outside the area.
                    Rectangle { x: 0; y: 0; width: parent.width; height: area.y; color: "#80000000"; visible: !dlg.loading }
                    Rectangle {
                        x: 0; y: area.y + area.height; width: parent.width
                        height: parent.height - y; color: "#80000000"; visible: !dlg.loading
                    }
                    Rectangle { x: 0; y: area.y; width: area.x; height: area.height; color: "#80000000"; visible: !dlg.loading }
                    Rectangle {
                        x: area.x + area.width; y: area.y; width: parent.width - x
                        height: area.height; color: "#80000000"; visible: !dlg.loading
                    }
                    Rectangle {
                        id: area
                        visible: !dlg.loading
                        x: dlg.rx * stage.width
                        y: dlg.ry * stage.height
                        width: dlg.rw * stage.width
                        height: dlg.rh * stage.height
                        color: "transparent"
                        border.color: Theme.accent
                        border.width: 2
                        MouseArea { // the inside moves it
                            anchors.fill: parent
                            enabled: !dlg.saving
                            cursorShape: Qt.SizeAllCursor
                            preventStealing: true
                            property point start
                            property real x0
                            property real y0
                            onPressed: (m) => { start = mapToItem(stage, m.x, m.y); x0 = dlg.rx; y0 = dlg.ry; }
                            onPositionChanged: (m) => {
                                var p = mapToItem(stage, m.x, m.y);
                                dlg.rx = dlg.clamp(x0 + (p.x - start.x) / stage.width, 0, 1 - dlg.rw);
                                dlg.ry = dlg.clamp(y0 + (p.y - start.y) / stage.height, 0, 1 - dlg.rh);
                            }
                        }
                        component Corner: ResizeHandle {
                            id: corner
                            property bool atLeft: true
                            property bool atTop: true
                            property var s: ({})
                            area: stage
                            active: !dlg.saving
                            width: 14; height: 14; radius: 7
                            color: Theme.accent
                            x: (atLeft ? 0 : parent.width) - width / 2
                            y: (atTop ? 0 : parent.height) - height / 2
                            cursorShape: atLeft === atTop ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
                            onStarted: s = { x: dlg.rx, y: dlg.ry, width: dlg.rw, height: dlg.rh, minHit: false, maxHit: false }
                            onMoved: (dx, dy) => dlg.dragCorner(atLeft, atTop, s, dx / stage.width, dy / stage.height)
                        }
                        Corner { atLeft: true; atTop: true }
                        Corner { atLeft: true; atTop: false }
                        Corner { atLeft: false; atTop: true }
                        Corner { atLeft: false; atTop: false }
                    }
                    LoadingOverlay { busy: dlg.loading }
                }
            }
        }

        Item { // loading, before the area shows (not Area Focus)
            visible: dlg.loading && dlg.mode !== 2
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            LoadingOverlay { busy: parent.visible }
        }

        Text {
            visible: dlg.notice !== ""
            text: dlg.notice
            color: Theme.textSoft
            font.pixelSize: 12
        }
        Text {
            visible: dlg.error !== ""
            text: dlg.error
            color: Theme.dangerText
            font.pixelSize: 12
        }

        RowLayout {
            visible: dlg.askSave
            Layout.fillWidth: true
            spacing: Theme.spacing
            Text {
                text: qsTr("You changed something. Save it?")
                color: Theme.text
                font.pixelSize: 12
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing

            component TxtBtn: Rectangle {
                property string text: ""
                property color edge: Theme.border
                property bool on: true
                signal clicked()
                implicitWidth: lbl.implicitWidth + 24; implicitHeight: 32; radius: Theme.radius
                opacity: on ? 1 : 0.4
                color: h.hovered && on ? Theme.surfaceAlt : "transparent"
                border.color: edge
                Text { id: lbl; anchors.centerIn: parent; text: parent.text; color: Theme.text; font.pixelSize: 12 }
                HoverHandler { id: h }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: if (parent.on) parent.clicked() }
            }

            Item { Layout.fillWidth: true }
            Text {
                visible: dlg.saving
                text: qsTr("Saving…")
                color: Theme.textMuted
                font.pixelSize: 12
            }
            TxtBtn {
                text: dlg.askSave ? qsTr("Don't save") : qsTr("Cancel")
                on: !dlg.saving
                onClicked: dlg.askSave ? dlg.close() : dlg.tryClose()
            }
            TxtBtn {
                text: qsTr("Save")
                edge: Theme.accent
                on: !dlg.loading && !dlg.loadFailed && !dlg.saving
                onClicked: dlg.save()
            }
        }
    }
}
