import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core
import "ZoomPan.js" as ZoomPan

// One cell of the synced playback grid: sub-stream FLV video for a single
// camera, its own recordings for the selected day, and an honest per-camera
// answer when the shared playhead sits where THIS camera has no footage. The
// page owns the playhead and drives every pane from one timeline; sync comes
// from asking each camera for the same wall-clock start time — the protocol
// has no cross-stream sync mechanism.
Rectangle {
    id: root
    color: Theme.paneBackground
    border.color: selected ? Theme.accent : Theme.border
    border.width: 1
    clip: true

    property int deviceRow: -1
    // The recording here is encrypted: the page asks for the code, then
    // calls replay().
    signal encryptedView(var info)
    readonly property bool encrypted: Object.keys(player.encryptInfo).length > 0
    function replay() { playAtSecs(playheadSecs, epochOf(playheadSecs)); }
    // Which lens of a dual-lens camera this pane plays: each lens has its own
    // cell. Lens 2 is the SUB stream group or a channel of its own, over
    // Baichuan only (no FLV for it).
    property int lens: 0
    property bool dualLens: false // set by the page, which follows the model
    property int paneIndex: -1     // cell in the playback grid
    // Manual per-camera view rotation (matches the live pane's).
    property int viewRotation: 0
    property string label: ""
    property bool selected: false
    // This camera's recordings for the selected day ({start,end,type} seconds).
    property var segments: []
    // Bound to the page's shared playhead — drives the "no footage" verdict.
    property real playheadSecs: 0

    signal clicked()
    // Double-click toggles maximize (the page owns which pane is maximized).
    signal doubleClicked()
    // The pane's hover combo picked a different camera; the page reassigns,
    // re-searches, and replays (the pane can't do that alone — the day's
    // segments and the union track live above it).
    signal cameraRequested(int row)
    // A camera was dropped onto this pane — from the sidebar or another pane.
    signal cameraDropped(int pane, int row)
    // The lens chip: show the other lens of this camera in this cell.
    signal lensRequested(int lens)

    // True while a drag hovers this pane.
    property bool dropTarget: false

    readonly property bool hasSource: deviceRow >= 0
    readonly property bool streaming: player.state === StreamPlayer.Streaming
    readonly property bool opening: player.state === StreamPlayer.Connecting

    // Privacy Mode in playback: recordings still play; Opening and failures
    // show as usual.
    property bool inPrivacy: false
    function refreshPrivacy() { inPrivacy = deviceRow >= 0 && Devices.privacyModeOn(deviceRow); }
    readonly property bool privacyCell: inPrivacy && hasSource && !streaming
                                        && player.state !== StreamPlayer.Connecting
                                        && player.state !== StreamPlayer.Error
    Connections {
        target: Devices
        function onPrivacyModeChanged(row) {
            if (row === root.deviceRow)
                root.refreshPrivacy();
        }
    }

    // ---- Maximized-pane HD ------------------------------------------------
    // Full-resolution main stream over native Baichuan, exactly like the
    // single-pane page's HD mode. The page enables the toggle only on the
    // maximized pane: the device allows just 2 concurrent main streams, and
    // DeviceManager's in-place-seek slot holds one playback session — one HD
    // pane at a time is the constraint, not a style choice.
    property bool showHdToggle: false
    property bool audioOn: false // this pane is the one being listened to
    property real speed: 1       // recorded-playback speed, set by the page
    property bool hdActive: false
    // HTTP-FLV is unavailable over HTTPS on some camera firmware (the server
    // closes the TLS connection on /flv). Once it fails, use Baichuan for the
    // sub stream instead of retrying FLV forever.
    property bool useBaichuan: false
    // Never for NVR channels: an NVR refuses FLV now and then while other panes
    // open (retryOnError rides that out), and it grants about one Baichuan
    // session, which every pane would then fight over for the rest of the run.
    function flvFallbackAllowed() {
        var c = Devices.cameraInfo(deviceRow);
        return !!c && c.kind !== "nvr" && lens === 0;
    }
    // Epoch at 00:00 of the selected day, so the pane can turn playhead
    // seconds into wall-clock time without reaching into the page.
    property real dayEpoch: 0

    function epochOf(sec) { return Math.floor(dayEpoch + sec); }
    // Playback by time V2 is told the spans to play: this camera's files.
    function _pushPlaybackFiles() {
        if (!hasSource)
            return;
        var out = [];
        for (var i = 0; i < segments.length; i++)
            out.push([Math.floor(dayEpoch + segments[i].start), Math.ceil(dayEpoch + segments[i].end)]);
        Devices.setPlaybackFiles(deviceRow, out);
    }
    onSegmentsChanged: _pushPlaybackFiles()
    onDayEpochChanged: _pushPlaybackFiles()

    function playBaichuan(sec) {
        if (!hasSource)
            return;
        player.loop = false;
        Devices.startBaichuanPlayback(deviceRow, epochOf(sec), player, false);
    }

    function playHd(sec) {
        // Seek the running Baichuan session in place when possible (no
        // reconnect); otherwise open one at this moment.
        if (!useBaichuan && streaming
                && Devices.seekBaichuanPlayback(deviceRow, epochOf(sec)))
            return;
        player.loop = false;
        Devices.startBaichuanPlayback(deviceRow, epochOf(sec), player, true);
    }

    function setHd(on) {
        if (hdActive === on)
            return;
        hdActive = on;
        // Mid-playback, carry the watched moment across the transport switch.
        if (streaming || player.state === StreamPlayer.Connecting) {
            // Lens 2 changes stream type in the same Baichuan transport: an
            // in-place seek would keep the old stream, so reopen.
            if (lens === 1) {
                _suppressResume = true;
                player.stop();
            }
            playAtSecs(playheadSecs, epochOf(playheadSecs));
        }
    }
    // Restoring the grid (or losing maximize any other way) drops back to the
    // sub stream — a grid cell must not keep holding a main-stream session.
    onShowHdToggleChanged: if (!showHdToggle && hdActive) setHd(false)

    function covered(sec) {
        for (var i = 0; i < segments.length; i++)
            if (sec >= segments[i].start && sec <= segments[i].end)
                return true;
        return false;
    }

    // The FLV endpoint streams ONE recording file per connection, and events
    // are separate files — continuous footage EOFs at every event boundary.
    // Reopen at the next second when footage continues past the playhead.
    property real _lastAutoResume: -10
    property bool _suppressResume: false
    property bool _tokenRefreshed: false // one new token per playback (see onStateChanged)
    Connections {
        target: Devices
        function onPlaybackTokenRefreshed(row, ok) {
            if (ok && row === root.deviceRow && player.authRejected)
                root.playAtSecs(root.playheadSecs, root.epochOf(root.playheadSecs));
        }
    }

    Connections {
        target: player
        function onStateChanged() {
            // FLV over HTTPS can fail before any packet arrives (firmware closes
            // /flv). Switch this pane to the native Baichuan sub stream once.
            // Not after a refused login: native would be refused the same
            // way, and the device remembers it (Devices.reportStreamAuthRejected).
            if (player.state === StreamPlayer.Streaming)
                root._tokenRefreshed = false;
            if (player.state === StreamPlayer.Error && player.authRejected && root.hasSource) {
                // FLV with the session token: a 401 means the token went
                // stale, not the password. Get a new one once and reopen.
                // Only a 401 on a URL with the username/password holds the host.
                if (player.source.indexOf("token=") >= 0) {
                    if (player.authKind === 1 && !root._tokenRefreshed) {
                        root._tokenRefreshed = true;
                        Devices.refreshPlaybackToken(root.deviceRow);
                    }
                    return;
                }
                Devices.reportStreamAuthRejected(root.deviceRow, player.authKind);
            }
            if (player.state === StreamPlayer.Error && !root.encrypted && !player.authRejected
                    && !root.hdActive && root.hasSource && !root.useBaichuan
                    && root.flvFallbackAllowed()) {
                root.useBaichuan = true;
                root.playBaichuan(root.playheadSecs);
                return;
            }
            if (player.state !== StreamPlayer.Stopped)
                return;
            // Deferred: stop() fires synchronously inside playAtSecs()'s own
            // stop-then-start; re-entering from here would double-start.
            Qt.callLater(function () {
                if (player.state !== StreamPlayer.Stopped || !root.visible
                    || !root.hasSource || root._suppressResume || root.encrypted)
                    return;
                if (!root._gotPicture && root._sdMissing()) {
                    root._recentSdMissing();
                    return;
                }
                if (!root.covered(root.playheadSecs + 1))
                    return;
                if (root.playheadSecs <= root._lastAutoResume + 2)
                    return;
                root._lastAutoResume = root.playheadSecs;
                root.playAtSecs(root.playheadSecs + 1, root.epochOf(root.playheadSecs + 1));
            });
        }
    }

    // Play this camera from the given moment (epoch = wall-clock seconds).
    // A gap is a normal outcome, not an error: stop and let the overlay say so.
    function playAtSecs(sec, epoch) {
        if (!hasSource)
            return;
        _suppressResume = false;
        noRecentSd = false;
        if (!covered(sec)) {
            player.stop();
            return;
        }
        if (lens === 1) {
            // externStream in HD when the device allows it (startBaichuan
            // falls back to mobileStream otherwise), else mobileStream.
            if (streaming && Devices.seekBaichuanPlayback(deviceRow, epoch, 1))
                return;
            player.loop = false;
            Devices.startBaichuanPlayback(deviceRow, epoch, player, hdActive, 1);
            return;
        }
        if (hdActive) {
            playHd(sec);
            return;
        }
        // Over Baichuan whenever the day's search was (as the single view
        // does: an NVR on HTTPS refuses /flv), and Auto Framing's tracking
        // stream plays only over Baichuan.
        if (Devices.playbackOverBaichuan(deviceRow) || Devices.playbackTrackStream(deviceRow, 0)) {
            if (streaming && Devices.seekBaichuanPlayback(deviceRow, epoch))
                return;
            player.loop = false;
            Devices.startBaichuanPlayback(deviceRow, epoch, player, false);
            return;
        }
        if (useBaichuan) {
            playBaichuan(sec);
            return;
        }
        var url = Devices.playbackUrl(deviceRow, epoch, false); // sub stream
        if (url.length === 0) {
            // Main-only footage (no sub file covers this moment): play it in HD.
            playHd(sec);
            return;
        }
        player.loop = false;
        player.expectedSize = Devices.declaredSize(deviceRow, false);
        player.source = url;
        player.start();
    }

    function stopPlayback() {
        _suppressResume = true; // an ordered stop must stay stopped
        player.stop();
    }

    // A pane that leaves the layout (loses its slot, or its page/grid hides)
    // must not keep a playback stream open on the connection-limited NVR.
    onVisibleChanged: if (!visible) { _suppressResume = true; player.stop(); }

    // Retry on connection error: NVRs are connection-limited and may
    // momentarily refuse a playback stream while others are opening.
    StreamPlayer { id: player; videoSink: video.videoSink; retryOnError: true
                   speed: root.speed
                   audioEnabled: root.audioOn && root.speed === 1 }
    // If FLV never gets past Connecting (some firmware accepts TLS and then
    // stalls), do not leave the pane spinning forever: fall back to Baichuan.
    Timer {
        interval: 12000
        repeat: false
        running: root.visible && root.hasSource && !root.hdActive
                 && !root.useBaichuan && player.state === StreamPlayer.Connecting
                 && root.flvFallbackAllowed()
        onTriggered: {
            root.useBaichuan = true;
            root.playBaichuan(root.playheadSecs);
        }
    }
    Component.onDestruction: player.stop()

    // ---- Video with digital zoom (same interaction as a live pane) --------
    property real zoom: 1.0
    property real panX: 0
    property real panY: 0

    Item {
        anchors.fill: parent
        anchors.margins: 1
        clip: true
        VideoOutput {
            SoftwarePicture { anchors.fill: parent }
            id: video
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
            visible: player.framesDecoded > 0 && !root.privacyCell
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
    }

    // Name + zoom badge (matches the live grid's).
    Rectangle {
        visible: root.hasSource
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

    EncryptedOverlay {
        anchors.fill: parent
        z: 5
        compact: true
        visible: root.encrypted
        onView: root.encryptedView(player.encryptInfo)
    }

    // No sub recording for a recent moment that has footage (see PlaybackPage):
    // the pane says so, as four main streams are more than a recorder sends.
    // Maximized, it plays HD.
    property bool noRecentSd: false
    Timer {
        property int frames: -1
        property int waited: 0
        interval: 500
        repeat: true
        running: root.visible && root.hasSource && !root.hdActive && root.lens === 0 && !root.encrypted
                 && !player.authRejected && (root.streaming || player.state === StreamPlayer.Connecting
                                             || player.state === StreamPlayer.Error)
        onRunningChanged: { frames = -1; waited = 0; }
        onTriggered: {
            if (player.framesDecoded !== frames) {
                frames = player.framesDecoded;
                waited = 0;
                root.noRecentSd = false;
                return;
            }
            waited += interval;
            if (waited >= 4000 && root._sdMissing())
                root._recentSdMissing();
        }
    }
    property bool _gotPicture: false // since the player last connected
    function _sdMissing() {
        return !hdActive && lens === 0 && !encrypted && !player.authRejected
            && Date.now() / 1000 - epochOf(playheadSecs) < 7200 && covered(playheadSecs + 2);
    }
    function _recentSdMissing() {
        if (!showHdToggle) {
            noRecentSd = true;
            return;
        }
        hdActive = true;
        _suppressResume = true;
        player.stop();
        playAtSecs(playheadSecs, epochOf(playheadSecs));
    }
    // Maximizing such a pane is what its text asks for.
    onNoRecentSdChanged: if (noRecentSd && showHdToggle) _recentSdMissing()
    Connections {
        target: root
        function onShowHdToggleChanged() {
            if (root.showHdToggle && root.noRecentSd)
                root._recentSdMissing();
        }
    }
    Connections {
        target: player
        function onFramesDecodedChanged() {
            if (player.framesDecoded > 0) {
                root._gotPicture = true;
                root.noRecentSd = false;
            }
        }
        function onStateChanged() {
            if (player.state === StreamPlayer.Connecting)
                root._gotPicture = false;
        }
    }

    // Per-camera state at the shared playhead.
    Column {
        anchors.centerIn: parent
        spacing: Theme.spacing
        visible: (!root.streaming || root.noRecentSd) && !root.privacyCell
        BusyIndicator {
            anchors.horizontalCenter: parent.horizontalCenter
            running: player.state === StreamPlayer.Connecting && !root.noRecentSd
            visible: running; width: 28; height: 28
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(implicitWidth, root.width - 20)
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: player.state === StreamPlayer.Error && !root.noRecentSd ? Theme.danger : Theme.textMuted
            font.pixelSize: 11
            text: {
                if (!root.hasSource) return qsTr("No camera");
                if (root.noRecentSd) return qsTr("The SD recording isn't ready yet. Maximize the camera to play it in HD.");
                if (player.state === StreamPlayer.Connecting) return qsTr("Connecting…");
                if (player.state === StreamPlayer.Error) return player.errorString;
                if (!root.covered(root.playheadSecs))
                    return qsTr("No footage at this time");
                return qsTr("Ready");
            }
        }
    }

    // ---- Drag and drop (mirrors the live grid) ----------------------------
    // Dropping re-points this cell; the page swaps if the camera is already
    // placed, so a drag can never silently knock a camera off the grid.
    DropArea {
        anchors.fill: parent
        keys: ["reolink/camera"]
        onEntered: (drag) => {
            root.dropTarget = !(drag.source && drag.source.sourcePane === root.paneIndex);
        }
        onExited: root.dropTarget = false
        onDropped: (drop) => {
            root.dropTarget = false;
            if (drop.source && drop.source.deviceRow >= 0)
                root.cameraDropped(root.paneIndex, drop.source.gridId !== undefined
                                                   ? drop.source.gridId : drop.source.deviceRow);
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

    // Drag ghost, parented to the window so the pane's clip can't cut it off.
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
        // The page's pane id: row, or 1000 + row for a second lens.
        property int gridId: root.lens === 1 ? 1000 + root.deviceRow : root.deviceRow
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

    // Quality toggle, maximized pane only.
    Rectangle {
        visible: root.showHdToggle
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.margins: 10
        width: 48
        height: 28
        radius: Theme.radius
        color: root.hdActive ? Theme.accent : (hdHover.hovered ? Theme.surfaceAlt : "#cc0d141b")
        border.color: root.hdActive ? Theme.accent : Theme.border
        z: 60
        Text {
            anchors.centerIn: parent
            text: root.hdActive ? qsTr("HD") : qsTr("SD")
            color: root.hdActive ? Theme.window : Theme.text
            font.pixelSize: 12
            font.bold: true
        }
        HoverHandler { id: hdHover }
        // ReleaseWithinBounds takes an exclusive grab on press so the pane's
        // own MouseArea can't read the tap as a click or a drag start.
        TapHandler {
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: root.setHd(!root.hdActive)
        }
        ToolTip {
            visible: hdHover.hovered
            delay: 500
            x: (parent.width - width) / 2
            y: -height - 8
            contentItem: Text {
                text: root.hdActive ? qsTr("Switch to SD (light scrubbing)")
                                    : qsTr("Switch to HD (full resolution)")
                color: Theme.text
                font.pixelSize: 11
            }
            background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
        }
    }

    HoverHandler { id: paneHover }
    MouseArea {
        anchors.fill: parent
        // Let the combo above receive its own clicks.
        z: -1

        property real pressX: 0
        property real pressY: 0
        property real lastX: 0
        property real lastY: 0
        property bool dragging: false
        // Zoomed in, dragging pans the image — the older and more frequent
        // gesture — so a pane can only be picked up at 1× (same rule as live).
        readonly property bool canDrag: root.hasSource && root.zoom <= 1.0

        // The zoomed footage always covers the area it had unzoomed (no panning
        // it off into empty space; zooming out reels it back in).
        function clampPan() {
            root.panX = ZoomPan.clampPan(root.panX, video.contentRect.width, root.zoom);
            root.panY = ZoomPan.clampPan(root.panY, video.contentRect.height, root.zoom);
        }
        // Zoom by `factor` around (x, y): the spot there stays where it is.
        function zoomAt(factor, x, y) {
            var c = mapFromItem(video.parent, video.x + video.width / 2, video.y + video.height / 2);
            var s = ZoomPan.zoomBy(root.zoom, root.panX, root.panY, factor, x - c.x, y - c.y,
                                   video.contentRect.width, video.contentRect.height);
            root.zoom = s.zoom;
            root.panX = s.panX;
            root.panY = s.panY;
        }

        onClicked: {
            if (dragging)      // the release that ended a drag isn't a click
                return;
            root.clicked();
        }
        onDoubleClicked: if (root.hasSource) root.doubleClicked()
        onPressed: (m) => {
            pressX = m.x; pressY = m.y;
            lastX = m.x; lastY = m.y;
            dragging = false;
        }
        onPositionChanged: (m) => {
            if (!(m.buttons & Qt.LeftButton))
                return;
            if (root.zoom > 1.0) {
                root.panX += (m.x - lastX);
                root.panY += (m.y - lastY);
                lastX = m.x; lastY = m.y;
                clampPan();
                return;
            }
            if (!canDrag)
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
            if (!root.hasSource)
                return;
            zoomAt(ZoomPan.wheelFactor(w.angleDelta.y), w.x, w.y);
        }
        // Touchpad (or touchscreen) pinch: zoom around the fingers.
        PinchHandler {
            target: null
            rotationAxis.enabled: false
            xAxis.enabled: false
            yAxis.enabled: false
            enabled: root.hasSource
            onScaleChanged: (delta) => parent.zoomAt(delta, centroid.position.x, centroid.position.y)
        }
    }

    // Hover camera selector, top-right — how a pane is re-pointed at another
    // camera (the playback grid has no sidebar drag).
    CameraComboBox {
        id: paneCombo
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 6
        width: Math.min(170, root.width - 12)
        implicitHeight: 26
        visible: paneHover.hovered || popup.visible
        onActivated: (index) => { if (index !== root.deviceRow) root.cameraRequested(index); }
    }
    // Lens chip under the camera selector, dual-lens cameras only: flips this
    // cell to the camera's other lens (the page swaps cells if that lens is
    // already on the grid).
    Rectangle {
        id: lensChip
        visible: root.dualLens && (paneHover.hovered || lensChipHover.hovered)
        anchors.top: paneCombo.bottom
        anchors.right: parent.right
        anchors.topMargin: 4
        anchors.rightMargin: 6
        width: Math.max(76, lensChipLabel.implicitWidth + 20)
        height: 26
        radius: Theme.radius
        z: 60
        color: root.lens === 1 ? Theme.accent : (lensChipHover.hovered ? Theme.surfaceAlt : "#cc0d141b")
        border.color: root.lens === 1 ? Theme.accent : Theme.border
        Text {
            id: lensChipLabel
            anchors.centerIn: parent
            text: root.dualLens ? Devices.lensName(root.deviceRow, root.lens) : ""
            color: root.lens === 1 ? Theme.window : Theme.text
            font.pixelSize: 11
        }
        HoverHandler { id: lensChipHover }
        TapHandler {
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: root.lensRequested(root.lens === 1 ? 0 : 1)
        }
        ToolTip {
            visible: lensChipHover.hovered
            delay: 500
            contentItem: Text {
                text: root.lens === 1 ? qsTr("Switch to camera 1 (lens 1)") : qsTr("Switch to camera 2 (lens 2)")
                color: Theme.text
                font.pixelSize: 11
            }
            background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
        }
    }
    // Imperative sync, not a binding: the ComboBox writes currentIndex itself on
    // user interaction, which would sever a declarative binding the first time.
    onDeviceRowChanged: {
        refreshPrivacy();
        useBaichuan = false; // the fallback was for the previous camera's firmware
        _pushPlaybackFiles();
        if (deviceRow >= 0)
            paneCombo.currentIndex = deviceRow;
    }
    Component.onCompleted: {
        if (deviceRow >= 0) paneCombo.currentIndex = deviceRow;
        refreshPrivacy();
    }
}
