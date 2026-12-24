import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// One entry per supported feature (value On / Off).
// - Cross-Camera Events, shown inline here: the switch (title "Cross-Camera
//   Events", description below it) writes {enable} (796); a failure toasts
//   "Operation failed. Please try again.", success keeps the new state and
//   re-reads (795); "Cameras that can take part": the channels set in
//   <chnbits> that the channel list knows, or "None".
// AlertTrainingDialog. Loading: the cross-camera cfg (795) when visible and
// the Alert Training overview (854) when supported, together; both offer
// Retry. Not ported: the intro page and poster and the "Which Reolink devices
// support this feature?" web link (Reolink's site).
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: sec
    spacing: Theme.spacing
    readonly property bool hasCross: page.hostGates !== null && page.hostGates.crossCamera === true
    readonly property bool hasTraining: page.hostGates !== null && page.hostGates.aiAlarmSample === true
    readonly property var cfg: page.feat("crossCameraTrack")
    readonly property var overview: page.feat("aiAlarmSample")
    readonly property var supportedRows: {
        if (!cfg) return [];
        var bits = Number(cfg.chnbits || 0);
        return Devices.rowsOfHost(page.camera.hostId).filter(function (r) {
            var ch = Devices.channelOf(r);
            return ch >= 0 && ch < 64 && Math.floor(bits / Math.pow(2, ch)) % 2 === 1;
        });
    }
    property bool busy: false
    // "loading", "ready", "checking", "storage" (no usable disk) or "error".
    property string state_: "loading"
    property var waiting: ({})
    property bool anyFailed: false

    function reload() {
        sec.state_ = "loading";
        sec.anyFailed = false;
        var w = {};
        if (sec.hasCross) w.crossCameraTrack = true;
        if (sec.hasTraining) w.aiAlarmSample = true;
        sec.waiting = w;
        if (sec.hasCross) page.readFeature(page.deviceRow, "crossCameraTrack");
        if (sec.hasTraining) page.readFeature(page.deviceRow, "aiAlarmSample");
        if (!sec.hasCross && !sec.hasTraining) sec.state_ = "ready";
    }
    Component.onCompleted: sec.reload()

    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.deviceRow) return;
            if (sec.state_ === "loading" && sec.waiting[name] === true) {
                var w = Object.assign({}, sec.waiting);
                delete w[name];
                sec.waiting = w;
                if (!supported) sec.anyFailed = true;
                if (Object.keys(w).length === 0) {
                    if (!sec.anyFailed) sec.state_ = "ready";
                    else { sec.state_ = "checking"; page.readFeature(page.deviceRow, "storage"); }
                }
            } else if (name === "storage" && sec.state_ === "checking") {
                var disks = supported && value && Array.isArray(value.hardDisk) ? value.hardDisk : null;
                var usable = disks !== null && disks.some(function (d) { return d.format === true && d.mount === true; });
                sec.state_ = disks !== null && !usable ? "storage" : "error";
            }
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:crossCameraTrack" || !sec.busy) return;
            sec.busy = false;
            if (!ok)
                page.toastRequested(qsTr("Operation failed. Please try again."));
            page.readFeature(page.deviceRow, "crossCameraTrack");
        }
    }

    SettingsCard {
        Layout.fillWidth: true
        visible: sec.state_ === "storage" || sec.state_ === "error"
        title: qsTr("ReoNeura")
        Text {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            text: sec.state_ === "storage"
                  ? qsTr("The storage can't be read. Turn the device off, then look at its hard drive or SD card.")
                  : qsTr("Failed to load. Click to try again.")
            color: Theme.textMuted
            font.pixelSize: 13
        }
        ActionButton {
            text: qsTr("Retry")
            onClicked: sec.reload()
        }
    }

    SettingsCard {
        Layout.fillWidth: true
        visible: sec.state_ === "ready" && sec.hasCross
        title: qsTr("Cross-Camera Events")
        SwitchRow {
            label: qsTr("Cross-Camera Events")
            hint: qsTr("When on, Event History shows snapshots of the same person or vehicle from all cameras and groups events that belong together.")
            enabledCtl: page.isAdmin && !sec.busy && sec.cfg !== null
            checked: sec.cfg !== null && sec.cfg.enable === true
            onCommit: (v) => {
                sec.busy = true;
                Devices.writeFeature(page.deviceRow, "crossCameraTrack", { "enable": v });
            }
        }
        InfoRow {
            label: qsTr("Cameras that can take part")
            value: sec.supportedRows.length === 0 ? qsTr("None") : ""
        }
        Repeater {
            model: sec.supportedRows
            delegate: Text {
                required property var modelData
                Layout.fillWidth: true
                leftPadding: Theme.spacing
                text: Devices.nameAt(modelData)
                color: Theme.text
                font.pixelSize: 13
            }
        }
    }

    SettingsCard {
        Layout.fillWidth: true
        visible: sec.state_ === "ready" && sec.hasTraining
        title: qsTr("Alert Training")
        ActionRow {
            label: qsTr("Alert Training")
            hint: qsTr("Beta")
            tag: sec.overview !== null && sec.overview.enable === true ? qsTr("On") : qsTr("Off")
            button: qsTr("Open")
            onClicked: training.openHome()
        }
    }

    AlertTrainingDialog {
        id: training
        row: page.deviceRow
        isAdmin: page.isAdmin
        hostRows: Devices.rowsOfHost(page.camera.hostId)
        onToast: (m) => page.toastRequested(m)
        onClosed: page.readFeature(page.deviceRow, "aiAlarmSample")
    }
}
