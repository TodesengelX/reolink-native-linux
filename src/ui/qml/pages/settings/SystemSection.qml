import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A DeviceSettingsPage section: `page` and the page's dialogs resolve
// through the page that loads it.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    spacing: 16
    // Device Info: the host's, and on an NVR / hub the selected camera's own
    // (its CHxx, UID and versions).
    DeviceInfoCard { Layout.fillWidth: true }
    DeviceInfoCard {
        visible: page.isNvr && page.camera.channel !== undefined && page.camera.kind !== "stream"
        Layout.fillWidth: true
        channel: page.camera.channel !== undefined ? page.camera.channel : 0
    }
    // ---- The camera's own password ----------------------------------------
    // On the camera's Advanced Settings; gated by chPassword (the NVR's
    // cmd-199 <user> bit 7). The screen admits only the login named admin on
    // a password-mode device, else "Login denied.".
    SettingsCard {
        id: chPwd
        readonly property var feat: page.feat("chPassword")
        readonly property var rng: feat && feat.range ? feat.range : ({})
        property string note: ""
        visible: page.isNvr && page.camera.channel !== undefined && page.camera.kind !== "stream" && feat !== null
        Layout.fillWidth: true
        title: qsTr("Camera Password")
        ActionRow {
            label: qsTr("Change Device Password")
            hint: chPwd.note
            button: qsTr("Change")
            onClicked: {
                const user = Devices.loginUserAt(page.deviceRow);
                if (user !== "admin" || chPwd.rng.passwordMode !== true) {
                    chPwd.note = qsTr("Login denied.");
                    return;
                }
                chPwd.note = "";
                bcUserDialog.mode = "channel";
                bcUserDialog.hostLabel = page.hostName;
                bcUserDialog.target = { userName: user, userLevel: "admin" };
                bcUserDialog.verifyCurrent = false;
                bcUserDialog.updateLocal = false;
                bcUserDialog.users = [];
                bcUserDialog.range = chPwd.rng;
                bcUserDialog.open();
            }
        }
        Connections {
            target: Devices
            function onSettingApplied(row, command, ok, error) {
                if (row === page.deviceRow && command === "feature:chPassword" && ok)
                    chPwd.note = qsTr("Setting succeeded.");
            }
        }
    }
    // ---- IO alarms (IOModule; the host's alarm in / out ports) ------------
    IoCard { Layout.fillWidth: true }
    // ---- Customer Flow Analysis -------------------------------------------
    PassengerFlowCard { Layout.fillWidth: true }
    // ---- Expansion devices (a lone camera's DK1 kit) ----------------------
    ExpansionDeviceCard { Layout.fillWidth: true }
    // ---- Firmware ---------------------------------------------------------
    // Reolink's latest firmware is looked up when the settings load (then the
    // AI version when the device supports it) and "New Version Found" shown.
    // Cameras behind an NVR / hub upgrade through it.
    Item {
        id: fw
        Layout.fillWidth: true
        implicitHeight: fwCol.implicitHeight
        readonly property var feat: page.feat("firmware")
        readonly property var rng: feat && feat.range ? feat.range : ({})
        readonly property var au: page.feat("autoUpdate")
        property var hostInfo: ({})
        property var newFw: null
        property bool aiTried: false
        readonly property var cams: page.isNvr ? Devices.rowsOfHost(page.camera.hostId) : []
        function vee(v) { return v && !/^v/i.test(v) ? "V" + v : (v || ""); }
        Component.onCompleted: Devices.firmware(page.deviceRow, "info", { channel: -1, tag: "card" })
        Connections {
            target: Devices
            function onFirmwareDone(row, action, r) {
                if (row !== page.deviceRow || r.tag !== "card") return;
                if (action === "info") {
                    if (r.error) return;
                    fw.hostInfo = r;
                    Devices.firmware(page.deviceRow, "check", { uid: r.uid, build: r.firmwareVer, tag: "card" });
                } else if (action === "check") {
                    if (r.found) {
                        fw.newFw = r.newFirmware;
                    } else if (!fw.aiTried && fw.rng.aiUpdate === true && (fw.hostInfo.aiVersion || "").length > 0) {
                        fw.aiTried = true;
                        Devices.firmware(page.deviceRow, "check",
                                         { uid: fw.hostInfo.uid, build: fw.hostInfo.aiVersion, tag: "card" });
                    }
                }
            }
        }
        ColumnLayout {
            id: fwCol
            width: parent.width
            spacing: 16
            SettingsCard {
                title: qsTr("Firmware")
                ActionRow {
                    label: fw.newFw !== null ? qsTr("New Version Found") : qsTr("Firmware Upgrade")
                    tag: fw.newFw !== null ? fw.vee(fw.newFw.ver) : ""
                    tagStrong: fw.newFw !== null
                    hint: (fw.hostInfo.firmwareVer || "").length > 0 ? qsTr("Current Version") + ": " + fw.hostInfo.firmwareVer : ""
                    button: fw.newFw !== null ? qsTr("Update") : qsTr("Check")
                    onClicked: firmwareDialog.openFor(page.deviceRow, -1, page.isNvr ? page.hostName : "",
                                                      fw.rng, page.isAdmin)
                }
                SwitchRow {
                    visible: fw.au !== null
                    label: qsTr("Auto Update")
                    enabledCtl: page.isAdmin
                    checked: fw.au !== null && fw.au.enable === true
                    onCommit: (v) => Devices.writeFeature(page.deviceRow, "autoUpdate", { "enable": v })
                }
                Repeater {
                    model: fw.cams
                    ActionRow {
                        required property var modelData
                        label: Devices.nameAt(modelData)
                        button: qsTr("Upgrade")
                        onClicked: firmwareDialog.openFor(modelData, Devices.cameraInfo(modelData).channel,
                                                          Devices.nameAt(modelData), fw.rng, page.isAdmin)
                    }
                }
            }
        }
    }
    // ---- Administration ---------------------------------------------------
    // Reboot and Restore are on the page for the super admin only (psd-super:
    // the login's userLevel is admin and it is the account named admin; also
    // when the user list can't be read); a shared admin's page has neither.
    Item {
        id: admin
        Layout.fillWidth: true
        implicitHeight: adminCol.implicitHeight
        readonly property var mt: page.feat("maintenance")
        readonly property var rng: mt && mt.range ? mt.range : ({})
        readonly property var ar: page.feat("autoReboot")
        readonly property string role: page.userRole
        readonly property bool isSuper: role === "psd-super" && page.isAdmin
        // Home Hub cameras: Reboot on the camera's channel, where the channel
        // supports it.
        readonly property var hubCams: rng.homeHub === true
            ? Devices.rowsOfHost(page.camera.hostId).filter(function(r) {
                  return (rng.rebootChannels || []).indexOf(Devices.cameraInfo(r).channel) >= 0; })
            : []
        readonly property var dayLabels: [qsTr("Every Day"), qsTr("Every Sunday"), qsTr("Every Monday"),
            qsTr("Every Tuesday"), qsTr("Every Wednesday"), qsTr("Every Thursday"), qsTr("Every Friday"),
            qsTr("Every Saturday")]
        function pad(n) { return (n < 10 ? "0" : "") + n; }
        function range(n) { var a = []; for (var i = 0; i < n; i++) a.push(String(i)); return a; }
        function padded(n) { var a = []; for (var i = 0; i < n; i++) a.push(pad(i)); return a; }
        function saveAr(patch) {
            page.systemNote = "";
            Devices.writeFeature(page.deviceRow, "autoReboot", Object.assign({}, admin.ar, patch));
        }

        ColumnLayout {
            id: adminCol
            width: parent.width
            spacing: 16
            // The device's auto reboot
            SettingsCard {
                title: qsTr("Auto Reboot")
                visible: admin.ar !== null
                SwitchRow {
                    label: qsTr("Auto Reboot")
                    enabledCtl: page.isAdmin
                    checked: admin.ar !== null && admin.ar.enable === true
                    onCommit: (v) => admin.saveAr({ "enable": v })
                }
                EnumRow {
                    visible: admin.ar !== null && admin.ar.enable === true
                    label: qsTr("Auto Reboot Time")
                    enabledCtl: page.isAdmin
                    options: admin.range(8)
                    labels: admin.dayLabels
                    value: admin.ar !== null ? String(admin.ar.weekDay) : "0"
                    onCommit: (v) => admin.saveAr({ "weekDay": Number(v) })
                }
                EnumRow {
                    visible: admin.ar !== null && admin.ar.enable === true
                    label: qsTr("Hour")
                    enabledCtl: page.isAdmin
                    options: admin.range(24)
                    labels: admin.padded(24)
                    value: admin.ar !== null ? String(admin.ar.hour) : "0"
                    onCommit: (v) => admin.saveAr({ "hour": Number(v) })
                }
                EnumRow {
                    visible: admin.ar !== null && admin.ar.enable === true
                    label: qsTr("Minute")
                    enabledCtl: page.isAdmin
                    options: admin.range(60)
                    labels: admin.padded(60)
                    value: admin.ar !== null ? String(admin.ar.minute) : "0"
                    onCommit: (v) => admin.saveAr({ "minute": Number(v) })
                }
            }
            SettingsCard {
                title: qsTr("Cameras")
                visible: admin.hubCams.length > 0 && page.isAdmin
                Repeater {
                    model: admin.hubCams
                    ActionRow {
                        required property var modelData
                        label: Devices.nameAt(modelData)
                        button: qsTr("Reboot")
                        enabledCtl: page.isAdmin
                        onClicked: page.confirmReboot(modelData, Devices.cameraInfo(modelData).channel)
                    }
                }
            }
            SettingsCard {
                title: qsTr("Administration")
                danger: true
                // a repeater's Administration (reboot, restore) is the same
                // for every role.
                visible: admin.isSuper || page.isRepeater
                ActionRow {
                    label: qsTr("Reboot")
                    button: qsTr("Reboot"); enabledCtl: page.isAdmin || page.isRepeater
                    onClicked: page.confirmReboot()
                }
                ActionRow {
                    visible: admin.rng.homeHub === true && admin.rng.hubDeviceSwitch === true
                    label: qsTr("Device Migration")
                    button: qsTr("Open"); enabledCtl: page.isAdmin
                    onClicked: dataMigrateDialog.openFor(page.deviceRow, page.hostName, "export")
                }
                ActionRow {
                    label: qsTr("Restore")
                    button: qsTr("Restore"); danger: true
                    // always enabled; the screen's options default off until
                    // the ability answers.
                    enabledCtl: page.isAdmin || page.isRepeater
                    onClicked: restoreDialog.openWith(admin.rng)
                }
            }
            Text {
                Layout.fillWidth: true
                visible: page.systemNote.length > 0
                text: page.systemNote
                color: page.systemNoteError ? Theme.danger : Theme.textMuted
                font.pixelSize: 12; wrapMode: Text.WordWrap
            }
        }
    }
}
