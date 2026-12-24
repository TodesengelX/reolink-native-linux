import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "ArmingRules.js" as AR

// Arming Rules ("Surveillance Rule", list). The id list (685), then the rules
// two ids at a time; a failed read keeps the list as it was. Each row: name,
// the rule type tag (Alarm "Events", Time "Continuous (Within Schedule)"),
// every time period and the switch. New Rule past min(linakgeMaxNum, 31)
// toasts the limit. Not ported: the Action Settings cell (a menu of the Email
// / FTP / Siren / Cloud pages, which sit in Notifications here); its hint is
// shown.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: sec
    spacing: 16

    readonly property var idsCfg: page.feat("iftttIds")
    readonly property var range: sec.idsCfg && sec.idsCfg.range ? sec.idsCfg.range : ({})
    readonly property int maxRules: Math.min(sec.idsCfg ? sec.idsCfg.linkageMaxNum : 32, 31)
    readonly property int maxTimes: sec.idsCfg ? sec.idsCfg.timeRangeMaxNum : 10
    property var rules: []
    property var collecting: []
    property int pendingReads: 0
    property bool readFailed: false
    property var toggling: ({})
    readonly property var dayNames: [qsTr("Sun."), qsTr("Mon."), qsTr("Tue."), qsTr("Wed."), qsTr("Thu."), qsTr("Fri."), qsTr("Sat.")]

    function refresh() { page.readFeature(page.deviceRow, "iftttIds"); }
    function readRules(ids) {
        sec.collecting = [];
        sec.readFailed = false;
        sec.pendingReads = Math.ceil(ids.length / 2);
        if (sec.pendingReads === 0) {
            sec.rules = [];
            return;
        }
        for (var i = 0; i < ids.length; i += 2)
            page.readFeature(page.deviceRow, "iftttRules", { "ids": ids.slice(i, i + 2) });
    }
    function setEnable(rule, on) {
        var t = Object.assign({}, sec.toggling);
        t[rule.id] = true;
        sec.toggling = t;
        var r = JSON.parse(JSON.stringify(rule));
        r.enable = on;
        Devices.writeFeature(page.deviceRow, "iftttUpdate", r);
    }

    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.deviceRow) return;
            if (name === "iftttIds" && supported && value && value.ids) {
                sec.readRules(value.ids);
            } else if (name === "iftttRules" && sec.pendingReads > 0) {
                sec.pendingReads--;
                if (supported && value && value.rules)
                    sec.collecting = sec.collecting.concat(value.rules);
                else
                    sec.readFailed = true;
                if (sec.pendingReads === 0 && !sec.readFailed)
                    sec.rules = sec.collecting;
            }
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:iftttUpdate" || Object.keys(sec.toggling).length === 0)
                return;
            sec.toggling = ({});
            if (!ok)
                page.toastRequested(qsTr("Operation failed. Please try again."));
            sec.refresh();
        }
    }

    SettingsCard {
        Layout.fillWidth: true
        title: qsTr("Surveillance Rule")
        description: qsTr("Choose what should happen. Works only once %1 is set up.")
                         .arg(qsTr("Email Alerts") + " & " + qsTr("FTP"))

        Text {
            Layout.fillWidth: true
            visible: sec.rules.length === 0
            text: qsTr("No rules.")
            color: Theme.textMuted; font.pixelSize: 13
        }
        Repeater {
            model: sec.rules
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: Theme.spacing
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        text: modelData.name
                        color: Theme.text; font.pixelSize: 13; font.bold: true
                        Layout.fillWidth: true; elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        color: Theme.textMuted; font.pixelSize: 12
                        text: (modelData.timer ? qsTr("Continuous (Within Schedule)") : qsTr("Events")) + "  |  "
                              + (modelData.timeRange || []).map(function(t) {
                                    return AR.rangeText(t, sec.dayNames, qsTr("Daily"));
                                }).join(" ")
                    }
                }
                ActionButton {
                    text: qsTr("Edit")
                    enabled: page.isAdmin
                    onClicked: editor.openFor(modelData)
                }
                Switch {
                    checked: modelData.enable === true
                    enabled: Object.keys(sec.toggling).length === 0
                    onToggled: sec.setEnable(modelData, checked)
                }
            }
        }
        ActionRow {
            label: ""
            // The header button once rules exist.
            button: sec.rules.length === 0 ? qsTr("Add") : qsTr("New Rule")
            onClicked: {
                if (sec.rules.length >= sec.maxRules)
                    page.toastRequested(qsTr("The rule list is full."));
                else
                    editor.openFor(null);
            }
        }
    }

    ArmingRuleDialog {
        id: editor
        range: sec.range
        maxTimes: sec.maxTimes
        onSaved: sec.refresh()
    }
}
