import QtQuick
import ReolinkApp
import ReolinkApp.Core

// One camera's auto tracking: what the Auto Tracking page reads, decides and
// writes. No visuals: the Live View PTZ panel and the settings' PTZ section
// both show it.
Item {
    id: model
    visible: false
    property int deviceRow: -1
    property var cam: ({})
    property int lens: -1            // the lens being steered; -1 = the camera as a whole
    property bool active: true       // the page is on screen (the range is read only then)
    signal message(string text)

    // Feature aiTrack (cmd 299/300 tracking fields, value.range from cmd 199)
    // and its schedule aiTrackSchedule (436/437). null until read / when
    // unsupported.
    property var ai: null
    property var trackSched: null
    // Auto Framing: feature featureTrack (cmd 803/804) on the tracking lens;
    // value.range.smartTrack = the channel also has AI tracking. Without it
    // the page is "feature-track only": the main switch is Auto Framing and
    // only Tracking Type stays.
    property var ft: null
    readonly property bool ftOnly: ft !== null && ft.range !== undefined && ft.range.smartTrack !== true
    readonly property bool ftBoth: ft !== null && ft.range !== undefined && ft.range.smartTrack === true
    readonly property bool present: ai !== null || ftOnly
    // Scene-mode task control: host features sceneMode (cmd 601) and
    // sceneStatus (cmd 621). A standalone camera with scene mode on and a
    // non-empty ipcTask list, or a Home Hub camera with scene mode on and
    // scene schedules; never an NVR.
    property var sceneCfg: null
    property var sceneStat: null
    property bool sceneAlert: false
    readonly property bool sceneUsed: {
        if (sceneCfg === null || !sceneCfg.range || sceneCfg.enable !== true)
            return false;
        if (sceneCfg.range.ipc === true)
            return sceneCfg.ipcTask.length > 0;
        return sceneCfg.range.hub === true && sceneCfg.range.supportSchedule === true;
    }
    // The scene owns the switch (on a standalone camera only when its ipcTask
    // lists track). Not in the feature-track-only page.
    readonly property bool sceneLocked: !ftOnly && sceneUsed
                                        && (sceneCfg.range.ipc !== true || sceneCfg.ipcTask.indexOf("track") >= 0)
    readonly property string sceneText: sceneCfg !== null && sceneCfg.baby === true
        ? qsTr("Baby Mode is on and locks these settings. Turn it off or change to another scene.")
        : qsTr("A scene is in charge of these settings. Change them on the Scene Mode page, or turn the scene off.")
    // Bit 7 of the current scene's ipcTask for this camera (index 0 on a
    // standalone camera, the hub channel on a hub); "disarm" = off; undefined
    // when the scene doesn't decide it.
    readonly property var sceneTrack: {
        if (!sceneLocked)
            return undefined;
        function read(status, index) {
            if (status === null || status.name === undefined)
                return undefined;
            if (status.name === "disarm")
                return false;
            var t = status.ipcTask ? status.ipcTask[index] : undefined;
            return typeof t === "number" ? ((t >> 7) & 1) === 1 : undefined;
        }
        if (sceneCfg.range.ipc === true)
            return read(sceneStat, 0);
        var v = read(sceneStat, cam.channel);
        return v !== undefined ? v : read(sceneStat, 0); // its own store: the same 621
    }
    readonly property bool aiOn: ai !== null && ai.enable === true
    readonly property bool trackingOn: ftOnly ? ft.enable === true : aiOn
    // The switch as shown, and the rows under it.
    readonly property bool switchOn: sceneLocked && sceneTrack !== undefined ? sceneTrack : trackingOn
    readonly property bool rowsShown: sceneTrack !== undefined ? sceneTrack : trackingOn

    // SyncTrack for the sync variant, or on an NVR or hub channel whose
    // tracking lens is lens 2. featureTrack.support (Auto Framing beside AI
    // tracking) also counts there.
    readonly property bool sync: ai !== null && (ai.variant === "sync"
                                                 || (cam.kind === "nvr" && (ftBoth || limitLens === 1)))
    readonly property string title: ftOnly ? qsTr("Auto Framing") : sync ? qsTr("SyncTrack") : qsTr("Auto Tracking")
    // The feature-track-only switch has no description.
    readonly property string description: ftOnly ? ""
        : ai !== null && ai.trackMethod === "opticalZoomTracking"
          ? qsTr("The camera turns and zooms to stay with a person, vehicle or animal until it stops or is gone.")
          : sync ? qsTr("The tracking camera follows whatever the wide-angle lens picks up, until the target stops or disappears.")
          : qsTr("Stays with whatever it sees until it stops or is gone.")

    // Tracking Type: featureTrackCfg's lists on the feature-track-only page,
    // AiCfg's otherwise.
    readonly property bool hasTypes: ftOnly ? ft.supportType === true : ai !== null && ai.hasTypes === true
    readonly property var rangeTypes: ftOnly ? ft.supportTypes : ai && ai.range ? ai.range.types : []
    readonly property var chosen: ftOnly ? ft.types : ai ? ai.types : []
    readonly property var order: ftOnly ? priorityOrder(chosen, ft.priorities)
                                        : ai ? priorityOrder(chosen, ai.priorities) : []
    readonly property bool canPrioritize: ftOnly ? ft.supportPriority === true
                                                 : ai !== null && ai.range !== undefined && ai.range.priority === true
    // Tracking Method.
    readonly property var methods: !ftOnly && ai ? ai.modes.filter(function (m) { return m !== "none"; }) : []
    readonly property bool hasSchedule: !sceneUsed && trackSched !== null && ai !== null
                                        && ai.range !== undefined && ai.range.schedule === true
    readonly property var delays: [10, 20, 30, 60]

    // Horizontal tracking range: where it lives (cameraInfo trackLimitLens: a
    // lens, -1 the channel, -2 none), the last read ({ok, set, imagesOk,
    // leftPath, rightPath}), and the set flow: step 0 aims the left end
    // ("L"), step 1 the right ("R"); -1 = not setting.
    readonly property int limitLens: cam.trackLimitLens !== undefined ? cam.trackLimitLens : -2
    readonly property bool limitHere: limitLens === -1 || (limitLens >= 0 && (lens < 0 || lens === limitLens))
    readonly property bool limitShown: active && limitLens >= -1 && rowsShown
    property var range: null
    property int step: -1
    property bool busy: false
    property bool confirmClear: false
    property string error: ""
    property int stamp: 0
    function loadRange() {
        if (limitShown && limitHere)
            Devices.loadTrackLimit(deviceRow);
    }
    onLimitShownChanged: loadRange()
    onDeviceRowChanged: Qt.callLater(loadRange)
    onLimitHereChanged: { step = -1; loadRange(); }

    // Auto Tracking switched on: the pinpoint calibration is checked first
    // (cmd 834).
    readonly property bool needsCalibCheck: cam.lensPtz && cam.lensPtz.length > 0
        ? cam.lensPtz.some(function (l) { return l.posCalibration === true; })
        : cam.capPtzPosCalibration === true
    property bool calibChecking: false
    property bool askAutoCalib: false   // "Run Auto-Calibration?"
    property bool recalibTip: false

    // What was shown before the writes still under way (feature -> value): a
    // refused one goes back to it.
    property var before: ({})
    function remember(name, value) {
        if (before[name] === undefined)
            before[name] = value;
    }

    // Forgets the last camera's answers.
    function reset() {
        before = ({});
        ai = null;
        trackSched = null;
        ft = null;
        sceneCfg = null;
        sceneStat = null;
        sceneAlert = false;
        range = null;
        step = -1;
        busy = false;
        confirmClear = false;
        error = "";
        calibChecking = askAutoCalib = recalibTip = false;
    }
    // Reset, then read everything of camera `row`.
    function load(row) {
        reset();
        const c = Devices.cameraInfo(row);
        Devices.fetchFeature(row, "aiTrack");
        Devices.fetchFeature(row, "aiTrackSchedule");
        Devices.fetchFeature(row, "featureTrack", c.trackLimitLens >= 0 ? { lens: c.trackLimitLens } : {});
        Devices.fetchFeature(row, "sceneMode");
        Devices.fetchFeature(row, "sceneStatus");
        loadRange();
    }

    // The switch pressed.
    function setTracking(on) {
        // A scene-owned switch only explains.
        if (sceneLocked) {
            sceneAlert = true;
            return;
        }
        // Feature-track only: cmd 804, no calibration check.
        if (ftOnly) {
            writeFeatureTrack({ enable: on });
            return;
        }
        if (on && needsCalibCheck) {
            // On only once the pinpoint calibration (cmd 834) says
            // calibrated.
            calibChecking = true;
            Devices.ptzPosCalibrationCheck(deviceRow);
            return;
        }
        recalibTip = false;
        writeAiTrack({ enable: on });
    }
    // setAiCfg with the cached cfg changed; shown at once, the device's
    // read-back follows (featureLoaded).
    function writeAiTrack(patch) {
        if (ai === null)
            return;
        var v = Object.assign({}, ai, patch);
        delete v.range;
        if (!(ai.range && ai.range.priority === true))
            delete v.priorities;
        remember("aiTrack", ai);
        ai = Object.assign({}, ai, patch);
        Devices.writeFeature(deviceRow, "aiTrack", v);
    }
    // With the cached cfg changed, on the tracking lens.
    function writeFeatureTrack(patch) {
        if (ft === null)
            return;
        var v = Object.assign({}, ft, patch);
        delete v.range;
        delete v["@lens"];
        if (limitLens >= 0)
            v.lens = limitLens;
        remember("featureTrack", ft);
        ft = Object.assign({}, ft, patch);
        Devices.writeFeature(deviceRow, "featureTrack", v);
    }
    function writeTrackTypes(patch) {
        if (ftOnly)
            writeFeatureTrack(patch);
        else
            writeAiTrack(patch);
    }
    // The tracked types as picked; at least one stays.
    function setTypes(types) {
        if (types.length === 0) {
            message(qsTr("Please select at least one option."));
            return;
        }
        var patch = { types: types };
        if (canPrioritize)
            patch.priorities = priorityOrder(types, order);
        writeTrackTypes(patch);
    }
    function toggleType(t) {
        var next = chosen.filter(function (x) { return x !== t; });
        if (next.length === chosen.length)
            next.push(t);
        setTypes(next);
    }
    function movePriority(i, by) {
        var o = order.slice();
        o.splice(i + by, 0, o.splice(i, 1)[0]);
        writeTrackTypes({ priorities: o });
    }
    function writeSchedule(table) {
        remember("aiTrackSchedule", trackSched);
        trackSched = { "timeTable": table };
        Devices.writeFeature(deviceRow, "aiTrackSchedule", { "timeTable": table });
    }
    // dog_cat reads as animal or dogCat (range.animalName), which is also the
    // name its priority list matches. featureTrackCfg's lists are used as
    // they come.
    function typeName(t) { return !ftOnly && t === "dog_cat" && ai && ai.range ? ai.range.animalName : t; }
    function typeLabel(t) {
        return ({ people: qsTr("Person"), vehicle: qsTr("Vehicle"), dog_cat: qsTr("Animal"), face: qsTr("Face"),
                  "package": qsTr("Package"), nonmotorveh: qsTr("Non-motorized Vehicles") })[t] || t;
    }
    function priorityLabel(p) {
        return ({ people: qsTr("Person"), vehicle: qsTr("Vehicle"), animal: qsTr("Animal"), dogCat: qsTr("Animal"),
                  face: qsTr("Face") })[p] || p;
    }
    function methodLabel(m) {
        return ({ onlyPt: qsTr("PT"), onlyDigital: qsTr("Digital Tracking Only"),
                  preferDigital: qsTr("Digital Tracking First"),
                  preferPt: qsTr("Pan/Tilt Tracking First") })[m] || m;
    }
    // The order is the saved priorities that are range types and still
    // chosen, then the other chosen types.
    function priorityOrder(types, current) {
        var all = rangeTypes.map(typeName);
        var picked = types.map(typeName);
        var out = [];
        (current || []).forEach(function (p) {
            if (all.indexOf(p) >= 0 && picked.indexOf(p) >= 0 && out.indexOf(p) < 0)
                out.push(p);
        });
        picked.forEach(function (p) { if (out.indexOf(p) < 0) out.push(p); });
        return out;
    }

    // A write's read-back carries no range (it skips the ability read): the
    // one the first read brought stays.
    function kept(value, old) {
        if (value.range !== undefined || old === null || old.range === undefined)
            return value;
        return Object.assign({}, value, { "range": old.range });
    }

    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== model.deviceRow)
                return;
            // reset() forgets the last camera, so "unsupported" after an
            // answer is a read that failed: what the camera said stays.
            if (!supported && ((name === "aiTrack" && model.ai !== null) || (name === "featureTrack" && model.ft !== null)
                               || (name === "aiTrackSchedule" && model.trackSched !== null)
                               || (name === "sceneMode" && model.sceneCfg !== null)
                               || (name === "sceneStatus" && model.sceneStat !== null)))
                return;
            if (name === "aiTrack")
                model.ai = supported && value.hasEnable === true ? model.kept(value, model.ai) : null;
            else if (name === "featureTrack" && supported && model.limitLens >= 0
                     && value["@lens"] !== model.limitLens)
                return; // another lens's read
            else if (name === "featureTrack")
                model.ft = supported && value.enable !== undefined ? model.kept(value, model.ft) : null;
            else if (name === "sceneMode")
                model.sceneCfg = supported && value.enable !== undefined ? model.kept(value, model.sceneCfg) : null;
            else if (name === "sceneStatus")
                model.sceneStat = supported && value.name !== undefined ? value : null;
            else if (name === "aiTrackSchedule")
                model.trackSched = supported && value.timeTable !== undefined ? value : null;
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== model.deviceRow)
                return;
            // With AI tracking too, AiCfg is read again afterwards.
            if (ok && command === "feature:featureTrack" && model.ftBoth)
                Devices.fetchFeature(model.deviceRow, "aiTrack");
            const fname = command.slice(8);
            const old = command.startsWith("feature:") ? model.before[fname] : undefined;
            if (old !== undefined) {
                delete model.before[fname];
                if (!ok && fname === "aiTrack")
                    model.ai = old;
                else if (!ok && fname === "featureTrack")
                    model.ft = old;
                else if (!ok && fname === "aiTrackSchedule")
                    model.trackSched = old;
            }
            if (!ok && (command === "feature:aiTrack" || command === "feature:aiTrackSchedule"
                        || command === "feature:featureTrack")) {
                model.message(qsTr("Operation failed. Please try again."));
                // Back to what the camera kept.
                Devices.fetchFeature(row, command.slice(8), command === "feature:featureTrack" && model.limitLens >= 0
                                                            ? { lens: model.limitLens } : {});
            }
        }
        function onPtzPosCalibrationChecked(row, supported, calibrated, needRecalib) {
            if (row !== model.deviceRow || !model.calibChecking)
                return;
            model.calibChecking = false;
            if (!supported || calibrated === 1) {
                model.writeAiTrack({ enable: true });
                model.recalibTip = supported && needRecalib === 1;
            } else if (calibrated === 0) {
                model.askAutoCalib = true;
            } else {
                // 'Invalid PT calibration state': the switch stays off.
                model.message(qsTr("Operation failed."));
            }
        }
        function onTrackLimitLoaded(row, state) {
            if (row !== model.deviceRow)
                return;
            model.range = state;
            model.stamp++;
        }
        function onTrackLimitDone(row, action, ok, error) {
            if (row !== model.deviceRow)
                return;
            model.busy = false;
            model.error = ok ? "" : error;
            if (!ok)
                return;
            if (action === "left") {
                model.step = 1;
            } else {
                model.step = -1;
                model.confirmClear = false;
                model.loadRange();
            }
        }
    }
}
