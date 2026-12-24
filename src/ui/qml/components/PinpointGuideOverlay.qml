import QtCore
import QtQuick
import ReolinkApp

// One-time hint pages shown when pinpoint is switched on, and the
// "Auto-Calibration Required" confirmation when the camera's PT position
// calibration (cmd 834) says calibrated == 0.
// A page is marked shown once bound (app-wide), except the confirmation,
// which is marked only by Start. The pages are text only.
Rectangle {
    id: guide
    visible: false
    color: "#99000000"
    z: 40

    property string aimerName: ""   // the lens a click aims from (wide)
    property string aimedName: ""   // the PTZ lens
    property string mode: "legacy"  // "legacy" | "auto"
    property var queue: []
    property int index: 0
    readonly property string page: index < queue.length ? queue[index] : ""
    readonly property bool confirm: page === "pt_calibration" && mode === "auto"

    signal startAutoCalibration()
    signal later()
    signal completed()

    Settings {
        id: shown
        category: "pinpointGuide"
        property bool intro: false
        property bool zoom3d: false
        property bool ptCalibration: false
    }

    function isShown(p) {
        return p === "intro" ? shown.intro : p === "zoom_3d" ? shown.zoom3d : shown.ptCalibration;
    }
    function mark(p) {
        if (p === "intro") shown.intro = true;
        else if (p === "zoom_3d") shown.zoom3d = true;
        else shown.ptCalibration = true;
    }

    function show(ballSupports3D, guideMode, supportsAutoCalibration) {
        if (visible)
            return;
        mode = guideMode;
        var q = [];
        if (!isShown("intro")) q.push("intro");
        if (ballSupports3D && !isShown("zoom_3d")) q.push("zoom_3d");
        if (!supportsAutoCalibration && !isShown("pt_calibration")) q.push("pt_calibration");
        if (mode === "auto" && q.indexOf("pt_calibration") < 0) q.push("pt_calibration");
        queue = q;
        index = 0;
        if (q.length === 0) {
            completed();
            return;
        }
        visible = true;
        bind();
    }
    function bind() {
        if (!confirm)
            mark(page);
    }
    function dismiss() {
        visible = false;
        queue = [];
    }
    function next() {
        if (confirm) {
            mark("pt_calibration");
            dismiss();
            startAutoCalibration();
            return;
        }
        if (index < queue.length - 1) {
            index++;
            bind();
            return;
        }
        dismiss();
        completed();
    }

    MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; hoverEnabled: true; onWheel: (w) => w.accepted = true }

    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 300)
        spacing: 12

        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: "white"
            font.pixelSize: 13
            text: guide.page === "intro"
                  ? qsTr("Click a spot in the %1 view and the PTZ camera (%2 view) turns to it.")
                        .arg(guide.aimerName).arg(guide.aimedName)
                  : guide.page === "zoom_3d"
                    ? qsTr("Click anywhere in the %1 view to fine-tune the focus — the view centers where you click.")
                          .arg(guide.aimedName)
                    : guide.confirm
                      ? qsTr("The camera has to calibrate itself first. You can't steer it for about a minute. \nThe best time is right after mounting it. \nStart now?")
                      : qsTr("If the PTZ view doesn't follow your clicks accurately, go to 【%1 > %2】 to calibrate.")
                            .arg(qsTr("PTZ")).arg(qsTr("Calibrate"))
        }
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: 200; height: 40; radius: 8
            color: Theme.accent
            Text {
                anchors.centerIn: parent
                color: "white"
                font.pixelSize: 14
                font.bold: true
                text: guide.confirm ? qsTr("Start")
                      : guide.index < guide.queue.length - 1 ? qsTr("Next") : qsTr("Got it")
            }
            TapHandler { onTapped: guide.next() }
        }
        Text {
            visible: guide.confirm
            anchors.horizontalCenter: parent.horizontalCenter
            color: Theme.textMuted
            font.pixelSize: 14
            text: qsTr("Later")
            TapHandler { onTapped: { guide.dismiss(); guide.later(); } }
        }
    }
}
