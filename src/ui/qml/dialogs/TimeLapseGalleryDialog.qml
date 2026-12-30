import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core
import "../components/TimeText.js" as TimeText

// The time lapse gallery: the tasks with their covers, the days and photos of
// a photo task, the photo viewer, and a video task (cache, play, save,
// delete), encrypted files included. Everything goes through
// Devices.timeLapse(row, …): dates 322, file search 323-325, cover 326,
// download 327/328, deletes 329/330, decryption key 508. "Save" writes to a
// file chosen here.
AppDialog {
    id: gal
    width: 760
    height: Math.min(720, (parent ? parent.height : 800) - 40)
    padding: 0
    closePolicy: Popup.CloseOnEscape

    // The Time Lapse page that opened us: its cfg (tl), tasks, clock, helpers.
    property var host: null
    property int deviceRow: -1
    // tasks | dates | photos | photo | video
    property string page: "tasks"
    property var task: null              // {id, property, type, state}
    property string day: ""              // yyyy-MM-dd (photos)
    property var dates: []               // the photo task's days
    property var photos: []              // [{original, thumbnail}]
    property int photoTotal: 0
    property bool photosLoading: false
    property int photoIndex: 0
    property var videoFiles: null        // the video task's files (original)
    property int cacheTick: 0            // bumps when a cached file appears
    property string toastText: ""
    // fileId -> {prompt, fileName}
    property var encrypted: ({})
    // The code that opened a task's files, sent ahead of its downloads.
    property var codes: ({})
    // Per-card results (task id -> value) and per-day ones (date -> value).
    property var taskInfo: ({})
    property var dayInfo: ({})
    // The video cache: idle | caching | paused
    property string cacheState: "idle"
    property real cacheBytes: 0
    property var cacheDone: ({})         // fileId -> bytes, for the total
    property string playPath: ""

    readonly property var info: deviceRow >= 0 ? Devices.cameraInfo(deviceRow) : ({})
    // 'psd-admin' | 'auth-admin' | 'psd-super': the deletes.
    readonly property bool isAdmin: info.isAdmin === true
    // ability.exportTimelapseFiles (cmd-199 host <timelapse> bit 2): the
    // device copies tasks to its USB drive (540).
    readonly property bool usbExport: host !== null && host.storage !== null && host.storage.range !== undefined
                                      && host.storage.range.exportTimelapseFiles === true

    function openFor(row, hostDialog) {
        deviceRow = row;
        host = hostDialog;
        page = "tasks";
        task = null;
        encrypted = ({});
        taskInfo = ({});
        dayInfo = ({});
        jobs = [];
        open();
        loadTasks();
    }
    // Straight to a task ('s View button).
    function openTask(row, hostDialog, t) {
        openFor(row, hostDialog);
        enterTask(t);
    }

    function toast(t) { toastText = t; toastTimer.restart(); }
    Timer { id: toastTimer; interval: 3000; onTriggered: gal.toastText = "" }

    // ---- one device call at a time (the device serves one download) ----
    property var jobs: []
    property var job: null
    property int jobSeq: 0
    function enqueue(action, args, cb, group) {
        var a = Object.assign({}, args || {});
        a.tag = "gal" + (++jobSeq);
        jobs.push({ action: action, args: a, cb: cb, group: group || "" });
        pump();
    }
    function dropGroup(group) {
        jobs = jobs.filter(function (j) { return j.group !== group; });
    }
    function pump() {
        if (job || jobs.length === 0 || deviceRow < 0)
            return;
        job = jobs.shift();
        Devices.timeLapse(deviceRow, job.action, job.args);
    }
    Connections {
        target: Devices
        function onTimeLapseDone(row, action, result) {
            if (row !== gal.deviceRow || !gal.job || result.tag !== gal.job.args.tag)
                return;
            var cb = gal.job.cb;
            gal.job = null;
            if (cb) cb(result);
            gal.pump();
        }
        function onTimeLapseProgress(row, fileId, bytes, total) {
            if (row !== gal.deviceRow || gal.cacheState !== "caching") return;
            var d = Object.assign({}, gal.cacheDone);
            d[fileId] = bytes;
            gal.cacheDone = d;
            var sum = 0;
            for (var k in d) sum += d[k];
            gal.cacheBytes = sum;
        }
        function onSettingApplied(row, label, ok, error) {
            if (row !== gal.deviceRow || label !== "feature:timeLapse" || !gal.pendingDelete) return;
            var t = gal.pendingDelete;
            gal.pendingDelete = null;
            if (!ok) { gal.busyText = ""; gal.toast(qsTr("Operation failed. Please try again.")); return; }
            gal.deleteVideoTask(t);
        }
    }
    onClosed: {
        jobs = [];
        if (cacheState === "caching") Devices.timeLapseCancel();
        cacheState = "idle";
        player.stop();
    }

    // ---- helpers ----------------------------------------------------------
    function cachePath(kind, taskId, file) { return Devices.timeLapseCachePath(deviceRow, kind, taskId, file); }
    function withExt(f, ext) {
        if (f.endsWith(ext)) return f;
        var i = f.lastIndexOf(".");
        return (i !== -1 ? f.substring(0, i) : f) + ext;
    }
    function photoPath(taskId, file) { return cachePath("picture", taskId, withExt(file.file, ".jpg")); }
    function videoPath(taskId, file) { return cachePath("video", taskId, withExt(file.file, ".mp4")); }
    function cached(path) { cacheTick; return path !== "" && Devices.localFileSize(path) > 0; }
    function urlOf(path) { return cached(path) ? "file://" + encodeURI(path) : ""; }
    // "<version>_<start unix>_<template>"
    function startUnix(p) { var v = parseInt(String(p).split("_")[1], 10); return isFinite(v) && v > 0 ? v : 0; }
    function startDate(p) { var u = startUnix(p); return u ? Qt.formatDate(new Date(u * 1000), "yyyy/MM/dd") : ""; }
    function titleOf(p) {
        var parts = String(p).split("_");
        return parts.length <= 2 || !host ? "" : host.sceneTitle(parts[2]);
    }
    function fmtSeconds(s) { return TimeText.clock(s); }
    function sizeText(b) { return host ? host.sizeText(b) : b + " B"; }
    // The cfg's task, enabled, with the device clock inside its window.
    readonly property string generatingId: {
        var tl = host ? host.tl : null, c = host ? host.sysTime : null;
        if (!tl || !tl.enable || !tl.id || !c || !c.year) return "";
        function v(t) { return new Date(t.year, t.month - 1, t.day, t.hour, t.minute, t.second).getTime(); }
        var now = new Date(c.year, c.month - 1, c.day, c.hour, c.minute, c.second).getTime();
        return now >= v(tl.startTime) && now <= v(tl.endTime) ? String(tl.id) : "";
    }
    readonly property var taskList: {
        var l = host && host.tasks && host.tasks.task ? host.tasks.task.slice() : [];
        l.sort(function (a, b) { return startUnix(b.property) - startUnix(a.property); });
        return l;
    }
    function setTaskInfo(id, v) { var m = Object.assign({}, taskInfo); m[id] = Object.assign({}, m[id] || {}, v); taskInfo = m; }
    function setDayInfo(d, v) { var m = Object.assign({}, dayInfo); m[d] = Object.assign({}, m[d] || {}, v); dayInfo = m; }
    function markEncrypted(fileId, r) {
        var m = Object.assign({}, encrypted);
        m[fileId] = { prompt: r.prompt || "", fileName: r.fileName || "" };
        encrypted = m;
    }
    function clearEncrypted(ids) {
        var m = Object.assign({}, encrypted);
        ids.forEach(function (i) { delete m[i]; });
        encrypted = m;
    }

    // The tasks, when the first disk is formatted.
    function loadTasks() {
        if (!host) return;
        var d = host.disks || [];
        if (d.length !== 0 && d[0].format)
            enqueue("tasks", {}, function (r) { if (r.ok && host) host.tasks = r; });
    }

    // ---- the files of a task, fetched into the cache ----------------------
    // Skip when cached (and not encrypted); the code of an opened task goes
    // first.
    function fetchFiles(taskId, list, mp4, cb, group) {
        var files = [];
        list.forEach(function (f) {
            if (encrypted[f.id]) return;
            var dst = mp4 ? videoPath(taskId, f) : photoPath(taskId, f);
            if (!mp4 && !f.encrypted && cached(dst)) return;
            files.push({ id: f.id, size: f.fileSize || 0, mp4: mp4, needMux: f.needMux === true,
                         frameRate: f.frameRate || 0, dst: dst });
        });
        if (files.length === 0) { if (cb) cb({ ok: true, saved: [] }); return; }
        var a = { taskId: taskId, files: files };
        if (codes[taskId]) a.decrypt = codes[taskId];
        enqueue("fetch", a, function (r) {
            cacheTick++;
            if (r.encrypted) markEncrypted(r.fileId, r);
            if (cb) cb(r);
        }, group);
    }

    // A photo task's first photos (up to `count` photos).
    function loadPhotoCover(t, count) {
        enqueue("dates", { taskId: t.id }, function (r) {
            var ds = r.dates || [];
            if (!r.ok || ds.length === 0) { setTaskInfo(t.id, { error: true }); return; }
            enqueue("photos", { taskId: t.id, date: ds[0], from: 0, count: count }, function (p) {
                var origs = (p.files || []).map(function (x) { return x.original; });
                setTaskInfo(t.id, { covers: origs, error: !p.ok });
                fetchFiles(t.id, origs, false, null, "tasks");
            }, "tasks");
        }, "tasks");
    }
    // A video task's files and its cover (from the device's cover call).
    function loadVideoInfo(t, withCover) {
        enqueue("videoFiles", { taskId: t.id }, function (r) {
            var fs = (r.files || []).map(function (x) { return x.original; });
            var dur = 0, size = 0, enc = false;
            fs.forEach(function (f) { dur += f.duration || 0; size += f.fileSize || 0; enc = enc || f.encrypted; });
            setTaskInfo(t.id, { files: fs, duration: dur, size: size, encryptedFiles: enc, error: !r.ok });
            if (withCover && fs.length > 0) {
                var dst = cachePath("video_cover", t.id, fs[0].file + ".jpg");
                if (!fs[0].encrypted && cached(dst)) { setTaskInfo(t.id, { cover: dst }); return; }
                enqueue("cover", { taskId: t.id, fileId: fs[0].id, dst: dst }, function (c) {
                    cacheTick++;
                    if (c.encrypted) markEncrypted(fs[0].id, c);
                    setTaskInfo(t.id, { cover: c.ok ? c.path : "", coverError: !c.ok && !c.encrypted });
                }, "tasks");
            }
        }, "tasks");
    }

    function enterTask(t) {
        task = t;
        if (t.type === "mp4") {
            page = "video";
            openVideo();
        } else {
            page = "dates";
            loadDates();
        }
    }
    function back() {
        if (page === "photo") { page = "photos"; return; }
        if (page === "photos") { dropGroup("photos"); page = "dates"; return; }
        if (page === "dates") { dropGroup("dates"); page = "tasks"; return; }
        if (page === "video") {
            player.stop();
            if (cacheState === "caching") pauseCache();
            page = "tasks";
        }
    }

    // ----: the date grid ---------------------------------------------------
    function loadDates() {
        dates = [];
        dayInfo = ({});
        enqueue("dates", { taskId: task.id }, function (r) { dates = r.dates || []; }, "dates");
    }
    // the day's first photo and its count.
    function loadDay(d) {
        if (dayInfo[d]) return;
        setDayInfo(d, { loading: true });
        var tid = task.id;
        enqueue("photos", { taskId: tid, date: d, from: 0, count: 1 }, function (r) {
            var f = r.files && r.files.length ? r.files[0].original : null;
            setDayInfo(d, { loading: false, total: r.totalNum || 0, cover: f, error: !r.ok });
            if (f) fetchFiles(tid, [f], false, null, "dates");
        }, "dates");
    }

    // ----: one day's photos, 48 at a time ----------------------------------
    function openDay(d) {
        day = d;
        photos = [];
        photoTotal = 0;
        page = "photos";
        morePhotos();
    }
    function morePhotos() {
        if (photosLoading || (photoTotal > 0 && photos.length >= photoTotal)) return;
        photosLoading = true;
        var tid = task.id, d = day;
        enqueue("photos", { taskId: tid, date: d, from: photos.length, count: 48 }, function (r) {
            photosLoading = false;
            if (d !== day) return;
            photoTotal = r.totalNum || 0;
            var got = r.files || [];
            photos = photos.concat(got);
            fetchFiles(tid, got.map(function (x) { return x.original; }), false, null, "photos");
        }, "photos");
    }

    // ----: delete a photo (original + thumbnail) ---------------------------
    function deletePhoto() {
        var cur = photos[photoIndex];
        if (!cur) return;
        var ids = [cur.original.id];
        if (cur.thumbnail && cur.thumbnail.id) ids.push(cur.thumbnail.id);
        busyText = qsTr("Deleting");
        var tid = task.id;
        enqueue("deleteFiles", { mp4: false, ids: ids }, function (r) {
            if (!r.ok) { busyText = ""; toast(qsTr("Operation failed. Please try again.")); return; }
            var l = photos.slice();
            l.splice(photoIndex, 1);
            photos = l;
            photoTotal = Math.max(0, photoTotal - 1);
            setDayInfo(day, { total: photoTotal, cover: l.length ? l[0].original : null });
            if (photoTotal > 0) {
                busyText = "";
                toast(qsTr("Deleted successfully."));
                photoIndex = Math.min(photoIndex, photos.length - 1);
                return;
            }
            // Any other day with photos keeps the task; otherwise the tasks
            // are searched again.
            enqueue("dates", { taskId: tid }, function (dr) {
                var ds = (dr.dates || []).filter(function (x) { return x !== day; });
                checkDays(tid, ds, 0);
            });
        });
    }
    function checkDays(tid, ds, i) {
        if (i >= ds.length) {
            enqueue("tasks", {}, function (r) {
                if (r.ok && host) host.tasks = r;
                busyText = "";
                toast(qsTr("Deleted successfully."));
                page = "tasks";
            });
            return;
        }
        enqueue("photos", { taskId: tid, date: ds[i], from: 0, count: 0 }, function (r) {
            if ((r.totalNum || 0) > 0) {
                busyText = "";
                toast(qsTr("Deleted successfully."));
                page = "dates";
                loadDates();
            } else {
                checkDays(tid, ds, i + 1);
            }
        });
    }

    // ----: a video task ----------------------------------------------------
    readonly property var videoList: videoFiles || []
    readonly property real videoSize: {
        var s = 0;
        videoList.forEach(function (f) { s += f.fileSize || 0; });
        return s;
    }
    readonly property real videoDuration: {
        var s = 0;
        videoList.forEach(function (f) { s += f.duration || 0; });
        return s;
    }
    // A file counts when its size reaches the file's.
    function fileValid(f) {
        cacheTick;
        var p = videoPath(task.id, f), have = Devices.localFileSize(p), want = f.fileSize || 0;
        return have > 0 && (want === 0 || have >= want);
    }
    readonly property bool videoCached: {
        cacheTick;
        if (!task || videoList.length === 0) return false;
        for (var i = 0; i < videoList.length; ++i) if (!fileValid(videoList[i])) return false;
        return true;
    }
    readonly property bool videoPartlyCached: {
        cacheTick;
        if (!task) return false;
        for (var i = 0; i < videoList.length; ++i)
            if (Devices.localFileSize(videoPath(task.id, videoList[i])) > 0) return true;
        return false;
    }
    readonly property var videoEncryption: {
        for (var i = 0; i < videoList.length; ++i) if (encrypted[videoList[i].id]) return encrypted[videoList[i].id];
        return null;
    }
    function openVideo() {
        videoFiles = null;
        playPath = "";
        cacheState = "idle";
        cacheBytes = 0;
        cacheDone = ({});
        var tid = task.id;
        enqueue("videoFiles", { taskId: tid }, function (r) {
            if (!task || task.id !== tid) return;
            videoFiles = (r.files || []).map(function (x) { return x.original; });
            if (!r.ok) toast(qsTr("Failed to load the video"));
            if (videoCached) preparePlay();
        });
    }
    function videoPaths() { return videoList.map(function (f) { return videoPath(task.id, f); }); }
    // Several files are merged.
    function preparePlay() {
        var paths = videoPaths();
        if (paths.length === 1) { playPath = paths[0]; return; }
        var merged = cachePath("video", task.id, "temp/merged_video.mp4");
        mergeFor = "play";
        Devices.timeLapseSave(deviceRow, paths, merged);
    }
    property string mergeFor: ""
    Connections {
        target: Devices
        function onTimeLapseDone(row, action, result) {
            if (row !== gal.deviceRow || action !== "save" || gal.mergeFor === "") return;
            var why = gal.mergeFor;
            gal.mergeFor = "";
            if (why === "play") {
                if (result.ok) gal.playPath = result.path;
                else gal.toast(qsTr("Failed to load the video"));
            } else {
                gal.busyText = "";
                gal.toast(result.ok ? qsTr("Saved to %1").arg(result.path) : qsTr("Failed. Please try again."));
            }
        }
    }
    function startCache() {
        if (cacheState === "caching") return;
        cacheState = "caching";
        var done = {};
        videoList.forEach(function (f) { done[f.id] = Math.min(Devices.localFileSize(videoPath(task.id, f)), f.fileSize || 0); });
        cacheDone = done;
        var todo = videoList.filter(function (f) { return !fileValid(f); });
        var tid = task.id;
        fetchFiles(tid, todo, true, function (r) {
            if (!task || task.id !== tid) return;
            if (r.cancelled) return;
            cacheState = "idle";
            if (r.ok) {
                toast(qsTr("The time lapse is ready to play."));
                preparePlay();
            } else if (!r.encrypted) {
                toast(qsTr("The time lapse didn't load."));
            }
        });
    }
    function pauseCache() {
        Devices.timeLapseCancel();
        dropGroup("");
        cacheState = "paused";
    }
    function stopCache() {
        Devices.timeLapseCancel();
        cacheState = "idle";
        cacheBytes = 0;
        cacheDone = ({});
        playPath = "";
        Devices.removeLocalPath(cachePath("video", task.id, ""));
        cacheTick++;
    }
    // delete: a generating task is ended first, then the cache and the task
    // go, then the tasks are searched again.
    property var pendingDelete: null
    property string busyText: ""
    function deleteTask() {
        busyText = qsTr("Deleting");
        player.stop();
        if (generatingId !== "" && task.id === generatingId) {
            pendingDelete = task;
            Devices.writeFeature(deviceRow, "timeLapse", { "hasTask": true, "enable": false });
        } else {
            deleteVideoTask(task);
        }
    }
    function deleteVideoTask(t) {
        Devices.removeLocalPath(cachePath("video", t.id, ""));
        enqueue("deleteTask", { taskId: t.id }, function (r) {
            if (!r.ok) { busyText = ""; toast(qsTr("Operation failed. Please try again.")); return; }
            enqueue("tasks", {}, function (tr) {
                if (tr.ok && host) host.tasks = tr;
                busyText = "";
                page = "tasks";
                toast(qsTr("Deleted successfully."));
            });
        });
    }

    // ----: the code for an encrypted file ----------------------------------
    function askCode(taskId, type, enc) {
        codeDialog.taskId = taskId;
        codeDialog.type = type;
        codeDialog.prompt = enc ? enc.prompt : "";
        codeDialog.fileName = enc ? enc.fileName : "";
        codeDialog.error = "";
        codeField.text = "";
        codeDialog.open();
    }

    header: RowLayout {
        spacing: 8
        Text {
            visible: gal.page !== "tasks"
            text: "‹"; color: Theme.textMuted; font.pixelSize: 22
            leftPadding: 16; topPadding: 10
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: gal.back() }
        }
        Text {
            Layout.fillWidth: true
            text: gal.page === "tasks" ? qsTr("Time Lapse Gallery")
                : gal.page === "photos" || gal.page === "photo" ? gal.day
                : gal.task ? gal.titleOf(gal.task.property) : ""
            color: Theme.text; font.pixelSize: 15; font.bold: true
            leftPadding: gal.page === "tasks" ? 18 : 4; topPadding: 16; bottomPadding: 8
            elide: Text.ElideRight
        }
        Text {
            text: "✕"; color: Theme.textMuted; font.pixelSize: 16
            rightPadding: 18; topPadding: 12
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: gal.close() }
        }
    }

    contentItem: Item {
        // ----: the tasks ---------------------------------------------------
        ListView {
            id: taskView
            visible: gal.page === "tasks"
            anchors.fill: parent
            anchors.margins: 12
            clip: true
            spacing: 6
            model: gal.taskList
            header: Item {
                // The newest task, generating: "Generating..."
                readonly property bool shown: gal.generatingId !== "" && gal.taskList.length > 0 && String(gal.taskList[0].id) === gal.generatingId
                width: ListView.view ? ListView.view.width : 0
                height: shown ? genText.implicitHeight + 6 : 0
                Text {
                    id: genText
                    visible: parent.shown
                    text: qsTr("Generating..."); color: Theme.textMuted; font.pixelSize: 13; leftPadding: 8
                }
            }
            delegate: Rectangle {
                id: card
                required property var modelData
                required property int index
                readonly property var t: modelData
                readonly property var ti: gal.taskInfo[t.id] || ({})
                readonly property bool isMp4: t.type === "mp4"
                readonly property bool generating: String(t.id) === gal.generatingId
                width: ListView.view.width
                height: 96
                color: "transparent"
                Component.onCompleted: {
                    if (isMp4) gal.loadVideoInfo(t, true);
                    else gal.loadPhotoCover(t, 4);
                }
                Rectangle {
                    id: row
                    width: parent.width; height: 96
                    radius: Theme.radius
                    color: cardHover.hovered ? Theme.surfaceAlt : "transparent"
                    border.color: Theme.border
                    HoverHandler { id: cardHover; cursorShape: Qt.PointingHandCursor }
                    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: gal.enterTask(card.t) }
                    RowLayout {
                        anchors.fill: parent; anchors.margins: 8
                        spacing: 10
                        // The cover: a video's first frame, or a photo task's
                        // first photo large and the next three small.
                        Rectangle {
                            Layout.preferredWidth: 140; Layout.preferredHeight: 80
                            radius: 4; clip: true; color: Theme.surfaceAlt
                            Image {
                                visible: card.isMp4
                                anchors.fill: parent; fillMode: Image.PreserveAspectCrop; asynchronous: true; cache: false
                                source: card.isMp4 ? gal.urlOf(card.ti.cover || "") : ""
                                sourceSize.width: Math.max(1, Math.round(width * Screen.devicePixelRatio))
                                sourceSize.height: Math.max(1, Math.round(height * Screen.devicePixelRatio))
                            }
                            Row {
                                visible: !card.isMp4
                                anchors.fill: parent; spacing: 1
                                Image {
                                    width: 105; height: parent.height; fillMode: Image.PreserveAspectCrop; asynchronous: true; cache: false
                                    sourceSize.width: Math.max(1, Math.round(width * Screen.devicePixelRatio))
                                    sourceSize.height: Math.max(1, Math.round(height * Screen.devicePixelRatio))
                                    source: !card.isMp4 && card.ti.covers && card.ti.covers.length > 0
                                            ? gal.urlOf(gal.photoPath(card.t.id, card.ti.covers[0])) : ""
                                }
                                Column {
                                    width: parent.width - 106; height: parent.height; spacing: 1
                                    Repeater {
                                        model: 3
                                        Image {
                                            required property int index
                                            width: parent.width; height: (parent.height - 2) / 3
                                            sourceSize.width: Math.max(1, Math.round(width * Screen.devicePixelRatio))
                                            sourceSize.height: Math.max(1, Math.round(height * Screen.devicePixelRatio))
                                            fillMode: Image.PreserveAspectCrop; asynchronous: true; cache: false
                                            source: card.ti.covers && card.ti.covers.length > index + 1
                                                    ? gal.urlOf(gal.photoPath(card.t.id, card.ti.covers[index + 1])) : ""
                                        }
                                    }
                                }
                            }
                            Text {
                                // "The file is encrypted."
                                visible: card.ti.encryptedFiles === true && (card.ti.files || []).some(function (f) { return gal.encrypted[f.id] !== undefined; })
                                         || (card.ti.covers || []).some(function (f) { return gal.encrypted[f.id] !== undefined; })
                                anchors.centerIn: parent; text: "🔒"; color: Theme.text; font.pixelSize: 22
                            }
                            Rectangle {
                                // The duration ("--:--" until known).
                                visible: card.isMp4
                                anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: 4
                                width: durText.implicitWidth + 8; height: durText.implicitHeight + 2; radius: 3
                                color: "#99000000"
                                Text {
                                    id: durText
                                    anchors.centerIn: parent; color: "white"; font.pixelSize: 11
                                    text: card.ti.duration === undefined ? "--:--"
                                        : card.generating ? qsTr("%1 Generated").arg(gal.fmtSeconds(card.ti.duration))
                                        : gal.fmtSeconds(card.ti.duration)
                                }
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true; Layout.fillHeight: true
                            spacing: 4
                            Text { Layout.fillWidth: true; elide: Text.ElideRight; text: gal.titleOf(card.t.property); color: Theme.text; font.pixelSize: 14 }
                            Item { Layout.fillHeight: true }
                            Text { Layout.fillWidth: true; text: qsTr("Start Time"); color: Theme.textMuted; font.pixelSize: 12 }
                            Text { Layout.fillWidth: true; text: gal.startDate(card.t.property); color: Theme.text; font.pixelSize: 12 }
                        }
                        ActionButton {
                            visible: gal.usbExport
                            text: qsTr("Export to")
                            onClicked: usbDialog.ask(card.t)
                        }
                        Text { text: "›"; color: Theme.textMuted; font.pixelSize: 20 }
                    }
                }
            }
            Text {
                anchors.centerIn: parent
                visible: gal.taskList.length === 0
                text: qsTr("Nothing in the gallery yet."); color: Theme.textMuted; font.pixelSize: 14
            }
        }

        // ----: the days of a photo task ------------------------------------
        GridView {
            id: dateGrid
            visible: gal.page === "dates"
            anchors.fill: parent; anchors.margins: 12
            clip: true
            cellWidth: Math.floor(width / 3); cellHeight: cellWidth * 0.62 + 30
            model: gal.dates
            delegate: Item {
                id: dc
                required property var modelData
                readonly property var di: gal.dayInfo[modelData] || ({})
                width: GridView.view.cellWidth; height: GridView.view.cellHeight
                Component.onCompleted: gal.loadDay(modelData)
                Rectangle {
                    id: dimg
                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                    anchors.margins: 4
                    height: parent.height - 30
                    radius: 4; clip: true; color: Theme.surfaceAlt
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: gal.openDay(dc.modelData) }
                    Image {
                        anchors.fill: parent; fillMode: Image.PreserveAspectCrop; asynchronous: true; cache: false
                        source: dc.di.cover ? gal.urlOf(gal.photoPath(gal.task.id, dc.di.cover)) : ""
                        sourceSize.width: Math.max(1, Math.round(width * Screen.devicePixelRatio))
                        sourceSize.height: Math.max(1, Math.round(height * Screen.devicePixelRatio))
                    }
                    Text {
                        visible: dc.di.cover !== undefined && dc.di.cover !== null && gal.encrypted[dc.di.cover.id] !== undefined
                        anchors.centerIn: parent; text: "🔒"; color: Theme.text; font.pixelSize: 22
                    }
                    Rectangle {
                        // The count, "300+" past 300.
                        visible: dc.di.total !== undefined
                        anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: 4
                        width: cntText.implicitWidth + 8; height: cntText.implicitHeight + 2; radius: 3
                        color: "#99000000"
                        Text {
                            id: cntText
                            anchors.centerIn: parent; color: "white"; font.pixelSize: 11
                            text: dc.di.total > 300 ? "300+" : String(dc.di.total)
                        }
                    }
                }
                Text {
                    anchors.top: dimg.bottom; anchors.topMargin: 4; anchors.horizontalCenter: parent.horizontalCenter
                    text: dc.modelData; color: Theme.text; font.pixelSize: 12
                }
            }
            Text {
                anchors.centerIn: parent
                visible: gal.dates.length === 0 && !gal.job
                text: qsTr("Nothing in the gallery yet."); color: Theme.textMuted; font.pixelSize: 14
            }
        }

        // ----: one day's photos --------------------------------------------
        GridView {
            id: photoGrid
            visible: gal.page === "photos"
            anchors.fill: parent; anchors.margins: 12
            clip: true
            cellWidth: Math.floor(width / 4); cellHeight: cellWidth * 0.62
            model: gal.photos
            onAtYEndChanged: if (atYEnd && visible) gal.morePhotos()
            delegate: Item {
                id: pc
                required property var modelData
                required property int index
                width: GridView.view.cellWidth; height: GridView.view.cellHeight
                Rectangle {
                    anchors.fill: parent; anchors.margins: 3
                    radius: 3; clip: true; color: Theme.surfaceAlt
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: { gal.photoIndex = pc.index; gal.page = "photo"; } }
                    Image {
                        anchors.fill: parent; fillMode: Image.PreserveAspectCrop; asynchronous: true; cache: false
                        sourceSize.width: Math.max(1, Math.round(width * Screen.devicePixelRatio))
                        sourceSize.height: Math.max(1, Math.round(height * Screen.devicePixelRatio))
                        source: gal.urlOf(gal.photoPath(gal.task.id, pc.modelData.original))
                    }
                    Text {
                        visible: gal.encrypted[pc.modelData.original.id] !== undefined
                        anchors.centerIn: parent; text: "🔒"; color: Theme.text; font.pixelSize: 18
                    }
                }
            }
        }

        // ----: the photo viewer --------------------------------------------
        Item {
            id: photoView
            visible: gal.page === "photo"
            anchors.fill: parent
            readonly property var cur: gal.photos[gal.photoIndex] || null
            readonly property bool locked: cur !== null && gal.encrypted[cur.original.id] !== undefined
            readonly property string path: cur ? gal.photoPath(gal.task.id, cur.original) : ""
            Image {
                id: big
                anchors.fill: parent; anchors.margins: 12; anchors.bottomMargin: 56
                fillMode: Image.PreserveAspectFit; asynchronous: true; cache: false
                source: photoView.locked ? "" : gal.urlOf(photoView.path)
            }
            ColumnLayout {
                visible: parent.locked
                anchors.centerIn: big
                spacing: 12
                Text { Layout.alignment: Qt.AlignHCenter; text: "🔒 " + qsTr("The file is encrypted."); color: Theme.text; font.pixelSize: 14 }
                ActionButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("View")
                    onClicked: gal.askCode(gal.task.id, 2, gal.encrypted[photoView.cur.original.id])
                }
            }
            RowLayout {
                anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                anchors.margins: 12
                ActionButton { text: "‹"; enabled: gal.photoIndex > 0; onClicked: gal.photoIndex-- }
                Text {
                    Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter
                    text: (gal.photoIndex + 1) + " / " + gal.photoTotal; color: Theme.textMuted; font.pixelSize: 13
                }
                ActionButton {
                    text: "›"
                    enabled: gal.photoIndex < gal.photos.length - 1
                    onClicked: {
                        gal.photoIndex++;
                        if (gal.photoIndex >= gal.photos.length - 4) gal.morePhotos();
                    }
                }
                // Save: only a loaded, unlocked photo.
                ActionButton {
                    text: qsTr("Save")
                    enabled: !photoView.locked && big.status === Image.Ready
                    onClicked: {
                        saveDialog.sources = [photoView.path];
                        saveDialog.currentFile = "file://" + encodeURI(gal.withExt(photoView.cur.original.file, ".jpg"));
                        saveDialog.nameFilters = [qsTr("JPEG images (*.jpg)")];
                        saveDialog.defaultSuffix = "jpg";
                        saveDialog.open();
                    }
                }
                ActionButton {
                    visible: gal.isAdmin
                    text: qsTr("Delete")
                    onClicked: confirm.ask(function () { gal.deletePhoto(); })
                }
            }
        }

        // ----: a video task ------------------------------------------------
        ColumnLayout {
            visible: gal.page === "video"
            anchors.fill: parent; anchors.margins: 16
            spacing: 10
            Rectangle {
                Layout.fillWidth: true; Layout.fillHeight: true
                color: "black"; radius: 4; clip: true
                VideoOutput { id: video; anchors.fill: parent; fillMode: VideoOutput.PreserveAspectFit; SoftwarePicture { anchors.fill: parent } }
                StreamPlayer { id: player; videoSink: video.videoSink; loop: true }
                ColumnLayout {
                    visible: gal.playPath === "" || player.state !== StreamPlayer.Streaming
                    anchors.centerIn: parent
                    width: parent.width - 40
                    spacing: 8
                    // Encrypted: the lock and its View.
                    Text {
                        visible: gal.videoEncryption !== null
                        Layout.alignment: Qt.AlignHCenter
                        text: "🔒 " + qsTr("The file is encrypted."); color: "white"; font.pixelSize: 14
                    }
                    ActionButton {
                        visible: gal.videoEncryption !== null
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("View")
                        onClicked: gal.askCode(gal.task.id, 1, gal.videoEncryption)
                    }
                    Text {
                        visible: gal.videoFiles === null
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Loading…"); color: "#cccccc"; font.pixelSize: 13
                    }
                    // Not cached: the size and the note, with the cache button.
                    Text {
                        visible: gal.videoFiles !== null && gal.videoEncryption === null && !gal.videoCached && gal.cacheState === "idle"
                        Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                        color: "white"; font.pixelSize: 13
                        text: gal.videoPartlyCached && String(gal.task ? gal.task.id : "") === gal.generatingId
                              ? qsTr("The video has grown since you loaded it. Load it again to see all of it.")
                              : gal.sizeText(gal.videoSize) + "\n" + qsTr("The video has to load before it can play.")
                    }
                    ActionButton {
                        visible: gal.videoFiles !== null && gal.videoFiles.length > 0 && gal.videoEncryption === null
                                 && !gal.videoCached && gal.cacheState !== "caching"
                        Layout.alignment: Qt.AlignHCenter
                        text: gal.cacheState === "paused" ? qsTr("Continue") : "▶"
                        onClicked: gal.startCache()
                    }
                    // Caching: progress, pause and cancel.
                    Text {
                        visible: gal.cacheState === "caching"
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Caching...") + " " + gal.sizeText(gal.cacheBytes) + " / " + gal.sizeText(gal.videoSize)
                        color: "white"; font.pixelSize: 13
                    }
                    Text {
                        visible: gal.cacheState === "paused"
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("Paused"); color: "white"; font.pixelSize: 13
                    }
                    ProgressBar {
                        visible: gal.cacheState !== "idle"
                        Layout.fillWidth: true
                        from: 0; to: Math.max(1, gal.videoSize); value: gal.cacheBytes
                    }
                    RowLayout {
                        visible: gal.cacheState !== "idle"
                        Layout.alignment: Qt.AlignHCenter
                        ActionButton {
                            text: qsTr("Cancel")
                            onClicked: confirm.ask(function () { gal.stopCache(); },
                                                   qsTr("Stop Caching"),
                                                   qsTr("Stop loading? What has loaded so far will be deleted."),
                                                   qsTr("OK"))
                        }
                        ActionButton {
                            visible: gal.cacheState === "caching"
                            text: qsTr("Pause")
                            onClicked: gal.pauseCache()
                        }
                    }
                    ActionButton {
                        visible: gal.playPath !== "" && player.state !== StreamPlayer.Streaming
                        Layout.alignment: Qt.AlignHCenter
                        text: "▶"
                        onClicked: { player.source = gal.playPath; player.start(); }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 16
                Text {
                    text: qsTr("Video duration") + ": " + gal.fmtSeconds(gal.videoDuration)
                    color: Theme.textMuted; font.pixelSize: 13
                }
                Text {
                    text: qsTr("Video size") + ": " + gal.sizeText(gal.videoSize)
                    color: Theme.textMuted; font.pixelSize: 13
                }
                Item { Layout.fillWidth: true }
                ActionButton {
                    visible: gal.playPath !== "" && player.state === StreamPlayer.Streaming
                    text: "■"
                    onClicked: player.stop()
                }
                // Save: the merged file, to a place chosen here.
                ActionButton {
                    visible: gal.videoCached
                    text: qsTr("Save")
                    onClicked: {
                        saveDialog.sources = gal.videoPaths();
                        saveDialog.currentFile = "file://" + encodeURI((gal.titleOf(gal.task.property) || "timelapse") + "_" + gal.task.id + ".mp4");
                        saveDialog.nameFilters = [qsTr("MP4 video (*.mp4)")];
                        saveDialog.defaultSuffix = "mp4";
                        saveDialog.open();
                    }
                }
                ActionButton {
                    visible: gal.isAdmin
                    text: qsTr("Delete")
                    onClicked: confirm.ask(function () { gal.deleteTask(); })
                }
            }
        }

        // The busy overlay ("Deleting") and the toast.
        Rectangle {
            visible: gal.busyText !== ""
            anchors.fill: parent; color: "#66000000"
            MouseArea { anchors.fill: parent }
            Text { anchors.centerIn: parent; text: gal.busyText; color: "white"; font.pixelSize: 15 }
        }
        Rectangle {
            visible: gal.toastText !== ""
            anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: 64
            width: toastLabel.implicitWidth + 28; height: toastLabel.implicitHeight + 14; radius: 8
            color: Theme.surfaceAlt; border.color: Theme.border
            Text { id: toastLabel; anchors.centerIn: parent; text: gal.toastText; color: Theme.text; font.pixelSize: 13 }
        }
    }

    FileDialog {
        id: saveDialog
        property var sources: []
        title: qsTr("Save")
        fileMode: FileDialog.SaveFile
        onAccepted: {
            if (sources.length > 1) {
                gal.busyText = qsTr("Saving…");
                gal.mergeFor = "save";
                Devices.timeLapseSave(gal.deviceRow, sources, selectedFile.toString());
            } else {
                gal.mergeFor = "save";
                Devices.timeLapseSave(gal.deviceRow, sources, selectedFile.toString());
            }
        }
    }

    // Export a task to a USB partition: 500 for the partitions, then 540.
    AppDialog {
        id: usbDialog
        property var task: null
        property var parts: null          // null while loading
        property int partIndex: -1
        function ask(t) {
            task = t;
            parts = null;
            partIndex = -1;
            open();
            gal.enqueue("usbInfo", {}, function (r) {
                usbDialog.parts = r.ok && r.parts ? r.parts : [];
                for (var i = 0; i < usbDialog.parts.length; ++i)
                    if (usbDialog.parts[i].isFormatted) { usbDialog.partIndex = i; break; }
            });
        }
        function gb(b) { return b === 0 ? "0" : (b / 1073741824).toFixed(2); }
        width: 420
        title: qsTr("Export to")
        contentItem: ColumnLayout {
            spacing: 8
            Text {
                visible: usbDialog.parts === null
                text: qsTr("Loading…"); color: Theme.textMuted; font.pixelSize: 13
            }
            Text {
                visible: usbDialog.parts !== null && usbDialog.parts.length === 0
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: qsTr("There's no external storage plugged in."); color: Theme.text; font.pixelSize: 13
            }
            Repeater {
                model: usbDialog.parts || []
                RadioButton {
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    enabled: modelData.isFormatted
                    checked: usbDialog.partIndex === index
                    onClicked: usbDialog.partIndex = index
                    text: (modelData.label || ("USB " + (index + 1))) + "  "
                          + (modelData.isFormatted ? qsTr("Space: %1GB/%2GB").arg(usbDialog.gb(modelData.usedSize)).arg(usbDialog.gb(modelData.totalSize)) : "")
                    contentItem: Text {
                        leftPadding: 36; verticalAlignment: Text.AlignVCenter; font.pixelSize: 13
                        color: parent.enabled ? Theme.text : Theme.textMuted
                        text: parent.text
                    }
                }
            }
        }
        footer: DialogButtonBox {
            buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
            background: Item {}
            ActionButton { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
            ActionButton {
                text: qsTr("Export")
                enabled: usbDialog.parts !== null && usbDialog.partIndex >= 0
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            }
        }
        onAccepted: {
            var p = parts[partIndex];
            gal.enqueue("exportUsb", { partId: p.partId, tasks: [{ taskId: String(task.id), type: task.type }] }, function (r) {
                gal.toast(r.ok ? qsTr("Exporting files, please wait.") : qsTr("Operation failed. Please try again."));
            });
        }
    }

    // "Delete" / "Delete what you selected?"
    AppDialog {
        id: confirm
        property var action: null
        property string body: ""
        property string okText: ""
        function ask(fn, t, b, ok) {
            action = fn;
            title = t || qsTr("Delete");
            body = b || qsTr("Delete what you selected?");
            okText = ok || qsTr("Delete");
            open();
        }
        width: 380
        contentItem: Text {
            text: confirm.body; wrapMode: Text.WordWrap; color: Theme.text; font.pixelSize: 13
        }
        footer: DialogButtonBox {
            buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
            background: Item {}
            ActionButton { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
            ActionButton { text: confirm.okText; DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole }
        }
        onAccepted: if (action) action()
    }

    // the encryption code; then the task's files again.
    AppDialog {
        id: codeDialog
        form: true
        initialFocus: codeField
        property string taskId: ""
        property int type: 1
        property string prompt: ""
        property string fileName: ""
        property string error: ""
        property bool trying: false
        width: 400
        title: qsTr("Encryption Code")
        contentItem: ColumnLayout {
            spacing: 8
            AppTextField {
                id: codeField
                Layout.fillWidth: true
                echoMode: TextInput.Password
                placeholderText: qsTr("Please input")
                onTextChanged: codeDialog.error = ""
            }
            Text {
                visible: codeDialog.prompt !== ""
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: qsTr("Code hint") + ": " + codeDialog.prompt; color: Theme.textMuted; font.pixelSize: 12
            }
            Text {
                visible: codeDialog.error !== ""
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: codeDialog.error; color: Theme.danger; font.pixelSize: 12
            }
        }
        footer: DialogButtonBox {
            buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
            background: Item {}
            ActionButton { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
            ActionButton {
                text: qsTr("OK")
                enabled: !codeDialog.trying
                onClicked: {
                    if (codeField.text === "") { codeDialog.error = qsTr("Can't be blank"); return; }
                    codeDialog.trying = true;
                    var c = { password: codeField.text, fileName: codeDialog.fileName, type: codeDialog.type };
                    var tid = codeDialog.taskId;
                    gal.enqueue("decrypt", c, function (r) {
                        codeDialog.trying = false;
                        if (!r.ok) {
                            codeDialog.error = r.mismatch ? qsTr("Incorrect code") : qsTr("Decryption failed");
                            return;
                        }
                        var m = Object.assign({}, gal.codes);
                        m[tid] = c;
                        gal.codes = m;
                        // The task's locked files load again.
                        gal.encrypted = ({});
                        codeDialog.close();
                        if (gal.page === "video") gal.startCache();
                        else if (gal.page === "photos" || gal.page === "photo")
                            gal.fetchFiles(tid, gal.photos.map(function (x) { return x.original; }), false, null, "photos");
                        else if (gal.page === "dates") { gal.dayInfo = ({}); gal.loadDates(); }
                        else { gal.taskInfo = ({}); gal.loadTasks(); }
                    });
                }
            }
        }
    }
}
