import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// Playback: pick a device + date, search the day's recordings, scrub the
// two-tone timeline, and play a segment. Frame-accurate in-file seeking is a
// follow-up (needs seek support in StreamPlayer); clicking a segment plays it.
Item {
    id: page

    property int deviceRow: -1
    property int selYear: 2026
    property int selMonth: 7
    property int selDay: 9
    // Detailed log (Settings → General): what the user did, so a log shows
    // which page or camera was up when something went wrong.
    LoggingCategory { id: lcUi; name: "rl.ui"; defaultLogLevel: LoggingCategory.Info }
    function camName(row) { return row >= 0 ? (Devices.cameraInfo(row).name || ("row " + row)) : "none"; }
    on_SelKeyChanged: if (deviceRow >= 0)
        console.debug(lcUi, "playback:", camName(deviceRow), selYear + "-" + selMonth + "-" + selDay)

    // Default the date to today.
    Component.onCompleted: {
        var now = new Date();
        selYear = now.getFullYear();
        selMonth = now.getMonth() + 1;
        selDay = now.getDate();
        calYear = selYear;
        calMonth = selMonth;
    }

    // The month the calendar shows. It returns to the selected day's month on
    // every refresh(); ‹ › move it on its own without changing the day.
    property int calYear: 2026
    property int calMonth: 7
    // Days with recordings in the shown month, for the calendar dots.
    property var recordingDays: []
    // Last known days per "row/year-month", so stepping back to a month shows
    // its dots at once. A camera over Baichuan only ever reports the days that
    // were searched; only the web interface answers a whole month.
    property var _dayCache: ({})
    // In grid mode the calendar follows the first pane's camera.
    function calRow() { return page.paneCount === 4 ? page.gridRows[0] : page.deviceRow; }
    function _daysKey(row, y, m) { return row + "/" + y + "-" + m; }
    function showMonth(y, m, search) {
        page.calYear = y;
        page.calMonth = m;
        var row = page.calRow();
        page.recordingDays = page._dayCache[page._daysKey(row, y, m)] || [];
        if (search && row >= 0)
            Devices.searchRecordingDays(row, y, m);
    }
    property real playheadSecs: 0    // playhead position (seconds into the day)
    // Manual view-rotation for the single-pane camera (grid panes carry their own).
    property int camRotation: 0
    function refreshRotation() {
        var i = Devices.cameraInfo(page.deviceRow);
        camRotation = i && i.rotationOverride ? i.rotationOverride : 0;
    }
    property bool _autoplayed: false // test hook guard
    // HD mode streams the full-resolution main stream over native Baichuan; off =
    // light sub-stream (FLV) scrubbing.
    property bool hdMode: false
    onHdModeChanged: console.debug(lcUi, "playback: HD", hdMode ? "on" : "off")
    // Play the recording's sound. In the 4-pane grid only one camera is heard:
    // the maximized one, else the top-left pane.
    property bool audioOn: false
    readonly property int audioRow: page.maximizedRow >= 0 ? page.maximizedRow : page.gridRows[0]
    // Some camera firmware closes /flv when HTTPS is enabled. After the first
    // FLV failure the page uses the native Baichuan sub stream for playback.
    property bool useBaichuan: false
    // Recorded-playback speed, like the official client's 1x..16x.
    readonly property var playSpeeds: [1, 2, 4, 8, 10, 16]
    property real playSpeed: 1
    // The single pane's picture is shown only while it belongs to the current
    // camera and day: a paused or stopped session keeps its last frame (with
    // no hint over it), but switching camera or day doesn't leave the old one
    // on screen. Keyed on the player's state, which it always reports, rather
    // than framesDecoded, which drops to 0 on stop() without notifying.
    readonly property string _selKey: deviceRow + "/" + selYear + "-" + selMonth + "-" + selDay
    property string _picKey: ""
    readonly property bool hasPicture: _picKey !== "" && _picKey === _selKey
    onDeviceRowChanged: {
        useBaichuan = false; // that was the previous camera's firmware
        dayEvents = [];      // and those were its detections
    }
    // Not for NVR channels; see PlaybackPane.flvFallbackAllowed().
    function flvFallbackAllowed() {
        var c = Devices.cameraInfo(page.deviceRow);
        if (!c)
            return false;
        // The single pane is the only playback stream, so an NVR whose /flv is
        // refused (some firmware closes it over HTTPS) can take its one Baichuan
        // session. The 4-pane grid keeps NVRs on FLV: there the panes would all
        // fight over that one slot (f9096e0).
        return c.kind !== "nvr" || page.paneCount === 1;
    }

    // ---- Synced multi-camera playback ---------------------------------------
    // Like the official client: up to 4 panes, one calendar and one timeline
    // driving all of them, forced to the sub stream (the device's published
    // budget is 10 sub + 2 main, and its spec caps synchronous playback at 4).
    // Sync is one shared playhead asking every camera for the same wall-clock
    // moment — the protocol has no cross-stream sync mechanism.
    property int paneCount: 1
    property var gridRows: [-1, -1, -1, -1]   // pane -> device row
    property var gridSegs: ({})               // device row -> that day's segments
    // Detection markers [{ start, end, kinds }]: the device's own list for the
    // day (Baichuan event search), or what the inbox caught until it answers.
    property var dayEvents: []                // single pane
    property var gridEvents: ({})             // device row -> its markers (grid)
    property var gridEventsUnion: []          // every grid camera's, for the main track
    readonly property var shownEvents: paneCount === 4 ? gridEventsUnion : dayEvents
    readonly property var markerKinds: [
        { key: "person", label: qsTr("Person") }, { key: "vehicle", label: qsTr("Vehicle") },
        { key: "animal", label: qsTr("Animal") }, { key: "motion", label: qsTr("Motion") },
        { key: "other", label: qsTr("Other") }]
    readonly property var shownKinds: {
        var hidden = pbStore.hiddenKinds.split(","), out = {};
        for (var i = 0; i < markerKinds.length; i++)
            out[markerKinds[i].key] = hidden.indexOf(markerKinds[i].key) < 0;
        return out;
    }
    readonly property var kindCounts: {
        var c = { person: 0, vehicle: 0, animal: 0, motion: 0, other: 0 };
        for (var i = 0; i < shownEvents.length; i++) {
            var k = shownEvents[i].kinds || [];
            for (var j = 0; j < k.length; j++)
                if (c[k[j]] !== undefined) c[k[j]]++;
        }
        return c;
    }
    function toggleKind(key) {
        var hidden = pbStore.hiddenKinds ? pbStore.hiddenKinds.split(",") : [];
        var i = hidden.indexOf(key);
        if (i >= 0) hidden.splice(i, 1); else hidden.push(key);
        pbStore.hiddenKinds = hidden.join(",");
    }
    function inboxMarkers(row) {
        var info = Devices.cameraInfo(row);
        if (!info || info.hostId === undefined)
            return [];
        var dayStart = new Date(page.selYear, page.selMonth - 1, page.selDay).getTime() / 1000;
        return Events.eventMarkersFor(info.hostId, info.channel, dayStart);
    }
    // One event search at a time: they're Baichuan sessions on the same device,
    // which also serves the playback streams.
    property var _eventQueue: []
    property int _eventSearching: -1
    function searchEvents(row) {
        if (row < 0 || row === _eventSearching || _eventQueue.indexOf(row) >= 0)
            return;
        _eventQueue = _eventQueue.concat([row]);
        _nextEventSearch();
    }
    function _nextEventSearch() {
        if (_eventSearching >= 0 || _eventQueue.length === 0)
            return;
        _eventSearching = _eventQueue[0];
        _eventQueue = _eventQueue.slice(1);
        Devices.searchAlarmEvents(_eventSearching, page.selYear, page.selMonth, page.selDay);
    }
    function _eventSearchDone(row) {
        if (row === _eventSearching)
            _eventSearching = -1;
        _nextEventSearch();
    }
    property int streamingPanes: 0            // recount kept by the panes
    // Double-clicked pane, expanded OVER the grid rather than instead of it —
    // the covered panes keep playing, so restoring reconnects nothing and the
    // grid comes back still in sync. (Hiding them would stop their streams.)
    property int maximizedRow: -1

    // Stored as hostId:channel — rows shift when devices are added or removed.
    Settings {
        id: pbStore
        category: "playback"
        property string gridArrangement: ""
        // Where exported clips are saved ("" = the default, ~/Videos/Reolink).
        property string exportFolder: ""
        // Detection kinds hidden on the timeline, comma-separated ("" = all shown).
        property string hiddenKinds: ""
        // Remember SD/HD across restarts: event jumps and Play use it.
        property alias hdMode: page.hdMode
    }

    // Panes are per-CAMERA (model: Devices), so these iterate device rows —
    // paneRepeater.itemAt(row) is that camera's pane wherever it sits.
    function gridPane(row) { return paneRepeater.itemAt(row); }
    function stopAllPanes() {
        for (var i = 0; i < paneRepeater.count; i++) {
            var p = gridPane(i);
            if (p) p.stopPlayback();
        }
    }
    function countStreaming() {
        var n = 0;
        for (var i = 0; i < paneRepeater.count; i++) {
            var p = gridPane(i);
            if (p && p.streaming) n++;
        }
        page.streamingPanes = n;
    }

    // The union track lets you scrub to anything any pane has; each lane shows
    // who actually has footage where. Overlapping segments simply overdraw on
    // the union track, so no interval merging is needed.
    function recomputeGrid() {
        var lanes = [];
        var union = [];
        var eventUnion = [];
        for (var i = 0; i < 4; i++) {
            var r = page.gridRows[i];
            if (r === undefined || r < 0)
                continue;
            var segs = page.gridSegs[r] || [];
            var info = Devices.cameraInfo(r);
            var evs = page.gridEvents[r] || [];
            lanes.push({ name: info && info.name ? info.name : qsTr("Camera %1").arg(i + 1),
                         segments: segs, events: evs });
            union = union.concat(segs);
            eventUnion = eventUnion.concat(evs);
        }
        timeline.lanes = lanes;
        timeline.segments = union;
        page.gridEventsUnion = eventUnion;
        statusText.text = qsTr("Synced playback — %n camera(s)", "", lanes.length);
    }

    function saveGridLayout() {
        var out = [];
        for (var i = 0; i < 4; i++) {
            var r = page.gridRows[i];
            if (r === undefined || r < 0) { out.push("-"); continue; }
            var c = Devices.cameraInfo(r);
            out.push(c && c.hostId !== undefined ? c.hostId + ":" + c.channel : "-");
        }
        pbStore.gridArrangement = out.join(",");
    }

    // Fill the panes: the saved arrangement where it still matches a device,
    // else the first cameras in sidebar order.
    function initGridRows() {
        var byKey = ({});
        for (var r = 0; r < Devices.count; ++r) {
            var c = Devices.cameraInfo(r);
            if (c && c.hostId !== undefined)
                byKey[c.hostId + ":" + c.channel] = r;
        }
        var parts = pbStore.gridArrangement.split(",");
        var g = [];
        var used = ({});
        for (var i = 0; i < 4; i++) {
            var key = i < parts.length ? parts[i] : "-";
            var row = (key !== "-" && byKey[key] !== undefined) ? byKey[key] : -1;
            if (row >= 0 && used[row]) row = -1;
            if (row >= 0) used[row] = true;
            g.push(row);
        }
        var free = [];
        for (r = 0; r < Devices.count; ++r)
            if (!used[r]) free.push(r);
        for (i = 0; i < 4 && free.length > 0; i++)
            if (g[i] < 0) { g[i] = free.shift(); }
        page.gridRows = g;
    }

    // When a NEW camera joins mid-playback, resume just that camera's pane at
    // the watched moment once its day loads — the panes already playing carry
    // their streams with them and are never touched.
    property int _resumeRow: -1
    property real _gridResumeSecs: -1

    function resumePaneIfPending(row) {
        if (page._resumeRow !== row || page._gridResumeSecs < 0)
            return;
        var sec = page._gridResumeSecs;
        page._resumeRow = -1;
        page._gridResumeSecs = -1;
        var p = gridPane(row);
        if (p && p.slot >= 0)
            p.playAtSecs(sec, epochAt(sec));
    }

    // A pane was pointed at a camera (combo pick or drag-drop). If it's already
    // on the grid the panes swap, so a choice never silently drops a camera.
    function assignGridPane(pane, row) {
        if (pane < 0 || row < 0 || page.gridRows[pane] === row)
            return;
        var g = page.gridRows.slice();
        var prev = g.indexOf(row);
        var displaced = g[pane];
        g[pane] = row;
        if (prev >= 0)
            g[prev] = displaced;
        page.gridRows = g;
        saveGridLayout();
        // If the maximized camera just left the grid, drop the maximize.
        if (page.maximizedRow >= 0 && g.indexOf(page.maximizedRow) < 0)
            page.maximizedRow = -1;
        if (prev >= 0) {
            // Pure rearrangement: the panes slide to their new cells with their
            // running streams. Only the lane order needs recomputing.
            recomputeGrid();
            return;
        }
        // A camera new to the grid (the displaced one stops itself as its pane
        // loses its slot). Fetch its day if unknown; resume only THIS pane.
        if (page.streamingPanes > 0) {
            page._resumeRow = row;
            page._gridResumeSecs = page.playheadSecs;
        }
        if (page.gridSegs[row] === undefined) {
            Devices.searchRecordings(row, page.selYear, page.selMonth, page.selDay);
        } else {
            recomputeGrid();
            resumePaneIfPending(row);
        }
    }

    function setPaneCount(n) {
        if (n === page.paneCount)
            return;
        page.maximizedRow = -1;
        if (n === 4) {
            player.stop();
            page.paneCount = 4;
            page.initGridRows();
            // Mock hook: seed staggered segments per pane so the grid + lanes
            // render without an NVR (RL_MOCK_RECORDINGS + RL_PLAYBACK_GRID).
            if (typeof mockRecordings !== "undefined" && mockRecordings) {
                var base = timeline.segments.length > 0 ? timeline.segments : [];
                var s = ({});
                for (var i = 0; i < 4; i++) {
                    var r = page.gridRows[i];
                    if (r === undefined || r < 0) continue;
                    s[r] = base.map(function (seg) {
                        return { start: Math.min(86399, seg.start + i * 1800),
                                 end: Math.min(86399, seg.end + i * 1800),
                                 type: seg.type };
                    });
                }
                page.gridSegs = s;
                page.recomputeGrid();
            } else {
                page.refresh();
            }
        } else {
            stopAllPanes();
            page.paneCount = 1;
            timeline.lanes = [];
            timeline.segments = [];
            page.gridEvents = ({});
            page.refresh();
        }
    }

    // False when the Playback page isn't on screen — stop streaming so a Baichuan
    // session (or FLV stream) isn't left running on the connection-limited NVR.
    property bool active: true
    onActiveChanged: if (!active) { _suppressResume = true; player.stop(); stopAllPanes(); }

    // Advance the playhead in realtime while streaming, so the timeline cursor
    // tracks the current position (and play/pause resumes from where you are).
    Timer {
        interval: 1000; repeat: true
        running: player.state === StreamPlayer.Streaming || page.streamingPanes > 0
        onTriggered: {
            // A jump in a Baichuan (HD) stream keeps the player streaming while
            // the picture still shows the old spot: hold the playhead where it
            // was clicked until the new spot's first frame arrives.
            if (page.paneCount === 1 && Devices.baichuanPlaybackSeeking(page.deviceRow))
                return;
            if (page.playheadSecs < 86399) {
                // In 4-camera mode, only advance if at least half the assigned panes are streaming
                // to prevent the timeline from drifting too far during heavy buffering.
                var activeAssigned = 0;
                for (var i = 0; i < 4; i++) if (page.gridRows[i] >= 0) activeAssigned++;

                if (page.paneCount === 1 || page.streamingPanes >= Math.max(1, activeAssigned / 2)) {
                    page.playheadSecs = Math.min(86399, page.playheadSecs + page.playSpeed);
                }
            }
        }
    }

    // Single-pane counterpart to the grid pane's FLV timeout.
    Timer {
        interval: 12000; repeat: false
        running: page.active && page.paneCount === 1 && page.deviceRow >= 0
                 && !page.hdMode && !page.useBaichuan
                 && player.state === StreamPlayer.Connecting && page.flvFallbackAllowed()
        onTriggered: {
            page.useBaichuan = true;
            page.playBaichuan(page.playheadSecs);
        }
    }

    function refresh() {
        page.missedEvent = null; // a different camera or day: the event still no longer applies
        // The day search below also reports its month's days.
        page.showMonth(page.selYear, page.selMonth, false);
        if (page.paneCount === 4) {
            // One Search per distinct grid camera. These queue behind the
            // per-device request lock in ReolinkHttpClient rather than racing —
            // concurrent api.cgi commands are what 502 the NVR's web server.
            var done = ({});
            for (var i = 0; i < 4; i++) {
                var r = page.gridRows[i];
                if (r === undefined || r < 0 || done[r]) continue;
                done[r] = true;
                Devices.searchRecordings(r, page.selYear, page.selMonth, page.selDay);
            }
            return;
        }
        if (page.deviceRow >= 0)
            Devices.searchRecordings(page.deviceRow, page.selYear, page.selMonth, page.selDay);
    }

    // Unix epoch (local time) at a given second into the selected day.
    function epochAt(sec) {
        var d = new Date(page.selYear, page.selMonth - 1, page.selDay, 0, 0, 0);
        return Math.floor(d.getTime() / 1000) + Math.floor(sec);
    }
    function inRecording(sec) {
        for (var i = 0; i < timeline.segments.length; i++) {
            var s = timeline.segments[i];
            if (sec >= s.start && sec <= s.end) return true;
        }
        return false;
    }
    // The NVR's FLV endpoint streams ONE recording file per connection, and
    // motion events are stored as separate files — so continuous footage ends
    // in an EOF exactly at each event boundary, killing playback right at the
    // red marker. When the stream ends but footage continues past the playhead,
    // reopen at the next second instead of giving up.
    property real _lastAutoResume: -10
    property bool _suppressResume: false   // a user Stop must stay stopped

    Connections {
        target: player
        function onStateChanged() {
            // HTTPS /flv is rejected by some firmware; switch to Baichuan once.
            if (player.state === StreamPlayer.Error && page.paneCount === 1
                    && !page.hdMode && page.deviceRow >= 0 && !page.useBaichuan
                    && page.flvFallbackAllowed()) {
                page.useBaichuan = true;
                page.playBaichuan(page.playheadSecs);
                return;
            }
            if (player.state !== StreamPlayer.Stopped)
                return;
            // Deferred: stop() fires synchronously inside playAt()'s own
            // stop-then-start sequence, and re-entering playAt from here
            // would start the stream twice.
            Qt.callLater(function () {
                if (player.state !== StreamPlayer.Stopped || !page.active
                    || page.paneCount !== 1 || page._suppressResume)
                    return;
                // The +1 nudge lands inside the NEXT file — replaying the exact
                // boundary second would resolve to the file that just ended.
                if (!page.inRecording(page.playheadSecs + 1))
                    return;
                // Loop guard: if we keep EOFing at the same spot, stay stopped.
                if (page.playheadSecs <= page._lastAutoResume + 2)
                    return;
                page._lastAutoResume = page.playheadSecs;
                page.playAt(page.playheadSecs + 1);
            });
        }
    }

    function showMissedEvent() {
        var ev = page._jumpEvent || ({});
        var kinds = { person: qsTr("Person"), vehicle: qsTr("Vehicle"), pet: qsTr("Animal"),
                      dog_cat: qsTr("Animal"), visitor: qsTr("Visitor"), motion: qsTr("Motion"),
                      offline: qsTr("Went offline"), online: qsTr("Back online") };
        var parts = [];
        if (ev.type) parts.push(kinds[ev.type] || ev.type);
        if (ev.camera) parts.push(ev.camera);
        parts.push(new Date(page._jumpTimestamp * 1000).toLocaleTimeString(Qt.locale(), Locale.ShortFormat));
        page.missedEvent = { thumbnail: ev.thumbnail || "", detail: parts.join(" \u00B7 "),
                             camera: ev.camera || "", timestamp: page._jumpTimestamp };
        statusText.text = qsTr("No recording available");
    }

    // Move the playhead and, if a recording covers that moment, play from it.
    function playAt(sec) {
        page._suppressResume = false;
        page.missedEvent = null;
        page.playheadSecs = sec;
        if (page.paneCount === 4) {
            // One commit fans out to every placed pane at the same wall-clock
            // moment; each answers from its own footage (play, or "no footage").
            var epoch = epochAt(sec);
            for (var i = 0; i < paneRepeater.count; i++) {
                var p = gridPane(i);
                if (p && p.slot >= 0) p.playAtSecs(sec, epoch);
            }
            return;
        }
        if (!inRecording(sec)) {
            player.stop();
            return;
        }
        if (page.hdMode) {
            page.playHd(sec);
            return;
        }
        if (page.useBaichuan) {
            page.playBaichuan(sec);
            return;
        }
        // Scrub against the sub stream: it is light and always landscape, so the
        // timeline stays responsive. (HD mode below plays the full-res main.)
        player.loop = false;
        if (Devices.transportAt(page.deviceRow) === "baichuan") {
            if (player.state === StreamPlayer.Streaming
                && Devices.seekBaichuanPlayback(page.deviceRow, epochAt(sec)))
                return;
            Devices.startBaichuanPlayback(page.deviceRow, epochAt(sec), player, false);
            return;
        }
        var url = Devices.playbackUrl(page.deviceRow, epochAt(sec), false);
        if (url.length === 0) {
            // No SD file for this moment: play it in HD rather than nothing,
            // and show HD on the button so it matches what's playing.
            console.info("playback: no SD recording at", sec, "- switching to HD");
            page.hdMode = true;
            page.playHd(sec);
            return;
        }
        player.expectedSize = Devices.declaredSize(page.deviceRow, false); // sub
        player.source = url;
        player.start();
    }

    // HD: stream the full-resolution main stream over native Baichuan (TCP 9000)
    // from this exact moment — realtime and frame-accurate, the way the official
    // apps do it (HTTP-FLV can't carry the HEVC main stream, cmd=Download is slow).
    function playHd(sec) {
        if (page.deviceRow < 0)
            return;
        statusText.text = qsTr("HD");
        // Seek the running session in place (no reconnect) when possible; else open
        // a fresh Baichuan session.
        if (!page.useBaichuan && player.state === StreamPlayer.Streaming
            && Devices.seekBaichuanPlayback(page.deviceRow, epochAt(sec)))
            return;
        player.loop = false;
        Devices.startBaichuanPlayback(page.deviceRow, epochAt(sec), player, true);
    }

    // An event jump that found no recording: {thumbnail, title, detail}, shown
    // over the video area so you still see what triggered it. Null otherwise.
    property var missedEvent: null
    property var _jumpEvent: ({})       // the inbox event behind the current jump
    property real _jumpTimestamp: 0
    // Sub-stream fallback for firmware whose HTTPS web server refuses /flv.
    function playBaichuan(sec) {
        if (page.deviceRow < 0)
            return;
        player.loop = false;
        Devices.startBaichuanPlayback(page.deviceRow, epochAt(sec), player, false);
    }

    property real _pendingPlayEpoch: 0  // play this once the day's search returns
    property real _pendingPlaySecs: -1  // resume here after a camera switch

    // Called when an event is clicked in the Events inbox: jump to that exact
    // camera, date, and moment. Runs ONE search, then plays when it returns —
    // firing search+search+playback at once overwhelms a connection-limited NVR.
    // Export a clip starting at the playhead (NVR downloads run below
    // realtime, so longer clips take a while — the button shows progress).
    function exportClip(secs) {
        var from = Math.floor(page.playheadSecs);
        page.exportRange(from, Math.min(86400, from + secs), true);
    }

    // Export [fromSec, toSec) of the selected day (seconds since midnight).
    // Stops playback first: the export takes its own Baichuan session and an
    // NVR serves few of them at once.
    function exportRange(fromSec, toSec, mainStream) {
        if (toSec <= fromSec)
            return;
        if (exportBtn.busy) {
            statusText.text = qsTr("An export is already running");
            return;
        }
        // Clip to what was actually recorded. The exporter takes the first
        // frame as the start of the range, so a range opening in a gap saved
        // the next recording under the requested time; and with no usable
        // frame clock a gap inside the range ran the clip past its end.
        var recorded = 0;
        var firstRec = -1;
        var segs = timeline.segments || [];
        for (var i = 0; i < segs.length; i++) {
            var a = Math.max(fromSec, segs[i].start), b = Math.min(toSec, segs[i].end);
            if (b > a) {
                recorded += b - a;
                if (firstRec < 0 || a < firstRec) firstRec = a;
            }
        }
        if (segs.length > 0 && recorded <= 0) {
            statusText.text = qsTr("Nothing was recorded between %1 and %2.").arg(page.hms(fromSec)).arg(page.hms(toSec));
            return;
        }
        if (firstRec > fromSec)
            fromSec = firstRec;
        var day = new Date(page.selYear, page.selMonth - 1, page.selDay).getTime() / 1000;
        page._suppressResume = true;
        player.stop();
        exportBtn.progress = 0;
        statusText.text = qsTr("Exporting %1 (%2)…").arg(page.spanText(toSec - fromSec))
                                                   .arg(mainStream ? "HD" : "SD");
        var cam = Devices.cameraInfo(page.deviceRow);
        exportDialog.start(qsTr("%1  ·  %2 – %3 (%4)  ·  %5")
                               .arg(cam && cam.name ? cam.name : "")
                               .arg(page.hms(fromSec)).arg(page.hms(toSec))
                               .arg(page.spanText(toSec - fromSec))
                               .arg(mainStream ? "HD" : "SD"),
                           page.exportFolderShown);
        if (!Devices.exportRange(page.deviceRow, day + Math.floor(fromSec), day + Math.ceil(toSec),
                                 mainStream, pbStore.exportFolder, Math.round(recorded))) {
            statusText.text = qsTr("An export is already running");
            exportDialog.close();
            return;
        }
        // A request refused at once (bad range, device not ready) has already
        // reported through clipExportFailed; only a started export is busy.
        if (statusText.text.indexOf(qsTr("Export failed")) !== 0)
            exportBtn.busy = true;
    }

    // Save location for exports, chosen once and remembered.
    readonly property string exportFolderShown: pbStore.exportFolder !== ""
        ? pbStore.exportFolder : Devices.defaultExportFolder()
    function shortPath(p) {
        var home = StandardPaths.writableLocation(StandardPaths.HomeLocation).toString()
                   .replace(/^file:\/\//, "");
        return p.indexOf(home) === 0 ? "~" + p.slice(home.length) : p;
    }
    ExportDialog {
        id: exportDialog
        onCancelRequested: Devices.cancelExport()
    }
    FolderDialog {
        id: exportFolderDialog
        title: qsTr("Save exported clips to")
        currentFolder: "file://" + page.exportFolderShown
        onAccepted: pbStore.exportFolder = decodeURIComponent(selectedFolder.toString()
                                                              .replace(/^file:\/\//, ""))
    }

    // Range mode: pick the clip on the timeline, like the official client.
    property bool clipMode: false
    property bool clipHd: true
    function startClipMode() {
        clipHd = page.hdMode;
        if (!timeline.hasSelection) {
            var from = Math.floor(page.playheadSecs);
            timeline.selStart = Math.min(from, 86400 - 300);
            timeline.selEnd = timeline.selStart + 300;
        }
        clipMode = true;
    }
    function hms(sec) {
        var h = Math.floor(sec / 3600), m = Math.floor((sec % 3600) / 60), s = Math.floor(sec % 60);
        return String(h).padStart(2, "0") + ":" + String(m).padStart(2, "0") + ":"
             + String(s).padStart(2, "0");
    }
    function spanText(secs) {
        secs = Math.round(secs);
        var h = Math.floor(secs / 3600), m = Math.floor((secs % 3600) / 60), s = secs % 60;
        if (h > 0) return h + " h " + m + " min";
        if (m > 0) return s > 0 ? m + " min " + s + " s" : m + " min";
        return s + " s";
    }

    function openAt(hostId, channel, timestamp) {
        // Event jump targets one specific camera and moment — single-pane flow.
        setPaneCount(1);
        page.missedEvent = null;
        page._jumpEvent = Events.eventAt(hostId, channel, timestamp);
        page._jumpTimestamp = timestamp;
        // Start a few seconds BEFORE the event: detection timestamps mark when
        // the alarm fired, so the moment of interest is at (or just before) the
        // timestamp — starting exactly on it plays only the aftermath.
        var preroll = 5;
        var d = new Date((timestamp - preroll) * 1000);
        page.selYear = d.getFullYear();
        page.selMonth = d.getMonth() + 1;
        page.selDay = d.getDate();
        page.playheadSecs = d.getHours() * 3600 + d.getMinutes() * 60 + d.getSeconds();
        page._pendingPlayEpoch = timestamp - preroll;
        var row = Devices.rowOfHostChannel(hostId, channel);
        if (row < 0)
            return;
        if (deviceCombo.currentIndex !== row)
            deviceCombo.currentIndex = row; // triggers the (single) refresh
        else
            page.refresh();
    }

    Connections {
        target: Devices
        function onClipExported(row, path) {
            exportBtn.busy = false;
            statusText.text = qsTr("Clip saved: %1").arg(path);
            exportDialog.finish(path);
        }
        function onClipExportFailed(row, error) {
            exportBtn.busy = false;
            statusText.text = qsTr("Export failed: %1").arg(error);
            exportDialog.fail(error);
        }
        function onClipExportProgress(row, fraction) {
            exportBtn.progress = fraction;
            exportDialog.progress = fraction;
        }
        function onRecordingsFound(row, segments) {
            if (page.paneCount === 4) {
                if (page.gridRows.indexOf(row) < 0)
                    return;
                var s = Object.assign({}, page.gridSegs);
                s[row] = segments;
                page.gridSegs = s;   // wholesale reassign so pane bindings re-evaluate
                if (page.gridEvents[row] === undefined) {
                    var g = Object.assign({}, page.gridEvents);
                    g[row] = page.inboxMarkers(row);
                    page.gridEvents = g;
                    page.searchEvents(row);
                }
                page.recomputeGrid();
                // If this camera just joined mid-playback, start it (alone) at
                // the watched moment — the other panes never stopped.
                page.resumePaneIfPending(row);
                return;
            }
            if (row === page.deviceRow) {
                timeline.segments = segments;
                statusText.text = segments.length + qsTr(" recordings");
                // Detection markers: the inbox's at once, the device's full list
                // when its event search answers.
                page.dayEvents = page.inboxMarkers(row);
                page.searchEvents(row);
                // Event jump: play the requested moment now that recordings loaded.
                if (page._pendingPlayEpoch > 0) {
                    var ep = page._pendingPlayEpoch;
                    page._pendingPlayEpoch = 0;
                    // The pre-roll can land just before the recording begins
                    // (detection fires as the camera starts recording): start
                    // at that recording instead of the previous file or a gap.
                    var dayStartEp = new Date(page.selYear, page.selMonth - 1, page.selDay).getTime() / 1000;
                    // Zoom right in on the event: its marker (the detection
                    // time, not the pre-rolled playhead) in the middle, so the
                    // movement around it is easy to scrub.
                    timeline.centerOn(page._jumpTimestamp - dayStartEp, timeline.maxZoom);
                    var jumpSec = ep - dayStartEp;
                    var target = timeline.segmentNear(jumpSec, 120);
                    if (target && jumpSec < target.start)
                        jumpSec = target.start;
                    page._pendingPlaySecs = -1;
                    // Same path as the Play button, so the jump auto-plays in the
                    // selected quality (SD or HD) instead of a separate SD-only
                    // route that could fail silently.
                    console.info("event jump: row", page.deviceRow, "at",
                                 new Date((dayStartEp + jumpSec) * 1000).toLocaleString(),
                                 page.inRecording(jumpSec) ? "(recording found)" : "(no recording covers it)",
                                 page.hdMode ? "HD" : "SD");
                    page.playAt(jumpSec);
                    if (!page.inRecording(jumpSec))
                        page.showMissedEvent();
                } else if (page._pendingPlaySecs >= 0) {
                    // Camera switch: resume at the same playhead moment (playAt
                    // respects SD/HD mode and stops if no recording covers it).
                    var sec = page._pendingPlaySecs;
                    page._pendingPlaySecs = -1;
                    page.playAt(sec);
                }
                // Test hook: auto-play the first recording ONCE to verify the video path.
                if (typeof playbackAutoplay !== "undefined" && playbackAutoplay
                    && segments.length > 0 && !page._autoplayed) {
                    page._autoplayed = true;
                    page.playAt(segments[0].start); // exact segment start
                }
            }
        }
        function onRecordingDaysFound(row, year, month, days) {
            if (row !== page.calRow())
                return;
            var cache = page._dayCache;
            cache[page._daysKey(row, year, month)] = days;
            if (year === page.calYear && month === page.calMonth)
                page.recordingDays = days;
        }
        function onAlarmEventsFound(row, year, month, day, events) {
            page._eventSearchDone(row);
            if (year !== page.selYear || month !== page.selMonth || day !== page.selDay)
                return; // an answer for a day no longer shown
            if (page.paneCount === 4) {
                if (page.gridRows.indexOf(row) < 0)
                    return;
                var g = Object.assign({}, page.gridEvents);
                g[row] = events;
                page.gridEvents = g;
                page.recomputeGrid();
            } else if (row === page.deviceRow) {
                page.dayEvents = events;
            }
        }
        function onAlarmEventsFailed(row, year, month, day, error) {
            page._eventSearchDone(row);
            // The inbox's markers stay up; they're the best available.
            console.warn("Playback: event search failed for row", row, "-", error);
        }
        function onRecordingsFailed(row, error) {
            if (page.paneCount === 4) {
                if (page.gridRows.indexOf(row) < 0)
                    return;
                // An empty lane is the honest render of a failed search; the
                // status line carries the reason.
                var s = Object.assign({}, page.gridSegs);
                s[row] = [];
                page.gridSegs = s;
                page.recomputeGrid();
                statusText.text = error;
                return;
            }
            if (row === page.deviceRow) {
                timeline.segments = [];
                statusText.text = error;
            }
        }
        // Re-fetch once the selected device finishes connecting (its client
        // isn't primed at page-load time, so the initial fetch returns empty).
        function onDataChanged(topLeft, bottomRight) {
            if (page.deviceRow >= topLeft.row && page.deviceRow <= bottomRight.row)
                page.refreshRotation();
            if (page.paneCount === 4) {
                for (var i = 0; i < 4; i++) {
                    var r = page.gridRows[i];
                    if (r >= topLeft.row && r <= bottomRight.row
                        && page.gridSegs[r] === undefined) {
                        page.refresh();
                        return;
                    }
                }
                return;
            }
            if (page.deviceRow >= topLeft.row && page.deviceRow <= bottomRight.row
                && timeline.segments.length === 0)
                page.refresh();
        }
        // Rows shift when devices come or go; the arrangement tracks cameras,
        // not indices, so rebuild it from the store rather than patching.
        function onRowsRemoved() {
            if (page.paneCount === 4) { page.gridSegs = ({}); page.initGridRows(); page.refresh(); }
        }
        function onRowsInserted() {
            if (page.paneCount === 4) { page.gridSegs = ({}); page.initGridRows(); page.refresh(); }
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacing
        spacing: Theme.spacing

        // ---- Main: device bar + video + timeline + controls ----
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spacing

            RowLayout {
                Layout.fillWidth: true
                Text { visible: page.paneCount === 1
                       text: qsTr("Camera:"); color: Theme.textMuted; font.pixelSize: 12 }
                CameraComboBox {
                    id: deviceCombo
                    visible: page.paneCount === 1   // each grid pane has its own
                    Layout.preferredWidth: 240
                    onCurrentIndexChanged: {
                        // Switching cameras keeps the date and playhead: once the new
                        // camera's recordings load, resume playing at this same moment
                        // (the event-jump flow drives its own epoch instead).
                        var resume = page.deviceRow >= 0 && page.playheadSecs > 0
                                     && page._pendingPlayEpoch <= 0;
                        page.deviceRow = currentIndex;
                        page.refreshRotation();
                        if (resume)
                            page._pendingPlaySecs = page.playheadSecs;
                        page.refresh();
                    }
                }
                // 1 / 4 pane layout — like the official client's split playback.
                Repeater {
                    model: [1, 4]
                    Rectangle {
                        required property int modelData
                        width: 34; height: 26; radius: Theme.radius
                        color: page.paneCount === modelData ? Theme.accentDim
                             : pcHover.hovered ? Theme.surfaceAlt : Theme.surface
                        border.color: Theme.border
                        Text {
                            anchors.centerIn: parent
                            text: parent.modelData
                            color: page.paneCount === parent.modelData ? Theme.text : Theme.textMuted
                            font.pixelSize: 12
                        }
                        HoverHandler { id: pcHover }
                        TapHandler { onTapped: page.setPaneCount(parent.modelData) }
                        ToolTip {
                            visible: pcHover.hovered
                            delay: 500
                            x: (parent.width - width) / 2
                            y: parent.height + 6
                            contentItem: Text {
                                text: modelData === 1 ? qsTr("Single camera")
                                    : qsTr("Synced 4-camera grid")
                                color: Theme.text; font.pixelSize: 11
                            }
                            background: Rectangle { color: Theme.surfaceAlt
                                                    border.color: Theme.border; radius: 4 }
                        }
                    }
                }
                Item { Layout.fillWidth: true }
                Text {
                    id: statusText
                    text: qsTr("Select a date")
                    color: Theme.textMuted
                    font.pixelSize: 12
                }
            }

            Rectangle {
                id: videoBox
                visible: page.paneCount === 1
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Theme.paneBackground
                border.color: Theme.border

                // Sidebar drops work in single-pane mode too: switch to that
                // camera (through the combo, so the resume-at-playhead path in
                // its change handler runs exactly as if it had been picked).
                property bool dropTarget: false
                DropArea {
                    anchors.fill: parent
                    keys: ["reolink/camera"]
                    onEntered: videoBox.dropTarget = true
                    onExited: videoBox.dropTarget = false
                    onDropped: (drop) => {
                        videoBox.dropTarget = false;
                        if (drop.source && drop.source.deviceRow >= 0)
                            deviceCombo.currentIndex = drop.source.deviceRow;
                    }
                }
                Rectangle {
                    anchors.fill: parent
                    visible: videoBox.dropTarget
                    color: Theme.accent
                    opacity: 0.18
                    border.color: Theme.accent
                    border.width: 2
                    z: 50
                }

                // Digital zoom on the footage: wheel to zoom, drag to pan when
                // zoomed — the same interaction as a live pane's video.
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
                        visible: page.hasPicture
                        orientation: page.camRotation
                        transform: [
                            Scale {
                                origin.x: video.width / 2
                                origin.y: video.height / 2
                                xScale: videoBox.zoom
                                yScale: videoBox.zoom
                            },
                            Translate { x: videoBox.panX; y: videoBox.panY }
                        ]
                    }

                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton
                        property real lastX: 0
                        property real lastY: 0
                        cursorShape: videoBox.zoom > 1.0 ? Qt.OpenHandCursor : Qt.ArrowCursor
                        // Pin the zoomed footage to the viewport edges (no panning
                        // it off into empty space; zooming out reels it back in).
                        function clampPan() {
                            var mx = Math.max(0, (video.contentRect.width * videoBox.zoom - video.width) / 2);
                            var my = Math.max(0, (video.contentRect.height * videoBox.zoom - video.height) / 2);
                            videoBox.panX = Math.max(-mx, Math.min(mx, videoBox.panX));
                            videoBox.panY = Math.max(-my, Math.min(my, videoBox.panY));
                        }
                        onPressed: (m) => { lastX = m.x; lastY = m.y; }
                        onPositionChanged: (m) => {
                            if (videoBox.zoom > 1.0 && (m.buttons & Qt.LeftButton)) {
                                videoBox.panX += (m.x - lastX);
                                videoBox.panY += (m.y - lastY);
                                lastX = m.x; lastY = m.y;
                                clampPan();
                            }
                        }
                        onWheel: (w) => {
                            var z = videoBox.zoom * (w.angleDelta.y > 0 ? 1.15 : 0.87);
                            videoBox.zoom = Math.max(1.0, Math.min(8.0, z));
                            if (videoBox.zoom <= 1.0) { videoBox.panX = 0; videoBox.panY = 0; }
                            else clampPan();
                        }
                    }
                }

                // Zoom badge
                Rectangle {
                    visible: videoBox.zoom > 1.01 && player.state === StreamPlayer.Streaming
                    anchors.top: parent.top; anchors.left: parent.left; anchors.margins: 6
                    radius: 3; color: "#80000000"
                    width: zoomBadge.implicitWidth + 12; height: zoomBadge.implicitHeight + 6
                    Text {
                        id: zoomBadge; anchors.centerIn: parent
                        text: videoBox.zoom.toFixed(1) + "×"
                        color: Theme.accent; font.pixelSize: 11
                    }
                }

                // Retry on connection error: NVRs are connection-limited and may
                // momentarily refuse the playback stream.
                StreamPlayer { id: player; videoSink: video.videoSink; retryOnError: true
                               speed: page.playSpeed
                               // Sound only at 1x: sped-up audio is noise and overruns the buffer.
                               audioEnabled: page.audioOn && page.paneCount === 1 && page.playSpeed === 1
                               // Its first frame is on screen: the picture is this selection's.
                               onStateChanged: if (state === StreamPlayer.Streaming) page._picKey = page._selKey }

                // Event jump with no footage: show the event's snapshot instead,
                // so you still see what triggered it.
                Rectangle {
                    id: missedView
                    anchors.fill: parent
                    visible: page.missedEvent !== null && player.state !== StreamPlayer.Streaming
                    color: Theme.paneBackground
                    z: 5
                    property string savedPath: ""
                    Connections {
                        target: page
                        function onMissedEventChanged() { missedView.savedPath = ""; }
                    }
                    Image {
                        anchors.fill: parent
                        source: page.missedEvent && page.missedEvent.thumbnail
                                ? "file://" + page.missedEvent.thumbnail : ""
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        opacity: 0.7
                    }
                    // Caption along the bottom, so the picture itself stays clear.
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 16
                        radius: Theme.radius
                        color: "#cc0d141b"
                        border.color: Theme.border
                        width: missedCol.implicitWidth + 32
                        height: missedCol.implicitHeight + 20
                        Column {
                            id: missedCol
                            anchors.centerIn: parent
                            spacing: 4
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: qsTr("No recording available")
                                color: Theme.text; font.pixelSize: 15; font.bold: true
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: page.missedEvent ? page.missedEvent.detail : ""
                                color: Theme.textMuted; font.pixelSize: 12
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                visible: !!(page.missedEvent && page.missedEvent.thumbnail)
                                text: qsTr("Showing the snapshot taken at the event")
                                color: Theme.textMuted; font.pixelSize: 10
                            }
                            // Keep the event picture alongside the other snapshots.
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                visible: !!(page.missedEvent && page.missedEvent.thumbnail)
                                width: saveLbl.implicitWidth + 24; height: 28
                                radius: Theme.radius
                                color: missedView.savedPath.length > 0 ? Theme.accentDim
                                     : saveHover.hovered ? Theme.surfaceAlt : Theme.surface
                                border.color: missedView.savedPath.length > 0 ? Theme.accent : Theme.border
                                Text {
                                    id: saveLbl
                                    anchors.centerIn: parent
                                    text: missedView.savedPath.length > 0 ? qsTr("\u2713 Saved")
                                                                          : qsTr("\u25C9 Save snapshot")
                                    color: Theme.text; font.pixelSize: 12
                                }
                                HoverHandler { id: saveHover }
                                TapHandler {
                                    onTapped: {
                                        if (missedView.savedPath.length > 0) return; // already kept
                                        var ev = page.missedEvent;
                                        var saved = Events.saveEventSnapshot(ev.thumbnail, ev.camera, ev.timestamp);
                                        missedView.savedPath = saved;
                                        statusText.text = saved.length > 0 ? qsTr("Snapshot saved: %1").arg(saved)
                                                                           : qsTr("Couldn't save the snapshot");
                                    }
                                }
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                visible: missedView.savedPath.length > 0
                                text: missedView.savedPath
                                color: Theme.textMuted; font.pixelSize: 10
                            }
                        }
                    }
                }

                Column {
                    anchors.centerIn: parent
                    spacing: Theme.spacing
                    visible: player.state !== StreamPlayer.Streaming && page.missedEvent === null
                    BusyIndicator {
                        anchors.horizontalCenter: parent.horizontalCenter
                        running: player.state === StreamPlayer.Connecting
                        visible: running; width: 32; height: 32
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        // Not over a paused or stopped picture: the hint is for an empty view.
                        visible: player.state === StreamPlayer.Error || !page.hasPicture
                        color: player.state === StreamPlayer.Error ? Theme.danger : Theme.textMuted
                        font.pixelSize: 12
                        text: player.state === StreamPlayer.Error ? player.errorString
                            : qsTr("Click a recording on the timeline to play")
                    }
                }
            }

            // ---- Synced 4-camera grid (paneCount === 4) --------------------
            // A pane belongs to a CAMERA and is positioned by its slot — the
            // same architecture as the live grid. Rearranging moves the pane,
            // stream and all; a swap of two playing cameras reconnects nothing.
            // Only a camera newly entering the grid opens a stream (and the one
            // it displaces stops via the visibility handler in PlaybackPane).
            Item {
                id: gridBox
                visible: page.paneCount === 4
                Layout.fillWidth: true
                Layout.fillHeight: true

                readonly property real cw: (width - 4) / 2
                readonly property real ch: (height - 4) / 2
                function slotX(s) { return (s % 2) * (cw + 4); }
                function slotY(s) { return Math.floor(s / 2) * (ch + 4); }

                // Empty cells: drop targets for slots no camera occupies.
                Repeater {
                    model: 4
                    PlaybackPane {
                        required property int index
                        visible: page.gridRows[index] === undefined || page.gridRows[index] < 0
                        width: gridBox.cw
                        height: gridBox.ch
                        x: gridBox.slotX(index)
                        y: gridBox.slotY(index)
                        deviceRow: -1
                        paneIndex: index
                        playheadSecs: page.playheadSecs
                        onCameraRequested: (row) => page.assignGridPane(index, row)
                        onCameraDropped: (pane, row) => page.assignGridPane(pane, row)
                    }
                }

                Repeater {
                    id: paneRepeater
                    model: Devices
                    PlaybackPane {
                        id: pbPane
                        required property int index
                        required property string name
                        required property int rotationOverride
                        readonly property int slot: page.gridRows.indexOf(index)
                        readonly property bool isMax: page.maximizedRow === index
                        speed: page.playSpeed
                        visible: slot >= 0
                        width: isMax ? gridBox.width : gridBox.cw
                        height: isMax ? gridBox.height : gridBox.ch
                        x: isMax ? 0 : (slot >= 0 ? gridBox.slotX(slot) : 0)
                        y: isMax ? 0 : (slot >= 0 ? gridBox.slotY(slot) : 0)
                        z: isMax ? 10 : 0
                        deviceRow: index      // fixed: the pane follows its camera
                        paneIndex: slot
                        label: name
                        viewRotation: rotationOverride
                        segments: page.gridSegs[index] || []
                        playheadSecs: page.playheadSecs
                        // HD only while maximized; restoring forces SD (the pane
                        // handles the switch-back itself when this goes false).
                        showHdToggle: isMax
                        audioOn: page.audioOn && page.paneCount === 4 && page.audioRow === index
                        dayEpoch: new Date(page.selYear, page.selMonth - 1,
                                           page.selDay, 0, 0, 0).getTime() / 1000
                        onStreamingChanged: page.countStreaming()
                        onDoubleClicked: page.maximizedRow = isMax ? -1 : index
                        onCameraRequested: (row) => page.assignGridPane(slot, row)
                        onCameraDropped: (pane, row) => page.assignGridPane(pane, row)
                        // Slide to the new cell (or grow to full size) so the
                        // change reads as movement.
                        Behavior on x { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                        Behavior on y { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                        Behavior on width { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                        Behavior on height { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                    }
                }
            }

            // Test hook: RL_MOCK_RECORDINGS seeds the timeline so its two-tone
            // rendering can be verified without a real NVR.
            Component.onCompleted: {
                if (typeof playbackGrid !== "undefined" && playbackGrid)
                    Qt.callLater(function () { page.setPaneCount(4); });
                if (typeof mockRecordings !== "undefined" && mockRecordings) {
                    timeline.segments = [
                        { start: 3600, end: 12600, type: "timer", name: "a" },
                        { start: 14400, end: 15000, type: "alarm", name: "b" },
                        { start: 28800, end: 43200, type: "timer", name: "c" },
                        { start: 45000, end: 45600, type: "alarm", name: "d" },
                        { start: 61200, end: 79200, type: "timer", name: "e" }
                    ];
                    page.playheadSecs = 32400;
                    statusText.text = "5 recordings (mock)";
                }
            }

            Timeline {
                id: timeline
                Layout.fillWidth: true
                position: page.playheadSecs
                events: page.shownEvents
                shownKinds: page.shownKinds
                selecting: page.clipMode
                onSeek: (seconds) => page.playheadSecs = seconds  // move playhead only
                onCommit: (seconds) => page.playAt(seconds)       // start playback on release
            }

            // Export range bar: shown while picking a clip on the timeline.
            Rectangle {
                Layout.fillWidth: true
                visible: page.clipMode && page.paneCount === 1
                implicitHeight: 34
                radius: Theme.radius
                color: Theme.surface
                border.color: Theme.accent
                component BarBtn: Rectangle {
                    property string label: ""
                    property bool on: false
                    property bool enabledBtn: true
                    signal clicked()
                    width: bbText.implicitWidth + 18; height: 26; radius: Theme.radius
                    color: on ? Theme.accent : (bbHover.hovered && enabledBtn ? Theme.surfaceAlt : Theme.surface)
                    border.color: on ? Theme.accent : Theme.border
                    opacity: enabledBtn ? 1 : 0.45
                    Text { id: bbText; anchors.centerIn: parent; text: parent.label
                           color: parent.on ? "white" : Theme.text; font.pixelSize: 12 }
                    HoverHandler { id: bbHover }
                    TapHandler { onTapped: if (parent.enabledBtn) parent.clicked() }
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 6
                    spacing: 6
                    Text {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        color: Theme.text
                        font.pixelSize: 12
                        text: timeline.hasSelection
                              ? qsTr("Clip %1 \u2013 %2  \u00B7  %3   (drag across the timeline, or drag an edge)")
                                    .arg(page.hms(timeline.selStart)).arg(page.hms(timeline.selEnd))
                                    .arg(page.spanText(timeline.selEnd - timeline.selStart))
                              : qsTr("Drag across the timeline to pick the clip")
                    }
                    BarBtn { label: qsTr("Save to: %1").arg(page.shortPath(page.exportFolderShown))
                             onClicked: exportFolderDialog.open() }
                    BarBtn { label: "HD"; on: page.clipHd; onClicked: page.clipHd = true }
                    BarBtn { label: "SD"; on: !page.clipHd; onClicked: page.clipHd = false }
                    BarBtn {
                        label: qsTr("Save clip")
                        enabledBtn: timeline.hasSelection && !exportBtn.busy
                        onClicked: {
                            page.exportRange(timeline.selStart, timeline.selEnd, page.clipHd);
                            page.clipMode = false;
                        }
                    }
                    BarBtn { label: qsTr("Cancel"); onClicked: page.clipMode = false }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing
                component Ctl: Rectangle {
                    property string glyph: ""
                    property string tip: ""
                    signal activated()
                    width: 34; height: 30; radius: Theme.radius
                    color: cHover.hovered ? Theme.surfaceAlt : Theme.surface
                    border.color: Theme.border
                    Text { anchors.centerIn: parent; text: parent.glyph; color: Theme.text; font.pixelSize: 14 }
                    HoverHandler { id: cHover }
                    ToolTip {
                        visible: cHover.hovered && tip !== ""
                        delay: 500
                        x: (parent.width - width) / 2
                        y: -height - 8
                        contentItem: Text { text: tip; color: Theme.text; font.pixelSize: 11 }
                        background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                    }
                    TapHandler { onTapped: parent.activated() }
                }
                // Play/pause resumes at the current playhead in the active quality
                // (a StreamPlayer session is one-shot, so "play" re-opens the stream).
                // In grid mode the one control drives every pane.
                Ctl {
                    readonly property bool playing: page.paneCount === 4
                        ? page.streamingPanes > 0
                        : player.state === StreamPlayer.Streaming
                    glyph: playing ? "⏸" : "▶"
                    tip: playing ? qsTr("Pause") : qsTr("Play")
                    onActivated: {
                        if (playing) {
                            page._suppressResume = true;
                            if (page.paneCount === 4) page.stopAllPanes();
                            else player.stop();
                        } else {
                            page.playAt(page.playheadSecs);
                        }
                    }
                }
                Ctl { glyph: "⏹"; tip: qsTr("Stop")
                      onActivated: { page._suppressResume = true;
                                     player.stop(); page.stopAllPanes(); } }
                Ctl {
                    glyph: page.audioOn ? "🔊" : "🔈"
                    tip: !page.audioOn
                         ? (page.paneCount === 4 ? qsTr("Sound (from the maximized camera, else the top-left one)")
                                                 : qsTr("Sound"))
                         : (page.paneCount === 1 && player.state === StreamPlayer.Streaming && !player.hasAudio)
                           ? qsTr("This recording has no audio")
                           : qsTr("Mute")
                    onActivated: page.audioOn = !page.audioOn
                }
                // Playback speed: 1x, 2x, 4x, 8x, 10x, 16x. Sound plays at 1x only.
                Ctl {
                    id: speedCtl
                    width: 46
                    glyph: page.playSpeed + "\u00D7"
                    tip: page.playSpeed === 1 ? qsTr("Playback speed")
                                              : qsTr("Playback speed (sound off above 1\u00D7)")
                    onActivated: speedMenu.popup(speedCtl, 0, -speedMenu.implicitHeight)
                    ThemedMenu {
                        id: speedMenu
                        Instantiator {
                            model: page.playSpeeds
                            delegate: ThemedMenuItem {
                                implicitWidth: 120
                                required property var modelData
                                text: modelData + "\u00D7"
                                checkable: true
                                checked: page.playSpeed === modelData
                                onTriggered: page.playSpeed = modelData
                            }
                            onObjectAdded: (index, object) => speedMenu.insertItem(index, object)
                            onObjectRemoved: (index, object) => speedMenu.removeItem(object)
                        }
                    }
                }
                // Export: save a main-stream MP4 of the moment at the playhead.
                // Single-pane only — it targets THE camera, and grid mode has four.
                Rectangle {
                    id: exportBtn
                    visible: page.paneCount === 1
                    property bool busy: false
                    property real progress: 0
                    width: expRow.implicitWidth + 18; height: 30; radius: Theme.radius
                    color: expHover.hovered && !busy ? Theme.surfaceAlt : Theme.surface
                    border.color: Theme.border
                    Row {
                        id: expRow
                        anchors.centerIn: parent
                        spacing: 5
                        BusyIndicator { visible: exportBtn.busy; running: visible
                                        width: 14; height: 14
                                        anchors.verticalCenter: parent.verticalCenter }
                        Text { text: exportBtn.busy
                                     ? qsTr("Exporting %1%  \u2715").arg(Math.round(exportBtn.progress * 100))
                                     : qsTr("Export clip")
                               color: Theme.text; font.pixelSize: 12
                               anchors.verticalCenter: parent.verticalCenter }
                        Text { visible: !exportBtn.busy; text: "\u25be"; color: Theme.textMuted
                               font.pixelSize: 10; anchors.verticalCenter: parent.verticalCenter }
                    }
                    HoverHandler { id: expHover }
                    // While busy, a click cancels; what was saved so far is kept.
                    TapHandler { onTapped: exportBtn.busy ? Devices.cancelExport() : exportMenu.popup() }
                    ThemedMenu {
                        id: exportMenu
                        ThemedMenuItem { text: qsTr("15 seconds"); onTriggered: page.exportClip(15) }
                        ThemedMenuItem { text: qsTr("30 seconds"); onTriggered: page.exportClip(30) }
                        ThemedMenuItem { text: qsTr("1 minute");  onTriggered: page.exportClip(60) }
                        ThemedMenuItem { text: qsTr("2 minutes"); onTriggered: page.exportClip(120) }
                        ThemedMenuItem { text: qsTr("5 minutes"); onTriggered: page.exportClip(300) }
                        ThemedMenuItem { text: qsTr("10 minutes"); onTriggered: page.exportClip(600) }
                        ThemedMenuSeparator {}
                        ThemedMenuItem { text: qsTr("Select range\u2026"); onTriggered: page.startClipMode() }
                        ThemedMenuSeparator {}
                        ThemedMenuItem { text: qsTr("Save to: %1\u2026").arg(page.shortPath(page.exportFolderShown))
                                         onTriggered: exportFolderDialog.open() }
                    }
                }
                Item { Layout.fillWidth: true }
                // Detection filter: which kinds of marker the timeline shows, with
                // the day's count of each. "Other" (doorbell, package, line
                // crossing…) only appears when there is some.
                Row {
                    spacing: 4
                    Repeater {
                        model: page.markerKinds
                        delegate: Rectangle {
                            id: kindChip
                            required property var modelData
                            readonly property bool on: page.shownKinds[modelData.key] === true
                            readonly property int count: page.kindCounts[modelData.key] || 0
                            visible: modelData.key !== "other" || count > 0
                            width: chipRow.implicitWidth + 20
                            height: 30
                            radius: 15
                            color: on ? (chipHover.hovered ? Theme.border : Theme.surfaceAlt)
                                      : (chipHover.hovered ? Theme.surfaceAlt : "transparent")
                            border.color: on ? timeline.kindColors[modelData.key] : Theme.border
                            opacity: on ? 1 : 0.6
                            Row {
                                id: chipRow
                                anchors.centerIn: parent
                                spacing: 6
                                Rectangle {
                                    width: 8; height: 8; radius: 4
                                    anchors.verticalCenter: parent.verticalCenter
                                    color: kindChip.on ? timeline.kindColors[kindChip.modelData.key] : "transparent"
                                    border.color: timeline.kindColors[kindChip.modelData.key]
                                }
                                Text {
                                    text: kindChip.modelData.label
                                    color: kindChip.on ? Theme.text : Theme.textMuted
                                    font.pixelSize: 12
                                    font.strikeout: !kindChip.on
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Text {
                                    text: kindChip.count
                                    color: Theme.textMuted
                                    font.pixelSize: 11
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }
                            HoverHandler { id: chipHover; cursorShape: Qt.PointingHandCursor }
                            TapHandler { onTapped: page.toggleKind(kindChip.modelData.key) }
                            ToolTip {
                                visible: chipHover.hovered
                                delay: 500
                                x: (parent.width - width) / 2
                                y: -height - 8
                                contentItem: Text {
                                    text: kindChip.on ? qsTr("Hide markers: %1").arg(kindChip.modelData.label)
                                                      : qsTr("Show markers: %1").arg(kindChip.modelData.label)
                                    color: Theme.text; font.pixelSize: 11
                                }
                                background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                            }
                        }
                    }
                }
                // Quality toggle: SD = light sub-stream (FLV) scrubbing; HD = full-res
                // main stream over native Baichuan. Grid mode is forced to the sub
                // stream (as in the official client): the device budget allows only
                // 2 concurrent main streams, and a 4-pane grid would blow past it.
                Rectangle {
                    visible: page.paneCount === 1
                    width: 52; height: 30; radius: Theme.radius
                    color: page.hdMode ? Theme.accent : (hdHover.hovered ? Theme.surfaceAlt : Theme.surface)
                    border.color: page.hdMode ? Theme.accent : Theme.border
                    Text {
                        anchors.centerIn: parent
                        text: page.hdMode ? qsTr("HD") : qsTr("SD")
                        color: page.hdMode ? Theme.window : Theme.text
                        font.pixelSize: 12; font.bold: true
                    }
                    HoverHandler { id: hdHover }
                    ToolTip {
                        visible: hdHover.hovered
                        delay: 500
                        x: (parent.width - width) / 2
                        y: -height - 8
                        contentItem: Text {
                            text: page.hdMode ? qsTr("Switch to SD (light scrubbing)")
                                              : qsTr("Switch to HD (full resolution)")
                            color: Theme.text; font.pixelSize: 11
                        }
                        background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                    }
                    TapHandler {
                        onTapped: {
                            page.hdMode = !page.hdMode;
                            // Re-play the current moment in the newly selected quality.
                            if (player.state === StreamPlayer.Streaming
                                || player.state === StreamPlayer.Connecting)
                                page.playAt(page.playheadSecs);
                        }
                    }
                }
            }
        }

        // ---- Right: calendar ----
        Rectangle {
            Layout.preferredWidth: 240
            Layout.fillHeight: true
            color: Theme.surface
            border.color: Theme.border
            radius: Theme.radius

            MonthCalendar {
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: Theme.spacing
                year: page.calYear
                month: page.calMonth
                selDay: page.calYear === page.selYear && page.calMonth === page.selMonth
                        ? page.selDay : -1
                markedDays: page.recordingDays
                onMonthStepped: (y, m) => page.showMonth(y, m, true)
                onDateSelected: (y, m, d) => {
                    page.selYear = y; page.selMonth = m; page.selDay = d;
                    // Cached per-camera days are for the OLD date; a stale entry
                    // would make assignGridPane skip the search for a camera
                    // re-entering the grid and play the wrong day.
                    page.gridSegs = ({});
                    page.gridEvents = ({});
                    page.dayEvents = [];
                    page.refresh();
                }
            }
        }
    }
}
