import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// Plays just the event, start to end, over playback by time V2 (DeviceManager
// setEventClip -> bcreplay::clipOpenXml), with the clip's own progress bar
// (00:00 .. its length), play / stop, seek, sound and Fluent / Clear. The
// picture, bar and cluster strip only: EventClipPlayerDialog wraps it in a
// dialog, and the Events page shows it inline on wide windows, so both use
// the same code and the same Devices calls.
//  - Play / stop = playOrStop: stop closes the stream, play reopens it at the
//    current progress. A seek while stopped starts playing there.
//  - The progress follows the frames; past the event's end the stream is
//    closed and the progress goes back to the start. No frame for 2 s while
//    playing closes it too.
//  - Sound off by default and kept; the stream Fluent (sub) by default and
//    kept.
//  - The marker at the event's offset only when one is given.
//  - A cross-camera cluster (showList): its events in the cluster's order,
//    from the first; moves to the next one at the clip's end or on the frame
//    timeout, not while the rest of the cluster is still being searched. Each
//    event's device name and length, a lock when encrypted, the playing one
//    highlighted; a click selects it.
//  - release() stops the stream and frees the device's event clip; the holder
//    calls it when it closes or hides, so only one player holds a row's clip
//    at a time.
ColumnLayout {
    id: ecp
    spacing: 0

    property int deviceRow: -1
    property string cameraName: ""
    property var event: ({})
    property real t0: 0         // event start / end, local POSIX seconds
    property real t1: 0
    property real cur: 0 // The progress
    property bool playing: false
    property int pointOffset: -1
    property var playlist: []   // cluster items (EventManager.clusterPlayback), [] for one event
    property int playIndex: 0
    property bool following: false
    property string trackId: ""
    // No frame for this long while playing closes the stream.
    property real _lastFrames: 0
    property real _lastFrameAt: 0

    // The holder's limits: the picture is 16:9 of the width but never
    // taller than this; the keys only while the holder says so.
    property real maxVideoHeight: Infinity
    property bool keysEnabled: false

    readonly property bool loaded: deviceRow >= 0
    // Everything under the picture (bar, cluster strip): the holder's
    // height minus this is room for the picture.
    readonly property real chromeHeight: controlBar.implicitHeight + 20
                                         + (eventList.visible ? eventList.Layout.preferredHeight + 10 : 0)
    readonly property real length: Math.max(1, t1 - t0)
    readonly property real progress: Math.max(0, Math.min(1, (cur - t0) / length))
    readonly property bool encrypted: Object.keys(player.encryptInfo).length > 0
    readonly property bool failed: (player.state === StreamPlayer.Error || _empty) && !encrypted
    // Seek, sound, stream and playback only while the stream is open or after
    // it was closed.
    readonly property bool barEnabled: !encrypted
        && (player.state === StreamPlayer.Streaming || (!playing && !failed))
    // Fluent only with a sub stream; the switch shows when both exist.
    property bool hasSub: true
    // A recorder can hold back the last hour's sub recording (it refuses the
    // clip, or sends nothing) while the main one plays. Such an event plays
    // Clear, once, without changing the kept choice.
    property bool _clearOnly: false
    readonly property bool _clear: prefs.stream === "CLEAR" || _clearOnly
    function _tryClear() {
        if (_clear || encrypted || player.authRejected || deviceRow < 0)
            return false;
        Logs.uiDebug("event clip: no sub recording at " + Math.floor(cur) + ", playing the main one");
        _clearOnly = true;
        player.stop();
        start_();
        return true;
    }
    property bool _gotPicture: false // since the stream was opened
    property bool _empty: false      // it ended without one
    // The stream ended by itself: refused, failed, or out of footage.
    function _streamEnded() {
        if (!playing || encrypted || player.authRejected
                || (player.state !== StreamPlayer.Error && player.state !== StreamPlayer.Stopped))
            return;
        if ((!_gotPicture || t1 - cur > 3) && _tryClear())
            return;
        if (player.state === StreamPlayer.Error)
            return;
        if (_gotPicture) {
            clipOver(t1 - cur <= 3);
            return;
        }
        _empty = true;
        playing = false;
    }
    Connections {
        target: player
        function onFramesDecodedChanged() {
            if (player.framesDecoded > 0)
                ecp._gotPicture = true;
        }
        // Deferred: stop() reports from inside our own stop-then-start.
        function onStateChanged() {
            if (player.state === StreamPlayer.Error || player.state === StreamPlayer.Stopped)
                Qt.callLater(ecp._streamEnded);
        }
    }

    Settings {
        id: prefs
        category: "eventLogPlayer"
        property bool sound: false
        property string stream: "FLUENT"
    }

    // One event; `at` (optional) starts it there instead of at its start.
    function show(row, ev, start, end, name, at) {
        release();
        playlist = [];
        playIndex = 0;
        following = false;
        trackId = "";
        load_(row, ev, start, end, name);
        if (at !== undefined && at > start && at < end)
            cur = at;
        start_();
    }
    // A cluster, from item `from` (optional, default the first).
    function showList(items, isFollowing, track, from) {
        release();
        playlist = items || [];
        following = isFollowing;
        trackId = track || "";
        if (playlist.length === 0)
            return;
        playItem(from !== undefined ? Math.max(0, Math.min(from, playlist.length - 1)) : 0);
    }
    // The whole cluster; the one playing stays.
    function updatePlaylist(items) {
        following = false;
        if (!items || items.length === 0)
            return;
        var key = playlist.length > playIndex ? playlist[playIndex].event.id + "|" + playlist[playIndex].start : "";
        var at = 0;
        for (var i = 0; i < items.length; ++i)
            if (items[i].event.id + "|" + items[i].start === key) { at = i; break; }
        playlist = items;
        playIndex = at;
    }
    function playItem(i) {
        if (i < 0 || i >= playlist.length)
            return;
        player.stop();
        playing = false;
        if (deviceRow >= 0)
            Devices.clearEventClip(deviceRow);
        playIndex = i;
        var it = playlist[i];
        load_(it.row, it.event, it.start, it.end, it.camera);
        start_();
    }
    // Where it is, to carry on in another player (see cue).
    function snapshot() {
        return { row: deviceRow, event: event, t0: t0, t1: t1, name: cameraName, cur: cur,
                 playlist: playlist, playIndex: playIndex, following: following, trackId: trackId };
    }
    // Load a snapshot paused at its progress: the clip is set up, the stream
    // opens on play.
    function cue(st) {
        release();
        playlist = st.playlist || [];
        playIndex = st.playIndex || 0;
        following = !!st.following;
        trackId = st.trackId || "";
        load_(st.row, st.event, st.t0, st.t1, st.name);
        if (st.cur > st.t0 && st.cur < st.t1)
            cur = st.cur;
    }
    // Stop and free the device's event clip (the dialog's onClosed).
    function release() {
        player.stop();
        playing = false;
        if (deviceRow >= 0)
            Devices.clearEventClip(deviceRow);
        deviceRow = -1;
    }
    // The clip's end or the frame timeout: the next event of a cluster,
    // else stop (and back to the start at the end).
    function clipOver(atEnd) {
        if (!following && playIndex + 1 < playlist.length) {
            playItem(playIndex + 1);
            return;
        }
        stop_();
        if (atEnd)
            cur = t0;
    }
    function load_(row, ev, start, end, name) {
        deviceRow = row;
        _clearOnly = false;
        _empty = false;
        event = ev || {};
        cameraName = name || "";
        t0 = start;
        t1 = end;
        cur = start;
        pointOffset = ev && ev.offset !== undefined ? Number(ev.offset) : -1;
        var ci = Devices.cameraInfo(row);
        hasSub = !ci || ci.capPreviewSubStream !== false;
        if (!hasSub)
            prefs.stream = "CLEAR"; // Keeps the first enabled one
        Devices.setEventClip(row, start, end, ev && ev.logicChn !== undefined ? ev.logicChn : 0);
    }
    function start_() {
        if (deviceRow < 0)
            return;
        player.loop = false;
        _lastFrames = player.framesDecoded;
        _lastFrameAt = Date.now();
        _gotPicture = false;
        _empty = false;
        Devices.startBaichuanPlayback(deviceRow, Math.floor(cur), player, _clear);
        playing = true;
    }
    function stop_() {
        player.stop();
        playing = false;
    }
    function playOrStop() { if (playing) stop_(); else start_(); }

    // Keyboard: Space plays / stops as the play button, Left / Right seek
    // 5 s as a drag of the progress bar would. Off while a button has focus.
    readonly property bool _keysFree: ecp.keysEnabled && ecp.loaded && !(ecp.Window.activeFocusItem
        && ecp.Window.activeFocusItem.Accessible.role === Accessible.Button)
    Shortcut {
        sequence: "Space"
        autoRepeat: false
        enabled: ecp._keysFree && !ecp.encrypted && !ecp.failed
        onActivated: ecp.playOrStop()
    }
    Shortcut {
        sequence: "Left"
        autoRepeat: false
        enabled: ecp._keysFree && ecp.barEnabled
        onActivated: ecp.seekTo((ecp.cur - ecp.t0 - 5) / ecp.length)
    }
    Shortcut {
        sequence: "Right"
        autoRepeat: false
        enabled: ecp._keysFree && ecp.barEnabled
        onActivated: ecp.seekTo((ecp.cur - ecp.t0 + 5) / ecp.length)
    }
    function seekTo(frac) {
        cur = t0 + Math.max(0, Math.min(1, frac)) * length;
        if (playing && player.state === StreamPlayer.Streaming
                && Devices.seekBaichuanPlayback(deviceRow, Math.floor(cur)))
            return;
        player.stop();
        start_();
    }
    function setStream(s) {
        if (prefs.stream === s && !_clearOnly)
            return;
        prefs.stream = s;
        _clearOnly = false;
        player.stop();
        start_();
    }
    function mmss(sec) {
        sec = Math.max(0, Math.round(sec));
        var m = Math.floor(sec / 60), s = sec % 60;
        return (m < 10 ? "0" : "") + m + ":" + (s < 10 ? "0" : "") + s;
    }

    // The progress from the playing frames, the end of the clip, the frame
    // timeout.
    Timer {
        interval: 250
        repeat: true
        running: ecp.visible && ecp.playing
        onTriggered: {
            if (player.framesDecoded !== ecp._lastFrames) {
                ecp._lastFrames = player.framesDecoded;
                ecp._lastFrameAt = Date.now();
            } else if (player.state === StreamPlayer.Streaming && player.framesDecoded > 0
                       && Date.now() - ecp._lastFrameAt > 2000) {
                // The sub recording ends inside the event: the rest in Clear.
                if (ecp.t1 - ecp.cur > 3 && ecp._tryClear())
                    return;
                ecp.clipOver(false);
                return;
            }
            if (Devices.baichuanPlaybackSeeking(ecp.deviceRow))
                return;
            var t = Devices.baichuanPlaybackTime(ecp.deviceRow);
            if (t > 0)
                ecp.cur = Math.max(ecp.t0, t);
            if (ecp.cur > ecp.t1)
                ecp.clipOver(true);
        }
    }

    // The picture: 16:9 of the width, capped by the holder's height limit
    // (then centred, black at the sides).
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: Math.max(Theme.clipMinVideoHeight,
                                         Math.min(width * 9 / 16, ecp.maxVideoHeight))
        color: "black"
        clip: true

        StreamPlayer {
            id: player
            videoSink: video.videoSink
            audioEnabled: prefs.sound
        }
        VideoOutput {
            SoftwarePicture { anchors.fill: parent }
            id: video
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
            visible: player.framesDecoded > 0 && !ecp.failed
        }
        BusyIndicator {
            anchors.centerIn: parent
            running: ecp.playing && player.state === StreamPlayer.Connecting
            visible: running
        }
        // The cell status texts.
        Column {
            anchors.centerIn: parent
            visible: ecp.failed
            spacing: 10
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("The recording didn't load. Try once more.")
                color: "white"; font.pixelSize: 13
            }
            ActionButton {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Retry")
                onClicked: { player.stop(); ecp.start_(); }
            }
        }
        EncryptedOverlay {
            anchors.fill: parent
            visible: ecp.encrypted
            onView: recordCode.ask(ecp.deviceRow, player.encryptInfo)
        }
        // A click on the picture plays / stops, as the play button.
        TapHandler {
            enabled: ecp.loaded && !ecp.encrypted && !ecp.failed
            onTapped: ecp.playOrStop()
        }
        Rectangle {
            anchors.centerIn: parent
            width: 56; height: 56; radius: 28
            color: "#80000000"
            visible: ecp.loaded && !ecp.playing && !ecp.encrypted && !ecp.failed
            Text { anchors.centerIn: parent; text: "▶"; color: "white"; font.pixelSize: 24 }
        }
    }

    RowLayout {
        id: controlBar
        Layout.fillWidth: true
        Layout.margins: 10
        spacing: 10
        // Nothing loaded (the Events pane before a pick): no bar to use.
        visible: ecp.loaded
        ToolButton {
            text: ecp.playing ? "⏸" : "▶"
            onClicked: ecp.playOrStop()
            ToolTip.visible: hovered
            ToolTip.text: ecp.playing ? qsTr("Stop") : qsTr("Play")
        }
        Item { Layout.fillWidth: true; visible: !ecp.barEnabled }
        Text {
            visible: ecp.barEnabled
            text: ecp.mmss(ecp.cur - ecp.t0) + " / " + ecp.mmss(ecp.t1 - ecp.t0)
            color: Theme.text; font.pixelSize: 12
            font.family: "monospace"
        }
        Item {
            Layout.fillWidth: true
            implicitHeight: 28
            visible: ecp.barEnabled
            Slider {
                id: seekBar
                anchors.fill: parent
                from: 0; to: 1
                value: ecp.progress
                onPressedChanged: {
                    if (pressed)
                        return;
                    ecp.seekTo(value);
                    value = Qt.binding(() => ecp.progress); // the drag broke it
                }
            }
            // Offset seconds into the event.
            Rectangle {
                visible: ecp.pointOffset >= 0
                width: 3; height: 12; radius: 1
                color: Theme.danger
                y: (parent.height - height) / 2
                x: seekBar.leftPadding + Math.min(1, ecp.pointOffset / ecp.length)
                   * (seekBar.availableWidth - width)
            }
        }
        ToolButton {
            visible: ecp.barEnabled
            icon.source: "qrc:/icons/ui/" + (prefs.sound ? "volume-on" : "volume-off") + ".png"
            icon.color: Theme.text
            icon.width: 20; icon.height: 20
            onClicked: prefs.sound = !prefs.sound
            ToolTip.visible: hovered
            ToolTip.text: prefs.sound ? qsTr("Sound on") : qsTr("Sound off")
        }
        AppComboBox {
            visible: ecp.barEnabled && ecp.hasSub
            implicitWidth: 110
            model: [qsTr("Fluent"), qsTr("Clear")]
            currentIndex: ecp._clear ? 1 : 0
            onActivated: (i) => ecp.setStream(i === 1 ? "CLEAR" : "FLUENT")
        }
    }
    ListView {
        id: eventList
        visible: ecp.playlist.length > 1
        Layout.fillWidth: true
        Layout.preferredHeight: 48
        Layout.leftMargin: 10
        Layout.rightMargin: 10
        Layout.bottomMargin: 10
        orientation: ListView.Horizontal
        spacing: 6
        clip: true
        model: ecp.playlist
        currentIndex: ecp.playIndex
        onCurrentIndexChanged: positionViewAtIndex(currentIndex, ListView.Contain)
        delegate: Rectangle {
            required property var modelData
            required property int index
            readonly property bool selected: index === ecp.playIndex
            width: 150
            height: 48
            radius: Theme.radius
            color: selected ? Theme.accentDim : (evHover.hovered ? Theme.surfaceAlt : Theme.surface)
            border.color: selected ? Theme.accent : Theme.border
            Column {
                anchors.fill: parent
                anchors.margins: 6
                spacing: 2
                Text {
                    width: parent.width
                    text: modelData.camera
                    color: Theme.text; font.pixelSize: 12
                    elide: Text.ElideRight
                }
                Text {
                    text: ecp.mmss(modelData.end - modelData.start)
                          + (modelData.event && modelData.event.encrypted ? "  🔒" : "")
                    color: Theme.textMuted; font.pixelSize: 11
                    font.family: "monospace"
                }
            }
            HoverHandler { id: evHover; cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: if (!parent.selected) ecp.playItem(parent.index) }
        }
    }

    RecordCodeDialog {
        id: recordCode
        onDecrypted: { player.stop(); ecp.start_(); }
    }
}
