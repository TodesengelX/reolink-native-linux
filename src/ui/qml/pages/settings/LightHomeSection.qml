import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// An IoT light's home page (device type 11).
//  The round on/off button (cmd 288, our toggleLight), state.
//  Slider over range.colorTemperature (0-100).
//  * Brightness: slider over range.brightness.
//  A card select of four fixed modes with the picked mode's own rows:
//  nightSmartMode -> Light Duration (range.duration); alwaysOnAtNight ->
//  Alarm modes switch + Alert Brightness + Alert Duration
//  (alwaysOnAtNightMultiBrightness); scheduleMode -> the schedule list and
//  its editor (LightScheduleDialog); manual -> enable false. The value shows
//  the mode's title while enabled, else Manual.
//  * DC Output and the Status LED: see their cards below.
//  Schedules: with range.supportScheduleModeV2 each item is written alone
//  over wire 608 (feature floodlightTaskV2Set) and the list re-read (607);
//  without it the whole scheduleModeSchedule goes back through cmd 290.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: home
    spacing: 16
    readonly property var wl: page.feat("whiteLed")
    readonly property var wr: wl !== null && wl.range ? wl.range : ({})
    readonly property bool v2: wr.supportScheduleModeV2 === true
    readonly property var v2cfg: page.feat("floodlightTaskV2")
    readonly property var dc: page.feat("dcOutPut")
    readonly property var led: page.feat("ledState")
    readonly property var gates: page.feat("lightGates")
    property bool ledWrite: false
    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:ledState" || !home.ledWrite)
                return;
            home.ledWrite = false;
            page.toastRequested(ok ? qsTr("Switched.") : qsTr("Operation failed. Please try again."));
        }
    }
    // In the order of the day.
    readonly property var schedules: {
        if (!home.v2)
            return home.wl !== null && home.wl.scheduleModeSchedule ? home.wl.scheduleModeSchedule : [];
        var list = home.v2cfg && home.v2cfg.scheduleList ? home.v2cfg.scheduleList : [];
        return Array.from(list).sort((a, b) => 60 * (a.time.hour - b.time.hour) + a.time.min - b.time.min);
    }
    readonly property int maxSchedules: home.v2 ? (home.v2cfg ? home.v2cfg.maxNumber : 0)
                                                : (home.wl !== null ? home.wl.scheduleModeScheduleMaxNum : 0)
    readonly property var modes: ["nightSmartMode", "alwaysOnAtNight", "scheduleMode", "manual"]
    readonly property var modeTitles: ({ "nightSmartMode": qsTr("Smart Mode"), "alwaysOnAtNight": qsTr("Night Mode"),
                                         "scheduleMode": qsTr("Scheduled Mode"), "manual": qsTr("Manual") })
    readonly property var modeHints: ({
        "nightSmartMode": qsTr("In the dark, motion turns the light on for a while."),
        "alwaysOnAtNight": qsTr("Lit whenever it's dark. Motion makes it switch to alert mode."),
        "scheduleMode": qsTr("The light follows the hours you set."),
        "manual": qsTr("Only you turn the light on and off. It never does so by itself.") })
    readonly property string current: home.wl === null ? "" : home.wl.enable === true ? (home.wl.mode || "") : "manual"
    readonly property var mb: home.wl !== null && home.wl.alwaysOnAtNightMultiBrightness
                              ? home.wl.alwaysOnAtNightMultiBrightness : ({})
    // range.duration: type 11 = the fixed list, then the configList's
    // (repeats dropped).
    readonly property var durations: home.wl === null ? []
        : (home.wr.typeDurationList || []).concat(home.wl.hasDurationList ? home.wl.durationList : [])
            .filter((d, i, l) => l.indexOf(d) === i)
    readonly property var dayShort: ({ "sunday": qsTr("Sunday"), "monday": qsTr("Monday"), "tuesday": qsTr("Tuesday"),
                                       "wednesday": qsTr("Wednesday"), "thursday": qsTr("Thursday"),
                                       "friday": qsTr("Friday"), "saturday": qsTr("Saturday") })
    property string busyOp: ""
    // The dialog's write (floodlightTaskV2Set or whiteLed): goes back only on
    // success; a failure toasts and keeps the editor open.
    property bool dialogWrite: false

    function write(v) { Devices.writeFeature(page.deviceRow, "whiteLed", v); }
    function writeItem(item) {
        home.busyOp = "floodlightTaskV2Set";
        Devices.writeFeature(page.deviceRow, "floodlightTaskV2Set", item);
    }
    function pad(n) { return ("0" + n).slice(-2); }
    // no days = Only Once, else "Every " + the day names.
    function daysText(days) {
        if (!days || days.length === 0) return qsTr("Only Once");
        return qsTr("Every") + " " + days.map((d) => home.dayShort[d] || d).join(", ");
    }
    function setValid(i, on) {
        var item = JSON.parse(JSON.stringify(home.schedules[i]));
        item.valid = on;
        if (home.v2) {
            item.op = "modify";
            home.writeItem(item);
        } else {
            var l = JSON.parse(JSON.stringify(home.schedules));
            l[i] = item;
            home.write({ "scheduleModeSchedule": l });
        }
    }
    function addSchedule() {
        if (home.schedules.length >= home.maxSchedules) {
            page.toastRequested(qsTr("No more can be added."));
            return;
        }
        schedDlg.openFor(-1);
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || home.busyOp === "" || command !== "feature:" + home.busyOp)
                return;
            var op = home.busyOp;
            home.busyOp = "";
            if (home.dialogWrite) {
                home.dialogWrite = false;
                schedDlg.writeDone(ok);
            }
            if (!ok)
                page.toastRequested(qsTr("Operation failed. Please try again."));
            else if (op === "floodlightTaskV2Set")
                page.readFeature(page.deviceRow, "floodlightTaskV2");
        }
    }

    EmptyCard { visible: !page.sectionLoaded; text: qsTr("Loading…") }
    EmptyCard { visible: page.sectionLoaded && home.wl === null; text: qsTr("This light didn't send its settings.") }

    SettingsCard {
        visible: page.sectionLoaded && home.wl !== null
        title: page.camera.name || qsTr("Light")
        SwitchRow { label: qsTr("Light")
            enabledCtl: page.isAdmin
            checked: page.camera.lightOn === true
            onCommit: (v) => Devices.toggleLight(page.deviceRow) }
        SliderRow { visible: home.wr.supportColorTemperature === true
            label: qsTr("Color Temperature")
            from: 0; to: 100
            value: home.wl !== null ? home.wl.colorTemperature : 0
            enabledCtl: page.isAdmin
            onCommit: (v) => home.write({ "colorTemperature": v }) }
        SliderRow { label: qsTr("Brightness"); unit: "%"
            from: home.wl !== null ? home.wl.brightnessMin : 0
            to: home.wl !== null && home.wl.brightnessMax > home.wl.brightnessMin ? home.wl.brightnessMax : 100
            value: home.wl !== null ? home.wl.brightness : 0
            enabledCtl: page.isAdmin
            onCommit: (v) => home.write({ "brightness": v }) }
    }

    SettingsCard {
        visible: page.sectionLoaded && home.wl !== null
        title: qsTr("Light Mode")
        EnumRow { label: qsTr("Light Mode")
            hint: home.modeHints[home.current] || ""
            enabledCtl: page.isAdmin
            options: home.modes
            labels: home.modes.map((m) => home.modeTitles[m])
            blankWhenEmpty: true
            value: home.modes.indexOf(home.current) >= 0 ? home.current : ""
            onCommit: (v) => {
                if (v === home.current) return;
                home.write(v === "manual" ? { "enable": false } : { "enable": true, "mode": v });
            } }
        EnumRow { visible: home.current === "nightSmartMode" && home.durations.length > 0
            label: qsTr("Light Duration")
            hint: qsTr("How long it stays lit after the motion stops:")
            enabledCtl: page.isAdmin
            options: home.durations.map((d) => String(d))
            labels: home.durations.map((d) => page.humanizeSeconds(d))
            blankWhenEmpty: true
            value: home.wl !== null ? String(home.wl.duration) : ""
            onCommit: (v) => home.write({ "duration": parseInt(v) }) }
        SwitchRow { visible: home.current === "alwaysOnAtNight"
            label: qsTr("Alarm modes")
            enabledCtl: page.isAdmin
            checked: home.mb.enable === true
            onCommit: (v) => home.write({ "alwaysOnAtNightMultiBrightness": Object.assign({}, home.mb, { "enable": v }) }) }
        SliderRow { visible: home.current === "alwaysOnAtNight" && home.mb.enable === true
            label: qsTr("Alert Brightness"); unit: "%"
            from: home.wl !== null && home.wl.multiMax > home.wl.multiMin ? home.wl.multiMin : 0
            to: home.wl !== null && home.wl.multiMax > home.wl.multiMin ? home.wl.multiMax : 100
            value: home.mb.alarmBrightness || 0
            enabledCtl: page.isAdmin
            onCommit: (v) => home.write({ "alwaysOnAtNightMultiBrightness": Object.assign({}, home.mb, { "alarmBrightness": v }) }) }
        EnumRow { visible: home.current === "alwaysOnAtNight" && home.mb.enable === true
            readonly property var list: [5, 10, 20, 30, 45, 60, 120, 180, 240, 300, 600]
            label: qsTr("Alert Duration")
            hint: qsTr("How long it stays lit after the motion stops:")
            enabledCtl: page.isAdmin
            options: list.map((d) => String(d))
            labels: list.map((d) => page.humanizeSeconds(d))
            blankWhenEmpty: true
            value: String(home.mb.alarmDelay || 0)
            onCommit: (v) => home.write({ "alwaysOnAtNightMultiBrightness": Object.assign({}, home.mb, { "alarmDelay": parseInt(v) }) }) }
        // one row per schedule (light on/off icon, time, days, enable switch;
        // tap to edit), then the add button.
        Repeater {
            model: home.current === "scheduleMode" ? home.schedules : []
            SettingsItem {
                required property var modelData
                required property int index
                label: (modelData.action ? qsTr("Turn on Light") : qsTr("Turn off Light")) + " · "
                       + home.pad(modelData.time.hour) + ":" + home.pad(modelData.time.min)
                hint: home.daysText(modelData.dayMap)
                ActionButton { text: qsTr("Edit"); enabled: page.isAdmin; onClicked: schedDlg.openFor(index) }
                ToggleSwitch {
                    enabled: page.isAdmin && home.busyOp === ""
                    checked: modelData.valid === true
                    accessibleName: qsTr("Schedule")
                    onToggled: (on) => home.setValid(index, on)
                }
            }
        }
        ActionRow { visible: home.current === "scheduleMode"
            label: qsTr("Schedules")
            hint: home.maxSchedules > 0 ? qsTr("%1 of %2").arg(home.schedules.length).arg(home.maxSchedules) : ""
            button: qsTr("Add…")
            enabledCtl: page.isAdmin
            onClicked: home.addSchedule() }
    }

    // DC Output: gated on <dcCtrl> (feature dcOutPut). Each change asks first
    // (open / close texts); the write then re-reads. A tip explains the
    // switch; here it is the card's description.
    SettingsCard {
        visible: home.dc !== null && page.lightSuper
        title: qsTr("DC Output")
        description: qsTr("Feeds a camera with up to 12W from the light. Anything above that switches it off by itself. The light's brightness changes when you use this.")
        SwitchRow {
            label: qsTr("DC Output")
            // exceptionReason "overload" -> the orange subtitle.
            hint: home.dc !== null && home.dc.exceptionReason === "overload"
                  ? qsTr("The DC output was overloaded, so it's off now.") : ""
            hintIsWarning: true
            enabledCtl: page.isAdmin
            checked: home.dc !== null && home.dc.enable === true
            onCommit: (v) => {
                dcAsk.want = v;
                dcAsk.open();
                checked = Qt.binding(function() { return home.dc !== null && home.dc.enable === true; });
            }
        }
    }
    // The row opens a page; here it is a card.
    SettingsCard {
        visible: home.gates !== null && home.gates.range !== undefined && home.gates.range.power === true
                 && home.led !== null && home.led.lightState !== undefined
        title: qsTr("Status LED")
        description: qsTr("Shows whether the light has power.")
        EnumRow { label: qsTr("Status LED")
            hint: home.led === null ? "" : home.led.lightState === "close" ? qsTr("Status LEDs remain off.")
                  : home.led.lightState === "open" ? qsTr("Status LEDs remain on.") : ""
            // Has no role check; "Switched." / failure toast below.
            options: ["close", "open"]
            labels: [qsTr("Close"), qsTr("Enable")]
            value: home.led !== null ? (home.led.lightState || "") : ""
            onCommit: (v) => { home.ledWrite = true; Devices.writeFeature(page.deviceRow, "ledState", { "lightState": v }); } }
    }
    ConfirmDialog {
        id: dcAsk
        property bool want: false
        calm: true
        title: want ? qsTr("Enable DC Output") : qsTr("Disable DC Output")
        message: want
            ? qsTr("A camera can draw up to 12W from the light. Above that, the power is cut by itself. The light's brightness will change.")
            : qsTr("A camera that gets its power from the light will go off. The light's brightness may change too.")
        confirmLabel: qsTr("Yes")
        onConfirmed: Devices.writeFeature(page.deviceRow, "dcOutPut", { "enable": dcAsk.want })
    }

    LightScheduleDialog {
        id: schedDlg
        schedules: home.schedules
        v2: home.v2
        onWriteItem: (item) => { home.dialogWrite = true; home.writeItem(item); }
        onWriteList: (list) => {
            home.dialogWrite = true;
            home.busyOp = "whiteLed";
            home.write({ "scheduleModeSchedule": list });
        }
    }
}
