import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core
import "../../components/TimeText.js" as TimeText

// A DeviceSettingsPage section: `page` and the page's dialogs resolve
// through the page that loads it.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    spacing: 16
    readonly property bool noData: page.recReady && Object.keys(page.rec).length === 0
    EmptyCard { visible: parent.noData; text: qsTr("The device didn't send its recording settings. Try again in a moment.") }
    EmptyCard { visible: !page.recReady; text: qsTr("Loading…") }
    // The Record switch group, AI detection enhancement, then the alarm group
    // (schedule, automatic extension, post-recording) and the timer group
    // (continuous schedule). Schedules: recordSchedule feature (cmds 81/82),
    // (NVR channel Record switch); both hide on an IFTTT/linkage camera.
    // Pre-record has no row here, and overwrite is the Storage page's; the
    // pack duration is the NVR-wide Record page's (NvrRecordSection). Behind
    // an NVR the channel's recording follows the NVR's Record switch.
    SettingsCard {
        id: recCard
        visible: page.recReady && !parent.noData
                 && (page.feat("recordEnable") === null || page.feat("recordEnable").mainSwitch === true)
        title: qsTr("Recording")
        description: qsTr("Keep recordings to look back at.")
        readonly property var rs: page.feat("recordSchedule")
        readonly property var rr: rs && rs.range ? rs.range : ({})
        readonly property bool legacy: rs !== null && rs.scheduleVersion === 1
        readonly property var tt: rs && rs.timeTable ? rs.timeTable : []
        readonly property bool ifttt: rr.ifttt === true
        // The camera Record page (a lone camera, or a Home Hub camera); NVR
        // channels have the NVR's channel list switch instead.
        readonly property bool ipcPage: !page.isNvr || page.hostIsHub
        // The switch's route. 'self' = the record schedule's enable, else
        // 'md' = the MD config's own record entry (md.ver), else 'pir' =
        // "rec" in the RF alarm's handle (pir.ver), else no switch.
        readonly property var mdSelf: page.feat("mdRecordSelf")
        readonly property var rfRec: page.feat("rfAlarmRec")
        readonly property string recSource: !ipcPage ? ""
            : rs !== null && rr.supportRecordSchedule === true ? "self"
            : mdSelf !== null ? "md" : rfRec !== null ? "pir" : ""
        readonly property bool srcOn: recSource === "self" ? rs.enable === true
            : recSource === "md" ? (mdSelf.channels || [])[0] === true
            : recSource === "pir" ? rfRec.rec === true : false
        // Scene mode (page.sceneTaskOf): the current scene decides the task.
        readonly property var sceneStat: page.feat("sceneStatus")
        readonly property var sceneTask: ipcPage ? page.sceneTaskOf("record", page.camera.channel || 0) : undefined
        readonly property bool sceneCtl: sceneTask !== undefined
        // Power supply (reference): a battery camera (on its own or behind a
        // hub; never the NVR/hub itself) that reports its power-supply status
        // offers pre-recording and the timer group only while it is on mains
        // ("normal").
        readonly property var batt: page.feat("batteryInfo")
        readonly property bool psGate: batt !== null
            && batt.range !== undefined && batt.range.supportAdapterMode === true && batt.hasPowerSupplyStatus === true
        readonly property bool mainsOk: !psGate || batt.powerSupplyStatus === "normal"
        // Timer recording support: continuous recording, not IFTTT, and the
        // power-supply rule.
        readonly property bool timerSupport: rs !== null && rs.supportContinuousRecording === true && !ifttt && mainsOk
        // NVR channels: the schedule's enable.
        readonly property bool on: ipcPage ? (sceneCtl ? sceneTask === true : (ifttt || srcOn))
                                           : rs !== null && rs.enable === true
        // The record type (sceneAlarm.record has 'timer') picks the alarm
        // group or, where timer recording is supported (V2 or the timer
        // schedule), the timer group.
        readonly property var sa: page.feat("sceneAlarm")
        readonly property bool sceneTimer: sa !== null && (sa.record || []).indexOf("timer") >= 0
        readonly property bool sceneTimerOk: pmr.supportPowerMode === true || pmr.supportPowerModeV2 === true
                                             || timerSupport
        readonly property bool sceneAlarmGroup: sceneCtl && on && (!sceneTimer || !sceneTimerOk)
        readonly property bool sceneTimerGroup: sceneCtl && on && sceneTimer && sceneTimerOk
        readonly property var sceneTypes: tt.map(function(e) { return e.type; }).filter(function(t) { return t !== "timer"; })
        function sceneAlert() { page.sceneAlert(); }
        // switchRecord (through the battery-mode check as 'recEnabled');
        // turning it on re-reads the battery pack where smart power mode is
        // supported.
        function switchRecord(v) {
            if (sceneCtl) {
                sceneAlert();
                return;
            }
            page.batteryDiyWrite("recEnabled", () => {
                if (recSource === "self") {
                    Devices.writeFeature(page.deviceRow, "recordSchedule", { "enable": v });
                } else if (recSource === "md") {
                    var c = (mdSelf.channels || []).slice();
                    c[0] = v;
                    Devices.writeFeature(page.deviceRow, "mdRecordSelf", { "channels": c });
                } else if (recSource === "pir") {
                    Devices.writeFeature(page.deviceRow, "rfAlarmRec", { "rec": v });
                }
                if (v && (pmr.supportPowerMode === true || pmr.supportPowerModeV2 === true))
                    page.readFeature(page.deviceRow, "largeBatteryInfo");
            });
        }
        // Recording on, a large-battery camera, and no battery pack version.
        readonly property var lbi: page.feat("largeBatteryInfo")
        readonly property var bi: page.feat("batteryInfo")
        readonly property bool needDisableSmart: ipcPage && srcOn && bi !== null && bi.range !== undefined
                                                 && bi.range.supportLargeBattery === true
                                                 && lbi !== null && lbi.version === ""
        function anyHour(t) { return String(t || "").replace(/0/g, "").length > 0; }
        readonly property bool alarmOn: tt.some(function(e) { return (legacy || e.type !== "timer") && anyHour(e.valueTable); })
        readonly property bool timerOn: tt.some(function(e) { return e.type === "timer" && anyHour(e.valueTable); })
        // In scene mode the alarm group's extras always show with it and the
        // schedules are the scene's (no schedule cells).
        readonly property bool alarmExtras: sceneCtl ? sceneAlarmGroup
                                                     : (on && (rr.supportRecordSchedule !== true || alarmOn)) || ifttt
        readonly property bool scheduleRow: on && rr.supportRecordSchedule === true && !ifttt && !sceneCtl
        readonly property bool continuousRow: on && timerSupport
                                              && !sceneCtl
        // NVR channel:'s Record switch (schedule enable). Camera page: (shown
        // while the route is supported and the camera isn't IFTTT,
        // record.enable.support), scene-locked in scene mode.
        SwitchRow { label: recCard.ipcPage ? qsTr("Camera Recording") : qsTr("Record")
            visible: recCard.ipcPage ? recCard.recSource !== "" && !recCard.ifttt : recCard.rs !== null
            enabledCtl: page.isAdmin; checked: recCard.ipcPage ? recCard.on : recCard.rs !== null && recCard.rs.enable === true
            onCommit: (v) => {
                if (recCard.ipcPage) {
                    recCard.switchRecord(v);
                    return;
                }
                page.batteryDiyWrite("recEnabled",
                                     () => Devices.writeFeature(page.deviceRow, "recordSchedule", { "enable": v }));
            } }
        // Timer adds 'timer' to sceneAlarm.record, Alarm removes it.
        EnumRow {
            visible: recCard.sceneCtl && recCard.on
            label: qsTr("Recording Type")
            hint: recCard.sceneTimer ? qsTr("Device keeps recording.") : qsTr("Starts recording when something moves.")
            enabledCtl: page.isAdmin && recCard.sa !== null
            options: ["timer", "alarm"]
            labels: [qsTr("Timer Recording"), qsTr("Alarm Recording")]
            value: recCard.sceneTimer ? "timer" : "alarm"
            onCommit: (v) => {
                var rec = (recCard.sa.record || []).filter(function(t) { return t !== "timer"; });
                if (v === "timer")
                    rec.push("timer");
                var w = Object.assign({}, recCard.sa);
                w.record = rec;
                Devices.writeFeature(page.deviceRow, "sceneAlarm", w);
            } }
        // The record schedule's types (hidden when there are none); is a
        // title-only cell.
        ActionRow {
            visible: (recCard.sceneAlarmGroup || recCard.sceneTimerGroup) && recCard.sa !== null
                     && recCard.sceneTypes.length > 0
            label: recCard.sceneTimer ? qsTr("Event Types to Record") : qsTr("Detection Type")
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: sceneAlarmTypeDialog.openFor(page.deviceRow, recCard.sa, recCard.sceneTypes, recCard.sceneTimer, label, "record",
                                                    page.pirOutOfViewOn(page.deviceRow)) }
        // Shown while timer recording is on or the long-run pre-record is
        // enabled.
        SwitchRow {
            readonly property var ae: page.feat("aiEnhanceDetect")
            visible: ae !== null && recCard.on && (recCard.timerOn || (recCard.pre !== null && recCard.pre.enable === true))
            label: qsTr("AI Detection Enhancement")
            hint: qsTr("AI makes detection more reliable while the camera records ahead or on schedule.")
            enabledCtl: page.isAdmin; checked: ae !== null && ae.mode === "on"
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "aiEnhanceDetect", { "mode": v ? "on" : "off" }) }
        SettingsSubHeader { text: qsTr("Alarm Recording")
            visible: recCard.scheduleRow || autoExt.visible || postRec.visible || trigRec.visible || recCard.preShown }
        ActionRow {
            visible: recCard.scheduleRow
            label: recCard.legacy ? qsTr("Schedule") : qsTr("Motion Recording Schedule")
            hint: recCard.legacy ? qsTr("Record differently at different times.")
                                 : qsTr("Choose which events are recorded, and when.")
            tag: recCard.alarmOn ? qsTr("On") : qsTr("Off")
            tagStrong: true; tagColor: recCard.alarmOn ? "#2e9e5b" : "#b8434f"
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: page.openRecordSchedule(false) }
        // The camera Record page has no such cell.
        ActionRow {
            id: trigRec
            readonly property var tr: page.feat("mdTriggerRecord")
            readonly property int count: tr && tr.channels ? tr.channels.filter(function(c) { return c === true; }).length : 0
            visible: page.isNvr && tr !== null && recCard.on && !recCard.ifttt
            label: qsTr("Trigger Recording")
            hint: qsTr("Motion on this camera can make others record too. Choose which ones.")
            tag: count > 0 ? qsTr("%n camera(s)", "", count) : ""
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: triggerRecordDialog.openFor(page.deviceRow, tr, page.hostIsHub) }
        // The switch only where there's no post-recording list to hold
        // "Auto".
        SwitchRow {
            id: autoExt
            readonly property var ext: page.feat("aiExtRec")
            visible: ext !== null && postRec.extOk && recCard.alarmExtras && !postRec.listOk
            label: qsTr("Automatic Recording Extension")
            hint: qsTr("Let AI keep recording until the event is over.")
            enabledCtl: page.isAdmin; checked: ext !== null && ext.enable === true
            onCommit: (v) => page.batteryDiyWrite("aiExtendRecord",
                                                  () => Devices.writeFeature(page.deviceRow, "aiExtRec", { "enable": v })) }
        // The device's <timeList>, plus "Auto" (AI extended recording) where
        // that's supported. Picking a time writes <recordDelayTime> and turns
        // AI extension off.
        EnumRow {
            id: postRec
            readonly property var pr: page.feat("postRecordTime")
            readonly property var ext: page.feat("aiExtRec")
            // Battery cameras: on mains power, where the camera reports it,
            // neither post-recording nor AI extension is offered; behind a
            // Home Hub, AI extension also needs the battery mode's
            // <aiExtendRecord>.
            readonly property var bi: page.feat("batteryInfo")
            readonly property var bm: page.feat("batteryMode")
            readonly property bool onMains: bi !== null && bi.range !== undefined && bi.range.supportAdapterMode === true
                                            && bi.hasPowerSupplyStatus === true && bi.powerSupplyStatus === "normal"
            readonly property bool extOk: pr !== null && pr.range !== undefined && pr.range.supportAIExtendRecord === true
                                          && (bi === null || (!onMains && (!page.hostIsHub
                                              || (bi.range !== undefined && bi.range.supportBatteryMode === true
                                                  && bm !== null && bm.supportAiExtendRecord === true))))
            readonly property bool autoOk: extOk
            readonly property var times: pr === null ? [] : (pr.timeList && pr.timeList.length > 0 ? pr.timeList
                                                             : (pr.range ? pr.range.fallback || [] : []))
            readonly property bool listOk: times.length > 0 && !onMains
            function human(s) { return TimeText.words(s); }
            visible: listOk && recCard.alarmExtras
            label: qsTr("Post-recording Duration")
            hint: qsTr("How long to keep recording once the movement has stopped.")
            enabledCtl: page.isAdmin
            options: times.map(String).concat(autoOk ? ["auto"] : [])
            labels: times.map(human).concat(autoOk ? [qsTr("Auto")] : [])
            value: {
                var v = autoOk && ext !== null && ext.enable === true ? "auto" : String(parseInt(page.rec.recordDelayTime || "0"));
                return options.indexOf(v) >= 0 || options.length === 0 ? v : options[0];
            }
            // Both go through the battery-mode check as recordTimeSec (a time
            // skips the check for the follow-up extension off).
            onCommit: (v) => {
                if (v === "auto") {
                    page.batteryDiyWrite("recordTimeSec",
                                         () => Devices.writeFeature(page.deviceRow, "aiExtRec", { "enable": true }));
                    return;
                }
                const ok = autoOk;
                page.batteryDiyWrite("recordTimeSec", () => {
                    Devices.writeBcConfig(page.deviceRow, 54, 55, { "recordDelayTime": parseInt(v) });
                    if (ok)
                        Devices.writeFeature(page.deviceRow, "aiExtRec", { "enable": false });
                });
            } }
        // On the camera page it closes the alarm group (the scene page's
        // alarm group too), shown with the group while the record schedule
        // has an alarm table; an NVR channel has it on its General page, for
        // psd-super only, so here it shows for that user regardless of the
        // alarm group. The page: the switch, then while it is on
        // (supportLongRunPreRecord.settings.visible = enable) the stop
        // battery level, the pre-recording time (a slider over preTimeRange,
        // else the preTime list), the frame rate and the schedule 8469.
        readonly property var pre: page.feat("preRecord")
        // Camera page: with the alarm group (and on mains where that
        // applies); in scene mode inside the scene's alarm group, on the raw
        // range flag.
        readonly property bool preShown: pre !== null
            && (ipcPage ? (sceneCtl ? sceneAlarmGroup : alarmExtras && mainsOk)
                        : page.userRole === "psd-super")
        readonly property bool preOn: preShown && pre.enable === true
        SwitchRow {
            visible: recCard.preShown
            label: qsTr("Pre-recording")
            hint: qsTr("Also keeps the moments before motion. This can use more battery.")
            enabledCtl: page.isAdmin; checked: recCard.pre !== null && recCard.pre.enable === true
            onCommit: (v) => page.switchPreRecord(v) }
        ActionRow {
            visible: recCard.preShown
            label: qsTr("Learn more...")
            button: qsTr("Open")
            onClicked: Qt.openUrlExternally("https://support.reolink.com/hc/en-us/articles/34885802627225-Introduction-to-Pre-record-of-Reolink-Battery-powered-Cameras/") }
        // writes straight to the store (no battery-mode check).
        SliderRow {
            visible: recCard.preOn
            label: qsTr("Stop pre-recording below")
            hint: qsTr("At this battery level or below, recording ahead stops.")
            enabledCtl: page.isAdmin; unit: "%"
            from: recCard.pre && recCard.pre.powerThresholdRange ? recCard.pre.powerThresholdRange.min : 10
            to: recCard.pre && recCard.pre.powerThresholdRange ? recCard.pre.powerThresholdRange.max : 80
            value: recCard.pre ? recCard.pre.powerThreshold : 0
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "preRecord", { "powerThreshold": v }) }
        // preTimeRange -> slider, else the preTime list (humanized seconds);
        // both write straight to the store.
        SliderRow {
            visible: recCard.preOn && recCard.pre.preTimeRange !== undefined
            label: qsTr("Pre-recording time")
            hint: qsTr("Keeps the moments before an alarm too.")
            enabledCtl: page.isAdmin; unit: "s"
            from: recCard.pre && recCard.pre.preTimeRange ? recCard.pre.preTimeRange.min : 0
            to: recCard.pre && recCard.pre.preTimeRange ? recCard.pre.preTimeRange.max : 0
            value: recCard.pre ? recCard.pre.preTime : 0
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "preRecord", { "preTime": v }) }
        EnumRow {
            visible: recCard.preOn && recCard.pre.preTimeRange === undefined
            label: qsTr("Pre-recording time")
            hint: qsTr("Keeps the moments before an alarm too.")
            enabledCtl: page.isAdmin
            readonly property var list: recCard.pre ? recCard.pre.preTimeList || [] : []
            options: list.map(String)
            labels: list.map(function(t) { return postRec.human(t); })
            value: recCard.pre ? String(recCard.pre.preTime) : ""
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "preRecord", { "preTime": parseInt(v) }) }
        ActionRow {
            visible: recCard.preOn
            label: qsTr("Frame Rate (fps)")
            hint: qsTr("A higher bitrate looks smoother but uses more battery.")
            tag: recCard.pre && recCard.pre.fps <= 5 ? String(recCard.pre.fps) : ""
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: preRecordFps.openFor(recCard.pre, qsTr("Frame Rate")) }
        // Always On, else Custom (enabled/total).
        ActionRow {
            visible: recCard.preOn
            label: qsTr("Schedule")
            readonly property var plans: recCard.pre ? recCard.pre.planTime || [] : []
            tag: !recCard.pre || recCard.pre.mode === "alwaysOn" ? qsTr("Always On")
                 : qsTr("Custom") + (plans.length > 0 ? "(%1/%2)".arg(plans.filter(function(e) { return e.enable; }).length).arg(plans.length) : "")
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: preRecordPlan.openFor(recCard.pre) }
        SettingsSubHeader { text: qsTr("Timer Recording"); visible: recCard.continuousRow }
        ActionRow {
            visible: recCard.continuousRow
            label: qsTr("Continuous Recording Schedule")
            hint: qsTr("Choose the hours when the camera records without a break.")
            // 24/7 = every hour set (the editor's schedule switch off).
            readonly property bool always: recCard.tt.some(function(e) { return e.type === "timer" && e.valueTable === "1".repeat(168); })
            tag: always ? qsTr("24/7") : recCard.timerOn ? qsTr("Scheduled") : qsTr("Off")
            tagStrong: true; tagColor: recCard.timerOn ? "#2e9e5b" : "#b8434f"
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: page.openRecordSchedule(true) }
        // The camera page shows them while timer recording is on; the NVR
        // channel's card whenever it shows.'s "Disable" value is
        // recCard.needDisableSmart.
        readonly property var pm: page.feat("powerMode")
        readonly property var pmr: pm && pm.range ? pm.range : ({})
        readonly property bool pmShown: sceneCtl ? sceneTimerGroup && pm !== null
                                                 : continuousRow && pm !== null && (page.isNvr || timerOn)
        ActionRow {
            visible: recCard.pmShown && recCard.pmr.supportPowerMode === true
            label: qsTr("Smart Battery Mode")
            hint: qsTr("Records with fewer frames as the battery runs down, so it lasts longer.")
            tag: recCard.needDisableSmart ? qsTr("Disable") : recCard.pm && recCard.pm.mode ? qsTr("On") : qsTr("Off")
            button: qsTr("Open…"); enabledCtl: !recCard.needDisableSmart
            onClicked: smartBatteryDialog.open() }
        // Frame rate, then the low-battery stop.
        ActionRow {
            visible: recCard.pmShown && recCard.pmr.supportPowerModeV2 === true
            label: qsTr("Scheduled Recording Frame Rate (fps)")
            hint: qsTr("Fewer frames: less smooth, but easy on the battery. Good for recording for hours.")
            tag: recCard.pm ? String(recCard.pm.fps) : ""
            button: qsTr("Change…"); enabledCtl: page.isAdmin
            onClicked: page.openPowerModeFps(qsTr("Scheduled Recording Frame Rate (fps)")) }
        SliderRow {
            visible: recCard.pmShown && recCard.pmr.supportPowerModeV2 === true
            label: qsTr("Stop Scheduled Recording at Low Battery")
            hint: qsTr("At this battery level, recording on schedule stops.")
            enabledCtl: page.isAdmin
            // 0-100 with the range's stops.
            from: 0; to: 100
            value: recCard.pm ? recCard.pm.lowPercent : 0
            unit: "%"
            onCommit: (v) => {
                const p = recCard.pm;
                const s = p && p.maxPercent > p.minPercent ? Math.max(p.minPercent, Math.min(p.maxPercent, v)) : v;
                Devices.writeFeature(page.deviceRow, "powerMode", { "lowPercent": s });
            } }
    }
    // Camera Images: a standalone camera's photoRecord (wire 479/480) when
    // its <photoRecord> bit 0 is set, for admin users only (hub cameras and
    // other roles don't get it). The count and schedule rows show while the
    // switch is on.
    SettingsCard {
        id: photoCard
        readonly property var pr: page.feat("photoRecord")
        visible: pr !== null && page.camera.standalone === true && page.isAdmin
        title: qsTr("Camera Images")
        SwitchRow {
            label: qsTr("Image")
            hint: qsTr("Also takes still pictures and stores them on the microSD card.")
            enabledCtl: page.isAdmin; checked: photoCard.pr !== null && photoCard.pr.enable === true
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "photoRecord", { "enable": v }) }
        EnumRow {
            visible: photoCard.pr !== null && photoCard.pr.enable === true
            label: qsTr("Snapshot count")
            hint: qsTr("How many pictures to take for each alarm.")
            enabledCtl: page.isAdmin
            options: photoCard.pr ? (photoCard.pr.numberOfPhotoRange || []).map(function(n) { return String(n); }) : []
            // Blank while the count is 0.
            value: photoCard.pr && photoCard.pr.numberOfPhoto ? String(photoCard.pr.numberOfPhoto) : ""
            onCommit: (v) => {
                if (parseInt(v) !== photoCard.pr.numberOfPhoto)
                    Devices.writeFeature(page.deviceRow, "photoRecord", { "numberOfPhoto": parseInt(v) });
            } }
        ActionRow {
            visible: photoCard.pr !== null && photoCard.pr.enable === true
            label: qsTr("Schedule")
            hint: qsTr("Customize detection types & schedule.")
            button: qsTr("Edit…"); enabledCtl: page.isAdmin
            onClicked: photoSchedule.openFor(page.deviceRow, photoCard.pr.timeTable || [], [],
                qsTr("Choose what makes the camera take a picture, and when."), {}) }
    }
    // titled "Time Lapse Gallery" for a user who can't change it.
    SettingsCard {
        readonly property var tlf: page.feat("timeLapse")
        readonly property bool canModify: page.isAdmin && !(tlf && tlf.range && tlf.range.nvrOrHub && page.camera.online !== true)
        visible: tlf !== null && tlf.range !== undefined && tlf.range.pageVisible === true
        title: canModify ? qsTr("Time Lapse") : qsTr("Time Lapse Gallery")
        ActionRow {
            label: qsTr("Capture hour-long or day-long events into minute-long videos or photo albums.")
            button: qsTr("Open")
            onClicked: timeLapseDialog.openFor(page.deviceRow)
        }
    }
    SportsModeCard { Layout.fillWidth: true }
    // Timed Sleep: next to Time Lapse in the group.
    TimedSleepCard { Layout.fillWidth: true }
}
