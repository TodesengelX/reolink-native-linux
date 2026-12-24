import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Light Alarm, feature whiteLed (FloodlightTask cmd 289/290,
// BaichuanFeaturesWhiteLed.cpp), next to the siren on the Detection page.
// Shown when the channel has a white light and range
// supportFloodlightAutoIndependent.
//  * Floodlight Alarm switch = alarmLightState.enable, a scene-mode task
//    ('light', bit 8): while the scene decides, the switch only explains and
//    the rows follow the scene's value.
//  * With it on: Detection: range.detectType (without nonMotorVehicle on
//    YOLO-World) plus, with perimeter protection, the Smart AI rules; at
//    least one must stay picked; written as detectType + detectSmartAi.
//  * Brightness = soundLightAlarmBrightness over range.brightness.
//  * Continuous Flashing (supportFloodlightFlicker) with Flash Duration from
//    flickerDurationList, Stay On (a duration list) with Light Duration =
//    value.duration; picking one writes alarmLightState.mode.
SettingsCard {
    id: card
    readonly property var wl: page.feat("whiteLed")
    readonly property var rng: wl !== null && wl.range ? wl.range : ({})
    readonly property var als: wl !== null && wl.alarmLightState ? wl.alarmLightState : ({})
    readonly property var sceneTask: page.sceneTaskOf("light", Devices.channelOf(page.deviceRow))
    readonly property bool sceneCtl: sceneTask !== undefined
    readonly property bool rowsShown: sceneCtl ? sceneTask === true : als.enable === true
    readonly property var durations: wl === null ? [] : wl.hasDurationList ? wl.durationList : (rng.typeDurationList || [])
    readonly property var flickers: wl !== null ? wl.flickerDurationList : []
    visible: wl !== null && rng.supportFloodlightAutoIndependent === true
    title: qsTr("Light Alarm")
    collapsible: true
    stateKey: "detection/lightAlarm"
    summary: als.enable === true ? qsTr("On") : qsTr("Off")
    description: qsTr("Comes on when something happens in the dark.")

    function write(v) { Devices.writeFeature(page.deviceRow, "whiteLed", v); }
    // The value's detection names (Respond: bit 3 is "animal" with
    // <aiAnimalType>, else "dogCat").
    function plainTypes() {
        var b = wl !== null ? wl.detectBits : -1, out = [];
        if (b < 0) return out;
        if (b & 1) out.push("people");
        if (b & 2) out.push("vehicle");
        if (b & 8) out.push(rng.animalName === true ? "animal" : "dogCat");
        if (b & 0x20) out.push("nonMotorVehicle");
        if (b & 0x40) out.push("movementDetect");
        if (b & 0x10) out.push("package");
        return out;
    }
    readonly property bool yoloLabel: rng.yoloWorld === true && page.feat("yoloWorld") !== null && page.feat("yoloWorld").supportLabel === true
    readonly property var plainAvail: (rng.detectType || []).filter((t) => !(yoloLabel && t === "nonMotorVehicle"))
    readonly property var smartRules: {
        if (rng.supportFloodlightPerimeterProtection !== true) return [];
        var out = [];
        var kinds = { "crossline": "smartAiCrossline", "intrusion": "smartAiIntrusion", "loitering": "smartAiLoitering",
                      "legacy": "smartAiLegacy", "loss": "smartAiLoss" };
        for (var k in kinds) {
            var f = page.feat(kinds[k]);
            var items = f !== null && f.items ? f.items : [];
            for (var i = 0; i < items.length; i++)
                out.push({ "value": k + items[i].index, "label": items[i].name || (page.typeName(k) + " " + (items[i].index + 1)) });
        }
        return out;
    }

    SwitchRow { label: qsTr("Floodlight Alarm"); enabledCtl: page.isAdmin
        checked: card.als.enable === true
        onCommit: (v) => {
            if (card.sceneCtl) { page.sceneAlert(); return; }
            var st = { "enable": v };
            if (card.als.mode) st.mode = card.als.mode;
            card.write({ "alarmLightState": st });
        } }
    CheckListRow {
        visible: card.rowsShown && card.plainAvail.length > 0
        label: qsTr("Detection")
        enabledCtl: page.isAdmin
        options: card.plainAvail.concat(card.smartRules.map((r) => r.value))
        labels: card.plainAvail.map((t) => page.typeName(t)).concat(card.smartRules.map((r) => r.label))
        values: card.plainTypes().concat(card.wl !== null ? card.wl.detectSmartAi : [])
        onCommit: (list) => {
            if (list.length === 0) {
                page.toastRequested(qsTr("Please select at least one option."));
                return;
            }
            var smart = card.smartRules.map((r) => r.value);
            card.write({ "detectType": list.filter((t) => smart.indexOf(t) < 0),
                         "detectSmartAi": list.filter((t) => smart.indexOf(t) >= 0) });
        } }
    EnumRow {
        readonly property var opts: (card.rng.supportFloodlightFlicker === true ? ["flicker"] : [])
                                    .concat(card.durations.length > 0 ? ["keepOn"] : [])
        visible: card.rowsShown && opts.length > 0
        label: qsTr("Light behavior")
        enabledCtl: page.isAdmin
        options: opts
        labels: opts.map((o) => o === "flicker" ? qsTr("Continuous Flashing") : qsTr("Stay On"))
        blankWhenEmpty: true
        value: card.als.mode || ""
        onCommit: (v) => {
            if (!card.als.mode || v === card.als.mode) return;
            card.write({ "alarmLightState": { "enable": card.als.enable === true, "mode": v } });
        } }
    EnumRow { visible: card.rowsShown && card.als.mode === "flicker" && card.rng.supportFloodlightFlicker === true
        label: qsTr("Flash Duration")
        enabledCtl: page.isAdmin
        options: card.flickers.map((d) => String(d))
        labels: card.flickers.map((d) => page.humanizeSeconds(d))
        blankWhenEmpty: true
        value: card.wl !== null ? String(card.wl.soundLightFlickerDuration) : ""
        onCommit: (v) => card.write({ "soundLightFlickerDuration": parseInt(v) }) }
    EnumRow { visible: card.rowsShown && card.als.mode === "keepOn" && card.durations.length > 0
        label: qsTr("Light Duration")
        enabledCtl: page.isAdmin
        options: card.durations.map((d) => String(d))
        labels: card.durations.map((d) => page.humanizeSeconds(d))
        blankWhenEmpty: true
        value: card.wl !== null ? String(card.wl.duration) : ""
        onCommit: (v) => card.write({ "duration": parseInt(v) }) }
    SliderRow { visible: card.rowsShown && card.rng.supportBrightness === true
        label: qsTr("Brightness"); unit: "%"
        from: card.wl !== null ? card.wl.brightnessMin : 0
        to: card.wl !== null ? card.wl.brightnessMax : 100
        value: card.wl !== null ? card.wl.soundLightAlarmBrightness : 0
        enabledCtl: page.isAdmin
        onCommit: (v) => card.write({ "soundLightAlarmBrightness": v }) }
}
