import QtQuick
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Display -> Day and night, laid out.
// - night vision mode cameras: the switch strategy (auto by threshold or by
//   schedule), the Day picture (bdDayCtrl, scene dayColor) and the night
//   vision rows.
// - others: the day/night mode, the light and shadow parameter entries and,
//   in Auto, the threshold. `page` and `disp` (DisplaySection) resolve
//   through the loading page.
SettingsCard {
    id: dn
    readonly property var img: page.img
    readonly property bool nvmOn: disp.gate("nvm")
    readonly property var dnt: disp.dnt
    readonly property var nvm: disp.nvm
    readonly property var nvs: disp.nvs
    // bdDayCtrl <bdDayColor>, bdNightCtrl <bdNight>, bdColorNightCtrl
    // <bdNightColor>; lightShadow.<type>.support is the block being in the
    // reply.
    readonly property var tags: ({ "bdDayCtrl": "bdDayColor", "bdNightCtrl": "bdNight",
                                   "bdColorNightCtrl": "bdNightColor" })
    function hasBd(type) { return disp.has(dn.tags[type] + "/mode"); }
    readonly property bool dayOk: hasBd("bdDayCtrl")
    readonly property bool nightOk: hasBd("bdNightCtrl")
    readonly property bool colorNightOk: hasBd("bdColorNightCtrl")
    readonly property bool lightShadow: disp.gate("brightDark")
    readonly property var ispModes: disp.ispOk(0) ? ["auto", "color", "blackAndWhite"] : []
    readonly property var legacyModes: {
        var m = [];
        if (dayOk && nightOk) m.push("auto");
        if (nightOk) m.push("blackAndWhite");
        if (dayOk && (colorNightOk || !nightOk)) m.push("color");
        return m;
    }
    readonly property var modeOptions: ispModes.length ? ispModes : legacyModes
    // A single legacy mode is the mode.
    readonly property string curMode: !ispModes.length && legacyModes.length === 1
        ? legacyModes[0] : String(img["DayNight/mode"] || "")
    // Support / mode.support.
    readonly property bool modeShown: !nvmOn && disp.has("DayNight/mode")
        && (ispModes.length > 1 || (!ispModes.length && legacyModes.length > 0))
    readonly property var paramEntries: {
        var out = [];
        if (nvmOn) {
            // the Day picture next to the night vision entry.
            if (dayOk) out.push({ "type": "bdDayCtrl", "scene": "dayColor", "title": qsTr("Day") });
            return out;
        }
        if (!lightShadow) return out;
        var types = curMode === "blackAndWhite" ? ["bdNightCtrl"]
                  : curMode === "auto" ? ["bdDayCtrl", "bdNightCtrl"]
                  : ["bdDayCtrl"].concat(colorNightOk ? ["bdColorNightCtrl"] : []);
        var scenes = { "bdDayCtrl": "dayColor", "bdNightCtrl": "nightBw", "bdColorNightCtrl": "nightColor" };
        for (var i = 0; i < types.length; i++) {
            var t = types[i];
            if (!hasBd(t)) continue;
            var title = t === "bdDayCtrl" ? (curMode === "color" && !colorNightOk ? qsTr("Color View") : qsTr("Day Color"))
                      : t === "bdNightCtrl" ? (curMode === "blackAndWhite" ? qsTr("B&W") : qsTr("Night B&W"))
                      : qsTr("Night Color");
            out.push({ "type": t, "scene": scenes[t], "title": title });
        }
        return out;
    }
    // Auto = "custom"; schedule only when the camera lists it and sends a
    // schedule.
    readonly property bool scheduleOk: dnt !== null && dnt.modes.indexOf("schedule") >= 0 && dnt.schedule !== undefined
    readonly property string strategy: dnt && dnt.mode === "schedule" ? "schedule" : "custom"
    // the threshold shows in Auto (night vision: in auto strategy).
    readonly property bool thresholdShown: dnt !== null
        && (nvmOn ? strategy === "custom" : String(img["DayNight/mode"] || "") === "auto")
    // Initial value 50.
    readonly property int thresholdDefault: 50
    function hhmm(h, m) { return (h < 10 ? "0" : "") + h + ":" + (m < 10 ? "0" : "") + m; }

    visible: nvmOn || (page.imgReady && !disp.noImg && disp.has("DayNight/mode")
                       && (ispModes.length > 1 || lightShadow || disp.gate("threshold")))
             || (disp.dnt === null && disp.isp.dayNightThreshold !== undefined)
    title: qsTr("Day and night")
    collapsible: true
    stateKey: "display/daynight"

    // ---- Day/night mode ---------------------------------------------------
    EnumRow { label: qsTr("Mode"); enabledCtl: page.isAdmin
        visible: dn.modeShown
        options: dn.modeOptions
        labels: options.map(function (m) {
            return m === "auto" ? qsTr("Auto") : m === "color" ? qsTr("Color") : qsTr("Black & White"); })
        value: dn.curMode
        hint: dn.curMode === "auto" ? qsTr("Color by day, black and white when it gets dark.")
            : dn.curMode === "color" ? (dn.colorNightOk ? qsTr("Color at all times, with color night vision after dark.")
                                                        : qsTr("Color, day and night. Dark scenes can look grainy."))
            : dn.curMode === "blackAndWhite" ? qsTr("Black and white, day and night.") : ""
        onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "DayNight/mode": v }) }

    // ---- Switch settings (night vision mode cameras) ----------------------
    EnumRow { label: qsTr("Switch Settings"); enabledCtl: page.isAdmin
        visible: dn.nvmOn && dn.dnt !== null
        options: ["custom"].concat(dn.scheduleOk ? ["schedule"] : [])
        labels: options.map(function (m) { return m === "schedule" ? qsTr("Scheduled Switch") : qsTr("Auto Switch"); })
        value: dn.strategy
        hint: dn.strategy === "schedule" ? qsTr("Night vision runs between the hours you set.")
                                         : qsTr("Night vision starts when it gets dark.")
        onCommit: (v) => {
            if (v === dn.strategy) return;
            if (v !== "schedule") { page.saveDnt({ "mode": v }); return; }
            // A missing schedule becomes 06:00 day / 18:00 night.
            page.saveDnt({ "mode": v, "schedule": Object.assign({ "dayStartHour": 6, "dayStartMinute": 0,
                "nightStartHour": 18, "nightStartMinute": 0 }, dn.dnt.schedule || {}) });
        } }
    InfoRow { label: qsTr("Active Time")
        visible: dn.nvmOn && dn.dnt !== null && dn.strategy === "schedule" && dn.dnt.schedule !== undefined
        readonly property var s: dn.dnt && dn.dnt.schedule ? dn.dnt.schedule : null
        readonly property string night: s ? dn.hhmm(s.nightStartHour, s.nightStartMinute) : ""
        readonly property string day: s ? dn.hhmm(s.dayStartHour, s.dayStartMinute) : ""
        value: !s ? "" : night < day ? qsTr("%1–%2 (Same Day)").arg(night).arg(day)
                                     : qsTr("%1–%2 (Next Day)").arg(night).arg(day) }
    TextRow { label: qsTr("Night starts at")
        visible: dn.nvmOn && dn.dnt !== null && dn.strategy === "schedule"
        enabledCtl: page.isAdmin
        value: page.hhmm(dn.dnt, "night")
        onCommit: (v) => page.saveDntTime("night", v) }
    TextRow { label: qsTr("Day starts at")
        visible: dn.nvmOn && dn.dnt !== null && dn.strategy === "schedule"
        enabledCtl: page.isAdmin
        value: page.hhmm(dn.dnt, "day")
        onCommit: (v) => page.saveDntTime("day", v) }

    // ---- Day/night threshold ----------------------------------------------
    SliderRow { label: qsTr("Day/Night Threshold")
        hint: qsTr("Decides how dark it must get. Further left: night vision starts earlier. Further right: the day picture stays longer.")
        visible: dn.thresholdShown
        enabledCtl: page.isAdmin
        from: dn.dnt ? dn.dnt.min : 0
        to: dn.dnt ? dn.dnt.max : 100
        value: dn.dnt ? dn.dnt.cur : 50
        onCommit: (v) => page.saveDnt({ "cur": v }) }
    ActionRow { label: qsTr("Restore Default Value"); button: qsTr("Restore")
        visible: dn.thresholdShown
        enabledCtl: page.isAdmin && dn.dnt !== null && dn.dnt.cur !== dn.thresholdDefault
        onClicked: page.saveDnt({ "cur": dn.thresholdDefault }) }
    InfoRow { label: qsTr("Right now")
        visible: dn.dnt !== null && (dn.dnt.state === "day" || dn.dnt.state === "night")
        value: dn.dnt && dn.dnt.state === "night" ? qsTr("Night mode") : qsTr("Day mode") }

    // ---- Light and shadow / scene pictures --------------------------------
    Repeater {
        model: dn.paramEntries
        LightShadowRows { required property var modelData; entry: modelData }
    }

    // ---- Night vision (cmd 863-866) ---------------------------------------
    // Shown when the channel's cmd-199 newIspCfg has bit 22, with exactly the
    // modes the camera lists.
    EnumRow { label: qsTr("Night vision")
        visible: dn.nvm !== null && dn.nvm.modes.length > 0
        hint: !dn.nvm ? "" : dn.nvm.mode === "detect"
              ? qsTr("Nights are black and white until something is detected, then the picture turns to color.")
              : dn.nvm.mode === "fullColor"
              ? qsTr("Nights are in color. The picture may be less sharp when it's very dark.")
              : dn.nvm.mode === "infrared" ? qsTr("Nights are black and white.")
              : dn.nvm.mode === "custom" ? qsTr("Choose one mode for normal times and one for events.") : ""
        enabledCtl: page.isAdmin
        options: dn.nvm ? dn.nvm.modes : []
        labels: options.map(function (m) {
            return m === "detect" ? qsTr("Smart night vision")
                 : m === "fullColor" ? qsTr("Full-colour night vision")
                 : m === "infrared" ? qsTr("Black and white night vision")
                 : m === "custom" ? qsTr("Custom night vision") : m; })
        value: dn.nvm ? dn.nvm.mode : ""
        onCommit: (v) => Devices.writeFeature(page.deviceRow, "nightVisionMode", { "mode": v }) }
    // Smart mode has a default (infrared) and an event-triggered (white
    // light) brightness; full colour and B&W have one; custom picks a picture
    // per scene.
    SliderRow { label: qsTr("Infrared Lights Brightness")
        hint: disp.nvsLive && dn.nvs.mode === "detect" ? qsTr("Default view.") : ""
        visible: disp.nvsLive && (dn.nvs.mode === "detect" || dn.nvs.mode === "infrared")
                 && dn.nvs.defaultScene !== undefined
        enabledCtl: page.isAdmin
        from: disp.nvsLive && dn.nvs.defaultScene ? dn.nvs.defaultScene.min : 0
        to: disp.nvsLive && dn.nvs.defaultScene ? dn.nvs.defaultScene.max : 100
        value: disp.nvsLive && dn.nvs.defaultScene ? dn.nvs.defaultScene.lightBrightness : 0
        onCommit: (v) => page.saveScene("defaultScene", { "lightBrightness": v }) }
    SliderRow { label: qsTr("%1 Brightness").arg(page.whiteLightWord())
        hint: disp.nvsLive && dn.nvs.mode === "detect" ? qsTr("Event-triggered view.") : ""
        visible: disp.nvsLive && (dn.nvs.mode === "detect" || dn.nvs.mode === "fullColor")
                 && dn.nvs[dn.nvs.mode === "detect" ? "detectedScene" : "defaultScene"] !== undefined
        enabledCtl: page.isAdmin
        readonly property string sk: disp.nvsLive && dn.nvs.mode === "detect" ? "detectedScene" : "defaultScene"
        from: disp.nvsLive && dn.nvs[sk] ? dn.nvs[sk].min : 0
        to: disp.nvsLive && dn.nvs[sk] ? dn.nvs[sk].max : 100
        value: disp.nvsLive && dn.nvs[sk] ? dn.nvs[sk].lightBrightness : 0
        onCommit: (v) => page.saveScene(sk, { "lightBrightness": v }) }
    // B&W when lightShadow.bdNightCtrl (the <bdNight> block), colour when
    // bdColorNightCtrl (<bdNightColor>).
    Repeater {
        model: disp.nvsLive && dn.nvs.mode === "custom" ? ["defaultScene", "detectedScene"] : []
        EnumRow {
            required property string modelData
            label: modelData === "defaultScene" ? qsTr("Default View") : qsTr("Event-Triggered View")
            enabledCtl: page.isAdmin
            options: (dn.nightOk ? ["nightBw"] : []).concat(dn.colorNightOk ? ["nightColor"] : [])
            labels: options.map(function (o) { return o === "nightBw" ? qsTr("B&W") : qsTr("Color View"); })
            visible: options.length > 0
            value: dn.nvs[modelData] && dn.nvs[modelData].videoParamSet
                   ? dn.nvs[modelData].videoParamSet : "nightBw"
            onCommit: (v) => page.saveScene(modelData, { "videoParamSet": v }) }
    }

    // Over HTTP (no Baichuan threshold): the CGI's ISP threshold.
    SliderRow { label: qsTr("Day/night threshold")
        hint: qsTr("The light level at which the camera switches between day and night. The default is 50.")
        visible: disp.dnt === null && disp.isp.dayNightThreshold !== undefined
        enabledCtl: page.isAdmin
        from: disp.ispRange.dayNightThreshold ? disp.ispRange.dayNightThreshold.min : 0
        to: disp.ispRange.dayNightThreshold ? disp.ispRange.dayNightThreshold.max : 100
        value: disp.isp.dayNightThreshold || 0
        onCommit: (v) => page.saveIsp({ "dayNightThreshold": v }) }
}
