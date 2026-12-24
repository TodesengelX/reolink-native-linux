import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "../../components/TimeText.js" as TimeText

// The camera's PIR Motion Sensor page, feature rfAlarmCfg (cmd 212/213,
// BaichuanFeaturesPir.cpp).
//  * PIR Motion Sensor switch under the siren / no-siren description; turning
//    it off asks first.
//  * With the sensor on: Schedule (range.supportRfSchedule; one "other"
//    table, Alarm Schedule title), Detection Sensitivity (shown here as its
//    own card), Alarm Duration (range.maxAlarmTime list), Trigger Interval as
//    a list (range.interval, when the device gives no seconds range) or as a
//    slider (intervalSecMin/Max).
//  * Enable, sensitivity and interval go through the battery mode's switch to
//    Custom (pirSensitive, pirCdSec); the others write directly. The page's
//    values from the read and range
//  * value.sensitivity exists when the reply had <sensitivity> or
//    <sensiValue> (sensValid). Its value = 101 - sensiValue when rfVersion is
//    4 and sensiAbility bit 0.
//  * range.sensitivity.value is 1-100 with sensiAbility bit 0 (the page's
//    default otherwise: 0-100); exists when not rfVersion 4 and picks the Low
//    / Middle / High slider.
//  Every write sends the whole value back (sendValue / sendOldLevel carry its
//  sensitivity; see buildRfAlarmCfg).
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: sec
    spacing: 16
    readonly property var rf: page.feat("rfAlarmCfg")
    readonly property var rg: rf !== null && rf.range ? rf.range : ({})
    readonly property bool on: rf !== null && rf.enable === true
    readonly property bool whistle: {
        var g = page.feat("detectGates");
        return g !== null && g.range !== undefined && g.range.whistle === true;
    }
    readonly property bool rfV4: rg.rfV4 === true
    readonly property bool hasSens: rf !== null && rf.sensValid === true
    readonly property bool hasValue: hasSens && rfV4 && (rf.sensiAbility & 1) !== 0
    readonly property bool oldLevelMode: hasSens && !rfV4
    readonly property int appValue: hasValue ? 101 - rf.sensiValue : 0
    readonly property int sMin: hasValue ? 1 : 0
    readonly property int sMax: 100
    readonly property var intervals: rf !== null && rg.supportInterval === true ? rf.intervalList : []
    readonly property bool intervalSlider: rf !== null && rf.intervalUseRange === true
    readonly property var alarmTimes: rf !== null && rg.supportMaxAlarmTime === true ? rf.maxAlarmTimeList : []
    readonly property int iMin: rf !== null && intervalSlider ? rf.intervalSecMin : 5
    readonly property int iMax: rf !== null && intervalSlider ? rf.intervalSecMax : 120

    function write(edits, diyKey) {
        var v = {};
        if (sec.hasValue) v.sendValue = sec.appValue;
        if (sec.oldLevelMode) v.sendOldLevel = rf.level;
        Object.assign(v, edits);
        var go = function() { Devices.writeFeature(page.deviceRow, "rfAlarmCfg", v); };
        if (diyKey) page.batteryDiyWrite(diyKey, go);
        else go();
    }
    // F: the Alarm Duration labels.
    function durationLabel(s) {
        if (s === 0) return qsTr("Unlimited");
        if (s < 60) return qsTr("%1Sec").arg(s);
        if (s < 3600) return qsTr("%1Minutes").arg(Math.floor(s / 60));
        return qsTr("%1Hour(s)").arg(Math.floor(s / 3600));
    }
    function intervalLabel(s) { return s === 0 ? qsTr("Unlimited") : TimeText.words(s); }
    function sensHint(v) {
        var lo = Math.floor((sMax - sMin) / 3), hi = Math.floor((sMax - sMin) / 3 * 2);
        return v > hi ? qsTr("High: reacts even to small movements, such as someone creeping about far away.")
             : v < lo ? qsTr("Low: reacts only to large movements, such as passing cars or people close by.")
                      : qsTr("Medium: also reacts to things like pets, or a person a little way off.");
    }
    function levelHint(l) {
        return l === 2 ? qsTr("High: reacts even to small movements, such as someone creeping about far away.")
             : l === 0 ? qsTr("Low: reacts only to large movements, such as passing cars or people close by.")
                       : qsTr("Medium: also reacts to things like pets, or a person a little way off.");
    }

    SettingsCard {
        title: page.labelOf("pir")
        description: sec.whistle
                     ? qsTr("Motion sounds the siren and sends you a notification and an email.")
                     : qsTr("Motion sends you a notification and an email.")
        SwitchRow {
            label: qsTr("PIR Motion Sensor")
            enabledCtl: page.isAdmin && sec.rf !== null
            checked: sec.on
            onCommit: (v) => {
                if (v) sec.write({ "enable": true }, "pirEnable");
                else offAsk.open();
                checked = Qt.binding(function() { return sec.on; });
            }
        }
    }
    SettingsCard {
        visible: sec.on && sec.rg.supportRfSchedule === true
        ActionRow {
            visible: sec.rg.supportRfSchedule === true
            label: qsTr("Schedule")
            button: qsTr("Edit")
            enabledCtl: page.isAdmin
            onClicked: schedule.openFor(page.deviceRow, [{ "type": "other", "valueTable": sec.rf.schedule }], [],
                                        qsTr("Choose which events are recorded, and when."),
                                        { "title": qsTr("Alarm Schedule") })
        }
    }
    SettingsCard {
        visible: sec.on && (sec.rfV4 || sec.hasSens)
        title: qsTr("Detection Sensitivity")
        SwitchRow {
            visible: sec.rfV4
            label: qsTr("Reduce False Alarms")
            hint: qsTr("Turn this on if swaying things, such as branches or flags, keep setting off alarms.")
            enabledCtl: page.isAdmin
            checked: sec.rf !== null && sec.rf.reduceFalseAlarm === true
            onCommit: (v) => sec.write({ "reduceFalseAlarm": v })
        }
        SliderRow {
            visible: sec.hasSens && !sec.oldLevelMode
            label: qsTr("Sensitivity")
            hint: sec.sensHint(sec.appValue)
            from: sec.sMin; to: sec.sMax
            value: sec.appValue
            enabledCtl: page.isAdmin
            onCommit: (v) => sec.write({ "sendValue": v }, "pirSensitive")
        }
        EnumRow {
            visible: sec.oldLevelMode
            label: qsTr("Sensitivity")
            hint: sec.rf !== null ? sec.levelHint(sec.rf.level) : ""
            options: ["0", "1", "2"]
            labels: [qsTr("Low"), qsTr("Middle"), qsTr("High")]
            value: sec.rf !== null ? String(sec.rf.level) : ""
            enabledCtl: page.isAdmin
            onCommit: (v) => sec.write({ "sendOldLevel": parseInt(v) }, "pirSensitive")
        }
    }

    SettingsCard {
        visible: sec.on && (sec.alarmTimes.length > 0 || (sec.intervals.length > 0 && !sec.intervalSlider))
        EnumRow {
            visible: sec.alarmTimes.length > 0
            label: qsTr("Alarm Duration")
            hint: qsTr("The alarm stops after this time.")
            options: sec.alarmTimes.map(t => String(t))
            labels: sec.alarmTimes.map(t => sec.durationLabel(t))
            value: sec.rf !== null ? String(sec.rf.maxAlarmTime) : ""
            blankWhenEmpty: true
            enabledCtl: page.isAdmin
            onCommit: (v) => sec.write({ "maxAlarmTime": parseInt(v) })
        }
        EnumRow {
            visible: sec.intervals.length > 0 && !sec.intervalSlider
            label: qsTr("Trigger Interval")
            hint: qsTr("After an alarm, the sensor rests for this long.")
            options: sec.intervals.map(t => String(t))
            labels: sec.intervals.map(t => sec.intervalLabel(t))
            value: sec.rf !== null ? String(sec.rf.interval) : ""
            blankWhenEmpty: true
            enabledCtl: page.isAdmin
            onCommit: (v) => sec.write({ "interval": parseInt(v) }, "pirCdSec")
        }
    }
    // the interval slider is a group of its own.
    SettingsCard {
        visible: sec.on && sec.intervalSlider
        SliderRow {
            visible: sec.intervalSlider
            label: qsTr("PIR Sensor Trigger Interval")
            hint: qsTr("How long to wait before motion can set it off again.")
            from: sec.iMin; to: sec.iMax; unit: qsTr("Sec")
            value: sec.rf !== null && sec.rf.interval !== undefined ? sec.rf.interval : sec.iMin
            enabledCtl: page.isAdmin
            onCommit: (v) => sec.write({ "interval": v }, "pirCdSec")
        }
    }
    ConfirmDialog {
        id: offAsk
        title: qsTr("Turning off PIR Sensor")
        message: qsTr("The device won't notice motion any more. Turn it off?")
        confirmLabel: qsTr("Confirm")
        onConfirmed: sec.write({ "enable": false }, "pirEnable")
    }
    AlarmScheduleDialog {
        id: schedule
        onSaveRequested: (writes, synced) => {
            if (writes.length === 0) return;
            var t = writes[0].timeTable.filter(e => e.type === "other");
            if (t.length > 0) sec.write({ "schedule": t[0].valueTable });
        }
    }
}
