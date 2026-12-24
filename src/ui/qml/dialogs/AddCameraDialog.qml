import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Adds a camera to an NVR or Home Hub (wire 448 search, 497 add): picked from
// the ones the recorder finds on its network (searched again every 10 s), or
// by UID or, on an NVR, IP address, with the camera's admin password. A hub
// may need a while to reach it (Devices asks again for 90 s).
AppDialog {
    id: dlg
    form: true
    locked: busy
    width: Math.min(520, (Overlay.overlay ? Overlay.overlay.width : 520) - 80)
    title: qsTr("Add camera")
    property var hostId: -1
    property bool hub: false
    property int freeCount: 0
    property var knownUids: []
    property var found: []
    property bool scanning: false
    property bool busy: false
    property string note: ""
    readonly property string target: targetField.text.trim()
    readonly property bool isIp: !hub && /^((25[0-5]|2[0-4]\d|1?\d?\d)(\.(?!$)|$)){4}$/.test(target)
                                 && !target.startsWith("0.") && target !== "255.255.255.255"
    readonly property bool isUid: /^[0-9A-Za-z]{16}$/.test(target)
    // The found camera that is entered, if any.
    readonly property var picked: target === "" ? null
        : found.find((d) => d.uid !== "" ? d.uid === target.toUpperCase() : d.ip === target) || null
    // These take two of the recorder's channels.
    readonly property bool needsTwo: picked !== null
        && ["reolink duo", "reolink duo 4g", "reolink duo poe", "reolink duo wifi"].indexOf((picked.name || "").trim().toLowerCase()) >= 0
    initialFocus: targetField
    defaultButton: addButton

    function openFor(host, isHub, free, uids) {
        hostId = host;
        hub = isHub;
        freeCount = free;
        knownUids = uids;
        found = [];
        busy = false;
        note = "";
        targetField.text = passwordField.text = "";
        portField.text = "9000";
        battery.checked = false;
        scanning = false;
        open();
        scan();
    }
    function scan() {
        if (scanning)
            return;
        scanning = true;
        Devices.channelManage(hostId, "scan");
    }
    Timer { id: rescan; interval: 10000; onTriggered: if (dlg.visible && !dlg.busy) dlg.scan() }
    onClosed: rescan.stop()
    function add() {
        busy = true;
        note = "";
        // proto: by UID for a battery camera, else by IP.
        const a = { "password": passwordField.text, "hub": hub,
                    "proto": picked !== null ? picked.netType : battery.checked && !isIp ? 1 : 0 };
        if (isIp) {
            a.ip = target;
            a.port = parseInt(portField.text);
        } else {
            a.uid = target.toUpperCase();
        }
        Devices.channelManage(hostId, "add", a);
    }
    Connections {
        target: Devices
        enabled: dlg.visible
        function onChannelManageDone(hostId, action, result) {
            if (hostId !== dlg.hostId)
                return;
            if (action === "scan") {
                dlg.scanning = false;
                if (result.ok) // a failed search keeps what was found
                    dlg.found = result.devices.filter((d) => dlg.knownUids.indexOf(d.uid) < 0 && (d.uid !== "" || !dlg.hub));
                rescan.restart();
            } else if (action === "add" && dlg.busy) {
                dlg.busy = false;
                if (result.ok)
                    dlg.close();
                else
                    dlg.note = result.status === 413 && dlg.freeCount === 1
                        ? qsTr("This camera takes up two channels.") : result.error;
                rescan.restart();
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        RowLayout {
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                text: dlg.scanning && dlg.found.length === 0 ? qsTr("Looking for cameras on the network…")
                    : dlg.found.length === 0 ? (dlg.hub ? qsTr("No new cameras were found. Enter the camera's UID.")
                                                                : qsTr("No new cameras were found. Enter the camera's UID or IP address."))
                    : qsTr("Cameras found on the network")
                color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
            ActionButton { text: qsTr("Search again"); spinning: dlg.scanning; enabled: !dlg.scanning && !dlg.busy; onClicked: dlg.scan() }
        }
        ListView {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 220)
            visible: count > 0
            clip: true
            spacing: 4
            model: dlg.found
            ScrollBar.vertical: ScrollBar {}
            delegate: ActionButton {
                required property var modelData
                width: ListView.view.width
                text: (modelData.name || modelData.uid) + (modelData.ip ? "  ·  " + modelData.ip : "")
                enabled: !dlg.busy
                checkable: true
                checked: dlg.picked === modelData
                onClicked: {
                    targetField.text = modelData.uid || modelData.ip;
                    if (modelData.port > 0)
                        portField.text = modelData.port;
                    passwordField.forceActiveFocus();
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            AppTextField {
                id: targetField
                Layout.fillWidth: true
                enabled: !dlg.busy
                placeholderText: dlg.hub ? qsTr("UID") : qsTr("UID or IP address")
                Accessible.name: placeholderText
            }
            AppTextField {
                id: portField
                visible: dlg.isIp
                Layout.preferredWidth: 90
                enabled: !dlg.busy
                validator: IntValidator { bottom: 1; top: 65535 }
                Accessible.name: qsTr("Port")
            }
        }
        AppCheckBox {
            id: battery
            visible: dlg.isUid && dlg.picked === null
            enabled: !dlg.busy
            text: qsTr("It's a battery camera")
        }
        AppTextField {
            id: passwordField
            Layout.fillWidth: true
            enabled: !dlg.busy
            echoMode: TextInput.Password
            placeholderText: qsTr("The camera's admin password")
            Accessible.name: placeholderText
        }
        Text {
            Layout.fillWidth: true
            visible: text !== ""
            text: dlg.busy ? (dlg.hub ? qsTr("Adding the camera. This can take a minute and a half.") : qsTr("Adding the camera…"))
                : dlg.note !== "" ? dlg.note
                : dlg.needsTwo && dlg.freeCount < 2 ? qsTr("This camera takes up two channels.") : ""
            color: dlg.busy ? Theme.textMuted : Theme.dangerText
            font.pixelSize: 12; wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            ActionButton { text: qsTr("Cancel"); enabled: !dlg.busy; onClicked: dlg.close() }
            ActionButton {
                id: addButton
                text: qsTr("Add"); primary: true; spinning: dlg.busy
                enabled: !dlg.busy && dlg.freeCount >= (dlg.needsTwo ? 2 : 1) && (dlg.isUid || (dlg.isIp && portField.acceptableInput))
                onClicked: dlg.add()
            }
        }
    }
}
