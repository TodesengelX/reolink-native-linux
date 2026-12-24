import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "../components/TimeText.js" as TimeText

// Time Lapse: the running or last task, and making a new one in two steps
// (pick a scene, then its settings, with pages for duration and interval).
// It works on the "timeLapse" feature (cmds 319/320 on channel 0) and
// Devices.timeLapse(row, "tasks") (321).
AppDialog {
    id: dlg
    width: 560
    height: Math.min(760, (parent ? parent.height : 800) - 40)
    padding: 0
    closePolicy: Popup.CloseOnEscape

    property int deviceRow: -1
    property var tl: null          // the timeLapse feature value (with .range)
    property bool tlFailed: false
    property var storage: null     // the storage feature value (with .range)
    property var tasks: null // {task:[{id,property,type,state}]}
    property var enc: ({})         // cmd 56 Compression (flat), for the file estimates
    property var isp: ({})         // cmd 26 Isp (flat), for the day/night tip
    property var sysTime: null     // the systemTime feature, for the clock tip
    property bool busy: false
    property string toastText: ""
    // Which page: main | scene | setting | duration | interval
    property string pageName: "main"
    // The task being created.
    property var cfg: null
    property int nowTick: 0

    readonly property var info: deviceRow >= 0 ? Devices.cameraInfo(deviceRow) : ({})
    readonly property var rng: tl && tl.range ? tl.range : ({})
    // An NVR / hub channel that isn't open can't be changed; otherwise an
    // administrator.
    readonly property bool offline: info.online !== true
    readonly property bool modifyAllowed: info.isAdmin === true && !(rng.nvrOrHub === true && offline)
    readonly property bool isBattery: rng.battery === true
    readonly property bool useByHub: rng.homeHub === true

    function openFor(row) {
        deviceRow = row;
        pageName = "main";
        cfg = null;
        open();
        reload();
    }

    // The cfg, the disks, the encoder, the image settings (admin), the device
    // clock; then the tasks when the first disk is formatted.
    function reload() {
        tl = null; tlFailed = false; storage = null; tasks = null; sysTime = null;
        Devices.fetchFeature(deviceRow, "timeLapse");
        Devices.fetchFeature(deviceRow, "storage");
        Devices.fetchBcConfig(deviceRow, 56);
        if (info.isAdmin === true)
            Devices.fetchBcConfig(deviceRow, 26);
        Devices.fetchFeature(deviceRow, "systemTime");
    }

    function toast(t) { toastText = t; toastTimer.restart(); }
    Timer { id: toastTimer; interval: 3000; onTriggered: dlg.toastText = "" }
    Timer { interval: 30000; running: dlg.visible; repeat: true; onTriggered: dlg.nowTick++ }

    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== dlg.deviceRow) return;
            if (name === "timeLapse") {
                // A write's read-back has no range: keep the first read's.
                var v = value ? Object.assign({}, value) : null;
                if (v && v.range === undefined && dlg.tl && dlg.tl.range) v.range = dlg.tl.range;
                dlg.tl = supported && v && v.hasTask !== undefined ? v : null;
                dlg.tlFailed = !dlg.tl;
            } else if (name === "storage") {
                dlg.storage = supported && value ? value : ({ hardDisk: [], range: {} });
                var d = dlg.storage.hardDisk || [];
                if (d.length !== 0 && d[0].format)
                    Devices.timeLapse(dlg.deviceRow, "tasks");
            } else if (name === "systemTime") {
                dlg.sysTime = supported ? value : null;
            }
        }
        function onBcConfigLoaded(row, cmdId, values) {
            if (row !== dlg.deviceRow) return;
            if (cmdId === 56) dlg.enc = values;
            else if (cmdId === 26) dlg.isp = values;
        }
        function onTimeLapseDone(row, action, result) {
            if (row !== dlg.deviceRow) return;
            if (action === "tasks")
                dlg.tasks = result.ok ? result : ({ task: [] });
            else if (result.tag === "tlsize" && dlg.curTask && result.taskId === String(dlg.curTask.id))
                dlg.genFile = dlg.genFileOf(result);
        }
        function onSettingApplied(row, label, ok, error) {
            if (row !== dlg.deviceRow || label !== "feature:timeLapse" || !dlg.busy) return;
            dlg.busy = false;
            if (!ok) {
                dlg.toast(qsTr("Operation failed. Please try again."));
                return;
            }
            if (dlg.pendingAfterWrite === "create") {
                dlg.pageName = "main";
                dlg.reload();
            } else {
                Devices.timeLapse(dlg.deviceRow, "tasks");
            }
            dlg.pendingAfterWrite = "";
        }
    }
    property string pendingAfterWrite: ""

    // ---- constants --------------------------------------------------------
    // Starting points for the usual subjects, meant to give a clip of half a
    // minute to a minute and a half: a picture every `every` seconds for
    // `length`, only between the hours `day` if given. The names are stored
    // with the task.
    readonly property var scenes: [
        { name: "Event-Traffic", every: 3, length: { value: 1, unit: "hour" } },
        { name: "Moving-Clouds", every: 8, length: { value: 2, unit: "hour" } },
        { name: "Sunrise", every: 10, length: { value: 2, unit: "hour" } },
        { name: "Sunset", every: 10, length: { value: 2, unit: "hour" } },
        { name: "Blooming", every: 600, length: { value: 7, unit: "day" } },
        { name: "Construction", every: 3600, length: { value: 90, unit: "day" }, day: [6, 18] },
        { name: "Animal", every: 60, length: { value: 1, unit: "day" }, sharp: true },
        { name: "Crops", every: 10800, length: { value: 120, unit: "day" }, day: [6, 18], sharp: true },
        { name: "Customize", every: 2, length: { value: 1, unit: "hour" } }
    ]
    function sceneTitle(n) {
        return ({ "Event-Traffic": qsTr("Event/People/Traffic"), "Moving-Clouds": qsTr("Moving Clouds"),
                  "Sunrise": qsTr("Sunrise"), "Sunset": qsTr("Sunset"), "Construction": qsTr("Construction"),
                  "Blooming": qsTr("Blooming"), "Customize": qsTr("Customize"), "Animal": qsTr("Animal"),
                  "Crops": qsTr("Crops") })[n] || "";
    }
    // In this order.
    function streamTitle(s) {
        return ({ "mainStream": qsTr("Clear"), "externStream": qsTr("Balanced"), "subStream": qsTr("Fluent") })[s] || "";
    }
    function unitTitle(u) {
        return ({ "day": qsTr("Day(s)"), "hour": qsTr("Hour(s)"), "minute": qsTr("Minute(s)"), "seconds": qsTr("Second(s)") })[u] || "";
    }
    readonly property var unitSeconds: ({ "day": 86400, "hour": 3600, "minute": 60, "seconds": 1 })
    readonly property var durationMax: ({ "day": 830, "hour": 23, "minute": 59 })
    readonly property var intervalList: [2, 3, 4, 5, 6, 8, 10, 20, 30, 40, 50, 60, 120, 180, 240, 300, 600, 1200, 1800,
                                         2400, 3000, 3600, 7200, 10800, 14400, 18000, 21600]
    readonly property int maxFileNum: tl ? tl.maxFileNum : 0
    // The default sun windows: a desktop doesn't know where the camera is.
    readonly property var sunRise: ({ start: 5, end: 7 })
    readonly property var sunSet: ({ start: 18, end: 20 })

    function humanize(s) { return TimeText.words(s); }
    function sizeText(bytes) { return Qt.locale().formattedDataSize(bytes, 2, Locale.DataSizeTraditionalFormat); }
    function pad(n) { return (n < 10 ? "0" : "") + n; }
    function hm(h, m) { return pad(h) + ":" + pad(m); }
    function fmtDateTime(d) { return Qt.formatDateTime(d, Qt.locale().dateTimeFormat(Locale.ShortFormat)); }
    function dateOfCfg(t) { return t ? new Date(t.year, t.month - 1, t.day, t.hour, t.minute, t.second) : new Date(0); }
    function addUnit(d, v, unit) {
        var r = new Date(d.getTime());
        if (unit === "day") r.setDate(r.getDate() + v);
        else if (unit === "hour") r.setHours(r.getHours() + v);
        else if (unit === "minute") r.setMinutes(r.getMinutes() + v);
        else r.setSeconds(r.getSeconds() + v);
        return r;
    }
    function todayAt(h, m, s) { var d = new Date(); d.setHours(h, m, s, 0); return d; }
    // The largest units first, zeros dropped.
    function decompose(sec) {
        var out = [], parts = [["day", 86400], ["hour", 3600], ["minute", 60]];
        for (var i = 0; i < parts.length; i++) {
            var n = Math.floor(sec / parts[i][1]);
            sec %= parts[i][1];
            if (n > 0) out.push({ value: n, unit: parts[i][0] });
        }
        if (sec > 0) out.push({ value: sec, unit: "seconds" });
        return out;
    }
    // The cfg's start→end span in its largest unit.
    function reserveTime(c) {
        var n = decompose(Math.round((dateOfCfg(c.endTime) - dateOfCfg(c.startTime)) / 1000));
        return n.length > 0 ? n[0] : { value: 0, unit: "seconds" };
    }

    // ---- the task page's state --------------------------------------------
    readonly property var disks: storage && storage.hardDisk ? storage.hardDisk : []
    readonly property bool hddSupport: storage && storage.range && (storage.range.storageType || []).indexOf("hardDisk") >= 0
    // X: no disk, or not formatted.
    readonly property string storageNote: {
        if (!storage) return "";
        var medium = hddSupport ? qsTr("HDD") : qsTr("microSD Card");
        if (disks.length === 0)
            return qsTr("There's no %1. Turn %2 off and put a %3 in, then come back here.")
                .arg(medium).arg(useByHub ? qsTr("Home Hub") : qsTr("Camera")).arg(medium);
        return disks[0].format ? "" : qsTr("The %1 has to be formatted first.").arg(medium);
    }
    readonly property bool loaded: (tl !== null || tlFailed) && storage !== null
                                   && (tasks !== null || storageNote !== "")
    readonly property var taskList: tasks && tasks.task ? tasks.task : []
    // Z: hasNotStarted | hasStarted | taskEnded | noCompletedOrFirstEntry.
    readonly property string taskState: {
        nowTick;
        if (storageNote !== "" || !tl) return storageNote !== "" ? "" : "noCompletedOrFirstEntry";
        if (tl.hasTask && tl.id !== "" && taskList.length !== 0) {
            var o = dateOfCfg(tl.startTime), r = dateOfCfg(tl.endTime), u = new Date();
            if (u < o && tl.enable && !offline) return "hasNotStarted";
            if (u > r || !tl.enable) return "taskEnded";
            return offline ? "noCompletedOrFirstEntry" : "hasStarted";
        }
        return "noCompletedOrFirstEntry";
    }
    readonly property var cfgTask: tl && tl.hasTask ? { id: tl.id, type: tl.taskType, property: tl.properties } : null
    // ee: the task shown.
    readonly property var curTask: {
        if (taskState === "" || taskState === "noCompletedOrFirstEntry") return null;
        if (taskState === "taskEnded") {
            var same = taskList.filter(function(t) { return t.id === tl.id; });
            return same.length === 0 ? taskList[0] : cfgTask;
        }
        return cfgTask;
    }
    readonly property string curScene: curTask ? String(curTask.property).split("_")[2] || "" : ""
    readonly property string curStart: curTask ? fmtDateTime(new Date(1000 * Number(String(curTask.property).split("_")[1]))) : ""
    readonly property bool curIsCfgTask: curTask !== null && tl !== null && curTask.id === tl.id

    // What the shown task has made so far. Photos: one search over the cfg's
    // whole window, the count at 122880 bytes a 1080p frame of the cfg's
    // stream; video: the files' sizes and durations.
    property var genFile: null        // {size, duration}
    onCurTaskChanged: refreshGenFile()
    function refreshGenFile() {
        genFile = null;
        if (!curTask || !tl || deviceRow < 0) return;
        function iso(t) { return Qt.formatDateTime(dateOfCfg(t), "yyyy-MM-ddTHH:mm:ss"); }
        if (curTask.type === "mp4")
            Devices.timeLapse(deviceRow, "videoFiles", { taskId: String(curTask.id), tag: "tlsize" });
        else
            Devices.timeLapse(deviceRow, "photoCount", { taskId: String(curTask.id), tag: "tlsize",
                                                         start: iso(tl.startTime), end: iso(tl.endTime) });
    }
    function genFileOf(r) {
        if (!r.ok) return null;
        if (curTask.type === "mp4") {
            var size = 0, dur = 0;
            (r.files || []).forEach(function (f) { size += f.original.fileSize || 0; dur += f.original.duration || 0; });
            return { size: size, duration: dur };
        }
        var key = tl.streamType === "externStream" ? "thirdStream" : tl.streamType;
        var w = Number(enc[key + "/width"] || 0), h = Number(enc[key + "/height"] || 0);
        return { size: (r.totalNum || 0) * (h * w / 2073600) * 122880, duration: 0 };
    }
    function fmtSeconds(s) { return TimeText.clock(s); }
    // The View button: an ended task, or a started one with a file.
    readonly property bool canView: curTask !== null && storageNote === ""
                                    && (taskState === "taskEnded"
                                        || (taskState === "hasStarted" && genFile !== null && genFile.size !== 0))

    // The Finish confirm, or the create flow.
    function finishOrCreate() {
        if (curTask) endDialog.open();
        else startCreate();
    }
    function endTask() {
        busy = true;
        pendingAfterWrite = "end";
        Devices.writeFeature(deviceRow, "timeLapse", { "hasTask": tl.hasTask, "enable": false });
    }

    // ---- the create flow --------------------------------------------------
    function startCreate() { pageName = "scene"; }
    function streamOptions(fileType) {
        var ok = (fileType === "jpeg" ? rng.jpegStreams : rng.mp4Streams) || [];
        return ["mainStream", "externStream", "subStream"].filter(function(s) { return ok.indexOf(s) >= 0; });
    }
    function defaultInterval() { return isBattery ? (useByHub ? 20 : 10) : 2; }
    function supportedInterval(t) { return isBattery ? Math.max(t, defaultInterval()) : t; }
    function visibleScenes() {
        // The desktop list keeps Animal and Crops; battery devices have no
        // Event/People/Traffic.
        return scenes.filter(function(s) { return !(isBattery && s.name === "Event-Traffic"); });
    }
    function pickScene(name) {
        var r = new Date();
        if (name === "Sunrise" || name === "Sunset") {
            var w = name === "Sunrise" ? sunRise : sunSet;
            r = todayAt(w.start, 0, 0);
            if (r < new Date()) r = addUnit(r, 1, "day");
        }
        var S = scenes.filter(function(s) { return s.name === name; })[0];
        var hours = S.day || [0, 24];
        var streams = streamOptions("mp4"), wish = S.sharp ? "mainStream" : "externStream";
        cfg = {
            currentScene: name, name: name,
            captureInterval: supportedInterval(name === "Customize" ? defaultInterval() : S.every),
            periods: [{ startHour: hours[0], startMinute: 0, startSecond: 0,
                        endHour: hours[1] === 24 ? 23 : hours[1], endMinute: hours[1] === 24 ? 59 : 0,
                        endSecond: hours[1] === 24 ? 59 : 0 }],
            taskDuration: S.length, frameRate: 15, fileType: "mp4",
            streamType: streams.indexOf(wish) >= 0 || streams.length === 0 ? wish : streams[0],
            neverEnd: false, thumbnail: false,
            startDate: r, startTime: r
        };
        pageName = "setting";
    }
    function setCfg(changes) { cfg = Object.assign({}, cfg, changes); }
    function shootingStart(c) { return todayAt(c.periods[0].startHour, c.periods[0].startMinute, c.periods[0].startSecond); }
    function shootingEnd(c) { return todayAt(c.periods[0].endHour, c.periods[0].endMinute, c.periods[0].endSecond); }
    function taskStart(c) {
        var n = new Date(c.startDate.getFullYear(), c.startDate.getMonth(), c.startDate.getDate(),
                         c.startTime.getHours(), c.startTime.getMinutes(), c.startTime.getSeconds());
        return n < new Date() ? new Date() : n;
    }
    function taskEnd(c) { return c.neverEnd ? shootingEnd(c) : addUnit(taskStart(c), c.taskDuration.value, c.taskDuration.unit); }
    // The frames, the size from the stream's resolution (122880 bytes a 1080p
    // frame) and the video length.
    function fileSize(c) {
        var r = 0, u = shootingStart(c), T = shootingEnd(c);
        if (c.neverEnd) r = (T - taskStart(c)) / 1000;
        else if (c.taskDuration.unit === "day") {
            if (T < u) T = addUnit(T, 1, "day");
            r = (T - u) / 1000;
        } else r = c.taskDuration.value * unitSeconds[c.taskDuration.unit];
        var f = Math.ceil(r / c.captureInterval);
        var S = c.taskDuration.unit === "day" ? f * c.taskDuration.value : f;
        var thumb = rng.supportThumbnail === true && 2 * f < maxFileNum;
        var key = c.streamType === "externStream" ? "thirdStream" : c.streamType;
        var w = Number(enc[key + "/width"] || 0), h = Number(enc[key + "/height"] || 0);
        return { fileSize: (h * w) / 2073600 * 122880 * S, videoTime: Math.ceil(S / c.frameRate),
                 pictureNum: thumb ? 2 * f : f, perDayPictureNum: f };
    }
    function timeSet(c) {
        var s = taskStart(c), e = taskEnd(c), p = c.periods[0];
        var dur = [{ startHour: p.startHour, startMinute: p.startMinute, startSecond: p.startSecond,
                     endHour: p.endHour, endMinute: p.endMinute, endSecond: p.endSecond, valid: true }];
        if (!c.neverEnd && c.taskDuration.unit === "day" && shootingEnd(c) < shootingStart(c))
            dur = [{ startHour: p.startHour, startMinute: p.startMinute, startSecond: p.startSecond,
                     endHour: 23, endMinute: 59, endSecond: 59, valid: true },
                   { startHour: 0, startMinute: 0, startSecond: 0,
                     endHour: p.endHour, endMinute: p.endMinute, endSecond: p.endSecond, valid: true }];
        var T = Math.floor(s.getTime() / 1000);
        return {
            startTime: { year: c.startDate.getFullYear(), month: c.startDate.getMonth() + 1, day: c.startDate.getDate(),
                         hour: s.getHours(), minute: s.getMinutes(), second: s.getSeconds() },
            endTime: { year: e.getFullYear(), month: e.getMonth() + 1, day: e.getDate(),
                       hour: e.getHours(), minute: e.getMinutes(), second: e.getSeconds() },
            id: String(T), taskType: c.fileType, properties: "v1_" + T + "_" + c.currentScene,
            duration: dur
        };
    }
    function startTask() {
        var c = cfg;
        if (fileSize(c).pictureNum > maxFileNum) c = Object.assign({}, c, { thumbnail: false });
        var t = timeSet(c);
        busy = true;
        pendingAfterWrite = "create";
        Devices.writeFeature(deviceRow, "timeLapse", {
            "hasTask": true, "enable": true, "id": t.id, "taskType": t.taskType, "properties": t.properties,
            "streamType": c.streamType, "interval": c.captureInterval, "frameRate": c.frameRate,
            "thumbnail": c.thumbnail === true, "neverEnd": c.neverEnd,
            "startTime": t.startTime, "endTime": t.endTime, "duration": t.duration });
    }

    // ---- the tips ---------------------------------------------------------
    readonly property bool pictureTips: cfg !== null && fileSize(cfg).pictureNum > maxFileNum && cfg.fileType === "jpeg"
    readonly property bool batteryTip: {
        if (!cfg || !isBattery) return false;
        // 3 s awake a picture, 12 h at most.
        return fileSize(cfg).perDayPictureNum * cfg.taskDuration.value * 3 > 43200;
    }
    readonly property bool sunTip: {
        if (!cfg || String(isp["DayNight/mode"] || "").toLowerCase() !== "auto") return false;
        // Is any sunrise or sunset, today's or tomorrow's, within the shooting time?
        var daily = cfg.taskDuration.unit === "day";
        var from = daily ? shootingStart(cfg) : taskStart(cfg), to = daily ? shootingEnd(cfg) : taskEnd(cfg);
        if (to <= from)
            to = addUnit(to, 1, "day");
        return [0, 1].some(function(later) {
            return [sunRise, sunSet].some(function(w) {
                return from < addUnit(todayAt(w.end, 0, 0), later, "day") && to > addUnit(todayAt(w.start, 0, 0), later, "day");
            });
        });
    }
    // timeZone is minus the standard offset in seconds; isDst adds an hour.
    readonly property bool clockTip: {
        if (!sysTime || !sysTime.year) return false;
        var off = -sysTime.timeZone / 60 + (sysTime.isDst === 1 ? 60 : 0);
        var utc = Date.UTC(sysTime.year, sysTime.month - 1, sysTime.day, sysTime.hour, sysTime.minute, sysTime.second) - off * 60000;
        return Math.abs(Date.now() - utc) / 60000 > 30;
    }

    header: RowLayout {
        spacing: 8
        Text {
            visible: dlg.pageName !== "main"
            text: "‹"; color: Theme.textMuted; font.pixelSize: 22
            leftPadding: 16; topPadding: 10
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler {
                gesturePolicy: TapHandler.ReleaseWithinBounds
                onTapped: dlg.pageName = dlg.pageName === "setting" ? "scene"
                                       : dlg.pageName === "scene" ? "main" : "setting"
            }
        }
        Text {
            Layout.fillWidth: true
            text: dlg.pageName === "duration" ? qsTr("Duration")
                : dlg.pageName === "interval" ? qsTr("Interval")
                : dlg.modifyAllowed ? qsTr("Time Lapse") : qsTr("Time Lapse Gallery")
            color: Theme.text; font.pixelSize: 15; font.bold: true
            leftPadding: dlg.pageName === "main" ? 18 : 4; topPadding: 16; bottomPadding: 8
        }
        // The album (the gallery), when the disk is usable.
        Text {
            visible: dlg.pageName === "main" && dlg.loaded && dlg.storageNote === ""
            text: "🖼"; color: Theme.textMuted; font.pixelSize: 16
            topPadding: 12
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: gallery.openFor(dlg.deviceRow, dlg) }
            ToolTip.visible: albumHover.hovered
            ToolTip.text: qsTr("Time Lapse Gallery")
            HoverHandler { id: albumHover }
        }
        Text {
            text: "✕"; color: Theme.textMuted; font.pixelSize: 16
            rightPadding: 18; topPadding: 12
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: dlg.close() }
        }
    }

    TimeLapseGalleryDialog { id: gallery }

    contentItem: Item {
        id: body

        Text {
            visible: dlg.pageName === "main" && !dlg.loaded
            anchors.centerIn: parent
            text: qsTr("Loading…"); color: Theme.textMuted; font.pixelSize: 14
        }

        // ----: the task page -----------------------------------------------
        ScrollView {
            id: mainView
            visible: dlg.pageName === "main" && dlg.loaded
            anchors.fill: parent
            contentWidth: availableWidth
            ColumnLayout {
                width: mainView.availableWidth
                spacing: 12
                // The task card (X or a task).
                Rectangle {
                    visible: dlg.storageNote !== "" || dlg.curTask !== null
                    Layout.fillWidth: true; Layout.margins: 16
                    implicitHeight: card.implicitHeight + 28
                    color: "transparent"; border.color: Theme.border; radius: Theme.radius
                    ColumnLayout {
                        id: card
                        anchors.fill: parent; anchors.margins: 14
                        spacing: 8
                        RowLayout {
                            spacing: 8
                            // The status row (re).
                            Text {
                                text: dlg.taskState === "hasStarted" ? qsTr("Generating...")
                                    : dlg.taskState === "hasNotStarted" ? qsTr("Time-lapse capture starts at\n%1").arg(dlg.curStart)
                                    : ""
                                visible: text !== "" && dlg.curTask !== null
                                color: Theme.accent; font.pixelSize: 13
                            }
                        }
                        Text {
                            visible: dlg.storageNote !== ""
                            Layout.fillWidth: true; wrapMode: Text.WordWrap
                            text: dlg.storageNote; color: Theme.text; font.pixelSize: 13
                        }
                        Text {
                            visible: dlg.curTask !== null
                            text: dlg.sceneTitle(dlg.curScene)
                            color: dlg.taskState === "taskEnded" ? Theme.textMuted : Theme.text
                            font.pixelSize: 16; font.bold: true
                        }
                        InfoLine {
                            visible: dlg.curTask !== null
                            label: qsTr("Start time") + ":"
                            value: dlg.taskState !== "taskEnded" && dlg.tl && dlg.tl.neverEnd ? qsTr("Starts now") : dlg.curStart
                        }
                        InfoLine {
                            visible: dlg.curTask !== null && dlg.taskState !== "taskEnded" && !(dlg.tl && dlg.tl.neverEnd)
                            label: qsTr("End time") + ":"
                            value: dlg.tl ? dlg.fmtDateTime(dlg.dateOfCfg(dlg.tl.endTime)) : ""
                        }
                        InfoLine {
                            visible: dlg.curTask !== null && dlg.taskState !== "taskEnded" && dlg.tl !== null
                                     && (dlg.tl.neverEnd || dlg.reserveTime(dlg.tl).unit === "day")
                            label: qsTr("Duration") + ":"
                            value: dlg.tl && dlg.tl.duration.length > 0
                                   ? dlg.hm(dlg.tl.duration[0].startHour, dlg.tl.duration[0].startMinute) + " - "
                                     + dlg.hm(dlg.tl.duration[0].endHour, dlg.tl.duration[0].endMinute) : ""
                        }
                        Text {
                            visible: dlg.curTask !== null && dlg.taskState !== "taskEnded"
                            text: qsTr("Interval: %1").arg(dlg.humanize(dlg.tl ? dlg.tl.interval : 0))
                            color: Theme.textMuted; font.pixelSize: 13
                        }
                        Text {
                            visible: dlg.curTask !== null && dlg.taskState !== "taskEnded"
                            Layout.fillWidth: true; wrapMode: Text.WordWrap
                            color: Theme.textMuted; font.pixelSize: 13
                            text: qsTr("Generated file:")
                                  + (dlg.genFile && dlg.curTask.type === "mp4" ? dlg.humanize(dlg.genFile.duration) + "/" : "")
                                  + (dlg.genFile ? dlg.sizeText(dlg.genFile.size) + "/" : "")
                                  + (dlg.curIsCfgTask && dlg.tl.streamType ? dlg.streamTitle(dlg.tl.streamType) + "/" : "")
                                  + (dlg.curTask && dlg.curTask.type === "jpeg" ? qsTr("Photo") : qsTr("Video"))
                        }
                        // An ended video task: its length and size.
                        InfoLine {
                            visible: dlg.curTask !== null && dlg.taskState === "taskEnded" && dlg.curTask.type === "mp4"
                            label: qsTr("Video duration") + ":"
                            value: dlg.genFile ? dlg.fmtSeconds(dlg.genFile.duration) : "--"
                        }
                        InfoLine {
                            visible: dlg.curTask !== null && dlg.taskState === "taskEnded" && dlg.curTask.type === "mp4"
                            label: qsTr("Video size") + ":"
                            value: dlg.genFile ? dlg.sizeText(dlg.genFile.size) : "--"
                        }
                        ActionButton {
                            visible: dlg.canView
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("View")
                            onClicked: gallery.openTask(dlg.deviceRow, dlg, dlg.curTask)
                        }
                        ActionButton {
                            visible: dlg.storageNote === "" && dlg.taskState !== "taskEnded" && dlg.modifyAllowed && !dlg.offline
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("Finish")
                            enabled: !dlg.busy
                            onClicked: dlg.finishOrCreate()
                        }
                    }
                }
                // "Create New Time Lapse Capture"
                Rectangle {
                    visible: dlg.curTask !== null && dlg.taskState === "taskEnded" && dlg.modifyAllowed && !dlg.offline
                    Layout.fillWidth: true; Layout.leftMargin: 16; Layout.rightMargin: 16
                    implicitHeight: 48
                    color: newHover.hovered ? Theme.surfaceAlt : "transparent"
                    border.color: Theme.border; radius: Theme.radius
                    HoverHandler { id: newHover; cursorShape: Qt.PointingHandCursor }
                    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: dlg.startCreate() }
                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 14
                        Text { Layout.fillWidth: true; text: qsTr("Create New Time Lapse Capture"); color: Theme.text; font.pixelSize: 14 }
                        Text { text: "›"; color: Theme.textMuted; font.pixelSize: 20 }
                    }
                }
                // The introduction (no task yet).
                ColumnLayout {
                    visible: dlg.storageNote === "" && dlg.curTask === null
                    Layout.fillWidth: true; Layout.margins: 24
                    spacing: 12
                    Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("Time Lapse"); color: Theme.text; font.pixelSize: 18; font.bold: true }
                    Text {
                        Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                        text: qsTr("Turns hours or days into a short video or a set of photos: a sunrise, a flower opening, a house going up.")
                        color: Theme.textMuted; font.pixelSize: 13
                    }
                    ActionButton {
                        visible: dlg.modifyAllowed && !dlg.offline
                        Layout.alignment: Qt.AlignHCenter
                        primary: true
                        text: qsTr("Try Now")
                        onClicked: dlg.finishOrCreate()
                    }
                }
                Text {
                    visible: dlg.tlFailed
                    Layout.fillWidth: true; Layout.margins: 16; wrapMode: Text.WordWrap
                    text: qsTr("Operation failed. Please try again.")
                    color: Theme.danger; font.pixelSize: 13
                }
            }
        }

        // ----: Step 1, the scenes ------------------------------------------
        ScrollView {
            id: sceneView
            visible: dlg.pageName === "scene"
            anchors.fill: parent
            contentWidth: availableWidth
            ColumnLayout {
                width: sceneView.availableWidth
                spacing: 10
                Text {
                    Layout.fillWidth: true; Layout.margins: 16; Layout.bottomMargin: 0; wrapMode: Text.WordWrap
                    text: qsTr("Step 1: What Do You Want to Film?")
                    color: Theme.text; font.pixelSize: 14; font.bold: true
                }
                Repeater {
                    model: dlg.visible ? dlg.visibleScenes() : []
                    Rectangle {
                        required property var modelData
                        Layout.fillWidth: true; Layout.leftMargin: 16; Layout.rightMargin: 16
                        implicitHeight: 48
                        color: sh.hovered ? Theme.surfaceAlt : "transparent"
                        border.color: Theme.border; radius: Theme.radius
                        HoverHandler { id: sh; cursorShape: Qt.PointingHandCursor }
                        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: dlg.pickScene(modelData.name) }
                        RowLayout {
                            anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 14
                            Text { Layout.fillWidth: true; text: dlg.sceneTitle(modelData.name); color: Theme.text; font.pixelSize: 14 }
                            Text { text: "›"; color: Theme.textMuted; font.pixelSize: 20 }
                        }
                    }
                }
            }
        }

        // ----: Step 2, the settings ----------------------------------------
        ScrollView {
            id: setView
            visible: dlg.pageName === "setting" && dlg.cfg !== null
            anchors.fill: parent
            contentWidth: availableWidth
            ColumnLayout {
                width: setView.availableWidth
                spacing: 8
                readonly property var c: dlg.cfg
                readonly property var est: c ? dlg.fileSize(c) : null
                Text {
                    Layout.fillWidth: true; Layout.margins: 16; Layout.bottomMargin: 0; wrapMode: Text.WordWrap
                    text: qsTr("Step 2: Customize Settings")
                    color: Theme.text; font.pixelSize: 14; font.bold: true
                }
                GroupTitle { text: parent.c ? dlg.sceneTitle(parent.c.name) : "" }
                FieldRow {
                    label: qsTr("Start Date")
                    AppTextField {
                        Layout.preferredWidth: 150
                        placeholderText: "YYYY-MM-DD"
                        text: dlg.cfg ? Qt.formatDate(dlg.cfg.startDate, "yyyy-MM-dd") : ""
                        onEditingFinished: {
                            var m = /^(\d{4})-(\d{1,2})-(\d{1,2})$/.exec(text.trim());
                            var d = m ? new Date(+m[1], +m[2] - 1, +m[3], dlg.cfg.startDate.getHours(),
                                                 dlg.cfg.startDate.getMinutes(), dlg.cfg.startDate.getSeconds()) : null;
                            var today = new Date(); today.setHours(0, 0, 0, 0);
                            if (!d || isNaN(d.getTime()) || d < today) { text = Qt.formatDate(dlg.cfg.startDate, "yyyy-MM-dd"); return; }
                            dlg.setCfg({ startDate: d });
                        }
                    }
                }
                FieldRow {
                    label: qsTr("Start Time")
                    AppTextField {
                        Layout.preferredWidth: 150
                        placeholderText: "HH:mm"
                        text: dlg.cfg ? Qt.formatTime(dlg.cfg.startTime, "HH:mm") : ""
                        onEditingFinished: {
                            var m = /^(\d{1,2}):(\d{2})$/.exec(text.trim());
                            if (!m || +m[1] > 23 || +m[2] > 59) { text = Qt.formatTime(dlg.cfg.startTime, "HH:mm"); return; }
                            var n = new Date(); n.setHours(+m[1], +m[2], 0, 0);
                            // A past time on a start date that isn't
                            // ahead means now.
                            if (!(dlg.cfg.startDate > new Date()) && n < new Date()) n = new Date();
                            dlg.setCfg({ startTime: n });
                            text = Qt.formatTime(n, "HH:mm");
                        }
                    }
                }
                NavRow {
                    label: qsTr("Duration")
                    value: parent.c ? (parent.c.neverEnd ? qsTr("Starts now")
                                       : parent.c.taskDuration.value + dlg.unitTitle(parent.c.taskDuration.unit)) : ""
                    onClicked: dlg.pageName = "duration"
                }
                ColumnLayout {
                    Layout.fillWidth: true; Layout.leftMargin: 16; Layout.rightMargin: 16
                    visible: dlg.clockTip || dlg.pictureTips || dlg.batteryTip || dlg.sunTip
                    spacing: 6
                    Tip { visible: dlg.clockTip; text: qsTr("The camera's clock and this computer's clock show different times.") }
                    Tip { visible: dlg.pictureTips; text: qsTr("A day has room for %1 photos. Choose a shorter time or a longer interval, or make a video instead.").arg(dlg.maxFileNum) }
                    Tip { visible: dlg.batteryTip; text: qsTr("This uses a lot of battery, so charge it in time. With PIR off, it lasts longer.") }
                    Tip { visible: dlg.sunTip; text: qsTr("At dawn and dusk the picture can jump between color and black and white. To avoid that, choose one mode under Settings > Display > Day and night.") }
                }
                GroupTitle {
                    visible: parent.c && (parent.c.taskDuration.unit === "day" || parent.c.neverEnd)
                    text: qsTr("Daily Schedule")
                }
                PeriodRow { which: "start"; label: qsTr("Start time"); visible: parent.c && (parent.c.taskDuration.unit === "day" || parent.c.neverEnd) }
                PeriodRow { which: "end"; label: qsTr("End time"); visible: parent.c && (parent.c.taskDuration.unit === "day" || parent.c.neverEnd) }
                GroupTitle { text: "" }
                NavRow {
                    label: qsTr("Interval")
                    value: parent.c ? dlg.humanize(parent.c.captureInterval) : ""
                    onClicked: dlg.pageName = "interval"
                }
                FieldRow {
                    label: qsTr("Quality")
                    AppComboBox {
                        id: qualityBox
                        Layout.preferredWidth: 180
                        readonly property var opts: dlg.cfg ? dlg.streamOptions(dlg.cfg.fileType) : []
                        model: opts.map(function(s) { return dlg.streamTitle(s); })
                        currentIndex: dlg.cfg ? opts.indexOf(dlg.cfg.streamType) : -1
                        onActivated: (i) => dlg.setCfg({ streamType: opts[i] })
                    }
                }
                FieldRow {
                    label: qsTr("File Type")
                    AppComboBox {
                        Layout.preferredWidth: 180
                        readonly property var opts: dlg.rng.taskTypes || ["jpeg", "mp4"]
                        model: opts.map(function(t) { return t === "jpeg" ? qsTr("Photo") : qsTr("Video"); })
                        currentIndex: dlg.cfg ? opts.indexOf(dlg.cfg.fileType) : -1
                        onActivated: (i) => {
                            var t = opts[i];
                            dlg.setCfg({ fileType: t, thumbnail: t !== "mp4", streamType: dlg.streamOptions(t)[0] || dlg.cfg.streamType });
                        }
                    }
                }
                InfoLine {
                    visible: parent.c && !parent.c.neverEnd && parent.c.fileType !== "jpeg"
                    Layout.leftMargin: 16
                    label: qsTr("Estimated video length:")
                    value: parent.est ? dlg.humanize(parent.est.videoTime) : ""
                }
                RowLayout {
                    visible: parent.c && !parent.c.neverEnd
                    Layout.leftMargin: 16
                    spacing: 6
                    Text { text: qsTr("Estimated file size:"); color: Theme.textMuted; font.pixelSize: 13 }
                    Text { text: dlg.cfg ? dlg.sizeText(dlg.fileSize(dlg.cfg).fileSize) : ""; color: Theme.textMuted; font.pixelSize: 13 }
                    Text {
                        visible: dlg.cfg && dlg.fileSize(dlg.cfg).fileSize > 314572800
                        text: qsTr("File Too Large?"); color: Theme.accent; font.pixelSize: 13
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: largeDialog.open() }
                    }
                }
                ActionButton {
                    Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 16; Layout.bottomMargin: 16
                    primary: true
                    text: qsTr("Start")
                    enabled: !dlg.pictureTips && !dlg.busy
                    onClicked: dlg.startTask()
                }
            }
        }

        // ----: Duration ----------------------------------------------------
        ColumnLayout {
            id: durView
            visible: dlg.pageName === "duration"
            anchors.fill: parent; anchors.margins: 16
            spacing: 12
            property bool autoEnd: true
            property string unit: "hour"
            property int value: 1
            function load() {
                autoEnd = !dlg.cfg.neverEnd;
                unit = dlg.cfg.taskDuration.unit === "seconds" ? "minute" : dlg.cfg.taskDuration.unit;
                value = dlg.cfg.taskDuration.value;
            }
            onVisibleChanged: if (visible && dlg.cfg) load()
            Text { text: qsTr("Select preferred capture duration."); color: Theme.textMuted; font.pixelSize: 13 }
            RowLayout {
                Layout.fillWidth: true
                ColumnLayout {
                    Layout.fillWidth: true
                    Text { text: qsTr("Finish Capture Automatically"); color: Theme.text; font.pixelSize: 14 }
                    Text { text: qsTr("Select preferred capture duration."); color: Theme.textMuted; font.pixelSize: 12 }
                }
                Switch { checked: durView.autoEnd; onToggled: durView.autoEnd = checked }
            }
            RowLayout {
                visible: durView.autoEnd
                spacing: 8
                Text { text: qsTr("Duration"); color: Theme.text; font.pixelSize: 14; Layout.preferredWidth: 110 }
                AppSpinBox {
                    from: 1; to: dlg.durationMax[durView.unit] || 1
                    value: Math.min(durView.value, to)
                    editable: true
                    onValueModified: durView.value = value
                }
                AppComboBox {
                    readonly property var units: ["day", "hour", "minute"]
                    model: units.map(function(u) { return dlg.unitTitle(u); })
                    currentIndex: units.indexOf(durView.unit)
                    onActivated: (i) => {
                        durView.unit = units[i];
                        durView.value = Math.min(durView.value, dlg.durationMax[durView.unit]);
                    }
                }
            }
            Item { Layout.fillHeight: true }
            ActionButton {
                Layout.alignment: Qt.AlignRight
                primary: true
                text: qsTr("Save")
                onClicked: {
                    // The end of the daily period resets to 23:59:59.
                    var p = Object.assign({}, dlg.cfg.periods[0], { endHour: 23, endMinute: 59, endSecond: 59 });
                    dlg.setCfg({ taskDuration: { unit: durView.unit, value: durView.value }, periods: [p], neverEnd: !durView.autoEnd });
                    dlg.pageName = "setting";
                }
            }
        }

        // ----: Interval ----------------------------------------------------
        ColumnLayout {
            id: intView
            visible: dlg.pageName === "interval"
            anchors.fill: parent; anchors.margins: 16
            spacing: 10
            readonly property var list: dlg.isBattery
                ? dlg.intervalList.filter(function(e) { return e >= (dlg.useByHub ? 20 : 10); }) : dlg.intervalList
            property int picked: 2
            onVisibleChanged: if (visible && dlg.cfg) picked = list.indexOf(dlg.cfg.captureInterval) >= 0 ? dlg.cfg.captureInterval : list[0]
            Text { text: qsTr("How often should a picture be taken?"); color: Theme.textMuted; font.pixelSize: 13 }
            AppComboBox {
                Layout.preferredWidth: 220
                model: intView.list.map(function(e) { return dlg.humanize(e); })
                currentIndex: intView.list.indexOf(intView.picked)
                onActivated: (i) => intView.picked = intView.list[i]
            }
            Text { Layout.topMargin: 8; text: qsTr("Recommended Settings"); color: Theme.text; font.pixelSize: 14; font.bold: true }
            Repeater {
                model: dlg.visible ? dlg.visibleScenes().filter(function(s) { return s.name !== "Customize" && s.name !== "Sunset"; }) : []
                RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: modelData.name !== "Sunrise" ? dlg.sceneTitle(modelData.name)
                                                          : dlg.sceneTitle("Sunrise") + "/" + dlg.sceneTitle("Sunset")
                        color: Theme.textMuted; font.pixelSize: 13
                    }
                    Text { text: dlg.humanize(dlg.supportedInterval(modelData.every)); color: Theme.textMuted; font.pixelSize: 13 }
                }
            }
            Item { Layout.fillHeight: true }
            ActionButton {
                Layout.alignment: Qt.AlignRight
                primary: true
                text: qsTr("Save")
                onClicked: {
                    dlg.setCfg({ captureInterval: intView.picked });
                    dlg.pageName = "setting";
                    // F: the interval can't be longer than the duration.
                    if (dlg.cfg.captureInterval > dlg.cfg.taskDuration.value * dlg.unitSeconds[dlg.cfg.taskDuration.unit])
                        dlg.toast(qsTr("The interval is longer than the whole recording. Make one of them fit."));
                }
            }
        }

        Rectangle {
            visible: dlg.toastText !== ""
            anchors.bottom: parent.bottom; anchors.bottomMargin: 18
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width - 40, toastLabel.implicitWidth + 28)
            height: toastLabel.implicitHeight + 16
            radius: Theme.radius
            color: Theme.surfaceAlt
            border.color: Theme.border
            Text { id: toastLabel; anchors.centerIn: parent; width: parent.width - 28; horizontalAlignment: Text.AlignHCenter
                   text: dlg.toastText; color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap }
        }
    }

    AppDialog {
        id: endDialog
        width: 420
        title: qsTr("Finish Time Lapse Capture")
        Text {
            width: 380; wrapMode: Text.WordWrap
            text: qsTr("The camera stops here and keeps what it has made so far. Finish now?")
            color: Theme.textMuted; font.pixelSize: 13
        }
        footer: DialogButtonBox {
            buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
            ActionButton { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
            ActionButton { text: qsTr("Finish"); primary: true; DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole }
        }
        onAccepted: dlg.endTask()
    }

    AppDialog {
        id: largeDialog
        defaultButton: defaultBtn
        width: 420
        title: qsTr("File Too Large?")
        Text {
            width: 380; wrapMode: Text.WordWrap
            text: qsTr("For smaller files, lower the quality or take pictures less often.")
            color: Theme.textMuted; font.pixelSize: 13
        }
        footer: DialogButtonBox {
            buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
            ActionButton { id: defaultBtn; text: qsTr("Got It"); primary: true; DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole }
        }
    }

    component InfoLine: RowLayout {
        property string label
        property string value
        spacing: 6
        Text { text: parent.label; color: Theme.textMuted; font.pixelSize: 13 }
        Text { text: parent.value; color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
    }
    component GroupTitle: Text {
        Layout.fillWidth: true; Layout.leftMargin: 16; Layout.topMargin: 8
        color: Theme.textMuted; font.pixelSize: 12
    }
    component FieldRow: RowLayout {
        property string label
        Layout.fillWidth: true; Layout.leftMargin: 16; Layout.rightMargin: 16
        spacing: 8
        Text { text: parent.label; color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true }
    }
    component NavRow: Rectangle {
        id: nr
        property string label
        property string value
        signal clicked()
        Layout.fillWidth: true; Layout.leftMargin: 16; Layout.rightMargin: 16
        implicitHeight: 40
        color: nrh.hovered ? Theme.surfaceAlt : "transparent"
        radius: Theme.radius
        HoverHandler { id: nrh; cursorShape: Qt.PointingHandCursor }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: nr.clicked() }
        RowLayout {
            anchors.fill: parent; anchors.leftMargin: 0; anchors.rightMargin: 4
            Text { Layout.fillWidth: true; text: nr.label; color: Theme.text; font.pixelSize: 14 }
            Text { text: nr.value; color: Theme.textMuted; font.pixelSize: 13 }
            Text { text: "›"; color: Theme.textMuted; font.pixelSize: 20 }
        }
    }
    component Tip: Text {
        Layout.fillWidth: true; wrapMode: Text.WordWrap
        color: Theme.textMuted; font.pixelSize: 12
    }
    // The daily period's start / end.
    component PeriodRow: FieldRow {
        id: pr
        property string which: "start"
        AppTextField {
            Layout.preferredWidth: 150
            placeholderText: "HH:mm"
            text: dlg.cfg ? dlg.hm(dlg.cfg.periods[0][pr.which + "Hour"], dlg.cfg.periods[0][pr.which + "Minute"]) : ""
            onEditingFinished: {
                var m = /^(\d{1,2}):(\d{2})$/.exec(text.trim());
                if (!m || +m[1] > 23 || +m[2] > 59) {
                    text = dlg.hm(dlg.cfg.periods[0][pr.which + "Hour"], dlg.cfg.periods[0][pr.which + "Minute"]);
                    return;
                }
                var p = Object.assign({}, dlg.cfg.periods[0]);
                p[pr.which + "Hour"] = +m[1];
                p[pr.which + "Minute"] = +m[2];
                p[pr.which + "Second"] = +m[2];
                dlg.setCfg({ periods: [p] });
            }
        }
    }
}
