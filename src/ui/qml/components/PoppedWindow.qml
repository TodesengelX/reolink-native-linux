import QtQuick
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core
import "ZoomPan.js" as ZoomPan

// A detached live-view window for one camera — drag it to a second monitor for
// multi-screen viewing (DESIGN §6.2). Plays the main ("Clear") stream over
// native Baichuan — the NVR's RTSP output for 8K duo mains is corrupt (see
// LivePane) — falling back to RTSP main once if the Baichuan slot is busy.
// Closing stops the player and destroys the window; Esc closes.
Window {
    id: win
    // The camera, by host and channel: its model row moves when an NVR's
    // channel list is rebuilt or another host is removed, so the row is
    // looked up again whenever the model changes (deviceRow follows it).
    property real hostId: -1
    property int channel: -1
    property int deviceRow: -1
    property string label: ""
    // The privacy cell's Disable button: an admin goes to the device's
    // settings, others get a toast.
    signal settingsRequested(int row)
    signal toastRequested(string message)

    width: 960
    height: 540
    minimumWidth: 320
    minimumHeight: 180
    visible: true
    color: Theme.paneBackground
    title: label + " — Reolink Client"

    // Theme colours for any stock control that isn't one of ours, so it is
    // never drawn in the Basic style's light palette.
    palette {
        window: Theme.surface; windowText: Theme.text
        base: Theme.surfaceAlt; alternateBase: Theme.surface; text: Theme.text
        button: Theme.surfaceAlt; buttonText: Theme.text
        light: Theme.navActive; midlight: Theme.border; mid: Theme.border
        dark: Theme.accentDim; shadow: Theme.paneBackground
        highlight: Theme.accent; highlightedText: Theme.text; brightText: Theme.text
        placeholderText: Theme.textMuted; toolTipBase: Theme.surfaceAlt; toolTipText: Theme.text
        link: Theme.accent
        disabled.text: Theme.textMuted; disabled.windowText: Theme.textMuted
        disabled.buttonText: Theme.textMuted
    }

    // Digital zoom: wheel to zoom, drag to pan when zoomed (as in a live pane).
    property real zoom: 1.0
    property real panX: 0
    property real panY: 0

    Item {
        anchors.fill: parent
        clip: true

        VideoOutput {
            SoftwarePicture { anchors.fill: parent }
            id: video
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
            visible: player.state === StreamPlayer.Streaming
            transform: [
                Scale {
                    origin.x: video.width / 2
                    origin.y: video.height / 2
                    xScale: win.zoom
                    yScale: win.zoom
                },
                Translate { x: win.panX; y: win.panY }
            ]
        }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            property real lastX: 0
            property real lastY: 0
            cursorShape: win.zoom > 1.0 ? Qt.OpenHandCursor : Qt.ArrowCursor
            // The zoomed footage always covers the area it had unzoomed (no panning
            // it off into empty space; zooming out reels it back in).
            function clampPan() {
                win.panX = ZoomPan.clampPan(win.panX, video.contentRect.width, win.zoom);
                win.panY = ZoomPan.clampPan(win.panY, video.contentRect.height, win.zoom);
            }
            // Zoom by `factor` around (x, y): the spot there stays where it is.
            function zoomAt(factor, x, y) {
                var c = mapFromItem(video.parent, video.x + video.width / 2, video.y + video.height / 2);
                var s = ZoomPan.zoomBy(win.zoom, win.panX, win.panY, factor, x - c.x, y - c.y,
                                       video.contentRect.width, video.contentRect.height);
                win.zoom = s.zoom;
                win.panX = s.panX;
                win.panY = s.panY;
            }
            onPressed: (m) => { lastX = m.x; lastY = m.y; }
            onPositionChanged: (m) => {
                if (win.zoom > 1.0 && (m.buttons & Qt.LeftButton)) {
                    win.panX += (m.x - lastX);
                    win.panY += (m.y - lastY);
                    lastX = m.x; lastY = m.y;
                    clampPan();
                }
            }
            onWheel: (w) => {
                zoomAt(ZoomPan.wheelFactor(w.angleDelta.y), w.x, w.y);
            }
            // Touchpad (or touchscreen) pinch: zoom around the fingers.
            PinchHandler {
                target: null
                rotationAxis.enabled: false
                xAxis.enabled: false
                yAxis.enabled: false
                onScaleChanged: (delta) => parent.zoomAt(delta, centroid.position.x, centroid.position.y)
            }
        }
    }
    // Minimized or otherwise out of sight: stay connected, stop drawing.
    WindowExposure { id: exposure; target: win }
    StreamPlayer {
        id: player
        videoSink: video.videoSink
        hidden: !exposure.exposed
    }

    // The row of this window's camera now, or -1 when it is gone.
    function resolveRow() {
        var r = Devices.rowOfHostChannel(win.hostId, win.channel);
        if (r < 0)
            return -1;
        var info = Devices.cameraInfo(r);
        return info.hostId === win.hostId && info.channel === win.channel ? r : -1;
    }
    function followRow() {
        if (win.closed)
            return;
        var r = resolveRow();
        if (r !== win.deviceRow)
            win.deviceRow = r;
        // The camera left the list (its host was removed, or the NVR no
        // longer has the channel): nothing to show any more.
        if (r < 0) {
            win.close();
            return;
        }
        // Back after an NVR rebuild dropped the watch (onRowsAboutToBeRemoved).
        if (!win.privacyWatched) {
            win.privacyWatched = true;
            Devices.watchPrivacyMode(r, true);
        }
    }
    Connections {
        target: Devices
        // An NVR rebuild removes then inserts its rows in one go; countChanged
        // comes after both, so the camera is looked up once it is back.
        function onCountChanged() { win.followRow(); }
        function onModelReset() { Qt.callLater(win.followRow); }
        function onRowsRemoved() { Qt.callLater(win.followRow); }
        // The privacy watch is counted by the host and channel of a row, so
        // it has to be dropped while the camera's row still exists; it is
        // taken again if the camera comes back (followRow).
        function onRowsAboutToBeRemoved(parent, first, last) {
            if (win.deviceRow >= first && win.deviceRow <= last)
                win.unwatchPrivacy();
        }
        function onModelAboutToBeReset() { win.unwatchPrivacy(); }
    }
    property bool bcFallback: false // Baichuan slot busy -> RTSP main this round
    // Privacy Mode (as LivePane): no stream while the camera is in it; this
    // window listens for the camera's cmd-623 pushes and starts again when
    // it goes off.
    property bool inPrivacy: deviceRow >= 0 && Devices.privacyModeOn(deviceRow)
    // The watch is counted per host and channel (Devices looks them up from
    // the row at the time), so it is dropped through the camera's current row.
    property bool privacyWatched: false
    function unwatchPrivacy() {
        if (privacyWatched && deviceRow >= 0)
            Devices.watchPrivacyMode(deviceRow, false);
        privacyWatched = false;
    }
    Connections {
        target: Devices
        function onPrivacyModeChanged(row) {
            if (row !== win.deviceRow || win.closed)
                return;
            var on = Devices.privacyModeOn(row);
            if (on === win.inPrivacy)
                return;
            win.inPrivacy = on;
            if (on) { bcReconnect.stop(); player.stop(); }
            else win.startStream();
        }
    }
    Component.onDestruction: unwatchPrivacy()
    // A refused login, as in LivePane: Devices remembers it per host, and
    // nothing here logs in again until a login is accepted.
    property int hostAuth: 0
    readonly property int authKind: player.authKind !== 0 ? player.authKind : hostAuth
    function refreshHostAuth() {
        hostAuth = deviceRow >= 0 ? Devices.streamAuthState(deviceRow) : 0;
    }
    Connections {
        target: Devices
        function onLoginAccepted(hostId) {
            if (win.closed || win.deviceRow < 0 || Devices.cameraInfo(win.deviceRow).hostId !== hostId)
                return;
            var blocked = win.authKind !== 0;
            win.refreshHostAuth();
            if (blocked) {
                win.bcFallback = false;
                win.startStream();
            }
        }
        function onDataChanged(topLeft, bottomRight) {
            if (win.deviceRow >= topLeft.row && win.deviceRow <= bottomRight.row)
                win.refreshHostAuth();
        }
    }
    Connections {
        target: player
        function onAuthRejectedChanged() {
            if (player.authRejected && win.deviceRow >= 0)
                Devices.reportStreamAuthRejected(win.deviceRow, player.authKind);
        }
    }
    function startStream() {
        if (win.deviceRow < 0 || win.inPrivacy)
            return;
        refreshHostAuth();
        if (hostAuth !== 0)
            return; // the device refused this login: don't log in again
        // A plain URL entry has no native stream: its URL is the stream.
        if (!bcFallback && Devices.cameraInfo(win.deviceRow).kind !== "stream") {
            player.loop = false;
            Devices.startBaichuanLive(win.deviceRow, player, true);
            return;
        }
        var url = Devices.liveUrl(win.deviceRow, true); // degraded: RTSP main
        if (url.length > 0) {
            player.expectedSize = Devices.declaredSize(win.deviceRow, true); // main
            player.source = url;
            player.start();
        }
    }
    Component.onCompleted: {
        deviceRow = resolveRow();
        if (deviceRow >= 0) {
            privacyWatched = true;
            Devices.watchPrivacyMode(deviceRow, true);
        }
        startStream();
    }
    Connections {
        target: player
        function onStateChanged() {
            // Not after a rejected login: RTSP would be refused the same way.
            if (player.state === StreamPlayer.Error && !player.authRejected
                && Devices.transportAt(win.deviceRow) !== "baichuan" && !win.bcFallback) {
                win.bcFallback = true;
                win.startStream();
            }
            // The device dropped the one-shot Baichuan session: reconnect after
            // a beat (startStream's own stop/start leaves Stopped immediately).
            if (player.state === StreamPlayer.Stopped && !win.bcFallback && !win.closed && !win.inPrivacy)
                bcReconnect.restart();
            else
                bcReconnect.stop();
        }
    }
    Timer {
        id: bcReconnect
        interval: 3000
        onTriggered: {
            if (player.state === StreamPlayer.Stopped && !win.bcFallback && !win.closed)
                win.startStream();
        }
    }
    property bool closed: false
    // A closed pop-out is destroyed, not just hidden: its scene graph, player
    // and model connections would otherwise live on until the app quits.
    onClosing: {
        win.closed = true;
        bcReconnect.stop();
        player.stop();
        unwatchPrivacy();
        Qt.callLater(win.destroy);
    }

    StreamStatus {
        anchors.centerIn: parent
        width: Math.min(win.width - 24, Theme.paneStatusMaxWidth)
        visible: player.state !== StreamPlayer.Streaming && !win.inPrivacy
        readonly property bool failed: win.authKind !== 0 || player.state === StreamPlayer.Error
        compact: win.height < Theme.paneStatusCompactHeight
        busy: !failed
        isError: failed
        authKind: win.authKind
        headline: player.state === StreamPlayer.Error ? player.errorString : qsTr("Connecting…")
        detail: win.authKind !== 0 && player.state === StreamPlayer.Error ? player.errorString : ""
        retryVisible: failed
        onRetryClicked: {
            if (win.hostAuth !== 0) {
                Devices.reconnect(win.deviceRow); // reopens on loginAccepted
                return;
            }
            // Only this stream was refused (a plain URL entry, or an
            // RTSP/HTTP 403), or it failed otherwise: open it once more.
            win.bcFallback = false;
            Devices.resetStreamLogin(win.deviceRow);
            win.startStream();
        }
    }

    // Picture, state text and the Disable button.
    Column {
        anchors.centerIn: parent
        spacing: 8
        visible: win.inPrivacy
        IconImage {
            anchors.horizontalCenter: parent.horizontalCenter
            source: "qrc:/icons/ui/lock.png"
            sourceSize: Qt.size(28, 28)
            color: Theme.textMuted
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Privacy Mode")
            color: Theme.textMuted
            font.pixelSize: 13
        }
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: popDisableTxt.implicitWidth + 24; height: 28; radius: Theme.radius
            color: popDisableHover.hovered ? Theme.surfaceAlt : Theme.surface
            border.color: Theme.border
            Text { id: popDisableTxt; anchors.centerIn: parent
                   text: qsTr("Disable")
                   color: Theme.text; font.pixelSize: 12 }
            HoverHandler { id: popDisableHover; cursorShape: Qt.PointingHandCursor }
            TapHandler {
                onTapped: {
                    if (Devices.cameraInfo(win.deviceRow).isAdmin === true)
                        win.settingsRequested(win.deviceRow);
                    else
                        win.toastRequested(qsTr("Only the device's owner can turn this off."));
                }
            }
        }
    }

    Rectangle { // name overlay
        visible: player.state === StreamPlayer.Streaming
        anchors.top: parent.top; anchors.left: parent.left; anchors.margins: 8
        radius: 3; color: "#80000000"
        width: nmRow.implicitWidth + 12; height: nmRow.implicitHeight + 6
        Row {
            id: nmRow; anchors.centerIn: parent; spacing: 6
            Text { text: win.label; color: "white"; font.pixelSize: 12 }
            Text {
                visible: win.zoom > 1.01
                text: win.zoom.toFixed(1) + "×"
                color: Theme.accent; font.pixelSize: 12
            }
        }
    }

    // Only while this window has the keyboard: the other windows have these
    // keys too, and Qt runs none of them when several match.
    Shortcut { sequence: "Escape"; enabled: App.focusWindow === win; onActivated: win.close() }
    Shortcut { sequences: [StandardKey.Close]; enabled: App.focusWindow === win; onActivated: win.close() }
}
