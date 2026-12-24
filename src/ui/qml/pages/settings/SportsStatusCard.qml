import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "../../components/TimeText.js" as TimeText

// "Preparing…" during the countdown, else "Sports Mode Enabled" with the time
// since startTime, the stream's resolution / bitrate / frame rate, and Stop
// Recording for the super user while recording (confirm, enable 0, the
// one-time "How to View Recordings" notice, the saved toast).
SettingsCard {
    id: sc
    property var status: ({})
    readonly property var cfg: page.feat("sportRecord")
    readonly property var cur: cfg && cfg.current ? cfg.current : null
    readonly property bool recording: status.status === 1
    readonly property bool countingDown: status.status === 2
    readonly property bool canStop: recording && (page.userRole === "" || page.userRole === "psd-super")
    property bool stopping: false
    property double now: Date.now()
    title: countingDown ? qsTr("Preparing Sports Recording...") : qsTr("Sports Mode Enabled")
    description: recording ? qsTr("Recording for %1").arg(elapsed()) : ""

    Timer { interval: 1000; repeat: true; running: sc.recording && sc.visible; onTriggered: sc.now = Date.now() }
    function elapsed() { return TimeText.clock(Math.floor(now / 1000) - (status.startTime || 0)); }
    Settings { id: seen; category: "sportsMode"; property bool stopGuideShown: false }

    InfoRow { visible: sc.cur !== null; label: qsTr("Resolution"); value: sc.cur ? sc.cur.width + "*" + sc.cur.height : "" }
    InfoRow { visible: sc.cur !== null; label: qsTr("Bitrate"); value: sc.cur ? sc.cur.bitrate + " " + qsTr("Kbps") : "" }
    InfoRow { visible: sc.cur !== null; label: qsTr("Frame Rate"); value: sc.cur ? sc.cur.framerate + " " + qsTr("FPS") : "" }
    RowLayout {
        visible: sc.canStop
        Layout.fillWidth: true
        Item { Layout.fillWidth: true }
        ActionButton {
            danger: true
            text: qsTr("Stop Recording")
            enabled: !sc.stopping
            onClicked: stopConfirm.open()
        }
    }
    ConfirmDialog {
        id: stopConfirm
        title: qsTr("Exit Sports Mode?")
        message: qsTr("When you leave, the videos are stored on the camera.")
        confirmLabel: qsTr("Stop Recording")
        onConfirmed: {
            sc.stopping = true;
            Devices.writeFeature(page.deviceRow, "sportRecord", { "enable": false, "countdown": 0 });
        }
    }
    NoticeDialog {
        id: viewGuide
        title: qsTr("How to View Recordings")
        message: qsTr("These recordings are on the camera's own card, and the app can't play them. Put the card into a computer to watch them.")
    }
    Connections {
        target: Devices
        enabled: sc.stopping
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:sportRecord")
                return;
            sc.stopping = false;
            if (!ok)
                return;
            page.toastRequested(qsTr("The video is saved on this computer."));
            if (!seen.stopGuideShown) {
                seen.stopGuideShown = true;
                viewGuide.open();
            }
        }
    }
}
