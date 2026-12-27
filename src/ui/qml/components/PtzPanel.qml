import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tints the icons
import QtQuick.Layouts
import QtQuick.Window
import ReolinkApp
import ReolinkApp.Core

// PTZ side panel for one camera, docked inside its live pane. A control deck
// that never moves (round pad, speed, zoom, focus, auto focus) sits above
// tabs for presets, patrol, home position and AI auto-tracking. Every part is
// gated on what the camera reports, and state is read back from the device
// (fetchPtzState) rather than assumed.
Rectangle {
    id: panel
    property int deviceRow: -1
    property bool threeD: false        // 3D positioning armed; owned by the pane
    property bool threeDAvailable: true // false on a rotated view (coordinates wouldn't map)
    signal toggleThreeD()
    signal closeRequested()
    // Placement: docked in the pane (dragged by its header: dragMoved with
    // the drag's translation, dragEnded when let go), or popped out into a
    // window of its own (floating; dragging the header moves the window).
    property bool floating: false
    signal popOutRequested()
    signal dockRequested()
    signal dragStarted()
    signal dragMoved(real dx, real dy)
    signal dragEnded()
    // Ask the pane to open the schedule editor (main window) for route
    // `patrolId`'s 168-hour table; it saves with Devices.ptzPatrolSettings.
    signal editPatrolSchedule(int patrolId, string valueTable)
    // Per-preset / home focus area: kind "preset" (presetId) or "guard";
    // label names it in the editor.
    signal editFocusArea(string kind, int presetId, string label)
    // Ask the pane to save its current frame as the preset's picture
    // (Devices.ptzPresetImagePath), then call Devices.ptzPresetSave.
    signal capturePresetFrame(int presetId, string name, bool addToPatrol)
    // Ask the pane to save its current frame to `path`, then call
    // Devices.markTrackLimit(row, step, path) (or trackFrameFailed).
    signal captureTrackFrame(int step, string path)
    // The Auto Tracking schedule (one OTHER table).
    signal editTrackSchedule(string valueTable)

    readonly property var cam: deviceRow >= 0 ? Devices.cameraInfo(deviceRow) : ({})
    // Dual-lens camera: the lens being steered, whose own abilities shape the
    // panel; -1 = the camera as a whole.
    property int lens: -1
    property bool lensChoice: false // both lenses have PTZ: offer the switch
    signal lensPicked(int lens)
    readonly property var lensAb: lens >= 0 && cam.lensPtz && cam.lensPtz.length > lens ? cam.lensPtz[lens] : null
    readonly property bool canPanTilt: lensAb ? lensAb.pt : true
    readonly property int direction: lensAb ? lensAb.direction : (cam.ptzDirection !== undefined ? cam.ptzDirection : -1)
    readonly property bool canZoom: lensAb ? lensAb.zoom && cam.capZoom === true : cam.capZoom === true
    readonly property bool canFocus: lensAb ? lensAb.zoom && cam.capFocus === true : cam.capFocus === true
    readonly property bool canSpeed: lensAb ? lensAb.speed : cam.capPtzSpeed === true
    readonly property bool canPreset: lensAb ? lensAb.preset : cam.capPtzPreset === true
    readonly property bool canPatrol: lensAb ? lensAb.patrol : cam.capPtzPatrol === true
    // The preset card menu's and the home menu's "Focus Mode".
    readonly property bool canFocusArea: lensAb ? lensAb.roiConfig === true : cam.ptzRoiConfig === true
    // Zoom by multiples; the zoom then shows Quick Zoom + the scale ruler in
    // place of the slider / buttons.
    readonly property bool canZoomMultiple: lensAb ? lensAb.zoomMultiple === true : cam.ptzZoomMultiple === true
    function focusModeName(m) {
        return m === 1 ? qsTr("Center Focus") : m === 2 ? qsTr("Area Focus") : qsTr("Global Focus");
    }
    property int speed: 32
    property var zoom: null    // { pos, min, max }
    property var focusPos: null
    property var presets: []   // enabled presets, by id
    property int nextPresetId: -1
    property var patrols: []   // enabled patrols
    // Which patrol this panel started. The NVR's GetPtzPatrol keeps `running` at
    // 0 even mid-patrol, so the state is tracked here; any manual move ends it,
    // as it does on the camera.
    property int patrolRunning: -1
    property var guard: null   // PtzGuard: the camera's home ("guard") position
    // The Auto Tracking page's state and writes, shared with the settings'
    // PTZ section (TrackingModel).
    TrackingModel {
        id: track
        deviceRow: panel.deviceRow
        cam: panel.cam
        lens: panel.lens
        active: panel.tab === "tracking"
        onMessage: (text) => { panel.calibMessage = text; calibMessageTimer.restart(); }
    }
    readonly property alias ai: track.ai
    property alias trackSched: track.trackSched
    readonly property alias ft: track.ft
    readonly property alias ftOnly: track.ftOnly
    readonly property alias ftBoth: track.ftBoth
    readonly property alias trackSwitchOn: track.switchOn
    readonly property alias trackRowsShown: track.rowsShown
    readonly property alias trackLimitLens: track.limitLens
    readonly property alias trackLimitHere: track.limitHere
    readonly property alias trackLimitShown: track.limitShown
    readonly property alias trackRange: track.range
    property alias trackStep: track.step
    property alias trackBusy: track.busy
    property alias trackError: track.error
    property alias confirmTrackClear: track.confirmClear
    readonly property alias trackStamp: track.stamp
    readonly property alias aiTrackOn: track.aiOn
    readonly property alias syncTrack: track.sync
    function trackFrameFailed(message) { trackBusy = false; trackError = message; }
    // Focus Settings (on the PTZ settings page): Default Focus Mode, Auto
    // Focus, Night Mode Focus enhancement, each shown once its gate is set
    // and its read worked.
    readonly property bool canFocusSettings: cam.capFocusDefaultMode === true || cam.capAutoFocus === true
                                             || cam.capFocusAlgorithm === true
    property var focusCfg: ({})       // ptzFocusLoaded: {mode?, autoFocus?, algorithm?}
    property string focusBusy: ""     // the key being written
    property int focusPending: 0      // its value
    property string focusMessage: ""  // "Setting succeeded." / "Operation failed. Please try again."
    readonly property bool focusShown: tab === "advanced" && canFocusSettings
    onFocusShownChanged: if (focusShown) Devices.loadPtzFocus(deviceRow)
    function setFocus(key, value) {
        focusBusy = key;
        focusPending = value;
        focusMessage = "";
        Devices.setPtzFocus(deviceRow, key, value);
    }
    property string status: ""
    property int thumbStamp: 0 // bumps to reload thumbnails after a save
    property int confirmDeleteId: -1
    property bool confirmSetHome: false
    property bool savingPreset: false
    property int renamingId: -1        // the preset whose name is being edited
    // Native patrol routes (cmd 64's cruises, whatever their enable):
    // [{ id, name, running, max, stops: [{ id, dwellTime, speed }] }], and
    // the editing state: which cards are open, the stop being set
    // ("route:index") and the route presets are being picked for.
    property bool routeNative: false
    property var routes: []
    readonly property bool canEditRoute: routeNative && canPatrol && cam.capPtzPresetEdit !== false
    property var openRoutes: ({})
    property string editStop: ""
    property int pickRoute: -1
    property int confirmDeleteRoute: -1
    readonly property bool canPatrolSettings: canEditRoute
        && (lensAb ? lensAb.patrolSettings === true : cam.capPtzPatrolSettings === true)
        && routes.some(function (r) { return r.stops.length > 0; })
    property int patrolInterval: 0       // intervalTime, s
    property var patrolIntervals: []     // the device's choices, s
    property bool settingsOpen: false
    property bool aboutOpen: false
    property int trackTipRoute: -1
    property var pickSel: []
    property bool addToPatrol: false // 's "add to patrol", off at first
    // Patrol 0's stops and room (or 16, at most 32).
    readonly property var route0: routeById(0)
    readonly property bool patrolFull: route0 !== null && route0.stops.length >= route0.max
    property bool focusing: false
    property bool savingHome: false // "Set current view as home" sent, no answer yet
    property bool homeSaved: false  // shows the confirmation for a few seconds
    // PTZ calibration.
    readonly property bool canSelfTest: lensAb ? lensAb.selfTest === true : cam.capPtzSelfTest === true
    readonly property bool canAutoCalib: cam.capPtAutoCalibration === true
    property var calib: ({})          // Devices.ptzCalibState
    readonly property bool selfTesting: calib.selfTesting === true
    readonly property bool autoCalibrating: calib.autoRunning === true
    readonly property bool calibBusy: selfTesting || autoCalibrating
    property bool confirmSelfTest: false
    property bool confirmAutoCalib: false
    property bool confirmStopCalib: false
    property bool calibSuccessTip: false
    property string calibMessage: "" // "Calibration complete" etc
    // PTZ panorama stitch: the lens's stored panorama, the busy
    // state while one is made, our session's progress. previewReady: the live
    // view plays.
    property bool previewReady: true
    readonly property bool canPanorama: cam.hostId !== undefined && Devices.panoramaStitchSupported(deviceRow, lens)
    property var panoResult: ({})
    property string panoBusy: ""
    property int panoPercent: 0
    property int panoWatchRow: -1
    // A Completed / Failed / Stopped while the generating layout shows puts
    // the console back to READY; the next cmd-810 callback decides again.
    property bool panoHoldReady: false
    // Task status 3 / 4 without our session is the third-party busy state
    // whether or not this lens supports the panorama.
    readonly property bool panoBusyShown: panoBusy !== "" && !calibBusy
    // A device row (not a plain stream); read directly, as the handlers
    // can run before `cam` is re-evaluated.
    function panoHostRow() {
        const c = deviceRow >= 0 ? Devices.cameraInfo(deviceRow) : null;
        return !!c && c.hostId !== undefined;
    }
    function refreshPanorama() {
        panoResult = canPanorama ? Devices.panoramaResult(deviceRow, lens) : ({});
        panoBusy = panoHoldReady || !panoHostRow() ? "" : Devices.panoramaBusyState(deviceRow, lens);
        const p = canPanorama ? Devices.panoramaProgress(deviceRow, lens) : ({});
        panoPercent = p.percent !== undefined ? p.percent : 0;
    }
    function updatePanoWatch() {
        // The busy state follows the camera's cmd-810 task status, always
        // watched (the third-party state needs no panorama support).
        const want = panoHostRow() ? deviceRow : -1;
        if (want === panoWatchRow)
            return;
        if (panoWatchRow >= 0)
            Devices.ptzWatchTaskStatus(panoWatchRow, false);
        panoWatchRow = want;
        if (want >= 0)
            Devices.ptzWatchTaskStatus(want, true);
    }
    onCanPanoramaChanged: { updatePanoWatch(); refreshPanorama(); }
    Component.onDestruction: if (panoWatchRow >= 0) Devices.ptzWatchTaskStatus(panoWatchRow, false)
    Connections {
        target: Devices
        function onPtzTaskStatusChanged(row) {
            if (row !== panel.deviceRow)
                return;
            panel.panoHoldReady = false;
            panel.refreshPanorama();
        }
        function onPanoramaSessionEvent(row, lens, type, data) {
            if (row !== panel.deviceRow || lens !== Math.max(panel.lens, 0))
                return;
            if ((type === "completed" || type === "failed" || type === "stopped")
                    && (panel.panoBusy === "selfChecking" || panel.panoBusy === "generating"))
                panel.panoHoldReady = true;
            panel.refreshPanorama();
            if (type === "progress")
                panel.panoPercent = data.percent;
            else if (type === "completed")
                panoView.celebrate = true;
        }
        function onPanoramaStitchControlDone(row, lens, action, ok, status, error) {
            if (row !== panel.deviceRow || lens !== panel.lens || ok)
                return;
            // The failure toast is Main.qml's.
            panel.refreshPanorama();
        }
    }
    readonly property bool stickMode: ptzStore.padStyle === "stick"
    readonly property bool hasHome: guard !== null && parseInt(guard.bexistPos) === 1

    width: 304
    // Preset cards: two 16:9 pictures across the content width (24 = margins, 8 = gap).
    readonly property int cardHeight: Math.round((width - 24 - 8) / 2 * 9 / 16)
    radius: 12
    color: "#f00f151c"
    border.color: Theme.border

    // Speed and the open tab are remembered; speed per camera.
    Settings {
        id: ptzStore
        category: "ptz"
        property string tab: "presets"
        property string padStyle: "arrows" // "arrows" | "stick"
        property bool autoCalibSuccessTipDisabled: false
    }
    function speedKey() { return "speed_h" + cam.hostId + "c" + cam.channel; }

    function load() {
        if (deviceRow < 0)
            return;
        speed = parseInt(ptzStore.value(speedKey(), 32));
        Devices.fetchPtzState(deviceRow);
        track.load(deviceRow);
        calib = Devices.ptzCalibState(deviceRow);
        focusCfg = ({});
        focusBusy = "";
        if (focusShown)
            Devices.loadPtzFocus(deviceRow);
        confirmSelfTest = confirmAutoCalib = confirmStopCalib = calibSuccessTip = false;
        Devices.ptzCalibRefresh(deviceRow, lens);
    }
    // Creation sets deviceRow too; load once then, and again only on a real change.
    property bool ready: false
    Component.onCompleted: { ready = true; load(); updatePanoWatch(); refreshPanorama(); }
    onDeviceRowChanged: {
        if (ready)
            load();
        panoHoldReady = false;
        updatePanoWatch();
        refreshPanorama();
    }
    // The self test is per lens (cmd 340 for the lens now steered).
    onLensChanged: {
        if (ready && deviceRow >= 0)
            Devices.ptzCalibRefresh(deviceRow, lens);
        panoHoldReady = false;
        refreshPanorama();
    }

    function rangeOf(v, key) {
        var r = v._range ? v._range.ZoomFocus : null;
        return r && r[key] && r[key].pos ? r[key].pos : null;
    }
    function presetLabel(id) {
        for (var i = 0; i < presets.length; i++)
            if (presets[i].id === id)
                return presets[i].name || qsTr("Preset %1").arg(id);
        return qsTr("Preset %1").arg(id);
    }
    function speedLabel(speed) {
        return speed <= 24 ? qsTr("Slow") : speed <= 40 ? qsTr("Medium")
             : speed <= 56 ? qsTr("Fast") : qsTr("Very Fast");
    }
    function setRouteTable(rid, table) {
        routes = routes.map(function (r) {
            return r.id === rid ? Object.assign({}, r, { valueTable: table }) : r;
        });
    }
    function setPatrolTrack(rid, on) {
        trackTipRoute = -1;
        routes = routes.map(function (r) {
            return r.id === rid ? Object.assign({}, r, { trackEnable: on }) : r;
        });
        Devices.ptzPatrolSettings(deviceRow, rid, { mainTrackEnable: on });
    }
    function minutesLabel(secs) { return qsTr("%1min").arg(secs / 60); }
    function routeById(rid) {
        for (var i = 0; i < routes.length; i++)
            if (routes[i].id === rid)
                return routes[i];
        return null;
    }
    function routeTitle(r) {
        return routes.length > 1 ? qsTr("Patrol Route %1").arg(r.id + 1) : qsTr("Patrol Route");
    }
    function toggleRoute(rid) {
        var o = Object.assign({}, openRoutes);
        o[rid] = !o[rid];
        openRoutes = o;
    }
    function saveRoute(rid, stops) {
        routes = routes.map(function (r) {
            return r.id === rid ? Object.assign({}, r, { stops: stops }) : r;
        });
        editStop = "";
        Devices.ptzPatrolSave(deviceRow, rid, stops);
    }
    function moveStop(rid, i, by) {
        var s = routeById(rid).stops.slice(), j = i + by;
        if (j < 0 || j >= s.length)
            return;
        var t = s[i]; s[i] = s[j]; s[j] = t;
        saveRoute(rid, s);
    }
    function removeStop(rid, i) {
        var s = routeById(rid).stops.slice();
        // The device drops a route left with no stop: ask, as for Delete route.
        if (s.length === 1) {
            confirmDeleteRoute = rid;
            return;
        }
        s.splice(i, 1);
        saveRoute(rid, s);
    }
    function setStop(rid, i, dwell, speed) {
        var s = routeById(rid).stops.slice();
        s[i] = { id: s[i].id, dwellTime: dwell, speed: speed };
        saveRoute(rid, s);
    }
    // A new route under the lowest free id, opened straight into the
    // preset picker; it reaches the device with its first stops.
    function newRoute() {
        var used = {};
        for (var i = 0; i < routes.length; i++)
            used[routes[i].id] = true;
        var rid = 0;
        while (used[rid])
            rid++;
        var r = { id: rid, name: "", running: false, fresh: true,
                  max: routes.length > 0 ? routes[0].max : 16, stops: [] };
        routes = routes.concat([r]);
        var o = Object.assign({}, openRoutes);
        o[rid] = true;
        openRoutes = o;
        editStop = "";
        pickSel = [];
        pickRoute = rid;
    }
    function cancelPick(rid) {
        pickRoute = -1;
        pickSel = [];
        var r = routeById(rid);
        if (r && r.fresh && r.stops.length === 0)
            routes = routes.filter(function (x) { return x.id !== rid; });
    }
    function deleteRoute(rid) {
        var r = routeById(rid);
        confirmDeleteRoute = -1;
        routes = routes.filter(function (x) { return x.id !== rid; });
        if (patrolRunning === rid)
            patrolRunning = -1;
        if (r && !(r.fresh && r.stops.length === 0))
            Devices.ptzPatrolDelete(deviceRow, rid);
    }
    // Each picked preset, in the presets' order, with 10 s and speed 32.
    function addStops(rid) {
        var r = routeById(rid), s = r.stops.slice();
        for (var i = 0; i < presets.length && s.length < r.max; i++)
            if (pickSel.indexOf(presets[i].id) >= 0)
                s.push({ id: presets[i].id, dwellTime: 10, speed: 32 });
        pickRoute = -1;
        pickSel = [];
        saveRoute(rid, s);
    }
    function apply(v) {
        if (v.GetZoomFocus) {
            var zf = v.GetZoomFocus.ZoomFocus;
            var zr = rangeOf(v.GetZoomFocus, "zoom"), fr = rangeOf(v.GetZoomFocus, "focus");
            zoom = { pos: zf.zoom.pos, min: zr ? zr.min : (zoom ? zoom.min : 0),
                     max: zr ? zr.max : (zoom ? zoom.max : 0) };
            focusPos = { pos: zf.focus.pos, min: fr ? fr.min : (focusPos ? focusPos.min : 0),
                         max: fr ? fr.max : (focusPos ? focusPos.max : 0) };
        }
        if (v.GetPtzPreset) {
            var all = v.GetPtzPreset.PtzPreset || [];
            var used = {}, on = [];
            for (var i = 0; i < all.length; i++)
                if (parseInt(all[i].enable) === 1) {
                    on.push(all[i]);
                    used[all[i].id] = true;
                }
            on.sort(function (a, b) { return a.id - b.id; });
            presets = on;
            nextPresetId = -1;
            for (var id = 0; id < Math.max(64, all.length); id++)
                if (!used[id]) { nextPresetId = id; break; }
        }
        if (v.GetPtzPatrol) {
            var ps = v.GetPtzPatrol.PtzPatrol || [];
            routeNative = v.GetPtzPatrol.native === true;
            if (routeNative) {
                // No route listed: patrol 0 starts empty.
                var rs = ps.length > 0 ? ps : [{ id: 0, name: "", running: false, maxStops: 16, preset: [] }];
                patrolInterval = v.GetPtzPatrol.intervalTime || 0;
                patrolIntervals = v.GetPtzPatrol.intervals || [];
                routes = rs.map(function (r) {
                    return { id: r.id, name: r.name, running: r.running === true,
                             max: r.maxStops || 16,
                             valueTable: r.valueTable || "", hasSchedule: r.hasSchedule === true,
                             trackEnable: r.trackEnable === true,
                             stops: (r.preset || []).map(function (x) {
                                 return { id: x.id, dwellTime: x.dwellTime, speed: x.speed };
                             }) };
                });
                patrols = ps.filter(function (r) { return (r.preset || []).length > 0; });
            } else {
                patrols = ps.filter(function (p) { return parseInt(p.enable) === 1; });
            }
            // The native read says whether one is under way (<cruising>).
            for (var k = 0; k < patrols.length; k++)
                if (patrols[k].running === true)
                    patrolRunning = patrols[k].id;
        }
        if (v.PresetImages)
            thumbStamp++;
        if (v.GetPtzGuard)
            guard = v.GetPtzGuard.PtzGuard;
    }

    // Lens positions settle a moment after a move; the camera refocuses itself.
    Timer { id: lensRefresh; interval: 2000; onTriggered: { Devices.fetchZoomFocus(panel.deviceRow); lensRefreshLate.restart(); } }
    Timer { id: lensRefreshLate; interval: 3500; onTriggered: Devices.fetchZoomFocus(panel.deviceRow) }
    Timer { id: stateRefresh; interval: 800; onTriggered: Devices.fetchPtzState(panel.deviceRow) }
    Timer { id: homeSavedTimer; interval: 5000; onTriggered: panel.homeSaved = false }
    function lensMoved() { lensRefresh.restart(); patrolRunning = -1; }

    Connections {
        target: Devices
        function onPtzStateLoaded(row, values) { if (row === panel.deviceRow) panel.apply(values); }
        function onPtzCalibChanged(row) {
            if (row !== panel.deviceRow)
                return;
            panel.calib = Devices.ptzCalibState(row);
            if (!panel.autoCalibrating)
                panel.confirmStopCalib = false;
        }
        function onPtzCalibMessage(row, text) {
            if (row !== panel.deviceRow)
                return;
            panel.calibMessage = text;
            calibMessageTimer.restart();
        }
        function onPtzAutoCalibSucceeded(row) {
            if (row !== panel.deviceRow)
                return;
            if (ptzStore.autoCalibSuccessTipDisabled) {
                panel.calibMessage = qsTr("Pinpoint Calibration completed");
                calibMessageTimer.restart();
            } else {
                panel.calibSuccessTip = true;
            }
        }
        function onPtzFocusLoaded(row, state) {
            if (row !== panel.deviceRow)
                return;
            panel.focusCfg = state;
        }
        function onPtzFocusDone(row, key, ok) {
            if (row !== panel.deviceRow)
                return;
            panel.focusBusy = "";
            if (ok) {
                var c = Object.assign({}, panel.focusCfg);
                c[key] = key === "autoFocus" ? panel.focusPending === 1 : panel.focusPending;
                panel.focusCfg = c;
            }
            if (ok && key !== "mode")
                return;
            panel.focusMessage = ok ? qsTr("Setting succeeded.") : qsTr("Operation failed. Please try again.");
            focusMessageTimer.restart();
        }
        function onPtzCommandDone(row, command, ok, error) {
            if (row !== panel.deviceRow)
                return;
            if (command === "AutoFocus")
                panel.focusing = false;
            if (command === "SetPtzFocusArea") { // the editor reports its own outcome
                if (ok)
                    stateRefresh.restart();
                return;
            }
            if (command === "SetPtzGuard" && panel.savingHome) {
                panel.savingHome = false;
                panel.homeSaved = ok;
                if (ok)
                    homeSavedTimer.restart();
            }
            panel.status = ok ? "" : qsTr("%1 failed: %2").arg(command).arg(error);
            if (!ok && command === "StartPatrol")
                panel.patrolRunning = -1;
            if (!ok && (command === "SetPtzPreset" || command === "SetPtzCruise"))
                stateRefresh.restart(); // show what the device kept
            if (!ok)
                return;
            if (command === "StartPatrol" || command === "StopPatrol")
                return;
            if (command === "Set3DPos" || command === "StartZoomFocus" || command === "AutoFocus")
                panel.lensMoved();
            else
                stateRefresh.restart();
        }
    }

    // Used by the pane: mouse wheel over the video in 3D mode zooms the lens.
    function nudgeZoom(steps) {
        if (!zoom || zoom.max <= zoom.min)
            return;
        var target = Math.max(zoom.min, Math.min(zoom.max, zoom.pos + steps));
        if (target === zoom.pos)
            return;
        zoom = { pos: target, min: zoom.min, max: zoom.max };
        Devices.ptzZoomFocusTo(deviceRow, "zoom", target);
    }
    function goHome() {
        Devices.ptzGuard(deviceRow, "toPos");
        lensMoved();
    }

    // Tabs this camera has something for, in order; falls back to the first.
    readonly property var tabs: {
        var t = [];
        if (canPreset) t.push({ key: "presets", label: qsTr("Presets"), icon: "ptz-presets" });
        if (canPatrol || (lensAb === null && patrols.length > 0)) t.push({ key: "patrol", label: qsTr("Patrol"), icon: "ptz-patrol" });
        if (guard !== null) t.push({ key: "home", label: qsTr("Home"), icon: "ptz-home" });
        if (ai !== null || ftOnly) t.push({ key: "tracking", label: qsTr("Tracking"), icon: "ptz-tracking" });
        if (canSelfTest || canAutoCalib || canFocusSettings) t.push({ key: "advanced", label: qsTr("Advanced"), icon: "ptz-advanced" });
        return t;
    }
    // The owner asks for a tab: `wantedTab`, each time `tabAsk` grows. Later,
    // so that the stored tab isn't read over it while the panel is made.
    property string wantedTab: ""
    property int tabAsk: 0
    function takeTab() { if (tabAsk > 0 && wantedTab !== "") ptzStore.tab = wantedTab; }
    onTabAskChanged: Qt.callLater(takeTab)
    readonly property string tab: {
        if (calibBusy || panoBusyShown) // The console shows only its busy state
            return "";
        for (var i = 0; i < tabs.length; i++)
            if (tabs[i].key === ptzStore.tab) return ptzStore.tab;
        return tabs.length > 0 ? tabs[0].key : "";
    }

    // ---- themed building blocks ---------------------------------------------
    component Pill: Rectangle {
        id: pill
        property string label: ""
        property string icon: ""
        property string iconName: "" // a qrc:/icons/ui PNG, tinted
        property bool active: false
        property bool primary: false
        property bool danger: false
        property bool enabledPill: true
        signal activated()
        implicitWidth: pillRow.implicitWidth + 24
        implicitHeight: 30
        radius: height / 2
        opacity: enabledPill ? 1 : 0.45
        color: (active || primary) ? (pillHover.hovered ? Theme.accent : Theme.accentDim)
                                   : (pillHover.hovered ? Theme.border : Theme.surfaceAlt)
        border.color: danger ? Theme.danger : ((active || primary) ? Theme.accent : Theme.border)
        Behavior on color { ColorAnimation { duration: 100 } }
        Row {
            id: pillRow
            anchors.centerIn: parent
            spacing: 6
            IconImage {
                visible: pill.iconName !== ""
                source: pill.iconName !== "" ? "qrc:/icons/ui/" + pill.iconName + ".png" : ""
                sourceSize: Qt.size(16, 16)
                color: pill.danger ? Theme.danger : Theme.text
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                visible: pill.icon !== ""
                text: pill.icon
                color: pill.danger ? Theme.danger : Theme.text
                font.pixelSize: 14
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: pill.label
                color: pill.danger ? Theme.danger : Theme.text
                font.pixelSize: 12
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        HoverHandler { id: pillHover; cursorShape: pill.enabledPill ? Qt.PointingHandCursor : Qt.ArrowCursor }
        TapHandler {
            enabled: pill.enabledPill
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: pill.activated()
        }
    }
    // Round icon-only button (reorder, edit, remove, collapse...).
    component IconButton: Rectangle {
        id: ib
        property string iconName: ""
        property string tip: ""
        property bool small: false
        property bool active: false
        property bool danger: false
        property bool enabledBtn: true
        property real iconRotation: 0
        signal activated()
        implicitWidth: small ? 26 : 30
        implicitHeight: implicitWidth
        radius: width / 2
        opacity: enabledBtn ? 1 : 0.35
        color: active ? Theme.accentDim
             : ibHover.hovered && enabledBtn ? (danger ? Theme.dangerBorder : Theme.border) : "transparent"
        border.color: active ? Theme.accent : "transparent"
        Behavior on color { ColorAnimation { duration: 100 } }
        IconImage {
            anchors.centerIn: parent
            source: ib.iconName !== "" ? "qrc:/icons/ui/" + ib.iconName + ".png" : ""
            sourceSize: Qt.size(ib.small ? 16 : 18, ib.small ? 16 : 18)
            color: ib.danger && ibHover.hovered ? Theme.dangerText
                 : (ib.active || ibHover.hovered ? Theme.text : Theme.textSoft)
            rotation: ib.iconRotation
            Behavior on rotation { NumberAnimation { duration: 120 } }
        }
        HoverHandler { id: ibHover; cursorShape: ib.enabledBtn ? Qt.PointingHandCursor : Qt.ArrowCursor }
        TapHandler {
            enabled: ib.enabledBtn
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: ib.activated()
        }
        ToolTip.visible: tip !== "" && ibHover.hovered
        ToolTip.delay: 500
        ToolTip.text: tip
    }
    // A round tinted icon chip at the head of a card or row.
    component Badge: Rectangle {
        property string iconName: ""
        property bool accent: false
        implicitWidth: 32
        implicitHeight: 32
        radius: 16
        color: accent ? Theme.accentDim : Theme.surfaceAlt
        Behavior on color { ColorAnimation { duration: 120 } }
        IconImage {
            anchors.centerIn: parent
            source: parent.iconName !== "" ? "qrc:/icons/ui/" + parent.iconName + ".png" : ""
            sourceSize: Qt.size(18, 18)
            color: parent.accent ? Theme.text : Theme.accent
        }
    }
    // A titled group: icon + title (+ subtitle), then its rows. Collapsible
    // cards show a chevron and emit toggled() from the header.
    component Card: Rectangle {
        id: card
        property string title: ""
        property string subtitle: ""
        property string iconName: ""
        property bool collapsible: false
        property bool expanded: true
        signal toggled()
        default property alias content: cardBody.data
        Layout.fillWidth: true
        implicitHeight: cardCol.implicitHeight + 24
        radius: 12
        color: Theme.surface
        border.color: Theme.border
        ColumnLayout {
            id: cardCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 12
            spacing: 10
            RowLayout {
                visible: card.title !== ""
                Layout.fillWidth: true
                spacing: 10
                Badge { visible: card.iconName !== ""; iconName: card.iconName }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1
                    Text {
                        Layout.fillWidth: true
                        text: card.title
                        color: Theme.text
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Text {
                        visible: card.subtitle !== ""
                        Layout.fillWidth: true
                        text: card.subtitle
                        color: Theme.textMuted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                }
                IconImage {
                    visible: card.collapsible
                    source: "qrc:/icons/ui/ptz-chevron-down.png"
                    sourceSize: Qt.size(18, 18)
                    color: Theme.textMuted
                    rotation: card.expanded ? 180 : 0
                    Behavior on rotation { NumberAnimation { duration: 120 } }
                }
                TapHandler { enabled: card.collapsible; onTapped: card.toggled() }
                HoverHandler { cursorShape: card.collapsible ? Qt.PointingHandCursor : Qt.ArrowCursor }
            }
            ColumnLayout {
                id: cardBody
                visible: !card.collapsible || card.expanded
                Layout.fillWidth: true
                spacing: 10
            }
        }
    }
    // One setting: title (+ caption) on the left, its control(s) on the right.
    component SettingLine: RowLayout {
        id: line
        property string title: ""
        property string caption: ""
        property bool clickable: false
        signal clicked()
        default property alias control: lineCtl.data
        Layout.fillWidth: true
        spacing: 10
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text {
                Layout.fillWidth: true
                text: line.title
                color: Theme.text
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }
            Text {
                visible: line.caption !== ""
                Layout.fillWidth: true
                text: line.caption
                color: Theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
        }
        Row {
            id: lineCtl
            spacing: 4
            Layout.alignment: Qt.AlignVCenter
        }
        TapHandler { enabled: line.clickable; onTapped: line.clicked() }
        HoverHandler { cursorShape: line.clickable ? Qt.PointingHandCursor : Qt.ArrowCursor }
    }
    // A full-width outlined "+ add" row.
    component AddRow: Rectangle {
        id: addRow
        property string label: ""
        property bool enabledRow: true
        signal activated()
        Layout.fillWidth: true
        implicitHeight: 38
        radius: 10
        opacity: enabledRow ? 1 : 0.45
        color: addHover.hovered && enabledRow ? Theme.surfaceAlt : "transparent"
        border.color: addHover.hovered && enabledRow ? Theme.accent : Theme.border
        Behavior on color { ColorAnimation { duration: 100 } }
        Row {
            anchors.centerIn: parent
            spacing: 6
            IconImage {
                source: "qrc:/icons/ui/ptz-add.png"
                sourceSize: Qt.size(18, 18)
                color: Theme.accent
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: addRow.label
                color: Theme.text
                font.pixelSize: 12
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        HoverHandler { id: addHover; cursorShape: addRow.enabledRow ? Qt.PointingHandCursor : Qt.ArrowCursor }
        TapHandler { enabled: addRow.enabledRow; onTapped: addRow.activated() }
    }
    // A quiet centred note for an empty tab.
    component EmptyNote: ColumnLayout {
        property string iconName: ""
        property string text: ""
        Layout.fillWidth: true
        Layout.topMargin: 12
        spacing: 6
        IconImage {
            Layout.alignment: Qt.AlignHCenter
            source: parent.iconName !== "" ? "qrc:/icons/ui/" + parent.iconName + ".png" : ""
            sourceSize: Qt.size(28, 28)
            color: Theme.textMuted
        }
        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: parent.text
            color: Theme.textMuted
            font.pixelSize: 12
            wrapMode: Text.WordWrap
        }
    }
    // Round press-and-hold lens button: continuous PtzCtrl until release.
    component HoldButton: Rectangle {
        id: hold
        property string op: ""
        property string glyph: ""
        implicitWidth: 30
        implicitHeight: 30
        radius: width / 2
        color: holdArea.pressed ? Theme.accentDim : (holdArea.containsMouse ? Theme.border : Theme.surfaceAlt)
        border.color: holdArea.containsMouse ? Theme.accent : Theme.border
        Text { anchors.centerIn: parent; text: hold.glyph; color: Theme.text; font.pixelSize: 16 }
        MouseArea {
            id: holdArea
            anchors.fill: parent
            hoverEnabled: true
            preventStealing: true
            cursorShape: Qt.PointingHandCursor
            onPressed: Devices.ptzMove(panel.deviceRow, hold.op, panel.speed)
            onReleased: { Devices.ptzStop(panel.deviceRow); panel.lensMoved(); }
            onCanceled: { Devices.ptzStop(panel.deviceRow); panel.lensMoved(); }
        }
    }
    component ThemedSlider: Slider {
        id: ts
        implicitHeight: 24
        background: Item {
            x: ts.leftPadding
            y: ts.topPadding + ts.availableHeight / 2 - height / 2
            width: ts.availableWidth
            height: 4
            Rectangle { anchors.fill: parent; radius: 2; color: Theme.border }
            Rectangle { width: ts.visualPosition * parent.width; height: parent.height; radius: 2; color: Theme.accent }
        }
        handle: Rectangle {
            x: ts.leftPadding + ts.visualPosition * (ts.availableWidth - width)
            y: ts.topPadding + ts.availableHeight / 2 - height / 2
            width: ts.pressed || ts.hovered ? 16 : 14
            height: width
            radius: width / 2
            color: ts.pressed ? Theme.text : Theme.accent
            border.color: "#0f151c"
            border.width: 2
            Behavior on width { NumberAnimation { duration: 80 } }
        }
    }
    component ThemedSwitch: Switch {
        id: sw
        indicator: Rectangle {
            implicitWidth: 38
            implicitHeight: 20
            x: sw.leftPadding
            y: sw.height / 2 - height / 2
            radius: height / 2
            color: sw.checked ? Theme.accentDim : Theme.surfaceAlt
            border.color: sw.checked ? Theme.accent : Theme.border
            Rectangle {
                width: 14; height: 14; radius: 7
                anchors.verticalCenter: parent.verticalCenter
                x: sw.checked ? parent.width - width - 3 : 3
                color: sw.checked ? Theme.text : Theme.textMuted
                Behavior on x { NumberAnimation { duration: 120 } }
            }
        }
        contentItem: Text {
            leftPadding: sw.indicator.width + 10
            text: sw.text
            color: Theme.text
            font.pixelSize: 12
            verticalAlignment: Text.AlignVCenter
        }
    }
    // A small choice of values as chips (timeouts and the like).
    component Chips: Flow {
        id: chips
        property var options: []   // [{ value, label }]
        property var value
        signal picked(var value)
        spacing: 4
        Repeater {
            model: chips.options
            delegate: Pill {
                required property var modelData
                label: modelData.label
                active: modelData.value === chips.value
                implicitHeight: 26
                onActivated: chips.picked(modelData.value)
            }
        }
    }
    component Caption: Text {
        color: Theme.textMuted
        font.pixelSize: 11
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
    }
    component LensBlock: ColumnLayout {
        id: lens
        property string title: ""
        property string what: "zoom"    // "zoom" | "focus"
        property var lensState: null    // { pos, min, max }
        property string decOp: ""
        property string incOp: ""
        Layout.fillWidth: true
        spacing: 2
        RowLayout {
            Layout.fillWidth: true
            Text { text: lens.title; color: Theme.text; font.pixelSize: 12; font.bold: true }
            Item { Layout.fillWidth: true }
            Text {
                text: lens.lensState ? Math.round(lensSlider.value) + " / " + lens.lensState.max : "—"
                color: Theme.textMuted
                font.pixelSize: 11
                font.family: "monospace"
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            HoldButton { op: lens.decOp; glyph: "−" }
            ThemedSlider {
                id: lensSlider
                Layout.fillWidth: true
                enabled: !!lens.lensState && lens.lensState.max > lens.lensState.min
                from: lens.lensState ? lens.lensState.min : 0
                to: lens.lensState ? lens.lensState.max : 1
                stepSize: 1
                value: lens.lensState ? lens.lensState.pos : 0
                onPressedChanged: if (!pressed) {
                    Devices.ptzZoomFocusTo(panel.deviceRow, lens.what, Math.round(value));
                    panel.lensMoved();
                }
            }
            HoldButton { op: lens.incOp; glyph: "+" }
        }
    }

    // ---- layout ---------------------------------------------------------------
    // Wheel over the panel never reaches the pane behind it (whose wheel
    // zooms the video): what the panel's own controls don't use stops here.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.NoButton
        onWheel: (w) => w.accepted = true
    }
    Flickable {
        id: scroller
        anchors.fill: parent
        anchors.margins: 12
        contentHeight: col.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        ColumnLayout {
            id: col
            width: parent.width
            spacing: 10

            // Header: title, camera, 3D, close.
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                ColumnLayout {
                    id: grip
                    spacing: 0
                    Layout.fillWidth: true
                    // Drag the title to move the panel (or its window).
                    HoverHandler { cursorShape: gripDrag.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor }
                    DragHandler {
                        id: gripDrag
                        target: null
                        dragThreshold: 2
                        onActiveChanged: {
                            if (active && panel.floating)
                                grip.Window.window.startSystemMove();
                            else if (!panel.floating)
                                active ? panel.dragStarted() : panel.dragEnded();
                        }
                        onTranslationChanged: if (active && !panel.floating) panel.dragMoved(translation.x, translation.y)
                    }
                    Text { text: qsTr("PTZ"); color: Theme.text; font.pixelSize: 15; font.bold: true }
                    Text {
                        Layout.fillWidth: true
                        text: panel.cam.name || ""
                        color: Theme.textMuted
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }
                Pill {
                    visible: panel.cam.capPtz3D === true
                    icon: "⌖"
                    label: "3D"
                    active: panel.threeD
                    enabledPill: panel.threeDAvailable
                    onActivated: panel.toggleThreeD()
                    ToolTip.visible: tdHover.hovered
                    ToolTip.delay: 400
                    ToolTip.text: panel.threeDAvailable
                                  ? qsTr("3D positioning: click the video to centre that spot, drag a box to zoom into it, double-click to zoom in. Esc leaves.")
                                  : qsTr("3D positioning isn't available while the view is rotated")
                    HoverHandler { id: tdHover }
                }
                Rectangle { // pop out into a window / dock back into the pane
                    width: 30; height: 30; radius: 15
                    color: popArea.containsMouse ? Theme.border : "transparent"
                    Text {
                        anchors.centerIn: parent
                        text: panel.floating ? "⇲" : "⧉"
                        color: Theme.textMuted
                        font.pixelSize: 14
                    }
                    MouseArea {
                        id: popArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: panel.floating ? panel.dockRequested() : panel.popOutRequested()
                    }
                    ToolTip.visible: popArea.containsMouse
                    ToolTip.delay: 400
                    ToolTip.text: panel.floating ? qsTr("Dock in the live view") : qsTr("Pop out into its own window")
                }
                Rectangle {
                    width: 30; height: 30; radius: 15
                    color: closeArea.containsMouse ? Theme.border : "transparent"
                    Text { anchors.centerIn: parent; text: "✕"; color: Theme.textMuted; font.pixelSize: 13 }
                    MouseArea {
                        id: closeArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: panel.closeRequested()
                    }
                }
            }

            // ---- which lens the controls below steer ----------------------
            RowLayout {
                visible: panel.lensChoice
                Layout.fillWidth: true
                spacing: 0
                Repeater {
                    model: panel.lensChoice ? 2 : 0
                    delegate: Rectangle {
                        id: lensTab
                        required property int index
                        readonly property bool current: panel.lens === index
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1 // equal halves
                        implicitHeight: 34
                        topLeftRadius: index === 0 ? 8 : 0
                        bottomLeftRadius: topLeftRadius
                        topRightRadius: index === 1 ? 8 : 0
                        bottomRightRadius: topRightRadius
                        color: current ? Theme.accent : lensTabHover.hovered ? Theme.border : Theme.surfaceAlt
                        border.color: current ? Theme.accent : Theme.border
                        activeFocusOnTab: true
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: lensTabText.text
                        Accessible.checked: current
                        Accessible.onPressAction: panel.lensPicked(index)
                        Keys.onReturnPressed: panel.lensPicked(index)
                        Keys.onSpacePressed: panel.lensPicked(index)
                        Text {
                            id: lensTabText
                            anchors.fill: parent
                            anchors.margins: 6
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            text: panel.cam ? Devices.lensName(panel.deviceRow, lensTab.index) : ""
                            color: lensTab.current ? "#06121c" : Theme.text
                            font.pixelSize: 12
                            font.bold: lensTab.current
                            elide: Text.ElideRight
                        }
                        HoverHandler { id: lensTabHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler {
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            onTapped: panel.lensPicked(lensTab.index)
                        }
                    }
                }
            }

            // ---- calibration busy state -----------------------------------
            Rectangle {
                visible: panel.calibBusy
                Layout.fillWidth: true
                implicitHeight: busyCol.implicitHeight + 24
                radius: 10
                color: Theme.surface
                ColumnLayout {
                    id: busyCol
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 8
                    BusyIndicator {
                        Layout.alignment: Qt.AlignHCenter
                        implicitWidth: 32
                        implicitHeight: 32
                        running: panel.calibBusy
                    }
                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        color: Theme.text
                        font.pixelSize: 13
                        font.bold: panel.autoCalibrating
                        text: panel.autoCalibrating
                              ? qsTr("Calibrating...") + Math.max(0, Math.min(100, panel.calib.percent || 0)) + "%"
                              : qsTr("Calibrating. %1 is temporarily unavailable.").arg(qsTr("PTZ"))
                    }
                    Caption {
                        visible: panel.autoCalibrating
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Calibrate again whenever the camera has been moved.")
                    }
                    Pill { // Only while processing
                        visible: panel.autoCalibrating && !panel.confirmStopCalib
                        Layout.alignment: Qt.AlignHCenter
                        label: qsTr("Finish")
                        onActivated: panel.confirmStopCalib = true
                    }
                    ColumnLayout {
                        visible: panel.autoCalibrating && panel.confirmStopCalib
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.text
                            font.pixelSize: 12
                            font.bold: true
                            text: qsTr("Stop Pinpoint Calibration?")
                        }
                        Caption { text: qsTr("If you stop now, the calibration is lost. Stop anyway?") }
                        Row {
                            spacing: 6
                            Pill { label: qsTr("Cancel"); onActivated: panel.confirmStopCalib = false }
                            Pill {
                                label: qsTr("Finish")
                                danger: true
                                onActivated: {
                                    panel.confirmStopCalib = false;
                                    Devices.ptzAutoCalibStop(panel.deviceRow);
                                }
                            }
                        }
                    }
                }
            }

            // ---- panorama busy state (panorama) ---------------------------
            PtzPanoramaBusy {
                visible: panel.panoBusyShown
                Layout.fillWidth: true
                deviceRow: panel.deviceRow
                lens: panel.lens
                busyState: panel.panoBusy
                percent: panel.panoPercent
            }

            // ---- panorama -------------------------------------------------
            PtzPanorama {
                id: panoView
                visible: panel.canPanorama && !panel.calibBusy && !panel.panoBusyShown
                Layout.fillWidth: true
                deviceRow: panel.deviceRow
                lens: panel.lens
                previewReady: panel.previewReady
                result: panel.panoResult
            }

            // ---- control deck ----
            Rectangle {
                visible: !panel.calibBusy && !panel.panoBusyShown
                Layout.fillWidth: true
                implicitHeight: deck.implicitHeight + 24
                radius: 10
                color: Theme.surface
                border.color: Theme.border

                ColumnLayout {
                    id: deck
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 10

                    // Arrow pad or joystick, with the style switch in the corner. The
                    // joystick's centre is its knob, so its home button sits opposite.
                    Item {
                        visible: panel.canPanTilt
                        Layout.fillWidth: true
                        implicitHeight: 156
                        Loader {
                            anchors.centerIn: parent
                            sourceComponent: panel.stickMode ? stickComponent : padComponent
                        }
                        Component {
                            id: padComponent
                            PtzPad {
                                deviceRow: panel.deviceRow
                                speed: panel.speed
                                showHome: panel.hasHome
                                direction: panel.direction
                                diagonal: panel.cam.capPtzDiagonal !== false
                                onMoved: panel.patrolRunning = -1
                                onHomeRequested: panel.goHome()
                            }
                        }
                        Component {
                            id: stickComponent
                            PtzStick {
                                deviceRow: panel.deviceRow
                                maxSpeed: panel.speed
                                direction: panel.direction
                                diagonal: panel.cam.capPtzDiagonal !== false
                                onMoved: panel.patrolRunning = -1
                            }
                        }
                        Rectangle { // style switch
                            anchors.top: parent.top
                            anchors.right: parent.right
                            width: 30
                            height: styleColumn.implicitHeight + 4
                            radius: width / 2
                            color: Theme.surfaceAlt
                            border.color: Theme.border
                            Column {
                                id: styleColumn
                                anchors.centerIn: parent
                                spacing: 2
                                Repeater {
                                    model: [{ key: "arrows", glyph: "✛", tip: qsTr("Arrows: hold one to move at the set speed") },
                                            { key: "stick", glyph: "◉", tip: qsTr("Joystick: push further to move faster") }]
                                    delegate: Rectangle {
                                        id: styleButton
                                        required property var modelData
                                        readonly property bool current: ptzStore.padStyle === modelData.key
                                        width: 26
                                        height: 26
                                        radius: 13
                                        color: current ? Theme.accentDim : (styleHover.hovered ? Theme.border : "transparent")
                                        Text {
                                            anchors.centerIn: parent
                                            text: styleButton.modelData.glyph
                                            color: styleButton.current ? Theme.text : Theme.textMuted
                                            font.pixelSize: 13
                                        }
                                        HoverHandler { id: styleHover; cursorShape: Qt.PointingHandCursor }
                                        TapHandler { onTapped: ptzStore.padStyle = styleButton.modelData.key }
                                        ToolTip.visible: styleHover.hovered
                                        ToolTip.delay: 400
                                        ToolTip.text: modelData.tip
                                    }
                                }
                            }
                        }
                        Rectangle { // home, for the joystick
                            visible: panel.stickMode && panel.hasHome
                            anchors.top: parent.top
                            anchors.left: parent.left
                            width: 30
                            height: 30
                            radius: 15
                            color: stickHomeHover.hovered ? Theme.border : Theme.surfaceAlt
                            border.color: stickHomeHover.hovered ? Theme.accent : Theme.border
                            Text { anchors.centerIn: parent; text: "⌂"; color: Theme.text; font.pixelSize: 16 }
                            HoverHandler { id: stickHomeHover; cursorShape: Qt.PointingHandCursor }
                            TapHandler { onTapped: panel.goHome() }
                            ToolTip.visible: stickHomeHover.hovered
                            ToolTip.delay: 500
                            ToolTip.text: qsTr("Return to home")
                        }
                    }

                    RowLayout {
                        visible: panel.canSpeed
                        Layout.fillWidth: true
                        spacing: 8
                        Text { text: panel.stickMode ? qsTr("Max speed") : qsTr("Speed"); color: Theme.textMuted; font.pixelSize: 12 }
                        ThemedSlider {
                            Layout.fillWidth: true
                            from: 1; to: 64; stepSize: 1
                            value: panel.speed
                            onMoved: {
                                panel.speed = Math.round(value);
                                ptzStore.setValue(panel.speedKey(), panel.speed);
                            }
                        }
                        Text {
                            text: panel.speed
                            color: Theme.textMuted
                            font.pixelSize: 11
                            font.family: "monospace"
                            Layout.preferredWidth: 20
                            horizontalAlignment: Text.AlignRight
                        }
                    }

                    Rectangle {
                        visible: panel.canZoom || panel.canFocus || panel.canZoomMultiple
                        Layout.fillWidth: true
                        implicitHeight: 1
                        color: Theme.border
                    }

                    PtzZoomMultiple {
                        visible: panel.canZoomMultiple
                        Layout.fillWidth: true
                        deviceRow: panel.deviceRow
                        lens: panel.lens
                    }
                    LensBlock {
                        visible: panel.canZoom && !panel.canZoomMultiple
                        title: qsTr("Zoom")
                        what: "zoom"; lensState: panel.zoom; decOp: "ZoomDec"; incOp: "ZoomInc"
                    }
                    LensBlock {
                        visible: panel.canFocus
                        title: qsTr("Focus")
                        what: "focus"; lensState: panel.focusPos; decOp: "FocusDec"; incOp: "FocusInc"
                    }
                    Pill {
                        visible: panel.canFocus && panel.canZoom
                        Layout.alignment: Qt.AlignHCenter
                        icon: "◎"
                        label: panel.focusing ? qsTr("Focusing…") : qsTr("Auto focus")
                        enabledPill: !panel.focusing
                        onActivated: {
                            panel.focusing = true;
                            Devices.ptzAutoFocus(panel.deviceRow);
                        }
                        ToolTip.visible: afHover.hovered
                        ToolTip.delay: 500
                        ToolTip.text: qsTr("Refocus now. The camera also refocuses by itself after every move.")
                        HoverHandler { id: afHover }
                    }
                }
            }

            // ---- tabs ----
            // A segmented bar: each tab an icon over its label, so five fit
            // even in a narrow docked panel.
            Rectangle {
                visible: panel.tabs.length > 0 && !panel.calibBusy
                Layout.fillWidth: true
                implicitHeight: 52
                radius: 14
                color: Theme.window
                border.color: Theme.border
                Row {
                    anchors.fill: parent
                    anchors.margins: 4
                    spacing: 2
                    Repeater {
                        model: panel.tabs
                        delegate: Rectangle {
                            id: tabBtn
                            required property var modelData
                            readonly property bool current: panel.tab === modelData.key
                            width: (parent.width - parent.spacing * (panel.tabs.length - 1)) / panel.tabs.length
                            height: parent.height
                            radius: 10
                            color: current ? Theme.accentDim : (tabHover.hovered ? Theme.surfaceAlt : "transparent")
                            border.color: current ? Theme.accent : "transparent"
                            Behavior on color { ColorAnimation { duration: 100 } }
                            Column {
                                anchors.centerIn: parent
                                width: parent.width
                                spacing: 2
                                IconImage {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    source: "qrc:/icons/ui/" + tabBtn.modelData.icon + ".png"
                                    sourceSize: Qt.size(18, 18)
                                    color: tabBtn.current ? Theme.text : (tabHover.hovered ? Theme.textSoft : Theme.textMuted)
                                }
                                Text {
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    text: tabBtn.modelData.label
                                    color: tabBtn.current ? Theme.text : (tabHover.hovered ? Theme.textSoft : Theme.textMuted)
                                    font.pixelSize: panel.tabs.length >= 5 ? 10 : 11
                                    font.weight: tabBtn.current ? Font.DemiBold : Font.Normal
                                    elide: Text.ElideRight
                                }
                            }
                            HoverHandler { id: tabHover; cursorShape: Qt.PointingHandCursor }
                            TapHandler { onTapped: ptzStore.tab = tabBtn.modelData.key }
                            ToolTip.visible: tabHover.hovered
                            ToolTip.delay: 600
                            ToolTip.text: modelData.label
                        }
                    }
                }
            }

            // Presets: a grid of picture cards, plus one to save the current view.
            GridLayout {
                visible: panel.tab === "presets"
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 8
                rowSpacing: 8
                Repeater {
                    model: panel.presets
                    delegate: Rectangle {
                        id: card
                        required property var modelData
                        readonly property bool confirming: panel.confirmDeleteId === modelData.id
                        readonly property bool editable: panel.cam.capPtzPresetEdit !== false
                        readonly property string label: modelData.name || qsTr("Preset %1").arg(modelData.id)
                        Layout.fillWidth: true
                        Layout.preferredHeight: panel.cardHeight + 34
                        radius: 12
                        color: cardHover.hovered ? Theme.surfaceAlt : Theme.surface
                        border.color: cardHover.hovered ? Theme.accent : Theme.border
                        Behavior on color { ColorAnimation { duration: 100 } }
                        Behavior on border.color { ColorAnimation { duration: 100 } }
                        HoverHandler { id: cardHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler {
                            enabled: !card.confirming
                            onTapped: { Devices.ptzPreset(panel.deviceRow, card.modelData.id); panel.lensMoved(); }
                        }

                        // The picture, its corners rounded to the card's.
                        Item {
                            id: picBox
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 4
                            height: panel.cardHeight - 4
                            Rectangle { anchors.fill: parent; color: Theme.paneBackground }
                            Image {
                                id: thumb
                                anchors.fill: parent
                                fillMode: Image.PreserveAspectCrop
                                cache: false
                                asynchronous: true
                                source: "file://" + Devices.ptzPresetImagePath(panel.deviceRow, card.modelData.id)
                                        + "?" + panel.thumbStamp
                            }
                            IconImage { // no picture saved yet
                                anchors.centerIn: parent
                                visible: thumb.status !== Image.Ready
                                source: "qrc:/icons/ui/ptz-presets.png"
                                sourceSize: Qt.size(28, 28)
                                color: Theme.textMuted
                            }
                            Rectangle { // hover: dim, with "go to" in the middle
                                anchors.fill: parent
                                color: "#000000"
                                opacity: cardHover.hovered && !card.confirming ? 0.35 : 0
                                Behavior on opacity { NumberAnimation { duration: 120 } }
                            }
                            Rectangle {
                                anchors.centerIn: parent
                                width: 36; height: 36; radius: 18
                                color: Theme.accent
                                opacity: cardHover.hovered && !card.confirming ? 1 : 0
                                scale: cardHover.hovered ? 1 : 0.85
                                Behavior on opacity { NumberAnimation { duration: 120 } }
                                Behavior on scale { NumberAnimation { duration: 120 } }
                                IconImage {
                                    anchors.centerIn: parent
                                    source: "qrc:/icons/ui/ptz-goto.png"
                                    sourceSize: Qt.size(18, 18)
                                    color: Theme.text
                                }
                            }
                        }
                        Rectangle { // rounds the picture's corners: a ring in the card's colour
                            anchors.fill: picBox
                            anchors.margins: -3
                            radius: 11
                            color: "transparent"
                            border.width: 4
                            border.color: card.color
                        }

                        // Actions, top right on hover.
                        Rectangle {
                            visible: card.editable && cardHover.hovered && !card.confirming
                            anchors.top: picBox.top
                            anchors.right: picBox.right
                            anchors.margins: 6
                            implicitWidth: actRow.implicitWidth + 4
                            implicitHeight: actRow.implicitHeight + 4
                            radius: height / 2
                            color: "#d90d141b"
                            Row {
                                id: actRow
                                anchors.centerIn: parent
                                IconButton {
                                    iconName: "ptz-edit"; small: true; tip: qsTr("Rename")
                                    onActivated: {
                                        panel.renamingId = card.modelData.id;
                                        panel.savingPreset = true;
                                        presetName.text = card.modelData.name || "";
                                        presetName.selectAll();
                                        presetName.forceActiveFocus();
                                    }
                                }
                                IconButton { // the card menu's "Focus Mode"
                                    visible: panel.canFocusArea
                                    iconName: "ptz-focus"; small: true
                                    tip: qsTr("Focus Mode: %1").arg(panel.focusModeName(card.modelData.focusMode || 0))
                                    onActivated: panel.editFocusArea("preset", card.modelData.id, card.label)
                                }
                                IconButton {
                                    iconName: "ptz-delete"; small: true; danger: true; tip: qsTr("Delete")
                                    onActivated: panel.confirmDeleteId = card.modelData.id
                                }
                            }
                        }

                        // Name under the picture.
                        RowLayout {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            height: 34
                            spacing: 6
                            Text {
                                Layout.fillWidth: true
                                text: card.label
                                color: Theme.text
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                        }

                        Rectangle { // confirm delete
                            visible: card.confirming
                            anchors.fill: parent
                            radius: card.radius
                            color: "#ee0d141b"
                            border.color: Theme.danger
                            ColumnLayout {
                                anchors.centerIn: parent
                                width: parent.width - 20
                                spacing: 8
                                Text {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    text: qsTr("Delete “%1”?").arg(card.label)
                                    color: Theme.text
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                }
                                RowLayout {
                                    Layout.alignment: Qt.AlignHCenter
                                    spacing: 6
                                    Pill {
                                        label: qsTr("Delete")
                                        danger: true
                                        implicitHeight: 28
                                        onActivated: {
                                            Devices.ptzPresetDelete(panel.deviceRow, card.modelData.id);
                                            panel.confirmDeleteId = -1;
                                        }
                                    }
                                    Pill {
                                        label: qsTr("Keep")
                                        implicitHeight: 28
                                        onActivated: panel.confirmDeleteId = -1
                                    }
                                }
                            }
                        }
                    }
                }
                Rectangle { // save the current view
                    visible: panel.nextPresetId >= 0 && panel.cam.capPtzPresetEdit !== false
                    Layout.fillWidth: true
                    Layout.preferredHeight: panel.cardHeight + 34
                    radius: 12
                    color: saveHover.hovered || panel.savingPreset && panel.renamingId < 0 ? Theme.surfaceAlt : "transparent"
                    border.color: saveHover.hovered || panel.savingPreset && panel.renamingId < 0 ? Theme.accent : Theme.border
                    Behavior on color { ColorAnimation { duration: 100 } }
                    Column {
                        anchors.centerIn: parent
                        spacing: 8
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 40; height: 40; radius: 20
                            color: saveHover.hovered ? Theme.accent : Theme.accentDim
                            Behavior on color { ColorAnimation { duration: 100 } }
                            IconImage {
                                anchors.centerIn: parent
                                source: "qrc:/icons/ui/ptz-save-view.png"
                                sourceSize: Qt.size(20, 20)
                                color: Theme.text
                            }
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("Save view")
                            color: Theme.text
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("as a new preset")
                            color: Theme.textMuted
                            font.pixelSize: 10
                        }
                    }
                    HoverHandler { id: saveHover; cursorShape: Qt.PointingHandCursor }
                    TapHandler {
                        onTapped: {
                            panel.renamingId = -1;
                            panel.addToPatrol = false;
                            presetName.text = "";
                            panel.savingPreset = true;
                            presetName.forceActiveFocus();
                        }
                    }
                }
            }
            // Name a new view / rename a preset.
            Card {
                id: nameCard
                visible: panel.tab === "presets" && panel.savingPreset
                // A short panel would leave it below the fold: scroll it in.
                function reveal() {
                    if (!visible)
                        return;
                    var top = mapToItem(col, 0, 0).y;
                    var bottom = top + height + 8;
                    if (bottom > scroller.contentY + scroller.height)
                        scroller.contentY = Math.min(bottom - scroller.height,
                                                     Math.max(0, scroller.contentHeight - scroller.height));
                    else if (top < scroller.contentY)
                        scroller.contentY = Math.max(0, top - 8);
                }
                onVisibleChanged: if (visible) revealTimer.restart()
                onHeightChanged: if (visible) revealTimer.restart()
                Timer { id: revealTimer; interval: 0; onTriggered: nameCard.reveal() }
                iconName: panel.renamingId >= 0 ? "ptz-edit" : "ptz-save-view"
                title: panel.renamingId >= 0 ? qsTr("Rename preset") : qsTr("Save view")
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    TextField {
                        id: presetName
                        Layout.fillWidth: true
                        placeholderText: panel.renamingId >= 0 ? qsTr("New name") : qsTr("Name this view")
                        maximumLength: 31
                        color: Theme.text
                        placeholderTextColor: Theme.textMuted
                        font.pixelSize: 12
                        background: Rectangle {
                            implicitHeight: 32
                            radius: 8
                            color: Theme.window
                            border.color: presetName.activeFocus ? Theme.accent : Theme.border
                        }
                        leftPadding: 10
                        onAccepted: savePreset.activated()
                        Keys.onEscapePressed: { panel.savingPreset = false; panel.renamingId = -1; }
                    }
                    Pill {
                        id: savePreset
                        label: qsTr("Save")
                        primary: true
                        implicitHeight: 32
                        onActivated: {
                            if (panel.renamingId >= 0) {
                                var p = panel.presets.find(function (x) { return x.id === panel.renamingId; });
                                var newName = presetName.text.trim();
                                if (newName.length > 0)
                                    Devices.ptzPresetRename(panel.deviceRow, panel.renamingId, newName,
                                                            p && p.imageName ? p.imageName : "");
                            } else {
                                var id = panel.nextPresetId;
                                var name = presetName.text.trim() || qsTr("Preset %1").arg(id);
                                panel.capturePresetFrame(id, name, panel.canPatrol && panel.addToPatrol);
                            }
                            presetName.text = "";
                            panel.savingPreset = false;
                            panel.renamingId = -1;
                        }
                    }
                    IconButton {
                        iconName: "ptz-remove"; tip: qsTr("Cancel")
                        onActivated: { presetName.text = ""; panel.savingPreset = false; panel.renamingId = -1; }
                    }
                }
                SettingLine {
                    visible: panel.renamingId < 0 && panel.canPatrol
                    title: panel.patrolFull ? qsTr("Add to patrol (the patrol is full)") : qsTr("Add to patrol")
                    ToggleSwitch {
                        enabled: !panel.patrolFull
                        checked: panel.addToPatrol && enabled
                        accessibleName: qsTr("Add to patrol")
                        onToggled: (on) => panel.addToPatrol = on
                    }
                }
            }
            EmptyNote {
                visible: panel.tab === "presets" && panel.presets.length === 0
                iconName: "ptz-presets"
                text: qsTr("No presets yet. Frame a view and save it.")
            }

            // Patrol: one card per route, opened to see and edit its stops:
            // stops in order, each with a pause and an approach speed,
            // reordered, removed, or added from the presets. Every change is
            // written at once. Without the native read (HTTP), just
            // start/stop.
            ColumnLayout {
                visible: panel.tab === "patrol"
                Layout.fillWidth: true
                spacing: 8
                Repeater {
                    model: panel.routeNative ? panel.routes
                                             : panel.patrols.map(function (p) {
                                                   return { id: p.id, name: p.name, max: 0,
                                                            stops: p.preset || [] };
                                               })
                    delegate: Rectangle {
                        id: routeCard
                        required property var modelData
                        readonly property int rid: modelData.id
                        readonly property var stops: modelData.stops
                        readonly property bool running: panel.patrolRunning === rid
                        readonly property bool open: panel.canEditRoute && panel.openRoutes[rid] === true
                        readonly property int room: Math.max(0, modelData.max - stops.length)
                        Layout.fillWidth: true
                        implicitHeight: routeCol.implicitHeight + 20
                        radius: 12
                        color: Theme.surface
                        border.color: running ? Theme.accent : Theme.border
                        Behavior on border.color { ColorAnimation { duration: 120 } }
                        ColumnLayout {
                            id: routeCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 10
                            spacing: 8
                            RowLayout { // header: opens the card
                                Layout.fillWidth: true
                                spacing: 10
                                Badge {
                                    iconName: "ptz-patrol"
                                    accent: routeCard.running
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    // Opens the card (not the Start pill beside it).
                                    TapHandler {
                                        enabled: panel.canEditRoute
                                        onTapped: panel.toggleRoute(routeCard.rid)
                                    }
                                    HoverHandler { cursorShape: panel.canEditRoute ? Qt.PointingHandCursor : Qt.ArrowCursor }
                                    Text {
                                        Layout.fillWidth: true
                                        text: panel.routeNative ? panel.routeTitle(routeCard.modelData)
                                              : routeCard.modelData.name ? qsTr("Patrol “%1”").arg(routeCard.modelData.name)
                                                                         : qsTr("Patrol %1").arg(routeCard.rid)
                                        color: Theme.text
                                        font.pixelSize: 13
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        text: routeCard.running ? qsTr("Running")
                                                                : qsTr("%n stop(s)", "", routeCard.stops.length)
                                        color: routeCard.running ? Theme.accent : Theme.textMuted
                                        font.pixelSize: 11
                                    }
                                }
                                Pill {
                                    visible: routeCard.stops.length > 0
                                    iconName: routeCard.running ? "ptz-stop" : "ptz-play"
                                    label: routeCard.running ? qsTr("Stop") : qsTr("Start")
                                    active: routeCard.running
                                    onActivated: {
                                        Devices.ptzPatrol(panel.deviceRow, routeCard.rid, !routeCard.running);
                                        panel.patrolRunning = routeCard.running ? -1 : routeCard.rid;
                                    }
                                }
                                IconButton {
                                    visible: panel.canEditRoute
                                    iconName: "ptz-chevron-down"
                                    iconRotation: routeCard.open ? 180 : 0
                                    tip: routeCard.open ? qsTr("Collapse") : qsTr("Edit route")
                                    onActivated: panel.toggleRoute(routeCard.rid)
                                }
                            }

                            Rectangle {
                                visible: routeCard.open
                                Layout.fillWidth: true
                                implicitHeight: 1
                                color: Theme.divider
                            }

                            // The route's stops.
                            Repeater {
                                model: routeCard.open ? routeCard.stops : []
                                delegate: Rectangle {
                                    id: stopRow
                                    required property var modelData
                                    required property int index
                                    readonly property bool editing: panel.editStop === routeCard.rid + ":" + index
                                    Layout.fillWidth: true
                                    implicitHeight: stopCol.implicitHeight + 14
                                    radius: 10
                                    color: stopHover.hovered || editing ? Theme.surfaceAlt : Theme.window
                                    border.color: editing ? Theme.accent : "transparent"
                                    HoverHandler { id: stopHover }
                                    ColumnLayout {
                                        id: stopCol
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.margins: 7
                                        anchors.leftMargin: 8
                                        spacing: 8
                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            Rectangle { // stop number
                                                implicitWidth: 22
                                                implicitHeight: 22
                                                radius: 11
                                                color: Theme.accentDim
                                                Text {
                                                    anchors.centerIn: parent
                                                    text: stopRow.index + 1
                                                    color: Theme.text
                                                    font.pixelSize: 11
                                                    font.bold: true
                                                }
                                            }
                                            ColumnLayout {
                                                Layout.fillWidth: true
                                                spacing: 0
                                                Text {
                                                    Layout.fillWidth: true
                                                    text: panel.presetLabel(stopRow.modelData.id)
                                                    color: Theme.text
                                                    font.pixelSize: 12
                                                    elide: Text.ElideRight
                                                }
                                                Text {
                                                    text: qsTr("%1 s · %2").arg(stopRow.modelData.dwellTime)
                                                                           .arg(panel.speedLabel(stopRow.modelData.speed))
                                                    color: Theme.textMuted
                                                    font.pixelSize: 10
                                                }
                                            }
                                            IconButton {
                                                iconName: "ptz-up"; small: true; tip: qsTr("Move up")
                                                enabledBtn: stopRow.index > 0
                                                onActivated: panel.moveStop(routeCard.rid, stopRow.index, -1)
                                            }
                                            IconButton {
                                                iconName: "ptz-down"; small: true; tip: qsTr("Move down")
                                                enabledBtn: stopRow.index < routeCard.stops.length - 1
                                                onActivated: panel.moveStop(routeCard.rid, stopRow.index, 1)
                                            }
                                            IconButton {
                                                iconName: "ptz-settings"; small: true; tip: qsTr("Pause and speed")
                                                active: stopRow.editing
                                                onActivated: panel.editStop = stopRow.editing ? "" : routeCard.rid + ":" + stopRow.index
                                            }
                                            IconButton {
                                                iconName: "ptz-remove"; small: true; danger: true; tip: qsTr("Remove")
                                                onActivated: panel.removeStop(routeCard.rid, stopRow.index)
                                            }
                                        }
                                        ColumnLayout {
                                            visible: stopRow.editing
                                            Layout.fillWidth: true
                                            Layout.leftMargin: 30
                                            spacing: 6
                                            Caption { text: qsTr("How long the camera waits here before it moves on.") }
                                            RowLayout {
                                                spacing: 6
                                                AppSpinBox {
                                                    id: dwellBox
                                                    from: 1; to: 300; editable: true
                                                    value: stopRow.modelData.dwellTime
                                                }
                                                Text { text: qsTr("s"); color: Theme.textMuted; font.pixelSize: 11 }
                                            }
                                            Caption { text: qsTr("Speed for approaching this Patrol Point from the previous one.") }
                                            Flow {
                                                id: speedFlow
                                                Layout.fillWidth: true
                                                spacing: 4
                                                property int speed: stopRow.modelData.speed
                                                Repeater {
                                                    model: [16, 32, 48, 64]
                                                    delegate: Pill {
                                                        required property int modelData
                                                        label: panel.speedLabel(modelData)
                                                        implicitHeight: 26
                                                        active: panel.speedLabel(speedFlow.speed) === label
                                                        onActivated: speedFlow.speed = modelData
                                                    }
                                                }
                                            }
                                            RowLayout {
                                                spacing: 6
                                                Pill {
                                                    label: qsTr("Save"); primary: true; implicitHeight: 28
                                                    onActivated: panel.setStop(routeCard.rid, stopRow.index,
                                                                               dwellBox.value, speedFlow.speed)
                                                }
                                                Pill {
                                                    label: qsTr("Cancel"); implicitHeight: 28
                                                    onActivated: panel.editStop = ""
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Presets to add, up to the room left.
                            ColumnLayout {
                                visible: routeCard.open && panel.pickRoute === routeCard.rid
                                Layout.fillWidth: true
                                spacing: 8
                                Caption {
                                    text: qsTr("Pick the presets the camera should visit, in order.")
                                          + " " + qsTr("%n more can be added.", "", routeCard.room - panel.pickSel.length)
                                }
                                Flow {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Repeater {
                                        model: panel.presets
                                        delegate: Pill {
                                            required property var modelData
                                            readonly property bool picked: panel.pickSel.indexOf(modelData.id) >= 0
                                            label: panel.presetLabel(modelData.id)
                                            iconName: picked ? "check" : ""
                                            implicitHeight: 28
                                            active: picked
                                            enabledPill: picked || panel.pickSel.length < routeCard.room
                                            onActivated: {
                                                var sel = panel.pickSel.slice();
                                                if (picked)
                                                    sel.splice(sel.indexOf(modelData.id), 1);
                                                else
                                                    sel.push(modelData.id);
                                                panel.pickSel = sel;
                                            }
                                        }
                                    }
                                }
                                RowLayout {
                                    spacing: 6
                                    Pill {
                                        label: qsTr("Add"); primary: true; implicitHeight: 28
                                        enabledPill: panel.pickSel.length > 0
                                        onActivated: panel.addStops(routeCard.rid)
                                    }
                                    Pill {
                                        label: qsTr("Cancel"); implicitHeight: 28
                                        onActivated: panel.cancelPick(routeCard.rid)
                                    }
                                }
                            }
                            AddRow {
                                visible: routeCard.open && panel.pickRoute !== routeCard.rid && panel.presets.length > 0
                                label: routeCard.room > 0 ? qsTr("Add presets")
                                                          : qsTr("Cannot Add Patrol Point (the route is full)")
                                enabledRow: routeCard.room > 0
                                onActivated: { panel.pickSel = []; panel.pickRoute = routeCard.rid; panel.editStop = ""; }
                            }
                            Caption {
                                visible: routeCard.open && panel.presets.length === 0
                                text: qsTr("To create a Patrol Route, you first need to set up Preset Points (saved camera positions).")
                            }
                            Rectangle {
                                visible: routeCard.open && routeCard.stops.length > 0
                                Layout.fillWidth: true
                                implicitHeight: 1
                                color: Theme.divider
                            }
                            // "Track During Patrol" (this route's flag).
                            SettingLine {
                                visible: routeCard.open && panel.canPatrolSettings && routeCard.stops.length > 0
                                title: qsTr("Track During Patrol")
                                // Set, but tracking itself is off.
                                caption: routeCard.modelData.trackEnable === true && !panel.aiTrackOn
                                         ? qsTr("\"%2\" needs \"%1\", which is off.")
                                           .arg(qsTr("Auto Tracking")).arg(title)
                                         : qsTr("%1 may interrupt a patrol. The patrol goes on once it's done.")
                                           .arg(qsTr("Auto Tracking"))
                                ToggleSwitch {
                                    checked: routeCard.modelData.trackEnable === true
                                    accessibleName: qsTr("Track During Patrol")
                                    onToggled: (on) => {
                                        // On with AI tracking off asks first; Enable
                                        // then turns this on.
                                        if (on && !panel.aiTrackOn)
                                            panel.trackTipRoute = routeCard.rid;
                                        else
                                            panel.setPatrolTrack(routeCard.rid, on);
                                    }
                                }
                            }
                            ColumnLayout {
                                visible: routeCard.open && panel.trackTipRoute === routeCard.rid
                                Layout.fillWidth: true
                                spacing: 6
                                Caption {
                                    text: qsTr("This needs \"%1\" and the settings that belong to it. Turn them on?")
                                          .arg(qsTr("Auto Tracking"))
                                }
                                RowLayout {
                                    spacing: 6
                                    Pill { label: qsTr("Enable"); primary: true; implicitHeight: 28; onActivated: panel.setPatrolTrack(routeCard.rid, true) }
                                    Pill { label: qsTr("Cancel"); implicitHeight: 28; onActivated: panel.trackTipRoute = -1 }
                                }
                            }
                            // "Patrol Schedule" (its route's table).
                            SettingLine {
                                visible: routeCard.open && panel.canPatrolSettings
                                         && routeCard.modelData.hasSchedule === true && routeCard.stops.length > 0
                                title: qsTr("Patrol Schedule")
                                caption: qsTr("Patrol must be on for this schedule to do anything.")
                                Pill {
                                    iconName: "ptz-schedule"
                                    label: qsTr("Edit…"); implicitHeight: 28
                                    onActivated: panel.editPatrolSchedule(routeCard.rid, routeCard.modelData.valueTable)
                                }
                            }
                            RowLayout { // remove the whole route
                                visible: routeCard.open && routeCard.stops.length > 0
                                Layout.fillWidth: true
                                spacing: 6
                                Caption {
                                    visible: panel.confirmDeleteRoute === routeCard.rid
                                    Layout.fillWidth: true
                                    text: qsTr("Delete this patrol route?")
                                }
                                Item { Layout.fillWidth: true; visible: panel.confirmDeleteRoute !== routeCard.rid }
                                Pill {
                                    visible: panel.confirmDeleteRoute !== routeCard.rid
                                    iconName: "ptz-delete"
                                    label: qsTr("Delete route"); danger: true; implicitHeight: 28
                                    onActivated: panel.confirmDeleteRoute = routeCard.rid
                                }
                                Pill {
                                    visible: panel.confirmDeleteRoute === routeCard.rid
                                    label: qsTr("Delete"); danger: true; implicitHeight: 28
                                    onActivated: panel.deleteRoute(routeCard.rid)
                                }
                                Pill {
                                    visible: panel.confirmDeleteRoute === routeCard.rid
                                    label: qsTr("Keep"); implicitHeight: 28
                                    onActivated: panel.confirmDeleteRoute = -1
                                }
                            }
                        }
                    }
                }
                AddRow {
                    visible: panel.canEditRoute && panel.presets.length > 0 && panel.pickRoute < 0
                             && panel.routes.every(function (r) { return r.stops.length > 0; })
                    label: qsTr("New patrol route")
                    onActivated: panel.newRoute()
                }
                Card { // Patrol Settings
                    visible: panel.canPatrolSettings
                    iconName: "ptz-settings"
                    title: qsTr("Patrol Settings")
                    collapsible: true
                    expanded: panel.settingsOpen
                    onToggled: panel.settingsOpen = !panel.settingsOpen
                    SettingLine { // shown when the device offers more than one interval
                        visible: panel.settingsOpen && panel.patrolIntervals.length > 1
                        title: qsTr("Patrol Interval")
                        AppComboBox {
                            model: panel.patrolIntervals.map(function (v) { return panel.minutesLabel(v); })
                            currentIndex: panel.patrolIntervals.indexOf(panel.patrolInterval)
                            onActivated: (i) => {
                                panel.patrolInterval = panel.patrolIntervals[i];
                                Devices.ptzPatrolSettings(panel.deviceRow, -1, { intervalTime: panel.patrolIntervals[i] });
                            }
                        }
                    }
                    RowLayout {
                        visible: panel.settingsOpen
                        Layout.fillWidth: true
                        spacing: 6
                        Text { Layout.fillWidth: true; text: qsTr("About Patrol"); color: Theme.textSoft; font.pixelSize: 12 }
                        IconImage {
                            source: "qrc:/icons/ui/ptz-chevron-down.png"
                            sourceSize: Qt.size(18, 18)
                            color: Theme.textMuted
                            rotation: panel.aboutOpen ? 180 : 0
                            Behavior on rotation { NumberAnimation { duration: 120 } }
                        }
                        TapHandler { onTapped: panel.aboutOpen = !panel.aboutOpen }
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                    }
                    ColumnLayout {
                        visible: panel.settingsOpen && panel.aboutOpen
                        Layout.fillWidth: true
                        spacing: 4
                        Text { text: qsTr("Feature Description"); color: Theme.text; font.pixelSize: 11; font.bold: true }
                        Caption {
                            text: panel.patrolIntervals.length > 1
                                  ? qsTr("The camera goes from preset to preset, by itself or the way you set it up.\n\nIf it sees something, it alerts you and follows. Afterward it turns back and the patrol goes on. Between rounds it rests for %1 minutes.").arg(panel.patrolInterval / 60)
                                  : qsTr("The camera goes from preset to preset and looks around. \n\nIf something happens, it raises an alarm and follows. Once it loses sight of it, the patrol goes on.")
                        }
                        Text { text: qsTr("Usage Warning"); color: Theme.text; font.pixelSize: 11; font.bold: true; Layout.topMargin: 6 }
                        Caption {
                            text: qsTr("Patrol keeps the motor running and wears it out sooner. Turn it off when you don't need it.")
                        }
                    }
                }
                EmptyNote {
                    visible: !panel.routeNative && panel.patrols.length === 0
                    iconName: "ptz-patrol"
                    text: qsTr("No patrol is set up on this camera.")
                }
            }

            // Home position (the camera's "guard" position).
            ColumnLayout {
                visible: panel.tab === "home"
                Layout.fillWidth: true
                spacing: 8
                Card {
                    iconName: "ptz-home"
                    title: qsTr("Home position")
                    subtitle: panel.hasHome ? qsTr("Where the camera rests when it's not following anything.")
                                            : qsTr("No home position is set yet.")
                    Pill {
                        visible: panel.hasHome
                        Layout.fillWidth: true
                        implicitHeight: 34
                        primary: true
                        iconName: "ptz-home"
                        label: qsTr("Return to home")
                        onActivated: panel.goHome()
                    }
                    Pill {
                        visible: !panel.confirmSetHome
                        Layout.fillWidth: true
                        implicitHeight: 34
                        iconName: "snapshot"
                        label: qsTr("Set current view as home")
                        onActivated: panel.confirmSetHome = true
                    }
                    ColumnLayout {
                        visible: panel.confirmSetHome
                        Layout.fillWidth: true
                        spacing: 8
                        Caption { text: qsTr("Replace the home position with what the camera sees now?") }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Pill {
                                Layout.fillWidth: true
                                label: qsTr("Replace home")
                                danger: true
                                onActivated: {
                                    panel.homeSaved = false;
                                    panel.savingHome = true;
                                    Devices.ptzGuard(panel.deviceRow, "setPos");
                                    panel.confirmSetHome = false;
                                }
                            }
                            Pill { Layout.fillWidth: true; label: qsTr("Cancel"); onActivated: panel.confirmSetHome = false }
                        }
                    }
                    RowLayout { // outcome of "Set current view as home"
                        visible: panel.savingHome || panel.homeSaved
                        spacing: 6
                        IconImage {
                            visible: !panel.savingHome
                            source: "qrc:/icons/ui/check.png"
                            sourceSize: Qt.size(16, 16)
                            color: Theme.online
                        }
                        Text {
                            text: panel.savingHome ? qsTr("Saving the home position…")
                                                   : qsTr("Home position set to the current view")
                            color: panel.savingHome ? Theme.textMuted : Theme.online
                            font.pixelSize: 12
                        }
                    }
                }
                Card {
                    iconName: "ptz-settings"
                    title: qsTr("Options")
                    // The home menu's "Focus Mode", its value as the card shows it.
                    SettingLine {
                        visible: panel.canFocusArea && panel.guard !== null && panel.hasHome
                        title: qsTr("Focus Mode")
                        clickable: true
                        onClicked: panel.editFocusArea("guard", -1, qsTr("Home position"))
                        Text {
                            text: panel.focusModeName(panel.guard ? (panel.guard.focusMode || 0) : 0)
                            color: Theme.textMuted
                            font.pixelSize: 12
                        }
                        IconImage {
                            source: "qrc:/icons/ui/ptz-chevron.png"
                            sourceSize: Qt.size(18, 18)
                            color: Theme.textMuted
                        }
                    }
                    SettingLine {
                        title: qsTr("Return home when idle")
                        ToggleSwitch {
                            checked: panel.guard !== null && parseInt(panel.guard.benable) === 1
                            accessibleName: qsTr("Return home when idle")
                            onToggled: (on) => Devices.ptzGuardOptions(panel.deviceRow, on, parseInt(panel.guard.timeout))
                        }
                    }
                    ColumnLayout {
                        visible: panel.guard !== null && parseInt(panel.guard.benable) === 1
                        Layout.fillWidth: true
                        spacing: 6
                        Caption { text: qsTr("After") }
                        Chips {
                            Layout.fillWidth: true
                            options: [10, 20, 30, 60, 120, 300, 600].map(function (s) {
                                return { value: s, label: s < 60 ? s + " s" : (s / 60) + " min" };
                            })
                            value: panel.guard ? parseInt(panel.guard.timeout) : 60
                            onPicked: (v) => Devices.ptzGuardOptions(panel.deviceRow, true, v)
                        }
                    }
                }
            }

            // AI auto-tracking.
            ColumnLayout {
                visible: panel.tab === "tracking"
                Layout.fillWidth: true
                spacing: 8
                Card {
                    iconName: "ptz-tracking"
                    // Auto Framing on the feature-track-only page.
                    title: track.title
                    SettingLine {
                        // The feature-track-only switch has no description.
                        title: track.description
                        ToggleSwitch {
                            enabled: !track.calibChecking && !track.askAutoCalib
                            checked: panel.trackSwitchOn
                            accessibleName: track.title
                            onToggled: (on) => track.setTracking(on)
                        }
                    }
                    ColumnLayout {
                        visible: track.sceneAlert
                        Layout.fillWidth: true
                        spacing: 6
                        Caption {
                            text: track.sceneText
                        }
                        Pill { label: qsTr("Got It"); onActivated: track.sceneAlert = false }
                    }
                    // Shown while tracking is on.
                    SettingLine {
                        visible: panel.ftBoth && panel.trackRowsShown
                        title: qsTr("Auto Framing")
                        ToggleSwitch {
                            checked: panel.ft !== null && panel.ft.enable === true
                            accessibleName: qsTr("Auto Framing")
                            onToggled: (on) => track.writeFeatureTrack({ enable: on })
                        }
                    }
                    ColumnLayout {
                        visible: track.askAutoCalib
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.text
                            font.pixelSize: 12
                            font.bold: true
                            text: qsTr("Run Auto-Calibration?")
                        }
                        Caption { text: qsTr("The camera has to calibrate itself first. You can't steer it for about a minute. \nThe best time is right after mounting it.") }
                        RowLayout {
                            spacing: 6
                            Pill { // Tracking goes on uncalibrated
                                label: qsTr("Later")
                                onActivated: {
                                    track.askAutoCalib = false;
                                    track.writeAiTrack({ enable: true });
                                }
                            }
                            Pill { // Calibrate, tracking stays off
                                label: qsTr("Start")
                                primary: true
                                onActivated: {
                                    track.askAutoCalib = false;
                                    Devices.ptzAutoCalibStart(panel.deviceRow);
                                }
                            }
                        }
                    }
                    Rectangle {
                        visible: track.recalibTip
                        Layout.fillWidth: true
                        implicitHeight: recalRow.implicitHeight + 12
                        radius: 8
                        color: Theme.window
                        border.color: Theme.scopeNvr
                        RowLayout {
                            id: recalRow
                            anchors.fill: parent
                            anchors.margins: 6
                            anchors.leftMargin: 10
                            IconImage { source: "qrc:/icons/ui/warning.png"; sourceSize: Qt.size(16, 16); color: Theme.scopeNvr }
                            Caption { text: qsTr("The Bullet Camera was moved, so tracking may miss. Run auto-calibration once more.") }
                            IconButton { iconName: "ptz-remove"; small: true; tip: qsTr("Dismiss"); onActivated: track.recalibTip = false }
                        }
                    }
                }
                // Tracking Type and Tracking Method, only while tracking is
                // on.
                Card {
                    visible: panel.trackRowsShown && ((track.hasTypes && track.rangeTypes.length > 0) || track.methods.length > 1)
                    title: qsTr("Tracking Type")
                    Flow {
                        visible: track.hasTypes
                        Layout.fillWidth: true
                        spacing: 6
                        Repeater {
                            model: track.rangeTypes
                            delegate: Pill {
                                required property string modelData
                                label: track.typeLabel(modelData)
                                iconName: active ? "check" : ""
                                active: track.chosen.indexOf(modelData) >= 0
                                onActivated: track.toggleType(modelData)
                            }
                        }
                    }
                    Caption {
                        visible: track.canPrioritize && track.order.length > 1
                        Layout.topMargin: 4
                        text: qsTr("Tracking Priority (what's at the top is followed first)")
                    }
                    Repeater {
                        model: track.canPrioritize && track.order.length > 1 ? track.order : []
                        delegate: RowLayout {
                            id: prioRow
                            required property string modelData
                            required property int index
                            Layout.fillWidth: true
                            spacing: 4
                            Text {
                                Layout.fillWidth: true
                                text: (prioRow.index + 1) + ". " + track.priorityLabel(prioRow.modelData)
                                color: Theme.text
                                font.pixelSize: 12
                            }
                            IconButton {
                                iconName: "ptz-up"; small: true; tip: qsTr("Move up")
                                enabledBtn: prioRow.index > 0
                                onActivated: track.movePriority(prioRow.index, -1)
                            }
                            IconButton {
                                iconName: "ptz-down"; small: true; tip: qsTr("Move down")
                                enabledBtn: prioRow.index < track.order.length - 1
                                onActivated: track.movePriority(prioRow.index, 1)
                            }
                        }
                    }
                    Caption {
                        visible: track.methods.length > 1
                        Layout.topMargin: 4
                        text: qsTr("Tracking Method")
                    }
                    Chips {
                        visible: track.methods.length > 1
                        Layout.fillWidth: true
                        options: track.methods.map(function (m) { return { value: m, label: track.methodLabel(m) }; })
                        value: panel.ai ? panel.ai.mode : ""
                        onPicked: (v) => track.writeAiTrack({ mode: v })
                    }
                }

                Card {
                    visible: panel.trackLimitShown
                    title: qsTr("Horizontal Tracking Range")
                    Caption {
                        visible: panel.trackStep < 0
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: panel.trackLimitHere ? qsTr("Follow only between a left and a right limit.")
                            : qsTr("Switch to the %1 to set its tracking range.")
                                  .arg(Devices.lensName(panel.deviceRow, panel.trackLimitLens))
                    }
                    // The two ends' pictures, when both are set.
                    RowLayout {
                        visible: panel.trackLimitHere && panel.trackStep < 0 && panel.trackRange !== null
                                 && panel.trackRange.set === true
                        Layout.fillWidth: true
                        spacing: 8
                        Repeater {
                            model: [{ key: "L", path: panel.trackRange ? panel.trackRange.leftPath : "" },
                                    { key: "R", path: panel.trackRange ? panel.trackRange.rightPath : "" }]
                            delegate: Rectangle {
                                id: endCard
                                required property var modelData
                                Layout.fillWidth: true
                                Layout.preferredHeight: panel.cardHeight
                                radius: 8
                                clip: true
                                color: Theme.paneBackground
                                border.color: Theme.border
                                Image {
                                    id: endPic
                                    anchors.fill: parent
                                    anchors.margins: 1
                                    fillMode: Image.PreserveAspectCrop
                                    cache: false
                                    asynchronous: true
                                    source: endCard.modelData.path ? "file://" + endCard.modelData.path + "?" + panel.trackStamp : ""
                                }
                                Text {
                                    anchors.centerIn: parent
                                    visible: endPic.status !== Image.Ready
                                    text: panel.trackRange && panel.trackRange.imagesOk === false
                                          ? qsTr("No picture") : ""
                                    color: Theme.textMuted
                                    font.pixelSize: 11
                                }
                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.top: parent.top
                                    anchors.margins: 4
                                    width: 20; height: 20; radius: 10
                                    color: "#cc0d141b"
                                    Text { anchors.centerIn: parent; text: endCard.modelData.key; color: Theme.text; font.pixelSize: 11; font.bold: true }
                                }
                            }
                        }
                    }
                    Flow {
                        visible: panel.trackLimitHere && panel.trackStep < 0 && !panel.confirmTrackClear
                        Layout.fillWidth: true
                        spacing: 6
                        Pill {
                            label: qsTr("Settings")
                            primary: true
                            onActivated: { panel.trackError = ""; panel.trackStep = 0; }
                        }
                        Pill {
                            visible: panel.trackRange !== null && panel.trackRange.set === true
                            label: qsTr("Clear")
                            danger: true
                            onActivated: panel.confirmTrackClear = true
                        }
                    }
                    ColumnLayout {
                        visible: panel.confirmTrackClear && panel.trackStep < 0
                        Layout.fillWidth: true
                        spacing: 6
                        Caption {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            text: qsTr("Remove the left and right tracking limits?")
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 6
                            Pill {
                                label: qsTr("Clear")
                                danger: true
                                enabledPill: !panel.trackBusy
                                onActivated: { panel.trackBusy = true; Devices.clearTrackLimit(panel.deviceRow); }
                            }
                            Pill { label: qsTr("Cancel"); onActivated: panel.confirmTrackClear = false }
                        }
                    }
                    // Aim with the pad, then confirm each end ("L", then
                    // "R").
                    ColumnLayout {
                        visible: panel.trackStep >= 0
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            text: panel.trackStep === 0 ? "L" : "R"
                            color: Theme.accent
                            font.pixelSize: 20
                            font.bold: true
                        }
                        Caption {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            text: panel.trackStep === 0
                                  ? qsTr("Turn the camera to the left end of the range.")
                                  : qsTr("Turn the camera to the right end of the range.")
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 6
                            Pill {
                                label: panel.trackStep === 0 ? qsTr("Confirm. Next.") : qsTr("Save")
                                primary: true
                                enabledPill: !panel.trackBusy
                                onActivated: {
                                    if (panel.trackBusy)
                                        return;
                                    panel.trackBusy = true;
                                    panel.trackError = "";
                                    panel.captureTrackFrame(panel.trackStep,
                                                            Devices.trackLimitFramePath(panel.deviceRow, panel.trackStep));
                                }
                            }
                            Pill {
                                // R goes back to L, L leaves.
                                label: panel.trackStep === 0 ? qsTr("Cancel") : qsTr("Back")
                                enabledPill: !panel.trackBusy
                                onActivated: panel.trackStep = panel.trackStep === 1 ? 0 : -1
                            }
                        }
                    }
                    Caption {
                        visible: panel.trackError !== ""
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: Theme.danger
                        text: panel.trackError
                    }
                }

                // Shown when the camera keeps one.
                Card {
                    // Hidden while scene mode is in use.
                    visible: panel.trackRowsShown && track.hasSchedule
                    SettingLine {
                        title: qsTr("Schedule")
                        clickable: true
                        onClicked: panel.editTrackSchedule(panel.trackSched.timeTable)
                        IconButton {
                            iconName: "ptz-settings"; small: true; tip: qsTr("Schedule")
                            onActivated: panel.editTrackSchedule(panel.trackSched.timeTable)
                        }
                    }
                }

                // "Time to Stop Tracking": Object Stops / Object Disappears.
                Card {
                    visible: panel.trackRowsShown && panel.ai !== null && !panel.ftOnly
                             && (panel.ai.stopDelay !== -1 || panel.ai.disappearDelay !== -1)
                    title: qsTr("Time to Stop Tracking")
                    Caption {
                        visible: panel.ai !== null && panel.ai.stopDelay !== -1
                        text: qsTr("Object Stops")
                    }
                    Chips {
                        visible: panel.ai !== null && panel.ai.stopDelay !== -1
                        Layout.fillWidth: true
                        options: track.delays.map(function (s) { return { value: s, label: qsTr("%1 Seconds").arg(s) }; })
                        value: panel.ai ? panel.ai.stopDelay : -1
                        onPicked: (v) => track.writeAiTrack({ stopDelay: v })
                    }
                    Caption {
                        visible: panel.ai !== null && panel.ai.disappearDelay !== -1
                        Layout.topMargin: 4
                        text: qsTr("Object Disappears")
                    }
                    Chips {
                        visible: panel.ai !== null && panel.ai.disappearDelay !== -1
                        Layout.fillWidth: true
                        options: track.delays.map(function (s) { return { value: s, label: qsTr("%1 Seconds").arg(s) }; })
                        value: panel.ai ? panel.ai.disappearDelay : -1
                        onPicked: (v) => track.writeAiTrack({ disappearDelay: v })
                    }
                }
            }

            ColumnLayout {
                visible: panel.tab === "advanced"
                Layout.fillWidth: true
                spacing: 8
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    Pill {
                        visible: panel.canSelfTest
                        label: qsTr("Calibrate")
                        active: panel.confirmSelfTest
                        onActivated: { panel.confirmAutoCalib = false; panel.confirmSelfTest = true; }
                    }
                    Pill {
                        visible: panel.canAutoCalib
                        label: qsTr("Pinpoint Calibration")
                        active: panel.confirmAutoCalib
                        onActivated: { panel.confirmSelfTest = false; panel.confirmAutoCalib = true; }
                    }
                }
                ColumnLayout {
                    visible: panel.confirmSelfTest
                    Layout.fillWidth: true
                    spacing: 6
                    Text {
                        Layout.fillWidth: true
                        color: Theme.text
                        font.pixelSize: 12
                        font.bold: true
                        text: qsTr("Calibrate")
                    }
                    Caption { text: qsTr("The camera turns to measure its angles, then comes back. Until then you can't use %1.").arg(qsTr("PTZ")) }
                    Row {
                        spacing: 6
                        Pill { label: qsTr("Cancel"); onActivated: panel.confirmSelfTest = false }
                        Pill {
                            label: qsTr("Done")
                            primary: true
                            onActivated: {
                                panel.confirmSelfTest = false;
                                Devices.ptzSelfTestStart(panel.deviceRow, panel.lens);
                            }
                        }
                    }
                }
                ColumnLayout {
                    visible: panel.confirmAutoCalib
                    Layout.fillWidth: true
                    spacing: 6
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: Theme.text
                        font.pixelSize: 12
                        font.bold: true
                        text: qsTr("Start Pinpoint Calibration?")
                    }
                    Caption { text: qsTr("Makes the camera turn more exactly to where you click. For about a minute you can't steer it, and it won't track.") }
                    Row {
                        spacing: 6
                        Pill { label: qsTr("Cancel"); onActivated: panel.confirmAutoCalib = false }
                        Pill {
                            label: qsTr("Start")
                            primary: true
                            onActivated: {
                                panel.confirmAutoCalib = false;
                                Devices.ptzAutoCalibStart(panel.deviceRow);
                            }
                        }
                    }
                }

                // Focus Settings (AutoFocus, in that order).
                Text {
                    visible: panel.canFocusSettings && (panel.focusCfg.mode !== undefined
                             || panel.focusCfg.autoFocus !== undefined || panel.focusCfg.algorithm !== undefined)
                    Layout.topMargin: 6
                    text: qsTr("Focus Settings")
                    color: Theme.text
                    font.pixelSize: 13
                    font.bold: true
                }
                ColumnLayout {
                    visible: cam.capFocusDefaultMode === true && panel.focusCfg.mode !== undefined
                    Layout.fillWidth: true
                    spacing: 4
                    Text { text: qsTr("Default Focus Mode"); color: Theme.text; font.pixelSize: 12 }
                    Chips {
                        Layout.fillWidth: true
                        enabled: panel.focusBusy === ""
                        options: [{ value: 0, label: qsTr("Global Focus") }, { value: 1, label: qsTr("Center Focus") }]
                        value: panel.focusCfg.mode
                        onPicked: (v) => { if (v !== panel.focusCfg.mode) panel.setFocus("mode", v); }
                    }
                    Caption {
                        text: panel.focusCfg.mode === 1
                              ? qsTr("Keeps the middle of the picture sharp.")
                              : qsTr("Keeps the whole picture as sharp as possible.")
                    }
                }
                ThemedSwitch {
                    visible: cam.capAutoFocus === true && panel.focusCfg.autoFocus !== undefined
                    enabled: panel.focusBusy === ""
                    text: qsTr("Auto Focus")
                    checked: panel.focusCfg.autoFocus === true
                    onClicked: {
                        var want = checked;
                        checked = Qt.binding(function () { return panel.focusCfg.autoFocus === true; });
                        panel.setFocus("autoFocus", want ? 1 : 0);
                    }
                }
                Caption {
                    visible: cam.capAutoFocus === true && panel.focusCfg.autoFocus !== undefined
                    text: qsTr("Focuses again by itself after a power cut or an empty battery.")
                }
                ThemedSwitch {
                    visible: cam.capFocusAlgorithm === true && panel.focusCfg.algorithm !== undefined
                    enabled: panel.focusBusy === ""
                    text: qsTr("Night Mode Focus enhancement")
                    checked: panel.focusCfg.algorithm === 1
                    onClicked: {
                        var want = checked;
                        checked = Qt.binding(function () { return panel.focusCfg.algorithm === 1; });
                        panel.setFocus("algorithm", want ? 1 : 0);
                    }
                }
                Caption {
                    visible: cam.capFocusAlgorithm === true && panel.focusCfg.algorithm !== undefined
                    text: qsTr("Better focus when it's half dark")
                }
                Text {
                    visible: panel.focusMessage !== ""
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: panel.focusMessage
                    color: Theme.textMuted
                    font.pixelSize: 11
                    Timer {
                        id: focusMessageTimer
                        interval: 4000
                        onTriggered: panel.focusMessage = ""
                    }
                }
            }

            Rectangle { // Stays until closed
                visible: panel.calibSuccessTip
                Layout.fillWidth: true
                implicitHeight: successCol.implicitHeight + 14
                radius: 8
                color: Theme.surfaceAlt
                border.color: Theme.online
                Column {
                    id: successCol
                    x: 7; y: 7
                    width: parent.width - 14
                    spacing: 6
                    Text {
                        width: parent.width - 16
                        text: qsTr("Automatic pinpoint calibration is done.\nReolink's PC program can calibrate it even more exactly.")
                        color: Theme.text
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                    Pill {
                        label: qsTr("Do not show again")
                        onActivated: {
                            ptzStore.autoCalibSuccessTipDisabled = true;
                            panel.calibSuccessTip = false;
                        }
                    }
                }
                Text {
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.margins: 5
                    text: "×"
                    color: Theme.textMuted
                    font.pixelSize: 14
                    TapHandler { onTapped: panel.calibSuccessTip = false }
                }
            }

            Rectangle {
                visible: panel.calibMessage !== ""
                Layout.fillWidth: true
                implicitHeight: calibMessageText.implicitHeight + 14
                radius: 8
                color: Theme.surfaceAlt
                border.color: Theme.border
                Text {
                    id: calibMessageText
                    anchors.fill: parent
                    anchors.margins: 7
                    text: panel.calibMessage
                    color: Theme.text
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                TapHandler { onTapped: panel.calibMessage = "" }
                Timer {
                    id: calibMessageTimer
                    interval: 4000
                    onTriggered: panel.calibMessage = ""
                }
            }

            Rectangle {
                visible: panel.status !== ""
                Layout.fillWidth: true
                implicitHeight: statusText.implicitHeight + 14
                radius: 8
                color: "#22e5484d"
                border.color: Theme.danger
                Text {
                    id: statusText
                    anchors.fill: parent
                    anchors.margins: 7
                    text: panel.status
                    color: Theme.text
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
                TapHandler { onTapped: panel.status = "" }
            }
        }
    }
}
