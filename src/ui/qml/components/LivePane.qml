import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tints the toolbar icons
import QtQuick.Window
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// One cell of the live grid: video + name overlay + connection-state overlay +
// a hover floating toolbar and an optional PTZ joystick. Double-click toggles
// maximize (handled by the page). Digital zoom via wheel + drag.
Rectangle {
    id: root
    color: Theme.paneBackground
    border.color: selected ? Theme.accent : Theme.border
    border.width: 1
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
    // Battery camera (e.g. a battery doorbell bridged by an NVR): streaming it
    // keeps it awake, and a grid tile left open drained one in about two hours
    // (issue #39). Like the official app, it sleeps until clicked, and goes
    // back to sleep after batteryWakeMs.
    property bool capBattery: false
    property bool batteryAwake: false
    property int batteryWakeMs: 3 * 60 * 1000
    readonly property bool batterySleeping: capBattery && !batteryAwake && hasSource
    function wakeBattery() {
        batteryAwake = true;
        updateSource();
    }
    Timer {
        id: batterySleepTimer
        interval: root.batteryWakeMs
        running: root.capBattery && root.batteryAwake
        onTriggered: { root.batteryAwake = false; root.updateSource(); }
    }
    property bool talkActive: false
    // This pane's camera is the one being listened to (the page keeps it to
    // one at a time). HD then plays over RTSP main, which carries the audio
    // track; the native Baichuan path is video-only.
    property bool audioOn: false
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
    function seedQuality() {
        var saved = qualityFor ? qualityFor(forceMain) : undefined;
        qualityMain = saved !== undefined ? saved : forceMain;
    }
    property bool qualityMain: false
    readonly property bool effectiveMain: qualityMain
    onForceMainChanged: seedQuality()
    readonly property bool hasSource: deviceRow >= 0
    // What this pane is currently streaming: an RTSP URL, or "bc:<row>" for native
    // Baichuan HD live. HD (main) live goes over Baichuan because the NVR's RTSP
    // output for 8K duo main streams is itself corrupt (verified against raw
    // captures) — the official clients use Baichuan for live too. The grid's sub
    // streams stay RTSP (clean, and the NVR only allows ~1 Baichuan session).
    property string streamKey: ""
    property bool bcFallback: false // Baichuan slot busy → RTSP main for this round
    // SD (sub) live normally goes over RTSP. Cameras with RTSP switched off (it
    // is a per-device setting, off on some models/firmware) refuse port 554, and
    // the SD pane stayed dead while HD — over Baichuan — worked. After an RTSP
    // error the sub stream is taken over Baichuan instead, for this camera,
    // until the pane is pointed at another one.
    property bool subViaBc: false
    property bool rtspDelivered: false // this camera's RTSP has streamed in this pane
    function isBaichuanKey(k) { return k.startsWith("bc:") || k.startsWith("bcsub:"); }
    // RTSP failing on a standalone camera that is otherwise reachable means RTSP
    // is switched off. An offline camera fails RTSP too, but Baichuan can't
    // reach it either, so leave it on RTSP's backoff.
    function rtspOffWhileOnline() {
        var c = Devices.cameraInfo(deviceRow);
        return !!c && c.kind !== "nvr" && c.online === true;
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
        var want = deviceRow >= 0 && inLayout && (pageActive || keepInBackground) && !batterySleeping;
        var key = "";
        if (want) {
            if (Devices.transportAt(deviceRow) === "baichuan" && !bcFallback)
                key = "bc:" + deviceRow + ":" + (effectiveMain ? "main" : "sub");
            else if (effectiveMain && !bcFallback && !audioOn)
                key = "bc:" + deviceRow;
            else if (!effectiveMain && subViaBc)
                key = "bcsub:" + deviceRow;
            else
                key = Devices.liveUrl(deviceRow, effectiveMain);
        }
        // In the background keep only RTSP: a native (Baichuan) stream holds the
        // NVR's one media session, which Settings' own native reads need.
        if (!pageActive && isBaichuanKey(key))
            key = "";
        if (key === streamKey)
            return;
        streamKey = key;
        if (key === "") {
            player.stop();
        } else if (key.substring(0, 3) === "bc:") {
            player.loop = false;
            Devices.startBaichuanLive(root.deviceRow, player, effectiveMain);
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
            player.expectedSize = Devices.declaredSize(root.deviceRow, root.effectiveMain);
            player.source = key;
            player.start();
        }
    }
    // A pane pointed at a different camera must let the old one go now — its
    // session is wanted elsewhere (a swap hands it straight to another pane).
    onDeviceRowChanged: {
        bcFallback = false; subViaBc = false; rtspDelivered = false; threeD = false;
        batteryAwake = false; hadPicture = false;
        seedQuality(); releaseStream(); updateSource();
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
    onEffectiveMainChanged: { bcFallback = false; updateSource(); }
    onAudioOnChanged: updateSource()
    Component.onCompleted: { seedQuality(); updateSource(); }

    // The NVR grants only ~1 Baichuan session. If HD live can't get the slot,
    // fall back to RTSP main once (artifact-prone on 8K duos, but beats a dead
    // pane); the next SD/HD flip or camera change retries Baichuan.
    Connections {
        target: player
        function onStateChanged() {
            if (player.state === StreamPlayer.Error && Devices.transportAt(root.deviceRow) !== "baichuan"
                && !root.bcFallback
                && root.streamKey.substring(0, 3) === "bc:") {
                root.bcFallback = true;
                root.updateSource();
            } else if (player.state === StreamPlayer.Error && !root.subViaBc
                       && !root.effectiveMain && root.streamKey.startsWith("rtsp://")
                       && !root.rtspDelivered && root.rtspOffWhileOnline()) {
                // Only when RTSP never worked for this camera (switched off),
                // not on a glitch: live RTSP reports Error on every stall and
                // reconnect, and the switch is sticky. Never for NVR channels,
                // whose one Baichuan slot every SD pane would then fight over.
                root.subViaBc = true;
                root.updateSource();
            }
            if (player.state === StreamPlayer.Streaming && root.streamKey.startsWith("rtsp://"))
                root.rtspDelivered = true;
            // A Baichuan session is one-shot: when the device drops it, the
            // player just stops. Reconnect after a beat unless we stopped it
            // ourselves (releaseStream/updateSource clear or change streamKey
            // before stopping, and a restart leaves Stopped right away).
            if (player.state === StreamPlayer.Stopped && root.isBaichuanKey(root.streamKey))
                bcReconnect.restart();
            else
                bcReconnect.stop();
        }
    }

    Timer {
        id: bcReconnect
        interval: 3000
        onTriggered: {
            if (player.state !== StreamPlayer.Stopped || !root.isBaichuanKey(root.streamKey))
                return;
            root.streamKey = ""; // force updateSource() to open a fresh session
            root.updateSource();
        }
    }

    // Recompute when the backing device finishes priming / changes.
    Connections {
        target: Devices
        function onDataChanged(topLeft, bottomRight) {
            if (root.deviceRow >= topLeft.row && root.deviceRow <= bottomRight.row)
                root.updateSource();
        }
    }

    StreamPlayer {
        id: player
        videoSink: video.videoSink
        audioEnabled: root.audioOn && root.pageActive // silent behind another tab
        viewRotation: root.viewRotation // so Record video saves it upright
        background: !root.pageActive
        onStateChanged: if (state === StreamPlayer.Streaming) root.hadPicture = true
    }

    Component.onDestruction: player.stop()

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
        property int deviceRow: root.deviceRow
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

    Item {
        anchors.fill: parent
        anchors.margins: 1
        clip: true

        VideoOutput {
            id: video
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
            visible: player.state === StreamPlayer.Streaming || root.showingStale
            opacity: root.showingStale ? 0.45 : 1
            Behavior on opacity { NumberAnimation { duration: 200 } }
            orientation: root.viewRotation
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

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            drag.target: undefined
            property real lastX: 0
            property real lastY: 0

            // Keep the zoomed footage pinned to the viewport edges — panning must
            // not drag it off into empty space, and zooming out reels it back in.
            function clampPan() {
                var mx = Math.max(0, (video.contentRect.width * root.zoom - video.width) / 2);
                var my = Math.max(0, (video.contentRect.height * root.zoom - video.height) / 2);
                root.panX = Math.max(-mx, Math.min(mx, root.panX));
                root.panY = Math.max(-my, Math.min(my, root.panY));
            }
            // Drag state. A pane is picked up only when it isn't zoomed in —
            // while zoomed, dragging pans the image, which is the older and more
            // frequent gesture.
            property real pressX: 0
            property real pressY: 0
            property bool dragging: false
            readonly property bool canDrag: root.hasSource && root.zoom <= 1.0

            onClicked: {
                if (dragging)      // the release that ended a drag isn't a click
                    return;
                root.clicked(root.deviceRow);
            }
            onDoubleClicked: if (root.hasSource) root.toggleMaximize(root.deviceRow)
            onPressed: (m) => {
                lastX = m.x; lastY = m.y;
                pressX = m.x; pressY = m.y;
                dragging = false;
            }
            onPositionChanged: (m) => {
                if (root.zoom > 1.0 && (m.buttons & Qt.LeftButton)) {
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
                if (!root.capZoom && !root.hasSource) return;
                var z = root.zoom * (w.angleDelta.y > 0 ? 1.15 : 0.87);
                root.zoom = Math.max(1.0, Math.min(8.0, z));
                if (root.zoom <= 1.0) { root.panX = 0; root.panY = 0; }
                else clampPan();
            }
        }
    }

    // ---- Name + zoom badge -------------------------------------------------
    Rectangle {
        visible: root.hasSource && (player.state === StreamPlayer.Streaming || root.batterySleeping
                                    || root.showingStale)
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
            Text { text: root.label; color: "white"; font.pixelSize: 11 }
            Text {
                visible: root.zoom > 1.01
                text: root.zoom.toFixed(1) + "×"
                color: Theme.accent
                font.pixelSize: 11
            }
        }
    }

    // ---- Battery camera asleep ---------------------------------------------
    Column {
        anchors.centerIn: parent
        spacing: 6
        visible: root.batterySleeping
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
    Column {
        anchors.centerIn: parent
        spacing: Theme.spacing
        visible: player.state !== StreamPlayer.Streaming && !root.batterySleeping && !root.showingStale

        BusyIndicator {
            anchors.horizontalCenter: parent.horizontalCenter
            running: player.state === StreamPlayer.Connecting
            visible: running
            width: 32
            height: 32
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(implicitWidth, root.width - 20)
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: player.state === StreamPlayer.Error ? Theme.danger : Theme.textMuted
            font.pixelSize: 11
            text: {
                if (!root.hasSource) return qsTr("No camera");
                switch (player.state) {
                case StreamPlayer.Connecting: return qsTr("Connecting…");
                case StreamPlayer.Error: return player.errorString;
                case StreamPlayer.Stopped: return qsTr("Stopped");
                default: return "";
                }
            }
        }
    }

    // ---- PTZ: 3D positioning, keyboard, side panel ------------------------
    property bool ptzOpen: false
    property bool threeD: false // 3D positioning armed: the video steers the camera
    onPtzOpenChanged: {
        if (ptzOpen)
            root.forceActiveFocus();
        else
            threeD = false;
    }

    // While armed, the video is a pointer onto the scene, as in the official
    // app: a click centres that spot, a dragged box zooms into it, a double-
    // click zooms in around the point, and the wheel drives the lens. Points go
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

        // Frame fraction under (x, y); null outside the picture unless clamped.
        function frac(x, y, clamp) {
            const p = threeDArea.mapToItem(video, x, y);
            const cr = video.contentRect;
            if (cr.width <= 0 || cr.height <= 0)
                return null;
            let fx = (p.x - cr.x) / cr.width, fy = (p.y - cr.y) / cr.height;
            if (!clamp && (fx < 0 || fx > 1 || fy < 0 || fy > 1))
                return null;
            return Qt.point(Math.max(0, Math.min(1, fx)), Math.max(0, Math.min(1, fy)));
        }
        function send(left, top, w, h, atX, atY) {
            Devices.ptz3D(root.deviceRow, left, top, w, h,
                          ptzLoader.item ? ptzLoader.item.speed : 32, root.effectiveMain);
            clickRing.show(atX, atY);
        }
        onPressed: (m) => {
            root.forceActiveFocus();
            sx = m.x; sy = m.y; boxing = false;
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
            if (f) // the official app's double-tap: a 0.3 x 0.3 box around the point
                send(Math.max(0, Math.min(0.7, f.x - 0.15)), Math.max(0, Math.min(0.7, f.y - 0.15)),
                     0.3, 0.3, m.x, m.y);
        }
        onWheel: (w) => { if (ptzLoader.item) ptzLoader.item.nudgeZoom(w.angleDelta.y > 0 ? 2 : -2); }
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
    function ptzSpeed() { return ptzLoader.item ? ptzLoader.item.speed : 32; }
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
    Keys.onShortcutOverride: (e) => { e.accepted = root.ptzOpen && e.key === Qt.Key_Escape; }
    Keys.onPressed: (e) => {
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
            if (ptzLoader.item) ptzLoader.item.lensMoved();
        }
    }

    Loader {
        id: ptzLoader
        active: root.ptzOpen && root.capPtz
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.margins: 10
        anchors.bottomMargin: 52 // clear the floating toolbar
        sourceComponent: PtzPanel {
            deviceRow: root.deviceRow
            threeD: root.threeD
            threeDAvailable: root.viewRotation === 0
            onToggleThreeD: { root.threeD = !root.threeD; root.forceActiveFocus(); }
            onCloseRequested: root.ptzOpen = false
            // The camera keeps no preset pictures; save what the pane shows now.
            onCaptureThumbnail: (path) => video.grabToImage(function (result) {
                result.saveToFile(path);
                if (ptzLoader.item)
                    ptzLoader.item.thumbStamp++;
            }, Qt.size(320, 180))
        }
    }

    // ---- Floating toolbar (hover) -----------------------------------------
    HoverHandler { id: paneHover }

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
                glyph: root.qualityMain ? "HD" : "SD"
                tip: root.qualityMain ? qsTr("Switch to Fluent (SD)") : qsTr("Switch to Clear (HD)")
                active: root.qualityMain
                onActivated: {
                    root.qualityMain = !root.qualityMain;
                    root.qualityChosen(root.forceMain, root.qualityMain);
                }
            }
            ToolButton {
                icon: "snapshot"; enabledTool: true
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
                tip: !root.audioOn ? qsTr("Listen")
                     : (player.state === StreamPlayer.Streaming && !player.hasAudio)
                       ? qsTr("No audio on this camera's stream — enable Audio in its Encoding settings")
                       : qsTr("Mute")
                onActivated: root.audioToggled(root.deviceRow)
            }
            ToolButton {
                icon: "zoom"; active: root.zoom > 1.01
                tip: root.zoom > 1.01 ? qsTr("Reset zoom") : qsTr("Digital zoom (scroll to adjust)")
                onActivated: { if (root.zoom > 1.01) { root.zoom = 1; root.panX = 0; root.panY = 0; }
                               else root.zoom = 2; }
            }
            ToolButton {
                icon: "ptz"; active: root.ptzOpen; enabledTool: root.capPtz
                tip: qsTr("PTZ controls")
                onActivated: root.ptzOpen = !root.ptzOpen
            }
            // Two-way talk (push-to-hold). Baichuan talk path is the primary
            // transport (DESIGN §5.4) and wires in with the M12 protocol work;
            // this toggles the UI state and mic intent today.
            ToolButton {
                icon: "talk"; active: root.talkActive; enabledTool: root.capTalk
                tip: qsTr("Two-way talk (coming soon)")
                onActivated: root.talkActive = !root.talkActive
            }
            ToolButton {
                icon: "siren"; enabledTool: root.capSiren
                tip: qsTr("Sound siren")
                // AudioAlarmPlay takes its fields FLAT in param (verified on real
                // firmware — a Set*-style wrapped object gets rspCode -4 "param
                // error"). alarm_mode "times"/1 sounds a single blast.
                onActivated: Devices.applySetting(root.deviceRow, "AudioAlarmPlay",
                    { "alarm_mode": "times", "times": 1, "channel": Devices.channelOf(root.deviceRow) })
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
                icon: "pop-out"
                tip: qsTr("Pop out to a window")
                onActivated: if (root.hasSource) root.popOut(root.deviceRow, root.label)
            }
            ToolButton {
                icon: "maximize"
                tip: root.forceMain ? qsTr("Restore grid") : qsTr("Maximize")
                onActivated: if (root.hasSource) root.toggleMaximize(root.deviceRow)
            }
        }
    }
}
