import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "../components/TimeText.js" as TimeText

// The working mode picker.
//  * Without supportAdapterMode: "Battery Mode", the battery modes of
//    batteryMode range.mode (both groups, titled Wake on Motion / Always On,
//    when the camera has V2 modes, AIDelayModeV2 in the normal list, and AOV
//    modes; else the normal list), in order
//  The tab in force opens first.
//  * "Recommended": the battery list's recommendMode ([] with noRecommend;
//    empty -> balancedMoniteringMode, optimizedMoniteringModeV2) united with
//    the wired one.
//  Custom then reads the wired custom config.
//  * Under diyMode: PIR Sensor, its trigger interval and sensitivity (the
//    ranges are rfAlarmCfg's, which the PIR port reads: until then the page's
//    defaults 5-120 s and 0-100), then Camera Recording with Post-recording
//    Duration. Under custom: Camera Recording over the wired custom config.
//  * The record rows, each shown while Camera Recording is on (or in scene
//    mode): Automatic Recording Extension (supportAiExtendRecord without a
//    post-record list), Post-recording Duration, the alarm schedule
//    (batteryMode timeTable with supportTimeTable, the wired typeScheduleList
//    with recordCfg supportRecordSchedule; titled Schedule for a legacy
//    record schedule, else Motion Recording Schedule; the record editor's
//    types; a legacy save replaces the table, else merges by type), the
//    continuous schedule (the timer entry; supportTimeTable, wired
//    recordSchedule supportContinuousRecording; not in scene mode) and Frame
//    Rate (powerModeFps over powerMode's fps list; supportPowerModeFps and
//    supportPowerMode). diyMode shows post-record + alarm, wired custom alarm
//    + timer.
//  * diyModeV2 / aovDiyModeV2 get Customize: diyModeV2 = PIR Sensor without
//    sensitivity, then recording with the extension and post-record;
//    aovDiyModeV2 = recording with the continuous schedule and frame rate,
//    then while recording is on Pre-recording (longRunModeEnable,
//    supportLongRunModeEnable and preRecord support) with its Frame Rate
//    (longRunModeFps over preRecord's range; shown up to 5) and Schedule
//    (supportPlanTime: batteryMode preRecordCfg).
AppDialog {
    id: dlg
    width: Math.min(720, (Overlay.overlay ? Overlay.overlay.width : 720) - 80)
    height: Math.min(760, (Overlay.overlay ? Overlay.overlay.height : 760) - 80)
    header: Text {
        text: dlg.wired ? qsTr("Working Mode") : qsTr("Battery Mode")
        color: Theme.text; font.pixelSize: 14; font.bold: true
        topPadding: 16; leftPadding: 16; rightPadding: 16
    }
    footer: DialogButtonBox {
        buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
        background: Rectangle { color: "transparent" }
        ActionButton { text: qsTr("Close"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
    }

    readonly property var bi: page.feat("batteryInfo")
    readonly property var bm: page.feat("batteryMode")
    readonly property var aw: page.feat("adapterWorkMode")
    readonly property var diy: page.feat("adapterWorkModeDiy")
    readonly property var pr: page.feat("postRecordTime")
    readonly property var rs: page.feat("recordSchedule")
    readonly property var pm: page.feat("powerMode")
    readonly property var pre: page.feat("preRecord")
    readonly property bool legacySchedule: rs !== null && rs.scheduleVersion === 1
    function anyHour(t) { return String(t || "").replace(/0/g, "").length > 0; }
    function alarmOn(tt) { return (tt || []).some(function(e) { return (legacySchedule || e.type !== "timer") && anyHour(e.valueTable); }); }
    function timerOn(tt) { return (tt || []).some(function(e) { return e.type === "timer" && anyHour(e.valueTable); }); }
    // Legacy replaces, else by type (known types only).
    function mergeTable(cur, w, replace) {
        if (replace) return w;
        return (cur || []).map(function(e) {
            for (var j = 0; j < w.length; j++)
                if (w[j].type === e.type) return { "type": e.type, "valueTable": w[j].valueTable };
            return e;
        });
    }
    property bool schedWired: false
    property bool schedTimer: false
    function scheduleTable(wiredSrc) {
        return wiredSrc ? (diy !== null ? diy.typeScheduleList || [] : []) : (bm !== null ? bm.timeTable || [] : []);
    }
    function openAlarmSchedule(wiredSrc) {
        schedWired = wiredSrc; schedTimer = false;
        var rr = rs !== null && rs.range ? rs.range : ({});
        var tt = scheduleTable(wiredSrc);
        if (tt.length === 0) tt = [{ "type": "other", "valueTable": "0".repeat(168) }];
        if (!legacySchedule) tt = tt.filter(function(e) { return e.type !== "timer"; });
        var on = [];
        if (rr.supportTimingRecord) on.push("timer");
        if (rr.alarmInPortCount > 0) on.push("pir");
        if (rr.md) on.push("md");
        modeSchedule.openFor(page.deviceRow, tt, [],
            qsTr("Choose which events are recorded, and when."), {
                "legacy": legacySchedule, "legacyTypes": on,
                "legacyDescriptions": rr.supportTimingRecord
                    ? { "alarm": qsTr("Records motion during the hours you choose."),
                        "timer": qsTr("Records nonstop during the hours you choose, and marks where something moved.") }
                    : qsTr("Record differently at different times.")
            });
    }
    function openTimerSchedule(wiredSrc) {
        schedWired = wiredSrc; schedTimer = true;
        var tt = scheduleTable(wiredSrc).filter(function(e) { return e.type === "timer"; });
        modeSchedule.openFor(page.deviceRow, tt, [],
            qsTr("Records during the hours you choose, unless the battery is low."),
            { "title": qsTr("Timer Schedule") });
    }
    readonly property var rg: bi !== null && bi.range ? bi.range : ({})
    readonly property bool wired: rg.supportAdapterMode === true
    readonly property bool powered: bi !== null && bi.powerSupplyStatus === "normal"
    readonly property var rangeMode: bm !== null && bm.rangeMode ? bm.rangeMode : ({ "normal": [], "aov": [] })
    readonly property bool v2: (rangeMode.normal || []).indexOf("AIDelayModeV2") >= 0
    readonly property bool aov: (rangeMode.aov || []).length > 0
    readonly property bool normalOnly: !v2

    readonly property var order: ["longrunMode", "balancedMoniteringMode", "optimizedMoniteringMode", "backupMode",
        "diyMode", "balancedMoniteringModeV2", "optimizedMoniteringModeV2", "AIDelayModeV2", "diyModeV2",
        "preRecordModeV2", "lowFpsRecordModeV2", "aovDiyModeV2", "alarm_based", "continuous", "custom"]
    function titleOf(m) {
        switch (m) {
        case "optimizedMoniteringMode": return qsTr("Optimal Surveillance Mode");
        case "longrunMode": return qsTr("Power Saving Mode");
        case "balancedMoniteringMode": return qsTr("Smart Power Mode");
        case "diyMode": case "diyModeV2": case "aovDiyModeV2": case "custom": return qsTr("Custom Mode");
        case "optimizedMoniteringModeV2": return qsTr("Detection Priority Mode");
        case "balancedMoniteringModeV2": return qsTr("Power-Saving Mode");
        case "AIDelayModeV2": return qsTr("AI-Powered Extended Recording Mode");
        case "backupMode": return qsTr("Battery Backup Mode");
        case "preRecordModeV2": return qsTr("Pre-recording Mode");
        case "lowFpsRecordModeV2": case "continuous": return qsTr("Continous Recording Mode");
        case "alarm_based": return qsTr("Alarm Recording Mode");
        default: return "";
        }
    }
    function descriptionOf(m) {
        switch (m) {
        case "optimizedMoniteringMode": return qsTr("Records every movement so nothing is missed. Uses more battery.");
        case "longrunMode": return qsTr("Ignores motion and only works as a doorbell. The battery lasts longest this way.");
        case "balancedMoniteringMode": return qsTr("A short break after each detection, so one event doesn't set it off again and again. Saves battery.");
        case "diyMode": case "diyModeV2": return qsTr("Records motion the way you set it up. How long the battery lasts depends on that.");
        case "optimizedMoniteringModeV2": return qsTr("Records when something moves and a while longer. Uses a fair amount of battery.");
        case "balancedMoniteringModeV2": return qsTr("Alerts you once, then rests a moment instead of repeating itself. Saves the most battery, so it suits cold weather or a low charge.");
        case "AIDelayModeV2": return qsTr("AI records each event from start to finish. Drains the battery fast.");
        case "backupMode": return qsTr("Records motion on battery for around 2 hours, which helps in a power cut.");
        case "preRecordModeV2": return qsTr("Also keeps the moments before motion, so you see how it began. Drains the battery fast.");
        case "lowFpsRecordModeV2": case "continuous": return qsTr("Records all day and night. Drains the battery fast.");
        case "aovDiyModeV2": return qsTr("Records all the time, the way you set it up. How long the battery lasts depends on that.");
        case "alarm_based": return qsTr("Starts recording when something moves, and AI keeps it going until the event is over.");
        case "custom": return qsTr("Your own settings decide what is recorded and how long the battery lasts.");
        default: return "";
        }
    }
    function sorted(list) {
        var out = [];
        for (var i = 0; i < order.length; i++)
            if ((list || []).indexOf(order[i]) >= 0 && titleOf(order[i]) !== "")
                out.push(order[i]);
        return out;
    }
    readonly property var recommended: {
        var b = bm !== null && bm.recommendMode ? bm.recommendMode : [];
        b = b.indexOf("noRecommend") >= 0 ? [] : b.length === 0 ? ["balancedMoniteringMode", "optimizedMoniteringModeV2"] : b;
        var a = aw !== null && aw.recommendMode ? aw.recommendMode : [];
        a = a.indexOf("noRecommend") >= 0 ? [] : a;
        return b.concat(a.filter(function(x) { return b.indexOf(x) < 0; }));
    }
    // [{ group, mode }] for the battery list.
    readonly property var batteryRows: {
        var out = [], groups = (!wired && v2 && aov) ? ["normal", "aov"] : ["normal"];
        for (var g = 0; g < groups.length; g++) {
            var l = sorted(rangeMode[groups[g]]);
            for (var i = 0; i < l.length; i++)
                out.push({ "group": i === 0 && groups.length > 1 ? groups[g] : "", "mode": l[i] });
        }
        return out;
    }
    readonly property var wiredRows: sorted(aw !== null ? aw.rangeAdapterWorkMode : []).map(function(m) { return { "group": "", "mode": m }; })

    onAboutToShow: tabs.currentIndex = wired && powered ? 1 : 0

    function pickBattery(m) {
        if (bm !== null && m === bm.mode) return;
        // N: mode alone unless only V1 modes and no adapter modes.
        if (!normalOnly || aov || v2 || wired)
            Devices.writeFeature(page.deviceRow, "batteryMode", { "mode": m, "modeOnly": true });
        else
            Devices.writeFeature(page.deviceRow, "batteryMode", { "mode": m });
    }
    function pickWired(m) {
        if (aw !== null && m === aw.adapterWorkMode) return;
        Devices.writeFeature(page.deviceRow, "adapterWorkMode", { "adapterWorkMode": m });
    }
    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, err) {
            if (row === page.deviceRow && ok && command === "feature:adapterWorkMode"
                    && dlg.aw !== null && dlg.aw.adapterWorkMode === "custom")
                Devices.fetchFeature(page.deviceRow, "adapterWorkModeDiy");
        }
    }

    component ModeCard: Rectangle {
        id: card
        property string mode: ""
        property string group: ""
        property bool selected: false
        signal picked()
        default property alias extra: extraCol.data
        Layout.fillWidth: true
        implicitHeight: col.implicitHeight + 20
        radius: Theme.radius
        color: selected ? Theme.navActive : Theme.surfaceAlt
        border.color: selected ? Theme.accent : Theme.border
        ColumnLayout {
            id: col
            x: 12; y: 10; width: parent.width - 24
            spacing: 4
            RowLayout {
                Layout.fillWidth: true
                Text { text: dlg.titleOf(card.mode); color: Theme.text; font.pixelSize: 13; font.bold: true }
                Rectangle {
                    visible: dlg.recommended.indexOf(card.mode) >= 0
                    radius: 3; color: Theme.accentDim
                    implicitWidth: rec.implicitWidth + 10; implicitHeight: rec.implicitHeight + 4
                    Text { id: rec; anchors.centerIn: parent; text: qsTr("Recommended"); color: Theme.text; font.pixelSize: 10 }
                }
                Item { Layout.fillWidth: true }
                Text { visible: card.selected; text: "✓"; color: Theme.accent; font.pixelSize: 14; font.bold: true }
            }
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: dlg.descriptionOf(card.mode); color: Theme.textMuted; font.pixelSize: 12
            }
            ColumnLayout { id: extraCol; Layout.fillWidth: true; visible: card.selected; spacing: 4 }
        }
        MouseArea {
            anchors.fill: parent; z: -1
            enabled: page.isAdmin && !card.selected
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: card.picked()
        }
    }
    component GroupTitle: Text {
        Layout.fillWidth: true; Layout.topMargin: 6
        color: Theme.textSoft; font.pixelSize: 12; font.bold: true
    }
    component FooterTip: Text {
        Layout.fillWidth: true; Layout.topMargin: 6; wrapMode: Text.WordWrap
        color: Theme.textMuted; font.pixelSize: 12
    }

    // PIR Sensor + Camera Recording under diyMode.
    component DiyExtras: ColumnLayout {
        Layout.fillWidth: true
        spacing: 2
        property bool showSensitivity: true
        property bool v2: false
        // the PIR rows' ranges from rfAlarmCfg (intervalSecMin / Max, default
        // 5-120 s; range.sensitivity.value, default 0-100).
        readonly property var rf: page.feat("rfAlarmCfg")
        readonly property int iMin: rf !== null && rf.intervalUseRange === true ? rf.intervalSecMin : 5
        readonly property int iMax: rf !== null && rf.intervalUseRange === true ? rf.intervalSecMax : 120
        readonly property bool sRange: rf !== null && rf.sensValid === true
                                       && (rf.sensiAbility & 1) !== 0
        readonly property int sMin: sRange ? 1 : 0
        readonly property int sMax: 100
        readonly property bool pirOn: dlg.bm !== null && dlg.bm.pirEnable === true
        readonly property int sens: dlg.bm !== null && dlg.bm.pirSensitive !== undefined ? dlg.bm.pirSensitive : sMin
        SwitchRow {
            visible: dlg.rg.pir === true
            label: qsTr("PIR Sensor"); enabledCtl: page.isAdmin; checked: pirOn
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "batteryMode", { "pirEnable": v })
        }
        SliderRow {
            visible: dlg.rg.pir === true && pirOn
            label: qsTr("PIR Sensor Trigger Interval")
            hint: qsTr("How long to wait before motion can set it off again.")
            from: iMin; to: iMax; unit: qsTr("s"); enabledCtl: page.isAdmin
            value: dlg.bm !== null && dlg.bm.pirCdSec !== undefined ? dlg.bm.pirCdSec : iMin
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "batteryMode", { "pirCdSec": v })
        }
        SliderRow {
            visible: showSensitivity && dlg.rg.pir === true && pirOn && dlg.bm !== null && dlg.bm.supportPirSensitive === true
            label: qsTr("Sensitivity")
            hint: sens > Math.floor((sMax - sMin) / 3 * 2)
                  ? qsTr("High: reacts even to small movements, such as someone creeping about far away.")
                  : sens < Math.floor((sMax - sMin) / 3)
                    ? qsTr("Low: reacts only to large movements, such as passing cars or people close by.")
                    : qsTr("Medium: also reacts to things like pets, or a person a little way off.")
            from: sMin; to: sMax; enabledCtl: page.isAdmin; value: sens
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "batteryMode", { "pirSensitive": v })
        }
        RecordRows { recOn: dlg.bm !== null && dlg.bm.recEnable === true; battery: true; showAlarm: !v2; showAiDelay: v2 }
    }
    // Camera Recording, then (battery) Post-recording Duration (not behind an
    // NVR).
    component RecordRows: ColumnLayout {
        Layout.fillWidth: true
        spacing: 2
        property bool recOn: false
        property bool battery: false
        property bool showPost: battery
        property bool showAiDelay: false
        property bool showAlarm: false
        property bool showTimer: false
        property bool showFps: false
        readonly property bool open_: recOn || scene
        readonly property var table: dlg.scheduleTable(!battery)
        readonly property var times: dlg.pr === null ? [] : (dlg.pr.timeList && dlg.pr.timeList.length > 0 ? dlg.pr.timeList
                                                             : (dlg.pr.range ? dlg.pr.range.fallback || [] : []))
        // f (battery mode Auto).
        readonly property bool supplyKnown: dlg.wired && dlg.bi !== null && dlg.bi.hasPowerSupplyStatus === true
        readonly property bool postOk: times.length > 0 && !(supplyKnown && dlg.powered) && !(page.isNvr && !page.hostIsHub)
        readonly property bool autoOk: dlg.rg.supportBatteryMode === true && dlg.bm !== null && dlg.bm.supportAiExtendRecord === true
                                       && (!page.isNvr || (dlg.pr !== null && dlg.pr.range !== undefined
                                                           && dlg.pr.range.supportAIExtendRecord === true))
        function human(s) { return TimeText.words(s); }
        // n / o: with the scene config in force no switch, the rows always.
        readonly property bool scene: page.sceneConfigActive("record")
        visible: dlg.rg.record === true
        SwitchRow {
            visible: !scene
            label: qsTr("Camera Recording"); enabledCtl: page.isAdmin; checked: recOn
            onCommit: (v) => battery ? Devices.writeFeature(page.deviceRow, "batteryMode", { "recEnable": v })
                                     : Devices.writeFeature(page.deviceRow, "adapterWorkModeDiy", { "recEnable": v })
        }
        SwitchRow {
            visible: showAiDelay && open_ && autoOk && !postOk
            label: qsTr("Automatic Recording Extension")
            hint: qsTr("Let AI keep recording until the event is over.")
            enabledCtl: page.isAdmin
            checked: dlg.bm !== null && dlg.bm.aiExtendRecord === 1
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "batteryMode", { "aiExtendRecord": v ? 1 : 0 })
        }
        EnumRow {
            visible: battery && showPost && open_ && postOk
            label: qsTr("Post-recording Duration")
            hint: qsTr("How long to keep recording once the movement has stopped.")
            enabledCtl: page.isAdmin
            options: times.map(String).concat(autoOk ? ["auto"] : [])
            labels: times.map(human).concat(autoOk ? [qsTr("Auto")] : [])
            value: {
                // b: Auto by aiExtendRecord alone; not offered -> first.
                var v = dlg.bm !== null && dlg.bm.aiExtendRecord === 1 ? "auto"
                        : String(dlg.bm !== null ? dlg.bm.recordTimeSec : 0);
                return options.indexOf(v) >= 0 || options.length === 0 ? v : options[0];
            }
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "batteryMode", v === "auto"
                                                  ? { "aiExtendRecord": 1 }
                                                  : { "recordTimeSec": parseInt(v), "aiExtendRecord": 0 })
        }
        ActionRow {
            visible: showAlarm && open_ && (battery ? dlg.bm !== null && dlg.bm.supportTimeTable === true
                                                    : dlg.rs !== null && dlg.rs.range !== undefined && dlg.rs.range.supportRecordSchedule === true)
            label: dlg.legacySchedule ? qsTr("Schedule") : qsTr("Motion Recording Schedule")
            hint: dlg.legacySchedule ? qsTr("Record differently at different times.")
                                     : qsTr("Choose which events are recorded, and when.")
            tag: dlg.alarmOn(table) ? qsTr("On") : qsTr("Off")
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: dlg.openAlarmSchedule(!battery)
        }
        ActionRow {
            visible: showTimer && open_ && !scene
                     && (battery ? dlg.bm !== null && dlg.bm.supportTimeTable === true
                                 // c: not on a hub or NVR camera.
                                 : !page.isNvr && dlg.rs !== null && dlg.rs.supportContinuousRecording === true)
            label: qsTr("Continuous Recording Schedule")
            hint: qsTr("Choose the hours when the camera records without a break.")
            tag: dlg.timerOn(table) ? qsTr("On") : qsTr("Off")
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: dlg.openTimerSchedule(!battery)
        }
        // i: value "<fps>FPS"; the picker "Low Frame Rate", "N fps".
        ActionRow {
            visible: showFps && open_ && dlg.bm !== null && dlg.bm.supportPowerModeFps === true
                     && dlg.rg.supportPowerMode === true
            label: qsTr("Frame Rate")
            tag: dlg.bm !== null ? dlg.bm.powerModeFps + "FPS" : ""
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: modeFps.start()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        TabBar {
            id: tabs
            visible: dlg.wired
            Layout.fillWidth: true
            background: Rectangle { color: "transparent" }
            component ThemedTab: TabButton {
                contentItem: Text {
                    text: parent.text; color: parent.checked ? Theme.text : Theme.textMuted
                    horizontalAlignment: Text.AlignHCenter; font.pixelSize: 13
                }
                background: Rectangle { color: parent.checked ? Theme.surfaceAlt : "transparent"; radius: Theme.radius }
            }
            ThemedTab { text: qsTr("Battery Power") }
            ThemedTab { text: qsTr("Wired Power") }
        }
        ScrollView {
            Layout.fillWidth: true; Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: parent.width
                spacing: 8
                Repeater {
                    model: tabs.currentIndex === 1 && dlg.wired ? dlg.wiredRows : dlg.batteryRows
                    delegate: ColumnLayout {
                        id: rowItem
                        required property var modelData
                        readonly property bool isWired: tabs.currentIndex === 1 && dlg.wired
                        Layout.fillWidth: true
                        spacing: 4
                        GroupTitle {
                            visible: rowItem.modelData.group !== ""
                            text: rowItem.modelData.group === "aov" ? qsTr("Always On") : qsTr("Wake on Motion")
                        }
                        ModeCard {
                            mode: rowItem.modelData.mode
                            selected: rowItem.isWired ? (dlg.aw !== null && dlg.aw.adapterWorkMode === mode)
                                                      : (dlg.bm !== null && dlg.bm.mode === mode)
                            onPicked: rowItem.isWired ? dlg.pickWired(mode) : dlg.pickBattery(mode)
                            DiyExtras { visible: !rowItem.isWired && rowItem.modelData.mode === "diyMode" }
                            RecordRows {
                                visible: rowItem.isWired && rowItem.modelData.mode === "custom" && dlg.rg.record === true
                                recOn: dlg.diy !== null && dlg.diy.recEnable === true
                                showAlarm: true; showTimer: true
                            }
                            ActionButton {
                                visible: !rowItem.isWired && (rowItem.modelData.mode === "diyModeV2" || rowItem.modelData.mode === "aovDiyModeV2")
                                text: qsTr("Customize")
                                onClicked: customDialog.start(rowItem.modelData.mode)
                            }
                        }
                    }
                }
                FooterTip {
                    visible: !dlg.wired
                    text: qsTr("Do you want longer battery life, more complete recordings, or something in between?")
                }
                FooterTip {
                    visible: dlg.wired
                    text: {
                        var batt = qsTr("Battery Power"), wire = qsTr("Wired Power");
                        var onTab = tabs.currentIndex === 1 ? dlg.powered : !dlg.powered;
                        var tab = tabs.currentIndex === 1 ? wire : batt, other = tabs.currentIndex === 1 ? batt : wire;
                        return onTab ? qsTr("Running on %1 right now, so the mode chosen above applies.").arg(tab)
                                     : qsTr("Running on %1 right now. The mode chosen above applies once it runs on %2.").arg(other).arg(tab);
                    }
                }
            }
        }
    }

    // The battery mode's schedules.
    AlarmScheduleDialog {
        id: modeSchedule
        onSaveRequested: (writes, synced) => {
            if (writes.length === 0) return;
            var w = writes[0].timeTable;
            var replace = !dlg.schedTimer && dlg.legacySchedule;
            var merged = dlg.mergeTable(dlg.scheduleTable(dlg.schedWired), w, replace);
            if (dlg.schedWired)
                Devices.writeFeature(page.deviceRow, "adapterWorkModeDiy", { "typeScheduleList": merged });
            else
                Devices.writeFeature(page.deviceRow, "batteryMode", { "timeTable": merged });
        }
    }
    SingleSelectDialog {
        id: modeFps
        property var list: []
        title: qsTr("Low Frame Rate")
        function start() {
            list = dlg.pm !== null && dlg.pm.fpsList ? dlg.pm.fpsList.slice().sort(function(a, b) { return a - b; }) : [];
            options = list.map(function(f) { return f + " fps"; });
            selectedIndex = dlg.bm !== null ? list.indexOf(dlg.bm.powerModeFps) : -1;
            open();
        }
        onPicked: (i) => { if (i >= 0 && i < list.length && (dlg.bm === null || list[i] !== dlg.bm.powerModeFps))
                               Devices.writeFeature(page.deviceRow, "batteryMode", { "powerModeFps": list[i] }); }
    }
    // The battery mode's pre-record frame rate and schedule.
    PowerModeFpsDialog {
        id: modePreFps
        bottomTip: qsTr("Fewer frames per second save battery. More make the video smoother.")
        onPicked: (fps) => { if (dlg.bm === null || fps !== dlg.bm.longRunModeFps)
                                 Devices.writeFeature(page.deviceRow, "batteryMode", { "longRunModeFps": fps }); }
    }
    PreRecordPlanDialog {
        id: modePrePlan
        onToast: (text) => page.toastRequested(text)
        onSaved: (mode, plans) => Devices.writeFeature(page.deviceRow, "batteryMode",
                                                       { "preRecordCfg": { "mode": mode, "planTime": plans } })
    }
    ConfirmDialog {
        id: modePreAsk
        title: qsTr("Enable Pre-Recording")
        message: qsTr("The seconds before motion will be recorded too, which uses more battery. Turn it on?")
        onConfirmed: {
            Devices.writeFeature(page.deviceRow, "batteryMode", { "longRunModeEnable": true });
            preRecordSeen.switchDialogShown = true;
        }
    }
    AppDialog {
        id: customDialog
        property string mode: ""
        function start(m) { mode = m; open(); }
        width: Math.min(600, (Overlay.overlay ? Overlay.overlay.width : 600) - 80)
        header: Text {
            text: qsTr("Custom Mode")
            color: Theme.text; font.pixelSize: 14; font.bold: true
            topPadding: 16; leftPadding: 16; rightPadding: 16
        }
        footer: DialogButtonBox {
            buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
            background: Rectangle { color: "transparent" }
            ActionButton { text: qsTr("Close"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
        }
        readonly property bool recOn: dlg.bm !== null && dlg.bm.recEnable === true
        readonly property bool lrOn: dlg.bm !== null && dlg.bm.longRunModeEnable === true
        readonly property bool preOk: dlg.rg.supportLongRunPreRecord === true
        ColumnLayout {
            width: parent.width
            spacing: 2
            DiyExtras { visible: customDialog.mode === "diyModeV2"; showSensitivity: false; v2: true }
            RecordRows {
                visible: customDialog.mode === "aovDiyModeV2" && dlg.rg.record === true
                recOn: customDialog.recOn; battery: true; showPost: false; showTimer: true; showFps: true
            }
            ColumnLayout {
                visible: customDialog.mode === "aovDiyModeV2" && dlg.rg.record === true && customDialog.recOn
                Layout.fillWidth: true; Layout.topMargin: 12
                spacing: 2
                SwitchRow {
                    visible: dlg.bm !== null && dlg.bm.supportLongRunModeEnable === true && customDialog.preOk
                    label: qsTr("Pre-recording")
                    hint: qsTr("Also keeps the moments before motion. This can use more battery.")
                    enabledCtl: page.isAdmin
                    checked: customDialog.lrOn
                    onCommit: (v) => {
                        if (v && !preRecordSeen.switchDialogShown) { modePreAsk.open(); return; }
                        Devices.writeFeature(page.deviceRow, "batteryMode", { "longRunModeEnable": v });
                    }
                }
                Text {
                    visible: dlg.bm !== null && dlg.bm.supportLongRunModeEnable === true && customDialog.preOk
                    text: qsTr("Learn more...")
                    color: Theme.accent; font.pixelSize: 12; font.underline: true
                    TapHandler { onTapped: Qt.openUrlExternally("https://support.reolink.com/hc/en-us/articles/34885802627225-Introduction-to-Pre-record-of-Reolink-Battery-powered-Cameras/") }
                }
                ActionRow {
                    visible: customDialog.lrOn && dlg.bm !== null && dlg.bm.supportLongRunModeFps === true && customDialog.preOk
                    label: qsTr("Frame Rate (fps)")
                    tag: dlg.bm !== null && dlg.bm.longRunModeFps <= 5 ? String(dlg.bm.longRunModeFps) : ""
                    button: qsTr("Edit…"); enabledCtl: page.isAdmin
                    onClicked: modePreFps.openFor({ "fpsList": dlg.pre ? dlg.pre.fpsList : [], "fpsConfig": dlg.pre ? dlg.pre.fpsConfig : {},
                                                    "recommendFps": dlg.pre ? dlg.pre.recommendFps : undefined, "fps": dlg.bm.longRunModeFps },
                                                  qsTr("Frame Rate"))
                }
                ActionRow {
                    visible: customDialog.lrOn && dlg.bm !== null && dlg.bm.supportPlanTime === true
                    label: qsTr("Schedule")
                    button: qsTr("Edit…"); enabledCtl: page.isAdmin
                    onClicked: {
                        var pc = dlg.bm.preRecordCfg || {};
                        modePrePlan.openFor(Object.assign({}, dlg.pre || {}, { "mode": pc.mode || "alwaysOn", "planTime": pc.planTime || [] }));
                    }
                }
            }
        }
    }
}
