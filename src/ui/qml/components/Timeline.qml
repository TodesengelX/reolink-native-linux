import QtQuick
import QtQuick.Controls
import ReolinkApp
import ReolinkApp.Core
import "TimeText.js" as TimeText

// 24-hour recording timeline: two-tone segments (grey = timer/continuous,
// blue = alarm/AI), time ticks that refine as you zoom, a draggable playhead,
// and click-to-seek.
// Segments are {start,end,type,name} with start/end in seconds into the day.
// Interactions: wheel zooms at the cursor; when zoomed, dragging the track pans
// the view (Shift+wheel / horizontal scroll pan too); dragging the playhead
// scrubs it; a plain click seeks. A click in a gap near a recording snaps to
// that recording's start, since at day zoom a short clip is barely a pixel wide.
// The bars, markers, tick lines and camera lanes are one C++ item
// (TimelineTrack, one scene-graph node), so a pan or zoom only refills what is
// in view; the QML here is the interaction, labels, playhead and overlays.
Rectangle {
    id: root
    // The scrub track keeps a fixed height; per-camera lanes extend the widget
    // downwards, so adding cameras never shrinks the thing you actually drag.
    readonly property real trackHeight: 64
    readonly property real laneHeight: 7
    readonly property real laneGap: 3
    readonly property real lanesHeight:
        lanes.length > 0 ? lanes.length * (laneHeight + laneGap) + 5 : 0
    // Implicit, not height: the page's ColumnLayout sizes by implicit height,
    // and with a plain height the lanes were laid out but clipped away.
    implicitHeight: trackHeight + lanesHeight
    color: Theme.surface
    border.color: Theme.border
    radius: Theme.radius
    clip: true

    property real duration: 86400        // seconds shown (a full day)
    property real position: 0            // playhead, seconds
    property var segments: []
    // One entry per camera in the grid: { name, segments }. The main track shows
    // the union of these, so you can scrub to anything visible in the grid; the
    // lanes show which camera actually has footage where, because a union alone
    // can't tell you that half the panes will be blank at a given moment.
    property var lanes: []
    property real zoom: 1.0              // 1 = whole day; >1 zooms in
    property real viewStart: 0           // left edge, seconds
    readonly property real maxZoom: 288  // a 5-minute window, for following one movement

    // Multi-day window: the loaded days as one strip, in seconds from the
    // shown day's midnight (earlier days negative). Panning stops at the
    // loaded range's edges; pushing past one asks for the neighbouring day
    // (once per direction per gesture). Zooming out can show the whole range.
    property real rangeStart: 0
    property real rangeEnd: duration
    readonly property real minZoom: Math.min(1, duration / Math.max(1, rangeEnd - rangeStart))
    property var otherSegments: []   // the other loaded days' recordings
    property var otherEvents: []     // and their detection markers
    property var dayMarks: []        // [{ sec, label }] at each loaded midnight
    property var emptyDays: []       // [{ start, end }] loaded days without footage
    property int loadingDirs: 0      // 1 = the previous day is loading, 2 = the next
    property bool searching: false   // the shown day's own search is still running
    // Clock text for a second of the strip (the page knows the real dates;
    // DST days are 23 or 25 hours). Null = seconds into a 24-hour day.
    property var labelFn: null
    signal adjacentDayRequested(int direction)
    property int _requestedDir: 0
    function requestAdjacent(dir) {
        if (dir === 0) { _requestedDir = 0; return; }
        if (_requestedDir === dir)
            return;
        _requestedDir = dir;
        adjacentDayRequested(dir);
    }
    // The shown day's playable files when they differ from its recordings;
    // null = the recordings themselves.
    property var playable: null
    readonly property var allSegments: {
        var own = playable !== null ? playable : segments;
        return otherSegments.length > 0 ? own.concat(otherSegments) : own;
    }

    // Zoom to `z` with `sec` in the middle, as far as the day's edges allow.
    function centerOn(sec, z) {
        zoom = Math.max(minZoom, Math.min(maxZoom, z));
        viewStart = Math.max(rangeStart, Math.min(rangeEnd - visibleSpan, sec - visibleSpan / 2));
    }

    // Scroll (keeping the zoom) so `sec` is in view, centred, when it isn't.
    function reveal(sec) {
        if (sec < viewStart || sec > viewStart + visibleSpan)
            centerOn(sec, zoom);
    }

    // seek fires continuously while pressing/dragging (move the playhead);
    // commit fires once on release (start playback there).
    // The playhead is being dragged (the timeline thumbnail shows meanwhile).
    readonly property bool scrubbing: track.pressed && track.mode === 1
    signal seek(real seconds)
    signal commit(real seconds)

    // Range selection for exporting a clip. While `selecting`, a press-drag on
    // the track marks [selStart, selEnd] instead of seeking, and the shaded
    // range's edges can be dragged. -1 = nothing selected.
    property bool selecting: false
    property real selStart: -1
    property real selEnd: -1
    readonly property bool hasSelection: selStart >= 0 && selEnd > selStart

    readonly property real visibleSpan: duration / zoom
    readonly property real pxPerSec: width / visibleSpan
    function xForSec(sec) { return (sec - viewStart) / visibleSpan * width; }
    function secForX(x) { return viewStart + x / width * visibleSpan; }

    // How far (in pixels) a click may land from a recording and still snap to it.
    property real snapPx: 18

    // The recording a click at `sec` should play: the one containing it, else
    // the nearest one within `toleranceSec` (an upcoming one wins a tie).
    // Returns the segment or null.
    function segmentNear(sec, toleranceSec) {
        var s = bars.segmentNear(sec, toleranceSec);
        return s === undefined ? null : s;
    }
    // Where a click at `sec` starts playback: inside a recording, right there;
    // in a gap near one, at that recording's start; elsewhere, unchanged.
    function snapSec(sec) {
        var s = segmentNear(sec, snapPx / width * visibleSpan);
        return s && !(sec >= s.start && sec <= s.end) ? s.start : sec;
    }
    function inDay(sec) { return ((sec % 86400) + 86400) % 86400; }
    function fullClock(sec) { return labelFn ? labelFn(sec, true) : TimeText.dayTime(inDay(sec)); }
    function clock(sec) {
        var close = zoom > 4;
        return labelFn ? labelFn(sec, close) : TimeText.dayTime(inDay(sec), close);
    }
    // The recording under the pointer's snap reach, for the hover highlight.
    // Reads allSegments so it is worked out again when the data change.
    readonly property var hoverSegment: {
        void allSegments;
        return hover.hovered ? segmentNear(secForX(hover.point.position.x), snapPx / width * visibleSpan) : null;
    }

    // Detection markers: one bar per detection, spanning it, coloured by kind,
    // in a strip above the recordings. events: [{ start, end, kinds: [...],
    // animals }] (seconds into the day; kinds are the playback filter types,
    // bcrecording::alarmKind). The page's event filter decides which show
    // (passes) and which of a marker's kinds it is drawn as (colorKind).
    property var events: []
    property var passes: null      // function(event) -> bool; null = all
    property var colorKind: null   // function(kinds) -> kind
    readonly property var kindColors: Theme.kindColors
    // A detection that is both motion and a person reads as a person.
    readonly property var kindOrder: ["people", "vehicle", "nonmotor", "animal", "visitor", "visitorAnswered",
        "visitorNotAnswered", "lmsg", "unlock", "package", "crossline", "intrusion", "loitering", "legacy",
        "loss", "tamper", "cry", "other", "md", "extra"]
    function shownKind(ev) {
        if (root.passes && !root.passes(ev))
            return "";
        var kinds = ev.kinds || [];
        if (root.colorKind)
            return root.colorKind(kinds);
        for (var i = 0; i < kindOrder.length; i++)
            if (kinds.indexOf(kindOrder[i]) >= 0)
                return kindOrder[i];
        return "";
    }
    // A detection as the track draws it: its span and colour, or no colour
    // when the filter hides it. Worked out when the data or the filter
    // change, never per pan.
    function drawnEvent(ev) {
        var k = shownKind(ev);
        return { start: ev.start, end: ev.end, color: k !== "" ? kindColors[k] : "transparent" };
    }
    readonly property var allEvents: otherEvents.length > 0 ? events.concat(otherEvents) : events

    // Recordings, detection markers, tick lines and per-camera lanes.
    TimelineTrack {
        id: bars
        anchors.fill: parent
        segments: root.allSegments
        events: root.allEvents.map(root.drawnEvent)
        lanes: root.lanes.map(function (l) {
            return { segments: l.segments, events: (l.events || []).map(root.drawnEvent) };
        })
        viewStart: root.viewStart
        visibleSpan: root.visibleSpan
        tickStep: root.tickStep
        rangeEnd: root.rangeEnd
        trackHeight: root.trackHeight
        laneHeight: root.laneHeight
        laneGap: root.laneGap
        alarmColor: Theme.accent
        continuousColor: Theme.recordingContinuous
        tickColor: Theme.border
        laneBackColor: Theme.border
    }

    Repeater {
        model: root.emptyDays
        Text {
            required property var modelData
            readonly property real x0: Math.max(0, root.xForSec(modelData.start))
            readonly property real x1: Math.min(root.width, root.xForSec(modelData.end))
            visible: x1 - x0 > implicitWidth + 8
            x: x0 + (x1 - x0 - implicitWidth) / 2
            y: (root.trackHeight - implicitHeight) / 2
            text: qsTr("No footage for this date")
            color: Theme.textMuted
            font.pixelSize: 11
        }
    }

    // The recording under the pointer: one highlight, raised and outlined.
    Rectangle {
        readonly property var seg: root.hoverSegment
        visible: !!seg
        x: seg ? root.xForSec(seg.start) - 1 : 0
        width: seg ? Math.max(3, root.xForSec(seg.end) - root.xForSec(seg.start)) + 2 : 0
        y: 10
        height: root.trackHeight - 20
        color: seg && seg.type === "alarm" ? Theme.accent : Theme.recordingContinuous
        border.color: Theme.text
        border.width: 1
    }
    // An encrypted file (search <encrypt>): a lock icon, centred on each one
    // wide enough. A pool placed by the track; it only grows (in steps of
    // 16), so panning never rebuilds it.
    property int _lockPool: 0
    Connections {
        target: bars
        function onLocksChanged() {
            if (bars.lockCount() > root._lockPool)
                root._lockPool = Math.ceil(bars.lockCount() / 16) * 16;
        }
    }
    Repeater {
        model: root._lockPool
        Text {
            required property int index
            readonly property bool used: bars.lockRevision >= 0 && index < bars.lockCount()
            visible: used
            x: used ? bars.lockX(index) - implicitWidth / 2 : -100
            y: (root.trackHeight - implicitHeight) / 2
            text: "🔒"; font.pixelSize: 11; color: Theme.text
        }
    }

    // Time ticks + labels. The step adapts to the zoom: the finest one that
    // keeps ticks 24px apart, labels on the finest multiple of it that keeps
    // them 90px apart. At whole-day zoom that is hour ticks labelled every
    // three hours; zoomed in to five minutes, ten-second ticks labelled every
    // 30s. The tick lines are drawn by the track.
    readonly property var tickSteps: [10, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 10800, 21600]
    function stepFor(minPx, multipleOf) {
        for (var i = 0; i < tickSteps.length; ++i) {
            var step = tickSteps[i];
            if (step % multipleOf === 0 && step / visibleSpan * width >= minPx)
                return step;
        }
        return tickSteps[tickSteps.length - 1];
    }
    readonly property int tickStep: stepFor(24, 1)
    readonly property int labelStep: stepFor(90, tickStep)
    // Labels are a fixed ring of Text items sized by the width: label k sits
    // in slot k mod pool, so a pan only re-labels the slots that scroll out
    // and back in, and a zoom never rebuilds the ring.
    readonly property real labelPx: labelStep * pxPerSec
    // Rounded up to 16 slots, so resizing the window rarely rebuilds it.
    readonly property int labelPool: width > 0 && labelPx > 0
        ? Math.min(608, Math.ceil((Math.ceil(width / Math.min(90, labelPx)) + 2) / 16) * 16) : 0
    readonly property int firstLabel: Math.ceil(viewStart / labelStep)
    Repeater {
        model: root.labelPool
        Text {
            required property int index
            readonly property real sec: (root.firstLabel
                + ((index - root.firstLabel) % root.labelPool + root.labelPool) % root.labelPool) * root.labelStep
            readonly property bool used: sec <= root.rangeEnd && sec <= root.viewStart + root.visibleSpan
            visible: used
            x: root.xForSec(sec) + 2
            y: root.trackHeight - implicitHeight
            text: {
                if (!used)
                    return "";
                if (root.labelFn)
                    return root.labelFn(sec, root.labelStep < 60);
                var d = ((sec % 86400) + 86400) % 86400;
                var h = Math.floor(d / 3600), m = Math.floor((d % 3600) / 60);
                return String(h).padStart(2, "0") + ":" + String(m).padStart(2, "0")
                     + (root.labelStep < 60 ? ":" + String(d % 60).padStart(2, "0") : "");
            }
            color: Theme.textMuted
            font.pixelSize: Theme.fontSmall
        }
    }

    // Midnight between loaded days: a line and the date.
    Repeater {
        model: root.dayMarks
        Item {
            required property var modelData
            x: root.xForSec(modelData.sec)
            visible: x >= -60 && x <= root.width
            z: 3
            Rectangle { width: 1; height: root.trackHeight; color: Theme.textMuted; opacity: 0.7 }
            Rectangle {
                x: 3; y: 13
                width: dayText.implicitWidth + 8; height: dayText.implicitHeight + 2
                radius: 3
                color: Theme.surfaceAlt
                border.color: Theme.border
                Text { id: dayText; anchors.centerIn: parent; text: modelData.label
                       color: Theme.text; font.pixelSize: Theme.fontSmall }
            }
        }
    }
    // A neighbouring day being searched: at that edge.
    Repeater {
        model: [1, 2].filter(function (b) { return (root.loadingDirs & b) !== 0; })
        Rectangle {
            required property int modelData
            z: 5
            x: modelData === 1 ? 6 : root.width - width - 6
            y: (root.trackHeight - height) / 2
            width: loadText.implicitWidth + 16; height: 20; radius: 10
            color: Theme.surfaceAlt
            border.color: Theme.border
            Text { id: loadText; anchors.centerIn: parent; text: qsTr("Loading...")
                   color: Theme.text; font.pixelSize: 10 }
        }
    }
    // The shown day's own search: the same pill, centred.
    Rectangle {
        visible: root.searching
        z: 5
        anchors.horizontalCenter: parent.horizontalCenter
        y: (root.trackHeight - height) / 2
        width: searchText.implicitWidth + 16; height: 20; radius: 10
        color: Theme.surfaceAlt
        border.color: Theme.border
        Text { id: searchText; anchors.centerIn: parent; text: qsTr("Loading...")
               color: Theme.text; font.pixelSize: 10 }
    }

    // Per-camera coverage lanes, in grid order, under the scrub track: the
    // track draws them; these items only carry each lane's name tooltip.
    Column {
        y: root.trackHeight
        width: parent.width
        spacing: root.laneGap
        Repeater {
            model: root.lanes
            Item {
                id: laneItem
                required property var modelData
                width: root.width
                height: root.laneHeight
                ToolTip {
                    visible: laneHover.hovered
                    delay: 400
                    x: 4
                    y: -22
                    contentItem: Text {
                        // By id, not parent-chain: a popup's contentItem is
                        // reparented, so parent.parent lands on null mid-teardown.
                        text: laneItem.modelData ? laneItem.modelData.name : ""
                        color: Theme.text
                        font.pixelSize: 10
                    }
                    background: Rectangle {
                        color: Theme.surfaceAlt; border.color: Theme.border; radius: 3
                    }
                }
                HoverHandler { id: laneHover }
            }
        }
    }

    // Export range: shaded span with a grip at each edge.
    Rectangle {
        visible: root.selecting && root.hasSelection
        x: Math.max(0, root.xForSec(root.selStart))
        width: Math.max(1, Math.min(root.width, root.xForSec(root.selEnd)) - x)
        y: 0
        height: root.trackHeight
        z: 4
        color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.22)
        border.color: Theme.accent
        border.width: 1
    }
    Repeater {
        model: root.selecting && root.hasSelection ? [root.selStart, root.selEnd] : []
        Rectangle {
            required property var modelData
            x: root.xForSec(modelData) - width / 2
            y: 0
            width: 4
            height: root.trackHeight
            radius: 2
            z: 7
            color: Theme.accent
            visible: modelData >= root.viewStart && modelData <= root.viewStart + root.visibleSpan
        }
    }

    // Playhead. `position` comes from the page about once a second (the
    // picture's whole-second time); while playing, `shownPosition` glides
    // between those samples at `rate`. It ticks once per pixel of movement
    // (no faster than 60 Hz), only while the playhead is in view, and only
    // when a sample would move it 3 px or more; otherwise it steps with each
    // sample. After a jump (jumped(): a seek, skip or event jump) it holds
    // where it was put until the picture moves on, so it never runs ahead of
    // a picture that is still loading.
    property bool playing: false
    property real rate: 1
    property real shownPosition: 0
    Component.onCompleted: shownPosition = position
    readonly property bool _glide: playing && !scrubbing && rate > 0 && rate * pxPerSec >= 3
    property real _sample: 0
    property real _sampleAt: 0       // wall clock (ms) of the last sample
    property real _lastTick: 0
    property bool _settled: false
    property bool _jumpPending: false
    // Call when the playhead is moved somewhere new (not by playing on).
    function jumped() {
        _settled = false;
        _jumpPending = true;
        shownPosition = position;
    }
    onPositionChanged: {
        var step = position - _sample;
        if (_jumpPending) {
            _jumpPending = false;   // this change is the jump itself
            _settled = false;
        } else if (step < 0) {
            _settled = false;       // never glide backwards
        } else if (step > 0) {
            _settled = true;        // the picture moved on
        }
        _sample = position;
        _sampleAt = Date.now();
        if (!_glide || !_settled || !glideTimer.inView)
            shownPosition = position;
    }
    on_GlideChanged: {
        _sample = position;
        _sampleAt = Date.now();
        _settled = false;
        shownPosition = position;
    }
    Timer {
        id: glideTimer
        readonly property bool inView: root.shownPosition >= root.viewStart
                                       && root.shownPosition <= root.viewStart + root.visibleSpan
        interval: Math.max(16, Math.round(1000 / Math.max(0.001, root.rate * root.pxPerSec)))
        repeat: true
        running: root._glide && root._settled && inView
        onRunningChanged: root._lastTick = Date.now()
        onTriggered: {
            var now = Date.now();
            var dt = Math.min(0.25, (now - root._lastTick) / 1000);
            root._lastTick = now;
            // Where the picture should be now: no further than the next
            // sample is due (wall clock), and no more than that far past the
            // last sample in stream seconds, so a stalled picture stops it.
            var since = Math.min((now - root._sampleAt) / 1000, 1.25 * Math.max(1, 1 / root.rate));
            var predicted = root._sample + Math.min(root.rate * since, 1.25 * Math.max(1, root.rate));
            var err = predicted - root.shownPosition;
            if (err > 2 * Math.max(1, root.rate)) {
                root.shownPosition = predicted;
                return;
            }
            // Advance at the play rate and blend the error out over ~300 ms;
            // never backwards (a late sample just holds it a moment).
            var next = root.shownPosition + root.rate * dt + err * Math.min(1, dt / 0.3);
            if (next > root.shownPosition)
                root.shownPosition = next;
        }
    }
    Rectangle {
        x: root.xForSec(root.shownPosition)
        y: 0
        width: 2
        height: root.height
        color: Theme.playhead
        z: 6
        visible: root.shownPosition >= root.viewStart && root.shownPosition <= root.viewStart + root.visibleSpan
    }

    // Time readout under the pointer. It sits in the bottom row with the hour
    // labels: at the top it covered the detection markers you were aiming at
    // (#38). While a button is held the hover handler stops getting moves, so
    // it follows the press instead and shows the time you are dragging to.
    Rectangle {
        id: hoverTip
        readonly property real pointerX: track.pressed ? track.mouseX : hover.point.position.x
        visible: hover.hovered || track.pressed
        x: Math.min(Math.max(0, pointerX - width / 2), root.width - width)
        y: root.trackHeight - height - 1
        z: 5
        radius: 3
        color: Theme.overlayScrim
        width: tipText.implicitWidth + 8
        height: tipText.implicitHeight + 2
        Text {
            id: tipText
            anchors.centerIn: parent
            color: Theme.text
            font.pixelSize: Theme.fontSmall
            text: {
                // Scrubbing the playhead: where it is now.
                if (track.pressed && track.mode === 1)
                    return root.clock(track.lastSec);
                // Marking or adjusting the export range: where the edge is.
                if (track.pressed && track.mode >= 3)
                    return root.fullClock(track.lastSec);
                if (root.selecting)
                    return root.fullClock(root.secForX(hoverTip.pointerX));
                // Show where a click will actually start: "▶ 14:32" when it
                // snaps to a nearby recording's start.
                var s = root.secForX(hoverTip.pointerX);
                var target = root.snapSec(s);
                return target !== s ? "\u25B6 " + root.clock(target) : root.clock(s);
            }
        }
    }
    HoverHandler { id: hover }

    MouseArea {
        id: track
        anchors.fill: parent
        preventStealing: true
        property real lastSec: 0
        property real pressX: 0
        property real pressViewStart: 0
        // 0 = undecided (click seeks on release), 1 = scrub playhead, 2 = pan view,
        // 3 = mark a new range, 4 = drag the range start, 5 = drag the range end
        property int mode: 0
        property real anchorSec: 0
        cursorShape: pressed && mode === 2 ? Qt.ClosedHandCursor
                    : (root.visibleSpan < root.rangeEnd - root.rangeStart ? Qt.OpenHandCursor : Qt.ArrowCursor)
        function secAt(x) { return Math.max(root.rangeStart, Math.min(root.rangeEnd, root.secForX(x))); }
        function clampView(v) {
            return Math.max(root.rangeStart, Math.min(root.rangeEnd - root.visibleSpan, v));
        }
        // A pan to `v`: past an edge of the loaded range asks for that day.
        function panTo(v) {
            root.requestAdjacent(v < root.rangeStart - 0.5 ? -1
                                 : v > root.rangeEnd - root.visibleSpan + 0.5 ? 1 : 0);
            root.viewStart = clampView(v);
        }
        onPressed: (m) => {
            root.requestAdjacent(0);
            pressX = m.x;
            pressViewStart = root.viewStart;
            if (root.selecting) {
                lastSec = Math.round(secAt(m.x));
                if (root.hasSelection && Math.abs(m.x - root.xForSec(root.selStart)) <= 8)
                    mode = 4;
                else if (root.hasSelection && Math.abs(m.x - root.xForSec(root.selEnd)) <= 8)
                    mode = 5;
                else {
                    mode = 3;
                    anchorSec = lastSec;
                }
                return;
            }
            // Grabbing the playhead scrubs it; dragging anywhere else pans the
            // zoomed view; a motionless press-release is a click-to-seek.
            mode = Math.abs(m.x - root.xForSec(root.shownPosition)) <= 8 ? 1 : 0;
            if (mode === 1) { root.jumped(); lastSec = secAt(m.x); root.seek(lastSec); }
        }
        onPositionChanged: (m) => {
            if (!(m.buttons & Qt.LeftButton))
                return;
            if (mode >= 3) {
                lastSec = Math.round(secAt(m.x));
                if (mode === 3) {
                    if (Math.abs(m.x - pressX) > 4) {
                        root.selStart = Math.min(anchorSec, lastSec);
                        root.selEnd = Math.max(anchorSec, lastSec);
                    }
                } else if (mode === 4) {
                    root.selStart = Math.min(lastSec, root.selEnd - 1);
                } else {
                    root.selEnd = Math.max(lastSec, root.selStart + 1);
                }
                return;
            }
            if (mode === 0 && Math.abs(m.x - pressX) > 4)
                mode = 2;
            if (mode === 1) {
                var raw = root.secForX(m.x);
                root.requestAdjacent(raw <= root.rangeStart ? -1 : raw >= root.rangeEnd ? 1 : 0);
                lastSec = secAt(m.x);
                root.seek(lastSec);
            } else if (mode === 2) {
                panTo(pressViewStart - (m.x - pressX) / root.width * root.visibleSpan);
            }
        }
        onReleased: (m) => {
            if (mode >= 3)
                return; // range edits never seek
            if (mode === 1) {
                root.jumped();
                root.commit(lastSec);
            } else if (mode === 0) { // plain click: seek there (snapped to a nearby recording)
                lastSec = root.snapSec(secAt(m.x));
                root.jumped();
                root.seek(lastSec);
                root.commit(lastSec);
            }
        }
        onWheel: (w) => {
            // Shift+wheel or a horizontal scroll (trackpads) pans the view.
            var panTicks = Math.abs(w.angleDelta.x) > Math.abs(w.angleDelta.y)
                         ? w.angleDelta.x
                         : ((w.modifiers & Qt.ShiftModifier) ? w.angleDelta.y : 0);
            if (panTicks !== 0) {
                panTo(root.viewStart - panTicks / 120 * root.visibleSpan * 0.15);
                return;
            }
            var focus = root.secForX(w.x);
            root.zoom = Math.max(root.minZoom, Math.min(root.maxZoom, root.zoom * (w.angleDelta.y > 0 ? 1.25 : 0.8)));
            // Keep the focus point under the cursor.
            root.viewStart = clampView(focus - w.x / root.width * root.visibleSpan);
        }
    }

    // Empty-state hint
    Text {
        anchors.centerIn: parent
        visible: !root.searching && root.segments.length === 0 && root.rangeEnd - root.rangeStart <= root.duration
        text: qsTr("No recordings for this day")
        color: Theme.textMuted
        font.pixelSize: 12
    }
}
