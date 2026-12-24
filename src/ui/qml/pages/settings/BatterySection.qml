import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The camera's Battery page. The status group: Wired Power or Battery Power
// (dry = batteryType "dry") with the percentage unless powered or dry, then
// the Working Mode row (shown when the wired modes list something under
// supportAdapterMode, or supportBatteryMode; titled Working Mode with adapter
// modes, else Battery Mode). Under it "Please charge the battery ASAP." when
// lowPower with no charging and not a dry battery. Auto Power Saving Mode:
// batteryMode autoLongRun, shown when supportAutoLongRun and, where the
// camera reports its supply, not on mains. A hub camera's normal user gets
// the read-only entry: the status only. Battery Type: supportBatteryType, a
// type range and not on mains; the range, only names with a title. Under the
// Working Mode row the battery doorbell's power switch (PowerSwitchDialog).
// Battery pack (BatteryPackCard): the status row is titled Battery Pack when
// the kit's pack is the internal battery (its Details open the packs),
// Unpaired with only that title when the camera's pack isn't paired, else
// Wired / Battery Power; a paired pack lists its address and version, and
// with no version the link "Have problems viewing battery percentage?".
// Then Daily Remaining Battery
// (BatteryRemainCard). Running Time Statistics is Reolink-cloud data and
// isn't covered. The page's Empty group (the custom and working-mode
// navigators) only registers routes; nothing shows. The V2 custom pages are
// in BatteryModeDialog.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    spacing: 16
    readonly property bool statusOnly: page.hostIsHub && !page.isAdmin
    readonly property var bi: page.feat("batteryInfo")
    readonly property var bm: page.feat("batteryMode")
    readonly property var aw: page.feat("adapterWorkMode")
    readonly property var bt: page.feat("batteryType")
    readonly property var typeOrder: ["alkaline", "niMH", "bp10", "lithium", "other"]
    readonly property var types: bt !== null ? typeOrder.filter(t => bt.rangeDryBatteryType.indexOf(t) >= 0) : []
    function typeTitle(t) {
        switch (t) {
        case "alkaline": return qsTr("AA Alkaline");
        case "niMH": return qsTr("AA NiMH Rechargeable");
        case "bp10": return qsTr("AA Non-Rechargeable Lithium");
        case "lithium": return qsTr("AA Rechargeable Lithium Battery");
        case "other": return qsTr("Others");
        }
        return "";
    }
    readonly property var rg: bi !== null && bi.range ? bi.range : ({})
    readonly property bool powered: bi !== null && bi.powerSupplyStatus === "normal"
    readonly property bool dry: bi !== null && bi.batteryType === "dry"
    readonly property bool supplyKnown: rg.supportAdapterMode === true && bi !== null && bi.hasPowerSupplyStatus === true
    readonly property var wiredModes: aw !== null && aw.rangeAdapterWorkMode ? aw.rangeAdapterWorkMode : []
    readonly property bool modeRow: (rg.supportAdapterMode === true && wiredModes.length > 0) || rg.supportBatteryMode === true
    readonly property string current: powered ? (aw !== null ? aw.adapterWorkMode : "") : (bm !== null ? bm.mode : "")

    EmptyCard { visible: bi === null; text: qsTr("Loading…") }
    SettingsCard {
        title: page.labelOf("battery")
        visible: bi !== null
        SettingsItem {
            label: packCard.useAsInternal ? qsTr("Battery Pack") : packCard.showUnpaired ? qsTr("Unpaired")
                   : powered ? qsTr("Wired Power") : qsTr("Battery Power")
            hint: packCard.paired && !packCard.showUnpaired
                  ? [packCard.address.trim(), packCard.version.trim()].filter(t => t.length > 0).join("\n") : ""
            Text {
                visible: bi !== null && !powered && !dry && !packCard.showUnpaired
                text: bi !== null ? bi.batteryPercent + "%" : ""
                color: bi !== null && (bi.lowPower === true || bi.batteryPercent <= 20) ? Theme.danger : Theme.text
                font.pixelSize: 14; font.bold: true
            }
            ActionButton {
                visible: packCard.useAsInternal
                text: qsTr("Details")
                onClicked: packCard.openPacks()
            }
        }
        Text {
            visible: packCard.paired && !packCard.showUnpaired && packCard.abnormal
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Does the battery level look wrong?")
            color: Theme.accent; font.pixelSize: 12; font.underline: true
            TapHandler { onTapped: Qt.openUrlExternally("https://support.reolink.com/hc/en-us/articles/16598368427033/?utm_source=app&utm_medium=mobile") }
        }
        EnumRow {
            visible: page.isAdmin && rg.supportBatteryType === true && types.length > 0 && !powered
            label: qsTr("Battery Type")
            hint: qsTr("The remaining charge is worked out from the battery type, so choose the one you put in.")
            options: types
            labels: types.map(t => typeTitle(t))
            value: bt !== null ? bt.dryBatteryType : ""
            enabledCtl: page.isAdmin
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "batteryType", { "dryBatteryType": v })
        }
        ActionRow {
            visible: modeRow && page.isAdmin
            label: rg.supportAdapterMode === true ? qsTr("Working Mode") : qsTr("Battery Mode")
            hint: batteryModeDialog.titleOf(current)
            button: qsTr("Change")
            enabledCtl: page.isAdmin && (bm !== null || aw !== null)
            onClicked: batteryModeDialog.open()
        }
        ActionRow {
            visible: page.isAdmin && rg.doorbell === true && rg.supportSwitchBatteryAdapterMode === true
            label: powered ? qsTr("Switch to Battery Power") : qsTr("Switch to Wired Power")
            button: qsTr("Switch")
            enabledCtl: page.isAdmin
            onClicked: powerSwitchDialog.start(!powered)
        }
        Text {
            visible: bi !== null && bi.lowPower === true && bi.chargeStatus === "none" && !dry
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("The battery is nearly empty. Charge it soon.")
            color: Theme.danger; font.pixelSize: 12
        }
    }
    BatteryPackCard { id: packCard; Layout.fillWidth: true; visible: !statusOnly }
    SettingsCard {
        visible: page.isAdmin && bm !== null && bm.supportAutoLongRun === true && !(supplyKnown && powered)
        SwitchRow {
            label: qsTr("Auto Power Saving Mode")
            hint: qsTr("Goes into Power Saving Mode by itself once the battery is under 20%.")
            enabledCtl: page.isAdmin
            checked: bm !== null && bm.autoLongRun === true
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "batteryMode", { "autoLongRun": v })
        }
    }
    SettingsCard {
        visible: !statusOnly && rg.supportLargeBattery === true && !packCard.paired
        title: qsTr("Pairing the battery and the device:")
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("* Obtain the power of the battery") + "\n" + qsTr("* Use Smart Battery Mode")
            color: Theme.textMuted; font.pixelSize: 12
        }
        SettingsSubHeader { Layout.fillWidth: true; text: qsTr("How to Pair") }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("1. Find the battery ID")
            color: Theme.textMuted; font.pixelSize: 12
        }
        ActionRow {
            label: qsTr("2. Input the battery ID")
            button: qsTr("Pair")
            enabledCtl: page.isAdmin
            onClicked: packCard.startUidPair()
        }
    }
    SettingsCard {
        visible: !statusOnly && rg.supportLargeBattery === true && packCard.paired && packCard.abnormal
        ActionRow {
            label: qsTr("New Battery?")
            button: qsTr("Pair")
            enabledCtl: page.isAdmin
            onClicked: packCard.startUidPair()
        }
    }
    BatteryRemainCard { Layout.fillWidth: true; paired: packCard.paired; readOnlyUser: statusOnly }
}
