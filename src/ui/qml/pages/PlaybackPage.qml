import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tints the control icons
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core
import "../components/TimeText.js" as TimeText
import "../components/ZoomPan.js" as ZoomPan

// Playback: pick a device + date, search the day's recordings, scrub the
// two-tone timeline, and play a segment. Frame-accurate in-file seeking is a
// follow-up (needs seek support in StreamPlayer); clicking a segment plays it.
Item {
    id: page

    property int deviceRow: -1
    // A camera in privacy mode with no playback going shows a cleared cell,
    // no cover, no state text.
    property bool inPrivacy: false
    function refreshPrivacy() { inPrivacy = deviceRow >= 0 && Devices.privacyModeOn(deviceRow); }
    readonly property bool privacyCell: inPrivacy && player.state !== StreamPlayer.Streaming
                                        && player.state !== StreamPlayer.Connecting
                                        && player.state !== StreamPlayer.Error
    Connections {
        target: Devices
        function onPrivacyModeChanged(row) {
            if (row === page.deviceRow)
                page.refreshPrivacy();
        }
    }
    property int selYear: 2026
    property int selMonth: 7
    property int selDay: 9
    // Detailed log (Settings → General): what the user did, so a log shows
    // which page or camera was up when something went wrong.
    function camName(row) { return row >= 0 ? (Devices.cameraInfo(row).name || ("row " + row)) : "none"; }
    on_SelKeyChanged: if (deviceRow >= 0)
        Logs.uiDebug(["playback:", camName(deviceRow), selYear + "-" + selMonth + "-" + selDay].join(" "))

    // Default the date to today.
    Component.onCompleted: {
        var now = new Date();
        selYear = now.getFullYear();
        selMonth = now.getMonth() + 1;
        selDay = now.getDate();
        calYear = selYear;
        calMonth = selMonth;
        if (deviceRow >= 0)
            Devices.fetchFeature(deviceRow, "playbackEventGates");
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
    // Months whose days (wire 142) were asked for since the page was entered,
    // answered or not: a failed month isn't asked again for a day picked in
    // it; entry, retry, camera / storage change and a month shown still do.
    property var _daysAsked: ({})
    function askDays(row, y, m) {
        var asked = page._daysAsked;
        asked[page._daysKey(row, y, m)] = true;
        Devices.searchRecordingDays(row, y, m);
    }
    // In grid mode the calendar follows the first pane's camera.
    function calRow() { return page.paneCount === 4 ? page.idRow(page.gridRows[0]) : page.deviceRow; }
    // Keyed by camera (host id and channel): rows move when devices come or go.
    function _daysKey(row, y, m) {
        var c = Devices.cameraInfo(row);
        var cam = c && c.hostId !== undefined ? c.hostId + ":" + c.channel : "row" + row;
        return cam + "/" + y + "-" + m;
    }
    function showMonth(y, m, search) {
        page.calYear = y;
        page.calMonth = m;
        var row = page.calRow();
        page.recordingDays = page._dayCache[page._daysKey(row, y, m)] || [];
        if (search && row >= 0)
            page.askDays(row, y, m);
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
    onHdModeChanged: Logs.uiDebug(["playback: HD", hdMode ? "on" : "off"].join(" "))
    // Play the recording's sound. In the 4-pane grid only one camera is heard:
    // the maximized one, else the top-left pane.
    property bool audioOn: false
    readonly property int audioRow: page.maximizedRow >= 0 ? page.maximizedRow : page.gridRows[0]
    // Some camera firmware closes /flv when HTTPS is enabled. After the first
    // FLV failure the page uses the native Baichuan sub stream for playback.
    property bool useBaichuan: false
    // Recorded-playback speed: 0.25x, 0.5x, 1x, and 2x..16x when the device
    // speeds replay up (capReplaySpeed: bit 0 the host's disk, bit 1 the
    // camera's SD card).
    readonly property bool speedUp: ((deleteInfo.capReplaySpeed || 0) & (sdCard ? 2 : 1)) !== 0
    readonly property var playSpeeds: speedUp ? [0.25, 0.5, 1, 2, 4, 8, 16] : [0.25, 0.5, 1]
    property real playSpeed: 1
    property bool _spedUp: false // past 1x at the last change
    onPlaySpeedChanged: {
        var was = _spedUp;
        _spedUp = playSpeed > 1;
        // The two lenses' sessions differ either side of 1x (binocularV2).
        if (_spedUp !== was && page.binocular && page.paneCount === 1)
            Qt.callLater(page.replayCurrent); // after binocularV2 follows
    }
    onPlaySpeedsChanged: if (playSpeeds.indexOf(playSpeed) < 0) playSpeed = 1
    // The single pane's picture is shown only while it belongs to the current
    // camera and day: a paused or stopped session keeps its last frame (with
    // no hint over it), but switching camera or day doesn't leave the old one
    // on screen. Keyed on the player's state, which it always reports, rather
    // than framesDecoded, which drops to 0 on stop() without notifying.
    readonly property string _selKey: deviceRow + "/" + selYear + "-" + selMonth + "-" + selDay
                                      + "/" + (sdCard ? "sd" : "disk") + "/" + lens + (trackOn ? "/track" : "")
    property string _picKey: ""
    readonly property bool hasPicture: _picKey !== "" && _picKey === _selKey
    // ---- Storage medium: the host's disk ("Home Hub") or the camera's own
    // card ("microSD Card"), where the host sets <replayIpcVersion> bit 0
    // (capReplayIpc). DeviceManager sends the searches and playback then.
    // ----
    property bool sdCard: false
    // ---- Auto Framing: a lens whose capReplayFeatureTrack bit is set plays
    // its tracking stream while this is on
    // (DeviceManager::setPlaybackFeatureTrack, saved per channel). Shown when
    // some lens supports it. ----
    signal openAutoTrackSettings(int row)
    signal toastRequested(string message)
    readonly property int trackLenses: deviceRow >= 0 && paneCount === 1
                                       ? (Devices.cameraInfo(deviceRow).capReplayFeatureTrack || 0) : 0
    property bool trackOn: false
    // The playing lens shows its tracking stream (selected stream type 6).
    readonly property bool trackStream: trackOn && ((trackLenses >> (dualLens ? lens : 0)) & 1) === 1
    // The day's search for the shown lens has answered (the "no recording"
    // cell state needs a finished search).
    property string _searchedKey: ""
    function markSearched(row, failed) {
        if (row !== page.deviceRow)
            return;
        page._searchedKey = page._dayKeyNow;
        page._setDayState(failed === true ? "failed" : "loaded");
    }
    // The shown day's search: "searching", "loaded" or "failed" for
    // _dayStateKey (the camera, day, storage and lens it was for); "" when
    // none ran for what is shown now. onDataChanged searches again only
    // after a failure or when none ran, so a day with no footage isn't
    // searched again on every row change, nor one whose search still runs.
    readonly property string _dayKeyNow: _selKey + "/" + lens
    property string _dayStateKey: ""
    property string _dayState: ""
    function _setDayState(st) { page._dayStateKey = page._dayKeyNow; page._dayState = st; }
    readonly property string dayStateNow: _dayStateKey === _dayKeyNow ? _dayState : ""
    // A day search's answer is for the shown day (an older click's is not).
    function isShownDay(y, m, d) { return y === page.selYear && m === page.selMonth && d === page.selDay; }
    // Grid pane ids whose day search is still running.
    property var _gridSearching: ({})
    function _setGridSearching(id, on) {
        var g = Object.assign({}, page._gridSearching);
        if (on) g[id] = true; else delete g[id];
        page._gridSearching = g;
    }
    // Keep the moment, search again with the new stream, play on if it was
    // playing.
    function pickTrack(on) {
        if (page.deviceRow < 0 || on === page.trackOn)
            return;
        Devices.setPlaybackFeatureTrack(page.deviceRow, on);
        page.trackOn = on;
        page.switchTimelineLens();
    }
    function showTrackSelector() {
        trackDialog.selectedIndex = page.trackOn ? 0 : 1;
        trackDialog.open();
    }
    // The grid plays each camera from its host's disk (no storage switch there).
    onPaneCountChanged: if (paneCount !== 1 && sdCard) {
        Devices.setPlaybackSdCard(deviceRow, false);
        sdCard = false;
    }
    function pickStorage(sd) {
        if (page.deviceRow < 0 || sd === page.sdCard)
            return;
        // Stop, then search again.
        page._suppressResume = true;
        player.stop();
        Devices.setPlaybackSdCard(page.deviceRow, sd);
        page.sdCard = sd;
        page.refresh(true);   // the month's days are per storage too
    }
    onDeviceRowChanged: {
        refreshLensCounts();
        refreshPrivacy();
        useBaichuan = false; // that was the previous camera's firmware
        _pushPlaybackFiles();
        dayEvents = [];      // and those were its detections
        lens = 0;            // and that was its lens
        sdCard = deviceRow >= 0 && Devices.playbackSdCard(deviceRow); // and its storage
        listMode = typeof playbackListMode !== "undefined" && playbackListMode;
        trackOn = deviceRow >= 0 && Devices.playbackFeatureTrack(deviceRow); // and Auto Framing
        fishDrag = false;
        loadFishState();     // and its fish mode choice
        if (deviceRow >= 0)  // the Event Type rows it supports
            Devices.fetchFeature(deviceRow, "playbackEventGates");
    }
    // Dual-lens camera (lensCount 2, e.g. the X16): which lens plays.
    // mobileStream in SD, externStream in HD (DeviceManager::startBaichuan).
    // The timeline shows the playing lens's own recordings: the NVR's
    // mobileStream/externStream files differ from main/sub.
    property int lens: 0
    readonly property bool dualLens: paneCount === 1 && rowIsDual(deviceRow)
    // The second lens is a channel of its own (a camera added directly, e.g.
    // a TrackMix): its recordings are that channel's plain main and sub ones.
    readonly property bool lens2Own: dualLens && _lens2Own(deviceRow)
    function _lens2Own(row) {
        var ch = Devices.cameraInfo(row).lens2Channel;
        return ch !== undefined && ch >= 0;
    }
    function _lens2HdOf(row) { return !!Devices.cameraInfo(row).replayExternStream || _lens2Own(row); }
    // Without it, SD only.
    readonly property bool lens2Hd: dualLens && _lens2HdOf(deviceRow)
    // Device row -> the lenses to show (cameraInfo viewLensCount), re-read
    // when the model changes, as in Live View: a camera's row is there before
    // its login has told how many it has. Returns whether something changed.
    property var lensCounts: ({})
    function refreshLensCounts() {
        var m = ({}), changed = false;
        for (var r = 0; r < Devices.count; ++r) {
            m[r] = Devices.cameraInfo(r).viewLensCount || 1;
            changed = changed || m[r] !== lensCounts[r];
        }
        if (changed || Object.keys(lensCounts).length !== Devices.count) {
            lensCounts = m;
            return true;
        }
        return false;
    }
    // The model changed: a camera that turns out to have a second lens gets
    // its cell, and that lens's day search.
    function followLensCounts() {
        var was = page.dualLens;
        if (!page.refreshLensCounts())
            return;
        if (page.paneCount === 4) {
            page.initGridRows();
            for (var i = 0; i < page.gridRows.length; i++) {
                var id = page.gridRows[i];
                if (id >= 1000 && page.gridSegs[id] === undefined && page._gridSearching[id] !== true)
                    page.searchGridId(id);
            }
        } else if (page.dualLens !== was
                   && (page.dayStateNow === "searching" || page.dayStateNow === "loaded")) {
            page.switchTimelineLens(); // the search that ran was for one lens
        }
    }
    readonly property bool multiGroup: dualLens && !Devices.cameraInfo(deviceRow).standalone
    readonly property bool hdLocked: multiGroup ? !lens2Hd : (lens === 1 && dualLens && !lens2Hd)
    readonly property bool playingHd: hdMode && !hdLocked
    // Both lenses at once, in two cells: a stand-alone dual-lens camera, or
    // behind an NVR / hub a dual-lens channel when the host has multi-stream
    // replay (<replayVersion> bit 9). One V2 session carries both. Ours also
    // keeps the one-lens view, picked with the Both lenses button.
    property bool bothLenses: true
    // Behind an NVR / hub, or a camera whose second lens is a channel of its
    // own (lens2Own): then always one session per lens.
    // The camera's SD card stays one lens: the second lens has no SD search
    // here.
    readonly property bool binocularAvail: dualLens && !sdCard
                                           && (lens2Own || (multiGroup
                                                            && !!Devices.cameraInfo(deviceRow).multiStreamReplay))
    // One V2 session for both, else one session per lens. Sped up, a shared
    // session sends the first lens's keyframes but every frame of the second,
    // which falls behind and stands still: then each lens has its own.
    readonly property bool binocularV2: binocularAvail && !lens2Own && playSpeed <= 1
                                        && ((Devices.cameraInfo(deviceRow).replayV2 || 0) & 1) !== 0
    readonly property bool binocular: binocularAvail && bothLenses
    // The second lens's cell comes first when only the first lens has
    // pinpoint (the wide lens leads).
    readonly property bool lensSwap: binocular && Devices.cameraInfo(deviceRow).pinpointLens === 0
    property var lens2Segs: []   // the second lens's recordings that day, in binocular
    property var lens2Events: [] // and its alarm clips (its own alarm search)
    readonly property var lens2Shown: withAnimals(lens2Events, lens2Segs)
    // Restart (not seek) the current moment after a lens or quality change:
    // an in-place seek would keep the old session's stream.
    // After a lens or (lens 2) quality change: reload the timeline with that
    // lens's file list, then resume the watched moment from it.
    function switchTimelineLens() {
        if (player.state === StreamPlayer.Streaming || player.state === StreamPlayer.Connecting) {
            page._suppressResume = true;
            player.stop();
            page._pendingPlaySecs = page.playheadSecs;
        }
        page.refresh();
    }
    function replayCurrent() {
        if (player.state !== StreamPlayer.Streaming && player.state !== StreamPlayer.Connecting)
            return;
        page._suppressResume = true;
        player.stop();
        page.playAt(page.playheadSecs);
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

    // ---- Synced multi-camera playback -------------------------------------
    // Up to 4 panes, one calendar and one timeline driving all of them,
    // forced to the sub stream (the device's published budget is 10 sub + 2
    // main, and its spec caps synchronous playback at 4). Sync is one shared
    // playhead asking every camera for the same wall-clock moment — the
    // protocol has no cross-stream sync mechanism.
    property int paneCount: 1
    property var gridRows: [-1, -1, -1, -1]   // pane -> device row
    property var gridSegs: ({})               // device row -> that day's segments
    // Detection markers [{ start, end, kinds }]: the device's own list for the
    // day (Baichuan event search), or what the inbox caught until it answers.
    property var dayEvents: []                // single pane
    property var gridEvents: ({})             // device row -> its markers (grid)
    property var gridEventsUnion: []          // every grid camera's, for the main track
    readonly property var shownEvents: paneCount === 4 ? gridEventsUnion : withAnimals(dayEvents, timeline.segments)
    // Event Type filter. Each shows when the channel's playbackEventGates
    // allow it (single camera), else when the day has such an event (grid: no
    // one camera's gates).
    readonly property var markerKinds: [
        { key: "visitor", label: qsTr("Ring") },
        { key: "visitorAnswered", label: qsTr("Answered Call") },
        { key: "visitorNotAnswered", label: qsTr("Unanswered Call") },
        { key: "md", label: qsTr("Any Motion") },
        { key: "people", label: qsTr("Person") },
        { key: "vehicle", label: eventGates && eventGates.nonmotor ? qsTr("Motor Vehicles") : qsTr("Vehicle") },
        { key: "nonmotor", label: qsTr("Non-motorized Vehicles") },
        { key: "animal", label: qsTr("Animal") },
        { key: "package", label: qsTr("Package") },
        { key: "cry", label: qsTr("Crying Sound") },
        { key: "crossline", label: qsTr("Line Crossing Alert") },
        { key: "intrusion", label: qsTr("Zone Intrusion Alert") },
        { key: "loitering", label: qsTr("Zone Loitering Alert") },
        { key: "legacy", label: qsTr("Forgotten Object") },
        { key: "loss", label: qsTr("Object Removal") },
        { key: "tamper", label: qsTr("Tamper Alert") },
        { key: "unlock", label: qsTr("Unlock") },
        { key: "lmsg", label: qsTr("Visitor Message") },
        { key: "other", label: qsTr("Others") }]
    // Only supported kinds are listed.
    readonly property var animalKinds: [
        { bit: 0x2, label: qsTr("Buck") }, { bit: 0x4, label: qsTr("Bear") },
        { bit: 0x8, label: qsTr("Wild Boar") }, { bit: 0x10, label: qsTr("Fox") },
        { bit: 0x20, label: qsTr("Antlerless Deer") }, { bit: 0x40, label: qsTr("Raccoon") },
        { bit: 0x80, label: qsTr("Turkey") }, { bit: 0x100, label: qsTr("Wolf") },
        { bit: 0x1, label: qsTr("Other") }]
    // The single camera's playbackEventGates range ({ row, gates }), or null.
    property var eventGatesCfg: null
    readonly property var eventGates: paneCount === 1 && eventGatesCfg && eventGatesCfg.row === deviceRow
                                      ? eventGatesCfg.gates : null
    readonly property int animalSupport: eventGates ? (eventGates.animalTypes || 0) : 0
    function kindRowShown(key) {
        return eventGates ? eventGates[key] === true : (kindCounts[key] || 0) > 0;
    }
    function animalRowShown(bit) { return (animalSupport & bit) !== 0; }
    readonly property var hiddenKindList: pbStore.hiddenKinds ? pbStore.hiddenKinds.split(",") : []
    readonly property int hiddenAnimalBits: pbStore.hiddenAnimals
    // A shown row adds its type when ticked; Animal with animal kinds counts
    // as ticked only when every kind is.
    function kindTicked(key) {
        if (key === "animal" && animalSupport !== 0)
            return (hiddenAnimalBits & animalSupport) === 0;
        return hiddenKindList.indexOf(key) < 0;
    }
    function animalTicked(bit) { return (hiddenAnimalBits & bit) === 0; }
    // Ticked row keys, Ring also selecting answered/unanswered (6917529027641081856).
    readonly property var selectedKinds: {
        var out = {}, any = false;
        for (var i = 0; i < markerKinds.length; i++) {
            var k = markerKinds[i].key;
            if (kindRowShown(k) && kindTicked(k)) { out[k] = true; any = true; }
        }
        if (out.visitor) { out.visitorAnswered = true; out.visitorNotAnswered = true; }
        for (var j = 0; j < animalKinds.length; j++)
            if (animalRowShown(animalKinds[j].bit) && animalTicked(animalKinds[j].bit))
                any = true;
        return any ? out : null;   // nothing ticked = everything (confirm -> MAX)
    }
    readonly property bool filterAll: {
        if (!selectedKinds)
            return true;
        for (var i = 0; i < markerKinds.length; i++)
            if (kindRowShown(markerKinds[i].key) && !kindTicked(markerKinds[i].key))
                return false;
        return (hiddenAnimalBits & animalSupport) === 0;
    }
    // The type mask starts all-ones and only rows clear their bit, so "extra"
    // (pir, io, face, sound) always passes; animal kinds match against the
    // clip's merged animal bits.
    function eventPasses(ev) {
        if (filterAll)
            return true;
        var kinds = ev.kinds || [];
        for (var i = 0; i < kinds.length; i++)
            if (kinds[i] === "extra" || selectedKinds[kinds[i]] === true)
                return true;
        return ((ev.animals || 0) & ~hiddenAnimalBits) !== 0;
    }
    function eventColorKind(kinds) {
        var order = timeline.kindOrder;
        for (var i = 0; i < order.length; i++)
            if (kinds.indexOf(order[i]) >= 0 && (filterAll || order[i] === "extra" || selectedKinds[order[i]]))
                return order[i];
        for (var j = 0; j < order.length; j++)
            if (kinds.indexOf(order[j]) >= 0)
                return order[j];
        return "md";
    }
    // An alarm clip takes the animal kinds of the record file it overlaps;
    // that means full containment.
    function withAnimals(evs, segs) {
        if (!segs || segs.length === 0)
            return evs;
        var out = [];
        for (var i = 0; i < evs.length; i++) {
            var e = evs[i], bits = 0;
            for (var j = 0; j < segs.length; j++) {
                var s = segs[j];
                if (s.start <= e.start && s.end >= e.end) { bits = s.animalTypes || 0; break; }
            }
            out.push(bits ? Object.assign({}, e, { animals: bits }) : e);
        }
        return out;
    }
    readonly property var kindCounts: {
        var c = {};
        for (var i = 0; i < shownEvents.length; i++) {
            var k = shownEvents[i].kinds || [];
            for (var j = 0; j < k.length; j++)
                c[k[j]] = (c[k[j]] || 0) + 1;
            var a = shownEvents[i].animals || 0;
            for (var b = 0; b < animalKinds.length; b++)
                if (a & animalKinds[b].bit)
                    c["animal" + animalKinds[b].bit] = (c["animal" + animalKinds[b].bit] || 0) + 1;
        }
        return c;
    }
    function toggleKind(key) {
        if (key === "animal" && animalSupport !== 0) { // All or none
            pbStore.hiddenAnimals = kindTicked("animal") ? (hiddenAnimalBits | animalSupport)
                                                         : (hiddenAnimalBits & ~animalSupport);
            return;
        }
        var hidden = hiddenKindList.slice();
        var i = hidden.indexOf(key);
        if (i >= 0) hidden.splice(i, 1); else hidden.push(key);
        pbStore.hiddenKinds = hidden.join(",");
    }
    function toggleAnimal(bit) { pbStore.hiddenAnimals = hiddenAnimalBits ^ bit; }
    function selectAllKinds() { pbStore.hiddenKinds = ""; pbStore.hiddenAnimals = 0; }
    // Untick every shown row and animal kind. Nothing ticked filters nothing
    // (the dialog's confirm sends MAX), so the timeline keeps every type
    // until a row is ticked again.
    function removeAllKinds() {
        var hidden = [];
        for (var i = 0; i < markerKinds.length; i++)
            if (kindRowShown(markerKinds[i].key)
                && !(markerKinds[i].key === "animal" && animalSupport !== 0)) // kinds below
                hidden.push(markerKinds[i].key);
        pbStore.hiddenKinds = hidden.join(",");
        pbStore.hiddenAnimals = hiddenAnimalBits | animalSupport;
    }
    // Select All is dimmed once every row is ticked, the other button once
    // none is.
    readonly property bool allKindsTicked: selectedKinds !== null && filterAll
    readonly property bool anyKindTicked: selectedKinds !== null
    function inboxMarkers(row) {
        var info = Devices.cameraInfo(row);
        if (!info || info.hostId === undefined)
            return [];
        var dayStart = new Date(page.selYear, page.selMonth - 1, page.selDay).getTime() / 1000;
        return Events.eventMarkersFor(info.hostId, info.channel, dayStart);
    }
    // One event search at a time: they're Baichuan sessions on the same device,
    // which also serves the playback streams.
    // Each entry is one camera and day ({ row, y, m, d, key }), so a day
    // picked while another day's search runs gets its own search.
    property var _eventQueue: []
    property var _eventSearching: null
    function _eventKey(row, y, m, d) { return row + "/" + y + "-" + m + "-" + d; }
    function searchEvents(row) {
        if (row < 0)
            return;
        var key = _eventKey(row, page.selYear, page.selMonth, page.selDay);
        if (_eventSearching && _eventSearching.key === key)
            return;
        for (var i = 0; i < _eventQueue.length; i++)
            if (_eventQueue[i].key === key)
                return;
        _eventQueue = _eventQueue.concat([{ row: row, y: page.selYear, m: page.selMonth, d: page.selDay, key: key }]);
        _nextEventSearch();
    }
    function _nextEventSearch() {
        // A queued day that is no longer shown would only be thrown away.
        while (!_eventSearching && _eventQueue.length > 0) {
            var next = _eventQueue[0];
            _eventQueue = _eventQueue.slice(1);
            if (!page.isShownDay(next.y, next.m, next.d))
                continue;
            _eventSearching = next;
            Devices.searchAlarmEvents(next.row, next.y, next.m, next.d);
        }
    }
    function _eventSearchDone(row, y, m, d) {
        if (_eventSearching && _eventSearching.key === _eventKey(row, y, m, d))
            _eventSearching = null;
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
        property string hiddenKinds: ""     // Event Type rows switched off
        property int hiddenAnimals: 0       // animal kind bits switched off
        // Remember SD/HD across restarts: event jumps and Play use it.
        property alias hdMode: page.hdMode
    }

    // Grid pane ids: a camera's row for its (first) lens, 1000 + row for a
    // dual-lens camera's second lens, as in the live grid. gridRows,
    // gridSegs, maximizedRow and audioRow hold ids; gridEvents stays per
    // camera row (one event index).
    function idRow(id) { return id >= 1000 ? id - 1000 : id; }
    function idLens(id) { return id >= 1000 ? 1 : 0; }
    function rowIsDual(row) { return row >= 0 && (lensCounts[row] || 1) > 1; }
    function gridHasRow(row) { return page.gridRows.indexOf(row) >= 0 || page.gridRows.indexOf(1000 + row) >= 0; }
    function searchGridId(id) {
        page._setGridSearching(id, true);
        if (page.idLens(id) === 1)
            Devices.searchRecordings(page.idRow(id), page.selYear, page.selMonth, page.selDay, 1, false);
        else
            Devices.searchRecordings(id, page.selYear, page.selMonth, page.selDay, 0, false, true);
    }
    // Panes are per-CAMERA-LENS (model: Devices, one repeater per lens), so
    // gridPane(id) is that lens's pane wherever it sits.
    function gridPane(id) {
        return id >= 1000 ? lens2Repeater.itemAt(id - 1000) : paneRepeater.itemAt(id);
    }
    function allPanes() {
        var out = [];
        for (var i = 0; i < paneRepeater.count; i++) {
            var p = paneRepeater.itemAt(i);
            if (p) out.push(p);
        }
        for (i = 0; i < lens2Repeater.count; i++) {
            p = lens2Repeater.itemAt(i);
            if (p && p.slot >= 0) out.push(p);
        }
        return out;
    }
    function stopAllPanes() {
        var panes = allPanes();
        for (var i = 0; i < panes.length; i++)
            panes[i].stopPlayback();
    }
    // A standalone battery camera's online time ran out without the limit
    // ability: the whole connection is dropped, playback included.
    Connections {
        target: Devices
        function onOnlineTimedOut(hostId, closeAll) {
            if (!closeAll || page.deviceRow < 0)
                return;
            var cam = Devices.cameraInfo(page.deviceRow);
            if (cam && cam.hostId === hostId)
                page.stopAllPanes();
        }
    }
    function countStreaming() {
        var n = 0, panes = allPanes();
        for (var i = 0; i < panes.length; i++)
            if (panes[i].streaming) n++;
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
            var row = page.idRow(r);
            var segs = page.gridSegs[r] || [];
            var info = Devices.cameraInfo(row);
            var evs = page.gridEvents[row] || [];
            var laneName = info && info.name ? info.name : qsTr("Camera %1").arg(i + 1);
            if (page.rowIsDual(row))
                laneName += " · " + Devices.lensName(row, page.idLens(r));
            evs = page.withAnimals(evs, segs);
            lanes.push({ name: laneName, segments: segs, events: evs });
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
            var c = Devices.cameraInfo(page.idRow(r));
            out.push(c && c.hostId !== undefined
                     ? c.hostId + ":" + c.channel + (page.idLens(r) === 1 ? ":lens2" : "") : "-");
        }
        pbStore.gridArrangement = out.join(",");
    }

    // Fill the panes: the saved arrangement where it still matches a device,
    // else the first cameras in sidebar order.
    function initGridRows() {
        var byKey = ({});
        for (var r = 0; r < Devices.count; ++r) {
            var c = Devices.cameraInfo(r);
            if (c && c.hostId !== undefined) {
                byKey[c.hostId + ":" + c.channel] = r;
                if (page.rowIsDual(r))
                    byKey[c.hostId + ":" + c.channel + ":lens2"] = 1000 + r;
            }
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
        // Free cells fill in sidebar order, a dual-lens camera's two lenses
        // side by side.
        var free = [];
        for (r = 0; r < Devices.count; ++r) {
            if (!used[r]) free.push(r);
            if (page.rowIsDual(r) && !used[1000 + r]) free.push(1000 + r);
        }
        for (i = 0; i < 4 && free.length > 0; i++)
            if (g[i] < 0) { g[i] = free.shift(); }
        page.gridRows = g;
    }

    // When a NEW camera joins mid-playback, resume just that camera's pane at
    // the watched moment once its day loads — the panes already playing carry
    // their streams with them and are never touched.
    property int _resumeRow: -1
    property real _gridResumeSecs: -1
    // A day change mid-playback: pane id -> true for each pane to resume
    // at _dayResumeSecs of the new day when its recordings arrive.
    property var _dayResume: ({})
    property real _dayResumeSecs: -1

    // Picking another day in the calendar. Whatever plays is the old day's
    // session (its file list and times are that day's): stop it and, if it
    // was playing, play the same time of day on the new day once that day's
    // recordings are in, as a camera switch does (issue #68). Left running,
    // the old session kept the Pause button up while the playhead, now on
    // the new day, ignored its picture.
    function changeDay(y, m, d) {
        var sec = page.playheadSecs;
        var resume = ({});
        if (page.paneCount === 4) {
            var panes = allPanes();
            for (var i = 0; i < panes.length; i++) {
                var p = panes[i];
                if (p.slot >= 0 && p.hasSource
                    && (p.streaming || p.opening))
                    resume[page.gridRows[p.slot]] = true;
            }
            stopAllPanes();
            page._resumeRow = -1;
            page._gridResumeSecs = -1;
        } else {
            if (page.stopForReload())
                page._pendingPlaySecs = sec;
        }
        page._dayResume = resume;
        page._dayResumeSecs = sec;
        page.selYear = y; page.selMonth = m; page.selDay = d;
        // Cached per-camera days are for the OLD date; a stale entry
        // would make assignGridPane skip the search for a camera
        // re-entering the grid and play the wrong day.
        page.gridSegs = ({});
        page._gridSearching = ({});
        page.gridEvents = ({});
        page.dayEvents = [];
        page.refresh();
    }

    // The single pane's session belongs to the camera and day it opened on:
    // stop it before showing another (the day picker, the camera combo).
    // Returns whether it was playing, so the caller can resume on the new one.
    function stopForReload() {
        var was = player.state === StreamPlayer.Streaming || player.state === StreamPlayer.Connecting;
        page._suppressResume = true;
        player.stop();
        if (page.binocular)
            player2.stop();
        return was;
    }

    function resumePaneIfPending(row) {
        // After a day change: every pane that was playing picks up the same
        // moment of the new day once its own recordings are in.
        if (page._dayResume[row] === true) {
            var d = Object.assign({}, page._dayResume);
            delete d[row];
            page._dayResume = d;
            var dp = gridPane(row);
            if (dp && dp.slot >= 0)
                dp.playAtSecs(page._dayResumeSecs, epochAt(page._dayResumeSecs));
            return;
        }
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
            page.searchGridId(row);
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
    // The remembered months are dropped.
    onActiveChanged: {
        if (!active) {
            _suppressResume = true; player.stop(); stopAllPanes();
            return;
        }
        page._dayCache = ({});
        page._daysAsked = ({});
        if (page.paneCount === 1 && page.deviceRow >= 0
            && !(page.lens === 1 && page.dualLens && !page.binocular))
            page.askDays(page.deviceRow, page.selYear, page.selMonth);
    }

    // Keyboard: Space plays or pauses, Left / Right skip 5 s, PgUp / PgDn or
    // Shift+Left / Right go to the previous / next event, Ctrl+= / Ctrl+-
    // zoom the timeline. They do what the control bar's buttons do, and stay
    // off while a text field, a button, a slider or a list has keyboard focus
    // (those keys are theirs).
    readonly property bool _keysFree: {
        var f = page.Window.activeFocusItem;
        return page.active && !(f instanceof TextInput) && !(f instanceof TextEdit)
               && !(f instanceof Slider) && !(f instanceof ListView) && !(f instanceof ComboBox)
               && !(f && f.Accessible.role === Accessible.Button);
    }
    Shortcut { autoRepeat: false; sequence: "Space"; enabled: page._keysFree; onActivated: playCtl.activated() }
    Shortcut { autoRepeat: false; sequence: "Left"; enabled: page._keysFree && page.canSkip; onActivated: page.skipPlayback(false) }
    Shortcut { autoRepeat: false; sequence: "Right"; enabled: page._keysFree && page.canSkip; onActivated: page.skipPlayback(true) }
    Shortcut { autoRepeat: false; sequences: ["PgUp", "Shift+Left"]; enabled: page._keysFree; onActivated: page.goToEvent(false) }
    Shortcut { autoRepeat: false; sequences: ["PgDown", "Shift+Right"]; enabled: page._keysFree; onActivated: page.goToEvent(true) }
    Shortcut {
        sequences: ["Ctrl+=", "Ctrl++"]
        enabled: page._keysFree
        onActivated: timeline.centerOn(page._pointerMs / 1000, timeline.zoom * 1.25)
    }
    Shortcut {
        sequence: "Ctrl+-"
        enabled: page._keysFree
        onActivated: timeline.centerOn(page._pointerMs / 1000, timeline.zoom * 0.8)
    }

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
            if (page.paneCount === 1) {
                var t = Devices.baichuanPlaybackTime(page.deviceRow, page.dualLens ? page.lens : 0);
                // The picture's time can reach the shown day's end, which is
                // the loaded range's end when only that day is loaded.
                if (t >= page.loadedStart && t <= _dayEndOf(page.activeDay0)) {
                    page._stallTicks = t === page._lastPictureTime ? page._stallTicks + 1 : 0;
                    page._lastPictureTime = t;
                    if (page._playbackRanOut(t))
                        return;
                }
                if (t >= page.loadedStart && t < page.loadedEnd) {
                    page.playheadSecs = Math.max(page.playheadSecs, t - page.activeDay0);
                    return;
                }
                page._stallTicks = 0;
            }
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

    // forceDays: ask for the month's days (wire 142) even when they are
    // known: a new camera or the other storage.
    function refresh(forceDays) {
        Logs.uiDebug("playback: refresh " + camName(page.deviceRow) + " " + page.selYear + "-" + page.selMonth
                     + "-" + page.selDay + (page.paneCount === 4 ? " grid" : ""));
        page.missedEvent = null; // a different camera or day: the event still no longer applies
        page.resetDayWindow();
        // The month's days come from searchRecordingDays below.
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
                page.searchGridId(r);
            }
            return;
        }
        page.lens2Segs = [];
        page.lens2Events = [];
        // The old camera's or day's bars and markers go now: they aren't
        // clickable while the new day loads, and the strip says it is
        // searching.
        timeline.segments = [];
        page.dayEvents = [];
        if (page.deviceRow >= 0)
            page._setDayState("searching");
        if (page.deviceRow >= 0 && page.lens === 1 && page.dualLens && !page.binocular)
            Devices.searchRecordings(page.deviceRow, page.selYear, page.selMonth, page.selDay, 1, page.playingHd);
        else if (page.deviceRow >= 0)
            Devices.searchRecordings(page.deviceRow, page.selYear, page.selMonth, page.selDay);
        // Binocular: each stream group searches with its own stream, the
        // second lens too.
        if (page.binocular)
            Devices.searchRecordings(page.deviceRow, page.selYear, page.selMonth, page.selDay, 1, page.playingHd);
        // The month's days (wire 142), unless asked for already (answered or
        // failed).
        if (page.deviceRow >= 0 && !(page.lens === 1 && page.dualLens && !page.binocular)
            && (forceDays === true
                || (page._dayCache[page._daysKey(page.deviceRow, page.selYear, page.selMonth)] === undefined
                    && !page._daysAsked[page._daysKey(page.deviceRow, page.selYear, page.selMonth)])))
            page.askDays(page.deviceRow, page.selYear, page.selMonth);
    }

    // Unix epoch (local time) at a given second into the selected day.
    function epochAt(sec) {
        var d = new Date(page.selYear, page.selMonth - 1, page.selDay, 0, 0, 0);
        return Math.floor(d.getTime() / 1000) + Math.floor(sec);
    }
    // Whether a binocular cell's lens has a recording at the playhead.
    function cellHasFile(l) {
        var list = l === 1 ? page.lens2Segs : timeline.segments;
        for (var i = 0; i < list.length; i++)
            if (page.playheadSecs >= list[i].start && page.playheadSecs < list[i].end) return true;
        return false;
    }
    // Open that cell's stream again where the playhead is. With V2 both
    // lenses share one session, so both reopen.
    function retryCell(l) {
        if (page.binocularV2 || l === 0) {
            page._suppressResume = true;
            player.stop();
            page.playAt(page.playheadSecs);
        } else {
            Devices.startBaichuanPlayback(page.deviceRow, epochAt(page.playheadSecs), player2, page.playingHd, 1);
        }
    }
    function inRecording(sec) {
        for (var i = 0; i < timeline.segments.length; i++) {
            var s = timeline.segments[i];
            if (sec >= s.start && sec <= s.end) return true;
        }
        if (page.binocular)
            for (var j = 0; j < page.lens2Segs.length; j++)
                if (sec >= page.lens2Segs[j].start && sec <= page.lens2Segs[j].end) return true;
        return false;
    }

    // ---- Multi-day timeline -----------------------------------------------
    // The window: every loaded day of the shown camera and lens, keyed by its
    // local midnight (epoch seconds): { segments, events }. One day plays at
    // a time (selYear/selMonth/selDay); the timeline shows the rest beside
    // it. Panning past the loaded range queues the neighbouring day; searches
    // run one at a time, and a window reset (refresh: picked date, camera,
    // lens, quality, storage) drops them and any search still running. The
    // single view only: the grid's panes keep their one day.
    property bool _adjacentHookDone: false
    property bool _adjacentHookPlay: true
    property var _days: ({})
    property var _dayQueue: []
    property real _dayLoading: 0         // the neighbour day being searched (midnight epoch)
    property bool _dayEventsPending: false
    property real _pendingCrossSeek: -1  // epoch to play once its day is loaded
    readonly property real activeDay0: new Date(selYear, selMonth - 1, selDay).getTime() / 1000
    function _day0Of(epoch) {
        var d = new Date(epoch * 1000);
        return new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime() / 1000;
    }
    function _nextDay0(day0) {
        var d = new Date(day0 * 1000);
        return new Date(d.getFullYear(), d.getMonth(), d.getDate() + 1).getTime() / 1000;
    }
    function _prevDay0(day0) {
        var d = new Date(day0 * 1000);
        return new Date(d.getFullYear(), d.getMonth(), d.getDate() - 1).getTime() / 1000;
    }
    function resetDayWindow() {
        page._days = ({});
        page._dayQueue = [];
        page._dayLoading = 0;
        page._dayEventsPending = false;
        page._pendingCrossSeek = -1;
        if (page.deviceRow >= 0)
            Devices.clearRecordingDayCache(page.deviceRow);
    }
    function _storeDay(day0, fields) {
        var d = Object.assign({}, page._days);
        d[day0] = Object.assign({ segments: [], events: [] }, d[day0] || {}, fields);
        page._days = d;
    }
    readonly property var _dayStarts: Object.keys(_days).map(Number).sort(function (a, b) { return a - b; })
    readonly property bool multiDay: paneCount === 1 && _dayStarts.length > 1
    readonly property real loadedStart: _dayStarts.length > 0 ? Math.min(_dayStarts[0], activeDay0) : activeDay0
    readonly property real loadedEnd: _dayStarts.length > 0
        ? _nextDay0(Math.max(_dayStarts[_dayStarts.length - 1], activeDay0)) : _nextDay0(activeDay0)
    // The other loaded days, shifted to seconds from the shown day's midnight.
    function _shifted(list, off) {
        return (list || []).map(function (x) {
            return Object.assign({}, x, { start: x.start + off, end: x.end + off });
        });
    }
    readonly property var otherDaySegments: {
        var out = [];
        if (paneCount !== 1) return out;
        for (var i = 0; i < _dayStarts.length; i++)
            if (_dayStarts[i] !== activeDay0)
                out = out.concat(_shifted(_dayShownFiles(_dayStarts[i]), _dayStarts[i] - activeDay0));
        return out;
    }
    // A loaded day's timeline files: its recordings, or under an event filter
    // its playing files.
    function _dayShownFiles(d0) {
        var day = _days[d0] || {};
        if (filterAll)
            return day.segments || [];
        return _playingFilesOf(day.segments, withAnimals(day.events || [], day.segments || []))
            .map(function (f) { return { start: f.start, end: f.end, type: "alarm" }; });
    }
    readonly property var otherDayEvents: {
        var out = [];
        if (paneCount !== 1) return out;
        for (var i = 0; i < _dayStarts.length; i++)
            if (_dayStarts[i] !== activeDay0)
                out = out.concat(_shifted(_days[_dayStarts[i]].events, _dayStarts[i] - activeDay0));
        return out;
    }
    readonly property var dayMarks: {
        var out = [];
        if (!multiDay) return out;
        for (var i = 0; i < _dayStarts.length; i++) {
            var d = new Date(_dayStarts[i] * 1000);
            out.push({ sec: _dayStarts[i] - activeDay0,
                       label: d.getFullYear() + "/" + String(d.getMonth() + 1).padStart(2, "0")
                              + "/" + String(d.getDate()).padStart(2, "0") });
        }
        return out;
    }
    readonly property var emptyDays: {
        var out = [];
        if (!multiDay) return out;
        for (var i = 0; i < _dayStarts.length; i++) {
            var d0 = _dayStarts[i];
            if (d0 !== activeDay0 && _dayShownFiles(d0).length === 0)
                out.push({ start: d0 - activeDay0, end: _nextDay0(d0) - activeDay0 });
        }
        return out;
    }
    readonly property int loadingDirs: {
        var b = 0, all = _dayQueue.concat(_dayLoading > 0 ? [_dayLoading] : []);
        for (var i = 0; i < all.length; i++)
            b |= all[i] < activeDay0 ? 1 : 2;
        return b;
    }
    function timelineLabel(sec, withSeconds) {
        var d = new Date((activeDay0 + sec) * 1000);
        return String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0")
             + (withSeconds ? ":" + String(d.getSeconds()).padStart(2, "0") : "");
    }
    // The day before the loaded range, or the one after it.
    function requestAdjacentDay(dir) {
        if (page.paneCount !== 1 || page.deviceRow < 0)
            return;
        enqueueDay(dir < 0 ? _prevDay0(page.loadedStart) : page.loadedEnd, false);
    }
    function enqueueDay(day0, force) {
        if (!force && page._days[day0] !== undefined)
            return;
        if (day0 === page._dayLoading || page._dayQueue.indexOf(day0) >= 0)
            return;
        page._dayQueue = page._dayQueue.concat([day0]);
        _startNextDay();
    }
    function _startNextDay() {
        if (page._dayLoading > 0 || page._dayQueue.length === 0)
            return;
        var day0 = page._dayQueue[0];
        page._dayQueue = page._dayQueue.slice(1);
        page._dayLoading = day0;
        var d = new Date(day0 * 1000);
        Devices.searchRecordingDay(page.deviceRow, d.getFullYear(), d.getMonth() + 1, d.getDate(),
                                   page.dualLens ? page.lens : 0, page.playingHd);
    }
    // The day's alarm files follow its records, then the next queued day.
    function _finishDay(ok) {
        var day0 = page._dayLoading;
        page._dayLoading = 0;
        page._dayEventsPending = false;
        if (!ok) {
            page.toastRequested(qsTr("Operation failed. Please try again."));
            if (page._pendingCrossSeek >= 0 && _day0Of(page._pendingCrossSeek) === day0)
                page._pendingCrossSeek = -1;
        } else if (page._pendingCrossSeek >= 0 && _day0Of(page._pendingCrossSeek) === day0) {
            var ep = page._pendingCrossSeek;
            page._pendingCrossSeek = -1;
            activateDay(day0, ep - day0);
        } else if (page._continueDay0 === day0) {
            page._continueDay0 = -1;
            // Still where the day ran out (no click or stop since).
            if (player.state === StreamPlayer.Stopped && !page._suppressResume && page._pausedBySystem)
                tryPlayNextLoadedDay();
        } else if (page._adjacentHookDone && page._adjacentHookPlay) {
            // RL_PLAYBACK_ADJACENT: play the loaded neighbour day's first
            // recording (activateRecordingDay end to end).
            page._adjacentHookPlay = false;
            var hs = ((page._days[day0] || {}).segments || []).slice().sort(function (a, b) { return a.start - b.start; });
            if (hs.length > 0)
                activateDay(day0, hs[0].start + 5);
        }
        Qt.callLater(_startNextDay);
    }
    // The loaded day becomes the shown one and plays from `sec` into it.
    function activateDay(day0, sec) {
        var d = new Date(day0 * 1000);
        var y = d.getFullYear(), m = d.getMonth() + 1, dd = d.getDate();
        var r = Devices.activateRecordingDay(page.deviceRow, y, m, dd,
                                             page.dualLens ? page.lens : 0, page.playingHd);
        if (!r.ok) {
            page._pendingCrossSeek = day0 + sec;
            enqueueDay(day0, true);
            return false;
        }
        // Keep the strip where it is on screen while its origin moves.
        var viewEpoch = page.activeDay0 + timeline.viewStart;
        var cached = page._days[day0] || ({});
        page.selYear = y; page.selMonth = m; page.selDay = dd;
        if (y !== page.calYear || m !== page.calMonth)
            page.showMonth(y, m, true);
        timeline.segments = r.segments;
        page.dayEvents = cached.events || [];
        page.markSearched(page.deviceRow);
        timeline.viewStart = viewEpoch - page.activeDay0;
        page.playAt(sec);
        return true;
    }
    // A seek or commit on the strip outside the shown day.
    function seekAcrossDays(sec) {
        var ep = page.activeDay0 + sec;
        var day0 = _day0Of(ep);
        if (day0 === page.activeDay0)
            return false;
        timeline.jumped();
        page.playheadSecs = sec;
        if (page._days[day0] === undefined || page._dayLoading > 0) {
            // Not loaded yet, or a search is running: play it once it is.
            page._pendingCrossSeek = ep;
            if (page._days[day0] === undefined)
                enqueueDay(day0, true);
            else if (page._dayLoading === 0)
                activateDay(day0, ep - day0);
            return true;
        }
        activateDay(day0, ep - day0);
        return true;
    }
    // The device ends a V2 playback without a word: at the day's end (the
    // open asks up to 23:59:59) or after the day's last playing file the
    // pictures just stop. A picture at or past the active day's end stops and
    // goes on to the next loaded day (tryPlayNextLoadedDay); here also a
    // picture held 3 s in that last second, since the last frame is stamped
    // 23:59:59. Held after the day's last playing file, with none later,
    // playback just ends.
    property real _lastPictureTime: 0
    property int _stallTicks: 0
    // Below 1x a picture second lasts longer than a tick: wait that long too.
    readonly property int _stallNeeded: Math.ceil(2 / Math.min(1, page.playSpeed)) + 1
    property bool _pausedBySystem: false
    function _playbackRanOut(t) {
        var dayEnd = _dayEndOf(page.activeDay0);
        var held = page._stallTicks >= page._stallNeeded;
        var atDayEnd = t >= dayEnd || (held && t >= dayEnd - 2);
        var sec = t - page.activeDay0;
        var afterLast = held && !_playingFiles().some(function (f) { return f.end > sec + 2; });
        if (!atDayEnd && !afterLast)
            return false;
        Logs.uiDebug("playback: footage ran out at " + page.hms(Math.min(sec, 86399))
                     + (atDayEnd ? " (day end)" : " (last file)"));
        page._stallTicks = 0;
        page.playheadSecs = Math.min(sec, dayEnd - page.activeDay0 - 1);
        page._lastAutoResume = page.playheadSecs; // the stop below is no EOF to resume
        page._pausedBySystem = true;
        player.stop();
        // No showing file next -> tryPlayNextLoadedDay, whether the last file
        // ended at midnight or before.
        Qt.callLater(page.tryPlayNextLoadedDay);
        return true;
    }
    // tryPlayNextLoadedDay: the shown day's footage ran out; play the first
    // footage of a later loaded day, else stay at the end.
    function tryPlayNextLoadedDay() {
        for (var i = 0; i < _dayStarts.length; i++) {
            var d0 = _dayStarts[i];
            if (d0 <= page.activeDay0)
                continue;
            // The files that play under the filter.
            var segs = _dayShownFiles(d0).slice().sort(function (a, b) { return a.start - b.start; });
            if (segs.length === 0)
                continue;
            console.info("playback: day finished, continuing on", new Date(d0 * 1000).toDateString());
            return activateDay(d0, Math.max(0, segs[0].start));
        }
        // Load the next day, then carry on into it.
        var next = _nextDay0(page.activeDay0);
        if (page._days[next] === undefined && next <= Date.now() / 1000 && page._continueDay0 !== next) {
            page._continueDay0 = next;
            enqueueDay(next, true);
            return true;
        }
        return false;
    }
    property real _continueDay0: -1 // the next day loading for tryPlayNextLoadedDay

    // ---- Previous/next event and 5 s skip ---------------------------------
    readonly property var _recordWordKinds: ({
        md: "md", pir: "extra", io: "extra", people: "people", face: "extra", vehicle: "vehicle",
        dog_cat: "animal", other: "other", visitor: "visitor", "package": "package",
        crossline: "crossline", intrusion: "intrusion", loitering: "loitering", legacy: "legacy",
        loss: "loss", answer: "extra", cry: "cry", nonmotorveh: "nonmotor", unlock: "md" })
    function recordEventKinds(seg) {
        var words = String(seg.type || "").toLowerCase().split(/[\s,]+/), out = [];
        for (var i = 0; i < words.length; i++) {
            var k = page._recordWordKinds[words[i]];
            if (k && out.indexOf(k) < 0) out.push(k);
        }
        return out;
    }
    // What the timeline holds, in ms into the day
    //  - files: the playable files. Under a filter, a day with its own alarm
    //    clips drops the record files.
    //  - events: the EVENT segments: the alarm clips, else (no alarm clips)
    //    the record files whose type is an event. Binocular: the day's data
    //    from both lenses: the merged record files, both lenses' alarm clips
    //    as events, and the merged clips as files.
    readonly property var timelineFiles: {
        var bino = page.binocular;
        var segs = (bino ? _mergedLensSegs(timeline.segments, page.lens2Segs) : timeline.segments) || [];
        var evs = (bino ? (page.shownEvents || []).concat(page.lens2Shown || []) : page.shownEvents) || [];
        var files = [], events = [];
        // src/kinds/ev: the file itself, its event kinds, and whether it is
        // an event file.
        var ms = function (x, kinds, ev) {
            return { start: Math.round(x.start * 1000), end: Math.round(x.end * 1000), src: x, kinds: kinds || [], ev: !!ev };
        };
        var independent = evs.length > 0;
        for (var j = 0; j < evs.length; j++)
            if (page.eventPasses(evs[j])) { if (!bino) files.push(ms(evs[j], evs[j].kinds, true)); events.push(ms(evs[j])); }
        if (bino && independent) {
            var mal = _mergedLensSegs(_alarmFilesOf(page.shownEvents), _alarmFilesOf(page.lens2Shown));
            for (var q = 0; q < mal.length; q++) files.push(ms(mal[q], mal[q].kinds, true));
        }
        if (page.filterAll || !independent) {
            for (var i = 0; i < segs.length; i++) {
                var kinds = recordEventKinds(segs[i]);
                if (!page.filterAll && !page.eventPasses({ kinds: kinds, animals: segs[i].animalTypes || 0 }))
                    continue;
                files.push(ms(segs[i], kinds, !independent && kinds.length > 0));
                if (!independent && kinds.length > 0)
                    events.push(ms(segs[i]));
            }
        }
        var bounded = function (l) {
            return l.filter(function (x) { return x.end > x.start; })
                    .sort(function (a, b) { return a.start - b.start; });
        };
        events = bounded(events);
        var starts = [];
        for (var e = 0; e < events.length; e++)
            if (starts.indexOf(events[e].start) < 0) starts.push(events[e].start);
        return { files: bounded(files), events: events, starts: starts };
    }
    readonly property real _pointerMs: Math.round(page.playheadSecs * 1000)
    // ---- Timeline thumbnail (covers over wire 298, DeviceManagerCovers.cpp)
    // ----
    // Among the playable files holding the moment, the first event file, else
    // the first file.
    function thumbFileAt(msIntoDay) {
        var f = timelineFiles.files, first = null;
        for (var i = 0; i < f.length; i++) {
            if (f[i].start > msIntoDay) break;
            if (msIntoDay >= f[i].start && msIntoDay < f[i].end) {
                if (f[i].ev) return f[i];
                if (first === null) first = f[i];
            }
        }
        return first;
    }
    // An empty list on leaving.
    onTimelineFilesChanged: { thumbPreload.restart(); _pushPlaybackFiles(); }
    Timer {
        id: thumbPreload
        interval: 300
        onTriggered: {
            if (page.deviceRow < 0 || page.paneCount !== 1) return;
            var f = page.timelineFiles.files, list = [];
            for (var i = 0; i < f.length; i++) if (f[i].src.fileStart) list.push(f[i].src);
            Devices.preloadPlaybackCovers(page.deviceRow, list);
        }
    }
    Component.onDestruction: Devices.clearPlaybackCovers()
    // ---- List mode. The grid takes the seek bar's place; here the grid sits
    // under the calendar and the timeline stays. ----
    property bool listMode: typeof playbackListMode !== "undefined" && playbackListMode  // RL_PLAYBACK_LIST
    readonly property bool listModeAvailable: deviceRow >= 0 && paneCount === 1 && timelineFiles.files.length > 0
    // The file under the playhead.
    readonly property int listCurrentIndex: {
        var hit = listMode ? thumbFileAt(_pointerMs) : null;
        return hit ? timelineFiles.files.indexOf(hit) : -1;
    }
    // The first start after the pointer.
    function nextEventMs() {
        var s = timelineFiles.starts;
        for (var i = 0; i < s.length; i++)
            if (s[i] > page._pointerMs) return s[i];
        return null;
    }
    // The last start at or before the pointer, one further back when the
    // pointer is inside an event.
    function previousEventMs() {
        var s = timelineFiles.starts, ev = timelineFiles.events, p = page._pointerMs;
        var inArea = false;
        for (var j = 0; j < ev.length; j++)
            if (p >= ev[j].start && p <= ev[j].end) { inArea = true; break; }
        var k = -1;
        for (var i = s.length - 1; i >= 0; i--)
            if (s[i] <= p) { k = i; break; }
        var idx = k - (inArea ? 1 : 0);
        return idx >= 0 && idx < s.length ? s[idx] : null;
    }
    // The bar's previous/next buttons look unavailable but stay clickable.
    readonly property bool hasPreviousEvent: { void timelineFiles; void _pointerMs; return previousEventMs() !== null; }
    readonly property bool hasNextEvent: { void timelineFiles; void _pointerMs; return nextEventMs() !== null; }
    function goToEvent(next) {
        var t = next ? nextEventMs() : previousEventMs();
        if (t === null) {
            page.toastRequested(next ? qsTr("This is the last event loaded here.")
                                     : qsTr("This is the first event loaded here."));
            return;
        }
        Logs.uiDebug("playback: " + (next ? "next" : "previous") + " event at " + page.hms(t / 1000));
        // An event jump always lands in view: centre on it, same zoom.
        timeline.centerOn(t / 1000, timeline.zoom);
        page.playAt(t / 1000);
    }
    // Merge the playable files into intervals, then walk 5 s through them,
    // jumping the gaps.
    function resolveSkip(files, cur, forward) {
        if (!files || files.length === 0)
            return null;
        var iv = [];
        for (var f = 0; f < files.length; f++) {
            var last = iv.length ? iv[iv.length - 1] : null;
            if (last && files[f].start <= last.end) last.end = Math.max(last.end, files[f].end);
            else iv.push({ start: files[f].start, end: files[f].end });
        }
        var idx = -1;
        for (var i = 0; i < iv.length; i++)
            if (cur >= iv[i].start && cur <= iv[i].end) { idx = i; break; }
        var left = 5000, pos;
        if (!forward) {
            if (idx < 0)
                for (var b = iv.length - 1; b >= 0; b--)
                    if (iv[b].end <= cur) { idx = b; break; }
            if (idx < 0)
                return iv[0].start;
            pos = Math.min(cur, iv[idx].end);
            while (idx >= 0) {
                var avail = Math.max(pos - iv[idx].start, 0);
                if (avail >= left)
                    return Math.max(pos - left, iv[idx].start);
                left -= avail;
                idx--;
                if (idx >= 0) pos = iv[idx].end;
            }
            return iv[0].start;
        }
        if (idx < 0)
            for (var n = 0; n < iv.length; n++)
                if (iv[n].start >= cur) { idx = n; break; }
        if (idx >= 0) {
            pos = Math.max(cur, iv[idx].start);
            while (idx < iv.length) {
                var room = Math.max(iv[idx].end - pos, 0);
                if (room > left)
                    return pos + left;
                left -= room;
                idx++;
                if (idx < iv.length) pos = iv[idx].start;
            }
        }
        return iv[iv.length - 1].end - 1;
    }
    // A forward skip is ignored once playback ended by itself at the last
    // recording of the playhead's day; the target is clamped to the loaded
    // days and dropped (no toast) when it lands on a day that is not loaded
    // or would not move the playhead that way; otherwise seek, resume, and
    // toast "Rewind 5s" / "Fast forward 5s". The bar enables it unless
    // loading / no file / no segments.
    readonly property bool canSkip: (timeline.segments || []).length > 0
    function _dayEndOf(d0) {
        var d = new Date(d0 * 1000);
        return new Date(d.getFullYear(), d.getMonth(), d.getDate() + 1).getTime() / 1000;
    }
    function _playbackFinished() {
        if (player.state !== StreamPlayer.Stopped || page._suppressResume)
            return false;
        var at = page.activeDay0 + page._pointerMs / 1000, lastEnd = -1;
        for (var i = 0; i < _dayStarts.length; i++) {
            var d0 = _dayStarts[i];
            if (at < d0 || at >= _dayEndOf(d0)) continue;
            var segs = _days[d0].segments || [];
            for (var k = 0; k < segs.length; k++) lastEnd = Math.max(lastEnd, segs[k].end);
            return lastEnd >= 0 && page._pointerMs >= Math.round((lastEnd + d0 - page.activeDay0) * 1000);
        }
        return false;
    }
    function skipPlayback(forward) {
        if (forward && _playbackFinished()) {
            Logs.uiDebug("playback: ignore forward skip after playback finished");
            return;
        }
        var cur = page._pointerMs;
        var t = resolveSkip(timelineFiles.files, cur, forward);
        if (t === null || _dayStarts.length === 0)
            return;
        var lo = (_dayStarts[0] - activeDay0) * 1000;
        var hi = (_dayEndOf(_dayStarts[_dayStarts.length - 1]) - activeDay0) * 1000;
        t = Math.min(Math.max(t, lo), hi - 1);
        var loaded = false;
        for (var i = 0; i < _dayStarts.length && !loaded; i++) {
            var a = (_dayStarts[i] - activeDay0) * 1000, b = (_dayEndOf(_dayStarts[i]) - activeDay0) * 1000;
            loaded = t >= a && t < b;
        }
        if (!loaded) {
            Logs.uiDebug("playback: skip target on an unloaded day");
            return;
        }
        if ((!forward && t >= cur) || (forward && t <= cur)) {
            Logs.uiDebug("playback: skip " + (forward ? "forward" : "backward") + " reached the recording boundary");
            return;
        }
        timeline.reveal(t / 1000);   // a skip past the view's edge scrolls with it
        page.playAt(t / 1000);
        page.toastRequested(forward ? qsTr("Fast forward %1").arg("5s") : qsTr("Rewind %1").arg("5s"));
    }

    // The NVR's FLV endpoint streams ONE recording file per connection, and
    // motion events are stored as separate files — so continuous footage ends
    // in an EOF exactly at each event boundary, killing playback right at the
    // red marker. When the stream ends but footage continues past the playhead,
    // reopen at the next second instead of giving up.
    property real _lastAutoResume: -10
    property bool _suppressResume: false   // a user Stop must stay stopped
    property bool _tokenRefreshed: false   // one new token per playback (see onStateChanged)
    Connections {
        target: Devices
        function onPlaybackTokenRefreshed(row, ok) {
            if (ok && row === page.deviceRow && player.authRejected)
                page.playAt(page.playheadSecs);
        }
    }

    // A recorder can hold back the last hour's sub recording while the main
    // one plays: the request is refused, or accepted with no picture. When
    // nothing arrives for a recent moment that has footage, play it in HD, and
    // go back to SD for older ones.
    property bool _hdForRecent: false
    function _isRecent(sec) { return Date.now() / 1000 - page.epochAt(sec) < 7200; }
    Timer {
        property int frames: -1
        property int waited: 0
        interval: 500
        repeat: true
        running: page.active && page.visible && page.paneCount === 1 && !page.playingHd
                 && (player.state === StreamPlayer.Connecting || player.state === StreamPlayer.Streaming
                     || player.state === StreamPlayer.Error)
        onRunningChanged: { frames = -1; waited = 0; }
        onTriggered: {
            if (player.framesDecoded !== frames) {
                frames = player.framesDecoded;
                waited = 0;
                return;
            }
            waited += interval;
            if (waited < (player.state === StreamPlayer.Error ? 500 : 4000)
                    || !page._sdMissing())
                return;
            waited = 0;
            page._recentToHd();
        }
    }
    property bool _gotPicture: false // since the player last connected
    // Whether SD is what is missing here, and HD could have it.
    function _sdMissing() {
        return page.paneCount === 1 && !page.playingHd && !page.hdLocked && !page.trackStream
            && !(page.lens === 1 && page.dualLens) && !page.playerEncrypted && !player.authRejected
            && !page.sdCard && page._isRecent(page.playheadSecs) && page.inRecording(page.playheadSecs + 2);
    }
    function _recentToHd() {
        Logs.uiDebug("playback: no sub recording at " + page.hms(page.playheadSecs) + ", switching to HD");
        page.hdMode = true;
        page._hdForRecent = true;
        if (page.binocular) {
            page.switchTimelineLens();
        } else {
            page._suppressResume = true;
            player.stop();
            page.playAt(page.playheadSecs);
        }
    }
    Connections {
        target: player
        function onFramesDecodedChanged() {
            if (player.framesDecoded > 0)
                page._gotPicture = true;
        }
        function onStateChanged() {
            if (player.state === StreamPlayer.Connecting)
                page._gotPicture = false;
        }
    }

    Connections {
        target: player
        function onStateChanged() {
            // HTTPS /flv is rejected by some firmware; switch to Baichuan once.
            // Not after a refused login: native would be refused the same
            // way, and the device remembers it (Devices.reportStreamAuthRejected).
            if (player.state === StreamPlayer.Streaming)
                page._tokenRefreshed = false;
            if (player.state === StreamPlayer.Error && player.authRejected && page.deviceRow >= 0) {
                // FLV with the session token: a 401 means the token went
                // stale, not the password. Get a new one once and reopen.
                // Only a 401 on a URL with the username/password holds the host.
                if (player.source.indexOf("token=") >= 0) {
                    if (player.authKind === 1 && !page._tokenRefreshed) {
                        page._tokenRefreshed = true;
                        Devices.refreshPlaybackToken(page.deviceRow);
                    }
                    return;
                }
                Devices.reportStreamAuthRejected(page.deviceRow, player.authKind);
            }
            if (player.state === StreamPlayer.Error && page.paneCount === 1 && !page.playerEncrypted
                    && !player.authRejected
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
                    || page.paneCount !== 1 || page._suppressResume || page.playerEncrypted)
                    return;
                // Refused, or ended with no picture at all.
                if (!page._gotPicture && page._sdMissing()) {
                    page._recentToHd();
                    return;
                }
                // The +1 nudge lands inside the NEXT file — replaying the exact
                // boundary second would resolve to the file that just ended.
                if (!page.inRecording(page.playheadSecs + 1)) {
                    // The day's last footage ended: on into the next loaded day.
                    var later = timeline.segments.some(function (sg) { return sg.start > page.playheadSecs + 1; });
                    if (!later && page.playheadSecs > page._lastAutoResume + 2)
                        page.tryPlayNextLoadedDay();
                    return;
                }
                // Loop guard: if we keep EOFing at the same spot, stay stopped.
                if (page.playheadSecs <= page._lastAutoResume + 2)
                    return;
                page._lastAutoResume = page.playheadSecs;
                page.playAt(page.playheadSecs + 1);
            });
        }
    }

    // ---- Encrypted recordings (RecEncCfg) ---------------------------------
    // The single view's player was refused with 431: its encryptInfo names
    // the file and the code hint. View asks for the code; once the device
    // takes it the file plays again.
    readonly property bool playerEncrypted: Object.keys(player.encryptInfo).length > 0
    property var _codeRetry: null
    function askRecordCode(row, info, retry) {
        page._codeRetry = retry;
        recordCode.ask(row, info);
    }
    RecordCodeDialog {
        id: recordCode
        onDecrypted: {
            var retry = page._codeRetry;
            page._codeRetry = null;
            if (retry) retry();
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

    // Playback by time V2 plays the page's playable files: hand them over as
    // epoch pairs whenever they change. The record files when the filter is
    // All or the day has no alarm files, else the alarm files that pass,
    // overlapping ones of the same file merged; never both.
    function _playingFiles() {
        if (page.binocular)
            return _binocularPlayingFiles();
        return _playingFilesOf(timeline.segments, page.shownEvents);
    }
    // Binocular: under a filter, when either lens has alarm clips, each
    // lens's passing clips (same-file ones merged), then merged across the
    // lenses; else the merged record files that pass.
    function _binocularPlayingFiles() {
        var e1 = page.shownEvents || [], e2 = page.lens2Shown || [];
        if (page.filterAll || (e1.length === 0 && e2.length === 0))
            return _playingFilesOf(_mergedLensSegs(timeline.segments, page.lens2Segs), []);
        return _mergedLensSegs(_alarmFilesOf(e1), _alarmFilesOf(e2));
    }
    // Binocular: both lenses play the one combined list, the first lens's
    // files merged with the second's. A second-lens file joins a first-lens
    // file, adding its event types, only when it lies wholly inside it (so
    // only 1 passes); every other file stays its own.
    function _mergedLensSegs(firstIn, secondIn) {
        var first = (firstIn || []).slice().sort(function (a, b) { return a.start - b.start; });
        var rest = (secondIn || []).slice().sort(function (a, b) { return a.start - b.start; });
        var out = [];
        for (var i = 0; i < first.length; i++) {
            var m = Object.assign({}, first[i]);
            var keep = [];
            for (var j = 0; j < rest.length; j++) {
                var n = rest[j];
                if (n.start >= m.start && n.end <= m.end) {
                    m.type = String(m.type || "") + " " + String(n.type || "");
                    m.animalTypes = (m.animalTypes || 0) | (n.animalTypes || 0);
                    if (m.kinds || n.kinds)
                        m.kinds = (m.kinds || []).concat((n.kinds || []).filter(function (k) {
                            return (m.kinds || []).indexOf(k) < 0; }));
                } else {
                    keep.push(n);
                }
            }
            rest = keep;
            out.push(m);
        }
        return out.concat(rest).sort(function (a, b) { return a.start - b.start; });
    }
    // One day's playing files from its recordings and alarm clips.
    function _playingFilesOf(segsIn, evsIn) {
        var segs = segsIn || [], evs = evsIn || [], out = [];
        if (page.filterAll || evs.length === 0) {
            for (var i = 0; i < segs.length; i++)
                if (page.filterAll || page.eventPasses({ kinds: recordEventKinds(segs[i]), animals: segs[i].animalTypes || 0 }))
                    out.push({ start: segs[i].start, end: segs[i].end, type: segs[i].type });
            return out;
        }
        return _alarmFilesOf(evs);
    }
    // One lens's alarm clips that pass, overlapping ones of the same file
    // merged.
    function _alarmFilesOf(evsIn) {
        var out = [];
        var al = (evsIn || []).filter(function (e) { return page.eventPasses(e); })
                    .slice().sort(function (a, b) { return a.start - b.start; });
        for (var j = 0; j < al.length; j++) {
            var last = out.length ? out[out.length - 1] : null;
            if (last && (al[j].fileName || "") === last.name && al[j].start >= last.start && al[j].start <= last.end)
                last.end = Math.max(last.end, al[j].end);
            else
                out.push({ start: al[j].start, end: al[j].end, name: al[j].fileName || "" });
        }
        return out;
    }
    // The Play button: when no stream has a file at the current time, every
    // stream moves to the earliest next file start across them; with none,
    // nothing happens. A click on a gap stops instead.
    function playFromPlayhead() {
        var sec = page.playheadSecs;
        var lists = [];
        if (page.paneCount === 1) {
            lists.push(_playingFiles());
        } else {
            for (var p = 0; p < 4; p++) {
                var id = page.gridRows[p];
                if (id >= 0 && page.gridSegs[id] !== undefined)
                    lists.push(page.gridSegs[id] || []);
            }
        }
        var inside = false, next = -1;
        for (var l = 0; l < lists.length; l++) {
            for (var i = 0; i < lists[l].length; i++) {
                var f = lists[l][i];
                if (sec >= f.start && sec < f.end) inside = true;
                else if (f.start > sec && (next < 0 || f.start < next)) next = f.start;
            }
        }
        if (!inside) {
            if (next < 0)
                return;
            sec = next;
        }
        page.playAt(sec);
    }
    // The overlay's question: is there surely no footage at the playhead?
    // On another day of the strip, that day's shown files answer; a day still
    // loading has no answer yet (no "No footage" while it loads).
    function _noFootageAt(sec) {
        var ep = page.activeDay0 + sec, d0 = _day0Of(ep);
        if (d0 === page.activeDay0)
            return !_inPlayingFile(sec);
        if (page._days[d0] === undefined)
            return false;
        var f = _dayShownFiles(d0), at = ep - d0;
        for (var i = 0; i < f.length; i++)
            if (at >= f[i].start && at < f[i].end)
                return false;
        return true;
    }
    function _inPlayingFile(sec) {
        var f = _playingFiles();
        for (var i = 0; i < f.length; i++)
            if (sec >= f[i].start && sec < f[i].end)
                return true;
        return false;
    }
    function _pushPlaybackFiles() {
        if (page.deviceRow < 0 || page.paneCount !== 1)
            return;
        var f = _playingFiles(), out = [];
        for (var i = 0; i < f.length; i++)
            if (f[i].end > f[i].start)
                out.push([page.activeDay0 + Math.floor(f[i].start), page.activeDay0 + Math.ceil(f[i].end)]);
        Devices.setPlaybackFiles(page.deviceRow, out);
        Devices.setSecondPlaybackFiles(page.deviceRow, page.binocular ? out : []);
    }

    // Move the playhead and, if a recording covers that moment, play from it.
    function playAt(sec) {
        if (page._hdForRecent && page.paneCount === 1 && !page.binocular && !page._isRecent(sec)) {
            page._hdForRecent = false;
            page.hdMode = false;
            page._suppressResume = true;
            player.stop(); // an in-place seek would stay on the main stream
        }
        page._suppressResume = false;
        page._pausedBySystem = false;
        page.missedEvent = null;
        timeline.jumped();          // hold the playhead until the picture moves
        page.playheadSecs = sec;
        if (page.paneCount === 4) {
            // One commit fans out to every placed pane at the same wall-clock
            // moment; each answers from its own footage (play, or "no footage").
            var epoch = epochAt(sec);
            var panes = allPanes();
            for (var i = 0; i < panes.length; i++)
                if (panes[i].slot >= 0) panes[i].playAtSecs(sec, epoch);
            return;
        }
        if (!inRecording(sec)) {
            player.stop();
            return;
        }
        // With an event filter only a moment inside one of the matching files
        // plays; elsewhere playback stops there.
        if (!page.filterAll && !page._inPlayingFile(sec)) {
            Logs.uiDebug("playback: no recording of the filtered event types at " + page.hms(sec)
                         + " (" + page._playingFiles().length + " matching files)");
            player.stop();
            return;
        }
        if (page.binocular) {
            player.loop = false;
            statusText.text = page.playingHd ? qsTr("Both lenses · HD") : qsTr("Both lenses");
            var ep = epochAt(sec);
            page._pushPlaybackFiles();
            if (!page.binocularV2) {
                // One session per lens, each seeking on its own.
                if (!(player.state === StreamPlayer.Streaming
                      && Devices.seekBaichuanPlayback(page.deviceRow, ep, 0)))
                    Devices.startBaichuanPlayback(page.deviceRow, ep, player, page.playingHd, 0);
                if (!(player2.state === StreamPlayer.Streaming
                      && Devices.seekBaichuanPlayback(page.deviceRow, ep, 1)))
                    Devices.startBaichuanPlayback(page.deviceRow, ep, player2, page.playingHd, 1);
                return;
            }
            if (player.state === StreamPlayer.Streaming
                && Devices.seekBaichuanPlayback(page.deviceRow, ep, 0))
                return;
            player2.stop();
            Devices.startBaichuanPlaybackDual(page.deviceRow, ep, player, player2, page.playingHd);
            return;
        }
        if (page.lens === 1 && page.dualLens) {
            player.loop = false;
            statusText.text = page.playingHd ? qsTr("%1 · HD").arg(Devices.lensName(page.deviceRow, 1))
                                              : Devices.lensName(page.deviceRow, 1);
            if (player.state === StreamPlayer.Streaming
                && Devices.seekBaichuanPlayback(page.deviceRow, epochAt(sec), 1))
                return;
            Devices.startBaichuanPlayback(page.deviceRow, epochAt(sec), player, page.playingHd, 1);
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
        // The tracking stream exists only over Baichuan (no FLV of it). Over
        // Baichuan whenever the day's search was.
        if (Devices.playbackOverBaichuan(page.deviceRow) || page.sdCard
            || Devices.playbackTrackStream(page.deviceRow, 0)) {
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

    // HD: stream the full-resolution main stream over native Baichuan (TCP
    // 9000) from this exact moment — realtime and frame-accurate (HTTP-FLV
    // can't carry the HEVC main stream, cmd=Download is slow).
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
    // firing search+search+playback at once overwhelms a connection-limited
    // NVR. Export a clip starting at the playhead (NVR downloads run below
    // realtime, so longer clips take a while — the button shows progress).
    // ---- Delete recordings (feature recordDelete, wire 650,
    // BaichuanFeaturesRecDelete.cpp) ----
    // Read again when the model changes: before the login a camera's row
    // doesn't say yet what it can do.
    property int _infoRevision: 0
    readonly property var deleteInfo: _infoRevision >= 0 && deviceRow >= 0 ? Devices.cameraInfo(deviceRow) : ({})
    // Only on the host's own disk, not the camera's card.
    readonly property bool canDeleteRecord: deviceRow >= 0 && !!deleteInfo.capDeleteRecord
                                            && Devices.isAdminAt(deviceRow) && !page.sdCard
    property bool deleteBusy: false
    // The record file under the playhead, or null.
    function deleteTarget() {
        var segs = timeline.segments || [];
        for (var i = 0; i < segs.length; i++) {
            var s = segs[i];
            if (page.playheadSecs >= s.start && page.playheadSecs <= s.end && s.fileStart && s.fileEnd)
                return s;
        }
        return null;
    }
    function confirmDeleteRecording() {
        var seg = page.deleteTarget();
        if (!seg) {
            statusText.text = qsTr("Please select a file to delete.");
            return;
        }
        // Pause before the confirmation; Cancel resumes (wasPlaying).
        deleteAsk.wasPlaying = player.state === StreamPlayer.Streaming;
        if (deleteAsk.wasPlaying) {
            page._suppressResume = true;
            player.stop();
        }
        var hms = function (iso) { return iso.substring(11, 19); };
        deleteAsk.message = qsTr("Deleted recordings cannot be recovered. Are you sure you want to delete the recording from %1 to %2?")
                                .arg(hms(seg.fileStart)).arg(hms(seg.fileEnd));
        if (page.deleteRequest(seg).merge)
            deleteAsk.message += " " + qsTr("Both lenses' recordings are deleted.");
        deleteAsk.payload = seg;
        deleteAsk.confirmedDelete = false;
        deleteAsk.open();
    }
    function deleteRequest(seg) {
        var info = page.deleteInfo;
        var lenses = info.viewLensCount || 1; // also a second lens on its own channel
        // bmerge (a stand-alone binocular camera, or behind an NVR / hub a
        // binocular channel when the host has multi-stream replay,
        // <replayVersion> bit 9).
        var standaloneMulti = info.kind === "camera" && lenses > 1;
        return {
            chnbits: standaloneMulti ? ((1 << lenses) - 1) : (1 << info.channel),
            merge: standaloneMulti || (lenses > 1 && !!info.multiStreamReplay),
            streamType: seg.streamType || 0,
            start: seg.fileStart,
            end: seg.fileEnd
        };
    }
    function deleteRecording(seg) {
        page.deleteBusy = true;
        statusText.text = qsTr("Deleting\u2026");
        Devices.writeFeature(page.deviceRow, "recordDelete", page.deleteRequest(seg));
    }

    function exportClip(secs) {
        var from = Math.floor(page.playheadSecs);
        page.exportRange(from, Math.min(86400, from + secs), true);
    }

    // Export [fromSec, toSec of the selected day (seconds since midnight).
    // Stops playback first: the export takes its own Baichuan session and an
    // NVR serves few of them at once. The file under the playhead, only an AI
    // alarm file (vehicle, custom AI is compiled out) whose key matches, at
    // most 300 s long.
    property var motionTrackFile: null
    function downloadTrajectory() {
        var hit = page.thumbFileAt(page._pointerMs);
        if (!hit) {
            page.toastRequested(qsTr("Choose a recording first."));
            return;
        }
        if (page.playerEncrypted) // Nothing happens
            return;
        var ai = ["people", "vehicle", "animal", "package"];
        var isAi = false;
        for (var i = 0; i < hit.kinds.length && !isAi; i++)
            if (ai.indexOf(hit.kinds[i]) >= 0) isAi = true;
        if (!isAi) {
            page.toastRequested(qsTr("Nothing in this recording left a track. Try another one."));
            return;
        }
        if (hit.end - hit.start > 300000) {
            page.toastRequested(qsTr("This recording is too long for one picture. Filter by event first."));
            return;
        }
        page.motionTrackFile = hit;
        var cam = Devices.cameraInfo(page.deviceRow);
        motionTrackDialog.ask(qsTr("%1  ·  %2 – %3").arg(cam && cam.name ? cam.name : "")
                                  .arg(page.hms(hit.start / 1000)).arg(page.hms(hit.end / 1000)));
    }
    function generateMotionTrack(timestamps) {
        var f = page.motionTrackFile;
        if (!f) return;
        var from = page.activeDay0 + Math.floor(f.start / 1000);
        var to = page.activeDay0 + Math.ceil(f.end / 1000);
        if (!Devices.generateMotionTrack(page.deviceRow, from, to, timestamps)) {
            page.toastRequested(qsTr("Operation failed."));
            return;
        }
        if (motionTrackDialog.phase !== "failed")   // refused at once: already failed
            motionTrackDialog.running();
    }
    MotionTrackDialog {
        id: motionTrackDialog
        onGenerateRequested: (timestamps) => page.generateMotionTrack(timestamps)
        onCancelRequested: { Devices.cancelMotionTrack(); page.toastRequested(qsTr("Generation canceled.")); }
        onExitRequested: page.toastRequested(qsTr("Generation canceled."))
    }
    Connections {
        target: Devices
        function onMotionTrackProgress(row, f) {
            if (row === page.deviceRow) motionTrackDialog.progress = f;
        }
        function onMotionTrackDone(row, path) {
            if (row === page.deviceRow) motionTrackDialog.finish(path);
        }
        function onMotionTrackFailed(row, error, noTrack) {
            if (row !== page.deviceRow) return;
            Logs.uiDebug("motion track failed: " + error);
            // No trajectory and the page closes; a download failure ->
            // Exit/Retry.
            if (noTrack) {
                motionTrackDialog.close();
                page.toastRequested(qsTr("Operation failed."));
            } else {
                motionTrackDialog.fail();
            }
        }
    }
    function exportRange(fromSec, toSec, mainStream) {
        if (toSec <= fromSec)
            return;
        // Nothing downloads from the SD card.
        if (page.sdCard) {
            statusText.text = qsTr("Downloading not supported.");
            return;
        }
        if (exportBtn.busy) {
            statusText.text = qsTr("An export is already running");
            return;
        }
        // Only a file whose key matches is downloaded.
        if (page.playerEncrypted) {
            statusText.text = qsTr("The file is encrypted.");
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
        // A dual-lens camera saves both lenses. There is no
        // length cap.
        var dualExport = page.dualLens;
        var day = new Date(page.selYear, page.selMonth - 1, page.selDay).getTime() / 1000;
        page._suppressResume = true;
        player.stop();
        exportBtn.progress = 0;
        statusText.text = qsTr("Exporting %1 (%2)…").arg(page.spanText(toSec - fromSec))
                                                   .arg(mainStream ? "HD" : "SD");
        var cam = Devices.cameraInfo(page.deviceRow);
        exportDialog.start(qsTr("%1  ·  %2 – %3 (%4)  ·  %5")
                               .arg((cam && cam.name ? cam.name : "")
                                    + (dualExport ? qsTr(" (Camera 1 and Camera 2)") : ""))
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
    FishModeDialog {
        id: fishDialog
        // Saved per channel, the view follows at once.
        onSelected: (installType, expandType) => {
            Devices.setFishEyeLocalTypes(page.deviceRow, installType, expandType);
            page.fishTypes = { "install": installType, "expand": expandType };
        }
    }
    SingleSelectDialog {
        id: trackDialog
        title: qsTr("Auto Framing")
        description: qsTr("Follows the person, vehicle or animal up close instead of showing the whole wide picture. If you can't turn it on, Auto Framing is off in the camera's settings, %1.")
                     .arg("<a href=\"settings\">" + qsTr("Go to Settings") + "</a>")
        options: [qsTr("On"), qsTr("Off")]
        onPicked: (index) => page.pickTrack(index === 0)
        // openAutoTrackSettings: the camera's tracking settings (ours sit in
        // its PTZ panel's Tracking tab).
        onLinkActivated: { close(); page.openAutoTrackSettings(page.deviceRow); }
    }
    ConfirmDialog {
        id: deleteAsk
        property bool wasPlaying: false
        property bool confirmedDelete: false
        title: ""
        confirmLabel: qsTr("OK")
        onConfirmed: (seg) => { confirmedDelete = true; page.deleteRecording(seg); }
        onClosed: {
            if (!confirmedDelete && wasPlaying)
                page.playAt(page.playheadSecs);
            wasPlaying = false;
        }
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

    // Range mode: pick the clip on the timeline.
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
    // ---- Fish mode --------------------------------------------------------
    // The channel's <fishEye> and a fisheye picture in the frames; not while
    // encrypted. Single view only.
    readonly property bool capFishEye: deviceRow >= 0 && paneCount === 1 && !!Devices.cameraInfo(deviceRow).capFishEye
    readonly property bool fishMode: capFishEye && player.picType >= 1 && player.picType <= 3
                                     && !(player.encryptInfo && player.encryptInfo.prompt)
    property var fishTypes: ({ "install": 0, "expand": 0 })
    property bool fishDrag: false
    property var fishOsd: ({})    // the channel's OSD (cmd 44), drawn over dewarped views
    property string fishDateFmt: "" // systemTime (cmd 104) osdFormat / timeFormat
    onFishModeChanged: {
        if (!fishMode)
            fishDrag = false; // Drag mode off when unavailable
        zoom0.reset();
    }
    function fishExpandType() {
        var it = fishTypes.install, ex = fishTypes.expand;
        if (ex === 0) return it === 1 ? 2 : it === 2 ? 3 : 1;
        if (ex === 1) return it === 0 ? 6 : 7;
        if (ex === 2) return 5;
        if (ex === 3) return 4;
        if (ex === 4) return 8;
        if (ex === 5) return 9;
        return 1;
    }
    function loadFishState() {
        fishTypes = deviceRow >= 0 ? Devices.fishEyeLocalTypes(deviceRow) : { "install": 0, "expand": 0 };
        fishOsd = {};
        fishDateFmt = "";
        if (capFishEye) {
            Devices.fetchFeature(deviceRow, "osd");
            Devices.fetchFeature(deviceRow, "systemTime");
        }
    }
    // 0..5 = top left/centre/right, bottom left/centre/right; anything else
    // falls back (time 49 = top centre, name 81 = bottom centre).
    function osdPos(x, y, fallback) {
        if (x === 65537 && y === 1) return 1;
        if (x === 1 && y === 1) return 0;
        if (x === 65536 && y === 1) return 2;
        if (x === 65537 && y === 65536) return 4;
        if (x === 1 && y === 65536) return 3;
        if (x === 65536 && y === 65536) return 5;
        return fallback;
    }
    // (date MM/dd/yyyy for MDY, yyyy/MM/dd for YMD, else dd/MM/yyyy; then
    // "hh:mm:ss E" 12-hour or "HH:mm:ss E"), else "yyyy-MM-dd HH:mm:ss".
    function fishTimeText(epochSecs) {
        var d = new Date(epochSecs * 1000);
        function p2(v) { return String(v).padStart(2, "0"); }
        var Y = d.getFullYear(), M = p2(d.getMonth() + 1), D = p2(d.getDate());
        if (fishDateFmt === "")
            return Y + "-" + M + "-" + D + " " + p2(d.getHours()) + ":" + p2(d.getMinutes()) + ":" + p2(d.getSeconds());
        var f = fishDateFmt.split("|");
        // Only MDY / YMD by name.
        var date = f[0] === "MDY" ? M + "/" + D + "/" + Y
                 : f[0] === "YMD" ? Y + "/" + M + "/" + D : D + "/" + M + "/" + Y;
        var h = d.getHours();
        if (f[1] === "1")
            h = h % 12 === 0 ? 12 : h % 12;
        return date + " " + p2(h) + ":" + p2(d.getMinutes()) + ":" + p2(d.getSeconds()) + " "
             + Qt.locale().dayName(d.getDay(), Locale.ShortFormat);
    }
    onCapFishEyeChanged: loadFishState()

    function hms(sec) { return TimeText.dayTime(sec); }
    function spanText(s) { return TimeText.words(s); }

    function openAt(hostId, channel, timestamp) {
        // Event jump targets one specific camera and moment — single-pane flow.
        setPaneCount(1);
        page.missedEvent = null;
        // Kept, a filter without the event's own type left nothing to play at
        // the jump: an animal event with Animal unticked opened on a black
        // picture or "no footage".
        if (!page.filterAll)
            console.info("event jump: event type filter reset to all");
        page.selectAllKinds();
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
        function onFeatureLoaded(row, name, value, supported) {
            if (name === "playbackEventGates" && row === page.deviceRow)
                page.eventGatesCfg = supported && value && value.range ? { "row": row, "gates": value.range } : null;
            if (name === "osd" && row === page.deviceRow && page.capFishEye)
                page.fishOsd = value || {};
            if (name === "systemTime" && row === page.deviceRow && page.capFishEye && value && value.osdFormat)
                page.fishDateFmt = value.osdFormat + "|" + (value.timeFormat === 1 ? "1" : "0");
        }
        function onSettingApplied(row, command, ok, err) {
            if (row !== page.deviceRow || command !== "feature:recordDelete" || !page.deleteBusy) return;
            page.deleteBusy = false;
            if (ok) {
                statusText.text = qsTr("Deleted.");
                page.refresh(); // The day only
            } else {
                statusText.text = qsTr("Failed to delete. Please try again.");
            }
        }
        function onClipExported(row, path, morePaths) {
            exportBtn.busy = false;
            statusText.text = morePaths && morePaths.length > 0
                ? qsTr("Clips saved: %1 and %2").arg(path).arg(morePaths.join(", "))
                : qsTr("Clip saved: %1").arg(path);
            exportDialog.finish(path, morePaths || []);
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
        function onRecordingsFound(row, segments, year, month, day) {
            if (!page.isShownDay(year, month, day))
                return;   // an older day's search
            if (page.paneCount === 4) {
                page._setGridSearching(row, false);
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
            // Lens 1 shown alone: lens 0's answer (a search from before the
            // lens switch) isn't what the timeline shows.
            if (page.lens === 1 && page.dualLens && !page.binocular)
                return;
            page.markSearched(row);
            if (row === page.deviceRow) {
                timeline.segments = segments;
                if (!(page.lens === 1 && page.dualLens))
                    page._storeDay(page.activeDay0, { segments: segments, events: [] });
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
                // Test hook (RL_PLAYBACK_ADJACENT): load a neighbour day once,
                // with the whole window in view.
                if (typeof playbackAdjacentDay !== "undefined" && playbackAdjacentDay !== 0
                    && !page._adjacentHookDone) {
                    page._adjacentHookDone = true;
                    page.requestAdjacentDay(playbackAdjacentDay);
                    timeline.zoom = 0.5;
                    timeline.viewStart = playbackAdjacentDay < 0 ? -86400 : 0;
                }
                // Test hook: auto-play the first recording ONCE to verify the video path.
                if (typeof playbackAutoplay !== "undefined" && playbackAutoplay
                    && segments.length > 0 && !page._autoplayed) {
                    page._autoplayed = true;
                    page.playAt(segments[0].start); // exact segment start
                }
            }
        }
        // A second lens's own file list (searchRecordings with lens 1).
        function onLensRecordingsFound(row, lens, segments, year, month, day) {
            if (lens !== 1 || !page.isShownDay(year, month, day))
                return;
            if (page.paneCount === 4) {
                var id = 1000 + row;
                page._setGridSearching(id, false);
                if (page.gridRows.indexOf(id) < 0)
                    return;
                var s = Object.assign({}, page.gridSegs);
                s[id] = segments;
                page.gridSegs = s;
                if (page.gridEvents[row] === undefined) {
                    var g = Object.assign({}, page.gridEvents);
                    g[row] = page.inboxMarkers(row);
                    page.gridEvents = g;
                    page.searchEvents(row);
                }
                page.recomputeGrid();
                page.resumePaneIfPending(id);
                return;
            }
            if (row === page.deviceRow && page.binocular) {
                page.lens2Segs = segments;
                page._pushPlaybackFiles();
                Devices.searchAlarmEvents(row, page.selYear, page.selMonth, page.selDay, 1, page.playingHd);
                // A session opened before this list carries no second
                // <duration>: open it again so the second cell plays too.
                if (page.binocularV2 && segments.length > 0 && player.state === StreamPlayer.Streaming
                    && player2.state !== StreamPlayer.Streaming)
                    page.replayCurrent();
                return;
            }
            if (row !== page.deviceRow || page.lens !== 1 || !page.dualLens)
                return;
            page.markSearched(row);
            timeline.segments = segments;
            page._storeDay(page.activeDay0, { segments: segments, events: [] });
            statusText.text = Devices.lensName(row, 1) + " · " + segments.length + qsTr(" recordings");
            page.dayEvents = page.inboxMarkers(row);
            page.searchEvents(row);
            if (page._pendingPlaySecs >= 0) {
                var sec = page._pendingPlaySecs;
                page._pendingPlaySecs = -1;
                page.playAt(sec);
            }
        }
        function onLensRecordingsFailed(row, lens, error, year, month, day) {
            if (lens !== 1 || !page.isShownDay(year, month, day))
                return;
            if (page.paneCount === 4) {
                var id = 1000 + row;
                page._setGridSearching(id, false);
                if (page.gridRows.indexOf(id) < 0)
                    return;
                var s = Object.assign({}, page.gridSegs);
                s[id] = [];
                page.gridSegs = s;
                page.recomputeGrid();
                statusText.text = error;
                return;
            }
            if (row === page.deviceRow && page.binocular) {
                page.lens2Segs = [];
                return;
            }
            if (row === page.deviceRow && page.lens === 1 && page.dualLens) {
                page.markSearched(row, true);
                page._pendingPlaySecs = -1;
                timeline.segments = [];
                statusText.text = error;
            }
        }
        function onRecordingDayFound(row, lens, year, month, day, segments) {
            var day0 = new Date(year, month - 1, day).getTime() / 1000;
            if (row !== page.deviceRow || day0 !== page._dayLoading || page._dayEventsPending)
                return;
            page._storeDay(day0, { segments: segments, events: [] });
            // Only the camera's own lens has an alarm-file search.
            if (lens === 0 || !page.dualLens) {
                page._dayEventsPending = true;
                Devices.searchAlarmEvents(row, year, month, day);
            } else {
                page._finishDay(true);
            }
        }
        function onRecordingDayFailed(row, lens, year, month, day, error) {
            var day0 = new Date(year, month - 1, day).getTime() / 1000;
            if (row !== page.deviceRow || day0 !== page._dayLoading)
                return;
            console.warn("Playback: neighbour day search failed:", error);
            page._finishDay(false);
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
            // A neighbour day's alarm files (its window entry).
            var nd0 = new Date(year, month - 1, day).getTime() / 1000;
            if (page._dayEventsPending && row === page.deviceRow && nd0 === page._dayLoading) {
                page._storeDay(nd0, { events: page.withAnimals(events, (page._days[nd0] || {}).segments || []) });
                page._finishDay(true);
                return;
            }
            page._eventSearchDone(row, year, month, day);
            if (year !== page.selYear || month !== page.selMonth || day !== page.selDay)
                return; // an answer for a day no longer shown
            if (page.paneCount === 4) {
                if (!page.gridHasRow(row))
                    return;
                var g = Object.assign({}, page.gridEvents);
                g[row] = events;
                page.gridEvents = g;
                page.recomputeGrid();
            } else if (row === page.deviceRow) {
                page.dayEvents = events;
                if (page._days[page.activeDay0] !== undefined)
                    page._storeDay(page.activeDay0, { events: page.withAnimals(events, timeline.segments) });
            }
        }
        function onAlarmEventsFailed(row, year, month, day, error) {
            var nd0 = new Date(year, month - 1, day).getTime() / 1000;
            if (page._dayEventsPending && row === page.deviceRow && nd0 === page._dayLoading) {
                page._finishDay(true);   // the records stand; markers are extra
                return;
            }
            page._eventSearchDone(row, year, month, day);
            // The inbox's markers stay up; they're the best available.
            console.warn("Playback: event search failed for row", row, "-", error);
        }
        function onRecordingsFailed(row, error, year, month, day) {
            if (!page.isShownDay(year, month, day))
                return;   // an older day's search
            if (page.paneCount === 4) {
                page._setGridSearching(row, false);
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
            if (page.lens === 1 && page.dualLens && !page.binocular)
                return;   // lens 0's, while lens 1 is shown alone
            page.markSearched(row, true);
            if (row === page.deviceRow) {
                timeline.segments = [];
                statusText.text = error;
            }
        }
        // Re-fetch once the selected device finishes connecting (its client
        // isn't primed at page-load time, so the initial fetch returns empty).
        function onDataChanged(topLeft, bottomRight) {
            page.followLensCounts();
            if (page.deviceRow >= topLeft.row && page.deviceRow <= bottomRight.row) {
                page._infoRevision++;
                page.refreshRotation();
            }
            if (page.paneCount === 4) {
                // Only a pane with no answer and no search running.
                for (var i = 0; i < 4; i++) {
                    var r = page.gridRows[i];
                    var rr = page.idRow(r);
                    if (r >= 0 && rr >= topLeft.row && rr <= bottomRight.row
                        && page.gridSegs[r] === undefined && page._gridSearching[r] !== true)
                        page.searchGridId(r);
                }
                return;
            }
            // Searched again only after a failure (a camera still connecting
            // fails with "device not ready") or when none ran for this day. A
            // month asked for before the camera was ready got none.
            if (page.deviceRow >= topLeft.row && page.deviceRow <= bottomRight.row
                && (page.dayStateNow === "" || page.dayStateNow === "failed"))
                page.refresh(page._dayCache[page._daysKey(page.deviceRow, page.selYear, page.selMonth)]
                             === undefined);
        }
        // Rows shift when devices come or go; the arrangement tracks cameras,
        // not indices, so rebuild it from the store rather than patching.
        function onRowsRemoved() {
            page.refreshLensCounts();
            if (page.paneCount === 4) { page.gridSegs = ({}); page._gridSearching = ({}); page.initGridRows(); page.refresh(); }
        }
        function onRowsInserted() {
            page.refreshLensCounts();
            if (page.paneCount === 4) { page.gridSegs = ({}); page._gridSearching = ({}); page.initGridRows(); page.refresh(); }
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
                    // Headless runs (RL_PLAYBACK_ROW) open a given camera.
                    // Picked once the cameras are online (8 s after start).
                    Timer {
                        running: typeof initialPlaybackRow !== "undefined" && initialPlaybackRow > 0
                        interval: 8000
                        onTriggered: deviceCombo.currentIndex = initialPlaybackRow
                    }
                    Layout.preferredWidth: 240
                    onCurrentIndexChanged: {
                        // Switching cameras keeps the date and playhead: once the new
                        // camera's recordings load, resume playing at this same moment
                        // (the event-jump flow drives its own epoch instead).
                        var resume = page.deviceRow >= 0 && page.playheadSecs > 0
                                     && page._pendingPlayEpoch <= 0;
                        // The old camera's session would play on until the
                        // new camera's day loads.
                        if (page.deviceRow >= 0 && currentIndex !== page.deviceRow)
                            page.stopForReload();
                        page.deviceRow = currentIndex;
                        page.refreshRotation();
                        if (resume)
                            page._pendingPlaySecs = page.playheadSecs;
                        page.refresh(true);
                    }
                }
                // 1 / 4 pane layout.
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
                // Each lens of a binocular pair zooms on its own.
                LensZoom { id: zoom0; view: video }
                LensZoom { id: zoom1; view: video2 }

                Item {
                    anchors.fill: parent
                    anchors.margins: 1
                    clip: true

                    // Binocular: two cells, the second lens first when
                    // lensSwap. Side by side in halves in a wide box; else
                    // stacked, each as tall as its picture's aspect wants,
                    // touching and centred as a pair.
                    id: cellBox
                    readonly property bool cellsWide: width >= height
                    readonly property real ar0: video.sourceRect.height > 0
                                                ? video.sourceRect.width / video.sourceRect.height : 16 / 9
                    readonly property real ar1: video2.sourceRect.height > 0
                                                ? video2.sourceRect.width / video2.sourceRect.height : 16 / 9
                    readonly property real arFirst: page.lensSwap ? ar1 : ar0
                    readonly property real arSecond: page.lensSwap ? ar0 : ar1
                    readonly property real stackW: width * Math.min(1, height / (width / arFirst + width / arSecond))
                    readonly property real hFirst: stackW / arFirst
                    readonly property real hSecond: stackW / arSecond
                    readonly property real stackTop: (height - hFirst - hSecond) / 2
                    // Lens l's cell: {x, y, w, h}.
                    function cellRect(l) {
                        if (!page.binocular)
                            return { x: 0, y: 0, w: width, h: height };
                        var pos = (l === 1) !== page.lensSwap ? 1 : 0; // place in the pair
                        if (cellsWide)
                            return { x: pos * width / 2, y: 0, w: width / 2, h: height };
                        return { x: (width - stackW) / 2, y: pos === 0 ? stackTop : stackTop + hFirst,
                                 w: stackW, h: pos === 0 ? hFirst : hSecond };
                    }
                    readonly property var rect0: cellRect(0)
                    readonly property var rect1: cellRect(1)
                    // The zoom of the picture at (x, y).
                    function zoomOf(x, y) {
                        if (!page.binocular)
                            return zoom0;
                        const second = cellsWide ? x >= width / 2 : y >= stackTop + hFirst;
                        return second !== page.lensSwap ? zoom1 : zoom0;
                    }
                    readonly property bool pair: page.binocular
                    onPairChanged: zoom1.reset()
                    Item { // clipped, so a zoomed picture stays off the other lens's
                        x: cellBox.rect1.x; y: cellBox.rect1.y
                        width: cellBox.rect1.w; height: cellBox.rect1.h
                        clip: true
                        VideoOutput {
                            SoftwarePicture { anchors.fill: parent }
                            id: video2
                            anchors.fill: parent
                            fillMode: VideoOutput.PreserveAspectFit
                            visible: page.binocular && page.hasPicture && page.cellHasFile(1) && !page.privacyCell
                            orientation: page.camRotation
                            transform: [
                                Scale {
                                    origin.x: video2.width / 2
                                    origin.y: video2.height / 2
                                    xScale: zoom1.zoom
                                    yScale: zoom1.zoom
                                },
                                Translate { x: zoom1.panX; y: zoom1.panY }
                            ]
                        }
                    }
                    Item { // clipped, so a zoomed picture stays off the other lens's
                        x: cellBox.rect0.x; y: cellBox.rect0.y
                        width: cellBox.rect0.w; height: cellBox.rect0.h
                        clip: true
                        VideoOutput {
                            SoftwarePicture { id: softPicture; anchors.fill: parent }
                            id: video
                            anchors.fill: parent
                            fillMode: VideoOutput.PreserveAspectFit
                            visible: page.hasPicture && (!page.binocular || page.cellHasFile(0)) && !page.privacyCell
                            orientation: page.camRotation
                            transform: [
                                Scale {
                                    origin.x: video.width / 2
                                    origin.y: video.height / 2
                                    xScale: zoom0.zoom
                                    yScale: zoom0.zoom
                                },
                                Translate { x: zoom0.panX; y: zoom0.panY }
                            ]
                        }
                    }

                    MouseArea {
                        id: zoomMouse
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton
                        property real lastX: 0
                        property real lastY: 0
                        property var grabbed: zoom0 // the picture a drag started on
                        cursorShape: zoom0.zoom > 1.0 || zoom1.zoom > 1.0 ? Qt.OpenHandCursor : Qt.ArrowCursor
                        // Zoom by `factor` around (x, y): the spot there stays where it is.
                        function zoomAt(factor, x, y) { cellBox.zoomOf(x, y).zoomAt(factor, zoomMouse, x, y); }
                        onPressed: (m) => { lastX = m.x; lastY = m.y; grabbed = cellBox.zoomOf(m.x, m.y); }
                        onPositionChanged: (m) => {
                            if (grabbed.zoom > 1.0 && (m.buttons & Qt.LeftButton)) {
                                grabbed.panBy(m.x - lastX, m.y - lastY);
                                lastX = m.x; lastY = m.y;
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
                        enabled: !page.fishMode || softPicture.active // the fish views take the gestures
                    }

                    // Fish mode: the picture redrawn in the chosen view. The
                    // cell is the whole viewport; a portrait one is a square
                    // of its width.
                    FisheyeView {
                        id: fishView
                        readonly property bool square: video.height > video.width
                        // Needs the graphics card: without one the picture stays plain.
                        visible: page.fishMode && page.hasPicture && !softPicture.active
                        x: video.x; y: video.y + (square ? (video.height - video.width) / 2 : 0)
                        width: video.width; height: square ? video.width : video.height
                        sourceItem: video
                        sourceRect: video.contentRect
                        frameSize: Qt.size(video.sourceRect.width, video.sourceRect.height)
                        expandType: page.fishExpandType()
                        interactive: page.fishDrag
                    }
                    // The OSD drawn over a dewarped view (13 sp with a
                    // shadow): the name and time where the OSD config puts
                    // them, each only if shown; the watermark (50 x 13 dp)
                    // when the OSD has it on. Its image is Reolink's logo,
                    // which isn't copied here: a text mark stands in. It sits at the bottom right.
                    Item {
                        visible: fishView.visible
                        x: fishView.x; y: fishView.y; width: fishView.width; height: fishView.height
                        Repeater {
                            model: [
                                { "show": !!page.fishOsd.nameEnable, "text": page.fishOsd.name || "",
                                  "pos": page.osdPos(page.fishOsd.nameX, page.fishOsd.nameY, 4) },
                                { "show": !!page.fishOsd.timeEnable, "time": true,
                                  "pos": page.osdPos(page.fishOsd.timeX, page.fishOsd.timeY, 1) }
                            ]
                            Text {
                                required property var modelData
                                visible: modelData.show
                                anchors.fill: parent
                                anchors.margins: 6
                                horizontalAlignment: modelData.pos % 3 === 0 ? Text.AlignLeft
                                                   : modelData.pos % 3 === 1 ? Text.AlignHCenter : Text.AlignRight
                                verticalAlignment: modelData.pos < 3 ? Text.AlignTop : Text.AlignBottom
                                text: modelData.time
                                      ? page.fishTimeText(new Date(page.selYear, page.selMonth - 1, page.selDay).getTime() / 1000
                                                          + page.playheadSecs)
                                      : modelData.text
                                color: "white"; font.pixelSize: 13
                                style: Text.Raised; styleColor: "black"
                            }
                        }
                        Text {
                            visible: !!page.fishOsd.watermark
                            anchors.right: parent.right; anchors.bottom: parent.bottom
                            anchors.margins: 6
                            width: 50; height: 13
                            text: "reolink"; color: "white"; opacity: 0.8
                            font.pixelSize: 12; font.bold: true
                            fontSizeMode: Text.Fit; minimumPixelSize: 6
                            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                        }
                    }
                }

                // Zoom badge, one per picture
                Repeater {
                    model: page.binocular ? [0, 1] : [0]
                    Rectangle {
                        required property int modelData
                        readonly property var lensZoom: modelData === 1 ? zoom1 : zoom0
                        readonly property var r: modelData === 1 ? cellBox.rect1 : cellBox.rect0
                        visible: lensZoom.zoom > 1.01
                                 && (modelData === 1 ? player2 : player).state === StreamPlayer.Streaming
                        x: r.x + 6; y: r.y + 6
                        radius: 3; color: "#80000000"
                        width: zoomBadge.implicitWidth + 12; height: zoomBadge.implicitHeight + 6
                        Text {
                            id: zoomBadge; anchors.centerIn: parent
                            text: parent.lensZoom.zoom.toFixed(1) + "×"
                            color: Theme.accent; font.pixelSize: 11
                        }
                    }
                }

                // Retry on connection error: NVRs are connection-limited and may
                // momentarily refuse the playback stream.
                StreamPlayer { id: player; videoSink: video.videoSink; retryOnError: true
                               speed: page.playSpeed
                               // Sound only at 1x: sped-up audio is noise and overruns the buffer.
                               audioEnabled: page.audioOn && page.paneCount === 1 && page.playSpeed === 1
                               // Its first frame is on screen: the picture is this selection's.
                               onStateChanged: {
                                   if (state === StreamPlayer.Streaming) page._picKey = page._selKey;
                                   // The second lens rides this session (or, without
                                   // V2, plays beside it): it ends with it.
                                   else if (state !== StreamPlayer.Connecting && state !== StreamPlayer.Error) player2.stop();
                               } }
                // The second lens's cell (binocular); its frames come off the
                // first player's session (DeviceManager::startBaichuanPlaybackDual).
                StreamPlayer { id: player2; videoSink: video2.videoSink
                               speed: page.playSpeed
                               audioEnabled: false }
                Connections {
                    target: Devices
                    function onLensAlarmEventsFound(row, lens, year, month, day, events) {
                        if (row === page.deviceRow && page.binocular && year === page.selYear
                            && month === page.selMonth && day === page.selDay)
                            page.lens2Events = events;
                    }
                    function onLensAlarmEventsFailed(row, lens, year, month, day, error) {
                        console.warn("Playback: second lens event search failed:", error);
                    }
                }

                // plus "Switch" to the Auto Framing choice.
                Column {
                    anchors.centerIn: parent
                    spacing: 10
                    visible: page.trackStream && page.missedEvent === null
                             && page._searchedKey === page._selKey + "/" + page.lens
                             && player.state !== StreamPlayer.Streaming
                             && player.state !== StreamPlayer.Connecting
                             && !page.inRecording(page.playheadSecs)
                    Text { anchors.horizontalCenter: parent.horizontalCenter
                           text: qsTr("Nothing was recorded in this time.")
                           color: Theme.textMuted; font.pixelSize: 13 }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: swTxt.implicitWidth + 24; height: 30; radius: Theme.radius
                        color: swHover.hovered ? Theme.surfaceAlt : Theme.surface
                        border.color: Theme.accent
                        Text { id: swTxt; anchors.centerIn: parent; text: qsTr("Switch")
                               color: Theme.text; font.pixelSize: 12 }
                        HoverHandler { id: swHover }
                        TapHandler { onTapped: page.showTrackSelector() }
                    }
                }

                Text {
                    anchors.centerIn: parent
                    visible: !page.trackStream && page.paneCount === 1 && !page.binocular
                             && page.missedEvent === null
                             && !(page._suppressResume && page.hasPicture)
                             && page._searchedKey === page._selKey + "/" + page.lens
                             && player.state !== StreamPlayer.Streaming
                             && player.state !== StreamPlayer.Connecting
                             && !page._pausedBySystem
                             && !page.privacyCell
                             && page._noFootageAt(page.playheadSecs)
                    text: qsTr("No footage at this time")
                    color: Theme.textMuted; font.pixelSize: 13
                }

                // Binocular: each cell's own state: loading, failed with a
                // retry, or no file for its lens at the playhead.
                Repeater {
                    model: page.binocular ? [0, 1] : []
                    Item {
                        id: cellState
                        required property int modelData
                        readonly property var r: modelData === 1 ? cellBox.rect1 : cellBox.rect0
                        readonly property var pl: modelData === 1 ? player2 : player
                        readonly property bool searched: page._searchedKey === page._selKey + "/" + page.lens
                        readonly property bool loading: pl.state === StreamPlayer.Connecting
                        readonly property bool failed: pl.state === StreamPlayer.Error
                        readonly property bool noFile: searched && !page.cellHasFile(modelData)
                                                       && page.missedEvent === null
                        x: r.x + 1; y: r.y + 1; width: r.w; height: r.h
                        Column {
                            anchors.centerIn: parent
                            spacing: 8
                            visible: cellState.loading || cellState.failed
                                     || (cellState.noFile && !page.privacyCell)
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: cellState.noFile ? qsTr("Nothing was recorded in this time.")
                                      : cellState.failed ? qsTr("Failed to load.")
                                      : qsTr("Loading stream...")
                                color: Theme.textMuted; font.pixelSize: 13
                            }
                            Rectangle {
                                visible: cellState.failed && !cellState.noFile
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: retryTxt.implicitWidth + 24; height: 28; radius: Theme.radius
                                color: retryHover.hovered ? Theme.surfaceAlt : Theme.surface
                                border.color: Theme.border
                                Text { id: retryTxt; anchors.centerIn: parent; text: qsTr("Retry")
                                       color: Theme.text; font.pixelSize: 12 }
                                HoverHandler { id: retryHover }
                                TapHandler { onTapped: page.retryCell(cellState.modelData) }
                            }
                        }
                    }
                }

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

                EncryptedOverlay {
                    anchors.fill: parent
                    z: 5
                    visible: page.playerEncrypted
                    onView: page.askRecordCode(page.deviceRow, player.encryptInfo,
                                               function () { page.playAt(page.playheadSecs); })
                }

                Column {
                    anchors.centerIn: parent
                    spacing: Theme.spacing
                    visible: player.state !== StreamPlayer.Streaming && page.missedEvent === null && !page.playerEncrypted
                    BusyIndicator {
                        anchors.horizontalCenter: parent.horizontalCenter
                        running: player.state === StreamPlayer.Connecting
                        visible: running; width: 32; height: 32
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        // Not over a paused or stopped picture: the hint is for an empty view.
                        visible: player.state === StreamPlayer.Error
                                 || (!page.hasPicture && (page.paneCount !== 1 || page._inPlayingFile(page.playheadSecs)))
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
                        onEncryptedView: (info) => page.askRecordCode(pbPane.deviceRow, info, function () { pbPane.replay(); })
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
                        dualLens: page.rowIsDual(index)
                        label: page.rowIsDual(index) ? name + " · " + Devices.lensName(index, 0) : name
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
                        onLensRequested: (l) => page.assignGridPane(slot, l === 1 ? 1000 + index : index)
                        // Slide to the new cell (or grow to full size) so the
                        // change reads as movement.
                        Behavior on x { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                        Behavior on y { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                        Behavior on width { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                        Behavior on height { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                    }
                }

                // A dual-lens camera's second lens (pane id 1000 + row). Only
                // dual-lens rows ever get a slot here.
                Repeater {
                    id: lens2Repeater
                    model: Devices
                    PlaybackPane {
                        id: pbPane
                        onEncryptedView: (info) => page.askRecordCode(pbPane.deviceRow, info, function () { pbPane.replay(); })
                        required property int index
                        required property string name
                        required property int rotationOverride
                        readonly property int slot: page.gridRows.indexOf(1000 + index)
                        readonly property bool isMax: page.maximizedRow === 1000 + index
                        speed: page.playSpeed
                        visible: slot >= 0
                        width: isMax ? gridBox.width : gridBox.cw
                        height: isMax ? gridBox.height : gridBox.ch
                        x: isMax ? 0 : (slot >= 0 ? gridBox.slotX(slot) : 0)
                        y: isMax ? 0 : (slot >= 0 ? gridBox.slotY(slot) : 0)
                        z: isMax ? 10 : 0
                        deviceRow: index      // fixed: the pane follows its camera
                        paneIndex: slot
                        dualLens: page.rowIsDual(index)
                        label: name + " · " + Devices.lensName(index, 1)
                        lens: 1
                        viewRotation: rotationOverride
                        segments: page.gridSegs[1000 + index] || []
                        playheadSecs: page.playheadSecs
                        // HD only while maximized; restoring forces SD (the pane
                        // handles the switch-back itself when this goes false).
                        showHdToggle: isMax && page.rowIsDual(index) && page._lens2HdOf(index)
                        audioOn: page.audioOn && page.paneCount === 4 && page.audioRow === 1000 + index
                        dayEpoch: new Date(page.selYear, page.selMonth - 1,
                                           page.selDay, 0, 0, 0).getTime() / 1000
                        onStreamingChanged: page.countStreaming()
                        onDoubleClicked: page.maximizedRow = isMax ? -1 : 1000 + index
                        onCameraRequested: (row) => page.assignGridPane(slot, row)
                        onCameraDropped: (pane, row) => page.assignGridPane(pane, row)
                        onLensRequested: (l) => page.assignGridPane(slot, l === 1 ? 1000 + index : index)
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
                // The playhead glides between the once-a-second samples.
                playing: player.state === StreamPlayer.Streaming || page.streamingPanes > 0
                rate: page.playSpeed
                events: page.shownEvents
                passes: page.eventPasses
                colorKind: page.eventColorKind
                selecting: page.clipMode
                playable: page.paneCount === 1 && !page.filterAll
                          ? page._playingFiles().map(function (f) { return { start: f.start, end: f.end, type: "alarm" }; })
                          : page.binocular ? page._playingFiles() : null
                rangeStart: page.loadedStart - page.activeDay0
                rangeEnd: page.loadedEnd - page.activeDay0
                otherSegments: page.otherDaySegments
                otherEvents: page.otherDayEvents
                dayMarks: page.dayMarks
                emptyDays: page.emptyDays
                loadingDirs: page.paneCount === 1 ? page.loadingDirs : 0
                searching: page.paneCount === 1 ? page.dayStateNow === "searching"
                                                : Object.keys(page._gridSearching).length > 0
                labelFn: page.timelineLabel
                onAdjacentDayRequested: (dir) => page.requestAdjacentDay(dir)
                onSeek: (seconds) => page.playheadSecs = seconds  // move playhead only
                onCommit: (seconds) => {                           // start playback on release
                    if (page.paneCount === 1 && page.seekAcrossDays(seconds))
                        return;
                    page.playAt(seconds);
                }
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
                    property url icon: ""     // a Material Symbols PNG (src/ui/icons); else the glyph
                    property string tip: ""
                    // available: drawn dimmed but still clickable;
                    // enabledCtl: ignores clicks.
                    property bool available: true
                    property bool enabledCtl: true
                    signal activated()
                    width: 34; height: 30; radius: Theme.radius
                    color: cHover.hovered && enabledCtl ? Theme.surfaceAlt : Theme.surface
                    border.color: Theme.border
                    opacity: available && enabledCtl ? 1 : 0.45
                    Text { anchors.centerIn: parent; visible: parent.icon.toString() === ""
                           text: parent.glyph; color: Theme.text; font.pixelSize: 14 }
                    IconImage { anchors.centerIn: parent; visible: parent.icon.toString() !== ""
                                source: parent.icon; sourceSize: Qt.size(20, 20); color: Theme.text }
                    HoverHandler { id: cHover }
                    ToolTip {
                        visible: cHover.hovered && tip !== ""
                        delay: 500
                        x: (parent.width - width) / 2
                        y: -height - 8
                        contentItem: Text { text: tip; color: Theme.text; font.pixelSize: 11 }
                        background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                    }
                    TapHandler { onTapped: if (parent.enabledCtl) parent.activated() }
                }
                // Previous event, skip back 5 s, play, skip forward 5 s, next
                // event.
                Ctl { icon: "qrc:/icons/ui/event-prev.png"; tip: qsTr("Previous event"); available: page.hasPreviousEvent
                      onActivated: page.goToEvent(false) }
                Ctl { icon: "qrc:/icons/ui/skip-back-5.png"; tip: qsTr("Rewind %1").arg("5s"); enabledCtl: page.canSkip
                      onActivated: page.skipPlayback(false) }
                // Play/pause resumes at the current playhead in the active quality
                // (a StreamPlayer session is one-shot, so "play" re-opens the stream).
                // In grid mode the one control drives every pane.
                Ctl {
                    id: playCtl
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
                            page.playFromPlayhead();
                        }
                    }
                }
                Ctl { icon: "qrc:/icons/ui/skip-fwd-5.png"; tip: qsTr("Fast forward %1").arg("5s"); enabledCtl: page.canSkip
                      onActivated: page.skipPlayback(true) }
                Ctl { icon: "qrc:/icons/ui/event-next.png"; tip: qsTr("Next event"); available: page.hasNextEvent
                      onActivated: page.goToEvent(true) }
                Ctl { glyph: "⏹"; tip: qsTr("Stop")
                      onActivated: { page._suppressResume = true;
                                     player.stop(); page.stopAllPanes(); } }
                Ctl {
                    icon: "qrc:/icons/ui/" + (page.audioOn ? "volume-on" : "volume-off") + ".png"
                    tip: !page.audioOn
                         ? (page.paneCount === 4 ? qsTr("Sound (from the maximized camera, else the top-left one)")
                                                 : qsTr("Sound"))
                         : (page.paneCount === 1 && player.state === StreamPlayer.Streaming && !player.hasAudio)
                           ? qsTr("This recording has no audio")
                           : qsTr("Mute")
                    onActivated: page.audioOn = !page.audioOn
                }
                // Playback speed (playSpeeds). Sound plays at 1x only.
                Ctl {
                    id: speedCtl
                    width: 46
                    glyph: page.playSpeed + "\u00D7"
                    tip: page.playSpeed === 1 ? qsTr("Playback speed")
                                              : qsTr("Playback speed (sound only at 1\u00D7)")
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
                // Capture and record what plays. Single-pane only, like
                // Export.
                Ctl {
                    visible: page.paneCount === 1
                    icon: "qrc:/icons/ui/snapshot.png"
                    tip: qsTr("Save snapshot")
                    // Also the paused picture (saving the frame on screen is
                    // harmless).
                    enabledCtl: player.state === StreamPlayer.Streaming
                                || (page._suppressResume && page.hasPicture)
                    onActivated: {
                        var path;
                        if (page.binocular) {
                            // One picture per stream with a frame and a file
                            // at the moment; failed only when a save fails or
                            // none can be taken.
                            var saved = 0, failed = false;
                            for (var l = 0; l < 2; l++) {
                                var pl = l === 0 ? player : player2;
                                if (!page.cellHasFile(l) || !(pl.state === StreamPlayer.Streaming
                                                              || (page._suppressResume && page.hasPicture)))
                                    continue;
                                if (pl.saveFrame(page.camName(page.deviceRow) + " " + Devices.lensName(page.deviceRow, l)) === "")
                                    failed = true;
                                else
                                    saved++;
                            }
                            path = saved > 0 && !failed ? "ok" : "";
                        } else {
                            path = player.saveFrame(page.camName(page.deviceRow));
                        }
                        page.toastRequested(path !== "" ? qsTr("Snapshot saved")
                                                        : qsTr("Failed to snapshot."));
                    }
                }
                Ctl {
                    visible: page.paneCount === 1
                    icon: "qrc:/icons/ui/record.png"
                    tip: player.recording ? qsTr("Stop recording") : qsTr("Record video")
                    color: player.recording ? Theme.danger : (cHoverRec.hovered && enabledCtl ? Theme.surfaceAlt : Theme.surface)
                    enabledCtl: player.recording || player.state === StreamPlayer.Streaming
                    HoverHandler { id: cHoverRec }
                    onActivated: {
                        if (player.recording) player.stopRecording();
                        else if (page.playSpeed !== 1) page.toastRequested(qsTr("Go back to 1x speed to record."));
                        else if (!player.startRecording()) page.toastRequested(qsTr("Record failed."));
                    }
                }
                Connections {
                    target: player
                    function onRecordingSaved(path) { page.toastRequested(qsTr("The video is saved on this computer.")); }
                    function onRecordingFailed(error) { page.toastRequested(qsTr("Recording failed: %1").arg(error)); }
                }
                // Motion track (lens 1, on lens 2 it still takes the
                // channel's first stream). A new request replaces a running
                // one.
                Ctl {
                    visible: page.paneCount === 1 && page.hdMode
                             && page.deviceRow >= 0 && Devices.motionTrackSupported(page.deviceRow)
                    icon: "qrc:/icons/ui/ptz-tracking.png"
                    tip: qsTr("Motion Track")
                    onActivated: page.downloadTrajectory()
                }
                // A speed change ends a recording.
                Connections {
                    target: page
                    function onPlaySpeedChanged() { if (player.recording) player.stopRecording(); }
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
                // Delete the recording under the playhead (an admin, playing
                // from the device). Single pane, like Export.
                Rectangle {
                    id: deleteBtn
                    visible: page.paneCount === 1 && page.canDeleteRecord
                    width: delTxt.implicitWidth + 18; height: 30; radius: Theme.radius
                    color: delHover.hovered && !page.deleteBusy ? Theme.surfaceAlt : Theme.surface
                    border.color: Theme.border
                    opacity: page.deleteBusy ? 0.6 : 1
                    Text { id: delTxt; anchors.centerIn: parent
                           text: page.deleteBusy ? qsTr("Deleting\u2026") : qsTr("Delete")
                           color: Theme.text; font.pixelSize: 12 }
                    HoverHandler { id: delHover }
                    TapHandler { onTapped: if (!page.deleteBusy) page.confirmDeleteRecording() }
                }
                // Storage medium. Single pane: it picks THE camera's card.
                Rectangle {
                    id: storageBtn
                    visible: page.paneCount === 1 && !!page.deleteInfo.capReplayIpc
                    width: stoRow.implicitWidth + 18; height: 30; radius: Theme.radius
                    color: stoHover.hovered ? Theme.surfaceAlt : Theme.surface
                    border.color: page.sdCard ? Theme.accent : Theme.border
                    Row {
                        id: stoRow
                        anchors.centerIn: parent
                        spacing: 5
                        Text { text: page.sdCard ? qsTr("microSD Card") : qsTr("Home Hub")
                               color: Theme.text; font.pixelSize: 12
                               anchors.verticalCenter: parent.verticalCenter }
                        Text { text: "\u25be"; color: Theme.textMuted; font.pixelSize: 10
                               anchors.verticalCenter: parent.verticalCenter }
                    }
                    HoverHandler { id: stoHover }
                    TapHandler { onTapped: storageMenu.popup() }
                    ThemedMenu {
                        id: storageMenu
                        ThemedMenuItem { text: qsTr("Which storage to look at."); enabled: false }
                        ThemedMenuSeparator {}
                        ThemedMenuItem { text: qsTr("Home Hub"); checkable: true; checked: !page.sdCard
                                         onTriggered: page.pickStorage(false) }
                        ThemedMenuItem { text: qsTr("microSD Card"); checkable: true; checked: page.sdCard
                                         onTriggered: page.pickStorage(true) }
                    }
                }
                // Fish mode: "Modes" opens the picker; the drag mode toggle
                // hands the mouse to the fish views.
                Rectangle {
                    visible: page.fishMode
                    // Enabled only while playing, else 0.4.
                    opacity: player.state === StreamPlayer.Streaming ? 1 : 0.4
                    width: fishTxt.implicitWidth + 18; height: 30; radius: Theme.radius
                    color: fishHover.hovered ? Theme.surfaceAlt : Theme.surface
                    border.color: Theme.border
                    Text { id: fishTxt; anchors.centerIn: parent; text: qsTr("Modes")
                           color: Theme.text; font.pixelSize: 12 }
                    HoverHandler { id: fishHover }
                    TapHandler { enabled: player.state === StreamPlayer.Streaming; onTapped: {
                        fishDialog.installType = page.fishTypes.install;
                        fishDialog.expandType = page.fishTypes.expand;
                        fishDialog.open();
                    } }
                }
                Rectangle {
                    visible: page.fishMode
                    opacity: player.state === StreamPlayer.Streaming ? 1 : 0.4
                    width: dragTxt.implicitWidth + 18; height: 30; radius: Theme.radius
                    color: dragHover.hovered ? Theme.surfaceAlt : Theme.surface
                    border.color: page.fishDrag ? Theme.accent : Theme.border
                    Text { id: dragTxt; anchors.centerIn: parent
                           text: page.fishDrag ? qsTr("Drag: On") : qsTr("Drag: Off")
                           color: Theme.text; font.pixelSize: 12 }
                    HoverHandler { id: dragHover }
                    ToolTip.visible: dragHover.hovered
                    ToolTip.text: qsTr("Drag to turn the view, wheel to zoom, double-click to reset")
                    TapHandler { enabled: player.state === StreamPlayer.Streaming
                                 onTapped: page.fishDrag = !page.fishDrag }
                }
                // Auto Framing.
                Rectangle {
                    visible: page.trackLenses !== 0
                    width: trkTxt.implicitWidth + 18; height: 30; radius: Theme.radius
                    color: trkHover.hovered ? Theme.surfaceAlt : Theme.surface
                    border.color: page.trackOn ? Theme.accent : Theme.border
                    Text { id: trkTxt; anchors.centerIn: parent
                           text: page.trackOn ? qsTr("Auto Framing: On") : qsTr("Auto Framing: Off")
                           color: Theme.text; font.pixelSize: 12 }
                    HoverHandler { id: trkHover }
                    TapHandler { onTapped: page.showTrackSelector() }
                }
                Item { Layout.fillWidth: true }
                // Event Type filter: which detections the timeline marks,
                // with the day's count of each.
                Rectangle {
                    id: eventTypeBtn
                    implicitWidth: eventTypeRow.implicitWidth + 20
                    height: 30
                    radius: Theme.radius
                    color: eventTypePopup.opened || eventTypeHover.hovered ? Theme.surfaceAlt : "transparent"
                    border.color: page.filterAll ? Theme.border : Theme.accent
                    Row {
                        id: eventTypeRow
                        anchors.centerIn: parent
                        spacing: 6
                        Text {
                            text: page.filterAll ? qsTr("Event Type ▴") : qsTr("Event Type (filtered) ▴")
                            color: page.filterAll ? Theme.textMuted : Theme.text
                            font.pixelSize: 12
                        }
                    }
                    HoverHandler { id: eventTypeHover; cursorShape: Qt.PointingHandCursor }
                    TapHandler { onTapped: eventTypePopup.opened ? eventTypePopup.close() : eventTypePopup.open() }

                    Popup {
                        id: eventTypePopup
                        y: -height - 6
                        x: parent.width - width
                        padding: 12
                        background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.radius }
                        // With animal kinds Animal moves to the end, its
                        // kinds listed under it.
                        readonly property var rows: {
                            var out = [], animal = null;
                            for (var i = 0; i < page.markerKinds.length; i++) {
                                var k = page.markerKinds[i];
                                if (!page.kindRowShown(k.key))
                                    continue;
                                if (k.key === "animal" && page.animalSupport !== 0) { animal = k; continue; }
                                out.push({ key: k.key, label: k.label, bit: 0 });
                            }
                            if (animal) {
                                out.push({ key: "animal", label: animal.label, bit: 0 });
                                for (var j = 0; j < page.animalKinds.length; j++)
                                    if (page.animalRowShown(page.animalKinds[j].bit))
                                        out.push({ key: "animal", label: page.animalKinds[j].label,
                                                   bit: page.animalKinds[j].bit });
                            }
                            return out;
                        }
                        contentItem: ColumnLayout {
                            spacing: 2
                            RowLayout {
                                Layout.fillWidth: true
                                Layout.bottomMargin: 4
                                Text { text: qsTr("Event Type"); color: Theme.text; font.pixelSize: 13; font.bold: true }
                                Item { Layout.fillWidth: true; Layout.minimumWidth: 24 }
                                Text {
                                    text: qsTr("Select All")
                                    color: page.allKindsTicked ? Theme.textMuted : Theme.accent
                                    font.pixelSize: 12
                                    HoverHandler { cursorShape: page.allKindsTicked ? Qt.ArrowCursor : Qt.PointingHandCursor }
                                    TapHandler { enabled: !page.allKindsTicked; onTapped: page.selectAllKinds() }
                                }
                                Text {
                                    Layout.leftMargin: Theme.spacing
                                    text: qsTr("Remove All")
                                    color: page.anyKindTicked ? Theme.accent : Theme.textMuted
                                    font.pixelSize: 12
                                    HoverHandler { cursorShape: page.anyKindTicked ? Qt.PointingHandCursor : Qt.ArrowCursor }
                                    TapHandler { enabled: page.anyKindTicked; onTapped: page.removeAllKinds() }
                                }
                            }
                            Text {
                                visible: eventTypePopup.rows.length === 0
                                text: qsTr("No detections this day.")
                                color: Theme.textMuted; font.pixelSize: 12
                            }
                            Repeater {
                                model: eventTypePopup.rows
                                delegate: Rectangle {
                                    id: kindRow
                                    required property var modelData
                                    readonly property bool sub: modelData.bit !== 0
                                    readonly property bool ticked: sub ? page.animalTicked(modelData.bit)
                                                                       : page.kindTicked(modelData.key)
                                    // Some kinds ticked.
                                    readonly property bool half: !sub && modelData.key === "animal"
                                                                 && page.animalSupport !== 0 && !ticked
                                                                 && (page.hiddenAnimalBits & page.animalSupport) !== page.animalSupport
                                    readonly property int count: sub ? (page.kindCounts["animal" + modelData.bit] || 0)
                                                                     : (page.kindCounts[modelData.key] || 0)
                                    Layout.fillWidth: true
                                    implicitWidth: kindLine.implicitWidth + 16
                                    height: 28
                                    radius: 4
                                    color: rowHover.hovered ? Theme.surfaceAlt : "transparent"
                                    RowLayout {
                                        id: kindLine
                                        anchors.fill: parent
                                        anchors.leftMargin: kindRow.sub ? 30 : 8
                                        anchors.rightMargin: 8
                                        spacing: 8
                                        Rectangle {
                                            width: 14; height: 14; radius: 3
                                            color: kindRow.ticked ? Theme.accent : "transparent"
                                            border.color: kindRow.ticked || kindRow.half ? Theme.accent : Theme.border
                                            Text {
                                                anchors.centerIn: parent
                                                text: kindRow.ticked ? "✓" : (kindRow.half ? "–" : "")
                                                color: kindRow.ticked ? Theme.window : Theme.accent
                                                font.pixelSize: 11; font.bold: true
                                            }
                                        }
                                        Rectangle {
                                            visible: !kindRow.sub
                                            width: 8; height: 8; radius: 4
                                            color: timeline.kindColors[kindRow.modelData.key] || Theme.textMuted
                                        }
                                        Text {
                                            text: kindRow.modelData.label
                                            color: kindRow.ticked ? Theme.text : Theme.textMuted
                                            font.pixelSize: 12
                                            Layout.fillWidth: true
                                        }
                                        Text {
                                            text: kindRow.count
                                            color: Theme.textMuted
                                            font.pixelSize: 11
                                        }
                                    }
                                    HoverHandler { id: rowHover; cursorShape: Qt.PointingHandCursor }
                                    TapHandler {
                                        onTapped: kindRow.sub ? page.toggleAnimal(kindRow.modelData.bit)
                                                              : page.toggleKind(kindRow.modelData.key)
                                    }
                                }
                            }
                        }
                    }
                }
                // Quality toggle: SD = light sub-stream (FLV) scrubbing; HD =
                // full-res main stream over native Baichuan. Grid mode is
                // forced to the sub stream: the device budget allows only 2
                // concurrent main streams, and a 4-pane grid would blow past
                // it.
                Rectangle {
                    visible: page.paneCount === 1
                    id: hdBtn
                    readonly property bool locked: page.hdLocked
                    opacity: locked ? 0.5 : 1
                    width: 52; height: 30; radius: Theme.radius
                    color: page.playingHd ? Theme.accent : (hdHover.hovered ? Theme.surfaceAlt : Theme.surface)
                    border.color: page.playingHd ? Theme.accent : Theme.border
                    Text {
                        anchors.centerIn: parent
                        text: page.playingHd ? qsTr("HD") : qsTr("SD")
                        color: page.playingHd ? Theme.window : Theme.text
                        font.pixelSize: 12; font.bold: true
                    }
                    HoverHandler { id: hdHover }
                    ToolTip {
                        visible: hdHover.hovered
                        delay: 500
                        x: (parent.width - width) / 2
                        y: -height - 8
                        contentItem: Text {
                            text: hdBtn.locked ? (page.multiGroup ? qsTr("This camera plays back in SD only")
                                                                  : qsTr("This camera plays camera 2 back in SD only"))
                                  : page.hdMode ? qsTr("Switch to SD (light scrubbing)")
                                              : qsTr("Switch to HD (full resolution)")
                            color: Theme.text; font.pixelSize: 11
                        }
                        background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                    }
                    TapHandler {
                        enabled: !hdBtn.locked
                        onTapped: {
                            page._hdForRecent = false;
                            page.hdMode = !page.hdMode;
                            // Re-play the current moment in the newly selected quality.
                            if ((page.lens === 1 && page.dualLens) || page.binocular)
                                page.switchTimelineLens(); // mobileStream <-> externStream files
                            else if (player.state === StreamPlayer.Streaming
                                || player.state === StreamPlayer.Connecting)
                                page.playAt(page.playheadSecs);
                        }
                    }
                }
                // Lens switch for dual-lens cameras: one lens plays at a time and
                // switching keeps the watched moment.
                Rectangle {
                    id: bothBtn
                    visible: page.binocularAvail
                    width: Math.max(76, bothLabel.implicitWidth + 20); height: 30; radius: Theme.radius
                    color: page.bothLenses ? Theme.accent : (bothHover.hovered ? Theme.surfaceAlt : Theme.surface)
                    border.color: page.bothLenses ? Theme.accent : Theme.border
                    Text {
                        id: bothLabel
                        anchors.centerIn: parent
                        text: qsTr("Both lenses")
                        color: page.bothLenses ? Theme.window : Theme.text
                        font.pixelSize: 12; font.bold: true
                    }
                    HoverHandler { id: bothHover }
                    ToolTip {
                        visible: bothHover.hovered
                        delay: 500
                        x: (parent.width - width) / 2
                        y: -height - 8
                        contentItem: Text {
                            text: page.bothLenses ? qsTr("Show one lens at a time") : qsTr("Show both lenses side by side")
                            color: Theme.text; font.pixelSize: 11
                        }
                        background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                    }
                    TapHandler {
                        onTapped: {
                            page.bothLenses = !page.bothLenses;
                            page.lens = 0;
                            page.switchTimelineLens();
                        }
                    }
                }
                Rectangle {
                    visible: page.dualLens && !page.binocular
                    // Shrinks (label elided) rather than run under the
                    // calendar when the row is full; the tooltip names both.
                    Layout.fillWidth: true
                    Layout.minimumWidth: 76
                    Layout.maximumWidth: lensSwitchLabel.implicitWidth + 20
                    Layout.preferredWidth: lensSwitchLabel.implicitWidth + 20
                    height: 30; radius: Theme.radius
                    color: page.lens === 1 ? Theme.accent : (lensHover.hovered ? Theme.surfaceAlt : Theme.surface)
                    border.color: page.lens === 1 ? Theme.accent : Theme.border
                    Text {
                        id: lensSwitchLabel
                        anchors.centerIn: parent
                        width: Math.min(implicitWidth, parent.width - 16)
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignHCenter
                        // What a click does: the other lens.
                        text: qsTr("Switch to %1").arg(Devices.lensName(page.deviceRow, page.lens === 1 ? 0 : 1))
                        color: page.lens === 1 ? Theme.window : Theme.text
                        font.pixelSize: 12; font.bold: true
                    }
                    HoverHandler { id: lensHover }
                    ToolTip {
                        visible: lensHover.hovered
                        delay: 500
                        x: (parent.width - width) / 2
                        y: -height - 8
                        contentItem: Text {
                            text: qsTr("Showing %1").arg(Devices.lensName(page.deviceRow, page.lens === 1 ? 1 : 0))
                                  + "\n" + lensSwitchLabel.text
                            color: Theme.text; font.pixelSize: 11
                        }
                        background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                    }
                    TapHandler {
                        onTapped: {
                            page.lens = page.lens === 1 ? 0 : 1;
                            page.switchTimelineLens();
                        }
                    }
                }
            }
        }

        // ---- Right: calendar ----
        // List mode widens it with the window (a share of the page, within
        // Theme's range), so the cover grid gets more columns on wide screens.
        Rectangle {
            Layout.preferredWidth: page.listMode && page.listModeAvailable
                ? Math.max(Theme.playbackSideWidth, Math.min(Theme.playbackListMaxWidth,
                                                             Math.round(page.width * Theme.playbackListShare)))
                : Theme.playbackSideWidth
            Layout.fillHeight: true
            color: Theme.surface
            border.color: Theme.border
            radius: Theme.radius

            MonthCalendar {
                id: monthCal
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: Theme.spacing
                year: page.calYear
                month: page.calMonth
                selDay: page.calYear === page.selYear && page.calMonth === page.selMonth
                        ? page.selDay : -1
                markedDays: page.recordingDays
                onMonthStepped: (y, m) => page.showMonth(y, m, true)
                onDateSelected: (y, m, d) => page.changeDay(y, m, d)
            }

            Rectangle {
                id: listBtn
                visible: page.listModeAvailable
                anchors.top: monthCal.bottom
                anchors.topMargin: Theme.spacing
                anchors.horizontalCenter: parent.horizontalCenter
                width: listTxt.implicitWidth + 24; height: 26; radius: Theme.radius
                color: page.listMode ? Theme.accent : (listHover.hovered ? Theme.surfaceAlt : Theme.surface)
                border.color: Theme.border
                Text { id: listTxt; anchors.centerIn: parent
                       text: page.listMode ? qsTr("Timeline") : qsTr("List")
                       color: page.listMode ? "white" : Theme.text; font.pixelSize: 12 }
                HoverHandler { id: listHover; cursorShape: Qt.PointingHandCursor }
                TapHandler { onTapped: page.listMode = !page.listMode }
            }
            PlaybackFileGrid {
                visible: page.listMode && page.listModeAvailable
                anchors.top: listBtn.bottom
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: Theme.spacing
                row: page.deviceRow
                files: visible ? page.timelineFiles.files : []
                kindColors: timeline.kindColors
                kindOrder: timeline.kindOrder
                selectedKinds: page.filterAll ? null : page.selectedKinds
                currentIndex2: page.listCurrentIndex
                // Play the file from its start.
                onFileClicked: (i) => page.playAt(page.timelineFiles.files[i].start / 1000)
            }
        }
    }

    PlaybackThumbnailCard {
        id: thumbCard
        z: 50
        row: page.deviceRow
        active: timeline.scrubbing && page.deviceRow >= 0 && page.paneCount === 1
        pageCoverSupported: !!page.deleteInfo.capPlaybackCover
        kindColors: timeline.kindColors
        readonly property var hit: active ? page.thumbFileAt(page._pointerMs) : null
        file: hit ? hit.src : null
        kinds: hit ? hit.kinds : []
        // Above the timeline, 6 px clear; here over the playhead, since ours
        // moves instead of the day.
        readonly property point anchorPt: {
            void page.playheadSecs; void active; void timeline.viewStart; void timeline.zoom;
            return timeline.mapToItem(page, timeline.xForSec(page.playheadSecs), 0);
        }
        x: Math.max(0, Math.min(page.width - width, anchorPt.x - width / 2))
        y: Math.max(0, anchorPt.y - height - 6)
    }
}
