import QtQuick
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A small picture of a camera, for choosing one. A camera that is playing in
// Live View or a saved layout shows that picture and costs the device nothing;
// any other opens its sub stream while the preview is up, keyframes only. A
// sleeping battery camera isn't woken for it.
Item {
    id: root
    property string camera: "" // "hostId:channel", "" = none
    property var info: ({})
    property int row: -1
    property string openKey: ""
    property bool failed: false
    property bool overRtsp: false // the preview's own stream, now

    readonly property string blocked: camera === "" ? ""
        : row < 0 || !info.online ? qsTr("Offline")
        : info.capBattery && !shared.playing ? qsTr("Battery camera, not woken for a preview")
        : Devices.privacyModeOn(row) ? qsTr("Privacy Mode") : ""

    function find() {
        var p = camera.split(":");
        row = p.length === 2 ? Devices.rowOfHostChannel(Number(p[0]), Number(p[1])) : -1;
        info = row >= 0 ? Devices.cameraInfo(row) : ({});
        refresh();
    }
    function refresh() {
        var want = camera !== "" && blocked === "" && !shared.playing ? camera : "";
        if (want === "") {
            settle.stop();
            close();
        } else if (want !== openKey) {
            close();
            settle.restart();
        }
    }
    function close() {
        openKey = "";
        failed = false;
        player.stop();
    }
    onCameraChanged: find()
    Component.onCompleted: find()
    Connections {
        target: Devices
        enabled: root.camera !== ""
        function onDataChanged() { root.find(); }
        function onRowsInserted() { root.find(); }
        function onRowsRemoved() { root.find(); }
        function onModelReset() { root.find(); }
    }

    // Not for a camera passed over while choosing, or one Live View is about
    // to play anyway.
    Timer {
        id: settle
        interval: 500
        onTriggered: {
            if (root.row < 0 || shared.playing)
                return;
            root.openKey = root.camera;
            root.overRtsp = false;
            if (Devices.transportAt(root.row) === "baichuan") {
                Devices.startBaichuanLive(root.row, player, false);
                return;
            }
            var url = Devices.liveUrl(root.row, false);
            if (url === "") {
                root.failed = true;
                return;
            }
            root.overRtsp = true;
            player.source = url;
            player.start();
        }
    }
    StreamPlayer {
        id: player
        background: true // keyframes are enough
        videoSink: video.videoSink
        onStateChanged: {
            if (root.openKey === "")
                return;
            if (state === StreamPlayer.Streaming)
                root.failed = false;
            else if (state === StreamPlayer.Error && root.overRtsp && player.connectionRefused
                     && root.info.kind !== "stream") {
                root.overRtsp = false; // RTSP is switched off there: the native one
                Qt.callLater(() => {
                    if (root.openKey !== "" && root.row >= 0)
                        Devices.startBaichuanLive(root.row, player, false);
                });
            } else if (state === StreamPlayer.Error || state === StreamPlayer.Stopped) {
                root.failed = true;
                if (state === StreamPlayer.Error)
                    Qt.callLater(player.stop); // one try: it is only a preview
            }
        }
    }
    LivePreview {
        id: shared
        camera: root.camera
        videoSink: video.videoSink
        onPlayingChanged: root.refresh()
    }

    VideoOutput {
        id: video
        anchors.fill: parent
        fillMode: VideoOutput.PreserveAspectFit
        orientation: root.info.rotationOverride || 0
        visible: root.camera !== "" && (shared.playing || player.state === StreamPlayer.Streaming)
        SoftwarePicture { anchors.fill: parent }
    }
    Text {
        anchors.centerIn: parent
        width: parent.width - 12
        visible: root.camera !== "" && !video.visible && parent.height > 16
        text: root.blocked !== "" ? root.blocked : root.failed ? qsTr("No preview") : qsTr("Connecting…")
        color: Theme.textMuted
        font.pixelSize: 12
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
    }
}
