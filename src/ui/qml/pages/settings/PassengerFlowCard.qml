import QtQuick
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Customer Flow Analysis (entries): Heatmap (heatmapCfg: switch over
// mainEnable, disabled until a channel is chosen, "Edit Channel" ->
// HeatmapChannelsDialog), People Counting (flowCross) and Zone Crowd
// Monitoring (flowRegion), whose switches are hidden; their rows open
// FlowRulesDialog. "Not set up yet. Open the settings." while an application
// has nothing configured (no rules). On an NVR the camera's own rules come
// from its channel; the NVR's own (channel -1, the *Host features) show when
// the NVR lists them.
SettingsCard {
    id: pf
    readonly property var heat: page.feat("heatmapCfg")
    readonly property var cross: page.feat("flowCross")
    readonly property var region: page.feat("flowRegion")
    readonly property var crossHost: page.isNvr ? page.feat("flowCrossHost") : null
    readonly property var regionHost: page.isNvr ? page.feat("flowRegionHost") : null
    readonly property string unset: qsTr("Not set up yet. Open the settings.")
    visible: heat !== null || cross !== null || region !== null || crossHost !== null || regionHost !== null
    title: qsTr("Customer Flow Analysis")
    description: qsTr("Choose what to count, then set it up or turn it on.")

    function rulesHint(v) {
        var n = v && v.items ? v.items.length : 0;
        return n === 0 ? pf.unset : qsTr("%n rule(s)", "", n);
    }

    SettingsItem {
        visible: pf.heat !== null
        label: qsTr("Heatmap")
        hint: pf.heat && Number(pf.heat.enableBitmap) === 0 ? pf.unset
              : qsTr("Shows where there is a lot of movement and where there is little.")
        RowLayout {
            spacing: Theme.spacing
            ToggleSwitch {
                accessibleName: qsTr("Heatmap")
                enabled: page.isAdmin && pf.heat !== null && Number(pf.heat.enableBitmap) !== 0
                checked: pf.heat !== null && pf.heat.mainEnable === true
                onToggled: (on) => Devices.writeFeature(page.deviceRow, "heatmapCfg",
                                                        { mainEnable: on, enableBitmap: pf.heat.enableBitmap })
            }
            ActionButton {
                text: pf.heat && Number(pf.heat.enableBitmap) !== 0 ? qsTr("Edit Channel") : qsTr("Add Channel")
                enabled: page.isAdmin
                onClicked: heatmapChannelsDialog.openFor(page.deviceRow, pf.heat)
            }
        }
    }
    ActionRow {
        visible: pf.cross !== null
        label: qsTr("People Counting")
        hint: pf.rulesHint(pf.cross)
        button: qsTr("Settings")
        enabledCtl: page.isAdmin
        onClicked: flowRulesDialog.openFor(page.deviceRow, "flowCross", pf.cross)
    }
    ActionRow {
        visible: pf.region !== null
        label: qsTr("Zone Crowd Monitoring")
        hint: pf.rulesHint(pf.region)
        button: qsTr("Settings")
        enabledCtl: page.isAdmin
        onClicked: flowRulesDialog.openFor(page.deviceRow, "flowRegion", pf.region)
    }
    ActionRow {
        visible: pf.crossHost !== null
        label: qsTr("People Counting") + " (" + qsTr("NVR") + ")"
        hint: pf.rulesHint(pf.crossHost)
        button: qsTr("Settings")
        enabledCtl: page.isAdmin
        onClicked: flowRulesDialog.openFor(page.deviceRow, "flowCrossHost", pf.crossHost)
    }
    ActionRow {
        visible: pf.regionHost !== null
        label: qsTr("Zone Crowd Monitoring") + " (" + qsTr("NVR") + ")"
        hint: pf.rulesHint(pf.regionHost)
        button: qsTr("Settings")
        enabledCtl: page.isAdmin
        onClicked: flowRulesDialog.openFor(page.deviceRow, "flowRegionHost", pf.regionHost)
    }
}
