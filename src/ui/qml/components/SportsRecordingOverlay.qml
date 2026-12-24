import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "TimeText.js" as TimeText

// During recording (status 1) the cell's timer (hh:mm:ss past an hour, from
// the report's startTime) sits top right; a click on it asks to stop or says
// the access is view-only. The first recording shows the how-to-stop tutorial
// once; a stop toasts "The video is saved on this computer." and shows the
// view-recordings guide once. isAdmin is the login's user level; ours
// Devices.isAdminAt.
Item {
    id: ov
    property int deviceRow: -1
    property bool watching: false
    property var status: ({})
    readonly property bool recording: status.valid === true && status.status === 1
    readonly property bool countingDown: status.valid === true && status.status === 2
    property double now: Date.now()
    property int countLeft: 0
    property bool stopping: false
    property string note: ""
    property int watchRow: -1

    function syncWatch() {
        var want = watching ? deviceRow : -1;
        if (want === watchRow)
            return;
        if (watchRow >= 0)
            Devices.sportWatchStatus(watchRow, false);
        watchRow = want;
        if (want >= 0)
            Devices.sportWatchStatus(want, true);
        status = want >= 0 ? Devices.sportStatus(want) : ({});
    }
    onWatchingChanged: syncWatch()
    onDeviceRowChanged: syncWatch()
    Component.onCompleted: syncWatch()
    Component.onDestruction: if (watchRow >= 0) Devices.sportWatchStatus(watchRow, false)
    onCountingDownChanged: if (countingDown) countLeft = Math.max(0, status.remainTime || 0)
    onRecordingChanged: {
        if (recording && Devices.isAdminAt(deviceRow) && !seen.tutorialShown) {
            seen.tutorialShown = true;
            tutorial.open();
        }
    }
    Settings { id: seen; category: "sportsMode"; property bool tutorialShown: false; property bool stopGuideShown: false }
    Connections {
        target: Devices
        enabled: ov.watchRow >= 0
        function onSportStatusChanged(row) {
            if (row !== ov.watchRow)
                return;
            ov.status = Devices.sportStatus(row);
            if (ov.countingDown)
                ov.countLeft = Math.max(0, ov.status.remainTime || 0);
        }
        function onSettingApplied(row, command, ok, error) {
            if (!ov.stopping || row !== ov.deviceRow || command !== "feature:sportRecord")
                return;
            ov.stopping = false;
            ov.note = ok ? qsTr("The video is saved on this computer.") : qsTr("Operation failed. Please try again.");
            noteTimer.restart();
            if (ok && !seen.stopGuideShown) {
                seen.stopGuideShown = true;
                viewGuide.open();
            }
        }
    }
    Timer {
        interval: 1000; repeat: true
        running: ov.recording || ov.countingDown
        onTriggered: { ov.now = Date.now(); if (ov.countingDown && ov.countLeft > 0) ov.countLeft--; }
    }
    Timer { id: noteTimer; interval: 2600; onTriggered: ov.note = "" }
    function elapsed() { return TimeText.clock(Math.floor(now / 1000) - (status.startTime || 0)); }

    // The countdown: a dimmed picture (argb 153,0,0,0) with the seconds left.
    Rectangle {
        anchors.fill: parent
        visible: ov.countingDown
        color: Qt.rgba(0, 0, 0, 0.6)
        Column {
            anchors.centerIn: parent
            spacing: 6
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: ov.countLeft > 0 ? ov.countLeft : ""
                color: "white"; font.pixelSize: Math.min(ov.height * 0.3, 120); font.bold: true
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Preparing Sports Recording...")
                color: "white"; font.pixelSize: 14
            }
        }
    }
    // The recording timer, top right.
    Rectangle {
        visible: ov.recording
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 8
        height: 26
        width: recRow.implicitWidth + 20
        radius: 13
        color: Qt.rgba(0, 0, 0, 0.6)
        Row {
            id: recRow
            anchors.centerIn: parent
            spacing: 6
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 8; height: 8; radius: 4; color: "#e53935"
                SequentialAnimation on opacity {
                    running: ov.recording; loops: Animation.Infinite
                    NumberAnimation { to: 0.25; duration: 700 }
                    NumberAnimation { to: 1; duration: 700 }
                }
            }
            Text { text: ov.elapsed(); color: "white"; font.pixelSize: 12; font.family: "monospace" }
        }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        TapHandler {
            onTapped: Devices.isAdminAt(ov.deviceRow) ? stopConfirm.open() : viewOnly.open()
        }
        ToolTip.visible: recHover.hovered
        ToolTip.text: qsTr("Sports Mode")
        HoverHandler { id: recHover }
    }
    Rectangle {
        visible: ov.note !== ""
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottomMargin: 16
        height: 28; radius: 14
        width: noteText.implicitWidth + 24
        color: Qt.rgba(0, 0, 0, 0.7)
        Text { id: noteText; anchors.centerIn: parent; text: ov.note; color: "white"; font.pixelSize: 12 }
    }

    ConfirmDialog {
        id: stopConfirm
        title: qsTr("Exit Sports Mode?")
        message: qsTr("When you leave, the videos are stored on the camera.")
        confirmLabel: qsTr("Stop Recording")
        onConfirmed: {
            ov.stopping = true;
            Devices.writeFeature(ov.deviceRow, "sportRecord", { "enable": false, "countdown": 0 });
        }
    }
    NoticeDialog {
        id: viewOnly
        title: qsTr("Sports Mode Enabled")
        message: qsTr("You have view-only access to Sports Mode. Only the device owner can stop recording.")
    }
    NoticeDialog {
        id: tutorial
        title: qsTr("Sports Mode")
        message: qsTr("To exit Sports Mode, click the recording icon in the top-right corner of the Live View screen, or go to Settings to stop recording.")
    }
    NoticeDialog {
        id: viewGuide
        title: qsTr("How to View Recordings")
        message: qsTr("These recordings are on the camera's own card, and the app can't play them. Put the card into a computer to watch them.")
    }
}
