import QtQuick
import QtQuick.Controls
import ReolinkApp
import ReolinkApp.Core
import "TimeText.js" as TimeText

// The timeline thumbnail: while the playhead is dragged, the cover of the
// file under it. A card 150 wide, as high as the image's ratio allows (capped
// at 16:9), 50 high when the device has no covers; 2 px white border, 8 px
// corners, black. Bottom left: the file's duration; top right: up to 5 event
// marks; bottom right: the encrypted mark. States: Empty (no file here),
// Loading (spinner), Ready (the GIF's frames, 1000 ms each, looping), Failed,
// Unsupported (blank), EncryptedUnavailable (the lock).
Rectangle {
    id: card

    property int row: -1
    property bool active: false
    property var file: null           // the source segment, or null (Empty)
    property var kinds: [] // The file's event kinds
    property var kindColors: Theme.kindColors
    property bool pageCoverSupported: false

    readonly property real maxAspect: 16 / 9
    property real aspect: maxAspect
    property string key: ""
    property string status: "Hidden"
    property var frames: []
    property int frameIndex: 0

    visible: active && status !== "Hidden"
    width: 150
    height: pageCoverSupported ? Math.round(150 / Math.min(aspect > 0 ? aspect : maxAspect, maxAspect)) : 50
    radius: 8
    color: "black"
    border.color: "white"
    border.width: 2
    clip: true

    function durationText(f) {
        return f ? TimeText.clock((Date.parse(f.fileEnd) - Date.parse(f.fileStart)) / 1000) : "";
    }

    function applyState() {
        var st = card.key !== "" ? Devices.playbackCoverState(card.key) : ({});
        if (st.locked) {
            card.status = "EncryptedUnavailable";
            card.frames = [];
            timeout.stop();
        } else if (st.frames && st.frames.length > 0) {
            card.frames = st.frames;
            card.frameIndex = 0;
            card.status = "Ready";
            timeout.stop();
        }
        return st;
    }

    // A new file under the playhead.
    function refresh() {
        if (!active) {
            status = "Hidden";
            key = "";
            frames = [];
            timeout.stop();
            return;
        }
        if (!file) {
            status = "Empty";
            key = "";
            frames = [];
            timeout.stop();
            return;
        }
        var k = Devices.playbackCoverKey(row, file);
        if (k === key && status !== "Empty" && status !== "Hidden")
            return;
        key = k;
        frames = [];
        if (!Devices.playbackCoverSupported(row, file)) {
            status = "Unsupported";
            timeout.stop();
            return;
        }
        var st = applyState();
        if (st.locked || (st.frames && st.frames.length > 0))
            return;
        status = "Loading";
        Devices.requestPlaybackCover(row, file);
        timeout.restart();
    }
    onActiveChanged: refresh()
    onFileChanged: refresh()

    Timer {
        id: timeout
        interval: 15000
        onTriggered: if (card.status === "Loading") card.status = "Failed"
    }
    Timer {
        interval: 1000
        repeat: true
        running: card.visible && card.status === "Ready" && card.frames.length > 1
        onTriggered: card.frameIndex = (card.frameIndex + 1) % card.frames.length
    }
    Connections {
        target: Devices
        function onPlaybackCoverDone(k, ok, locked) {
            if (k !== card.key || card.status !== "Loading")
                return;
            var st = card.applyState();
            if (!st.locked && !(st.frames && st.frames.length > 0))
                card.status = "Failed";
        }
    }

    Image {
        anchors.fill: parent
        anchors.margins: card.border.width
        visible: card.status === "Ready"
        source: card.status === "Ready" && card.frames.length > 0 ? card.frames[card.frameIndex] : ""
        fillMode: Image.PreserveAspectFit
        asynchronous: true
        cache: true
        onStatusChanged: if (status === Image.Ready && sourceSize.height > 0)
                             card.aspect = sourceSize.width / sourceSize.height
    }
    BusyIndicator {
        anchors.centerIn: parent
        width: 30; height: 30
        visible: running
        running: card.visible && card.status === "Loading"
    }
    Image {
        anchors.centerIn: parent
        width: 36; height: 36
        visible: card.status === "Failed"
        source: "qrc:/icons/ui/warning.png"
        fillMode: Image.PreserveAspectFit
    }
    Image {
        anchors.centerIn: parent
        width: 36; height: 36
        visible: card.status === "EncryptedUnavailable"
        source: "qrc:/icons/ui/lock.png"
        fillMode: Image.PreserveAspectFit
    }
    // Duration pill (17 high, 6 px padding, 11 sp).
    Rectangle {
        visible: card.status !== "Empty"
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.leftMargin: 6
        anchors.bottomMargin: 6
        height: 17
        radius: 8.5
        width: durationLabel.implicitWidth + 12
        color: Qt.rgba(0, 0, 0, 0.5)
        Text {
            id: durationLabel
            anchors.centerIn: parent
            text: card.durationText(card.file)
            color: "white"
            font.pixelSize: 11
        }
    }
    // Event marks (16 high, at most 5).
    Row {
        visible: card.status !== "Empty"
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: 6
        anchors.rightMargin: 6
        spacing: 2
        Repeater {
            model: (card.kinds || []).slice(0, 5)
            Rectangle {
                required property var modelData
                width: 16; height: 16; radius: 8
                color: card.kindColors[modelData] || Theme.textMuted
                border.color: Qt.rgba(0, 0, 0, 0.5)
            }
        }
    }
    // Encrypted mark (17 x 17, 2 px padding), not with the lock state.
    Rectangle {
        visible: !!(card.file && card.file.encrypted) && card.status !== "EncryptedUnavailable"
                 && card.status !== "Empty"
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.rightMargin: 6
        anchors.bottomMargin: 6
        width: 17; height: 17; radius: 4
        color: Qt.rgba(0, 0, 0, 0.5)
        Image {
            anchors.fill: parent
            anchors.margins: 2
            source: "qrc:/icons/ui/lock.png"
            fillMode: Image.PreserveAspectFit
        }
    }
}
