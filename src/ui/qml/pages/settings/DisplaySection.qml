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
    id: disp
    spacing: 16
    readonly property bool noImg: page.imgReady && Object.keys(page.img).length === 0
    readonly property var dnt: page.feat("dayNightThreshold")
    readonly property var mask: page.feat("privacyMask")
    // Mask support && range.mode has "track"; then the normal mask page is
    // not offered. A camera with polygon masks uses those in place of the
    // rectangles.
    readonly property var polygons: page.feat("polygonMask")
    // The ability decides, not the read: rectangles would be wrong for such a
    // camera.
    readonly property bool polygonMasks: polygons !== null || (page.entryGates !== null && page.entryGates.polygonMask === true)
    readonly property bool lensMasks: page.camera.lensCount > 1
    // The mask editors save per lens, which this page doesn't take over.
    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (ok && row === page.deviceRow && disp.lensMasks
                    && (command === "feature:polygonMask" || command === "feature:privacyMask"))
                Devices.fetchFeature(row, command.slice(8));
        }
    }
    readonly property bool trackMask: mask !== null && page.camera.capTrackMask === true
    readonly property int trackCount: !mask || !mask.trackMasks ? 0
        : mask.trackMasks.filter((m) => m.valid !== false && Number(m.enable) !== 0).length
    readonly property var nvm: page.feat("nightVisionMode")
    readonly property var blur: page.feat("humanBlur")
    readonly property var blurKeys: blur ? blur.options.map((o) => o.width + "x" + o.height) : []
    readonly property var nvs: page.feat("nightVisionScene")
    readonly property bool nvsLive: nvs !== null && nvm !== null && nvs.mode === nvm.mode
    readonly property var osd: page.val("GetOsd", "Osd") || ({})
    readonly property var isp: page.val("GetIsp", "Isp") || ({})
    readonly property var ispRange: page.val("GetIsp", "_range", "Isp") || ({})
    // Display -> More over Baichuan: cmd 26 <InputAdvanceCfg> (page.img),
    // defaults from cmd 132 and the ability flags (feature ispDefaults).
    readonly property var ispDef: page.feat("ispDefaults")
    readonly property var ispFlags: ispDef && ispDef.range ? ispDef.range : ({})
    // The Display page's cmd-199 gates (feature displayGates,
    // BaichuanFeaturesGates.cpp): nvm, threshold, waterMark, battery.
    readonly property var gates: {
        var f = page.feat("displayGates");
        return f && f.range ? f.range : ({});
    }
    function gate(k) { return disp.gates[k] === true; }
    // The Flip Vertical / Flip Horizontal switches: turning one on on a
    // battery camera asks first ("Check Camera Orientation"); otherwise it
    // writes at once.
    function setFlip(key, on) {
        var changes = {};
        changes[key] = on ? 1 : 0;
        if (!on || !disp.gate("battery")) {
            disp.saveImg(changes);
            return;
        }
        confirmDialog.notice = false;
        confirmDialog.title = qsTr("Check Camera Orientation");
        confirmDialog.message = qsTr("Turns the picture around, not the camera. If it's upside down, look at how the camera is mounted too.");
        confirmDialog.detail = qsTr("Careful: a camera hung upside down can let rain in, and its zones no longer match, so alerts may be wrong or missing.");
        confirmDialog.confirmLabel = qsTr("Turn On Anyway");
        confirmDialog.payload = { action: "bcWrite", getCmd: 26, setCmd: 25, changes: changes };
        confirmDialog.open();
    }
    function has(k) { return page.imgReady && page.img[k] !== undefined; }
    // The plain cmd-26 reply names a scene (range.videoParamSet is always
    // dayColor/nightBw/nightColor). Display -> More is then hidden and each
    // scene's picture is edited on its light/shadow page.
    readonly property bool sceneAdj: has("videoParamSet") && String(page.img.videoParamSet) !== ""
    function num(k, d) { var v = parseInt(page.img[k]); return isNaN(v) ? d : v; }
    function def(k) { return disp.ispDef && disp.ispDef[k] !== undefined ? disp.ispDef[k] : undefined; }
    function saveImg(changes) { Devices.writeBcConfig(page.deviceRow, 26, 25, changes); }
    // The supportModes string the native parser strcasestr's.
    function modesOf(k, all) {
        var s = String(page.img[k] || "").toLowerCase();
        return all.filter(function (m) { return s.indexOf(m.toLowerCase()) >= 0; });
    }
    // each item only when the native range lists it. -1 = no word listed, all
    // supported. Until the flags arrive, nothing.
    function ispOk(bit) {
        if (disp.ispDef === null || disp.ispFlags.ispBits === undefined) return false;
        var w = disp.ispFlags.ispBits;
        return w < 0 || Math.floor(w / Math.pow(2, bit)) % 2 === 1;
    }
    readonly property bool hueOk: has("hue") && ispOk(11)
    // The image sliders were always shown; keep them while the flags load.
    function ispOr(bit) { return disp.ispDef === null || disp.ispFlags.ispBits === undefined || ispOk(bit); }
    // PowerLineFrequency: enable 0 = Off, else outdoor/50hz/60hz =
    // Others/50Hz/60Hz.
    readonly property string antiFlick: !has("PowerLineFrequency/mode") || !ispOk(1) ? ""
        : num("PowerLineFrequency/enable", 1) === 0 ? "off"
        : page.img["PowerLineFrequency/mode"] === "outdoor" ? "other"
        : page.img["PowerLineFrequency/mode"] === "60hz" ? "60HZ" : "50HZ"
    // Exposure/mode shutterFirst = Low Noise, gainFist = Anti-Smearing.
    readonly property string expo: !ispOk(2) ? "" : ({ "auto": "auto", "shutterFirst": "lowNoise", "gainFist": "antiSmearing",
                                      "manual": "manual" })[page.img["Exposure/mode"]] || ""
    // BLC: enable 0 = Off, else its mode.
    readonly property string blc: !has("BLC/mode") || !ispOk(4) ? "" : num("BLC/enable", 0) === 0 ? "off" : page.img["BLC/mode"]
    readonly property var blcComp: modesOf("backlightCompensation/supportModes", ["auto", "brightFirst", "darkFirst"])
    readonly property var colorStyles: modesOf("colorStyle/supportModes", ["default", "soft", "vivid"])
    readonly property var faceModes: modesOf("faceExposureCfg/supportModes", ["off", "on", "auto"])
    // hdrAbility bits: 2 auto, 1 on, 0 off.
    readonly property var hdrModes: {
        var a = num("hdrAbility", 0), r = [];
        if (a & 4) r.push("auto");
        if (a & 2) r.push("on");
        if (a & 1) r.push("off");
        return r;
    }
    readonly property bool wbOk: has("Scene/mode") && ispOk(3)
    readonly property bool nrOk: has("nr3d/value") && ispOk(5)
    readonly property bool binOk: has("binning_mode") && ispOk(17)
    readonly property bool firstFrameOk: gate("firstFrame")
    readonly property bool advancedAny: firstFrameOk || antiFlick !== "" || expo !== "" || wbOk || blc !== ""
        || blcComp.length > 0 || nrOk || hdrModes.length > 0 || has("brightSync")
        || binOk || has("antiShakeCfg/digitalEnable") || faceModes.length > 0
        || colorStyles.length > 0
    function expoLabel(m) {
        return m === "lowNoise" ? qsTr("Low Noise") : m === "antiSmearing" ? qsTr("Anti-Smearing")
             : m === "manual" ? qsTr("Manual") : qsTr("Auto");
    }
    function wbLabel(m) {
        return m === "manual" ? qsTr("Manual") : m === "indoor" ? qsTr("Indoor")
             : m === "outdoor" ? qsTr("Outdoor") : qsTr("Auto");
    }
    EmptyCard { visible: !page.sectionLoaded; text: qsTr("Loading…") }
    EmptyCard { visible: disp.noImg; text: qsTr("The camera didn't send its picture settings. Try again in a moment.") }

    // ---- Streams over Baichuan --------------------------------------------
    // Clear always; the third stream when the encode table has one. Not
    // ported: the time-lapse capture block and the HomeKit lock.
    Item {
        // Its cards go straight into the section's columns (CardMasonry).
        readonly property bool masonryGroup: true
        id: encBcCol
        Layout.fillWidth: true
        visible: page.encBc !== null
        readonly property var cfg: page.encBc || ({})
        readonly property bool hasThird: page.encGroups.some(function (g) { return !!g.extendStream; })
        StreamCard {
            stream: "mainStream"
            visible: encBcCol.cfg["mainStream/present"] === true
            title: qsTr("Clear")
            stateKey: "display/hd"
            description: qsTr("Full quality: used when a camera is maximized, for recordings and HD playback.")
        }
        StreamCard {
            stream: "subStream"
            visible: encBcCol.cfg["subStream/present"] === true
                     && encBcCol.cfg.range !== undefined && encBcCol.cfg.range.previewSubStream === true
            title: qsTr("Fluent")
            stateKey: "display/sd"
            description: qsTr("Light: used for the live grid.")
        }
        StreamCard {
            stream: "thirdStream"
            visible: encBcCol.hasThird && encBcCol.cfg["thirdStream/present"] === true
            title: qsTr("Third Stream")
            stateKey: "display/third"
        }
        // Frame Rate Mode and Bitrate Mode, from the ISP config (cmd 26
        // <InputAdvanceCfg>): constantFrameRate 0 auto, 1 fixed, 2 step, its
        // ability bits 0-2 the same; encType 1 cbr else vbr, encTypeAbility
        // bit 0 vbr, bit 1 cbr. Bitrate Mode can't change while any stream
        // has H.265+ on.
        SettingsCard {
            id: modes
            readonly property int frMode: disp.num("InputAdvanceCfg/constantFrameRate", -1)
            readonly property int frAbility: disp.num("constantFrameRateAbility", 0)
            readonly property var frOptions: ["0", "1", "2"].filter(function (m, i) { return (frAbility >> i) & 1; })
            readonly property int encAbility: disp.num("encTypeAbility", 0)
            readonly property var encOptions: ["0", "1"].filter(function (m, i) { return (encAbility >> i) & 1; })
            readonly property bool anySmart: ["mainStream", "subStream", "thirdStream"].some(function (s) {
                return encBcCol.cfg[s + "/smartH265Enable"] === true; })
            visible: (frMode >= 0 && frMode <= 2) || encAbility >= 1
            title: qsTr("Stream options")
            collapsible: true
            stateKey: "display/streamModes"
            EnumRow {
                visible: modes.frMode >= 0 && modes.frMode <= 2
                label: qsTr("Frame rate mode")
                hint: modes.frMode === 1 ? qsTr("Always the same number of frames, for smooth video.")
                    : modes.frMode === 2 ? qsTr("The number of frames changes step by step to keep the picture clear. Works for fast movement.")
                    : qsTr("The number of frames changes to keep the picture clear. Not good for fast movement.")
                enabledCtl: page.isAdmin && modes.frOptions.length > 1
                options: modes.frOptions.length > 0 ? modes.frOptions : [String(modes.frMode)]
                labels: options.map(function (m) {
                    return m === "1" ? qsTr("Constant") : m === "2" ? qsTr("Gradual") : qsTr("Auto"); })
                value: String(modes.frMode)
                onCommit: (v) => disp.saveImg({ "InputAdvanceCfg/constantFrameRate": parseInt(v) })
            }
            EnumRow {
                visible: modes.encAbility >= 1
                label: qsTr("Bitrate mode")
                hint: disp.num("InputAdvanceCfg/encType", 0) === 1
                    ? qsTr("Always uses the same amount of data. Busy scenes can look worse than calm ones.")
                    : qsTr("The camera uses fewer bits for calm scenes and more for busy ones. If you set the limit too low, the picture gets blurry.")
                enabledCtl: page.isAdmin && modes.encOptions.length > 1 && !modes.anySmart
                options: modes.encOptions.length > 0 ? modes.encOptions : [String(disp.num("InputAdvanceCfg/encType", 0))]
                labels: options.map(function (m) { return m === "1" ? qsTr("Constant bitrate") : qsTr("Variable bitrate"); })
                value: String(disp.num("InputAdvanceCfg/encType", 0) === 1 ? 1 : 0)
                onCommit: (v) => disp.saveImg({ "InputAdvanceCfg/encType": parseInt(v) })
            }
        }
    }

    // ---- Video quality (web interface; when Baichuan doesn't answer) ----
    Item {
        // Its cards go straight into the section's columns (CardMasonry).
        readonly property bool masonryGroup: true
        id: enc
        Layout.fillWidth: true
        visible: page.has("GetEnc") && page.encBc === null
        readonly property var cur: page.val("GetEnc","Enc") || ({})
        readonly property var profiles: page.val("GetEnc","_range","Enc") || []
        readonly property bool editable: profiles.length > 0 && page.isAdmin
        // The profile matching the current HD resolution.
        readonly property var profile: {
            var main = cur.mainStream ? cur.mainStream.size : "";
            for (var i = 0; i < profiles.length; i++)
                if (profiles[i].mainStream && profiles[i].mainStream.size === main)
                    return profiles[i];
            return profiles.length > 0 ? profiles[0] : ({});
        }
        function list(stream, key) {
            var p = enc.profile[stream];
            return p && p[key] ? p[key].map(function (v) { return String(v); }) : [];
        }
        function curOf(stream, key) {
            return cur[stream] && cur[stream][key] !== undefined ? String(cur[stream][key]) : "";
        }

        SettingsCard {
            title: qsTr("Clear (HD)")
            collapsible: true
            stateKey: "display/hd"
            summary: [page.sizeLabel(enc.curOf("mainStream", "size")),
                      enc.curOf("mainStream", "frameRate") ? qsTr("%1 fps").arg(enc.curOf("mainStream", "frameRate")) : "",
                      enc.curOf("mainStream", "bitRate") ? page.rateLabel(enc.curOf("mainStream", "bitRate")) : ""]
                      .filter(function (x) { return x; }).join(" · ")
            description: qsTr("Full quality: used when a camera is maximized, for recordings and HD playback. Changing these restarts the camera's video for a few seconds.")
            EnumRow {
                visible: enc.profiles.length > 0
                label: qsTr("Resolution"); enabledCtl: enc.editable
                options: enc.profiles.map(function (p) { return p.mainStream ? p.mainStream.size : ""; })
                labels: enc.profiles.map(function (p) { return page.sizeLabel(p.mainStream ? p.mainStream.size : ""); })
                value: enc.curOf("mainStream", "size")
                onCommit: (v) => {
                    for (var i = 0; i < enc.profiles.length; i++) {
                        var m = enc.profiles[i].mainStream;
                        if (m && m.size === v) {
                            var d = m["default"] || {};
                            page.saveEnc("mainStream", { size: v,
                                frameRate: d.frameRate !== undefined ? d.frameRate : m.frameRate[0],
                                bitRate: d.bitRate !== undefined ? d.bitRate : m.bitRate[m.bitRate.length - 1] });
                            return;
                        }
                    }
                }
            }
            EnumRow {
                visible: enc.profiles.length > 0
                label: qsTr("Frame rate"); enabledCtl: enc.editable
                options: enc.list("mainStream", "frameRate")
                labels: options.map(function (v) { return qsTr("%1 fps").arg(v); })
                value: enc.curOf("mainStream", "frameRate")
                onCommit: (v) => page.saveEnc("mainStream", { frameRate: parseInt(v) })
            }
            EnumRow {
                visible: enc.profiles.length > 0
                label: qsTr("Bit rate"); hint: qsTr("Higher is sharper, and uses more storage and network.")
                enabledCtl: enc.editable
                options: enc.list("mainStream", "bitRate")
                labels: options.map(function (v) { return page.rateLabel(v); })
                value: enc.curOf("mainStream", "bitRate")
                onCommit: (v) => page.saveEnc("mainStream", { bitRate: parseInt(v) })
            }
            InfoRow { visible: enc.profiles.length === 0; label: qsTr("Resolution"); value: page.sizeLabel(enc.curOf("mainStream", "size")) }
            InfoRow { visible: enc.profiles.length === 0; label: qsTr("Frame rate")
                      value: enc.curOf("mainStream", "frameRate") ? qsTr("%1 fps").arg(enc.curOf("mainStream", "frameRate")) : "" }
            InfoRow { visible: enc.profiles.length === 0; label: qsTr("Bit rate")
                      value: enc.curOf("mainStream", "bitRate") ? page.rateLabel(enc.curOf("mainStream", "bitRate")) : "" }
            InfoRow { label: qsTr("Codec"); value: enc.curOf("mainStream", "vType").toUpperCase() }
        }
        SettingsCard {
            title: qsTr("Fluent (SD)")
            collapsible: true
            stateKey: "display/sd"
            summary: [page.sizeLabel(enc.curOf("subStream", "size")),
                      enc.curOf("subStream", "frameRate") ? qsTr("%1 fps").arg(enc.curOf("subStream", "frameRate")) : "",
                      enc.curOf("subStream", "bitRate") ? page.rateLabel(enc.curOf("subStream", "bitRate")) : ""]
                      .filter(function (x) { return x; }).join(" · ")
            description: qsTr("Light: used for the live grid.")
            InfoRow { label: qsTr("Resolution"); value: page.sizeLabel(enc.curOf("subStream", "size")) }
            EnumRow {
                visible: enc.profiles.length > 0
                label: qsTr("Frame rate"); enabledCtl: enc.editable
                options: enc.list("subStream", "frameRate")
                labels: options.map(function (v) { return qsTr("%1 fps").arg(v); })
                value: enc.curOf("subStream", "frameRate")
                onCommit: (v) => page.saveEnc("subStream", { frameRate: parseInt(v) })
            }
            EnumRow {
                visible: enc.profiles.length > 0
                label: qsTr("Bit rate"); enabledCtl: enc.editable
                options: enc.list("subStream", "bitRate")
                labels: options.map(function (v) { return page.rateLabel(v); })
                value: enc.curOf("subStream", "bitRate")
                onCommit: (v) => page.saveEnc("subStream", { bitRate: parseInt(v) })
            }
            InfoRow { visible: enc.profiles.length === 0; label: qsTr("Frame rate")
                      value: enc.curOf("subStream", "frameRate") ? qsTr("%1 fps").arg(enc.curOf("subStream", "frameRate")) : "" }
            InfoRow { visible: enc.profiles.length === 0; label: qsTr("Bit rate")
                      value: enc.curOf("subStream", "bitRate") ? page.rateLabel(enc.curOf("subStream", "bitRate")) : "" }
        }
    }

    // ---- On-screen text ---------------------------------------------------
    // Camera Name and Time OSD on every camera, read over Baichuan (feature
    // osd, cmd 44/45; the web interface's GetOsd when it's absent).
    SettingsCard {
        visible: page.osdBc !== null || page.has("GetOsd")
        title: qsTr("On-screen text")
        collapsible: true
        stateKey: "display/osd"
        description: qsTr("Drawn into the picture by the camera, so it shows in recordings and every app.")
        EnumRow { label: qsTr("Camera name"); enabledCtl: page.isAdmin
            options: page.osdOptions("osdChannel")
            labels: options.map(function (v) { return page.osdLabel(v, "osdChannel"); })
            disabledOptions: page.osdTaken("osdChannel")
            value: page.osdValue("osdChannel")
            onCommit: (v) => page.saveOsd("osdChannel", v) }
        TextRow { label: qsTr("Name shown"); hint: page.hostIsHub
                ? qsTr("Rename this camera from its hub.")
                : qsTr("The text the camera draws. Saved when you press Enter or leave the field.")
            visible: page.osdValue("osdChannel") !== "hide"
            enabledCtl: page.isAdmin && !(page.osdBc && page.hostIsHub)
            maxLength: 31
            value: page.osdBc ? (page.osdBc.name || "") : (page.val("GetOsd","Osd","osdChannel","name") || "")
            onCommit: (v) => page.saveOsdName(v) }
        EnumRow { label: qsTr("Timestamp"); enabledCtl: page.isAdmin
            options: page.osdOptions("osdTime")
            labels: options.map(function (v) { return page.osdLabel(v, "osdTime"); })
            disabledOptions: page.osdTaken("osdTime")
            value: page.osdValue("osdTime")
            onCommit: (v) => page.saveOsd("osdTime", v) }
        SwitchRow { label: qsTr("Logo watermark"); hint: qsTr("The Reolink logo in a corner of the picture.")
            visible: disp.gate("waterMark") && (page.osdBc ? page.osdBc.watermark !== undefined
                                                           : disp.osd.watermark !== undefined)
            enabledCtl: page.isAdmin
            checked: page.osdBc ? page.osdBc.watermark === 1 : disp.osd.watermark === 1
            onCommit: (v) => page.osdBc
                ? Devices.writeFeature(page.deviceRow, "osd", { "watermark": v ? 1 : 0 })
                : Devices.applySetting(page.deviceRow, "SetOsd",
                    { "Osd": { "channel": Devices.channelOf(page.deviceRow), "watermark": v ? 1 : 0 } }) }
    }

    // ---- Day and night ----------------------------------------------------
    DayNightCard {}

    // ---- Privacy masks (cmd 52/53) ----------------------------------------
    // Shown when the camera answers the mask config. The channel's <shelter>
    // in the cmd-199 Support document, or, when that tag is missing (as on
    // RLN8-410 channels), supported unless the device is a BASE. A channel
    // that reports <shelter>0</shelter> isn't checked yet.
    SettingsCard {
        visible: disp.polygonMasks && disp.mask !== null && !disp.trackMask
        title: qsTr("Privacy masks")
        collapsible: true
        stateKey: "display/polygonMasks"
        summary: disp.polygons === null ? "" : disp.polygons.polygons.length > 0 ? qsTr("On") : qsTr("Off")
        description: qsTr("Black out parts of the picture, such as a neighbour's window. Masked areas are hidden on the camera itself, so recordings and other apps don't show them either.")
        ActionRow { label: qsTr("Areas")
            hint: disp.lensMasks ? qsTr("Each lens has its own areas.")
                : disp.polygons === null ? "" : disp.polygons.polygons.length === 0 ? qsTr("No areas yet.")
                : qsTr("%1 of %2").arg(disp.polygons.polygons.length).arg(disp.polygons.maxRegions)
            button: qsTr("Edit…")
            enabledCtl: page.isAdmin
            onClicked: polygonDialog.openFor(page.deviceRow) }
    }
    SettingsCard {
        visible: disp.mask !== null && disp.mask.modes.indexOf("normal") >= 0 && !disp.trackMask && !disp.polygonMasks
        title: qsTr("Privacy masks")
        collapsible: true
        stateKey: "display/masks"
        description: qsTr("Black out parts of the picture, such as a neighbour's window. Masked areas are hidden on the camera itself, so recordings and other apps don't show them either.")
        SwitchRow { label: qsTr("Privacy masks")
            enabledCtl: page.isAdmin && disp.mask !== null && disp.mask.masks.length > 0
            checked: disp.mask !== null && disp.mask.mode === "normal"
            hint: disp.mask !== null && disp.mask.masks.length === 0
                  ? qsTr("Draw an area first.") : ""
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "privacyMask",
                                                  { "mode": v ? "normal" : "disable" }) }
        ActionRow { label: qsTr("Areas")
            hint: !disp.mask ? "" : disp.lensMasks ? qsTr("Each lens has its own areas.")
                : disp.mask.masks.length === 0 ? qsTr("No areas yet.")
                : disp.mask.masks.length === 1 ? qsTr("1 area.")
                : qsTr("%1 areas.").arg(disp.mask.masks.length)
            button: qsTr("Edit…")
            enabledCtl: page.isAdmin
            onClicked: maskDialog.openFor(page.deviceRow, disp.mask) }
    }

    // ---- PTZ track privacy masks (cmd 52/53 track mode, 433, 545) ---------
    // No on/off switch there.
    SettingsCard {
        visible: disp.trackMask
        title: qsTr("Privacy masks")
        collapsible: true
        stateKey: "display/trackMasks"
        description: qsTr("Black out parts of the picture. Each mask is drawn at a pan, tilt and zoom position and follows the view as the camera moves.")
        ActionRow { label: qsTr("Masks")
            hint: disp.trackCount === 0 ? qsTr("No Masked Zones")
                : qsTr("%1 of %2").arg(disp.trackCount).arg(disp.mask ? disp.mask.maxTrackNum : 0)
            button: qsTr("Edit…")
            onClicked: trackMaskDialog.openFor(page.deviceRow, disp.mask, page.isAdmin) }
    }

    // ---- Person blur (cmd 818/819) ----------------------------------------
    // (Privacy settings): shown when the reply lists mosaic sizes; the size
    // picker only while blur is on.
    SettingsCard {
        visible: disp.blur !== null && disp.blurKeys.length > 0
        title: qsTr("Person blur")
        collapsible: true
        stateKey: "display/personBlur"
        summary: disp.blur === null ? "" : !disp.blur.enable ? qsTr("Off")
                 : qsTr("On, mosaic %1 x %2").arg(disp.blur.width).arg(disp.blur.height)
        description: qsTr("Blurs people in the picture so they can't be recognized.")
        SwitchRow { label: qsTr("Person blur")
            enabledCtl: page.isAdmin
            checked: disp.blur !== null && disp.blur.enable
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "humanBlur", { "enable": v }) }
        EnumRow { label: qsTr("Mosaic size")
            visible: disp.blur !== null && disp.blur.enable
            enabledCtl: page.isAdmin
            options: disp.blurKeys
            labels: disp.blur ? disp.blur.options.map((o) => o.width + " x " + o.height) : []
            value: disp.blur ? disp.blur.width + "x" + disp.blur.height : ""
            onCommit: (v) => {
                const o = disp.blur.options[disp.blurKeys.indexOf(v)];
                if (o)
                    Devices.writeFeature(page.deviceRow, "humanBlur", { "width": o.width, "height": o.height });
            } }
    }

    // ---- Privacy Mode (cmd 574/575) ---------------------------------------
    // Lists it after person blur.
    PrivacyModeCard { Layout.fillWidth: true }

    // ---- Health & Alerts: Image Error Alert (feature imageDetect) ---------
    // Shown with <imageDetectVersion> bit 0. The switch sets
    // imageDetectEnable and, where the device supports them, the glare /
    // exposure / dual-lens-difference checks to the same value. This switch
    // is the camera's own setting.
    SettingsCard {
        readonly property var imgDet: page.feat("imageDetect")
        id: imgDetCard
        visible: imgDet !== null
        title: qsTr("Health & Alerts")
        collapsible: true
        stateKey: "display/imageDetect"
        summary: imgDet === null ? "" : imgDet.imageDetectEnable ? qsTr("Image Error Alert on") : qsTr("Image Error Alert off")
        SwitchRow { label: qsTr("Image Error Alert")
            hint: qsTr("Lets the camera report image errors such as glare or bad exposure.")
            enabledCtl: page.isAdmin
            checked: imgDetCard.imgDet !== null && imgDetCard.imgDet.imageDetectEnable === true
            onCommit: (v) => {
                var r = imgDetCard.imgDet.range || {};
                var w = { "imageDetectEnable": v };
                if (r.supportGlareDetectLevel) w.glareEnable = v;
                if (r.supportExposeDetectLevel) w.exposeEnable = v;
                if (r.supportBinoDiffDetectLevel) w.binoDiffEnable = v;
                Devices.writeFeature(page.deviceRow, "imageDetect", w);
            } }
    }

    // ---- Image settings ---------------------------------------------------
    SettingsCard {
        visible: page.imgReady && !disp.noImg && !disp.sceneAdj
        title: qsTr("Image settings")
        collapsible: true
        stateKey: "display/image"
        description: qsTr("Applied on the camera, so recordings change too.")
        SliderRow { visible: disp.ispOr(8); label: qsTr("Brightness"); enabledCtl: page.isAdmin
            value: parseInt(page.img.bright || "128")
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "bright": v }) }
        SliderRow { visible: disp.ispOr(9); label: qsTr("Contrast"); enabledCtl: page.isAdmin
            value: parseInt(page.img.contrast || "128")
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "contrast": v }) }
        SliderRow { visible: disp.ispOr(10); label: qsTr("Saturation"); enabledCtl: page.isAdmin
            value: parseInt(page.img.saturation || "128")
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "saturation": v }) }
        SliderRow { visible: disp.ispOr(12); label: qsTr("Sharpness"); enabledCtl: page.isAdmin
            value: parseInt(page.img.sharpen || "128")
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "sharpen": v }) }
        SliderRow { visible: disp.hueOk; label: qsTr("Tint"); enabledCtl: page.isAdmin
            value: disp.num("hue", 128)
            onCommit: (v) => disp.saveImg({ "hue": v }) }
        // Back to ispCfg.initial (cmd 132).
        ActionRow {
            readonly property var keys: [["bright", 8], ["contrast", 9], ["saturation", 10], ["sharpen", 12], ["hue", 11]]
                .filter(function (k) { return k[0] === "hue" ? disp.hueOk : disp.ispOr(k[1]); })
                .map(function (k) { return k[0]; })
            readonly property var changes: {
                var c = {};
                for (var i = 0; i < keys.length; i++) {
                    var d = disp.def(keys[i]);
                    if (d !== undefined && String(d) !== String(page.img[keys[i]]))
                        c[keys[i]] = parseInt(d);
                }
                return c;
            }
            visible: disp.ispDef !== null
            label: qsTr("Restore Default Value"); button: qsTr("Restore")
            enabledCtl: page.isAdmin && Object.keys(changes).length > 0
            onClicked: disp.saveImg(changes)
        }
    }

    // ---- More -------------------------------------------------------------
    SettingsCard {
        visible: disp.advancedAny && !disp.sceneAdj
        title: qsTr("More picture settings")
        collapsible: true
        stateKey: "display/advanced"
        summary: [disp.expo !== "" ? qsTr("Exposure: %1").arg(disp.expoLabel(disp.expo)) : "",
                  disp.wbOk ? qsTr("White balance: %1").arg(disp.wbLabel(page.img["Scene/mode"])) : ""]
                 .filter(function (x) { return x !== ""; }).join(" · ")
        description: qsTr("Applied on the camera, so recordings change too.")

        // Installation Preset (first in the Image Settings group): Outdoor /
        // Indoor = <firstFrameStrategy> 0 / 1. Shown on the gate alone (not a
        // BASE).
        EnumRow { visible: disp.firstFrameOk
            label: qsTr("Installation Preset")
            enabledCtl: page.isAdmin
            options: ["outdoor", "indoor"]
            labels: [qsTr("Outdoor"), qsTr("Indoor")]
            value: ["outdoor", "indoor"][disp.num("firstFrameStrategy", -1)] || ""
            blankWhenEmpty: true
            emptyText: qsTr("unavailable")
            onCommit: (v) => disp.saveImg({ "firstFrameStrategy": v === "indoor" ? 1 : 0 }) }
        // Others, 50Hz, 60Hz, Off.
        EnumRow { visible: disp.antiFlick !== ""
            label: qsTr("Anti-flicker")
            hint: qsTr("Match this to your lamps if the picture flickers.")
            enabledCtl: page.isAdmin
            options: ["other", "50HZ", "60HZ", "off"]
            labels: [qsTr("Others"), qsTr("50Hz"), qsTr("60Hz"), qsTr("Off")]
            value: disp.antiFlick
            onCommit: (v) => disp.saveImg(v === "off" ? { "PowerLineFrequency/enable": 0 }
                : { "PowerLineFrequency/mode": v === "other" ? "outdoor" : v === "60HZ" ? "60hz" : "50hz",
                    "PowerLineFrequency/enable": 1 }) }
        // HDR; a failure other than Off may be the high frame rate.
        EnumRow { visible: disp.has("hdrSwitch") && disp.hdrModes.length > 0
            label: qsTr("HDR")
            hint: qsTr("Evens out bright and dark areas so you can make things out in both.")
            enabledCtl: page.isAdmin
            options: disp.hdrModes
            labels: disp.hdrModes.map(function (m) { return m === "auto" ? qsTr("Auto") : m === "on" ? qsTr("On") : qsTr("Off"); })
            value: ["off", "auto", "on"][disp.num("hdrSwitch", 0)] || "off"
            onCommit: (v) => disp.saveImg({ "hdrSwitch": ["off", "auto", "on"].indexOf(v) }) }
        // The camera restarts after switching.
        SwitchRow { visible: disp.has("brightSync")
            label: qsTr("Sync Brightness")
            hint: qsTr("Give both lenses the same brightness")
            enabledCtl: page.isAdmin
            checked: disp.num("brightSync", 0) === 1
            onCommit: (v) => page.confirmBcWrite(qsTr("Important Notice"),
                qsTr("The camera has to restart for this. Go ahead?"),
                qsTr("OK"), 26, 25, { "brightSync": v ? 1 : 0 }) }
        SwitchRow { visible: disp.binOk
            label: qsTr("Binning Mode")
            hint: qsTr("Makes dark scenes brighter. Fine detail may suffer a little.")
            enabledCtl: page.isAdmin
            checked: disp.num("binning_mode", 0) === 1
            onCommit: (v) => disp.saveImg({ "binning_mode": v ? 1 : 0 }) }
        SwitchRow { visible: disp.has("antiShakeCfg/digitalEnable")
            label: qsTr("Electronic Image Stabilization (EIS)")
            hint: qsTr("Steadies the picture. The view gets a little narrower.")
            enabledCtl: page.isAdmin
            checked: disp.num("antiShakeCfg/digitalEnable", 0) === 1
            onCommit: (v) => disp.saveImg({ "antiShakeCfg/digitalEnable": v ? 1 : 0 }) }
        // On = auto, off = off.
        SwitchRow { visible: disp.faceModes.length > 0
            label: qsTr("Face Priority Exposure")
            hint: qsTr("Keeps faces from turning white in strong light. With strong contrast, the background may get darker.")
            enabledCtl: page.isAdmin
            checked: page.img["faceExposureCfg/mode"] === "auto"
            onCommit: (v) => disp.saveImg({ "faceExposureCfg/mode": v ? "auto" : "off" }) }

        ColumnLayout { visible: disp.colorStyles.length > 0; Layout.fillWidth: true; spacing: 0
            SettingsSubHeader { text: qsTr("Effects") }
            EnumRow { label: qsTr("Color style"); enabledCtl: page.isAdmin
                hint: page.img["colorStyle/mode"] === "soft" ? qsTr("A smoother picture with less noise in the dark, but softer detail.")
                    : page.img["colorStyle/mode"] === "vivid" ? qsTr("Brighter, stronger colors for outdoor scenes.") : ""
                options: disp.colorStyles
                labels: disp.colorStyles.map(function (m) { return m === "soft" ? qsTr("Soft") : m === "vivid" ? qsTr("Vivid") : qsTr("Default"); })
                value: page.img["colorStyle/mode"] || ""
                onCommit: (v) => disp.saveImg({ "colorStyle/mode": v }) }
        }

        ColumnLayout { visible: disp.expo !== "" || disp.blc !== "" || disp.blcComp.length > 0
            Layout.fillWidth: true; spacing: 0
            SettingsSubHeader { text: qsTr("Exposure & Compensation") }
            // Exposure 11133.
            EnumRow { visible: disp.expo !== ""; label: qsTr("Exposure"); enabledCtl: page.isAdmin
                hint: disp.expo === "lowNoise" ? qsTr("Less boost, so less grain. The camera sets the rest itself.")
                    : disp.expo === "antiSmearing" ? qsTr("A faster shutter, so moving things stay sharp. The camera sets the rest itself.") : ""
                options: ["auto", "lowNoise", "antiSmearing", "manual"]
                labels: options.map(function (m) { return disp.expoLabel(m); })
                value: disp.expo
                onCommit: (v) => disp.saveImg({ "Exposure/mode": ({ "auto": "auto", "lowNoise": "shutterFirst",
                    "antiSmearing": "gainFist", "manual": "manual" })[v] }) }
            RangeSliderRow { id: gainRow
                visible: !disp.ispFlags.ifttt && (disp.expo === "manual" || disp.expo === "lowNoise")
                label: qsTr("Gain Range"); enabledCtl: page.isAdmin
                from: disp.num("Gainctl/defMin", 0); to: disp.num("Gainctl/defMax", 100)
                first: disp.num("Gainctl/curMin", from); second: disp.num("Gainctl/curMax", to)
                onCommit: (lo, hi) => disp.saveImg({ "Gainctl/curMin": lo, "Gainctl/curMax": hi }) }
            RangeSliderRow {
                visible: !disp.ispFlags.ifttt && (disp.expo === "manual" || disp.expo === "antiSmearing")
                label: qsTr("Shutter Range"); enabledCtl: page.isAdmin
                from: disp.num("Shutterctl/defMin", 0); to: disp.num("Shutterctl/defMax", 125)
                first: disp.num("Shutterctl/curMin", from); second: disp.num("Shutterctl/curMax", to)
                onCommit: (lo, hi) => disp.saveImg({ "Shutterctl/curMin": lo, "Shutterctl/curMax": hi }) }
            // IFTTT cameras pick a shutter level instead.
            EnumRow {
                visible: disp.ispFlags.ifttt === true && disp.has("Exposure/shutterLevel")
                         && (disp.expo === "manual" || disp.expo === "antiSmearing")
                label: qsTr("Shutter"); enabledCtl: page.isAdmin
                options: ["1/3", "1/4", "1/5", "1/6", "1/8", "1/12", "1/15", "1/25", "1/30", "1/50", "1/60",
                          "1/100", "1/120", "1/250", "1/500", "1/1000", "1/2000", "1/4000", "1/10000"]
                labels: options.map(function (o) { return o + "s"; })
                value: page.img["Exposure/shutterLevel"] || ""
                onCommit: (v) => disp.saveImg({ "Exposure/shutterLevel": v }) }
            ActionRow {
                readonly property var changes: {
                    var c = {}, gain = disp.expo === "manual" || disp.expo === "lowNoise",
                        shut = disp.expo === "manual" || disp.expo === "antiSmearing";
                    var keys = (gain ? ["Gainctl/curMin", "Gainctl/curMax"] : [])
                        .concat(shut ? ["Shutterctl/curMin", "Shutterctl/curMax"] : []);
                    for (var i = 0; i < keys.length; i++) {
                        var d = disp.def(keys[i]);
                        if (d !== undefined && String(d) !== String(page.img[keys[i]]))
                            c[keys[i]] = parseInt(d);
                    }
                    return c;
                }
                visible: !disp.ispFlags.ifttt && disp.ispDef !== null && disp.expo !== "" && disp.expo !== "auto"
                label: qsTr("Restore Default Value"); button: qsTr("Restore")
                enabledCtl: page.isAdmin && Object.keys(changes).length > 0
                onClicked: disp.saveImg(changes) }
            // Backlight: the compensation list when the camera has one, else
            // Off / Backlight Compensation / Dynamic Range with a level.
            EnumRow { visible: disp.blcComp.length > 0; label: qsTr("Backlight Compensation"); enabledCtl: page.isAdmin
                options: disp.blcComp
                labels: disp.blcComp.map(function (m) { return m === "brightFirst" ? qsTr("Highlight Priority")
                    : m === "darkFirst" ? qsTr("Shadow Priority") : qsTr("Off"); })
                value: page.img["backlightCompensation/mode"] || ""
                onCommit: (v) => disp.saveImg({ "backlightCompensation/mode": v }) }
            EnumRow { visible: disp.blcComp.length === 0 && disp.blc !== ""; label: qsTr("Backlight"); enabledCtl: page.isAdmin
                options: ["off", "backLight", "dynamicRange"]
                labels: [qsTr("Off"), qsTr("Backlight Compensation"), qsTr("Dynamic Range")]
                value: disp.blc
                onCommit: (v) => disp.saveImg(v === "off" ? { "BLC/enable": 0 } : { "BLC/enable": 1, "BLC/mode": v }) }
            SliderRow { readonly property string node: disp.blc === "backLight" ? "backlight" : "dynamicrange"
                visible: disp.blcComp.length === 0 && (disp.blc === "backLight" || disp.blc === "dynamicRange")
                label: disp.blc === "backLight" ? qsTr("Backlight Compensation") : qsTr("Dynamic Range")
                enabledCtl: page.isAdmin
                from: disp.num(node + "/min", 0); to: disp.num(node + "/max", 255)
                value: disp.num(node + "/cur", 128)
                onCommit: (v) => { var c = {}; c[node + "/cur"] = v; disp.saveImg(c); } }
            ActionRow { readonly property string node: disp.blc === "backLight" ? "backlight" : "dynamicrange"
                readonly property var d: disp.def(node + "/cur")
                visible: disp.blcComp.length === 0 && disp.ispDef !== null
                         && (disp.blc === "backLight" || disp.blc === "dynamicRange")
                label: qsTr("Restore Default Value"); button: qsTr("Restore")
                enabledCtl: page.isAdmin && d !== undefined && String(d) !== String(page.img[node + "/cur"])
                onClicked: { var c = {}; c[node + "/cur"] = parseInt(d); disp.saveImg(c); } }
        }

        ColumnLayout { visible: disp.wbOk; Layout.fillWidth: true; spacing: 0
            SettingsSubHeader { text: qsTr("Color Correction") }
            // Auto and Manual only.
            EnumRow { label: qsTr("White Balance"); enabledCtl: page.isAdmin
                options: ["auto", "manual"]
                labels: [qsTr("Auto"), qsTr("Manual")]
                value: page.img["Scene/mode"] || ""
                onCommit: (v) => disp.saveImg({ "Scene/mode": v }) }
            SliderRow { visible: page.img["Scene/mode"] === "manual"; label: qsTr("Red Gain"); enabledCtl: page.isAdmin
                from: disp.num("Redgain/min", 0); to: disp.num("Redgain/max", 255); value: disp.num("Redgain/cur", 128)
                onCommit: (v) => disp.saveImg({ "Redgain/cur": v }) }
            SliderRow { visible: page.img["Scene/mode"] === "manual"; label: qsTr("Blue Gain"); enabledCtl: page.isAdmin
                from: disp.num("Bluegain/min", 0); to: disp.num("Bluegain/max", 255); value: disp.num("Bluegain/cur", 128)
                onCommit: (v) => disp.saveImg({ "Bluegain/cur": v }) }
            ActionRow {
                readonly property var changes: {
                    var c = {};
                    ["Redgain/cur", "Bluegain/cur"].forEach(function (k) {
                        var d = disp.def(k);
                        if (d !== undefined && String(d) !== String(page.img[k])) c[k] = parseInt(d);
                    });
                    return c;
                }
                visible: page.img["Scene/mode"] === "manual" && disp.ispDef !== null
                label: qsTr("Restore Default Value"); button: qsTr("Restore")
                enabledCtl: page.isAdmin && Object.keys(changes).length > 0
                onClicked: disp.saveImg(changes) }
        }

        ColumnLayout { visible: disp.nrOk; Layout.fillWidth: true; spacing: 0
            SettingsSubHeader { text: qsTr("Image Noise Reduction") }
            // On = high, off = off.
            SwitchRow { label: qsTr("3D DNR"); enabledCtl: page.isAdmin
                hint: qsTr("Compares several frames in a row to remove noise.")
                checked: page.img["nr3d/value"] === "high"
                onCommit: (v) => disp.saveImg(v ? { "nr3d/value": "high", "nr3d/enable": 1 }
                                                : { "nr3d/value": "off", "nr3d/enable": 0 }) }
        }
    }

    // ---- Anti-flicker ----
    SettingsCard {
        visible: disp.isp.antiFlicker !== undefined && disp.antiFlick === ""
        title: qsTr("Anti-flicker")
        collapsible: true
        stateKey: "display/antiflicker"
        EnumRow { label: qsTr("Mains frequency")
            hint: qsTr("Adjusts the frame rate so lights flicker less in the picture.")
            enabledCtl: page.isAdmin
            options: Array.isArray(disp.ispRange.antiFlicker) ? disp.ispRange.antiFlicker : [disp.isp.antiFlicker]
            labels: options.map(function (v) { return page.flickerLabel(v); })
            value: disp.isp.antiFlicker || ""
            onCommit: (v) => page.saveIsp({ "antiFlicker": v }) }
    }

    SettingsCard {
        title: qsTr("Orientation")
        collapsible: true
        stateKey: "display/orientation"
        // Battery cameras with flip or mirror.
        description: disp.gate("battery") && (flipRow.visible || mirrorRow.visible)
                     ? qsTr("Only the picture turns, not the camera itself.") : ""
        // Reolink Client's own view rotation (also on the sidebar's
        // right-click menu). Stored on this computer, never on the camera.
        SettingsItem {
            label: qsTr("Rotation")
            tag: qsTr("This computer")
            hint: qsTr("Turns the picture clockwise in Reolink Client only: live view, playback, recordings and exports. The camera isn't changed.")
            Repeater {
                model: [0, 90, 180, 270]
                Rectangle {
                    required property int modelData
                    readonly property bool on: (page.camera.rotationOverride || 0) === modelData
                    implicitWidth: 52; implicitHeight: 32; radius: 8
                    color: on ? Theme.accentDim : rotHover.hovered ? Theme.navActive : Theme.surfaceAlt
                    border.color: on ? Theme.accent : Theme.border
                    activeFocusOnTab: true
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: qsTr("Rotate %1 degrees").arg(modelData)
                    Accessible.checked: on
                    Text { anchors.centerIn: parent; text: modelData + "°"
                           color: parent.on ? Theme.text : Theme.textSoft; font.pixelSize: 13 }
                    Rectangle { anchors.fill: parent; radius: parent.radius; color: "transparent"
                                border.width: parent.activeFocus ? 2 : 0; border.color: Theme.accent }
                    HoverHandler { id: rotHover; cursorShape: Qt.PointingHandCursor }
                    TapHandler { onTapped: page.setRotation(modelData) }
                    Keys.onSpacePressed: page.setRotation(modelData)
                    Keys.onReturnPressed: page.setRotation(modelData)
                }
            }
        }
        SwitchRow {
            visible: page.imgReady && parseInt(page.img.corridorAbility || "0") !== 0
            label: qsTr("Corridor mode")
            hint: qsTr("The camera turns its own picture 90°, for tall spaces like hallways. Applies everywhere, including the NVR's recordings and your phone.")
            enabledCtl: page.isAdmin
            checked: page.img.corridorMode === "open"
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "corridorMode": v ? "open" : "close" }) }
        // The Installation Method page is only registered there, not listed.
        SwitchRow { id: flipRow
            visible: disp.has("flip") && disp.ispOk(7)
            label: qsTr("Flip Vertical")
            enabledCtl: page.isAdmin
            checked: disp.num("flip", 0) === 1
            onCommit: (v) => disp.setFlip("flip", v) }
        SwitchRow { id: mirrorRow
            visible: disp.has("mirror") && disp.ispOk(6)
            label: qsTr("Flip Horizontal")
            enabledCtl: page.isAdmin
            checked: disp.num("mirror", 0) === 1
            onCommit: (v) => disp.setFlip("mirror", v) }
    }

    // the Fisheye Cameras group follows it.
    BinoStitchCard { Layout.fillWidth: true }
    FisheyeCard { Layout.fillWidth: true }
}
