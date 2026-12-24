import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A DeviceSettingsPage section: `page` and the page's dialogs resolve
// through the page that loads it.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: lightRoot
    spacing: 16
    // The Light page's gates (feature lightGates): white = 0 none / 1
    // spotlight / 2 floodlight, ir = IR lights entry, irBrightness = the IR
    // brightness range is offered, power = status LED, tip / doorbellLight /
    // doorbellRgb = a doorbell's lights, page = any light. Until they arrive
    // nothing shows.
    readonly property var gates: {
        var f = page.feat("lightGates");
        return f && f.range ? f.range : ({});
    }
    // No cmd-199 abilities (gates unsupported): rows show by their replies.
    readonly property bool gatesKnown: page.feat("lightGates") !== null
    // Feature ledState: the cmd-208 <LedState> reply.
    readonly property var led: page.feat("ledState") || ({})
    readonly property bool gatesDone: page.featuresLoaded(["lightGates"])
    function gate(k) { return lightRoot.gatesDone && (!lightRoot.gatesKnown || lightRoot.gates[k] === true); }
    readonly property bool whiteShown: lightRoot.gatesDone
        && (lightRoot.gatesKnown ? lightRoot.gates.white > 0 : page.camera.capLight === true)
    readonly property string whiteTitle: !lightRoot.gatesKnown ? page.labelOf("light")
        : lightRoot.gates.white === 2 ? qsTr("Floodlight") : qsTr("Spotlight")
    readonly property var http: page.val("GetWhiteLed", "WhiteLed") || ({})
    readonly property var httpRange: page.val("GetWhiteLed", "_range", "WhiteLed", "bright") || ({})
    readonly property bool lightChecked: http.state !== undefined ? parseInt(http.state) !== 0
                                                                   : page.camera.lightOn === true
    // Without it (HTTP-only firmware) the brightness comes from GetWhiteLed.
    readonly property var wl: page.feat("whiteLed")
    readonly property var wr: wl !== null && wl.range ? wl.range : ({})
    readonly property bool brightnessAvailable: wl !== null ? wr.supportBrightness === true
        : page.camera.capLightBrightness === true || http.bright !== undefined
    readonly property int brightnessMin: wl !== null ? wl.brightnessMin
        : httpRange.min !== undefined ? parseInt(httpRange.min) : 0
    readonly property int brightnessMax: wl !== null ? wl.brightnessMax
        : httpRange.max !== undefined ? parseInt(httpRange.max) : 100
    readonly property int brightnessValue: wl !== null ? wl.brightness
        : http.bright !== undefined ? parseInt(http.bright) : brightnessMax
    // needs <IRLedAbility> bit 0 in the reply besides the ability; the slider
    // shows only in Auto.
    readonly property bool irBrightnessShown: lightRoot.gate("irBrightness")
        && (parseInt(lightRoot.led.IRLedAbility || "0") & 1) === 1
        && lightRoot.led.IRLedBrightness !== undefined && lightRoot.led.state === "auto"
    readonly property bool irLevelShown: lightRoot.gate("irBrightness")
        && (parseInt(lightRoot.led.IRLedAbility || "0") & 2) === 2 && lightRoot.led.state === "auto"
    EmptyCard { visible: !page.sectionLoaded; text: qsTr("Loading…") }
    EmptyCard {
        visible: page.sectionLoaded && lightRoot.gatesKnown && lightRoot.gates.page !== true
        text: qsTr("This camera has no lights to set.")
    }
    // Kind (2 floodlight, else spotlight)
    //  * Turn on now: the manual light (cmd 288).
    //  * Manual Light Duration: with a durationList.
    //  * Mode: Off plus range.mode (no alwaysOnAtNight on a battery camera),
    //    (scheduleMode, absent from it, sorts first). Off writes enable false
    //    (the mode stays, as lastAlarmMode); a mode writes enable true +
    //    mode. The picked mode's rows: timer -> start/end
    //    (timerModeSchedule); smart -> start/end (smartModeSchedule) +
    //    Detection; night smart -> Detection + Light Duration.
    //  * Brightness: "Max Brightness" in auto mode while on.
    //  * Color Temperature, Auto-On for Live View.
    //  * With supportFloodlightAutoIndependent the title notes that Light
    //    Alarm settings win on events, with a link to them.
    SettingsCard {
        id: whiteCard
        visible: lightRoot.whiteShown
        title: lightRoot.whiteTitle
        readonly property bool flood: lightRoot.gates.white === 2
        readonly property string kindWord: flood ? qsTr("Floodlight") : qsTr("Spotlight")
        readonly property var wl: lightRoot.wl
        readonly property var wr: lightRoot.wr
        readonly property bool on: wl !== null && wl.enable === true
        readonly property string current: wl === null ? "" : (on ? (wl.mode || "") : "off")
        description: wl === null ? ""
            : (flood && wr.battery === true
               ? qsTr("Lights the scene in the dark, but only while the camera is awake: after the PIR sensor trips, in live view or during playback.")
               : flood ? qsTr("Lights the scene in the dark so the camera sees more.")
               : qsTr("Use the spotlight to light the area, scare off visitors or record in color at night."))
        readonly property var order: ["off", "autoMode", "alwaysOnAtNight", "timerMode", "smartMode", "nightSmartMode", "lightingMode"]
        readonly property var modes: {
            if (wl === null || !wr.mode || wr.mode.length === 0) return [];
            var l = ["off"].concat(wr.mode.filter((m) => !(wr.battery === true && m === "alwaysOnAtNight")));
            return l.sort((a, b) => order.indexOf(a) - order.indexOf(b));
        }
        function title(m) {
            return ({ "off": qsTr("Off"), "nightSmartMode": qsTr("Night Smart Mode"), "timerMode": qsTr("Timer Mode"),
                      "scheduleMode": qsTr("Schedule"), "smartMode": qsTr("Smart Mode"),
                      "alwaysOnAtNight": qsTr("Always On at Night"), "autoMode": qsTr("Auto Brightness"),
                      "lightingMode": qsTr("Custom Brightness") })[m] || m;
        }
        function hint(m) {
            var indep = wr.supportFloodlightAutoIndependent === true;
            switch (m) {
            case "off":
                return flood ? (indep ? qsTr("Only lit when something moves.") : qsTr("Floodlight remains off."))
                             : (indep ? qsTr("Dark until something moves.") : qsTr("Lighting stays off."));
            case "nightSmartMode": return qsTr("Comes on when something happens in the dark.");
            case "timerMode": case "scheduleMode": return qsTr("Lit during the hours you set.");
            case "smartMode": return qsTr("Comes on for events during the hours you set, as bright as the darkness calls for.");
            case "alwaysOnAtNight": return flood ? qsTr("Lit all through the night.") : qsTr("Always lit in night mode.");
            case "autoMode": return qsTr("Brighter or dimmer by itself, depending on how dark it is.");
            case "lightingMode": return qsTr("Lights up as bright as you set it.");
            }
            return "";
        }
        function write(v) { Devices.writeFeature(page.deviceRow, "whiteLed", v); }
        // one end of a schedule, the other kept.
        function setTime(key, start, h, m) {
            var s = Object.assign({}, wl[key]);
            if (start) { s.startHour = h; s.startMin = m; } else { s.endHour = h; s.endMin = m; }
            write({ [key]: s });
        }
        function plainTypes() {
            var b = wl !== null ? wl.detectBits : -1, out = [];
            if (b < 0) return out;
            if (b & 1) out.push("people");
            if (b & 2) out.push("vehicle");
            if (b & 8) out.push(wr.animalName === true ? "animal" : "dogCat");
            if (b & 0x20) out.push("nonMotorVehicle");
            if (b & 0x40) out.push("movementDetect");
            if (b & 0x10) out.push("package");
            return out;
        }
        // range.detectType is empty when the device sends no <detectType>.
        readonly property var typeAvail: wl !== null && wl.detectBits >= 0 ? (wr.detectType || []) : []
        // No <configList> on a type-11 light = a fixed list. Type 11 = the
        // fixed list, then the configList's (repeats dropped).
        readonly property var durations: wl === null ? []
            : (wr.typeDurationList || []).concat(wl.hasDurationList ? wl.durationList : [])
                .filter((d, i, l) => l.indexOf(d) === i)
        readonly property var manualDurations: wl !== null && wl.manualDurationList ? wl.manualDurationList : []

        SwitchRow { label: qsTr("Turn on now"); enabledCtl: page.isAdmin
            checked: lightRoot.lightChecked
            onCommit: (v) => Devices.toggleLight(page.deviceRow) }
        EnumRow { visible: whiteCard.wr.nightVisionMode !== true && whiteCard.modes.length > 0
            label: qsTr("Mode")
            hint: whiteCard.hint(whiteCard.current)
            enabledCtl: page.isAdmin
            options: whiteCard.modes
            labels: whiteCard.modes.map((m) => whiteCard.title(m))
            blankWhenEmpty: true
            value: whiteCard.current
            onCommit: (v) => {
                if (v === whiteCard.current) return;
                whiteCard.write(v === "off" ? { "enable": false } : { "enable": true, "mode": v });
            } }
        TimeOfDayRow {
            readonly property string key: whiteCard.current === "smartMode" ? "smartModeSchedule" : "timerModeSchedule"
            visible: whiteCard.wr.nightVisionMode !== true
                     && (whiteCard.current === "timerMode" || whiteCard.current === "smartMode")
            label: qsTr("Start Time")
            enabledCtl: page.isAdmin
            hour: whiteCard.wl !== null && whiteCard.wl[key] ? whiteCard.wl[key].startHour : 0
            minute: whiteCard.wl !== null && whiteCard.wl[key] ? whiteCard.wl[key].startMin : 0
            onCommit: (h, m) => whiteCard.setTime(key, true, h, m) }
        TimeOfDayRow {
            readonly property string key: whiteCard.current === "smartMode" ? "smartModeSchedule" : "timerModeSchedule"
            visible: whiteCard.wr.nightVisionMode !== true
                     && (whiteCard.current === "timerMode" || whiteCard.current === "smartMode")
            label: qsTr("End Time")
            enabledCtl: page.isAdmin
            hour: whiteCard.wl !== null && whiteCard.wl[key] ? whiteCard.wl[key].endHour : 0
            minute: whiteCard.wl !== null && whiteCard.wl[key] ? whiteCard.wl[key].endMin : 0
            onCommit: (h, m) => whiteCard.setTime(key, false, h, m) }
        CheckListRow {
            visible: whiteCard.wr.nightVisionMode !== true && whiteCard.typeAvail.length > 0
                     && (whiteCard.current === "smartMode" || whiteCard.current === "nightSmartMode")
            label: qsTr("Detection")
            enabledCtl: page.isAdmin
            options: whiteCard.typeAvail
            labels: whiteCard.typeAvail.map((t) => page.typeName(t, whiteCard.typeAvail.indexOf("nonMotorVehicle") >= 0))
            values: whiteCard.plainTypes()
            // the picker's Save is disabled with nothing selected.
            onCommit: (list) => {
                if (list.length === 0) {
                    page.toastRequested(qsTr("Please select at least one option."));
                    return;
                }
                whiteCard.write({ "detectType": list });
            } }
        EnumRow { visible: whiteCard.wr.nightVisionMode !== true && whiteCard.current === "nightSmartMode"
                           && whiteCard.durations.length > 0
            label: qsTr("Light Duration")
            enabledCtl: page.isAdmin
            options: whiteCard.durations.map((d) => String(d))
            labels: whiteCard.durations.map((d) => page.humanizeSeconds(d))
            blankWhenEmpty: true
            value: whiteCard.wl !== null ? String(whiteCard.wl.duration) : ""
            onCommit: (v) => whiteCard.write({ "duration": parseInt(v) }) }
        EnumRow { visible: whiteCard.manualDurations.length > 0
            label: qsTr("Manual Light Duration")
            hint: qsTr("When you turn the light on yourself, it goes off again after this time.")
            enabledCtl: page.isAdmin
            options: whiteCard.manualDurations.map((d) => String(d))
            labels: whiteCard.manualDurations.map((d) => ({ 0: qsTr("Always On"), 180: qsTr("3 min"), 1800: qsTr("30 min"),
                                                           3600: qsTr("1 hour"), 10800: qsTr("3 hours") })[d] || page.humanizeSeconds(d))
            value: whiteCard.wl !== null && whiteCard.wl.manualLightDuration
                   ? String(whiteCard.wl.manualLightDuration.duration) : "180"
            onCommit: (v) => whiteCard.write({ "manualLightDuration": { "duration": parseInt(v) } }) }
        SliderRow { visible: lightRoot.brightnessAvailable
            readonly property bool maxMode: whiteCard.current === "autoMode"
            label: maxMode ? qsTr("Max Brightness") : qsTr("Brightness"); unit: "%"
            hint: maxMode ? qsTr("Auto never goes above this, which keeps the picture from washing out.") : ""
            from: lightRoot.brightnessMin; to: lightRoot.brightnessMax
            value: Math.max(lightRoot.brightnessMin, Math.min(lightRoot.brightnessMax, lightRoot.brightnessValue))
            enabledCtl: page.isAdmin
            onCommit: (v) => whiteCard.wl !== null ? whiteCard.write({ "brightness": v })
                                                   : Devices.setLightBrightness(page.deviceRow, v) }
        InfoRow { visible: whiteCard.wl === null && !lightRoot.brightnessAvailable
            label: qsTr("Brightness"); hint: qsTr("This camera doesn't offer a brightness control.") }
        SliderRow { visible: whiteCard.wr.supportColorTemperature === true
            label: qsTr("Color Temperature")
            from: 0; to: 100
            value: whiteCard.wl !== null ? whiteCard.wl.colorTemperature : 0
            enabledCtl: page.isAdmin
            onCommit: (v) => whiteCard.write({ "colorTemperature": v }) }
        SwitchRow { visible: whiteCard.wr.supportAutoByPreview === true
            label: qsTr("Auto-On for Live View")
            hint: qsTr("Comes on while you watch live and goes off afterward.")
            enabledCtl: page.isAdmin
            checked: whiteCard.wl !== null && whiteCard.wl.autoByPreview === true
            onCommit: (v) => whiteCard.write({ "autoByPreview": v }) }
        ActionRow { visible: whiteCard.wr.supportFloodlightAutoIndependent === true
            label: qsTr("Light Alarm")
            hint: qsTr("During an event, the Light Alarm settings come first.")
            button: qsTr("Go to check")
            onClicked: page.go("detection") }
    }
    // Labels and descriptions are the page's. The brightness slider shows
    // only in Auto.
    SettingsCard {
        id: irCard
        visible: lightRoot.gate("ir") && lightRoot.led.state !== undefined
        title: qsTr("Infrared lights")
        description: qsTr("Infrared lets the camera see in the dark.")
        // In the baby scene (sceneModeCfg enable && curSceneId 250) the value
        // shows as baby, baby is added to the list, and close/auto are
        // disabled.
        readonly property bool babyScene: {
            var sm = page.feat("sceneMode");
            return sm !== null && sm.baby === true;
        }
        readonly property var irOptions: parseInt(lightRoot.led.supportBaby || "0") !== 0 || irCard.babyScene
            ? ["close", "auto", "baby"] : ["close", "auto"]
        readonly property var irLabels: ({
            "close": qsTr("Off"), "auto": qsTr("Auto"), "baby": qsTr("Invisible IR (Baby Mode)") })
        readonly property var irHints: ({
            "close": qsTr("Without it, the camera may see little at night."),
            "auto": qsTr("Infrared comes on in the dark and goes off when it's light enough."),
            "baby": qsTr("On in the dark, off in the light, without the red glow of infrared. Reaches 1.5 to 2.5m.") })
        EnumRow { label: qsTr("Infrared lights")
            hint: irCard.babyScene
                  ? qsTr("Baby Mode is on and locks these settings. Turn it off or change to another scene.")
                  : irCard.irHints[lightRoot.led.state] || ""
            enabledCtl: page.isAdmin
            options: irCard.irOptions
            labels: irCard.irOptions.map((o) => irCard.irLabels[o])
            disabledOptions: irCard.babyScene ? ["close", "auto"] : []
            value: irCard.babyScene ? "baby" : (lightRoot.led.state || "")
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "ledState", { "state": v }) }
        SliderRow { visible: lightRoot.irBrightnessShown
            label: qsTr("Brightness"); unit: "%"
            from: 0; to: 100
            value: Math.max(0, Math.min(100, parseInt(lightRoot.led.IRLedBrightness || "0")))
            enabledCtl: page.isAdmin
            // A camera with both controls (IRLedAbility 3) has no readable
            // <mode>; the slider then switches it back to value mode (0).
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "ledState",
                (parseInt(lightRoot.led.IRLedAbility || "0") & 2)
                    ? { "IRLedBrightness": v, "mode": 0 } : { "IRLedBrightness": v }) }
        // Written as <mode>1</mode><IRLedBrightMode>. There is no control for
        // it; shown in Auto like the slider.
        EnumRow { visible: lightRoot.irLevelShown
            label: qsTr("Brightness level")
            enabledCtl: page.isAdmin
            options: ["low", "medium", "high"]
            labels: [qsTr("Low"), qsTr("Medium"), qsTr("High")]
            value: lightRoot.led.IRLedBrightMode || ""
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "ledState", { "mode": 1, "IRLedBrightMode": v }) }
    }
    // The choices: [close, open], sorted keepOff, close, open, keepOn
    SettingsCard {
        visible: lightRoot.gate("power") && lightRoot.led.lightState !== undefined
        title: qsTr("Status LED")
        description: qsTr("The small light by the lens. It shows whether the camera is online.")
        EnumRow { label: qsTr("Status LED")
            hint: lightRoot.led.lightState === "close" ? qsTr("Status LEDs remain off.")
                  : lightRoot.led.lightState === "open" ? qsTr("Status LEDs remain on.") : ""
            enabledCtl: page.isAdmin
            options: ["close", "open"]
            labels: [qsTr("Off"), qsTr("On")]
            value: lightRoot.led.lightState || ""
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "ledState", { "lightState": v }) }
    }
    // A doorbell's indicator light, the same <lightState> as the status LED,
    // labels.
    SettingsCard {
        visible: lightRoot.gate("tip") && lightRoot.led.lightState !== undefined
        title: qsTr("Indicator light")
        description: qsTr("The small light by the doorbell's lens. It shows whether the doorbell is online.")
        EnumRow { label: qsTr("Indicator light")
            hint: lightRoot.led.lightState === "close" ? qsTr("Indicator light keeps off.")
                  : lightRoot.led.lightState === "open" ? qsTr("Lit whenever the device is running.") : ""
            enabledCtl: page.isAdmin
            options: ["close", "open"]
            labels: [qsTr("Off"), qsTr("On")]
            value: lightRoot.led.lightState || ""
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "ledState", { "lightState": v }) }
    }
    // The button ring light, <doorbellLightState>.
    SettingsCard {
        id: buttonCard
        visible: lightRoot.gate("doorbellLight") && lightRoot.led.doorbellLightState !== undefined
        title: qsTr("Button Ring Light")
        description: qsTr("The button's light tells you what the doorbell is doing.")
        readonly property int ability: parseInt(lightRoot.led.doorbellAbility || "0")
        readonly property var options: {
            var o = [];
            if (buttonCard.ability & 2) o.push("keepOff");
            if (buttonCard.ability & 1) o.push("close");
            if (buttonCard.ability & 8) o.push("open");
            if (buttonCard.ability & 4) o.push("keepOn");
            return o;
        }
        readonly property var names: ({
            "keepOff": qsTr("Off"), "close": qsTr("Auto"),
            "open": qsTr("Auto, Always On at Night"), "keepOn": qsTr("Always On") })
        readonly property var hints: ({
            "keepOff": qsTr("The ring around the button stays dark."),
            "close": qsTr("Lights up on a press, when someone is there, and while you talk"),
            "open": qsTr("Lights up on a press, when someone is there, and while you talk. Always lit at night."),
            "keepOn": qsTr("The ring around the button is always lit.") })
        EnumRow { label: qsTr("Button Ring Light")
            hint: buttonCard.hints[lightRoot.led.doorbellLightState] || ""
            enabledCtl: page.isAdmin
            options: buttonCard.options
            labels: buttonCard.options.map((o) => buttonCard.names[o])
            value: lightRoot.led.doorbellLightState || ""
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "ledState", { "doorbellLightState": v }) }
        // A solid colour fills all LedNum LEDs; a gradient preset (ColorKey)
        // shows as "Gradient".
        ActionRow {
            id: colorRow
            readonly property var cfg: page.feat("doorbellLedRgb")
            readonly property var rgb: colorRow.cfg && colorRow.cfg.rgbArray ? colorRow.cfg.rgbArray : []
            readonly property bool solid: colorRow.rgb.length > 0
                && colorRow.rgb.every((c) => Number(c) === Number(colorRow.rgb[0]))
            function hex(c) { return "#" + ("000000" + Number(c).toString(16)).slice(-6); }
            visible: lightRoot.gate("doorbellRgb") && colorRow.cfg !== null
            label: qsTr("Ring Light Color")
            hint: colorRow.solid ? colorRow.hex(colorRow.rgb[0]).toUpperCase()
                  : colorRow.rgb.length > 0 ? qsTr("Gradient (can't be changed here)") : ""
            button: qsTr("Change…")
            enabledCtl: page.isAdmin
            onClicked: ringColorDialog.open()
            Rectangle {
                visible: colorRow.solid
                width: 20; height: 20; radius: 10
                color: "transparent"
                border.width: 4
                border.color: colorRow.solid ? colorRow.hex(colorRow.rgb[0]) : "transparent"
            }
            ColorDialog {
                id: ringColorDialog
                title: qsTr("Ring Light Color")
                selectedColor: colorRow.solid ? colorRow.hex(colorRow.rgb[0]) : "#ffffff"
                onAccepted: {
                    var c = ringColorDialog.selectedColor;
                    var v = (Math.round(c.r * 255) << 16) | (Math.round(c.g * 255) << 8) | Math.round(c.b * 255);
                    var n = Math.max(1, parseInt(colorRow.cfg.ledNum || "1"));
                    var arr = [];
                    for (var i = 0; i < n; ++i) arr.push(v);
                    Devices.writeFeature(page.deviceRow, "doorbellLedRgb", { "colorKey": "", "rgbArray": arr });
                }
            }
        }
    }
}
