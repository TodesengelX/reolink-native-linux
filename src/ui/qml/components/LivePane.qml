import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tints the toolbar icons
import QtQuick.Layouts
import QtQuick.Window
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core
import "ZoomPan.js" as ZoomPan

// One cell of the live grid: video + name overlay + connection-state overlay +
// a hover floating toolbar and an optional PTZ joystick. Double-click toggles
// maximize (handled by the page). Digital zoom via wheel + drag.
Rectangle {
    id: root
    color: Theme.paneBackground
    border.color: selected ? Theme.accent : Theme.border
    border.width: inSavedLayout ? 0 : 1
    clip: true

    property int paneIndex: -1     // grid slot
    property int deviceRow: -1     // row in the Devices model (-1 = empty slot)
    property string label: ""
    property bool selected: false
    property bool forceMain: false // maximizing DEFAULTS a pane to the main stream
    // Manual per-camera view rotation (degrees; sidebar right-click sets it).
    property int viewRotation: 0
    property bool pageActive: true // false when the Live View page isn't on screen
    // In the current layout (the grid preset or the maximized camera). Unlike
    // `visible`, this stays true while the whole page is behind another tab.
    property bool inLayout: true
    // Live View is behind a tab that doesn't need the NVR's stream sessions
    // (Events, Settings): stay connected, decoding keyframes only, so coming
    // back is instant. Playback is not such a tab, and neither is the tray.
    property bool keepInBackground: false
    // The window this pane is in can be seen (not minimized, not on another
    // virtual desktop). Out of sight, the streams stay connected but nothing
    // is drawn (StreamPlayer.hidden).
    property bool windowExposed: true
    // In a saved layout's window: no neighbours to trade places with, no page to pick
    // whose sound is heard.
    property bool inSavedLayout: false
    // The saved layout's camera ("hostId:channel"). Its row changes as other devices
    // come and go, and is gone for a moment each time it reconnects; the
    // stream carries on through that instead of starting over.
    property string cameraKey: ""
    function followRow() {
        if (deviceRow < 0) {
            rowGone.restart();
            return;
        }
        rowGone.stop();
        if (isBaichuanKey(streamKey))
            streamKey = streamKey.replace(/:\d+/, ":" + deviceRow);
        stream2Key = stream2Key.replace(/:\d+/, ":" + deviceRow);
        updateSource();
    }
    Timer { id: rowGone; interval: 3000; onTriggered: root.updateSource() } // really removed
    // Native HD tries in a row that ended without a picture (the device
    // refuses when another app has its session).
    property int nativeMisses: 0
    // Name of the saved layout showing this camera now ("" = none). The grid's copy
    // then rests instead of taking a second stream; enlarging it plays it.
    property string shownInLayout: ""
    readonly property bool resting: shownInLayout !== "" && (inSavedLayout || !forceMain)
    onRestingChanged: updateSource()
    // This pane has shown this camera before: while it reconnects, its last
    // picture stays up, dimmed, instead of a blank "Connecting…".
    property bool hadPicture: false
    readonly property bool showingStale: hadPicture && player.state === StreamPlayer.Connecting

    // Capabilities (from the Devices model; false for empty slots). Named cap*
    // to avoid colliding with the identically-named model roles in the delegate.
    property bool capPtz: false
    property bool capZoom: false
    property bool capAudio: false
    property bool capSiren: false
    property bool capLight: false
    property string lightType: "unknown"
    property bool capTalk: false
    // Battery camera (e.g. a battery doorbell bridged by an NVR): streaming
    // it keeps it awake, and a grid tile left open drained one in about two
    // hours (issue #39). It sleeps until clicked, and goes back to sleep
    // after batteryWakeMs.
    property bool capBattery: false
    property bool batteryAwake: false
    property int batteryWakeMs: 3 * 60 * 1000
    readonly property bool batterySleeping: capBattery && !batteryAwake && hasSource
    // A Wi-Fi repeater or IoT light: nothing to stream (Devices noVideo).
    property bool capNoVideo: false
    // Privacy Mode: the camera is online and in privacy mode (the model's
    // privacyOn), so no stream: the cell shows "Privacy Mode" and a Disable
    // button instead. A pane showing a camera that has the mode
    // (<remoteAbility> bit 0) listens for its cmd-623 pushes; turning off
    // starts the stream again.
    property bool inPrivacy: false
    readonly property bool showsPrivacy: inPrivacy && hasSource && !capNoVideo
    property bool capPrivacy: false
    // Any camera shown listens (whatever the ability says).
    readonly property bool wantPrivacyWatch: hasSource && inLayout && pageActive
    property int privacyWatchRow: -1
    function setPrivacyWatch(on) {
        if (privacyWatchRow >= 0) {
            Devices.watchPrivacyMode(privacyWatchRow, false);
            privacyWatchRow = -1;
        }
        if (on && deviceRow >= 0) {
            privacyWatchRow = deviceRow;
            Devices.watchPrivacyMode(deviceRow, true);
        }
    }
    onWantPrivacyWatchChanged: setPrivacyWatch(wantPrivacyWatch)
    onShowsPrivacyChanged: updateSource()
    // An admin goes to the device's settings, anyone else gets the permission
    // toast.
    signal settingsRequested(int row)
    signal toastRequested(string message)
    function wakeBattery() {
        batteryAwake = true;
        updateSource();
    }
    // A standalone camera (not a channel behind an NVR or hub), from the
    // device type; a dual-lens camera lists two channels but is still one.
    property bool standalone: false
    // Online-time limit for standalone battery cameras. NVR and hub cameras
    // keep the click-to-wake sleep above (#39).
    // - After 20 min of live streaming, read wire 469: no ability, a failed
    //   read or closeLimit 0 shows a 10 s countdown; otherwise streaming
    //   continues untimed until the stream status next changes.
    // - "Continue viewing" restarts the 20 min.
    // - Running out ends the device's live views; without the ability it also
    //   ends playback/downloads and drops the connection
    //   (Devices.onlineTimeout). With the ability playback also stops on
    //   channels whose live view is open; here Live and Playback are separate
    //   tabs that don't stream at the same time.
    readonly property bool batteryTimed: capBattery && standalone
    property int onlineTipLeft: 0         // seconds; > 0 while the tip shows
    Timer {
        id: batterySleepTimer
        interval: root.batteryWakeMs
        running: root.capBattery && !root.batteryTimed && root.batteryAwake
        onTriggered: { root.batteryAwake = false; root.updateSource(); }
    }
    property bool onlineLimitAbility: false
    // Another pane of the same device (a dual-lens camera's other lens) is
    // showing the tip: the device is timed once, so this one waits.
    property bool onlineTipElsewhere: false
    // The 20 min are the device's (Devices.onlineStream): this pane reports
    // its stream status changes and asks for the limit when picked.
    readonly property string onlineKey: "live-" + Math.random().toString(36).slice(2)
    property int onlineRow: -1   // the row this pane last reported streaming for
    property bool onlineAsked: false
    function reportOnline() {
        var on = root.batteryTimed && root.batteryAwake && root.deviceRow >= 0
                 && player.state === StreamPlayer.Streaming;
        if (root.onlineRow >= 0 && root.onlineRow !== root.deviceRow)
            Devices.onlineStream(root.onlineRow, root.onlineKey, false);
        if (root.deviceRow >= 0 && (on || root.onlineRow === root.deviceRow))
            Devices.onlineStream(root.deviceRow, root.onlineKey, on);
        root.onlineRow = on ? root.deviceRow : -1;
    }
    onBatteryTimedChanged: reportOnline()
    Connections {
        target: Devices
        function onOnlineTimingDue(hostId, key) {
            if (key !== root.onlineKey || root.onlineTipLeft > 0 || root.onlineTipElsewhere)
                return;
            root.onlineAsked = true;
            Devices.fetchFeature(root.deviceRow, "previewReplayLimit");
        }
    }
    Connections {
        target: Devices
        enabled: root.batteryTimed && root.batteryAwake
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== root.deviceRow || name !== "previewReplayLimit" || root.onlineTipLeft > 0
                    || !root.onlineAsked)
                return;
            root.onlineAsked = false;
            // The ability is the login-time cmd-199 one, not whether this
            // read worked.
            root.onlineLimitAbility = Devices.cameraInfo(root.deviceRow).previewReplayLimit === true;
            if (!supported || value.isLimit === undefined || value.isLimit) {
                if (root.onlineTipElsewhere)
                    return;
                root.onlineTipLeft = 10;
                onlineTipTick.restart();
                Devices.onlineTip(root.deviceRow, true);
            } else {
                Devices.onlineTimingDisarm(root.deviceRow);
            }
        }
    }
    // One tip per device: follow the other panes of the same host.
    Connections {
        target: Devices
        enabled: root.batteryTimed
        function onOnlineTipChanged(hostId, row, showing) {
            if (row === root.deviceRow)
                return;
            var cam = Devices.cameraInfo(root.deviceRow);
            if (!cam || cam.hostId !== hostId)
                return;
            if (!showing) {                    // Continue, or the tip's pane left
                root.onlineTipElsewhere = false;
                onlineTipTick.stop();
                root.onlineTipLeft = 0;
            } else if (root.onlineTipLeft === 0 || row < root.deviceRow) {
                onlineTipTick.stop();          // the lower row keeps the tip
                root.onlineTipLeft = 0;
                root.onlineTipElsewhere = true;
            }
        }
    }
    // Any other pane of the same device timing out ends this live view too.
    Connections {
        target: Devices
        function onOnlineTimedOut(hostId, closeAll) {
            var cam = Devices.cameraInfo(root.deviceRow);
            if (!cam || cam.hostId !== hostId || !root.batteryAwake)
                return;
            root.batteryAwake = false;
            root.updateSource();
        }
    }
    // Every stream status change goes to the device's timing (it re-arms
    // it after a "don't show" answer).
    Connections {
        target: player
        function onStateChanged() { root.reportOnline(); }
    }
    Timer {
        id: onlineTipTick
        interval: 1000
        repeat: true
        onTriggered: {
            root.onlineTipLeft -= 1;
            if (root.onlineTipLeft > 0)
                return;
            stop();
            Devices.onlineTimeout(root.deviceRow, !root.onlineLimitAbility);
        }
    }
    function continueOnline() {
        onlineTipTick.stop();
        onlineTipLeft = 0;
        Devices.onlineTimingRestart(deviceRow);
        Devices.onlineTip(deviceRow, false);
    }
    function resetOnlineTiming() {
        var hadTip = onlineTipLeft > 0;
        onlineTipTick.stop();
        onlineTipLeft = 0;
        onlineTipElsewhere = false;
        onlineAsked = false;
        var tipRow = onlineRow >= 0 ? onlineRow : deviceRow; // before a row change lands
        if (hadTip && tipRow >= 0)
            Devices.onlineTip(tipRow, false); // let the device's other panes go on
    }
    onBatteryAwakeChanged: { if (!batteryAwake) resetOnlineTiming(); reportOnline(); }
    // Two-way talk (Devices.setTalk): 0 idle, 1 opening, 2 talking; the row
    // it was started for, and why the last one ended, if it failed.
    property int talkState: 0
    property int talkRow: -1
    property string talkError: ""
    readonly property bool talkActive: talkState > 0
    property bool talkMuted: false
    // The voice others hear while talking (VoiceChanger::Voice, 0 = our own);
    // every talk starts as Original.
    property int talkVoice: 0
    // mixAudioStream talk: the camera's sound arrives over talk, so the live
    // stream's audio stays off and talk plays it.
    property bool talkMix: false
    readonly property bool talkListening: talkMix && audioOn && pageActive
    onTalkListeningChanged: if (talkRow >= 0) Devices.setTalkListening(talkRow, talkListening)
    function stopTalk() {
        if (talkRow >= 0 && talkState > 0)
            Devices.setTalk(talkRow, false);
        talkState = 0;
        talkRow = -1;
        talkMuted = false;
        talkMix = false;
        talkVoice = 0;
    }
    // This pane's camera is the one being listened to (the page keeps it to
    // one at a time). It stays on the native stream, which carries AAC sound.
    property bool audioOn: false
    // This camera's native sound is in a format we can't play (ADPCM): while
    // it is listened to, HD plays over RTSP instead.
    property bool nativeSoundless: false
    property bool lightOn: false // actual WhiteLed state from the device model

    // User stream-quality preference: false = Fluent (sub), true = Clear (main).
    // This alone decides which stream plays — so the SD/HD toolbar toggle works in
    // every layout, including a maximized pane. Maximizing/restoring just seeds a
    // sensible default (main when big, sub in the grid) via onForceMainChanged; the
    // user can still override it with the toggle afterwards.
    //
    // qualityFor(big) lets the owner supply the user's REMEMBERED choice for this
    // camera in the grid (big=false) or maximized (big=true); it returns
    // undefined when nothing is saved, and the size default applies. A toolbar
    // flip is reported via qualityChosen so the owner can persist it — the
    // automatic seeding below deliberately isn't, or every maximize would
    // overwrite the saved choice with the default.
    property var qualityFor: null
    signal qualityChosen(bool big, bool main)
    // Which remembered choice applies: the maximized one (big) or the grid
    // one. The owner also counts its single-camera layout as big; there a
    // camera with no "big" choice keeps its grid choice.
    property bool qualityBig: forceMain
    // False in grids of 4+ cameras: those play the sub stream whatever was
    // saved.
    property bool mainAllowed: true
    // Few-pane HD (owner: the 1- and 2-camera layouts, when that setting is
    // on): with nothing saved, the pane takes the main stream as well, as long
    // as it is big enough (fewPaneSizeGate: the 2-camera layout).
    property bool fewPaneMain: false
    property bool fewPaneSizeGate: false
    property bool deviceOnline: true
    // A function, not a binding: change handlers below run before a
    // binding on the same properties would have caught up.
    function sizeGated() { return fewPaneMain && fewPaneSizeGate; }

    // Big enough for the main stream to show more than the sub stream would:
    // the picture 1.5x the sub stream's width. Decided from the laid-out width
    // on entering the layout (sizePending until then, holding the stream);
    // resizing within the layout re-checks once the size settles, with 1.2x
    // as the way back down so a window drag doesn't flip streams.
    property bool fewPaneLarge: false
    property bool sizePending: false
    function checkFewPaneSize(fresh) {
        var w = sideBySide ? width / 2 : width;
        if (w <= 1 || height <= 1)
            return false; // not laid out yet
        var sub = hasSource ? Devices.declaredSize(deviceRow, false) : Qt.size(0, 0);
        var subWidth = sub.width > 0 ? sub.width : 640;
        var ratio = Math.min(w, height * 16 / 9) / subWidth;
        fewPaneLarge = !fresh && fewPaneLarge ? ratio >= 1.2 : ratio >= 1.5;
        return true;
    }
    // With nothing playing yet (start-up, a camera just placed) wait until
    // the size has stopped changing (the window may still be getting its
    // saved or maximized size), so the first stream opened is the right one.
    // With a stream running, decide right after the layout.
    property bool sizeSettling: false
    function decideSizeFresh() {
        sizeSettle.stop();
        fewPaneLarge = false;
        sizePending = sizeGated() && deviceRow >= 0;
        sizeSettling = sizePending && streamKey === "";
        if (sizeSettling)
            sizeSettle.restart();
        else if (sizePending)
            Qt.callLater(finishFreshSize); // after the layout has the new cell size
        seedQuality();
    }
    function finishFreshSize() {
        if (!sizePending || sizeSettle.running)
            return;
        sizeSettling = false;
        if (sizeGated() && deviceRow >= 0 && !checkFewPaneSize(true))
            return; // the next size change calls again
        sizePending = false;
        seedQuality();
        updateSource();
    }
    function sizeChanged() {
        if (sizeSettling)
            sizeSettle.restart();
        else if (sizePending)
            Qt.callLater(finishFreshSize);
        else if (sizeGated())
            sizeSettle.restart();
    }
    Timer {
        id: sizeSettle
        interval: 600
        onTriggered: {
            if (root.sizePending) {
                root.finishFreshSize();
                return;
            }
            root.checkFewPaneSize(false);
            root.seedQuality();
            root.updateSource();
        }
    }
    onWidthChanged: sizeChanged()
    onHeightChanged: sizeChanged()
    readonly property bool fewPaneWantsMain: fewPaneMain && (!fewPaneSizeGate || fewPaneLarge)

    // Few-pane HD that the device couldn't serve (an NVR out of main-stream
    // sessions) drops to the sub stream: fewPaneMainFailed, until Retry, the
    // device coming back online, or another layout or camera. Once it has
    // shown a picture in this layout (fewPaneMainDelivered) a later drop
    // only reconnects.
    property bool fewPaneMainFailed: false
    property bool fewPaneMainDelivered: false
    // qualityMain came from the few-pane default (not saved, not maximized).
    property bool autoMain: false
    function resetFewPane() {
        fewPaneMainFailed = false;
        fewPaneMainDelivered = false;
    }
    function seedQuality() {
        var saved = qualityFor ? qualityFor(qualityBig) : undefined;
        if (saved === undefined && qualityFor && qualityBig && !forceMain)
            saved = qualityFor(false); // single layout: the grid choice made before
        var wants = fewPaneMain && (!fewPaneSizeGate || fewPaneLarge);
        autoMain = saved === undefined && !forceMain && wants && !fewPaneMainFailed;
        var main = saved !== undefined ? saved : (forceMain || autoMain);
        qualityMain = main && (mainAllowed || forceMain);
    }
    property bool qualityMain: false
    readonly property bool effectiveMain: qualityMain
    onForceMainChanged: { if (!forceMain) decideSizeFresh(); else seedQuality(); }
    onQualityBigChanged: { resetFewPane(); seedQuality(); }
    onMainAllowedChanged: seedQuality()
    onFewPaneWantsMainChanged: seedQuality()
    onFewPaneMainChanged: { resetFewPane(); decideSizeFresh(); }
    onFewPaneSizeGateChanged: { resetFewPane(); decideSizeFresh(); }
    onDeviceOnlineChanged: {
        if (deviceOnline && fewPaneMainFailed) {
            fewPaneMainFailed = false;
            seedQuality();
        }
    }
    // ---- Refused logins -------------------------------------------------
    // A stream the device refused for its login is not retried: each attempt
    // counts towards the device's lockout. Devices remembers it per host
    // (streamAuthState), so no other pane, tab or quality change logs in
    // again either. Retry asks Devices to validate the login once; when a
    // login is accepted (loginAccepted) the stream opens once more.
    property int hostAuth: 0 // Devices.streamAuthState for this camera's host
    readonly property int authKind: player.authKind !== 0 ? player.authKind
                                  : player2.authKind !== 0 ? player2.authKind : hostAuth
    function refreshHostAuth() {
        hostAuth = deviceRow >= 0 ? Devices.streamAuthState(deviceRow) : 0;
    }
    function rearmAfterLogin() {
        bcReconnect.stop();
        streamKey = "";
        releaseSecond();
        updateSource(); // clears lastError when it actually opens
    }
    Connections {
        target: Devices
        function onLoginAccepted(hostId) {
            if (root.deviceRow < 0 || Devices.cameraInfo(root.deviceRow).hostId !== hostId)
                return;
            var wasBlocked = root.authKind !== 0; // its own refusal or the host's
            root.refreshHostAuth();
            if (wasBlocked)
                root.rearmAfterLogin();
        }
    }
    // Only a refusal of the login itself holds the whole host (1-4); an
    // RTSP/HTTP 403 (5) stops just this stream.
    Connections {
        target: player
        function onAuthRejectedChanged() {
            if (player.authRejected && root.deviceRow >= 0)
                Devices.reportStreamAuthRejected(root.deviceRow, player.authKind);
        }
    }
    Connections {
        target: player2
        function onAuthRejectedChanged() {
            if (player2.authRejected && root.deviceRow >= 0)
                Devices.reportStreamAuthRejected(root.deviceRow, player2.authKind);
        }
    }
    // An error that means "this device can't serve another main stream now"
    // (busy, refused, ended after connecting), rather than an unreachable
    // camera or a rejected login, which the sub stream wouldn't fix.
    function mainBusyError(e) {
        e = (e || "").toLowerCase();
        return !loginError(e) && e.indexOf("timed out") < 0 && e.indexOf("unreachable") < 0
               && e.indexOf("route") < 0 && e.indexOf("resolve") < 0;
    }
    function loginError(e) {
        e = (e || "").toLowerCase();
        return e.indexOf("401") >= 0 || e.indexOf("unauthori") >= 0 || e.indexOf("403") >= 0;
    }
    function fallBackFromMain() {
        Logs.uiDebug(["live:", label, "main stream not served, using the sub stream"].join(" "));
        fewPaneMainFailed = true;
        seedQuality();
    }
    readonly property bool hasSource: deviceRow >= 0
    // What the page's slots, maximize and drag-and-drop call this pane: its
    // device row, or 1000 + row for a dual-lens camera's split-out second lens.
    readonly property int slotId: fixedLens === 1 && deviceRow >= 0 ? 1000 + deviceRow : deviceRow

    // ---- Dual-lens cameras ------------------------------------------------
    // lensCount 2 (cameraInfo viewLensCount): a dual-lens camera, either on
    // its own with a channel per lens (TrackMix), or such as the X16 behind an
    // NVR, whose second lens comes on the same channel as streams 2/4
    // (DeviceManager::startBaichuan). Both lenses show at once. Here a pane
    // shows them as picture in picture or side by side, or the owner splits
    // the second lens into a pane of its own ("split"; that pane has
    // fixedLens 1). Bound by the owner (LiveViewPage keeps it current from
    // cameraInfo); a split-out lens pane is dual-lens by definition.
    property int lensCount: 1
    property int fixedLens: -1      // a split-out pane: the one lens it shows
    readonly property bool dualLens: lensCount > 1 || fixedLens >= 0
    property string dualMode: "pip" // "pip" | "side" | "split" (owner persists it)
    signal dualModeChosen(int row, string mode)
    property bool pipSwap: false    // PiP: the second lens is the big picture
    readonly property bool showsBoth: lensCount > 1 && fixedLens < 0 && dualMode !== "split"
    // `player` always streams primaryLens and `player2` the other one; a swap
    // only trades their video sinks, so it is instant (reopening both
    // streams took seconds and showed the old lens meanwhile). The stream
    // shown big follows the pane's HD/SD choice, the inset stays on SD.
    readonly property int primaryLens: fixedLens >= 0 ? fixedLens : 0
    readonly property int otherLens: 1 - primaryLens
    readonly property bool bigIsSecond: showsBoth && pipSwap && dualMode === "pip"
    readonly property int bigLens: bigIsSecond ? otherLens : primaryLens
    // Side by side shows both lenses full size, so PTZ steers the one picked
    // by a click on its half; before any pick the second lens, the X16's PTZ
    // lens.
    readonly property bool sideBySide: showsBoth && dualMode === "side"
    property int sidePtzLens: 1
    readonly property int ptzLens: !perLensPtz ? 0 : sideBySide ? sidePtzLens : bigLens
    // Each lens has PTZ and focus of its own. Not on a dual-lens camera on its
    // own (TrackMix): it moves as one, and a click aims in the first lens's
    // picture only.
    readonly property bool perLensPtz: dualLens && lensCount > 0 // (re-read with it)
                                       && (Devices.cameraInfo(deviceRow).lensCount || 1) > 1
    readonly property bool canAim3D: perLensPtz || bigLens === 0
    onCanAim3DChanged: if (!canAim3D) threeD = false
    // Both lenses move or zoom, so the PTZ panel offers a choice.
    readonly property bool ptzChoice: showsBoth && perLensPtz && lensHasPtz(0) && lensHasPtz(1)
    function lensHasPtz(lens) {
        const l = (Devices.cameraInfo(deviceRow).lensPtz || [])[lens];
        return !!l && (l.pt === true || l.zoom === true);
    }
    // Makes `lens` the one PTZ steers (-1: as it is).
    function steerLens(lens) {
        if (lens < 0 || !showsBoth)
            return;
        if (sideBySide)
            sidePtzLens = lens;
        else
            pipSwap = lens !== primaryLens;
    }
    // The lens whose half of a side-by-side pane holds (x, y) of `from`.
    function lensAt(from, x, y) {
        const p = from.mapToItem(lens2Box, x, y);
        return p.x >= 0 && p.y >= 0 && p.x <= lens2Box.width && p.y <= lens2Box.height
               ? otherLens : primaryLens;
    }
    readonly property bool primaryMain: effectiveMain && !bigIsSecond
    // An automatic HD choice keeps the other lens on sub (one main stream).
    readonly property bool otherMain: (dualMode === "side" || bigIsSecond) && effectiveMain && !autoMain
    readonly property var bigPlayer: bigIsSecond ? player2 : player
    readonly property var smallPlayer: bigIsSecond ? player : player2
    // The names when the lens type isn't read. Reads lensCount so bindings
    // refresh when validation brings the lens types.
    function lensName(lens) { return lensCount > 0 ? Devices.lensName(deviceRow, lens) : ""; }
    onPrimaryLensChanged: updateSource()
    onShowsBothChanged: updateSource()
    onSideBySideChanged: { zoom2.reset(); if (sizeGated()) decideSizeFresh(); }
    onOtherMainChanged: updateSource()
    onPrimaryMainChanged: { bcFallback = false; updateSource(); }
    // PTZ on a dual-lens camera steers the lens whose view is big here.
    function syncPtzLens() {
        if (dualLens && hasSource)
            Devices.setPtzLens(deviceRow, ptzLens);
    }
    onPtzLensChanged: if (ptzOpen || threeD) syncPtzLens()
    // What this pane is currently streaming: an RTSP URL, or "bc:<row>" for
    // native Baichuan HD live. HD (main) live goes over Baichuan because the
    // NVR's RTSP output for 8K duo main streams is itself corrupt (verified
    // against raw captures). The grid's sub streams stay RTSP (clean, and
    // kept in the background) unless it is switched off (subViaBc).
    property string streamKey: ""
    property bool bcFallback: false // Baichuan slot busy → RTSP main for this round
    // SD (sub) live normally goes over RTSP. Cameras with RTSP switched off (it
    // is a per-device setting, off on some models/firmware) refuse port 554, and
    // the SD pane stayed dead while HD — over Baichuan — worked. After an RTSP
    // error the sub stream is taken over Baichuan instead, for this camera,
    // until the pane is pointed at another one.
    property bool subViaBc: false
    property bool rtspDelivered: false // this camera's RTSP has streamed in this pane
    // The device answered that its RTSP port is closed: nothing falls back to
    // RTSP any more, for this camera in this pane.
    property bool rtspRefused: false
    function isBaichuanKey(k) { return k.startsWith("bc:") || k.startsWith("bcsub:"); }
    // RTSP failing on a standalone camera that is otherwise reachable means RTSP
    // is switched off. An offline camera fails RTSP too, but Baichuan can't
    // reach it either, so leave it on RTSP's backoff. An NVR channel's RTSP also
    // fails for reasons of its own (that camera, too many streams), so there
    // only a closed port counts.
    function rtspOffWhileOnline() {
        var c = Devices.cameraInfo(deviceRow);
        return !!c && c.kind !== "stream" && c.online === true
               && (c.kind !== "nvr" || player.connectionRefused);
    }

    // These carry the DEVICE ROW, not the pane index: the page tracks which
    // camera is maximized/selected, so both survive a rearrange.
    signal toggleMaximize(int index)
    signal clicked(int index)
    signal popOut(int deviceRow, string label)
    // A camera was dropped onto this pane — from the sidebar or another pane.
    signal cameraDropped(int pane, int row)
    // Speaker button pressed: the page decides who is audible.
    signal audioToggled(int row)

    // True while a drag hovers this pane, so it can show where it would land.
    property bool dropTarget: false

    // A pane hidden by a layout change holds its stream this long before
    // dropping it, so coming straight back costs nothing.
    property int keepAliveMs: 5000

    // Drop the stream for good. Separate from updateSource() so the deferred
    // path and the immediate one can't disagree about what "stopped" means.
    function releaseStream() {
        keepAlive.stop();
        releaseSecond();
        if (streamKey === "")
            return;
        streamKey = "";
        player.stop();
    }

    Timer {
        id: keepAlive
        interval: root.keepAliveMs
        onTriggered: root.releaseStream()
    }

    function updateSource() {
        updatePrimary();
        updateSecond();
    }

    // The other lens of a dual-lens camera (PiP inset / side by side). Always
    // native: the second lens has no RTSP path. Held only while on screen.
    property string stream2Key: ""
    function releaseSecond() {
        if (stream2Key === "")
            return;
        stream2Key = "";
        player2.stop();
    }
    function updateSecond() {
        if (cameraKey !== "" && deviceRow < 0 && rowGone.running)
            return;
        var want = showsBoth && deviceRow >= 0 && inLayout && pageActive && !batterySleeping && !capNoVideo
                   && !showsPrivacy && !resting;
        var key = want ? "bc:" + deviceRow + ":" + (otherMain ? "main" : "sub") + ":lens" + otherLens : "";
        refreshHostAuth();
        if (hostAuth !== 0)
            key = ""; // the host refused this login: open nothing new, and stop a lens-2
                      // session still running on the old login (as the main streams stop)
        if (key !== stream2Key && !Devices.nativeReady(deviceRow))
            key = ""; // as in updatePrimary
        if (key === stream2Key)
            return;
        releaseSecond();
        if (key === "")
            return;
        stream2Key = key;
        player2.loop = false;
        Devices.startBaichuanLive(deviceRow, player2, otherMain, otherLens);
    }

    // Detailed log: why the pane streams or not. updateSource() runs on every
    // status change, so a line is written only when something in it differs.
    property string _loggedSource: ""
    function logSource(action, key) {
        if (deviceRow < 0)
            return;
        // Never the key itself when it is a URL: it carries the login.
        var shown = key === "" ? "none" : isBaichuanKey(key) ? key : key.split(":")[0] + " url";
        var line = ["live:", label, action, "- stream", shown, "main", primaryMain,
                    "online", deviceOnline, "nativeReady", Devices.nativeReady(deviceRow),
                    "inLayout", inLayout, "pageActive", pageActive,
                    "sizePending", sizePending, "sleeping", batterySleeping, "noVideo", capNoVideo,
                    "privacy", showsPrivacy, "resting", resting, "auth", hostAuth, "bcFallback", bcFallback,
                    "player", player.state].join(" ");
        if (line === _loggedSource)
            return;
        _loggedSource = line;
        Logs.uiDebug(line);
    }

    function updatePrimary() {
        if (cameraKey !== "" && deviceRow < 0 && rowGone.running)
            return;
        // Hidden by a layout change — maximizing another pane, or switching to a
        // preset this slot falls outside of. Hold the stream briefly rather than
        // tearing it down: restoring, or flipping 6 -> 4 -> 6, then reuses the
        // running session instead of reconnecting every pane (each reconnect
        // waits for the next keyframe, so it costs seconds per camera).
        //
        // Leaving Live View for Playback or the tray is deliberately NOT
        // covered: Playback needs the NVR's session slots, and hidden panes
        // holding them starve it. Events and Settings keep them (keepInBackground).
        if (deviceRow >= 0 && (pageActive || keepInBackground) && !inLayout) {
            if (streamKey !== "")
                keepAlive.restart();
            return;
        }
        keepAlive.stop();   // visible again (or shutting down): cancel the drop

        // Only stream when the pane is laid out AND its page is actually on screen
        // — otherwise hidden Live View panes keep streaming and exhaust the NVR's
        // limited session slots (starving Playback and other cameras).
        var want = deviceRow >= 0 && inLayout && (pageActive || keepInBackground) && !batterySleeping && !capNoVideo
                   && !showsPrivacy && !resting;
        // Entering the 2-camera layout: wait for the laid-out size, then open
        // (or keep) the right stream once, instead of reopening it after.
        if (want && sizePending) {
            logSource("waiting for the pane size", streamKey);
            return;
        }
        var key = "";
        if (want) {
            if (primaryLens === 1) // the second lens is native-only
                key = "bc:" + deviceRow + ":" + (primaryMain ? "main" : "sub") + ":lens1";
            else if (Devices.transportAt(deviceRow) === "baichuan" && !bcFallback)
                key = "bc:" + deviceRow + ":" + (primaryMain ? "main" : "sub");
            else if (primaryMain && !bcFallback && !(audioOn && nativeSoundless && !rtspRefused)
                     && Devices.cameraInfo(deviceRow).kind !== "stream") // a plain URL is its own stream
                key = "bc:" + deviceRow;
            else if (!primaryMain && subViaBc)
                key = "bcsub:" + deviceRow;
            else
                key = Devices.liveUrl(deviceRow, primaryMain);
        }
        // In the background keep only RTSP: a native (Baichuan) stream holds the
        // NVR's one media session, which Settings' own native reads need.
        if (!pageActive && isBaichuanKey(key))
            key = "";
        // The host refused this login (this pane or another): open nothing
        // new. A stream already running stays.
        refreshHostAuth();
        if (hostAuth !== 0 && key !== streamKey)
            key = "";
        // The password isn't loaded yet (start-up): a native start would do
        // nothing, and with its key kept here the pane would never try again.
        // The model change that brings the login runs this once more.
        if (isBaichuanKey(key) && key !== streamKey && !Devices.nativeReady(deviceRow))
            key = "";
        if (key === streamKey) {
            logSource(key === "" ? "nothing to open" : "keeps its stream", key);
            return;
        }
        logSource(key === "" ? "stops" : "opens", key);
        streamKey = key;
        if (key !== "")
            lastError = ""; // a fresh start; a stop keeps the reason on screen
        if (key === "") {
            player.stop();
        } else if (key.substring(0, 3) === "bc:") {
            player.loop = false;
            Devices.startBaichuanLive(root.deviceRow, player, primaryMain, primaryLens);
        } else if (key.substring(0, 6) === "bcsub:") {
            player.loop = false;
            Devices.startBaichuanLive(root.deviceRow, player, false);
        } else {
            // Set loop before start() so the worker sees the right value from
            // frame one (the declarative `loop:` binding can lag the handler).
            player.loop = !key.startsWith("rtsp://") && !key.startsWith("rtmp://")
                       && !key.startsWith("tcp://") && !key.startsWith("udp://");
            // Declared size for the stream we're opening, so a transmitted-rotated
            // main stream (e.g. Duo 3) is presented upright.
            player.expectedSize = Devices.declaredSize(root.deviceRow, root.primaryMain);
            player.source = key;
            player.start();
        }
    }
    // A pane pointed at a different camera must let the old one go now — its
    // session is wanted elsewhere (a swap hands it straight to another pane).
    onDeviceRowChanged: {
        resetOnlineTiming();
        reportOnline();
        if (wantTaskWatch)
            setTaskWatch(true);
        if (talkRow >= 0 && talkRow !== deviceRow)
            stopTalk();
        talkError = "";
        if (wantPinWatch) setPinWatch(true); // the pinpoint marker follows the camera
        capPrivacy = deviceRow >= 0 && Devices.cameraInfo(deviceRow).capPrivacyMode === true;
        if (wantPrivacyWatch) setPrivacyWatch(true);
        if (cameraKey !== "") {
            followRow();
            return;
        }
        bcFallback = false; subViaBc = false; rtspDelivered = false; rtspRefused = false; threeD = false;
        batteryAwake = false; hadPicture = false; pipSwap = false; nativeSoundless = false;
        resetFewPane(); decideSizeFresh(); releaseStream(); updateSource();
    }
    onInLayoutChanged: updateSource()
    // Leaving or returning to Live View flips pageActive and keepInBackground
    // from the same tab change, in no fixed order: re-check once both have
    // settled, or a pane would stop its stream in between and reconnect.
    onKeepInBackgroundChanged: Qt.callLater(root.updateSource)
    onPageActiveChanged: {
        if (!pageActive)
            batteryAwake = false; // leaving Live View lets it sleep again
        Qt.callLater(root.updateSource);
    }
    onCapBatteryChanged: updateSource()
    onCapNoVideoChanged: updateSource()
    onEffectiveMainChanged: { bcFallback = false; updateSource(); }
    onAudioOnChanged: updateSource()
    Component.onCompleted: {
        capPrivacy = deviceRow >= 0 && Devices.cameraInfo(deviceRow).capPrivacyMode === true;
        decideSizeFresh(); updateSource(); // in the 2-camera layout, waits for the size
    }
    // The camera's abilities come with its login: re-read them when its row
    // is rebuilt (privacyModeChanged follows every validation).
    Connections {
        target: Devices
        enabled: root.deviceRow >= 0
        function onPrivacyModeChanged(row) {
            if (row === root.deviceRow)
                root.capPrivacy = Devices.cameraInfo(row).capPrivacyMode === true;
        }
    }

    // The NVR grants only ~1 Baichuan session. If HD live can't get the slot,
    // fall back to RTSP main once (artifact-prone on 8K duos, but beats a dead
    // pane); the next SD/HD flip or camera change retries Baichuan.
    Connections {
        target: player
        function onStateChanged() {
            if (player.state === StreamPlayer.Error)
                root.lastError = player.errorString;
            else if (player.state === StreamPlayer.Streaming)
                root.lastError = "";
            if (player.state === StreamPlayer.Streaming && root.primaryMain && root.autoMain)
                root.fewPaneMainDelivered = true;
            // Few-pane HD the device won't serve goes to the sub stream. A
            // standalone camera first gets the RTSP-main fallback below; an
            // NVR channel goes straight to sub (an NVR out of native main
            // sessions won't do better over RTSP).
            if (player.state === StreamPlayer.Error && root.autoMain && root.primaryMain
                && !root.fewPaneMainDelivered && root.mainBusyError(player.errorString)) {
                var rtspNext = root.streamKey.substring(0, 3) === "bc:" && !root.bcFallback
                               && Devices.transportAt(root.deviceRow) !== "baichuan" && !root.rtspRefused
                               && Devices.cameraInfo(root.deviceRow).kind !== "nvr";
                if (!rtspNext) {
                    root.fallBackFromMain();
                    return;
                }
            }
            // A rejected login is not a reason to try another transport: the
            // same password would be refused there too (and count towards
            // the device's lockout).
            if (player.state === StreamPlayer.Error && player.connectionRefused
                && root.streamKey.startsWith("rtsp://") && root.rtspOffWhileOnline())
                root.rtspRefused = true;
            if (player.state === StreamPlayer.Error && Devices.transportAt(root.deviceRow) !== "baichuan"
                && !root.bcFallback && !root.rtspRefused && !player.authRejected
                && root.streamKey.substring(0, 3) === "bc:") {
                root.bcFallback = true;
                root.updateSource();
            } else if (player.state === StreamPlayer.Error && !root.subViaBc && !player.authRejected
                       && !root.primaryMain && root.streamKey.startsWith("rtsp://")
                       && !root.rtspDelivered && root.rtspOffWhileOnline()) {
                // Only when RTSP never worked for this camera (switched off),
                // not on a glitch: live RTSP reports Error on every stall and
                // reconnect, and the switch is sticky.
                root.subViaBc = true;
                root.updateSource();
            } else if (player.state === StreamPlayer.Error && root.rtspRefused && root.primaryMain
                       && root.streamKey.startsWith("rtsp://")) {
                root.bcFallback = false; // no RTSP to fall back to: native again
                root.updateSource();
            }
            if (player.state === StreamPlayer.Streaming && root.streamKey.startsWith("rtsp://"))
                root.rtspDelivered = true;
            // A Baichuan session is one-shot: when the device drops it, the
            // player just stops. Reconnect after a beat unless we stopped it
            // ourselves (releaseStream/updateSource clear or change streamKey
            // before stopping, and a restart leaves Stopped right away).
            if (player.state === StreamPlayer.Streaming)
                root.nativeMisses = 0;
            if (player.state === StreamPlayer.Stopped && root.isBaichuanKey(root.streamKey)) {
                root.nativeMisses++;
                bcReconnect.restart();
            }
            else
                bcReconnect.stop();
        }
    }

    Timer {
        id: bcReconnect
        interval: 3000
        onTriggered: {
            if (player.state !== StreamPlayer.Stopped || !root.isBaichuanKey(root.streamKey)
                || player.authRejected)
                return;
            if (root.autoMain && root.primaryMain && !root.fewPaneMainDelivered
                && (root.lastError === "" || root.mainBusyError(root.lastError))) {
                root.fallBackFromMain(); // the native main session ended before a picture
                return;
            }
            root.streamKey = ""; // force updateSource() to open a fresh session
            if (root.inSavedLayout && root.nativeMisses >= 2 && !root.rtspRefused
                && Devices.transportAt(root.deviceRow) !== "baichuan")
                root.bcFallback = true; // nobody is there to press SD/HD
            root.updateSource();
        }
    }

    Connections {
        target: Devices
        function onTalkStateChanged(row, state, error) {
            if (row !== root.talkRow)
                return;
            root.talkState = state;
            root.talkMix = state === 2 && Devices.talkMixAudio(row);
            if (root.talkMix)
                Devices.setTalkListening(row, root.talkListening);
            if (state === 0) {
                root.talkRow = -1;
                root.talkError = error;
                root.talkMuted = false;
                root.talkVoice = 0;
            }
        }
    }

    // Recompute when the backing device finishes priming / changes.
    Connections {
        target: Devices
        function onDataChanged(topLeft, bottomRight) {
            if (root.deviceRow >= topLeft.row && root.deviceRow <= bottomRight.row) {
                root.refreshHostAuth(); // a refused validation shows as "Login rejected"
                root.updateSource();
            }
        }
    }

    StreamPlayer {
        id: player
        previewKey: {
            if (root.deviceRow < 0 || root.fixedLens === 1)
                return "";
            root.streamKey; // the row's camera may be another one by then
            var c = Devices.cameraInfo(root.deviceRow);
            return c.hostId !== undefined ? c.hostId + ":" + c.channel : "";
        }
        videoSink: root.bigIsSecond ? video2.videoSink : video.videoSink
        audioEnabled: root.audioOn && root.pageActive && !root.talkMix // silent behind another tab; talk plays it
        viewRotation: root.viewRotation // so Record video saves it upright
        background: !root.pageActive
        hidden: !root.windowExposed
        onStateChanged: if (state === StreamPlayer.Streaming) root.hadPicture = true
        onSideAudioUnplayable: {
            if (root.isBaichuanKey(root.streamKey)) {
                root.nativeSoundless = true;
                root.updateSource();
            }
        }
    }

    StreamPlayer {
        id: player2
        videoSink: root.bigIsSecond ? video.videoSink : video2.videoSink
        background: !root.pageActive
        hidden: !root.windowExposed
        // A native session is one-shot: when the device drops it, reconnect.
        onStateChanged: if (state === StreamPlayer.Stopped && root.stream2Key !== "") bc2Reconnect.restart()
    }
    Timer {
        id: bc2Reconnect
        interval: 2000
        onTriggered: {
            // The stop of a session we replaced can land after its successor
            // started: only a player that is still stopped is reconnected.
            if (player2.state !== StreamPlayer.Stopped || root.stream2Key === "" || player2.authRejected)
                return;
            root.releaseSecond();
            root.updateSecond();
        }
    }

    Component.onDestruction: {
        if (onlineTipLeft > 0 && deviceRow >= 0) Devices.onlineTip(deviceRow, false);
        if (onlineRow >= 0) Devices.onlineStream(onlineRow, onlineKey, false);
        stopTalk(); setPinWatch(false); setTaskWatch(false); setPrivacyWatch(false); player.stop(); player2.stop(); }

    // ---- Drag and drop -----------------------------------------------------
    // Dropping a camera here re-points this cell at it. Nothing needs to stop
    // the outgoing stream by hand: changing deviceRow (or dropping out of the
    // visible preset) runs updateSource(), and both StreamPlayer.setSource and
    // setPacketSource stop the running session first — which for an HD pane also
    // fires the Baichuan client's stop callback and frees the NVR's single slot.
    DropArea {
        anchors.fill: parent
        keys: ["reolink/camera"]
        onEntered: (drag) => {
            // Dragging a pane onto itself is a no-op; don't advertise a drop.
            root.dropTarget = !(drag.source && drag.source.sourcePane === root.paneIndex);
        }
        onExited: root.dropTarget = false
        onDropped: (drop) => {
            root.dropTarget = false;
            if (drop.source && drop.source.deviceRow >= 0)
                root.cameraDropped(root.paneIndex, drop.source.deviceRow);
        }
    }

    Rectangle {
        anchors.fill: parent
        visible: root.dropTarget
        color: Theme.accent
        opacity: 0.18
        border.color: Theme.accent
        border.width: 2
        z: 50
    }

    // The thing that actually gets dragged when this pane is picked up. It lives
    // in the window overlay so it isn't clipped by the pane it came from.
    Item {
        id: paneDrag
        parent: Window.contentItem
        width: 190
        height: 108
        visible: Drag.active
        z: 100
        Drag.active: false
        Drag.keys: ["reolink/camera"]
        Drag.hotSpot: Qt.point(width / 2, height / 2)
        property int deviceRow: root.slotId
        property int sourcePane: root.paneIndex

        Rectangle {
            anchors.fill: parent
            radius: Theme.radius
            color: Theme.surface
            border.color: Theme.accent
            border.width: 2
            opacity: 0.95
            Text {
                anchors.centerIn: parent
                width: parent.width - 16
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: root.label
                color: Theme.text
                font.pixelSize: 12
            }
        }
    }

    // ---- Video with digital zoom ------------------------------------------
    property real zoom: 1.0
    property real panX: 0
    property real panY: 0
    // Side by side: the second lens's picture zooms on its own.
    LensZoom { id: zoom2; view: video2 }
    readonly property bool zoomed: zoom > 1.01 || zoom2.zoom > 1.01
    function resetZoom() { zoom = 1; panX = 0; panY = 0; zoom2.reset(); }

    Item {
        id: videoArea
        anchors.fill: parent
        anchors.margins: 1
        clip: true

        // Side by side: the two lenses' pictures (a panorama and a 16:9 PTZ
        // view on the X16) are stacked or set in a row, whichever shows them
        // bigger in this pane. Until a lens's frames arrive it counts as 16:9.
        // sourceRect is the frame as sent: a stream transmitted rotated (the
        // X16's wide lens sends its HD as 2160×7680, like the Duo) is shown
        // upright, so turn the aspect when the declared size (expectedSize)
        // lies the other way, and again for a user rotation of 90/270.
        function aspectOf(v, p) {
            var r = v.sourceRect;
            if (!(r.width > 0 && r.height > 0))
                return 16 / 9;
            var a = r.width / r.height;
            var es = p.expectedSize;
            if (es.width > 0 && es.height > 0 && (es.width > es.height) !== (r.width > r.height))
                a = 1 / a;
            if (v.orientation % 180 !== 0)
                a = 1 / a;
            return a;
        }
        readonly property bool side: root.showsBoth && root.dualMode === "side"
        readonly property real a1: aspectOf(video, root.bigPlayer)
        readonly property real a2: aspectOf(video2, root.smallPlayer)
        readonly property real sV: Math.min(1, height / (width / a1 + width / a2))
        readonly property real sH: Math.min(1, width / (height * a1 + height * a2))
        readonly property bool stacked:
            Math.pow(width * sV, 2) * (1 / a1 + 1 / a2) >= Math.pow(height * sH, 2) * (a1 + a2)
        readonly property rect rect1: !side ? Qt.rect(0, 0, width, height)
            : stacked ? Qt.rect(0, (height - width * sV * (1 / a1 + 1 / a2)) / 2, width, width * sV / a1)
                      : Qt.rect((width - height * sH * (a1 + a2)) / 2, 0, height * sH * a1, height)
        readonly property rect rect2: stacked ? Qt.rect(0, rect1.y + rect1.height, width, width * sV / a2)
                                              : Qt.rect(rect1.x + rect1.width, 0, height * sH * a2, height)

        Item { // clipped, so the zoomed picture stays off the other lens's
            id: lens1Box
            x: videoArea.rect1.x
            y: videoArea.rect1.y
            width: videoArea.rect1.width
            height: videoArea.rect1.height
            clip: true

            VideoOutput {
                SoftwarePicture { anchors.fill: parent }
                id: video
                anchors.fill: parent
                fillMode: VideoOutput.PreserveAspectFit
                // While a lens swap or HD/SD flip reconnects, the last frame stays.
                visible: root.bigPlayer.state === StreamPlayer.Streaming || root.showingStale
                         || (root.bigIsSecond && root.bigPlayer.state === StreamPlayer.Connecting)
                opacity: root.showingStale && !root.bigIsSecond ? 0.45 : 1
                Behavior on opacity { NumberAnimation { duration: 200 } }
                orientation: root.viewRotation
                // The pan is in pixels: when the pane resizes (a maximized pane
                // going back into the grid, a window resize) scale it with the
                // picture so the same spot stays in view, then keep it inside
                // the new edges. Left alone, a pan made full-size pushed the
                // picture right out of the smaller grid cell (issue #69).
                property real panBaseW: 0
                property real panBaseH: 0
                function rescalePan() {
                    var w = contentRect.width, h = contentRect.height;
                    if (root.zoom > 1.0 && w > 0 && h > 0) {
                        if (panBaseW > 0 && panBaseH > 0) {
                            root.panX *= w / panBaseW;
                            root.panY *= h / panBaseH;
                        }
                        videoMouse.clampPan();
                    }
                    panBaseW = w;
                    panBaseH = h;
                }
                onContentRectChanged: rescalePan()
                transform: [
                    Scale {
                        origin.x: video.width / 2
                        origin.y: video.height / 2
                        xScale: root.zoom
                        yScale: root.zoom
                    },
                    Translate { x: root.panX; y: root.panY }
                ]
            }
        }

        MouseArea {
            id: videoMouse
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            drag.target: undefined
            property real lastX: 0
            property real lastY: 0

            // The zoomed footage always covers the area it had unzoomed (no panning
            // it off into empty space; zooming out reels it back in).
            function clampPan() {
                root.panX = ZoomPan.clampPan(root.panX, video.contentRect.width, root.zoom);
                root.panY = ZoomPan.clampPan(root.panY, video.contentRect.height, root.zoom);
            }
            // Zoom by `factor` around (x, y): the spot there stays where it is.
            function zoomAt(factor, x, y) {
                if (onSecond(x, y)) {
                    zoom2.zoomAt(factor, videoMouse, x, y);
                    return;
                }
                var c = mapFromItem(video.parent, video.x + video.width / 2, video.y + video.height / 2);
                var s = ZoomPan.zoomBy(root.zoom, root.panX, root.panY, factor, x - c.x, y - c.y,
                                       video.contentRect.width, video.contentRect.height);
                root.zoom = s.zoom;
                root.panX = s.panX;
                root.panY = s.panY;
            }
            // Whether (x, y) is on the second lens's half of a side-by-side pane.
            function onSecond(x, y) {
                return root.sideBySide && root.lensAt(videoMouse, x, y) === root.otherLens;
            }
            property bool pressedSecond: false // where the current press started
            // Drag state. A pane is picked up only when it isn't zoomed in —
            // while zoomed, dragging pans the image, which is the older and more
            // frequent gesture.
            property real pressX: 0
            property real pressY: 0
            property bool dragging: false
            readonly property bool canDrag: root.hasSource && (pressedSecond ? zoom2.zoom : root.zoom) <= 1.0
                                            && !root.inSavedLayout

            cursorShape: root.pinpoint ? Qt.CrossCursor : Qt.ArrowCursor
            onClicked: (m) => {
                if (dragging)      // the release that ended a drag isn't a click
                    return;
                if (root.pinpoint) {
                    root.queuePinpoint(video, root.bigLens, videoMouse, m.x, m.y);
                    return;
                }
                if (root.sideBySide)
                    root.sidePtzLens = root.lensAt(videoMouse, m.x, m.y);
                if (root.ptzOpen && !root.threeD) { // tap-to-focus, see queueFocus
                    const second = root.sideBySide && root.lensAt(videoMouse, m.x, m.y) === root.otherLens;
                    root.queueFocus(second ? video2 : video, second ? root.otherLens : root.bigLens,
                                    videoMouse, m.x, m.y);
                }
                root.clicked(root.slotId);
            }
            onDoubleClicked: {
                // Pinpoint: a double-click is no gesture, and it must not
                // maximize or restore the pane either.
                if (root.pinpoint) {
                    root.cancelPinpoint();
                    return;
                }
                root.cancelFocus();
                if (root.hasSource) root.toggleMaximize(root.slotId)
            }
            onPressed: (m) => {
                focusRing.dismiss();
                lastX = m.x; lastY = m.y;
                pressX = m.x; pressY = m.y;
                pressedSecond = onSecond(m.x, m.y);
                dragging = false;
            }
            onPositionChanged: (m) => {
                if (root.pinpoint) // no panning or pane dragging while aiming
                    return;
                if (pressedSecond && zoom2.zoom > 1.0 && (m.buttons & Qt.LeftButton)) {
                    zoom2.panBy(m.x - lastX, m.y - lastY);
                    lastX = m.x; lastY = m.y;
                    return;
                }
                if (!pressedSecond && root.zoom > 1.0 && (m.buttons & Qt.LeftButton)) {
                    root.panX += (m.x - lastX);
                    root.panY += (m.y - lastY);
                    lastX = m.x; lastY = m.y;
                    clampPan();
                    return;
                }
                if (!(m.buttons & Qt.LeftButton) || !canDrag)
                    return;
                if (!dragging
                    && Math.hypot(m.x - pressX, m.y - pressY) > Theme.dragThreshold) {
                    dragging = true;
                    paneDrag.Drag.active = true;
                }
                if (dragging) {
                    var p = mapToItem(paneDrag.parent, m.x, m.y);
                    paneDrag.x = p.x - paneDrag.width / 2;
                    paneDrag.y = p.y - paneDrag.height / 2;
                }
            }
            onReleased: {
                if (!dragging)
                    return;
                paneDrag.Drag.drop();
                paneDrag.Drag.active = false;
            }
            onCanceled: {
                if (!dragging)
                    return;
                paneDrag.Drag.active = false;
                dragging = false;
            }
            onWheel: (w) => {
                if (root.pinpoint) return; // the view stays unzoomed (fractions)
                if (!root.capZoom && !root.hasSource) return;
                zoomAt(ZoomPan.wheelFactor(w.angleDelta.y), w.x, w.y);
            }
            // Touchpad (or touchscreen) pinch: zoom around the fingers.
            PinchHandler {
                target: null
                rotationAxis.enabled: false
                xAxis.enabled: false
                yAxis.enabled: false
                enabled: !root.pinpoint && (root.capZoom || root.hasSource) && !root.threeD
                onScaleChanged: (delta) => parent.zoomAt(delta, centroid.position.x, centroid.position.y)
            }
        }
    }

    // ---- The other lens: PiP inset, or the second half of side by side --------
    Rectangle {
        id: lens2Box
        visible: root.showsBoth && root.hasSource && !root.showAuth
        readonly property bool pip: root.dualMode !== "side"
        // PiP: a corner inset sized to the pane (a 16:9 inset of 30 % fits in
        // the letterbox under a panorama); side by side: rect2.
        readonly property real insetW: Math.max(96, Math.min(480, videoArea.width * 0.3))
        // When the docked PTZ panel covers the inset's corner, the inset
        // moves to its left rather than sit under it.
        x: !pip ? videoArea.x + videoArea.rect2.x
           : ptzLoader.item && ptzLoader.x + ptzLoader.width > videoArea.x + videoArea.width - width - 8
                             && ptzLoader.y + ptzLoader.height > videoArea.y + videoArea.height - height - 8
             ? Math.max(8, ptzLoader.x - width - 8)
           : videoArea.x + videoArea.width - width - 8
        y: pip ? videoArea.y + videoArea.height - height - 8 : videoArea.y + videoArea.rect2.y
        width: pip ? insetW : videoArea.rect2.width
        height: pip ? insetW / videoArea.a2 : videoArea.rect2.height
        clip: true // its zoomed picture stays off the first lens's
        color: pip ? "#000000" : "transparent"
        border.color: pip ? (insetHover.hovered ? Theme.accent : Theme.border) : "transparent"
        border.width: pip ? 1 : 0
        // Declared after the video and before the name badge, toolbar and PTZ
        // panel: above the one, under the others (a raised z hid the toolbar
        // under a side-by-side picture).

        VideoOutput {
            SoftwarePicture { anchors.fill: parent }
            id: video2
            anchors.fill: parent
            anchors.margins: parent.border.width
            fillMode: VideoOutput.PreserveAspectFit
            visible: root.smallPlayer.state === StreamPlayer.Streaming
                     || root.smallPlayer.state === StreamPlayer.Connecting && root.hadPicture
            transform: [
                Scale {
                    origin.x: video2.width / 2
                    origin.y: video2.height / 2
                    xScale: zoom2.zoom
                    yScale: zoom2.zoom
                },
                Translate { x: zoom2.panX; y: zoom2.panY }
            ]
        }
        Text {
            anchors.centerIn: parent
            visible: !video2.visible
            text: root.smallPlayer.state === StreamPlayer.Error ? qsTr("No video") : qsTr("Connecting…")
            color: Theme.textMuted
            font.pixelSize: 11
        }
        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.margins: 4
            radius: 3
            color: "#80000000"
            width: lens2Txt.implicitWidth + 10
            height: lens2Txt.implicitHeight + 4
            Text {
                id: lens2Txt
                anchors.centerIn: parent
                text: root.lensName(root.bigIsSecond ? root.primaryLens : root.otherLens)
                      + (zoom2.zoom > 1.01 ? "  " + zoom2.zoom.toFixed(1) + "×" : "")
                color: "white"
                font.pixelSize: 11
            }
        }
        HoverHandler {
            id: insetHover
            cursorShape: root.pinpoint ? Qt.CrossCursor
                         : lens2Box.pip ? Qt.PointingHandCursor : Qt.ArrowCursor
        }
        // PiP: click the inset to swap which lens is the big picture. In
        // pinpoint mode a click on this lens aims instead (both PiP and side
        // by side), and the views stay where they are.
        TapHandler {
            enabled: lens2Box.pip || root.pinpoint
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: (pt) => {
                if (!root.pinpoint) {
                    root.pipSwap = !root.pipSwap;
                } else if (tapCount > 1) {
                    root.cancelPinpoint();
                } else {
                    root.queuePinpoint(video2, root.bigIsSecond ? root.primaryLens : root.otherLens,
                                       lens2Box, pt.position.x, pt.position.y);
                }
            }
        }
    }

    // Side by side with PTZ in use: the lens the controls steer is outlined
    // tight around its picture (an outline of the whole half lined up with
    // the pane's selection border, the same accent).
    readonly property bool showPtzHalf: sideBySide && perLensPtz && hasSource && (ptzOpen || threeD)
    readonly property bool ptzOnFirst: sidePtzLens === primaryLens
    // A view's picture in pane coordinates (letterbox bars excluded).
    readonly property rect pic1: Qt.rect(videoArea.x + lens1Box.x + video.contentRect.x,
                                         videoArea.y + lens1Box.y + video.contentRect.y,
                                         video.contentRect.width, video.contentRect.height)
    readonly property rect pic2: Qt.rect(lens2Box.x + video2.x + video2.contentRect.x,
                                         lens2Box.y + video2.y + video2.contentRect.y,
                                         video2.contentRect.width, video2.contentRect.height)
    Rectangle {
        visible: root.showPtzHalf
        readonly property rect r: root.ptzOnFirst ? root.pic1 : root.pic2
        x: r.x - 1; y: r.y - 1; width: r.width + 2; height: r.height + 2
        color: "transparent"
        border.color: Theme.accent
        border.width: 5
    }
    // On each picture: whether PTZ steers it, or a button to steer it. In the
    // top-left corner, below the lens name when that is over the picture.
    Repeater {
        model: root.showPtzHalf && root.ptzChoice ? [root.primaryLens, root.otherLens] : []
        delegate: Rectangle {
            id: ptzTag
            required property int modelData
            readonly property bool steered: root.sidePtzLens === modelData
            readonly property rect r: modelData === root.primaryLens ? root.pic1 : root.pic2
            readonly property real cellTop: modelData === root.primaryLens ? videoArea.y + lens1Box.y : lens2Box.y
            x: r.x + 10
            y: Math.max(r.y + 10, cellTop + 32)
            width: Math.min(tagRow.implicitWidth + 20, r.width - 20)
            height: 28
            radius: 14
            visible: r.width > 60
            clip: true
            color: steered ? Theme.accent : tagArea.containsMouse ? Theme.accentDim : "#c0101820"
            border.color: Theme.accent
            border.width: steered ? 0 : 1
            Accessible.role: Accessible.Button
            Accessible.name: tagText.text
            Row {
                id: tagRow
                x: 10
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
                IconImage {
                    anchors.verticalCenter: parent.verticalCenter
                    source: "qrc:/icons/ui/ptz.png"
                    sourceSize: Qt.size(16, 16)
                    color: tagText.color
                }
                Text {
                    id: tagText
                    anchors.verticalCenter: parent.verticalCenter
                    text: ptzTag.steered ? qsTr("PTZ controls this picture") : qsTr("Use PTZ here")
                    color: ptzTag.steered ? "#06121c" : "white"
                    font.pixelSize: 12
                    font.bold: ptzTag.steered
                }
            }
            MouseArea {
                id: tagArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: ptzTag.steered ? Qt.ArrowCursor : Qt.PointingHandCursor
                onClicked: { root.forceActiveFocus(); root.steerLens(ptzTag.modelData); }
            }
        }
    }

    // ---- Name + zoom badge -------------------------------------------------
    Rectangle {
        visible: root.hasSource && (player.state === StreamPlayer.Streaming || root.batterySleeping
                                    || root.showingStale || root.showsPrivacy)
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 6
        radius: 3
        color: "#80000000"
        width: nameRow.implicitWidth + 12
        height: nameRow.implicitHeight + 6
        Row {
            id: nameRow
            anchors.centerIn: parent
            spacing: 6
            Text {
                // Which lens is the big picture, once a camera has two.
                text: root.dualLens && (root.fixedLens >= 0 || root.showsBoth || root.dualMode === "split")
                      ? root.label + " · " + root.lensName(root.bigLens) : root.label
                color: "white"; font.pixelSize: 11
            }
            Text {
                visible: root.zoom > 1.01
                text: root.zoom.toFixed(1) + "×"
                color: Theme.accent
                font.pixelSize: 11
            }
        }
    }

    // ---- No video (Wi-Fi repeater, IoT light) ------------------------------
    Text {
        anchors.centerIn: parent
        width: Math.min(implicitWidth, root.width - 20)
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        visible: root.capNoVideo && root.hasSource
        z: 5
        color: Theme.textMuted
        font.pixelSize: 11
        text: qsTr("This device has no video. Open its settings to manage it.")
    }

    // ---- Privacy Mode -----------------------------------------------------
    // The frame and background cleared, the privacy picture, the state text
    // and the exception button. Our lock.
    Rectangle {
        anchors.fill: parent
        visible: root.showsPrivacy
        z: 4
        color: Theme.paneBackground
        // Swallow clicks on the cleared picture (no play/pause beneath).
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.NoButton }
    }
    // A binocular camera is one cell with both lenses: the overlay covers
    // the pair (PiP / side by side); a split-out second lens is just the
    // cleared cell.
    Column {
        anchors.centerIn: parent
        spacing: 6
        visible: root.showsPrivacy && root.fixedLens !== 1
        z: 5
        IconImage {
            anchors.horizontalCenter: parent.horizontalCenter
            source: "qrc:/icons/ui/lock.png"
            sourceSize: Qt.size(24, 24)
            color: Theme.textMuted
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            color: Theme.textMuted
            font.pixelSize: 11
            text: qsTr("Privacy Mode")
        }
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: disableTxt.implicitWidth + 24; height: 28; radius: Theme.radius
            color: disableHover.hovered ? Theme.surfaceAlt : Theme.surface
            border.color: Theme.border
            Text { id: disableTxt; anchors.centerIn: parent
                   text: qsTr("Disable")
                   color: Theme.text; font.pixelSize: 12 }
            HoverHandler { id: disableHover; cursorShape: Qt.PointingHandCursor }
            TapHandler {
                onTapped: {
                    if (Devices.cameraInfo(root.deviceRow).isAdmin === true)
                        root.settingsRequested(root.deviceRow);
                    else
                        root.toastRequested(qsTr("Only the device's owner can turn this off."));
                }
            }
        }
    }

    // ---- Battery camera asleep ---------------------------------------------
    Column {
        anchors.centerIn: parent
        spacing: 6
        visible: root.batterySleeping && !root.showsPrivacy
        z: 5
        IconImage {
            anchors.horizontalCenter: parent.horizontalCenter
            source: "qrc:/icons/ui/battery.png"
            sourceSize: Qt.size(24, 24)
            color: Theme.textMuted
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(implicitWidth, root.width - 20)
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: Theme.textMuted
            font.pixelSize: 11
            text: qsTr("Battery camera, asleep to save its battery")
        }
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: wakeTxt.implicitWidth + 24; height: 28; radius: Theme.radius
            color: wakeHover.hovered ? Theme.surfaceAlt : Theme.surface
            border.color: Theme.border
            Text { id: wakeTxt; anchors.centerIn: parent; text: qsTr("Click to view")
                   color: Theme.text; font.pixelSize: 12 }
            HoverHandler { id: wakeHover; cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: root.wakeBattery() }
        }
    }

    // ---- Battery online-time tip ------------------------------------------
    Rectangle {
        visible: root.onlineTipLeft > 0
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 8
        height: tipRow.implicitHeight + 16
        radius: Theme.radius
        color: Qt.rgba(Theme.window.r, Theme.window.g, Theme.window.b, 0.9)
        border.color: Theme.border
        z: 60
        RowLayout {
            id: tipRow
            anchors.fill: parent
            anchors.margins: 8
            spacing: 12
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.text
                font.pixelSize: 12
                text: qsTr("You've watched %1 for %2 min. To save its battery, the picture stops in %3s.")
                      .arg(root.label).arg(20).arg(root.onlineTipLeft)
            }
            Text {
                text: qsTr("Continue viewing")
                color: Theme.accent
                font.pixelSize: 12
                font.bold: true
                HoverHandler { cursorShape: Qt.PointingHandCursor }
                TapHandler { onTapped: root.continueOnline() }
            }
        }
    }

    // ---- Reconnecting over the last picture -------------------------------
    Rectangle {
        id: staleBadge
        visible: root.showingStale
        anchors.centerIn: parent
        implicitWidth: staleRow.implicitWidth + 24
        implicitHeight: 30
        radius: 15
        color: Qt.rgba(Theme.window.r, Theme.window.g, Theme.window.b, 0.8)
        Row {
            id: staleRow
            anchors.centerIn: parent
            spacing: 8
            BusyIndicator { running: staleBadge.visible; width: 16; height: 16
                            anchors.verticalCenter: parent.verticalCenter }
            Text { text: qsTr("Reconnecting…"); color: Theme.text; font.pixelSize: 12
                   anchors.verticalCenter: parent.verticalCenter }
        }
    }

    // ---- Connection-state overlay -----------------------------------------
    // Always names the camera. An error says what went wrong in plain words,
    // with the player's own reason underneath, and stays up while the player
    // retries (it goes Error → Connecting → Error) instead of flickering.
    property string lastError: ""   // the last error since the stream was opened
    readonly property bool reconnecting: bcReconnect.running
    readonly property bool showAuth: hasSource && authKind !== 0 && player.state !== StreamPlayer.Streaming
    readonly property bool showError: showAuth || (hasSource && lastError !== "" && !reconnecting && !sizePending
                                                   && player.state !== StreamPlayer.Streaming)
    readonly property bool compactStatus: height < Theme.paneStatusCompactHeight
    function friendlyError(e) {
        e = (e || "").toLowerCase();
        if (loginError(e))
            return qsTr("Login rejected");
        if (e.indexOf("refused") >= 0 || e.indexOf("route") >= 0 || e.indexOf("timed out") >= 0
            || e.indexOf("unreachable") >= 0 || e.indexOf("resolve") >= 0)
            return qsTr("Camera not reachable");
        if (e.indexOf("stalled") >= 0)
            return qsTr("Video stopped arriving");
        if (e.indexOf("codec") >= 0 || e.indexOf("decoder") >= 0 || e.indexOf("no video") >= 0
            || e.indexOf("stream info") >= 0)
            return qsTr("This stream can't be played");
        return qsTr("Stream interrupted");
    }
    function retryNow() {
        if (hostAuth !== 0) {
            // The host's login was refused: validate it once; the stream
            // opens again when it is accepted (onLoginAccepted).
            Devices.reconnect(deviceRow);
            return;
        }
        if (authKind !== 0) {
            // Only this stream was refused (a plain URL entry, which has no
            // validation, or an RTSP/HTTP 403): open it once more.
            Devices.resetStreamLogin(deviceRow);
            rearmAfterLogin();
            return;
        }
        lastError = "";
        if (fewPaneMainFailed) {
            fewPaneMainFailed = false;
            seedQuality();
        }
        bcReconnect.stop();
        streamKey = ""; // updateSource() then opens a fresh session
        updateSource();
    }
    StreamStatus {
        anchors.centerIn: parent
        width: Math.min(root.width - 24, Theme.paneStatusMaxWidth)
        z: 5 // above the pane's mouse area, so Retry gets its click
        visible: player.state !== StreamPlayer.Streaming && !root.batterySleeping && !root.showingStale
                 && !root.showsPrivacy && !root.capNoVideo
        compact: root.compactStatus
        title: root.hasSource ? root.label : ""
        busy: !root.showError && !root.resting && (player.state === StreamPlayer.Connecting || root.reconnecting
                                  || (root.sizePending && root.hasSource))
        isError: root.showError && !root.resting
        headline: {
            if (!root.hasSource) return qsTr("No camera");
            if (root.resting) return qsTr("Showing in the saved layout “%1”").arg(root.shownInLayout);
            if (root.reconnecting) return qsTr("Reconnecting…");
            if (root.sizePending) return qsTr("Connecting…");
            if (root.showError) return root.friendlyError(root.lastError);
            switch (player.state) {
            case StreamPlayer.Connecting: return qsTr("Connecting…");
            case StreamPlayer.Stopped: return qsTr("Stopped");
            default: return "";
            }
        }
        detail: !root.showError ? ""
              : player.state === StreamPlayer.Connecting
                ? qsTr("%1 · retrying automatically").arg(root.lastError) : root.lastError
        // A refused login: the player stops trying (each attempt counts
        // towards the device's lockout); StreamStatus says what to do.
        authKind: root.showAuth ? root.authKind : 0
        retryVisible: root.showError && !root.resting
        onRetryClicked: root.retryNow()
    }

    // ---- PTZ: 3D positioning, keyboard, side panel ------------------------
    property bool ptzOpen: false
    property bool threeD: false // 3D positioning armed: the video steers the camera
    onPtzOpenChanged: {
        if (ptzOpen) {
            root.forceActiveFocus();
        } else {
            threeD = false;
            cancelFocus();
            focusRing.dismiss();
        }
    }
    onThreeDChanged: if (threeD && pinpoint) pinpointToggled(deviceRow, false)

    // ---- Pinpoint (dual-lens PTZ camera) ----------------------------------
    // A click on the wide lens turns the PTZ lens to that spot, a click on
    // the PTZ lens centres it there. While it is on, clicks never swap,
    // maximize, select or drag views, and the view is unzoomed so a click is
    // a true frame fraction. The state is the camera's, kept by the page, so
    // both of its panes in "Separate panes" agree. Which lens is wide: lens
    // 0, the NORMAL stream group. Offered only when exactly one lens reports
    // pinpoint; pinpointLens is that lens (-1 = none).
    property bool pinpoint: false
    property int pinpointLens: -1
    signal pinpointToggled(int row, bool on)
    readonly property bool canPinpoint: hasSource && dualLens && pinpointLens >= 0 && viewRotation === 0
    onPinpointChanged: {
        pinGuideOnPinpoint();
        if (!pinpoint) {
            pinpointDelay.stop();
            return;
        }
        threeD = false;
        root.resetZoom();
        pinpointStatus = "";
        root.forceActiveFocus();
    }
    onCanPinpointChanged: if (!canPinpoint && pinpoint) pinpointToggled(deviceRow, false)

    // calibrated 1 -> pinpoint on, and with needRecalib 1 the recalibration
    // tip once the guide is done; anything else -> the legacy flow (pinpoint
    // on). The answer comes from the cached 834 (read at login, refreshed on
    // PTZ exit and after a successful auto calibration); here it is read
    // fresh on each switch-on, with a 31 s query timeout.
    property bool pinCalibChecking: false
    property bool pinRequested: false   // this pane switched pinpoint on
    property bool recalibPending: false
    property bool recalibTip: false
    function requestPinpoint() {
        const info = Devices.cameraInfo(deviceRow);
        const lenses = info.lensPtz || [];
        const posCalib = lenses.length > 0 ? lenses.some(function (l) { return l.posCalibration === true; })
                                           : info.capPtzPosCalibration === true;
        if (info.capPtAutoCalibration !== true || !posCalib) {
            enablePinpoint(false);
            return;
        }
        pinCalibChecking = true;
        pinCalibTimeout.restart();
        Devices.ptzPosCalibrationCheck(deviceRow);
    }
    function enablePinpoint(needRecalib) {
        recalibPending = needRecalib;
        pinRequested = true;
        pinpointToggled(deviceRow, true);
    }
    Timer {
        id: pinCalibTimeout
        interval: 31000
        onTriggered: if (root.pinCalibChecking) { root.pinCalibChecking = false; root.enablePinpoint(false); }
    }
    Connections {
        target: Devices
        enabled: root.pinCalibChecking
        function onPtzPosCalibrationChecked(row, supported, calibrated, needRecalib) {
            if (row !== root.deviceRow)
                return;
            root.pinCalibChecking = false;
            pinCalibTimeout.stop();
            if (!root.canPinpoint)
                return; // target changed meanwhile
            if (supported && calibrated === 0)
                pinGuide.show(Devices.cameraInfo(root.deviceRow).capPtz3D === true, "auto", true);
            else
                root.enablePinpoint(supported && calibrated === 1 && needRecalib === 1);
        }
    }
    function pinGuideOnPinpoint() {
        if (pinpoint && pinRequested) {
            const info = Devices.cameraInfo(deviceRow);
            pinGuide.show(info.capPtz3D === true, "legacy", info.capPtAutoCalibration === true);
        } else if (!pinpoint) {
            pinRequested = false;
            recalibPending = false;
            recalibTip = false;
            if (pinGuide.mode === "legacy") pinGuide.dismiss();
        }
    }
    // Sports Mode: countdown, recording timer, stop (cmd-860 status pushes).
    SportsRecordingOverlay {
        anchors.fill: parent
        z: 18
        deviceRow: root.deviceRow
        watching: root.hasSource && root.pageActive && root.fixedLens < 0
                  && Devices.cameraInfo(root.deviceRow).capSportRecord === true
    }
    PinpointGuideOverlay {
        id: pinGuide
        anchors.fill: parent
        aimerName: root.lensName(root.pinpointLens)
        aimedName: root.lensName(1 - root.pinpointLens)
        onStartAutoCalibration: {
            root.ptzOpen = true;
            root.syncPtzLens();
            Devices.ptzAutoCalibStart(root.deviceRow);
        }
        onLater: root.enablePinpoint(false)
        onCompleted: {
            if (mode !== "legacy")
                return;
            if (root.recalibPending && root.pinpoint)
                root.recalibTip = true;
            root.recalibPending = false;
        }
    }
    Rectangle { // Stays until closed
        visible: root.recalibTip && root.pinpoint
        z: 21
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottomMargin: 48
        width: Math.min(parent.width - 16, recalibText.implicitWidth + 44)
        height: 30
        radius: 8
        color: "#e60d141b"
        border.color: Theme.border
        Text {
            id: recalibText
            anchors.verticalCenter: parent.verticalCenter
            x: 10
            width: Math.min(implicitWidth, parent.width - 40)
            elide: Text.ElideRight
            text: qsTr("The Bullet Camera was moved, so tracking may miss. Run auto-calibration once more.")
            color: Theme.text
            font.pixelSize: 11
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: parent.right
            anchors.rightMargin: 10
            text: "×"
            color: Theme.textMuted
            font.pixelSize: 15
            TapHandler { onTapped: root.recalibTip = false }
        }
    }
    property string pinpointStatus: ""
    property var pendingPin: null
    // Click on `view` (a VideoOutput) at (x, y) in `from`'s coordinates. Sent
    // once the double-click interval has passed; a double-click cancels it.
    function queuePinpoint(view, lens, from, x, y) {
        const p = from.mapToItem(view, x, y);
        const cr = view.contentRect;
        if (cr.width <= 0 || cr.height <= 0)
            return;
        const fx = (p.x - cr.x) / cr.width, fy = (p.y - cr.y) / cr.height;
        if (fx < 0 || fx > 1 || fy < 0 || fy > 1)
            return;
        const at = from.mapToItem(root, x, y);
        pendingPin = { lens: lens, x: fx, y: fy, atX: at.x, atY: at.y };
        pinpointDelay.restart();
    }
    function cancelPinpoint() { pinpointDelay.stop(); pendingPin = null; }
    Timer {
        id: pinpointDelay
        interval: Qt.styleHints.mouseDoubleClickInterval
        onTriggered: {
            const q = root.pendingPin;
            root.pendingPin = null;
            if (!q || !root.pinpoint)
                return;
            // A tap on the PTZ lens without 3D location focuses it instead.
            if (q.lens !== root.pinpointLens && !root.lensHas3D(q.lens) && root.ptzOpen
                    && root.canFocusLens(q.lens) && root.lensPlaying(q.lens)) {
                root.sendFocus(q);
                return;
            }
            const main = q.lens === root.primaryLens ? root.primaryMain : root.otherMain;
            Devices.ptzPinpoint(root.deviceRow, q.lens, q.x, q.y, root.ptzSpeed(), main);
            pinRing.show(q.atX, q.atY);
        }
    }
    Connections {
        target: Devices
        enabled: root.pinpoint
        function onPtzCommandDone(row, command, ok, error) {
            if (row === root.deviceRow && command === "Pinpoint")
                root.pinpointStatus = ok ? "" : qsTr("Pinpoint failed: %1").arg(error);
        }
    }
    Rectangle { // where the click aimed
        id: pinRing
        z: 20
        width: 40; height: 40; radius: 20
        color: "transparent"
        border.color: Theme.accent
        border.width: 2
        opacity: 0
        Rectangle { anchors.centerIn: parent; width: 6; height: 6; radius: 3; color: Theme.accent }
        function show(px, py) { x = px - width / 2; y = py - height / 2; pinFade.restart(); }
        NumberAnimation on opacity { id: pinFade; running: false; from: 1; to: 0; duration: 900 }
    }
    // ---- Live tap-to-focus ------------------------------------------------
    // With the PTZ controls open, the lens playing and able to (<ptzControl>
    // bit 14 of the lens, or of a single-lens channel), a click on the
    // picture focuses there: cmd 709 with the click as a fraction of the
    // picture (outside it nothing happens). The ring scales 1.8 -> 1 in 250
    // ms and goes 3 s later or at the next press; a refusal shows "Operation
    // failed" and drops the ring. A double-click stays maximize, so the focus
    // waits out the double-click interval.
    function lensPtzInfo(lens) {
        const info = Devices.cameraInfo(deviceRow);
        return { info: info, lens: (info.lensPtz || [])[lens] };
    }
    function canFocusLens(lens) {
        if (!hasSource || (dualLens && !perLensPtz && lens !== 0))
            return false;
        const r = lensPtzInfo(lens);
        return perLensPtz && r.lens ? r.lens.manualFocus === true : r.info.ptzManualFocus === true;
    }
    function lensHas3D(lens) {
        const r = lensPtzInfo(lens);
        return !!(r.lens && r.lens.location3D);
    }
    function lensPlaying(lens) {
        return (showsBoth && lens === otherLens ? player2 : player).state === StreamPlayer.Streaming;
    }
    property var pendingFocus: null
    function queueFocus(view, lens, from, x, y) {
        if (!canFocusLens(lens) || !lensPlaying(lens))
            return;
        const p = from.mapToItem(view, x, y);
        const cr = view.contentRect;
        if (cr.width <= 0 || cr.height <= 0)
            return;
        const fx = (p.x - cr.x) / cr.width, fy = (p.y - cr.y) / cr.height;
        if (fx < 0 || fx > 1 || fy < 0 || fy > 1) // "not in frame"
            return;
        const at = from.mapToItem(root, x, y);
        pendingFocus = { lens: lens, x: fx, y: fy, atX: at.x, atY: at.y };
        focusDelay.restart();
    }
    function cancelFocus() { focusDelay.stop(); pendingFocus = null; }
    function sendFocus(q) {
        Devices.ptzManualFocus(deviceRow, perLensPtz ? q.lens : -1, q.x, q.y);
        focusRing.show(q.atX, q.atY);
    }
    Timer {
        id: focusDelay
        interval: Qt.styleHints.mouseDoubleClickInterval
        onTriggered: {
            const q = root.pendingFocus;
            root.pendingFocus = null;
            if (q && root.ptzOpen && !root.threeD)
                root.sendFocus(q);
        }
    }
    Connections {
        target: Devices
        function onPtzCommandDone(row, command, ok, error) {
            if (row !== root.deviceRow || command !== "ManualFocus" || ok)
                return;
            focusRing.dismiss();
            focusFailed.restart();
        }
    }
    Item { // Where the click focuses
        id: focusRing
        z: 20
        width: 64; height: 64
        visible: false
        Repeater { // corner brackets
            model: 4
            Item {
                readonly property bool atRight: index % 2 === 1
                readonly property bool atBottom: index > 1
                x: atRight ? focusRing.width - 14 : 0
                y: atBottom ? focusRing.height - 14 : 0
                width: 14; height: 14
                Rectangle { x: 0; y: parent.atBottom ? 12 : 0; width: 14; height: 2; color: Theme.accent }
                Rectangle { x: parent.atRight ? 12 : 0; y: 0; width: 2; height: 14; color: Theme.accent }
            }
        }
        Rectangle { anchors.centerIn: parent; width: 4; height: 4; radius: 2; color: Theme.accent }
        function show(px, py) {
            x = px - width / 2; y = py - height / 2;
            visible = true;
            focusPop.restart();
            focusHide.restart();
        }
        function dismiss() { focusPop.stop(); focusHide.stop(); visible = false; }
        NumberAnimation on scale { id: focusPop; running: false; from: 1.8; to: 1; duration: 250 }
        Timer { id: focusHide; interval: 250 + 3000; onTriggered: focusRing.visible = false }
    }
    Rectangle {
        z: 20
        visible: focusFailed.running
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 48
        width: focusFailedText.implicitWidth + 24
        height: 26
        radius: 13
        color: "#cc0d141b"
        border.color: Theme.danger
        Text {
            id: focusFailedText
            anchors.centerIn: parent
            text: qsTr("Operation failed")
            color: Theme.text
            font.pixelSize: 11
        }
        Timer { id: focusFailed; interval: 2500 }
    }
    // Where the PTZ lens is aimed, on the wide lens (fed by the device's
    // cmd-723 pushes): shown big on entering pinpoint mode then moved with a
    // small pulse on every new report.
    readonly property bool wantPinWatch: pinpoint && canPinpoint
    property int pinWatchRow: -1
    property var pinMarker: ({})
    property bool pinShown: false
    function setPinWatch(on) {
        if (pinWatchRow >= 0) {
            Devices.ptzWatchPinpoint(pinWatchRow, false);
            pinWatchRow = -1;
        }
        if (on && deviceRow >= 0) {
            pinWatchRow = deviceRow;
            Devices.ptzWatchPinpoint(deviceRow, true);
        }
    }
    function refreshPinMarker() {
        pinMarker = Devices.pinpointMarker(deviceRow, pinpointLens);
        if (pinMarker.x === undefined)
            return;
        pinMark.pulse(!pinShown);
        pinShown = true;
    }
    onWantPinWatchChanged: {
        setPinWatch(wantPinWatch);
        pinShown = false;
        pinMarker = ({});
        if (wantPinWatch)
            refreshPinMarker();
    }
    Connections {
        target: Devices
        enabled: root.wantPinWatch
        function onPinpointMarkerChanged(row, lens) {
            if (row === root.deviceRow && lens === root.pinpointLens)
                root.refreshPinMarker();
        }
    }
    Item {
        id: pinMark
        z: 19
        readonly property bool onBig: root.bigLens === root.pinpointLens
        readonly property rect r: onBig ? root.pic1 : root.pic2
        readonly property real fx: root.pinMarker.x !== undefined ? root.pinMarker.x : 0.5
        readonly property real fy: root.pinMarker.y !== undefined ? root.pinMarker.y : 0.5
        visible: root.wantPinWatch && root.hasSource && root.pinMarker.x !== undefined
                 && (onBig || root.showsBoth) && r.width > 0
        width: onBig ? 56 : 32
        height: width
        x: r.x + fx * r.width - width / 2
        y: r.y + fy * r.height - height / 2
        Behavior on x { enabled: root.pinShown; NumberAnimation { duration: 300; easing.type: Easing.OutCubic } }
        Behavior on y { enabled: root.pinShown; NumberAnimation { duration: 300; easing.type: Easing.OutCubic } }
        function pulse(first) {
            pinScale.from = first ? 2.4 : 1.35;
            pinScale.duration = first ? 450 : 250;
            pinScale.restart();
        }
        NumberAnimation on scale { id: pinScale; running: false; to: 1; easing.type: Easing.OutCubic }
        Repeater { // four corner brackets
            model: 4
            Item {
                anchors.fill: parent
                rotation: index * 90
                Rectangle {
                    x: 0; y: 0
                    width: pinMark.width * 0.3; height: 3
                    color: Theme.accent
                    border.color: "#99000000"; border.width: 1
                }
                Rectangle {
                    x: 0; y: 0
                    width: 3; height: pinMark.width * 0.3
                    color: Theme.accent
                    border.color: "#99000000"; border.width: 1
                }
            }
        }
        Rectangle {
            anchors.centerIn: parent
            width: 6; height: 6; radius: 3
            color: Theme.accent
            border.color: "#99000000"; border.width: 1
        }
    }
    Rectangle { // what pinpoint does, said on the video itself
        visible: root.pinpoint && root.hasSource
        z: 20
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: 36
        width: Math.min(parent.width - 16, hintPin.implicitWidth + 20)
        height: 24
        radius: 12
        color: "#cc0d141b"
        border.color: root.pinpointStatus !== "" ? Theme.danger : Theme.accent
        Text {
            id: hintPin
            anchors.centerIn: parent
            width: Math.min(implicitWidth, parent.width - 20)
            elide: Text.ElideRight
            readonly property string aimer: root.lensName(root.pinpointLens)
            readonly property string aimed: root.lensName(1 - root.pinpointLens)
            text: root.pinpointStatus !== "" ? root.pinpointStatus
                  : root.showsBoth
                    ? qsTr("Pinpoint · click %1 to aim %2 there · click %2 to centre it · Esc to leave")
                          .arg(aimer).arg(aimed)
                    : root.primaryLens === root.pinpointLens
                      ? qsTr("Pinpoint · click to aim %1 there · Esc to leave").arg(aimed)
                      : qsTr("Pinpoint · click to centre %1 · Esc to leave").arg(aimed)
            color: Theme.text
            font.pixelSize: 11
        }
    }

    // What the PTZ camera is busy with: only while the view shows at most two
    // streams, here a maximized pane or a 1-2 pane grid.
    property bool statusBubbleRoom: false
    readonly property bool wantTaskWatch: statusBubbleRoom && capPtz && hasSource
                                          && fixedLens < 0 && pageActive
    property int taskWatchRow: -1
    property string ptzTaskText: ""
    function setTaskWatch(on) {
        if (taskWatchRow >= 0) {
            Devices.ptzWatchTaskStatus(taskWatchRow, false);
            taskWatchRow = -1;
        }
        if (on && deviceRow >= 0) {
            taskWatchRow = deviceRow;
            Devices.ptzWatchTaskStatus(deviceRow, true);
        }
        ptzTaskText = on ? Devices.ptzTaskStatusText(deviceRow) : "";
    }
    onWantTaskWatchChanged: setTaskWatch(wantTaskWatch)
    // Devices counts these watches by the camera a row holds at the time, so a
    // saved layout, whose pane outlives its row, drops them before rows shift and
    // takes them again after.
    function dropWatches() { setPrivacyWatch(false); setTaskWatch(false); }
    function retakeWatches() {
        if (wantPrivacyWatch && privacyWatchRow < 0) setPrivacyWatch(true);
        if (wantTaskWatch && taskWatchRow < 0) setTaskWatch(true);
    }
    Connections {
        target: Devices
        enabled: root.taskWatchRow >= 0
        function onPtzTaskStatusChanged(row) {
            if (row === root.taskWatchRow)
                root.ptzTaskText = Devices.ptzTaskStatusText(row);
        }
    }
    Rectangle {
        id: taskBubble
        visible: root.ptzTaskText !== "" && root.wantTaskWatch
        z: 19
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: 8
        width: Math.min(parent.width - 16, taskText.implicitWidth + 36)
        height: 26
        radius: 13
        color: "#cc0d141b"
        border.color: Theme.border
        Rectangle {
            id: taskDot
            anchors.verticalCenter: parent.verticalCenter
            x: 10
            width: 8; height: 8; radius: 4
            color: Theme.accent
            SequentialAnimation on opacity {
                running: taskBubble.visible
                loops: Animation.Infinite
                NumberAnimation { from: 1; to: 0.25; duration: 700; easing.type: Easing.InOutQuad }
                NumberAnimation { from: 0.25; to: 1; duration: 700; easing.type: Easing.InOutQuad }
            }
        }
        Text {
            id: taskText
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: taskDot.right
            anchors.leftMargin: 8
            width: Math.min(implicitWidth, taskBubble.width - 34)
            elide: Text.ElideRight
            text: root.ptzTaskText
            color: Theme.text
            font.pixelSize: 11
        }
    }

    // A click centres that spot, a dragged box zooms into it, a double-click
    // zooms in around the point, and the wheel drives the lens. Points go
    // through the video item's own transform and content rect, so digital
    // zoom/pan and letterboxing still give true frame fractions.
    MouseArea {
        id: threeDArea
        anchors.fill: parent
        anchors.margins: 1
        visible: root.threeD && root.hasSource
        hoverEnabled: true
        preventStealing: true
        cursorShape: Qt.CrossCursor
        property real sx: 0
        property real sy: 0
        property bool boxing: false
        property bool doubled: false
        property point pending
        // The view a gesture started on: in side by side either half, and
        // that half's lens is the one steered.
        property var view: video

        // Frame fraction under (x, y) of `view`; null outside it unless clamped.
        function frac(x, y, clamp) {
            const p = threeDArea.mapToItem(view, x, y);
            const cr = view.contentRect;
            if (cr.width <= 0 || cr.height <= 0)
                return null;
            let fx = (p.x - cr.x) / cr.width, fy = (p.y - cr.y) / cr.height;
            if (!clamp && (fx < 0 || fx > 1 || fy < 0 || fy > 1))
                return null;
            return Qt.point(Math.max(0, Math.min(1, fx)), Math.max(0, Math.min(1, fy)));
        }
        function send(left, top, w, h, atX, atY) {
            root.syncPtzLens();
            const lens = root.ptzLens;
            Devices.ptz3D(root.deviceRow, left, top, w, h, root.ptzPanel ? root.ptzPanel.speed : 32,
                          lens === root.primaryLens ? root.primaryMain : root.otherMain);
            clickRing.show(atX, atY);
        }
        onPressed: (m) => {
            root.forceActiveFocus();
            sx = m.x; sy = m.y; boxing = false;
            if (root.sideBySide && !root.perLensPtz) {
                if (root.lensAt(threeDArea, m.x, m.y) !== 0) {
                    m.accepted = false; // can't aim from this picture
                    return;
                }
                view = video;
            } else if (root.sideBySide) {
                root.sidePtzLens = root.lensAt(threeDArea, m.x, m.y);
                view = root.sidePtzLens === root.primaryLens ? video : video2;
            } else {
                view = video;
            }
        }
        onPositionChanged: (m) => {
            if (pressed && !boxing && Math.hypot(m.x - sx, m.y - sy) > Theme.dragThreshold)
                boxing = true;
        }
        onReleased: (m) => {
            if (doubled) { doubled = false; return; }
            if (boxing) {
                boxing = false;
                const a = frac(Math.min(sx, m.x), Math.min(sy, m.y), true);
                const b = frac(Math.max(sx, m.x), Math.max(sy, m.y), true);
                if (a && b && b.x - a.x > 0.01 && b.y - a.y > 0.01)
                    send(a.x, a.y, b.x - a.x, b.y - a.y, (sx + m.x) / 2, (sy + m.y) / 2);
                return;
            }
            // Wait out the double-click interval so a double-click doesn't
            // also centre first.
            const f = frac(m.x, m.y, false);
            if (f) {
                pending = Qt.point(f.x, f.y);
                clickAt = Qt.point(m.x, m.y);
                clickDelay.restart();
            }
        }
        property point clickAt
        onDoubleClicked: (m) => {
            clickDelay.stop();
            doubled = true;
            const f = frac(m.x, m.y, false);
            if (f) // A 0.3 x 0.3 box around the point
                send(Math.max(0, Math.min(0.7, f.x - 0.15)), Math.max(0, Math.min(0.7, f.y - 0.15)),
                     0.3, 0.3, m.x, m.y);
        }
        onWheel: (w) => { if (root.ptzPanel) root.ptzPanel.nudgeZoom(w.angleDelta.y > 0 ? 2 : -2); }
        Timer {
            id: clickDelay
            interval: Qt.styleHints.mouseDoubleClickInterval
            onTriggered: threeDArea.send(threeDArea.pending.x, threeDArea.pending.y, 0, 0,
                                         threeDArea.clickAt.x, threeDArea.clickAt.y)
        }

        Rectangle { // rubber band for a box zoom
            visible: threeDArea.boxing
            x: Math.min(threeDArea.sx, threeDArea.mouseX)
            y: Math.min(threeDArea.sy, threeDArea.mouseY)
            width: Math.abs(threeDArea.mouseX - threeDArea.sx)
            height: Math.abs(threeDArea.mouseY - threeDArea.sy)
            color: "#332aa7ff"
            border.color: Theme.accent
            border.width: 2
        }
        Rectangle { // where the camera was sent
            id: clickRing
            width: 34; height: 34; radius: 17
            color: "transparent"
            border.color: Theme.accent
            border.width: 2
            opacity: 0
            function show(px, py) { x = px - width / 2; y = py - height / 2; ringFade.restart(); }
            NumberAnimation on opacity { id: ringFade; running: false; from: 1; to: 0; duration: 700 }
        }
        Rectangle { // what armed 3D does, said once on the video itself
            anchors.top: parent.top
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.topMargin: 36
            width: hint3d.implicitWidth + 20
            height: 24
            radius: 12
            color: "#cc0d141b"
            border.color: Theme.accent
            Text {
                id: hint3d
                anchors.centerIn: parent
                text: qsTr("3D · click to centre · drag a box to zoom · double-click to zoom in · Esc to leave")
                color: Theme.text
                font.pixelSize: 11
            }
        }
    }

    // Keyboard while the PTZ panel is open: arrows pan/tilt (two at once for a
    // diagonal), + / − zoom, [ / ] focus, Esc leaves 3D, then the panel.
    property var ptzKeys: ({})
    readonly property var ptzKeyNames: ({ [Qt.Key_Up]: "up", [Qt.Key_Down]: "down",
                                          [Qt.Key_Left]: "left", [Qt.Key_Right]: "right" })
    readonly property var ptzLensKeys: ({ [Qt.Key_Plus]: "ZoomInc", [Qt.Key_Equal]: "ZoomInc",
                                          [Qt.Key_Minus]: "ZoomDec", [Qt.Key_BracketLeft]: "FocusDec",
                                          [Qt.Key_BracketRight]: "FocusInc" })
    function ptzSpeed() { return root.ptzPanel ? root.ptzPanel.speed : 32; }
    function steerFromKeys() {
        const k = ptzKeys;
        const v = k.up ? "Up" : k.down ? "Down" : "";
        const h = k.left ? "Left" : k.right ? "Right" : "";
        const op = h && v ? h + v : (h || v);
        if (op)
            Devices.ptzMove(root.deviceRow, op, ptzSpeed());
        else
            Devices.ptzStop(root.deviceRow);
    }
    Keys.onShortcutOverride: (e) => { e.accepted = (root.ptzOpen || root.pinpoint) && e.key === Qt.Key_Escape; }
    Keys.onPressed: (e) => {
        if (root.pinpoint && e.key === Qt.Key_Escape) {
            root.pinpointToggled(root.deviceRow, false);
            e.accepted = true;
            return;
        }
        if (!root.ptzOpen || !root.hasSource)
            return;
        if (e.key === Qt.Key_Escape) {
            if (root.threeD) root.threeD = false; else root.ptzOpen = false;
            e.accepted = true;
            return;
        }
        const dir = ptzKeyNames[e.key], lens = ptzLensKeys[e.key];
        if (!dir && !lens)
            return;
        e.accepted = true;
        if (e.isAutoRepeat)
            return;
        if (dir) {
            const k = Object.assign({}, ptzKeys);
            k[dir] = true;
            ptzKeys = k;
            steerFromKeys();
        } else {
            Devices.ptzMove(root.deviceRow, lens, ptzSpeed());
        }
    }
    Keys.onReleased: (e) => {
        const dir = ptzKeyNames[e.key], lens = ptzLensKeys[e.key];
        if (!root.ptzOpen || e.isAutoRepeat || (!dir && !lens))
            return;
        e.accepted = true;
        if (dir) {
            const k = Object.assign({}, ptzKeys);
            delete k[dir];
            ptzKeys = k;
            steerFromKeys();
        } else {
            Devices.ptzStop(root.deviceRow);
            if (root.ptzPanel) root.ptzPanel.lensMoved();
        }
    }

    // The PTZ panel, docked in the pane or popped out into a window of its
    // own (per camera, remembered). Either way it steers only this pane's
    // camera: commands go to deviceRow, and on a dual-lens camera the window
    // claims this pane's lens whenever the mouse is over it, as the pane does.
    readonly property var ptzPanel: ptzPopped ? (ptzWinLoader.item ? ptzWinLoader.item.panel : null)
                                              : ptzLoader.item
    // Placement memory, per camera (and per split-out lens pane): the docked
    // spot as fractions of the free room (x 1 = against the right edge), the
    // popped flag and the window's geometry.
    readonly property string ptzPlaceKey: {
        var c = Devices.cameraInfo(deviceRow);
        return c && c.hostId !== undefined ? "h" + c.hostId + "c" + c.channel + (fixedLens >= 0 ? "l" + fixedLens : "") : "";
    }
    Settings {
        id: ptzPlaces
        category: "ptzPlacement"
        property var places: ({})
    }
    function ptzPlace() { return (ptzPlaceKey && ptzPlaces.places[ptzPlaceKey]) || ({}); }
    function savePtzPlace(change) {
        if (!ptzPlaceKey)
            return;
        var all = Object.assign({}, ptzPlaces.places);
        all[ptzPlaceKey] = Object.assign({}, all[ptzPlaceKey] || {}, change);
        ptzPlaces.places = all;
    }
    property bool ptzPopped: false
    onPtzPlaceKeyChanged: {
        var p = ptzPlace();
        ptzPopped = p.popped === true;
        ptzFx = p.fx !== undefined ? p.fx : 1;
        ptzFy = p.fy !== undefined ? p.fy : 0;
        ptzH = p.dh !== undefined ? p.dh : 680;
    }
    property real ptzFx: 1
    property real ptzFy: 0
    property real ptzH: 680 // docked height, set by dragging its bottom edge
    property real ptzDragX0: 0
    property real ptzDragY0: 0

    // Opens the PTZ panel on one of its tabs (also when it is open already).
    property string ptzTabWanted: ""
    property int ptzTabAsk: 0
    function openPtz(tab) {
        ptzTabWanted = tab;
        ptzTabAsk++;
        ptzOpen = true;
    }
    component PtzBody: PtzPanel {
        id: ptzBody
        wantedTab: root.ptzTabWanted
        tabAsk: root.ptzTabAsk
        deviceRow: root.deviceRow
        lens: root.perLensPtz ? root.ptzLens : -1
        lensChoice: root.ptzChoice
        onLensPicked: (l) => { root.cancelFocus(); root.steerLens(l); }
        threeD: root.threeD
        threeDAvailable: root.viewRotation === 0 && root.canAim3D
        // In binocular mode (both lenses on the page) the two page streams
        // must both be open; otherwise the selected stream.
        previewReady: root.showsBoth
                      ? player.state === StreamPlayer.Streaming && player2.state === StreamPlayer.Streaming
                      : player.state === StreamPlayer.Streaming
        onToggleThreeD: { root.threeD = !root.threeD; root.forceActiveFocus(); }
        onCloseRequested: root.ptzOpen = false
        onPopOutRequested: { root.ptzPopped = true; root.savePtzPlace({ popped: true }); }
        onDockRequested: { root.ptzPopped = false; root.savePtzPlace({ popped: false }); }
        // The camera keeps no preset pictures; save what the pane shows now.
        // A new preset: the shown frame becomes its card's picture, and the
        // device's when the lens keeps one, then the preset is saved. Without
        // a frame it's saved without one. The patrol schedule editor lives in
        // the main window (a popped-out PTZ window is too narrow for the 7x24
        // grid).
        onEditPatrolSchedule: (patrolId, valueTable) => {
            const dlg = root.dialogFrom(patrolScheduleLoader);
            dlg.patrolId = patrolId;
            dlg.panel = ptzBody;
            dlg.openFor(root.deviceRow, [{ "type": "other", "valueTable": valueTable }], [],
                        qsTr("Patrol must be on for this schedule to do anything."),
                        { "title": qsTr("Patrol Schedule") });
        }
        onEditTrackSchedule: (valueTable) => {
            const dlg = root.dialogFrom(trackScheduleLoader);
            dlg.panel = ptzBody;
            dlg.openFor(root.deviceRow, [{ "type": "other", "valueTable": valueTable }], [], "",
                        { "title": qsTr("Schedule") });
        }
        onEditFocusArea: (kind, presetId, label) =>
            root.dialogFrom(focusAreaLoader).openFor(root.deviceRow, kind, presetId, label)
        onCapturePresetFrame: (presetId, name, addToPatrol) => {
            const row = root.deviceRow;
            const path = Devices.ptzPresetImagePath(row, presetId);
            if (root.bigPlayer.state !== StreamPlayer.Streaming) {
                Devices.ptzPresetSave(row, presetId, name, addToPatrol);
                return;
            }
            video.grabToImage(function (result) {
                result.saveToFile(path);
                if (root.ptzPanel)
                    root.ptzPanel.thumbStamp++;
                Devices.ptzPresetSave(row, presetId, name, addToPatrol);
            }, Qt.size(320, 180));
        }
        // Horizontal tracking range: the shown frame of the tracking lens.
        onCaptureTrackFrame: (step, path) => {
            if (root.bigPlayer.state !== StreamPlayer.Streaming) {
                root.ptzPanel.trackFrameFailed(qsTr("Open the live picture first."));
                return;
            }
            video.grabToImage(function (result) {
                if (!result.saveToFile(path)) {
                    if (root.ptzPanel)
                        root.ptzPanel.trackFrameFailed(qsTr("Operation failed."));
                    return;
                }
                Devices.markTrackLimit(root.deviceRow, step, path);
            });
        }
    }

    Loader {
        id: ptzLoader
        active: root.ptzOpen && root.capPtz && !root.ptzPopped
        // Placed anywhere in the pane by dragging its header; kept clear of
        // the floating toolbar at the bottom.
        readonly property real roomW: Math.max(0, parent.width - 20 - width)
        readonly property real roomH: Math.max(0, parent.height - 62 - height)
        width: 304
        height: Math.min(parent.height - 62, Math.max(360, root.ptzH))
        x: 10 + root.ptzFx * roomW
        y: 10 + root.ptzFy * roomH
        sourceComponent: PtzBody {
            floating: false
            onDragStarted: { root.ptzDragX0 = ptzLoader.x; root.ptzDragY0 = ptzLoader.y; }
            onDragMoved: (dx, dy) => {
                if (ptzLoader.roomW > 0)
                    root.ptzFx = Math.max(0, Math.min(1, (root.ptzDragX0 + dx - 10) / ptzLoader.roomW));
                if (ptzLoader.roomH > 0)
                    root.ptzFy = Math.max(0, Math.min(1, (root.ptzDragY0 + dy - 10) / ptzLoader.roomH));
            }
            onDragEnded: root.savePtzPlace({ fx: root.ptzFx, fy: root.ptzFy })
        }
    }

    // The PTZ dialogs are built the first time they are opened: every pane
    // (empty cells included) used to build all three up front, which made
    // Live View slow to load with many cameras.
    function dialogFrom(loader) {
        loader.active = true;
        return loader.item;
    }

    // A preset's or the home position's focus mode (PtzFocusAreaDialog).
    Loader {
        id: focusAreaLoader
        active: false
        sourceComponent: Component { PtzFocusAreaDialog { parent: root } }
    }

    // "Patrol Schedule" (one OTHER table).
    Loader {
        id: patrolScheduleLoader
        active: false
        sourceComponent: Component {
            AlarmScheduleDialog {
                parent: root
                property int patrolId: -1
                property var panel: null   // the PtzPanel that asked
                onSaveRequested: (writes, synced) => {
                    if (writes.length === 0 || writes[0].timeTable.length === 0)
                        return;
                    const table = writes[0].timeTable[0].valueTable;
                    // Reopening before the device's state comes back shows this.
                    if (panel)
                        panel.setRouteTable(patrolId, table);
                    Devices.ptzPatrolSettings(root.deviceRow, patrolId, { "valueTable": table });
                }
            }
        }
    }

    // The Auto Tracking schedule (cmd 437).
    Loader {
        id: trackScheduleLoader
        active: false
        sourceComponent: Component {
            AlarmScheduleDialog {
                parent: root
                property var panel: null
                onSaveRequested: (writes, synced) => {
                    if (writes.length === 0 || writes[0].timeTable.length === 0)
                        return;
                    const table = writes[0].timeTable[0].valueTable;
                    if (panel)
                        panel.trackSched = { "timeTable": table };
                    Devices.writeFeature(root.deviceRow, "aiTrackSchedule", { "timeTable": table });
                }
            }
        }
    }

    // Drag the docked panel's bottom edge to make it taller or shorter.
    MouseArea {
        id: ptzGrip
        visible: ptzLoader.item !== null
        x: ptzLoader.x + 20
        width: ptzLoader.width - 40
        y: ptzLoader.y + ptzLoader.height - 6
        height: 12
        z: ptzLoader.z + 1
        hoverEnabled: true
        preventStealing: true
        cursorShape: Qt.SizeVerCursor
        property real y0: 0
        property real h0: 0
        property real top0: 0
        onPressed: (m) => { y0 = mapToItem(root, m.x, m.y).y; h0 = ptzLoader.height; top0 = ptzLoader.y; }
        onPositionChanged: (m) => {
            if (!pressed)
                return;
            const h = Math.max(360, Math.min(ptzLoader.parent.height - 62,
                                             h0 + mapToItem(root, m.x, m.y).y - y0));
            root.ptzH = h;
            // The top stays put; it only gives way when the panel would
            // run past the bottom.
            const room = ptzLoader.parent.height - 62 - h;
            root.ptzFy = room > 0 ? Math.max(0, Math.min(1, (top0 - 10) / room)) : 0;
        }
        onReleased: root.savePtzPlace({ dh: root.ptzH, fy: root.ptzFy })
        Rectangle {
            anchors.centerIn: parent
            width: 40; height: 4; radius: 2
            color: ptzGrip.pressed || ptzGrip.containsMouse ? Theme.accent : Theme.border
        }
    }

    Loader {
        id: ptzWinLoader
        active: root.ptzOpen && root.capPtz && root.ptzPopped
        sourceComponent: Window {
            id: ptzWin
            readonly property alias panel: winPanel
            title: qsTr("PTZ — %1").arg(Devices.cameraInfo(root.deviceRow).name || "")
            width: 320
            height: Math.min(760, Screen.desktopAvailableHeight - 80)
            // Where it was last, once (a binding would snap it back whenever
            // another camera's placement is saved).
            Component.onCompleted: {
                var p = root.ptzPlace(), main = root.Window.window;
                if (p.w) width = p.w;
                if (p.h) height = p.h;
                if (p.x !== undefined) { x = p.x; y = p.y; }
                else if (main) { x = main.x + main.width - width - 40; y = main.y + 60; }
            }
            minimumWidth: 300
            minimumHeight: 360
            color: Theme.paneBackground
            visible: true
            onClosing: root.ptzOpen = false
            Shortcut { sequences: [StandardKey.Close]; enabled: App.focusWindow === ptzWin; onActivated: ptzWin.close() }
            Component.onDestruction: root.savePtzPlace({ x: ptzWin.x, y: ptzWin.y, w: ptzWin.width, h: ptzWin.height })
            PtzBody {
                id: winPanel
                anchors.fill: parent
                floating: true
                radius: 0
                border.width: 0
                // Steer this pane's lens while the mouse is over this window.
                HoverHandler { onHoveredChanged: if (hovered) root.syncPtzLens() }
            }
        }
    }

    // ---- Floating toolbar (hover) -----------------------------------------
    // Both panes of a split camera share its PTZ link: the one under the
    // mouse with PTZ in use claims it, so its controls steer its own lens.
    HoverHandler {
        id: paneHover
        onHoveredChanged: if (hovered && (root.ptzOpen || root.threeD)) root.syncPtzLens()
    }

    Rectangle {
        id: toolbar
        visible: root.hasSource && (paneHover.hovered || root.ptzOpen)
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottomMargin: 8
        radius: Theme.radius
        color: "#cc0d141b"
        border.color: Theme.border
        height: 34
        width: toolRow.implicitWidth + 16

        Row {
            id: toolRow
            anchors.centerIn: parent
            spacing: 2

            component VoiceItem: ThemedMenuItem {
                property int voice
                checkable: true
                checked: root.talkVoice === voice
                onTriggered: { root.talkVoice = voice; Devices.setTalkVoice(root.talkRow, voice); }
            }
            component ToolButton: Rectangle {
                property string glyph: ""   // text label (HD/SD) when there is no icon
                property string icon: ""    // name under :/icons/ui (Material Symbols)
                property string tip: ""
                property bool active: false
                property bool enabledTool: true
                signal activated()
                width: 28; height: 28; radius: 4
                visible: enabledTool
                color: active ? Theme.accentDim : (hover.hovered ? Theme.surfaceAlt : "transparent")
                Text {
                    anchors.centerIn: parent
                    visible: parent.icon === ""
                    text: parent.glyph
                    color: parent.active ? Theme.text : Theme.textMuted
                    font.pixelSize: 14
                }
                IconImage {
                    anchors.centerIn: parent
                    visible: parent.icon !== ""
                    source: parent.icon !== "" ? "qrc:/icons/ui/" + parent.icon + ".png" : ""
                    sourceSize: Qt.size(18, 18)
                    color: parent.active || hover.hovered ? Theme.text : Theme.textMuted
                }
                HoverHandler { id: hover }
                ToolTip {
                    visible: hover.hovered && tip !== ""
                    delay: 500
                    x: (parent.width - width) / 2
                    y: -height - 8
                    contentItem: Text { text: tip; color: Theme.text; font.pixelSize: 11 }
                    background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                }
                // ReleaseWithinBounds takes an exclusive grab on press so the
                // full-pane MouseArea (click-to-select / pan) behind the video
                // can't steal the tap.
                TapHandler {
                    gesturePolicy: TapHandler.ReleaseWithinBounds
                    onTapped: parent.activated()
                }
            }

            // Quality: Fluent / (Balanced) / Clear. Balanced omitted until wired.
            ToolButton {
                // Grids of 4+ play the sub stream only (mainAllowed).
                enabledTool: root.mainAllowed || root.forceMain
                glyph: root.qualityMain ? "HD" : "SD"
                tip: root.qualityMain ? qsTr("Switch to Fluent (SD)") : qsTr("Switch to Clear (HD)")
                active: root.qualityMain
                onActivated: {
                    root.qualityMain = !root.qualityMain;
                    root.autoMain = false;
                    root.qualityChosen(root.qualityBig, root.qualityMain);
                }
            }
            // Dual-lens camera: how its two lenses are shown.
            ToolButton {
                id: lensButton
                icon: "lens-pip"; enabledTool: root.dualLens
                active: lensMenu.visible
                tip: qsTr("Lens layout")
                onActivated: lensMenu.popup(lensButton, 0, -lensMenu.implicitHeight - 6)
                ThemedMenu {
                    id: lensMenu
                    ThemedMenuItem {
                        text: qsTr("Picture in picture"); checkable: true
                        checked: root.dualMode === "pip"
                        onTriggered: root.dualModeChosen(root.deviceRow, "pip")
                    }
                    ThemedMenuItem {
                        text: qsTr("Side by side"); checkable: true
                        checked: root.dualMode === "side"
                        onTriggered: root.dualModeChosen(root.deviceRow, "side")
                    }
                    ThemedMenuItem {
                        visible: !root.inSavedLayout
                        height: visible ? implicitHeight : 0
                        text: qsTr("Separate panes"); checkable: true
                        checked: root.dualMode === "split"
                        onTriggered: root.dualModeChosen(root.deviceRow, "split")
                    }
                    ThemedMenuSeparator { visible: root.showsBoth && root.dualMode === "pip" }
                    ThemedMenuItem {
                        visible: root.showsBoth && root.dualMode === "pip"
                        height: visible ? implicitHeight : 0
                        text: qsTr("Swap lenses")
                        onTriggered: root.pipSwap = !root.pipSwap
                    }
                }
            }
            ToolButton {
                // The device snapshot is the camera's first lens: not offered
                // on a split-out second lens.
                icon: "snapshot"; enabledTool: root.fixedLens !== 1
                tip: qsTr("Save snapshot")
                onActivated: Devices.snapshot(root.deviceRow)
            }
            // Manual record: taps the displayed stream, no second connection.
            ToolButton {
                icon: "record"; active: player.recording
                tip: player.recording ? qsTr("Stop recording") : qsTr("Record video")
                onActivated: player.recording ? player.stopRecording() : player.startRecording()
            }
            // Listen: one camera at a time. Shown on every pane — the camera's
            // ability report doesn't say whether it has a mic, the stream does.
            ToolButton {
                icon: root.audioOn ? "volume-on" : "volume-off"; active: root.audioOn
                enabledTool: root.fixedLens !== 1 && !root.inSavedLayout
                tip: !root.audioOn ? qsTr("Listen")
                     : (player.state === StreamPlayer.Streaming && !player.hasAudio)
                       ? qsTr("No audio on this camera's stream — enable Audio in its Encoding settings")
                       : qsTr("Mute")
                onActivated: root.audioToggled(root.deviceRow)
            }
            ToolButton {
                icon: "zoom"; active: root.zoomed
                tip: root.zoomed ? qsTr("Reset zoom") : qsTr("Digital zoom (scroll to adjust)")
                onActivated: { if (root.zoomed) root.resetZoom(); else root.zoom = 2; }
            }
            ToolButton {
                icon: "ptz"; active: root.ptzOpen; enabledTool: root.capPtz
                tip: qsTr("PTZ controls")
                onActivated: { root.ptzOpen = !root.ptzOpen; if (root.ptzOpen) root.syncPtzLens(); }
            }
            ToolButton {
                icon: "pinpoint"; active: root.pinpoint; enabledTool: root.canPinpoint
                tip: root.pinpoint ? qsTr("Leave pinpoint")
                                   : qsTr("Pinpoint: click %1 to aim %2")
                                         .arg(root.lensName(root.pinpointLens)).arg(root.lensName(1 - root.pinpointLens))
                onActivated: { if (root.pinpoint) root.pinpointToggled(root.deviceRow, false); else root.requestPinpoint(); }
            }
            // Two-way talk: a tap starts it, another stops it. Only while
            // live is playing.
            ToolButton {
                icon: "talk"; active: root.talkActive
                enabledTool: root.capTalk && (root.talkActive || player.state === StreamPlayer.Streaming)
                tip: root.talkState === 1 ? qsTr("Starting two-way talk…")
                   : root.talkState === 2 ? qsTr("Talking — click to stop")
                   : root.talkError !== "" ? qsTr("Two-way talk: %1").arg(root.talkError)
                   : qsTr("Two-way talk")
                onActivated: {
                    if (root.talkActive) {
                        root.stopTalk();
                    } else {
                        root.talkError = "";
                        root.talkRow = root.deviceRow;
                        root.talkState = 1;
                        Devices.setTalk(root.deviceRow, true);
                    }
                }
            }
            // Microphone mute while talking (the doorbell call screen's mute).
            ToolButton {
                visible: root.talkState === 2
                icon: "mic-off"; active: root.talkMuted; enabledTool: true
                tip: root.talkMuted ? qsTr("Unmute microphone") : qsTr("Mute microphone")
                onActivated: { root.talkMuted = !root.talkMuted; Devices.setTalkMuted(root.talkRow, root.talkMuted); }
            }
            // Voice changer while talking, on doorbells and cameras that
            // report it. The sound is changed here, before it's sent.
            ToolButton {
                id: voiceButton
                visible: root.talkState === 2 && Devices.talkVoiceChanger(root.talkRow)
                icon: "voice"; enabledTool: true
                active: root.talkVoice !== 0 || voiceMenu.visible
                tip: qsTr("Change your voice")
                onActivated: voiceMenu.popup(voiceButton, 0, -voiceMenu.implicitHeight - 6)
                ThemedMenu {
                    id: voiceMenu
                    VoiceItem { voice: 0; text: qsTr("My own voice") }
                    VoiceItem { voice: 1; text: qsTr("Deep") }
                    VoiceItem { voice: 2; text: qsTr("Robot") }
                    VoiceItem { voice: 3; text: qsTr("Squeaky") }
                    VoiceItem { voice: 4; text: qsTr("Walkie-talkie") }
                    VoiceItem { voice: 5; text: qsTr("Cave") }
                }
            }
            ToolButton {
                icon: "siren"; enabledTool: root.capSiren
                tip: qsTr("Sound siren")
                // Baichuan cmd 263, one blast (DeviceManager::playDeviceAudio
                // "siren").
                onActivated: Devices.playDeviceAudio(root.deviceRow, "siren")
            }
            ToolButton {
                icon: "light"; active: root.lightOn; enabledTool: root.capLight
                tip: root.lightType === "floodlight"
                     ? (root.lightOn ? qsTr("Turn floodlight off") : qsTr("Turn floodlight on"))
                     : root.lightType === "spotlight"
                       ? (root.lightOn ? qsTr("Turn spotlight off") : qsTr("Turn spotlight on"))
                       : (root.lightOn ? qsTr("Turn light off") : qsTr("Turn light on"))
                onActivated: Devices.toggleLight(root.deviceRow)
            }
            // Pop out into a detached window (drag to another monitor).
            ToolButton {
                icon: "pop-out"; enabledTool: root.fixedLens !== 1 && !root.inSavedLayout
                tip: qsTr("Pop out to a window")
                onActivated: if (root.hasSource) root.popOut(root.deviceRow, root.label)
            }
            ToolButton {
                icon: "maximize"
                tip: root.forceMain ? qsTr("Restore grid") : qsTr("Maximize")
                onActivated: if (root.hasSource) root.toggleMaximize(root.slotId)
            }
        }
    }
}
