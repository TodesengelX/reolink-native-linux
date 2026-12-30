import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "../pages/aisummary/AiSummary.js" as AS

// Smart Security Summary (entry "device_hub_events_reports" on the Hub / NVR
// profile, shown per by EventManager::summaryHosts). Routing: the storage not
// NORMAL (no disk = none, no formatted disk = not_format). Wire 757 ability
// lists alarmTypes, read when wire 750 boostAbility lists summaryReport ->
// AiSummary; Leaving the pages drops the picture cache. Our own layout: one
// dialog with a page stack.
AppDialog {
    id: dlg
    width: Math.min(760, (Overlay.overlay ? Overlay.overlay.width : 760) - 80)
    height: Math.min(820, (Overlay.overlay ? Overlay.overlay.height : 820) - 60)

    signal playRequested(var item)

    // Escape goes back a page first and closes only from the first page.
    closePolicy: stack.depth > 1 ? Popup.CloseOnPressOutside
                                 : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    keyCloses: true // from any page
    Shortcut {
        sequence: "Escape"
        enabled: dlg.opened && stack.depth > 1
        onActivated: stack.pop()
    }

    property var host: ({})
    property int row: -1
    property var ability: []
    property bool structured: false
    property var storageTypes: []
    property var images: ({})
    property string step: "idle"      // storage | ready
    property var detailQueue: []
    property bool detailBusy: false
    // Picture retries: key -> failures so far, key -> true once given up,
    // and the failed ones waiting out their delay [{detailId, targetId, due}].
    property var imageTries: ({})
    property var imageFailed: ({})
    property var retryWaiting: []
    property string detailKey: ""    // "detailId|targetId" of the picture fetch in flight
    // Weekly Insights' eventLogBrief request in flight, kept across page
    // and dialog reopens (WeeklyReport.load).
    property var briefPending: null
    // The desktop uses the system locale.
    readonly property int firstDay: (typeof systemFirstDayOfWeek !== "undefined"
                                     ? systemFirstDayOfWeek : Qt.locale().firstDayOfWeek) % 7
    readonly property int dateFormat: AS.dateFormatOf(Qt.locale())

    background: Rectangle { color: Theme.window; border.color: Theme.border; radius: Theme.radius }
    header: Item {
        implicitHeight: 48
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 12
            Text {
                visible: stack.depth > 1
                text: "‹"; color: Theme.text; font.pixelSize: 22
                TapHandler { onTapped: stack.pop() }
            }
            Text {
                Layout.fillWidth: true
                text: stack.currentItem && stack.currentItem.pageTitle !== undefined
                      ? stack.currentItem.pageTitle : qsTr("Smart Security Summary")
                color: Theme.text; font.pixelSize: 15; font.bold: true
                elide: Text.ElideRight
            }
            Text {
                text: dlg.host.name || ""
                color: Theme.textMuted; font.pixelSize: 12
            }
            Text {
                text: "✕"; color: Theme.textMuted; font.pixelSize: 14; leftPadding: 10
                TapHandler { onTapped: dlg.close() }
            }
        }
    }

    function openFor(h) {
        host = h;
        row = h.row;
        ability = [];
        structured = false;
        storageTypes = [];
        images = ({});
        detailQueue = [];
        detailBusy = false;
        detailKey = "";
        resetRetries();
        stack.clear();
        open();
        start();
    }
    // the support / structure come (EventManager asks 750 / 757 at the
    // gates); the page only needs the storage state.
    function start() {
        ability = host.ability || [];
        structured = host.structured === true;
        step = "storage";
        Devices.fetchFeature(row, "storage");
    }
    function route() {
        step = "ready";
        stack.clear();
        var disks = dlg.disks || [], any = disks.length > 0, formatted = false;
        for (var i = 0; i < disks.length; i++) if (disks[i].format) formatted = true;
        if (!any || !formatted) stack.push(storagePage, { dlg: dlg });
        else if (structured) stack.push(mainPage, { dlg: dlg });
        else stack.push(weeklyPage, { dlg: dlg });
    }
    property var disks: []

    function pushPage(comp, props) {
        var p = Object.assign({ dlg: dlg }, props || {});
        stack.push(comp, p);
    }
    function openPerson(entry, date) {
        stack.push(personPage, { dlg: dlg, entry: entry, date: date });
    }
    function playItem(item) { dlg.playRequested(item); }

    // Each cluster's first event's target picture, one at a time; a failed
    // one goes to the back of the queue.
    function fetchPictures(summary) {
        var q = detailQueue.slice(), queued = {};
        for (var j = 0; j < q.length; j++) queued[q[j].detailId + "|" + q[j].targetId] = true;
        for (var w = 0; w < retryWaiting.length; w++) queued[retryWaiting[w].detailId + "|" + retryWaiting[w].targetId] = true;
        for (var i = 0; i < summary.length; i++) {
            var e = summary[i], first = e.eventLogGroup.length ? e.eventLogGroup[0] : null;
            var target = first && first.trackInfo && first.trackInfo.targetId ? first.trackInfo.targetId : "";
            var key = e.detailId + "|" + target;
            if (images[key] || imageFailed[key] || queued[key] || !e.detailId) continue;
            queued[key] = true;
            q.push({ detailId: e.detailId, targetId: target });
        }
        detailQueue = q;
        pump();
    }

    // Deliberate deviation, which re-queues a failed picture at once and
    // without limit (over a session it keeps open): ours logs in again for
    // every try, so a failed one waits 2 s, 4 s, 8 s, 16 s before going back
    // on the queue, and after the 4th retry fails the cell shows "No picture"
    // instead of spinning for ever.
    readonly property int retryBaseMs: 2000
    readonly property int retryMax: 4
    function retryLater(detailId, targetId) {
        var key = detailId + "|" + targetId;
        var tries = (imageTries[key] || 0) + 1;
        var t = Object.assign({}, imageTries);
        t[key] = tries;
        imageTries = t;
        if (tries > retryMax) {
            var f = Object.assign({}, imageFailed);
            f[key] = true;
            imageFailed = f;
            return;
        }
        retryWaiting = retryWaiting.concat([{ detailId: detailId, targetId: targetId,
                                              due: Date.now() + retryBaseMs * Math.pow(2, tries - 1) }]);
        armRetry();
    }
    function armRetry() {
        if (retryWaiting.length === 0) { retryTimer.stop(); return; }
        var next = retryWaiting[0].due;
        for (var i = 1; i < retryWaiting.length; i++) next = Math.min(next, retryWaiting[i].due);
        retryTimer.interval = Math.max(1, next - Date.now());
        retryTimer.restart();
    }
    function resetRetries() {
        retryTimer.stop();
        retryWaiting = [];
        imageTries = ({});
        imageFailed = ({});
    }
    Timer {
        id: retryTimer
        repeat: false
        onTriggered: {
            var now = Date.now(), due = [], wait = [];
            for (var i = 0; i < dlg.retryWaiting.length; i++) {
                if (dlg.retryWaiting[i].due <= now) due.push(dlg.retryWaiting[i]);
                else wait.push(dlg.retryWaiting[i]);
            }
            dlg.retryWaiting = wait;
            dlg.detailQueue = dlg.detailQueue.concat(due.map(function (r) {
                return { detailId: r.detailId, targetId: r.targetId };
            }));
            dlg.armRetry();
            dlg.pump();
        }
    }
    function pump() {
        if (detailBusy || detailQueue.length === 0 || !visible) return;
        var q = detailQueue.slice(), next = q.shift();
        detailQueue = q;
        detailBusy = true;
        detailKey = next.detailId + "|" + next.targetId;
        Devices.fetchAiSummaryDetail(row, next.detailId, next.targetId);
    }

    Connections {
        target: Devices
        function onFeatureLoaded(r, name, value, supported) {
            if (r !== dlg.row || !dlg.visible) return;
            if (name === "storage" && dlg.step === "storage") {
                // an unread cfg reads as {hardDisk: []} (NONE). A
                // QVariantList from C++ arrives as a sequence object, not a
                // JS Array (Array.isArray is false), so test its length.
                var hd = supported && value.hardDisk ? value.hardDisk : null;
                var list = [];
                if (hd && hd.length !== undefined)
                    for (var i = 0; i < hd.length; i++) list.push(hd[i]);
                dlg.disks = list;
                dlg.storageTypes = supported && value.range && value.range.storageType ? value.range.storageType : [];
                dlg.route();
            }
        }
        function onAiSummaryDetailLoaded(hostId, detailId, targetId, d) {
            if (hostId !== dlg.host.hostId) return;
            // Only the reply to the fetch in flight counts: a late one from
            // before the dialog was reopened neither frees the queue nor
            // uses up a try.
            if (!dlg.detailBusy || detailId + "|" + targetId !== dlg.detailKey) return;
            dlg.detailBusy = false;
            if (!dlg.visible) return; // closed meanwhile: nothing to retry
            var key = detailId + "|" + targetId;
            if (d.ok) {
                var m = Object.assign({}, dlg.images);
                m[key] = "file://" + d.imagePath;
                dlg.images = m;
            } else {
                // a failed one goes back to the end of the queue, here after
                // a delay and a few tries (retryLater).
                dlg.retryLater(detailId, targetId);
            }
            // Next one from the event loop, not inside this reply: a host
            // that isn't up fails on the very call that asked.
            Qt.callLater(dlg.pump);
        }
    }

    onClosed: {
        stack.clear();
        step = "idle";
        detailQueue = [];
        resetRetries();
        if (host.hostId !== undefined) Devices.clearAiSummaryCache(host.hostId);
        images = ({});
    }

    Component { id: mainPage; AiSummaryMain {} }
    Component { id: weeklyPage; WeeklyReport {} }
    Component { id: storagePage; AiSummaryStorageException {} }
    Component { id: personPage; PersonEvents {} }

    StackView {
        id: stack
        anchors.fill: parent
        clip: true
    }
    Column {
        anchors.centerIn: parent
        spacing: 10
        visible: dlg.step !== "ready" && dlg.step !== "idle"
        BusyIndicatorRing { anchors.horizontalCenter: parent.horizontalCenter }
    }
}
