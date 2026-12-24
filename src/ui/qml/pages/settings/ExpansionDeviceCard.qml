import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Expansion Devices (not view-only, DeviceManagerExpansion.cpp). The host
// <IOTLink> bit 3 and a DK1 dongle in the peripheral list, or a peripheral
// upgrade running. The kit's name, paired count, humidity and temperature,
// its details, Go to Pairing, the paired devices
// and Reset. While a peripheral upgrades, the upgrading view stands in for
// the page.
SettingsCard {
    id: ex
    property var kitData: null
    property string note: ""
    property bool noteError: false
    readonly property bool lone: !page.isNvr
    readonly property var kit: kitData && kitData.dongleKitInfo ? kitData.dongleKitInfo : ({})
    readonly property var sensor: kitData && kitData.dongleSensorInfo ? kitData.dongleSensorInfo : ({})
    readonly property var paired: kitData && kitData.peripheralList
                                  ? kitData.peripheralList.filter(function (p) { return p.netState !== "unpaired" && p.deviceType !== "dongle"; }) : []
    readonly property var dongleList: kitData && kitData.pairedDongleList && kitData.pairedDongleList.dongleList ? kitData.pairedDongleList.dongleList : []
    readonly property int maxPair: kitData && kitData.pairedDongleList && kitData.pairedDongleList.maxPairNumber !== undefined
                                   ? kitData.pairedDongleList.maxPairNumber : 10
    readonly property bool maxReached: dongleList.filter(function (d) { return d.netState !== "unpaired"; }).length >= maxPair
    readonly property var upgrade: {
        var l = kitData && kitData.supportUpgradeStat && kitData.upgradeStateList ? kitData.upgradeStateList : [];
        return l.length > 0 ? l[0] : null;
    }
    property bool upgradeDone: false
    readonly property bool upgrading: upgrade !== null && upgrade.state === "upgrading" && !upgradeDone

    visible: lone && page.isAdmin && kitData !== null && kitData.support === true
    title: qsTr("Expansion Devices")
    collapsible: true
    stateKey: "system/expansionDevices"
    summary: upgrading ? qsTr("Upgrading...") : countText()

    function load() {
        if (lone && page.deviceRow >= 0)
            Devices.expansionDevice(page.deviceRow, "load");
    }
    // Loads only while the Settings page is shown; a camera picked while
    // it's hidden loads when it's shown again.
    property bool loadPending: false
    function loadWhenShown() {
        if (page.visible) { loadPending = false; load(); } else loadPending = true;
    }
    Connections {
        target: page
        function onVisibleChanged() { if (page.visible && ex.loadPending) ex.loadWhenShown(); }
    }
    Component.onCompleted: loadWhenShown()
    Connections {
        target: page
        function onDeviceRowChanged() { ex.kitData = null; ex.upgradeDone = false; ex.loadWhenShown(); }
    }
    function countText() {
        return paired.length > 0 ? qsTr("%1 Paired Device(s)").arg(paired.length) : qsTr("No Paired Devices");
    }
    // Rounded, in the system locale's unit.
    function tempText(c) {
        if (c === undefined || c === null) return "--";
        return Qt.locale().measurementSystem === Locale.ImperialUSSystem
               ? Math.round(9 * c / 5 + 32) + "°F" : Math.round(c) + "°C";
    }
    function packOf(id) {
        var l = kitData && kitData.batteryPacks ? kitData.batteryPacks : [];
        for (var i = 0; i < l.length; i++)
            if (l[i].dongle.deviceId === id) return l[i];
        return null;
    }

    Connections {
        target: Devices
        function onExpansionDeviceDone(row, action, r) {
            if (row !== page.deviceRow) return;
            if (action === "load") {
                if (!r.error) ex.kitData = r;
            } else if (action === "reset") {
                // refresh, then "Reset Successful" or the failed toast.
                ex.note = r.ok ? qsTr("Reset Successful") : qsTr("Operation failed. Please try again later.");
                ex.noteError = !r.ok;
                ex.load();
            }
        }
    }

    ExpansionUpgradeView {
        visible: ex.upgrading
        Layout.fillWidth: true
        state0: ex.upgrade
        active: ex.upgrading && ex.open
        onFinished: { ex.upgradeDone = true; ex.load(); }
        onFailed: { ex.upgradeDone = true; ex.load(); }
    }

    ColumnLayout {
        visible: !ex.upgrading
        Layout.fillWidth: true
        spacing: 0
        ActionRow {
            label: ex.kit.deviceName || qsTr("Expansion Devices")
            hint: ex.countText()
            button: qsTr("Details")
            onClicked: infoDialog.openFor("dongle", ex.kitData.dongleId, ex.kit, null, ex.sensor)
        }
        InfoRow {
            label: qsTr("Ambient Hum.")
            value: Math.round(ex.sensor.humidity || 0) > 0 ? Math.round(ex.sensor.humidity) + "%" : "--"
        }
        InfoRow {
            label: qsTr("Ambient Temp.")
            value: ex.sensor.temperature !== undefined ? ex.tempText(Math.round(ex.sensor.temperature)) : "--"
        }
        ActionRow {
            label: qsTr("Go to Pairing")
            hint: qsTr("Add wireless extras to your camera. It takes up to %1 of them.").arg(ex.maxPair)
            button: qsTr("Pair")
            enabledCtl: ex.kitData !== null && ex.kitData.supportPairBatteryPack === true
            onClicked: {
                if (ex.maxReached) {
                    ex.note = qsTr("No room for another device. Delete one first.");
                    ex.noteError = true;
                    return;
                }
                ex.note = "";
                pairDialog.openFor();
            }
        }
        SettingsSubHeader {
            visible: ex.paired.length > 0
            Layout.fillWidth: true
            text: qsTr("Paired Devices")
        }
        Repeater {
            model: ex.paired
            delegate: Loader {
                Layout.fillWidth: true
                required property var modelData
                readonly property bool online: modelData.netState === "online"
                readonly property var pack: ex.packOf(modelData.deviceId)
                sourceComponent: modelData.deviceType === "batteryPack" ? packRow : otherRow
                Component {
                    id: packRow
                    ActionRow {
                        label: modelData.deviceName
                        // the pack's charge, "--" until known.
                        hint: !online ? qsTr("Offline")
                              : pack && pack.status && pack.status.soc !== undefined ? pack.status.soc + "%" : "--"
                        hintIsWarning: !online
                        button: qsTr("Details")
                        onClicked: infoDialog.openFor("batteryPack", modelData.deviceId,
                                                      pack ? pack.info : null, pack ? pack.status : null, null)
                    }
                }
                Component {
                    id: otherRow
                    InfoRow { label: modelData.deviceName; value: online ? "" : qsTr("Offline") }
                }
            }
        }
        ActionRow {
            label: qsTr("Reset")
            hint: qsTr("It gets its original name back and forgets what was connected to it.")
            button: qsTr("Reset")
            danger: true
            onClicked: resetConfirm.open()
        }
        SettingsItem {
            visible: ex.note.length > 0
            label: ""
            hint: ex.note
            hintIsWarning: ex.noteError
        }
    }

    ConfirmDialog {
        id: resetConfirm
        title: qsTr("Confirm Reset")
        message: qsTr("It gets its original name back and forgets what was connected to it.")
        confirmLabel: qsTr("OK")
        onConfirmed: { ex.note = ""; Devices.expansionDevice(page.deviceRow, "reset"); }
    }
    ExpansionInfoDialog {
        id: infoDialog
        row: page.deviceRow
        dongleConnected: ex.kitData !== null && ex.kitData.dongleId !== undefined
        tempText: ex.tempText
        onChanged: ex.load()
    }
    BatteryPackPairDialog {
        id: pairDialog
        row: page.deviceRow
        nameRule: infoDialog.nameError
        onChanged: ex.load()
    }
}
