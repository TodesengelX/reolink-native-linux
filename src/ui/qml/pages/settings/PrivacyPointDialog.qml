import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The Privacy Mode point. Home: the point's picture ("Current Point",
// exported by its image name) when one is set, "Set Privacy Mode Point" and
// the matching tip; Edit + Delete when set ("Are you sure you want to clear
// the current privacy mode point?" -> the point with mode false), else
// Settings. Edit: the live picture and rocker (8 directions when the camera's
// PTZ has diagonals, else 4); this editor shows a camera snapshot, refreshed
// after a move. Save snaps, reads the position, uploads the picture and sets
// the point (DeviceManager::savePrivacyPosition), then toasts "Point set
// successfully." and goes back; Cancel after a move asks "You have changes
// that aren't saved. Leave anyway?".
AppDialog {
    id: dlg
    width: Math.min(760, (Overlay.overlay ? Overlay.overlay.width : 760) - 80)
    closePolicy: Popup.CloseOnEscape

    property int deviceRow: -1
    property var pm: null
    property var cam: ({})
    property bool editing: false
    property bool moved: false
    property bool busy: false
    property string pointImage: ""
    property string snapshotPath: ""
    property real imgAspect: 16 / 9
    readonly property bool hasPoint: pm !== null && pm.mode === true

    title: qsTr("Point Settings")

    function openFor(row, cfg) {
        deviceRow = row;
        pm = cfg;
        cam = Devices.cameraInfo(row);
        editing = false;
        moved = false;
        busy = false;
        pointImage = "";
        snapshotPath = "";
        open();
        loadPointImage();
    }
    function loadPointImage() {
        if (hasPoint)
            Devices.fetchPrivacyPositionImage(deviceRow, "privacyPositionImage");
    }
    function startEdit() {
        editing = true;
        moved = false;
        snapshotPath = "";
        Devices.snapshot(deviceRow);
    }
    function leaveEdit() {
        editing = false;
        moved = false;
    }

    Timer { id: snapTimer; interval: 1500; onTriggered: if (dlg.visible && dlg.editing) Devices.snapshot(dlg.deviceRow) }

    Connections {
        target: Devices
        function onSnapshotSaved(row, path) { if (row === dlg.deviceRow && dlg.editing) dlg.snapshotPath = path; }
        function onPrivacyPositionImageReady(row, path) {
            if (row === dlg.deviceRow && path !== "")
                dlg.pointImage = "file://" + path + "?" + Date.now();
        }
        function onPrivacyPositionSaved(row, ok) {
            if (row !== dlg.deviceRow || !dlg.busy)
                return;
            dlg.busy = false;
            if (!ok) {
                page.toastRequested(qsTr("Operation failed. Please try again."));
                return;
            }
            page.toastRequested(qsTr("Point set successfully."));
            dlg.pointImage = "file://" + Devices.privacyPositionImagePath(row) + "?" + Date.now();
            dlg.leaveEdit();
            Devices.fetchFeature(row, "privacyMode");
        }
        function onFeatureLoaded(row, name, value, supported) {
            if (row === dlg.deviceRow && name === "privacyMode" && supported && dlg.visible)
                dlg.pm = value;
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== dlg.deviceRow || command !== "feature:privacyModePosition" || !dlg.busy)
                return;
            dlg.busy = false;
            page.toastRequested(ok ? qsTr("Point set successfully.") : qsTr("Operation failed. Please try again."));
            if (ok) {
                dlg.pointImage = "";
                Devices.fetchFeature(row, "privacyMode");
            }
        }
    }

    ConfirmDialog {
        id: ask
        onConfirmed: (payload) => {
            if (payload === "clear") {
                dlg.busy = true;
                Devices.writeFeature(dlg.deviceRow, "privacyModePosition", Object.assign({}, dlg.pm, { "mode": false }));
            } else if (payload === "exit") {
                dlg.leaveEdit();
            }
        }
    }

    // ---- Home ----
    ColumnLayout {
        anchors.fill: parent
        visible: !dlg.editing
        spacing: Theme.spacing
        Text {
            visible: dlg.hasPoint
            text: qsTr("Current Point"); color: Theme.text; font.pixelSize: 13
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(width * 0.6376811594202898)
            color: Theme.paneBackground
            border.color: Theme.border
            radius: Theme.radius
            clip: true
            Image {
                anchors.fill: parent
                fillMode: Image.PreserveAspectFit
                cache: false
                visible: dlg.hasPoint
                source: dlg.hasPoint ? dlg.pointImage : ""
            }
            Text {
                anchors.centerIn: parent
                visible: !dlg.hasPoint || dlg.pointImage === ""
                text: dlg.hasPoint ? qsTr("Loading camera image…") : qsTr("Set Privacy Mode Point")
                color: Theme.textMuted; font.pixelSize: 12
            }
        }
        Text {
            text: qsTr("Set Privacy Mode Point"); color: Theme.text; font.pixelSize: 14; font.bold: true
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            color: Theme.textMuted; font.pixelSize: 12
            text: dlg.hasPoint ? qsTr("Turn the camera to where it should look in Privacy Mode.")
                               : qsTr("There's no Privacy Mode point yet, so the camera stays where it is. Use the button below to choose where it should look instead.")
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            ActionButton {
                visible: dlg.hasPoint
                text: qsTr("Delete"); danger: true
                enabled: !dlg.busy
                onClicked: {
                    ask.payload = "clear";
                    ask.title = qsTr("Remove the Privacy Mode point?");
                    ask.message = "";
                    ask.confirmLabel = qsTr("Confirm");
                    ask.calm = false;
                    ask.open();
                }
            }
            Item { Layout.fillWidth: true }
            BusyIndicator { running: dlg.busy; visible: running; implicitWidth: 24; implicitHeight: 24 }
            ActionButton { text: qsTr("Close"); onClicked: dlg.close() }
            ActionButton {
                text: dlg.hasPoint ? qsTr("Edit") : qsTr("Settings"); primary: true
                enabled: !dlg.busy
                onClicked: dlg.startEdit()
            }
        }
    }

    // ---- Edit ----
    ColumnLayout {
        anchors.fill: parent
        visible: dlg.editing
        spacing: Theme.spacing
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing * 2
            Rectangle {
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
            }
            ColumnLayout {
                Layout.preferredWidth: 220
                Layout.alignment: Qt.AlignTop
                spacing: Theme.spacing
                Text {
                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("Set Privacy Mode Point"); color: Theme.text; font.pixelSize: 13; font.bold: true
                }
                PtzPad {
                    Layout.alignment: Qt.AlignHCenter
                    deviceRow: dlg.deviceRow
                    // always a 4- or 8-way rocker.
                    direction: -1
                    diagonal: dlg.cam.capPtzDiagonal !== false
                    enabled: !dlg.busy
                    onMoved: { dlg.moved = true; snapTimer.restart(); }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            Text {
                Layout.fillWidth: true
                text: dlg.busy ? qsTr("Saving…") : ""
                color: Theme.textMuted; font.pixelSize: 12
            }
            BusyIndicator { running: dlg.busy; visible: running; implicitWidth: 24; implicitHeight: 24 }
            ActionButton {
                text: qsTr("Cancel")
                enabled: !dlg.busy
                onClicked: {
                    if (!dlg.moved) { dlg.leaveEdit(); return; }
                    ask.payload = "exit";
                    ask.title = qsTr("You have changes that aren't saved. Leave anyway?");
                    ask.message = "";
                    ask.confirmLabel = qsTr("Exit");
                    ask.calm = true;
                    ask.open();
                }
            }
            ActionButton {
                text: qsTr("Save"); primary: true
                enabled: !dlg.busy
                onClicked: {
                    dlg.busy = true;
                    Devices.savePrivacyPosition(dlg.deviceRow, dlg.pm && dlg.pm.range ? dlg.pm.range.snapSubStream === true : false);
                }
            }
        }
    }
}
