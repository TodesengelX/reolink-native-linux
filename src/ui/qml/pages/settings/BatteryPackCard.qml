import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The Battery page's battery pack parts. Over the camera's own battery pack
// (largeBatteryInfo 449/450, BaichuanFeaturesBatteryPack.cpp) and the DK1
// kit's battery packs (fetched when peripheralList.ver, a lone camera's)
// - primary pack: online with a charge first, then online, then the rest; the
//   higher charge first.
// - paired: the address trimmed, not empty, not "00000000"; abnormal: no
//   version.
// The status row (BatterySection) reads these. Under the status group with
// the kit and no pack: Go to Pairing (the kit's pairing flow; at the kit's
// pair limit the limit toast); with a pack that isn't the camera's internal
// battery: the primary pack's row (name "Battery Pack", charge, or Offline).
// Its Details, and the status row's when the pack is the internal battery:
// the pack list with the kit, else the pack's details.
ColumnLayout {
    id: bp
    spacing: 16

    readonly property var bi: page.feat("batteryInfo")
    readonly property var lbi: page.feat("largeBatteryInfo")
    readonly property var rg: bi !== null && bi.range ? bi.range : ({})
    property var kitData: null
    property string note: ""

    readonly property var packs: kitData && kitData.batteryPacks ? kitData.batteryPacks : []
    function soc(p) { return p.status && p.status.soc !== undefined ? p.status.soc : undefined; }
    function rank(p) {
        var on = p.dongle.netState === "online", s = soc(p);
        return on && s !== undefined && s > 0 ? 1 : on ? 2 : 3;
    }
    readonly property var primary: {
        if (packs.length === 0) return null;
        var l = packs.slice();
        l.sort(function (a, b) {
            var ra = rank(a), rb = rank(b);
            return ra !== rb ? ra - rb : (soc(b) || 0) - (soc(a) || 0);
        });
        return l[0];
    }
    readonly property bool anyCharging: packs.some(function (p) { return p.status && p.status.chargingStatus !== "none"; })
    readonly property bool supportDongle: rg.supportDongleLargeBattery === true
    readonly property bool useAsInternal: supportDongle && rg.supportNoBuiltInBattery === true && primary !== null
    readonly property string address: lbi !== null && lbi.address ? lbi.address : ""
    readonly property string version: lbi !== null && lbi.version ? lbi.version : ""
    readonly property bool paired: address.trim().length > 0 && address !== "00000000"
    // The store starts with largeBatteryInfo {}: unpaired until read.
    readonly property bool showUnpaired: rg.supportLargeBattery === true && !paired
    readonly property bool abnormal: version.trim().length === 0
    readonly property bool hasKit: kitData !== null && kitData.dongleId !== undefined
    readonly property bool showKitPair: hasKit && primary === null
    readonly property bool showPack: supportDongle && !useAsInternal && primary !== null
    readonly property var dongleList: kitData && kitData.pairedDongleList && kitData.pairedDongleList.dongleList
                                      ? kitData.pairedDongleList.dongleList : []
    readonly property int maxPair: kitData && kitData.pairedDongleList && kitData.pairedDongleList.maxPairNumber !== undefined
                                   ? kitData.pairedDongleList.maxPairNumber : 10
    readonly property bool maxReached: dongleList.filter(function (d) { return d.netState !== "unpaired"; }).length >= maxPair

    function load() {
        if (!page.isNvr && page.deviceRow >= 0)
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
        function onVisibleChanged() { if (page.visible && bp.loadPending) bp.loadWhenShown(); }
    }
    Component.onCompleted: loadWhenShown()
    Connections {
        target: page
        function onDeviceRowChanged() { bp.kitData = null; bp.loadWhenShown(); }
    }
    Connections {
        target: Devices
        function onExpansionDeviceDone(row, action, r) {
            if (row === page.deviceRow && action === "load" && !r.error)
                bp.kitData = r;
        }
    }
    // The packs, the kit's list and the battery info.
    function refresh() {
        load();
        page.readFeature(page.deviceRow, "batteryInfo");
    }
    function packText(p) {
        if (p.dongle.netState === "offline") return qsTr("Offline");
        var s = soc(p);
        return s === undefined ? "--" : s + "%";
    }
    function openDetails(p) {
        infoDialog.openFor("batteryPack", p.dongle.deviceId, p.info || null, p.status || null, null);
    }
    function openPacks() {
        if (hasKit) listDialog.open();
        else if (primary !== null) openDetails(primary);
    }
    function startKitPair() {
        if (maxReached) {
            note = qsTr("No room for another device. Delete one first.");
            return;
        }
        note = "";
        pairDialog.openFor();
    }
    function startUidPair() { uidDialog.start(); }
    function tempText(c) {
        if (c === undefined || c === null) return "--";
        return Qt.locale().measurementSystem === Locale.ImperialUSSystem
               ? Math.round(9 * c / 5 + 32) + "°F" : Math.round(c) + "°C";
    }

    SettingsCard {
        visible: showKitPair || (showPack && primary !== null) || note.length > 0
        ActionRow {
            visible: bp.showKitPair
            label: qsTr("Go to Pairing")
            hint: qsTr("Pair a battery pack to see how full it is.")
            button: qsTr("Pair")
            enabledCtl: page.isAdmin
            onClicked: bp.startKitPair()
        }
        ActionRow {
            visible: bp.showPack && bp.primary !== null
            label: qsTr("Battery Pack")
            // Any pack charging.
            hint: bp.primary !== null ? bp.packText(bp.primary) + (bp.anyCharging ? " · " + qsTr("Charging") : "") : ""
            hintIsWarning: bp.primary !== null && bp.primary.dongle.netState === "offline"
            button: qsTr("Details")
            onClicked: bp.openPacks()
        }
        SettingsItem { visible: bp.note.length > 0; label: ""; hint: bp.note; hintIsWarning: true }
    }

    BatteryUidPairDialog {
        id: uidDialog
        row: page.deviceRow
        range: bp.lbi !== null && bp.lbi.range ? bp.lbi.range : ({})
    }
    ExpansionInfoDialog {
        id: infoDialog
        row: page.deviceRow
        dongleConnected: bp.hasKit
        tempText: bp.tempText
        onChanged: bp.refresh()
    }
    BatteryPackPairDialog {
        id: pairDialog
        row: page.deviceRow
        nameRule: infoDialog.nameError
        onChanged: bp.refresh()
    }
    AppDialog {
        id: listDialog
        defaultButton: defaultBtn
        width: Math.min(460, (Overlay.overlay ? Overlay.overlay.width : 460) - 80)
        title: qsTr("Battery Pack")
        ColumnLayout {
            anchors.fill: parent
            spacing: 8
            Text {
                visible: bp.maxReached
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: qsTr("No room for another device. Delete one from the expansion device list first.")
                color: Theme.scopeNvr; font.pixelSize: 12
            }
            Repeater {
                model: bp.packs
                delegate: ActionRow {
                    required property var modelData
                    Layout.fillWidth: true
                    label: modelData.dongle.deviceName
                    hint: bp.packText(modelData)
                    hintIsWarning: modelData.dongle.netState === "offline"
                    button: qsTr("Details")
                    onClicked: bp.openDetails(modelData)
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 8
                ActionButton {
                    text: qsTr("Go to Pairing")
                    enabled: page.isAdmin && !bp.maxReached
                    onClicked: { listDialog.close(); bp.startKitPair(); }
                }
                Item { Layout.fillWidth: true }
                ActionButton { id: defaultBtn; primary: true; text: qsTr("Close"); onClicked: listDialog.close() }
            }
        }
    }
}
