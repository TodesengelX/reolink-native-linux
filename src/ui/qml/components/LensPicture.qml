import QtQuick
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// The camera picture behind an editor: a still for a camera with one
// picture, the shown lens live for one that is edited lens by lens (`lens`
// 0 or 1; there is no per-lens still). `aspect` follows the picture.
Item {
    id: pic
    property int deviceRow: -1
    property int lens: -1       // -1: the camera as a whole
    property bool busy: false   // the settings drawn on it still load
    property string path: ""
    property real aspect: 16 / 9
    readonly property bool liveFrame: lens >= 0 && player.state === StreamPlayer.Streaming && player.framesDecoded > 0
    clip: true

    function start() {
        stop();
        path = "";
        if (lens >= 0)
            Devices.startBaichuanLive(deviceRow, player, false, lens);
        else
            Devices.snapshot(deviceRow);
    }
    function stop() { player.stop(); }
    Component.onDestruction: stop()

    StreamPlayer { id: player; videoSink: video.videoSink }
    Connections {
        target: Devices
        function onSnapshotSaved(row, path) { if (row === pic.deviceRow && pic.lens < 0) pic.path = path; }
    }
    VideoOutput {
        SoftwarePicture { anchors.fill: parent }
        id: video
        anchors.fill: parent
        visible: pic.liveFrame // the sink keeps the other lens's last frame
        fillMode: VideoOutput.Stretch
        onSourceRectChanged: if (pic.lens >= 0 && sourceRect.width > 0 && sourceRect.height > 0)
                                 pic.aspect = sourceRect.width / sourceRect.height
    }
    Image {
        anchors.fill: parent
        visible: pic.lens < 0
        fillMode: Image.Stretch
        cache: false
        source: pic.path ? "file://" + pic.path : ""
        onStatusChanged: if (status === Image.Ready && sourceSize.width > 0)
                             pic.aspect = sourceSize.width / sourceSize.height
    }
    LoadingOverlay {
        busy: pic.busy || (pic.lens >= 0 ? !pic.liveFrame : pic.path === "")
        text: pic.busy ? qsTr("Loading…") : qsTr("Loading camera image…")
    }
}
