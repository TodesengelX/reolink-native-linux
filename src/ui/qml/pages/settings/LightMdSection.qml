import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// An IoT light's Motion Detection page: one sensitivity slider over the RF
// alarm (feature rfAlarmIot = rfAlarmCfg without the PIR gate, cmd 212/213).
//  * Value: rfAlarmCfg.value.sensitivity.value, default 0 (our appValue, as
//    on the PIR page); bounds range.sensitivity (1-100 with sensiAbility bit
//    0, else 0-100; PirSection notes).
//  * Write on release: the whole value with sensitivity.value set and
//    value.schedule deleted (no <timeBlockList>); a failure toasts.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: md
    spacing: 16
    readonly property var rf: page.feat("rfAlarmIot")
    readonly property bool rfV4: rf !== null && rf.range !== undefined && rf.range.rfV4 === true
    readonly property bool hasValue: rf !== null && rf.sensValid === true && rfV4 && (rf.sensiAbility & 1) !== 0
    readonly property int appValue: hasValue ? 101 - rf.sensiValue : 0
    readonly property int sMin: rf !== null && (rf.sensiAbility & 1) !== 0 ? 1 : 0

    function levelHint(v) {
        return v <= 33 ? qsTr("Low: reacts only to large movements, such as passing cars or people close by.")
             : v <= 66 ? qsTr("Medium: also reacts to things like pets, or a person a little way off.")
                       : qsTr("High: reacts even to small movements, such as someone creeping about far away.");
    }

    SettingsCard {
        title: qsTr("Motion Detection")
        description: qsTr("Also changes when motion turns the light on.")
        SliderRow {
            label: qsTr("Sensitivity")
            hint: md.levelHint(md.appValue)
            from: md.sMin; to: 100
            value: md.appValue
            enabledCtl: page.isAdmin && md.rf !== null
            onCommit: (v) => {
                var w = { "sensValid": true, "sendValue": v, "noSchedule": true };
                if (md.rf.sensValid === true && !md.rfV4) w.sendOldLevel = md.rf.level;
                Devices.writeFeature(page.deviceRow, "rfAlarmIot", w);
            }
        }
    }
}
