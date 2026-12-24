import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The current version, Reolink's latest-firmware lookup (the AI model version
// when the firmware is current and the device supports it), then 1/3
// download, 2/3 upload, 3/3 wait for the new version (every 5 s, 300 s). Also
// our own "Upload Firmware File" for a .pak saved from reolink.com, on the
// same upload path. channel -1 = the host; >= 0 = a camera behind the NVR.
AppDialog {
    id: dlg
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 560) - 80)
    height: Math.min(640, (Overlay.overlay ? Overlay.overlay.height : 640) - 60)
    closePolicy: busy ? Popup.NoAutoClose : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)

    property int deviceRow: -1
    property int channel: -1
    property string deviceName: ""
    property var range: ({})         // feature "firmware" range (host ability)
    property bool isAdmin: false
    // loading | failed | ready | progress | success | error
    property string phase: "loading"
    property var info: ({})          // firmware(row, "info") result
    property var newFw: null         // the lookup's newFirmware, or null
    property string checkType: "firmware" // or "ai"
    property int step: 0             // 1 download, 2 upload, 3 install
    property real fraction: 0
    property string errorText: ""
    property string localPath: ""
    readonly property bool busy: phase === "progress"
    readonly property string current: checkType === "ai" ? (info.aiVersion || "") : (info.firmwareVer || "")
    // Else ack.
    readonly property bool speedControl: range.speedControl === true
                                         || (range.homeHub === true && range.noAck === true)

    title: qsTr("Firmware Upgrade")
    header: Text {
        text: dlg.deviceName.length > 0 ? dlg.title + " — " + dlg.deviceName : dlg.title
        color: Theme.text; font.pixelSize: 14; font.bold: true
        elide: Text.ElideRight
        topPadding: 16; leftPadding: 16; rightPadding: 16
    }

    function openFor(row, ch, name, rng, admin) {
        deviceRow = row; channel = ch; deviceName = name || "";
        range = rng || ({}); isAdmin = admin === true;
        info = ({}); newFw = null; checkType = "firmware"; step = 0; fraction = 0;
        errorText = ""; localPath = "";
        open();
        refresh();
    }
    function refresh() {
        phase = "loading";
        newFw = null; checkType = "firmware";
        Devices.firmware(deviceRow, "info", { channel: channel, tag: "dlg" });
    }
    function check(build, type) {
        Devices.firmware(deviceRow, "check", { uid: info.uid || "", build: build, tag: "dlg" });
    }
    // The device's refusal.
    function errorFor(code) {
        switch (code) {
        case 2001: return qsTr("This version is already installed.");
        case 2002: return qsTr("This isn't a firmware file the app can read.");
        case 2003: return qsTr("Device is busy.");
        case 2004: return qsTr("The device doesn't have enough free space for the update.");
        case 2005: return qsTr("The battery is too low for an update.");
        case 2006: return qsTr("Plug in a power adapter or put in a microSD card first.");
        case 2007: return qsTr("There's a problem with the storage. Turn the device off and check its hard drive or microSD card.");
        default: return qsTr("Upload failed.");
        }
    }
    function fail(text) { errorText = text; phase = "error"; }
    function startOnline() {
        if (!newFw) return;
        phase = "progress"; step = 1; fraction = 0;
        Devices.firmware(deviceRow, "download", { url: newFw.url, name: newFw.name, size: newFw.size, tag: "dlg" });
    }
    function startUpload(path, removeAfter) {
        phase = "progress"; step = 2; fraction = 0;
        Devices.firmware(deviceRow, "upload",
                         { path: path, channel: channel, speedControl: speedControl, removeAfter: removeAfter, tag: "dlg" });
    }

    onClosed: { if (busy) Devices.firmwareCancel(); }

    Connections {
        target: Devices
        function onFirmwareProgress(row, stage, f) {
            if (row !== dlg.deviceRow || !dlg.busy) return;
            if ((stage === "download" && dlg.step === 1) || (stage === "upload" && dlg.step === 2))
                dlg.fraction = f;
        }
        function onFirmwareDone(row, action, r) {
            if (row !== dlg.deviceRow || !dlg.visible || r.tag !== "dlg") return;
            if (action === "info") {
                if (dlg.phase !== "loading") return;
                dlg.info = r;
                if (r.error) { dlg.phase = "failed"; return; }
                dlg.check(r.firmwareVer, "firmware");
            } else if (action === "check") {
                if (dlg.phase !== "loading") return;
                if (r.error) { dlg.phase = "failed"; return; }
                if (r.found) {
                    dlg.newFw = r.newFirmware;
                    dlg.phase = "ready";
                } else if (dlg.checkType === "firmware" && dlg.range.aiUpdate === true
                           && (dlg.info.aiVersion || "").length > 0) {
                    // No new firmware -> look up the AI version.
                    dlg.checkType = "ai";
                    dlg.check(dlg.info.aiVersion, "ai");
                } else {
                    if (dlg.checkType === "ai") dlg.checkType = "firmware";
                    dlg.phase = "ready";
                }
            } else if (action === "download") {
                if (dlg.step !== 1) return;
                if (r.error) { dlg.fail(qsTr("Download failed.")); return; }
                dlg.startUpload(r.path, true);
            } else if (action === "upload") {
                if (dlg.step !== 2) return;
                if (!r.ok) { dlg.fail(r.error ? r.error : dlg.errorFor(r.code)); return; }
                dlg.step = 3; dlg.fraction = 0;
                Devices.firmware(dlg.deviceRow, "waitVersion",
                                 { channel: dlg.channel, old: dlg.current, checkType: dlg.checkType, tag: "dlg" });
            } else if (action === "waitVersion") {
                if (dlg.step !== 3) return;
                if (r.ok) {
                    dlg.info = Object.assign({}, dlg.info, dlg.checkType === "ai"
                                             ? { aiVersion: r.newVersion } : { firmwareVer: r.newVersion });
                    dlg.phase = "success";
                } else if (!r.cancelled) {
                    dlg.fail(qsTr("Update Failed."));
                }
            }
        }
    }

    FileDialog {
        id: picker
        title: qsTr("Upload Firmware File")
        nameFilters: [qsTr("Firmware files") + " (*.pak)", qsTr("All files") + " (*)"]
        onAccepted: {
            var u = selectedFile.toString();
            dlg.localPath = decodeURIComponent(u.replace(/^file:\/\//, ""));
            dlg.checkType = "firmware";
            confirmLocal.open();
        }
    }

    AppDialog {
        id: confirmLocal
        width: 420
        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacing
            Text {
                Layout.fillWidth: true
                text: qsTr("Upload %1 to the device and install it?").arg(dlg.localPath.split("/").pop())
                color: Theme.text; font.pixelSize: 13; wrapMode: Text.WrapAnywhere
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Leave the device plugged in until the update is done.")
                color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                ActionButton { Layout.fillWidth: true; text: qsTr("Cancel"); onClicked: confirmLocal.close() }
                ActionButton {
                    Layout.fillWidth: true
                    text: qsTr("Upgrade")
                    onClicked: { confirmLocal.close(); dlg.startUpload(dlg.localPath, false); }
                }
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacing

        // ---- current version ----------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Rectangle {
                width: 44; height: 44; radius: 22
                color: Theme.surfaceAlt
                Text { anchors.centerIn: parent; text: "⇪"; color: Theme.accent; font.pixelSize: 22 }
            }
            ColumnLayout {
                spacing: 2
                Text { text: qsTr("Current Version"); color: Theme.textMuted; font.pixelSize: 12 }
                Text {
                    text: dlg.current.length > 0 ? dlg.current : "—"
                    color: Theme.text; font.pixelSize: 15; font.bold: true
                }
                Text {
                    visible: (dlg.info.itemNum || "").length > 0
                    text: qsTr("Item No.") + " " + (dlg.info.itemNum || "")
                    color: Theme.textMuted; font.pixelSize: 11
                }
            }
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }

        // ---- lookup state ----
        Text {
            visible: dlg.phase === "loading"
            text: qsTr("Checking version info…")
            color: Theme.textMuted; font.pixelSize: 13
        }
        RowLayout {
            visible: dlg.phase === "failed"
            spacing: 8
            Text { text: qsTr("Couldn't look for updates."); color: Theme.textMuted; font.pixelSize: 13 }
            Text {
                text: qsTr("Retry"); color: Theme.accent; font.pixelSize: 13
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: dlg.refresh() }
            }
        }
        Text {
            visible: dlg.phase === "ready" && dlg.newFw === null
            text: "✓ " + qsTr("You have the newest version.")
            color: Theme.textMuted; font.pixelSize: 13
        }
        ColumnLayout {
            visible: dlg.phase === "ready" && dlg.newFw !== null
            Layout.fillWidth: true
            spacing: 4
            Text { text: qsTr("Latest Version"); color: Theme.textMuted; font.pixelSize: 12 }
            Text {
                text: dlg.newFw ? dlg.newFw.ver : ""
                color: Theme.text; font.pixelSize: 15; font.bold: true
            }
            Text {
                visible: dlg.newFw !== null && (dlg.newFw.changelog || "").length > 0
                text: qsTr("Update Notes"); color: Theme.textMuted; font.pixelSize: 12
                Layout.topMargin: 6
            }
        }
        ScrollView {
            visible: dlg.phase === "ready" && dlg.newFw !== null && (dlg.newFw.changelog || "").length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            Text {
                width: dlg.availableWidth - 12
                text: dlg.newFw ? (dlg.newFw.changelog || "") : ""
                textFormat: Text.RichText
                color: Theme.text; font.pixelSize: 12; wrapMode: Text.WordWrap
                onLinkActivated: (link) => Qt.openUrlExternally(link)
            }
        }

        // ---- progress (1/3, 2/3, 3/3) -------------------------------------
        ColumnLayout {
            visible: dlg.phase === "progress"
            Layout.fillWidth: true
            spacing: 8
            Text { text: dlg.step + "/3"; color: Theme.text; font.pixelSize: 15; font.bold: true }
            ProgressBar {
                Layout.fillWidth: true
                from: 0; to: 1
                indeterminate: dlg.step === 3
                value: dlg.fraction
            }
            Text {
                Layout.fillWidth: true
                text: dlg.step === 1 ? qsTr("Downloading updates...") + " " + Math.round(dlg.fraction * 100) + "%"
                    : dlg.step === 2 ? qsTr("Sending the update to the device.") + " " + Math.round(dlg.fraction * 100) + "%"
                    : qsTr("Upgrading...")
                color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Keep this window open until the update finishes.")
                color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Leave the device plugged in until the update is done.")
                color: Theme.danger; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
        }
        Text {
            visible: dlg.phase === "success"
            Layout.fillWidth: true
            text: qsTr("Update complete. The device now runs %1.").arg(dlg.current)
            color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
        }
        Text {
            visible: dlg.phase === "error"
            Layout.fillWidth: true
            text: dlg.errorText
            color: Theme.danger; font.pixelSize: 13; wrapMode: Text.WordWrap
        }

        Item { Layout.fillHeight: true; visible: !(dlg.phase === "ready" && dlg.newFw !== null && (dlg.newFw.changelog || "").length > 0) }

        // ---- actions ----
        ActionButton {
            Layout.fillWidth: true
            visible: dlg.phase === "ready" && dlg.newFw !== null
            enabled: dlg.isAdmin
            text: qsTr("Update Now")
            onClicked: dlg.startOnline()
        }
        ActionButton {
            Layout.fillWidth: true
            visible: dlg.phase === "ready" || dlg.phase === "failed" || dlg.phase === "error"
            enabled: dlg.isAdmin
            text: qsTr("Upload Firmware File…")
            onClicked: picker.open()
        }
        ActionButton {
            Layout.fillWidth: true
            visible: dlg.phase === "error"
            text: qsTr("Retry")
            onClicked: dlg.refresh()
        }
        ActionButton {
            Layout.fillWidth: true
            text: dlg.busy ? qsTr("Cancel") : qsTr("Close")
            enabled: !(dlg.busy && dlg.step === 2)
            onClicked: dlg.close()
        }
    }
}
