import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// PTZ track privacy masks.
//  - Draw one rectangle; finishing it reads the camera's current
//    pan/tilt/zoom (cmd 433) into it. Cancel drops it; Apply saves mode
//    "track", clears the normal masks and writes the enabled track masks plus
//    the new one, named "Unnamed".
//  "No more can be added.".
//  - The list ("Display Mask") holds the enabled masks: clicking one turns
//    the camera to it (cmd 545); Rename (OK disabled when empty) and Delete
//    write the whole list again. Drawn on the live picture; this editor uses
//    a camera snapshot, refreshed after the PTZ controls or a list click move
//    the camera.
AppDialog {
    id: dlg
    width: Math.min(1100, (Overlay.overlay ? Overlay.overlay.width : 1100) - 80)
    closePolicy: Popup.CloseOnEscape

    readonly property int nameMax: 31
    property int deviceRow: -1
    property bool isAdmin: false
    property var cam: ({})
    // The camera's valid track masks, each as parseShelter gives it; the list
    // shows the enabled ones.
    property var masks: []
    property int maxNum: 0
    property string snapshotPath: ""
    property real imgAspect: 16 / 9
    // The rectangle being drawn: {x, y, w, h} plus pPos/tPos/zPos once read.
    property var pending: null
    property bool locating: false
    property bool busy: false
    property string notice: ""
    property int renameIdx: -1
    readonly property int enabledCount: masks.filter(function (m) { return Number(m.enable) !== 0; }).length
    readonly property bool full: enabledCount >= maxNum

    title: qsTr("Privacy Mask")

    function openFor(row, cfg, admin) {
        deviceRow = row;
        isAdmin = admin === true;
        cam = Devices.cameraInfo(row);
        take(cfg);
        pending = null;
        locating = false;
        busy = false;
        notice = "";
        renameIdx = -1;
        snapshotPath = "";
        imgAspect = 16 / 9;
        open();
        Devices.snapshot(row);
    }
    function take(cfg) {
        var src = cfg && cfg.trackMasks ? cfg.trackMasks : [];
        masks = src.filter(function (m) { return m.valid !== false; });
        maxNum = cfg && cfg.maxTrackNum > 0 ? cfg.maxTrackNum : 0;
    }
    function say(text) { notice = text; noticeTimer.restart(); }
    function refreshSoon(ms) { snapTimer.interval = ms; snapTimer.restart(); }
    function write(list) {
        busy = true;
        Devices.writeFeature(deviceRow, "privacyMask",
                             { "mode": "track", "masks": [], "trackMasks": list,
                               "refW": Math.round(stage.width), "refH": Math.round(stage.height) });
    }
    function apply() {
        if (!pending || pending.pPos === undefined)
            return;
        var list = masks.filter(function (m) { return Number(m.enable) !== 0; });
        list.push({ name: qsTr("Unnamed"), enable: 1, x: pending.x, y: pending.y, w: pending.w, h: pending.h,
                    pPos: pending.pPos, tPos: pending.tPos, zPos: pending.zPos });
        write(list);
        pending = null;
    }
    function removeAt(i) {
        var list = masks.slice();
        list.splice(i, 1);
        write(list);
    }
    function renameAt(i, name) {
        var list = masks.slice();
        var m = Object.assign({}, list[i]);
        m.name = name;
        list[i] = m;
        write(list);
    }

    Timer { id: noticeTimer; interval: 3000; onTriggered: dlg.notice = "" }
    Timer { id: snapTimer; interval: 800; onTriggered: if (dlg.visible) Devices.snapshot(dlg.deviceRow) }

    Connections {
        target: Devices
        function onSnapshotSaved(row, path) { if (row === dlg.deviceRow) dlg.snapshotPath = path; }
        function onTrackMaskPositionLoaded(row, pos) {
            if (row !== dlg.deviceRow || !dlg.locating)
                return;
            dlg.locating = false;
            if (!dlg.pending)
                return;
            if (pos.pPos === undefined) {
                dlg.pending = null;
                dlg.say(qsTr("Operation failed."));
                return;
            }
            dlg.pending = Object.assign({}, dlg.pending, { pPos: pos.pPos, tPos: pos.tPos, zPos: pos.zPos });
        }
        function onTrackMaskMoved(row, ok) {
            if (row !== dlg.deviceRow)
                return;
            if (ok)
                dlg.refreshSoon(2500);
            else
                dlg.say(qsTr("Operation failed."));
        }
        function onFeatureLoaded(row, name, value, supported) {
            if (row === dlg.deviceRow && name === "privacyMask" && supported && dlg.visible)
                dlg.take(value);
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== dlg.deviceRow || command !== "feature:privacyMask" || !dlg.busy)
                return;
            dlg.busy = false;
            if (!ok)
                dlg.say(qsTr("Operation failed. Please try again."));
            else
                dlg.refreshSoon(600);
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: Theme.spacing * 2

        // ---- picture + drawing ----
        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            spacing: Theme.spacing

            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                color: Theme.textMuted; font.pixelSize: 12
                text: qsTr("Drag over the picture to cover something with a black box. There's room for %1.").arg(dlg.maxNum)
                      + " " + qsTr("Turn and zoom the camera to cover things in other directions too.")
                      + " " + qsTr("Choose a mask in the list to change or delete it.")
            }

            Rectangle {
                id: stage
                Layout.fillWidth: true
                Layout.preferredHeight: Math.round(width / dlg.imgAspect)
                color: Theme.paneBackground
                border.color: Theme.border
                clip: true

                Image {
                    anchors.fill: parent
                    fillMode: Image.Stretch
                    cache: false
                    source: dlg.snapshotPath ? ("file://" + dlg.snapshotPath) : ""
                    onStatusChanged: if (status === Image.Ready && sourceSize.width > 0)
                                         dlg.imgAspect = sourceSize.width / sourceSize.height
                }
                Text {
                    anchors.centerIn: parent
                    visible: dlg.snapshotPath === ""
                    text: qsTr("Loading camera image…")
                    color: Theme.textMuted; font.pixelSize: 12
                }
                Rectangle {
                    visible: dlg.pending !== null
                    x: dlg.pending ? dlg.pending.x * stage.width : 0
                    y: dlg.pending ? dlg.pending.y * stage.height : 0
                    width: dlg.pending ? dlg.pending.w * stage.width : 0
                    height: dlg.pending ? dlg.pending.h * stage.height : 0
                    color: "#d9000000"
                    border.width: 2; border.color: Theme.accent
                }
                Rectangle {
                    id: rubber
                    visible: false
                    color: "#66000000"
                    border.color: Theme.accent; border.width: 1
                }
                MouseArea {
                    anchors.fill: parent
                    enabled: !dlg.busy && dlg.isAdmin
                    property point start
                    property bool drawing: false
                    onPressed: (e) => {
                        if (dlg.full) {
                            drawing = false;
                            dlg.say(qsTr("No more can be added."));
                            return;
                        }
                        drawing = true;
                        start = Qt.point(e.x, e.y);
                        rubber.x = e.x; rubber.y = e.y; rubber.width = 0; rubber.height = 0;
                        rubber.visible = true;
                    }
                    onPositionChanged: (e) => {
                        if (!drawing) return;
                        var cx = Math.max(0, Math.min(width, e.x)), cy = Math.max(0, Math.min(height, e.y));
                        rubber.x = Math.min(start.x, cx); rubber.y = Math.min(start.y, cy);
                        rubber.width = Math.abs(cx - start.x); rubber.height = Math.abs(cy - start.y);
                    }
                    onReleased: {
                        if (!drawing) return;
                        drawing = false; rubber.visible = false;
                        if (rubber.width < 6 || rubber.height < 6) return;
                        dlg.pending = { x: rubber.x / width, y: rubber.y / height,
                                        w: rubber.width / width, h: rubber.height / height };
                        dlg.locating = true;
                        Devices.trackMaskPosition(dlg.deviceRow);
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing
                Text {
                    Layout.fillWidth: true
                    text: dlg.notice !== "" ? dlg.notice
                          : dlg.busy ? qsTr("Saving…")
                          : dlg.locating ? qsTr("Reading the camera position…")
                          : qsTr("%1 of %2").arg(dlg.enabledCount).arg(dlg.maxNum)
                    color: dlg.notice !== "" ? Theme.dangerText : Theme.textMuted
                    font.pixelSize: 12
                }
                TxtBtn { text: qsTr("Cancel"); visible: dlg.pending !== null; onClicked: dlg.pending = null }
                TxtBtn {
                    text: qsTr("Apply"); edge: Theme.accent
                    visible: dlg.pending !== null
                    active: !dlg.locating && !dlg.busy && dlg.pending !== null && dlg.pending.pPos !== undefined
                    onClicked: dlg.apply()
                }
                TxtBtn { text: qsTr("Close"); visible: dlg.pending === null; onClicked: dlg.close() }
            }
        }

        // ---- PTZ controls + mask list ----
        ColumnLayout {
            Layout.preferredWidth: 300
            Layout.maximumWidth: 300
            Layout.fillHeight: true
            spacing: Theme.spacing

            PtzPad {
                Layout.alignment: Qt.AlignHCenter
                visible: dlg.cam.capPtz === true
                deviceRow: dlg.deviceRow
                direction: dlg.cam.ptzDirection !== undefined ? dlg.cam.ptzDirection : -1
                diagonal: dlg.cam.capPtzDiagonal !== false
                onMoved: dlg.refreshSoon(1500)
            }
            RowLayout {
                Layout.alignment: Qt.AlignHCenter
                visible: dlg.cam.capZoom === true
                spacing: Theme.spacing
                HoldBtn { glyph: "−"; op: "ZoomDec" }
                Text { text: qsTr("Zoom"); color: Theme.text; font.pixelSize: 12 }
                HoldBtn { glyph: "+"; op: "ZoomInc" }
            }

            Text { text: qsTr("Display Mask"); color: Theme.text; font.pixelSize: 13; font.bold: true }
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 160
                color: Theme.paneBackground
                border.color: Theme.border
                radius: Theme.radius
                Text {
                    anchors.centerIn: parent
                    visible: dlg.enabledCount === 0
                    text: qsTr("No Masked Zones")
                    color: Theme.textMuted; font.pixelSize: 12
                }
                ListView {
                    anchors.fill: parent
                    anchors.margins: 4
                    clip: true
                    model: dlg.masks
                    spacing: 2
                    delegate: Rectangle {
                        required property var modelData
                        required property int index
                        width: ListView.view.width
                        height: Number(modelData.enable) !== 0 ? 36 : 0
                        visible: height > 0
                        radius: Theme.radius
                        color: rowHover.hovered ? Theme.surfaceAlt : "transparent"
                        HoverHandler { id: rowHover }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8; anchors.rightMargin: 4
                            Text {
                                Layout.fillWidth: true
                                text: modelData.name
                                elide: Text.ElideRight
                                color: Theme.text; font.pixelSize: 12
                                TapHandler {
                                    onTapped: Devices.trackMaskMoveTo(dlg.deviceRow, modelData)
                                }
                                ToolTip.visible: nameHover.hovered
                                ToolTip.text: qsTr("Turn the camera to this mask")
                                HoverHandler { id: nameHover; cursorShape: Qt.PointingHandCursor }
                            }
                            TxtBtn { text: qsTr("Rename"); active: !dlg.busy && dlg.isAdmin
                                onClicked: { dlg.renameIdx = index; renameField.text = modelData.name; renameDlg.open(); } }
                            TxtBtn { text: qsTr("Delete"); active: !dlg.busy && dlg.isAdmin; onClicked: dlg.removeAt(index) }
                        }
                    }
                }
            }
        }
    }

    component TxtBtn: Rectangle {
        property string text: ""
        property color edge: Theme.border
        property bool active: true
        signal clicked()
        opacity: active ? 1 : 0.4
        implicitWidth: lbl.implicitWidth + 20; implicitHeight: 28; radius: Theme.radius
        color: h.hovered && active ? Theme.surfaceAlt : "transparent"
        border.color: edge
        Text { id: lbl; anchors.centerIn: parent; text: parent.text; color: Theme.text; font.pixelSize: 12 }
        HoverHandler { id: h }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: if (parent.active) parent.clicked() }
    }
    component HoldBtn: Rectangle {
        id: hb
        property string glyph: ""
        property string op: ""
        implicitWidth: 30; implicitHeight: 30; radius: 15
        color: ma.pressed ? Theme.accentDim : (ma.containsMouse ? Theme.border : Theme.surfaceAlt)
        border.color: ma.containsMouse ? Theme.accent : Theme.border
        Text { anchors.centerIn: parent; text: hb.glyph; color: Theme.text; font.pixelSize: 16 }
        MouseArea {
            id: ma
            anchors.fill: parent
            hoverEnabled: true
            preventStealing: true
            onPressed: Devices.ptzMove(dlg.deviceRow, hb.op, 32)
            onReleased: { Devices.ptzStop(dlg.deviceRow); dlg.refreshSoon(800); }
            onCanceled: { Devices.ptzStop(dlg.deviceRow); dlg.refreshSoon(800); }
        }
    }

    AppDialog {
        id: renameDlg
        form: true
        initialFocus: renameField
        width: 360
        header: Text {
            text: qsTr("Rename")
            color: Theme.text; font.pixelSize: 14; font.bold: true
            topPadding: 16; leftPadding: 16; rightPadding: 16
        }
        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacing
            TextField {
                id: renameField
                Layout.fillWidth: true
                maximumLength: dlg.nameMax
                placeholderText: qsTr("Enter a name")
                color: Theme.text
                background: Rectangle { color: Theme.paneBackground; border.color: Theme.border; radius: Theme.radius }
                onAccepted: if (text.length > 0) { dlg.renameAt(dlg.renameIdx, text); renameDlg.close(); }
            }
            Text {
                text: qsTr("At most %1 characters").arg(dlg.nameMax)
                color: Theme.textMuted; font.pixelSize: 12
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                TxtBtn { text: qsTr("Cancel"); onClicked: renameDlg.close() }
                TxtBtn {
                    text: qsTr("OK"); edge: Theme.accent
                    active: renameField.text.length > 0
                    onClicked: { dlg.renameAt(dlg.renameIdx, renameField.text); renameDlg.close(); }
                }
            }
        }
    }
}
