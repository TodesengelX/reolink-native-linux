import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The cameras on an NVR or Home Hub, for its super admin ("Channel Device
// Management" on an NVR, on a hub).
//  * Auto Add (NVR, feature uiCfg).
//  * every camera with its channel and state, Remove where the recorder
//    allows it (hostEntryGates cameraManage; never one on the recorder's own
//    PoE port), Add while a channel is free.
//  * on a hub (which has no such ability to check), removing a camera
//    reachable without the hub asks whether it goes on alone: then it gets
//    its own admin password. A hub's repeaters and IoT devices are listed
//    too; its chimes are on the chime page.
CardMasonry {
    id: sec
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    spacing: 16
    readonly property bool hub: page.hostIsHub
    readonly property bool canManage: hub || (page.hostGates !== null && page.hostGates.cameraManage === true)
    readonly property var ui: page.feat("uiCfg")
    readonly property var hostId: page.camera.hostId
    property var slotList: []
    property var others: []
    property bool listing: false
    property bool listed: false
    property bool working: false
    readonly property var used: slotList.filter((s) => s.state !== "none")
    readonly property var freeChannels: slotList.filter((s) => s.state === "none").map((s) => s.channel)
    readonly property string hostLabel: hub ? qsTr("Home Hub") : page.hostName

    onHostIdChanged: {
        slotList = []; others = [];
        listing = listed = working = false;
        relist.stop();
        removeAsk.close();
        addDialog.close();
        Qt.callLater(load);
    }
    Component.onCompleted: Qt.callLater(load)
    function load() {
        if (hostId === undefined || listing)
            return;
        listing = true;
        Devices.channelManage(hostId, "list");
    }
    function nameOf(s) {
        // rowOfHostChannel falls back to the host's first camera: an empty slot isn't that one.
        const row = s.other === true ? -1 : Devices.rowOfHostChannel(hostId, s.channel);
        return s.name || (row >= 0 && Devices.channelOf(row) === s.channel ? page.camName(row) : "") || s.uid || qsTr("Channel %1").arg(s.channel + 1);
    }
    function stateOf(s) {
        if (s.loginState === "pwdError")
            return qsTr("Wrong password");
        if (s.loginState === "unsupportedFirmware")
            return qsTr("The camera's firmware is not supported");
        return s.state === "connect" ? qsTr("Connected") : qsTr("Not connected");
    }
    function remove(slot, password) {
        working = true;
        const a = { "channel": slot.channel, "chnType": slot.other === true ? 1 : 0 };
        if (password)
            a.password = password;
        Devices.channelManage(hostId, "remove", a);
    }
    // A Home Hub keeps its alert training's samples per camera; they go too.
    // Read again before each removal, which a failed read stops.
    property var asking: null
    function askRemove(slot) {
        if (hub && slot.other !== true && page.hostGates !== null && page.hostGates.aiAlarmSample === true) {
            asking = slot;
            Devices.fetchFeature(page.deviceRow, "aiAlarmSample");
        } else {
            removeAsk.ask(slot, false);
        }
    }

    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (name !== "aiAlarmSample" || sec.asking === null || row !== page.deviceRow)
                return;
            const slot = sec.asking;
            sec.asking = null;
            if (supported && value && value.devices)
                removeAsk.ask(slot, value.devices.some((d) => d.chn === slot.channel));
            else
                page.toastRequested(qsTr("Operation failed. Please try again."));
        }
        function onChannelManageDone(hostId, action, result) {
            if (hostId !== sec.hostId)
                return;
            if (action === "list") {
                sec.listing = false;
                sec.listed = true;
                if (result.ok) {
                    sec.slotList = result.slots;
                    sec.others = (result.others || []).filter((s) => s.uid !== "")
                                                      .map((s) => Object.assign({ "other": true }, s));
                }
            } else if (action === "remove") {
                sec.working = false;
                page.toastRequested(result.ok ? qsTr("Deleted successfully.") : result.error);
                if (result.ok) {
                    if (result.chnType === 1)
                        sec.others = sec.others.filter((s) => s.channel !== result.channel);
                    else
                        sec.slotList = sec.slotList.map((s) => s.channel === result.channel
                                                    ? { "channel": s.channel, "state": "none", "uid": "" } : s);
                    relist.restart();
                }
            } else if (action === "add") {
                if (result.ok)
                    page.toastRequested(qsTr("Camera added."));
                if (result.changed === true)
                    relist.restart();
            }
        }
    }
    // Once the recorder's new login is through.
    Timer { id: relist; interval: 3000; onTriggered: sec.load() }

    SettingsCard {
        visible: !sec.hub && page.hostGates !== null && page.hostGates.autoAdd === true && sec.ui !== null
        title: qsTr("Auto Add")
        description: qsTr("Finds cameras on your network and adds them for you. Battery cameras aren't included.")
        SwitchRow {
            label: qsTr("Auto Add")
            enabledCtl: page.isAdmin
            checked: sec.ui !== null && sec.ui.enableAutoAddDev === true
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "uiCfg", { "enableAutoAddDev": v })
        }
        ActionRow { label: qsTr("About Auto Add"); button: qsTr("Learn more"); onClicked: aboutAdd.open() }
    }
    SettingsCard {
        title: qsTr("Cameras")
        description: sec.canManage && sec.listed && sec.slotList.length > 0
                     ? qsTr("%1 of %2 channels in use.").arg(sec.used.length).arg(sec.slotList.length) : ""
        InfoRow {
            visible: sec.used.length === 0 && sec.others.length === 0
            label: sec.listing || !sec.listed ? qsTr("Loading…")
                 : sec.slotList.length === 0 ? qsTr("The camera list couldn't be read.") : qsTr("No cameras")
            value: ""
        }
        Repeater {
            model: sec.used.concat(sec.others)
            SettingsItem {
                id: item
                required property var modelData
                label: (modelData.other === true ? "" : qsTr("Channel %1").arg(modelData.channel + 1) + " · ") + sec.nameOf(modelData)
                hint: sec.stateOf(modelData)
                      + (modelData.downlink === true ? " · " + qsTr("On the recorder's own port: unplug it to remove it.") : "")
                hintIsWarning: modelData.loginState === "pwdError" || modelData.loginState === "unsupportedFirmware"
                ActionButton {
                    visible: sec.canManage && item.modelData.downlink !== true
                    text: qsTr("Remove")
                    danger: true
                    enabled: page.isAdmin && !sec.working && sec.asking === null
                    onClicked: sec.askRemove(item.modelData)
                }
            }
        }
        ActionRow {
            visible: sec.canManage && sec.listed && sec.slotList.length > 0
            label: qsTr("Add a camera")
            hint: sec.freeChannels.length === 0
                  ? qsTr("%1 is full. It takes %2 cameras.").arg(sec.hostLabel).arg(sec.slotList.length) : ""
            button: qsTr("Add…")
            enabledCtl: page.isAdmin && !sec.working && sec.freeChannels.length > 0
            onClicked: addDialog.openFor(sec.hostId, sec.hub, sec.freeChannels.length, sec.used.map((s) => s.uid.toUpperCase()))
        }
    }

    NoticeDialog {
        id: aboutAdd
        title: qsTr("Auto Add")
        message: [qsTr("Finds cameras on your network and adds them for you. Battery cameras aren't included."),
                  qsTr("With Auto Add on, a camera you removed can come back. Turn it off to keep it away."),
                  qsTr("A camera plugged into the recorder's own ports is always added, even with Auto Add off."),
                  qsTr("Battery cameras added this way can't be opened directly, without the recorder. Mains-powered ones can."),
                  qsTr("If the added camera is locked with a password, type it in here once."),
                  qsTr("To open a mains-powered camera directly, give it a password first.")]
                 .map((t, i) => (i + 1) + ". " + t).join("\n")
    }
    AddCameraDialog { id: addDialog }
    AppDialog {
        id: removeAsk
        form: true
        width: 440
        property var slot: null
        property bool alone: false
        property bool samples: false
        readonly property string password: pwd.text
        // The same rules as for any other new password.
        readonly property string passwordError: !alone || password === "" ? ""
            : bcUserDialog.checkPwd(password) !== "" ? bcUserDialog.checkPwd(password)
            : pwd2.text !== "" && password !== pwd2.text ? qsTr("The passwords don't match.") : ""
        readonly property bool passwordOk: password !== "" && passwordError === "" && password === pwd2.text
        title: qsTr("Remove %1?").arg(slot !== null ? sec.nameOf(slot) : "")
        initialFocus: cancelRemove
        function ask(s, hasSamples) { slot = s; samples = hasSamples; alone = false; pwd.text = pwd2.text = ""; open(); }
        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacing
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: qsTr("%1 will no longer show or record this camera. Remove it?").arg(sec.hostLabel)
                color: Theme.text; font.pixelSize: 13
            }
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                visible: removeAsk.samples
                text: qsTr("Its Sample Events and anything the AI learned from them are deleted for good.")
                color: Theme.dangerText; font.pixelSize: 13
            }
            AppCheckBox {
                // only for one that is connected and on the network itself,
                // not behind the hub's own Wi-Fi.
                visible: sec.hub && removeAsk.slot !== null && removeAsk.slot.other !== true
                         && removeAsk.slot.wan === true && removeAsk.slot.state === "connect"
                text: qsTr("Keep using the camera on its own")
                checked: removeAsk.alone
                onToggled: removeAsk.alone = checked
            }
            AppTextField {
                id: pwd
                visible: removeAsk.alone
                Layout.fillWidth: true
                echoMode: TextInput.Password
                placeholderText: qsTr("New admin password for the camera")
                Accessible.name: placeholderText
            }
            AppTextField {
                id: pwd2
                visible: removeAsk.alone
                Layout.fillWidth: true
                echoMode: TextInput.Password
                placeholderText: qsTr("Confirm password")
                Accessible.name: placeholderText
            }
            Text {
                visible: text !== ""
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: removeAsk.passwordError
                color: Theme.textMuted; font.pixelSize: 12
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                ActionButton { id: cancelRemove; text: qsTr("Cancel"); onClicked: removeAsk.close() }
                ActionButton {
                    text: qsTr("Remove"); danger: true
                    enabled: !removeAsk.alone || removeAsk.passwordOk
                    onClicked: {
                        sec.remove(removeAsk.slot, removeAsk.alone ? removeAsk.password : "");
                        removeAsk.close();
                    }
                }
            }
        }
    }
}
