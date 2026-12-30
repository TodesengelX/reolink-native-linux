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
    spacing: 16
    // The ability gates for this channel (feature detectGates,
    // BaichuanFeaturesGates.cpp); every card stays hidden until they load,
    // and for good when the camera lacks the ability.
    readonly property var gates: {
        var f = page.feat("detectGates");
        return f && f.range ? f.range : ({});
    }
    function gate(k) { return gates[k] === true; }
    // The siren switch's data source.
    readonly property string whistleSource: gates.whistleSource || ""
    readonly property var whistleFeat: whistleSource === "md" ? page.feat("whistleMd")
                                     : whistleSource === "pir" ? page.feat("whistleRf") : null
    readonly property bool whistleOn: whistleSource === "self" ? parseInt(page.sirenBc.enable) === 1
                                    : whistleFeat !== null && whistleFeat.audio === true
    readonly property bool whistleShown: gate("whistle")
        && (whistleSource === "self" ? page.sirenBc.enable !== undefined : whistleFeat !== null)
    readonly property bool emailShown: gate("emailTask") && page.alerts.email >= 0
    readonly property bool ftpShown: page.alerts.ftp >= 0
    function setWhistle(v) {
        if (whistleSource === "self")
            Devices.writeBcConfig(page.deviceRow, 232, 231, { "enable": v ? 1 : 0 });
        else
            Devices.writeFeature(page.deviceRow, whistleSource === "md" ? "whistleMd" : "whistleRf", { "audio": v });
    }
    // Person, Vehicle, Animal, then Motion detection, one collapsible card
    // each. Per type: sensitivity and alarm delay (cmd 342/343 sensitivity,
    // stayTime). The device has no per-type on/off there; the switches shown
    // before changed nothing.
    component AiTypeCard: SettingsCard {
        id: aiCard
        property string type: ""
        readonly property var cfg: page.aiSens[type]
        // detectGates ai (read through page: an inline component doesn't
        // see the section's members).
        visible: {
            var g = page.feat("detectGates");
            return g !== null && g.range !== undefined && g.range.ai === true && cfg !== undefined;
        }
        collapsible: true
        stateKey: "detection/" + type
        summary: cfg === undefined ? ""
                 : (cfg.stayTime !== undefined
                    ? qsTr("Sensitivity %1 · alarm delay %2 s").arg(cfg.sensitivity).arg(cfg.stayTime)
                    : qsTr("Sensitivity %1").arg(cfg.sensitivity))
        // range.sensitivity is the constant 0-100 and stayTime 0-8.
        SliderRow { label: qsTr("Sensitivity"); from: 0; to: 100; enabledCtl: page.isAdmin
            hint: page.aiSensDescription(aiCard.type, parseInt((aiCard.cfg && aiCard.cfg.sensitivity) || "50"))
            value: parseInt((aiCard.cfg && aiCard.cfg.sensitivity) || "50")
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 342, 343, { "sensitivity": v }, page.aiBody(aiCard.type)) }
        SliderRow { label: qsTr("Alarm Delay"); hint: qsTr("You're alerted only if it stays in the zone for longer than this.")
            from: 0; to: 8; unit: qsTr("s"); enabledCtl: page.isAdmin
            visible: aiCard.cfg !== undefined && aiCard.cfg.stayTime !== undefined
            value: parseInt((aiCard.cfg && aiCard.cfg.stayTime) || "0")
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 342, 343, { "stayTime": v }, page.aiBody(aiCard.type)) }
    }
    AiTypeCard { type: "people"; title: qsTr("Person detection") }
    AiTypeCard { type: "vehicle"; title: qsTr("Vehicle detection") }
    AiTypeCard { type: "dog_cat"; title: qsTr("Animal detection") }
    // YOLO-World channels: one card per type the camera lists in feature
    // yoloWorld (cmd 628), written back whole with that type patched (cmd
    // 629). Every YOLO type has sensitivity and alarm delay, except package
    // (no delay).
    Repeater {
        model: page.isYolo() ? page.yoloItems() : []
        delegate: SettingsCard {
            id: yoloCard
            required property var modelData
            readonly property string type: modelData.type
            visible: {
                var g = page.feat("detectGates");
                return g !== null && g.range !== undefined && g.range.ai === true;
            }
            title: page.yoloTypeName(type)
            collapsible: true
            stateKey: "detection/yolo/" + type
            summary: type === "package" ? qsTr("Sensitivity %1").arg(modelData.sensitivity)
                     : qsTr("Sensitivity %1 · alarm delay %2 s").arg(modelData.sensitivity).arg(modelData.stayTime)
            SliderRow { label: qsTr("Sensitivity"); from: 0; to: 100; enabledCtl: page.isAdmin
                hint: page.aiSensDescription(page.yoloHintKey(yoloCard.type), yoloCard.modelData.sensitivity)
                value: yoloCard.modelData.sensitivity
                onCommit: (v) => Devices.writeFeature(page.deviceRow, "yoloWorld",
                                                      { "patch": [{ "type": yoloCard.type, "sensitivity": v }] }) }
            SliderRow { label: qsTr("Alarm Delay"); hint: qsTr("You're alerted only if it stays in the zone for longer than this.")
                from: 0; to: 8; unit: qsTr("s"); enabledCtl: page.isAdmin
                visible: yoloCard.type !== "package"
                value: yoloCard.modelData.stayTime
                onCommit: (v) => Devices.writeFeature(page.deviceRow, "yoloWorld",
                                                      { "patch": [{ "type": yoloCard.type, "stayTime": v }] }) }
        }
    }
    // Sound when <soundDetect> names a modelVersion, otherwise Crying Sound
    // when the device reports <cryDetectAbility>. Both sliders write
    // cryDetectLevel 1-5.
    readonly property var soundDet: page.feat("soundDetect")
    readonly property bool soundShown: soundDet !== null && (soundDet.modelVersion || "").length > 0
    readonly property bool cryShown: soundDet !== null && !soundShown && soundDet.level !== undefined
    // Unknown ids show as sent.
    function soundLabelName(id) {
        var names = { "baby_cry": qsTr("Baby Crying"), "car_horn": qsTr("Car Honking"),
                      "cat_meow": qsTr("Cat Meowing"), "dog_bark": qsTr("Dog Barking"),
                      "glass_break": qsTr("Glass Breaking"), "burst_noise": qsTr("Sudden Noise"),
                      "const_noise": qsTr("Continuous Noise") };
        return names[id] !== undefined ? names[id] : id;
    }
    SettingsCard {
        title: qsTr("Sound")
        collapsible: true
        stateKey: "detection/sound"
        visible: soundShown
        summary: soundDet === null ? "" : qsTr("Sensitivity %1").arg(soundDet.level !== undefined ? soundDet.level : 3)
        // The sub-tag list comes from Reolink's cloud label catalogue, which
        // a local client doesn't have: shown, not edited.
        InfoRow { label: qsTr("Sub-Tags")
            hint: qsTr("The sounds the camera listens for. Choosing them needs an online catalogue, so they can't be changed here.")
            value: soundDet === null ? "" : (soundDet.labels || []).map(soundLabelName).join(", ") }
        // 1-5, Low to High; text by level.
        SliderRow { label: qsTr("Sensitivity"); from: 1; to: 5; enabledCtl: page.isAdmin
            readonly property int lv: soundDet !== null && soundDet.level !== undefined ? soundDet.level : 3
            value: lv
            hint: lv <= 2 ? qsTr("Low: only clear, lasting %1 set it off, so there are fewer false alarms.").arg(qsTr("Sound"))
                : lv >= 4 ? qsTr("High: even faint or short %1 set it off.").arg(qsTr("Sound"))
                : qsTr("Medium: clearly heard %1 set it off.").arg(qsTr("Sound"))
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "soundDetect", { "level": v }) }
    }
    SettingsCard {
        title: qsTr("Crying Sound")
        collapsible: true
        stateKey: "detection/cry"
        visible: cryShown
        summary: soundDet === null || soundDet.level === undefined ? "" : qsTr("Sensitivity %1").arg(soundDet.level)
        // 1-5, description by level.
        SliderRow { label: qsTr("Sensitivity"); from: 1; to: 5; enabledCtl: page.isAdmin
            readonly property int lv: soundDet !== null && soundDet.level !== undefined ? soundDet.level : 1
            value: lv
            hint: lv <= 2 ? qsTr("Low: only loud crying that goes on for a while alerts you.")
                : lv >= 4 ? qsTr("High: even soft or brief crying alerts you.")
                : qsTr("Medium: crying that lasts a little while alerts you.")
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "soundDetect", { "level": v }) }
    }
    // Motion detection (feature mdSens, cmd 46/47). The device stores the
    // sensitivity inverted; shown as 51 minus it (issue #67). Two shapes,
    // tells them apart: a device that sends <sensInfoNew> is "new MD"
    // (All-Day Sensitivity plus up to four prioritised time frames),
    // otherwise the four segments of <sensitivityInfoList> are "old MD".
    // Without the email schedule ability (old firmware) there are also the
    // motion switch and the motion schedule, and the old sensitivity only
    // while motion is on.
    readonly property var mdS: page.feat("mdSens")
    readonly property bool oldSwitch: mdS !== null && !gate("emailTask")
    readonly property var mdFrames: mdS && mdS.sens ? mdS.sens : []
    function mdSegsUnified() {
        var s = (mdS && mdS.segments) || [];
        return s.length > 0 && s.every(function(x) { return x.sensitivity === s[0].sensitivity; });
    }
    SettingsCard {
        title: qsTr("Motion detection")
        visible: gate("md")
        collapsible: true
        stateKey: "detection/motion"
        summary: mdS === null ? ""
                 : oldSwitch && !mdS.enable ? qsTr("Off")
                 : mdS.mode === "new" ? (mdFrames.length > 0
                       ? qsTr("%n sensitivity schedule(s), other periods %1", "", mdFrames.length).arg(mdS.sensDef)
                       : qsTr("Sensitivity %1").arg(mdS.sensDef))
                 : mdS.mode === "old" ? (mdSegsUnified() ? qsTr("Sensitivity %1").arg(mdS.segments[0].sensitivity)
                                                         : qsTr("Custom sensitivity schedule"))
                 : ""
        description: qsTr("Any change in the picture, whatever moved. Events mark Playback and send alerts.")
        SwitchRow { label: qsTr("Motion Detection")
            visible: oldSwitch
            enabledCtl: page.isAdmin
            checked: mdS !== null && mdS.enable === true
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "mdSens", { "enable": v }) }
        // ---- new MD -------------------------------------------------------
        SliderRow { label: qsTr("All-Day Sensitivity")
            visible: mdS !== null && mdS.mode === "new" && mdFrames.length === 0
            hint: mdS === null ? "" : mdSensDialog.levelDescription(mdS.sensDef)
            from: 1; to: 50; enabledCtl: page.isAdmin
            value: mdS ? mdS.sensDef : 10
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "mdSens", { "sensDef": v }) }
        Repeater {
            model: mdS !== null && mdS.mode === "new" ? mdFrames : []
            delegate: ActionRow {
                required property var modelData
                label: mdSensDialog.span(modelData)
                hint: qsTr("Sensitivity: %1 (%2)").arg(mdSensDialog.levelTitle(modelData.sensitivity)).arg(modelData.sensitivity)
                button: qsTr("Edit…")
                enabledCtl: page.isAdmin
                onClicked: mdSensDialog.openEdit(page.deviceRow, mdS, modelData)
            }
        }
        ActionRow { label: qsTr("Other Periods")
            visible: mdS !== null && mdS.mode === "new" && mdFrames.length > 0
            hint: mdS === null ? "" : qsTr("All-Day Sensitivity: %1 (%2)").arg(mdSensDialog.levelTitle(mdS.sensDef)).arg(mdS.sensDef)
            button: qsTr("Edit…")
            enabledCtl: page.isAdmin
            onClicked: mdSensDialog.openWholeDay(page.deviceRow, mdS) }
        ActionRow { label: qsTr("Add Sensitivity Schedule")
            visible: mdS !== null && mdS.mode === "new" && mdFrames.length < (mdS.maxNum || 4)
            hint: qsTr("If times overlap, the one at the top counts.")
            button: qsTr("Add…")
            enabledCtl: page.isAdmin
            onClicked: mdSensDialog.openAdd(page.deviceRow, mdS) }
        // ---- old MD -------------------------------------------------------
        SliderRow { label: qsTr("Sensitivity")
            visible: mdS !== null && mdS.mode === "old" && (!oldSwitch || mdS.enable) && mdSegsUnified()
            hint: mdS === null || !mdS.segments ? "" : mdSensDialog.levelDescription(mdS.segments[0].sensitivity)
            from: 1; to: 50; enabledCtl: page.isAdmin
            value: mdS && mdS.segments && mdS.segments.length ? mdS.segments[0].sensitivity : 10
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "mdSens", {
                "segments": mdS.segments.map(function(s) { return Object.assign({}, s, { "sensitivity": v }); }) }) }
        ActionRow { label: qsTr("Sensitivity schedule")
            visible: mdS !== null && mdS.mode === "old" && (!oldSwitch || mdS.enable)
            hint: mdS === null || mdSegsUnified() ? qsTr("One sensitivity all day.")
                  : (mdS.segments || []).map(function(s) { return mdSensDialog.span(s) + " " + s.sensitivity; }).join(" · ")
            button: qsTr("Edit…")
            enabledCtl: page.isAdmin
            onClicked: mdSensDialog.openOld(page.deviceRow, mdS) }
        ActionRow { label: qsTr("Motion schedule")
            visible: oldSwitch && mdS.enable && mdS.timeTable !== undefined
            hint: qsTr("When motion detection is armed.")
            button: qsTr("Edit…")
            enabledCtl: page.isAdmin
            onClicked: mdSchedule.openFor(page.deviceRow, [{ "type": "md", "valueTable": mdS.timeTable }], [], "",
                                          { "title": qsTr("Motion Detection") }) }
        ActionRow { label: qsTr("Motion detection area"); hint: qsTr("Paint the parts of the picture where motion counts.")
            visible: page.md.valueTable !== undefined
            button: qsTr("Edit area…")
            enabledCtl: page.isAdmin
            onClicked: zoneDialog.openFor(page.deviceRow, page.md) }
    }
    SettingsCard {
        title: qsTr("Detection areas and object size")
        collapsible: true
        stateKey: "detection/areas"
        visible: gate("ai") && (page.aiTargetSize() || page.yoloItems().length > 0
                                || (page.md.valueTable === undefined && page.aiTypeList().length > 0 && !page.isYolo()))
        summary: qsTr("Where in the picture detections count, and how big objects must be.")
        // A camera without motion detection keeps one area per AI type
        // (Vehicle, Pet, Other, Package), each the cmd-342 <area> of that
        // type.
        Repeater {
            // (YOLO-World channels edit the motion area only.)
            model: page.md.valueTable === undefined && !page.isYolo() ? page.aiTypeList() : []
            delegate: ActionRow {
                required property string modelData
                visible: page.aiSens[modelData] !== undefined && page.aiSens[modelData].area !== undefined
                label: modelData === "people" ? qsTr("Person detection area")
                     : modelData === "vehicle" ? qsTr("Vehicle detection area")
                     : modelData === "dog_cat" ? qsTr("Animal detection area")
                     : modelData === "package" ? qsTr("Package detection area")
                     : qsTr("Other detection area")
                hint: qsTr("Paint the parts of the picture where this kind of detection counts.")
                button: qsTr("Edit area…")
                enabledCtl: page.isAdmin
                onClicked: zoneDialog.openForAi(page.deviceRow, modelData, page.aiSens[modelData])
            }
        }
        ActionRow { label: qsTr("Object size"); hint: qsTr("Ignore people, vehicles and animals smaller or bigger than the sizes you set.")
            // Person, Vehicle, Animal and Package. YOLO-World: every listed
            // type.
            visible: page.isYolo() ? page.yoloItems().length > 0 : page.aiTargetSize()
            button: qsTr("Edit sizes…")
            enabledCtl: page.isAdmin && (page.isYolo() || Object.keys(page.aiSens).length > 0)
            onClicked: {
                if (page.isYolo()) {
                    var names = {};
                    var items = page.yoloItems();
                    for (var i = 0; i < items.length; i++)
                        names[items[i].type] = page.yoloTypeName(items[i].type);
                    targetSizeDialog.openForYolo(page.deviceRow, page.feat("yoloWorld"), items, names);
                } else {
                    targetSizeDialog.openFor(page.deviceRow, page.aiSens,
                                             ["people", "vehicle", "dog_cat", "package"]);
                }
            } }
    }
    // "Smart Event Detection" (forgotten object, object removal) and
    // "Perimeter Protection" (line crossing, zone intrusion, zone loitering).
    // Each shows when the channel's cmd-199 <smartAI> bit says so.
    component SmartAiRow: ActionRow {
        property string kind: ""
        readonly property var cfg: page.feat(kind)
        visible: cfg !== null
        hint: cfg === null ? "" : (cfg.items && cfg.items.length > 0
              ? qsTr("%1 of %2 rules: %3").arg(cfg.items.length).arg(cfg.maxNum)
                    .arg(cfg.items.map(function(r) { return r.name; }).join(", "))
              : qsTr("No rules"))
        button: qsTr("Edit rules…")
        enabledCtl: page.isAdmin
        onClicked: smartAiDialog.openFor(page.deviceRow, kind, cfg)
    }
    SettingsCard {
        title: qsTr("Smart Event Detection")
        collapsible: true
        stateKey: "detection/smartEvent"
        summary: page.smartAiSummary(["smartAiLegacy", "smartAiLoss"])
        visible: page.feat("smartAiLegacy") !== null || page.feat("smartAiLoss") !== null
        SmartAiRow { kind: "smartAiLegacy"; label: qsTr("Forgotten Object") }
        SmartAiRow { kind: "smartAiLoss"; label: qsTr("Object Removal") }
    }
    SettingsCard {
        title: qsTr("Perimeter Protection")
        collapsible: true
        stateKey: "detection/perimeter"
        summary: page.smartAiSummary(["smartAiCrossline", "smartAiIntrusion", "smartAiLoitering"])
        visible: page.feat("smartAiCrossline") !== null || page.feat("smartAiIntrusion") !== null
                 || page.feat("smartAiLoitering") !== null
        SmartAiRow { kind: "smartAiCrossline"; label: qsTr("Line Crossing Alert") }
        SmartAiRow { kind: "smartAiIntrusion"; label: qsTr("Zone Intrusion Alert") }
        SmartAiRow { kind: "smartAiLoitering"; label: qsTr("Zone Loitering Alert") }
    }
    SettingsCard {
        title: qsTr("Siren")
        collapsible: true
        stateKey: "detection/siren"
        summary: whistleOn ? qsTr("Sounds on detection") : qsTr("Off")
        visible: whistleShown
        SwitchRow { label: qsTr("Sound the siren on detection"); hint: qsTr("Uses the camera's alarm schedule for which detections set it off.")
            enabledCtl: page.isAdmin
            checked: whistleOn
            onCommit: (v) => setWhistle(v) }
    }
    LightAlarmCard { Layout.fillWidth: true }
    OutOfViewCard { Layout.fillWidth: true }
    SettingsCard {
        title: qsTr("Alerts")
        collapsible: true
        stateKey: "detection/alerts"
        // Email is the EmailTask switch (cmd 217), read only with
        // range.supportEmailSchedule. FTP is FtpTask (cmd 70), read with no
        // ability check, shown when the device answers.
        visible: page.alerts.ok === false || emailShown || ftpShown
        summary: page.alerts.ok !== true ? ""
                 : (page.alerts.email === 1 || page.alerts.ftp === 1)
                   ? [page.alerts.email === 1 ? qsTr("Email") : "", page.alerts.ftp === 1 ? qsTr("FTP") : ""]
                         .filter(function (x) { return x; }).join(" · ")
                   : qsTr("Off")
        description: page.alerts.ok === false ? qsTr("The device didn't send its alert settings. Try again in a moment.") : ""
        SwitchRow { visible: emailShown
            label: qsTr("Email"); hint: qsTr("Uses the email account set up under Notifications → Email.")
            enabledCtl: page.isAdmin && page.alerts.ok === true; checked: page.alerts.email === 1
            onCommit: (v) => Devices.setAlertEnable(page.deviceRow, "email", v) }
        SwitchRow { visible: ftpShown
            label: qsTr("Upload to FTP"); hint: qsTr("Uses the FTP server set up under Notifications → FTP.")
            enabledCtl: page.isAdmin && page.alerts.ok === true; checked: page.alerts.ftp === 1
            onCommit: (v) => Devices.setAlertEnable(page.deviceRow, "ftp", v) }
    }
}
