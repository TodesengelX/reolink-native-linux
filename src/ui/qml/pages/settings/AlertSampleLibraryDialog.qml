import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// - Filter bar: Marked / Unmarked chips (one at a time: statuses [falseAlarm]
//   / [unmarked]), Type and Device sheets (multi-select, Select All, Reset,
//   Done) over the overview's range types and devices. No device picked =
//   every overview device; none at all = empty.
// - Samples newest first, grouped by date (time's YYYY/MM/DD), loaded page by
//   page while scrolling (DeviceManager.fetchAiSamples).
// - "Sample limit reached ..." when the overview store is full; a failed
//   overview refresh offers Retry.
// - Selection mode (header icon; Select All / None; "Select (n)"): False
//   Alarm goes straight out, Real Alert and Delete confirm first. Toasts;
//   after any success: leave selection, reload, refresh the overview.
// - A failed first page checks the storage: no disk both formatted and
//   mounted -> abnormal storage text, else "Failed to load." with Retry.
// - Tapping a sample opens the detail (AlertSampleDetailDialog); closing it
//   reloads when samples were removed, and toasts "All sample events
//   reviewed" when it closed for having none left.
AppDialog {
    id: lib
    width: Math.min(1100, (Overlay.overlay ? Overlay.overlay.width : 1100) - 80)
    height: Math.min(860, (Overlay.overlay ? Overlay.overlay.height : 860) - 80)
    padding: Theme.spacing
    closePolicy: lib.busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    title: lib.selecting ? qsTr("Select (%1)").arg(lib.selectedIds.length) : qsTr("Sample Events")

    property int row: -1
    property var overview: null
    property var nameOf: function (chn) { return qsTr("Channel %1").arg(String(chn + 1).padStart(2, "0")); }
    property var typeLabel: function (t) { return t; }
    signal refreshOverview()
    signal toast(string message)

    property var filters: ({ markStatus: "", type: [], device: [] })
    property var samples: []
    property var images: ({})
    property bool finished: false
    property var totalCount: undefined
    property string state_: "loading"   // loading, ready, error, storage, checking
    property bool loadingMore: false
    property bool paginationFailed: false
    property bool overviewFailed: false
    property int reqId: 0
    property bool reqMore: false
    property bool selecting: false
    property var selectedIds: []
    property bool busy: false
    property string batchSource: ""     // "library" | "detail"
    property string pendingConfirm: ""

    readonly property bool hasFilter: lib.filters.markStatus !== "" || lib.filters.type.length > 0 || lib.filters.device.length > 0
    readonly property bool isFull: lib.overview !== null && lib.overview.storeMax > 0 && lib.overview.storeCurrent >= lib.overview.storeMax
    readonly property var deviceOptions: (lib.overview && lib.overview.devices ? lib.overview.devices : []).map(function (d) {
        return { id: String(d.chn), label: lib.nameOf(d.chn) };
    })
    readonly property var typeOptions: (lib.overview && lib.overview.types ? lib.overview.types : []).map(function (t) {
        return { id: t, label: lib.typeLabel(t) };
    })
    readonly property var groups: {
        var out = [], idx = {};
        for (var i = 0; i < lib.samples.length; ++i) {
            var s = lib.samples[i];
            var d = String(s.time || "").slice(0, 10).replace(/-/g, "/");
            if (idx[d] === undefined) { idx[d] = out.length; out.push({ date: d, samples: [] }); }
            out[idx[d]].samples.push(s);
        }
        return out;
    }

    function openLibrary() {
        lib.filters = { markStatus: "", type: [], device: [] };
        lib.selecting = false;
        lib.selectedIds = [];
        lib.images = ({});
        lib.overviewFailed = false;
        lib.open();
        lib.reload();
    }
    function queryFilter() {
        var q = {};
        // Every list sorted (types / statuses as text, channels as
        // numbers) before the query.
        if (lib.filters.markStatus !== "")
            q.statuses = [lib.filters.markStatus === "pending" ? "unmarked" : "falseAlarm"];
        if (lib.filters.type.length) q.types = lib.filters.type.slice().sort();
        if (lib.filters.device.length) q.chnbit = lib.filters.device.map(Number);
        else q.chnbit = (lib.overview && lib.overview.devices ? lib.overview.devices : []).map(function (d) { return d.chn; });
        q.chnbit.sort(function (a, b) { return a - b; });
        return q;
    }
    function fetch(more) {
        var q = lib.queryFilter();
        lib.reqId++;
        lib.reqMore = more;
        lib.paginationFailed = false;
        lib.loadingMore = more;
        if (!more) { lib.state_ = "loading"; lib.samples = []; lib.finished = false; lib.totalCount = undefined; }
        if (q.chnbit.length === 0) {
            lib.samples = []; lib.finished = true; lib.totalCount = 0; lib.state_ = "ready"; lib.loadingMore = false;
            return;
        }
        if (more && lib.samples.length) q.end = lib.samples[lib.samples.length - 1].time;
        Devices.fetchAiSamples(lib.row, q);
    }
    function reload() { lib.fetch(false); }
    function loadMore() {
        if (lib.state_ === "ready" && !lib.finished && !lib.loadingMore && !lib.busy)
            lib.fetch(true);
    }
    function retry() { lib.fetch(lib.samples.length > 0 && lib.state_ !== "storage"); }
    function wantImages(list) {
        var paths = [];
        var im = Object.assign({}, lib.images);
        for (var i = 0; i < list.length; ++i) {
            var p = list[i].path;
            if (p && im[p] === undefined) { im[p] = ""; paths.push(p); }
        }
        lib.images = im;
        if (paths.length) Devices.fetchAiSampleImages(lib.row, paths);
    }
    function retryImage(s) {
        var im = Object.assign({}, lib.images);
        delete im[s.path];
        lib.images = im;
        lib.wantImages([s]);
    }
    function sampleById(id) {
        for (var i = 0; i < lib.samples.length; ++i) if (lib.samples[i].id === id) return lib.samples[i];
        return null;
    }
    function toggle(id) {
        var a = lib.selectedIds.slice();
        var i = a.indexOf(id);
        if (i >= 0) a.splice(i, 1); else a.push(id);
        lib.selectedIds = a;
    }
    readonly property bool allSelected: lib.samples.length > 0 && lib.samples.every(function (s) { return lib.selectedIds.indexOf(s.id) >= 0; })
    function selectAll() { lib.selectedIds = lib.allSelected ? [] : lib.samples.map(function (s) { return s.id; }); }
    function setFilters(f) {
        if (lib.busy) return;
        if (lib.selecting) {
            var keep = lib.selectedIds.filter(function (id) {
                var s = lib.sampleById(id);
                if (!s) return false;
                if (f.markStatus !== "" && s.status !== (f.markStatus === "pending" ? "unmarked" : "falseAlarm")) return false;
                if (f.type.length && f.type.indexOf(s.type) < 0) return false;
                if (f.device.length && f.device.indexOf(String(s.chn)) < 0) return false;
                return true;
            });
            lib.selectedIds = keep;
        }
        lib.filters = f;
        lib.reload();
    }
    function applyBatch(op, succeeded) {
        var ok = {};
        succeeded.forEach(function (id) { ok[id] = true; });
        var st = lib.filters.markStatus === "" ? null : [lib.filters.markStatus === "pending" ? "unmarked" : "falseAlarm"];
        var keepFalse = op === "falseAlarm" && (!st || st.indexOf("falseAlarm") >= 0);
        var out = [];
        lib.samples.forEach(function (s) {
            if (!ok[s.id]) { out.push(s); return; }
            if (keepFalse) out.push(Object.assign({}, s, { status: "falseAlarm" }));
        });
        var removed = lib.samples.length - out.length;
        lib.samples = out;
        if (lib.totalCount !== undefined) lib.totalCount = Math.max(0, lib.totalCount - removed);
    }
    function submit(ids, op, source) {
        if (!ids.length || lib.busy) return;
        lib.busy = true;
        lib.batchSource = source;
        Devices.batchAiSamples(lib.row, ids, op);
    }
    function batchAction(op) {
        if (!lib.selectedIds.length || lib.busy) return;
        if (op === "falseAlarm") lib.submit(lib.selectedIds.slice(), op, "library");
        else { lib.pendingConfirm = op; confirmDlg.open(); }
    }

    onClosed: {
        lib.reqId++;
        detail.close();
        Devices.clearAiSampleImages(lib.row);
    }

    Connections {
        target: Devices
        function onAiSamplesLoaded(row, page) {
            if (row !== lib.row || !lib.visible) return;
            var more = lib.reqMore;
            lib.loadingMore = false;
            if (page.ok) {
                var have = {};
                lib.samples.forEach(function (s) { have[s.id] = true; });
                var fresh = (page.samples || []).filter(function (s) {
                    if (have[s.id]) return false;
                    have[s.id] = true;
                    return true;
                }).map(function (s) { return Object.assign({}, s, { deviceName: lib.nameOf(s.chn) }); });
                lib.samples = lib.samples.concat(fresh);
                // A page with nothing new can't move the end time on.
                lib.finished = page.finished === true || (more && fresh.length === 0);
                if (!more && page.count !== undefined && page.count >= 0) lib.totalCount = page.count;
                lib.state_ = "ready";
                lib.wantImages(fresh);
                detail.pageLoaded(fresh.map(function (s) { return s.id; }), !lib.finished);
            } else if (lib.samples.length) {
                // a toast; scrolling to the end again retries.
                lib.paginationFailed = true;
                lib.state_ = "ready";
                if (!detail.visible) lib.toast(qsTr("Failed to load."));
                detail.pageFailed();
            } else if (page.startStatus !== 200) {
                // Only a failed Start checks the disks.
                lib.state_ = "checking";
                Devices.fetchFeature(lib.row, "storage");
                detail.pageFailed();
            } else {
                lib.state_ = "error";
                detail.pageFailed();
            }
        }
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== lib.row || !lib.visible) return;
            if (name === "storage" && lib.state_ === "checking") {
                var disks = supported && value && Array.isArray(value.hardDisk) ? value.hardDisk : null;
                var usable = disks !== null && disks.some(function (d) { return d.format === true && d.mount === true; });
                lib.state_ = disks !== null && !usable ? "storage" : "error";
            }
        }
        function onAiSampleImageLoaded(row, boardPath, url) {
            if (row !== lib.row || !lib.visible) return;
            var im = Object.assign({}, lib.images);
            im[boardPath] = url === "" ? "error" : url;
            lib.images = im;
        }
        function onAiSampleBatchDone(row, op, res) {
            if (row !== lib.row || !lib.busy) return;
            lib.busy = false;
            var ok = res.succeeded || [], bad = res.failed || [], unres = res.unresolved || [];
            if (ok.length) {
                lib.applyBatch(op, ok);
                lib.refreshOverview();
            }
            if (lib.batchSource === "detail") { detail.submitted(op, ok, unres.length + bad.length); return; }
            var msg = "";
            if (ok.length) {
                var texts = {
                    falseAlarm: [qsTr("%1 samples marked as false alarms"), qsTr("Marked as false alarms: %1. Not marked: %2. Try those again.")],
                    trueAlarm: [qsTr("%1 Sample Events marked as real alerts"), qsTr("Marked as real alerts: %1. Not marked: %2. Try those again.")],
                    "delete": [qsTr("%1 samples deleted"), qsTr("Deleted: %1. Not deleted: %2. Try those again.")]
                }[op];
                msg = bad.length ? texts[1].arg(ok.length).arg(bad.length) : texts[0].arg(ok.length);
            }
            if (unres.length)
                msg = msg ? msg + "；" + qsTr("Operation failed. Please try again.") : qsTr("Operation failed. Please try again.");
            else if (!msg)
                msg = qsTr("Operation failed. Please try again.");
            lib.toast(msg);
            if (ok.length) {
                lib.selecting = false;
                lib.selectedIds = [];
                lib.reload();
            }
        }
    }

    header: RowLayout {
        spacing: Theme.spacing
        Item { Layout.preferredWidth: Theme.spacing }
        Label {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            text: lib.title
            font.pixelSize: 18
            font.bold: true
            color: Theme.text
        }
        ActionButton {
            Layout.topMargin: Theme.spacing
            visible: lib.selecting
            flat: true
            enabled: !lib.busy && lib.state_ === "ready" && lib.samples.length > 0
            text: lib.allSelected ? qsTr("Select none") : qsTr("Select All")
            onClicked: lib.selectAll()
        }
        ActionButton {
            Layout.topMargin: Theme.spacing
            flat: true
            enabled: !lib.busy && (lib.selecting || (lib.state_ === "ready" && lib.samples.length > 0))
            text: lib.selecting ? qsTr("Cancel") : qsTr("Select")
            onClicked: {
                if (lib.selecting) { lib.selecting = false; lib.selectedIds = []; lib.reload(); }
                else { lib.selecting = true; lib.selectedIds = []; }
            }
        }
        ActionButton {
            Layout.topMargin: Theme.spacing
            Layout.rightMargin: Theme.spacing
            flat: true
            enabled: !lib.busy
            text: qsTr("Close")
            onClicked: lib.close()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        // Hides it while loading or failed without a filter.
        RowLayout {
            visible: lib.hasFilter || lib.state_ === "ready"
            spacing: Theme.spacing / 2
            ActionButton {
                checkable: true
                checked: lib.filters.markStatus === "pending"
                text: qsTr("Unmarked")
                onClicked: lib.setFilters(Object.assign({}, lib.filters, { markStatus: lib.filters.markStatus === "pending" ? "" : "pending" }))
            }
            ActionButton {
                checkable: true
                checked: lib.filters.markStatus === "marked"
                text: qsTr("Marked")
                onClicked: lib.setFilters(Object.assign({}, lib.filters, { markStatus: lib.filters.markStatus === "marked" ? "" : "marked" }))
            }
            ActionButton {
                text: lib.filters.type.length ? qsTr("Type (%1)").arg(lib.filters.type.length) : qsTr("Type")
                primary: lib.filters.type.length > 0
                onClicked: sheet.openFor("type")
            }
            ActionButton {
                text: lib.filters.device.length ? qsTr("Device (%1)").arg(lib.filters.device.length) : qsTr("Device")
                primary: lib.filters.device.length > 0
                onClicked: sheet.openFor("device")
            }
            Item { Layout.fillWidth: true }
        }

        Rectangle {
            Layout.fillWidth: true
            visible: lib.isFull && lib.state_ !== "storage"
            color: Theme.surfaceAlt
            radius: 4
            implicitHeight: fullText.implicitHeight + 12
            Text {
                id: fullText
                anchors.fill: parent; anchors.margins: 6
                wrapMode: Text.WordWrap
                text: qsTr("The sample list is full. Delete some to add more.")
                color: Theme.dangerText
            }
        }
        RowLayout {
            visible: lib.overviewFailed && lib.state_ === "ready"
            Text { text: qsTr("Failed to load."); color: Theme.textMuted }
            ActionButton { text: qsTr("Retry"); onClicked: lib.refreshOverview() }
        }

        // Loading / error / empty states.
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: lib.state_ !== "ready" || lib.samples.length === 0
            Item { Layout.fillHeight: true }
            BusyIndicator {
                Layout.alignment: Qt.AlignHCenter
                visible: lib.state_ === "loading" || lib.state_ === "checking"
                running: visible
            }
            Text {
                Layout.alignment: Qt.AlignHCenter
                Layout.maximumWidth: 480
                wrapMode: Text.WordWrap
                horizontalAlignment: Text.AlignHCenter
                color: Theme.textMuted
                text: lib.state_ === "storage" ? qsTr("The storage can't be read. Turn the device off, then look at its hard drive or SD card.")
                    : lib.state_ === "error" ? qsTr("Failed to load.")
                    : lib.state_ === "ready" ? (lib.hasFilter ? qsTr("Nothing fits these filters.") : qsTr("No Sample Events added"))
                    : ""
            }
            ActionButton {
                Layout.alignment: Qt.AlignHCenter
                visible: lib.state_ === "error" || lib.state_ === "storage"
                text: qsTr("Retry")
                onClicked: lib.retry()
            }
            Item { Layout.fillHeight: true }
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: lib.state_ === "ready" && lib.samples.length > 0
            clip: true
            spacing: Theme.spacing
            model: lib.groups
            readonly property int cols: Math.max(2, Math.floor(width / 200))
            readonly property real cardW: (width - (cols - 1) * 8) / cols
            onAtYEndChanged: if (atYEnd && !lib.paginationFailed) lib.loadMore()
            onCountChanged: if (atYEnd && !lib.paginationFailed) Qt.callLater(lib.loadMore)
            onMovementEnded: if (atYEnd) lib.loadMore()
            ScrollBar.vertical: ScrollBar {}
            delegate: Column {
                id: grp
                required property var modelData
                width: list.width
                spacing: 6
                Text { text: grp.modelData.date; color: Theme.text; font.bold: true }
                Flow {
                    width: parent.width
                    spacing: 8
                    Repeater {
                        model: grp.modelData.samples
                        delegate: AlertSampleCard {
                            required property var modelData
                            width: list.cardW
                            height: list.cardW * 9 / 16
                            sample: modelData
                            imageUrl: lib.images[modelData.path] !== undefined ? lib.images[modelData.path] : ""
                            typeLabel: lib.typeLabel(modelData.type)
                            selected: lib.selecting ? lib.selectedIds.indexOf(modelData.id) >= 0 : undefined
                            onPressed: {
                                if (lib.busy) return;
                                if (lib.selecting) lib.toggle(modelData.id);
                                else detail.openAt(modelData.id, lib.samples.map(function (s) { return s.id; }),
                                                   lib.filters.markStatus === "pending");
                            }
                            onRetry: lib.retryImage(modelData)
                        }
                    }
                }
            }
            footer: Item {
                width: list.width
                height: 40
                Text {
                    anchors.centerIn: parent
                    visible: lib.loadingMore
                    text: qsTr("Loading...")
                    color: Theme.textMuted
                }
            }
        }

        RowLayout {
            visible: lib.selecting
            Layout.alignment: Qt.AlignHCenter
            spacing: Theme.spacing * 2
            ActionButton {
                text: qsTr("False Alarm")
                enabled: lib.selectedIds.length > 0 && !lib.busy
                onClicked: lib.batchAction("falseAlarm")
            }
            ActionButton {
                text: qsTr("Real Alert")
                enabled: lib.selectedIds.length > 0 && !lib.busy
                onClicked: lib.batchAction("trueAlarm")
            }
            ActionButton {
                text: qsTr("Delete")
                danger: true
                enabled: lib.selectedIds.length > 0 && !lib.busy
                onClicked: lib.batchAction("delete")
            }
        }
    }

    BusyIndicator {
        anchors.centerIn: parent
        visible: lib.busy && lib.batchSource === "library"
        running: visible
    }

    AppDialog {
        id: confirmDlg
        width: 420
        readonly property bool del: lib.pendingConfirm === "delete"
        title: confirmDlg.del ? qsTr("Delete %1 Sample Events?").arg(lib.selectedIds.length)
                              : qsTr("Were these %1 events real alerts?").arg(lib.selectedIds.length)
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            color: Theme.text
            text: confirmDlg.del ? qsTr("These events will be gone from %1 for good.").arg(qsTr("Sample Events"))
                                 : qsTr("They leave %1 for good. Only continue if every selected event was a real alert.").arg(qsTr("Sample Events"))
        }
        footer: DialogButtonBox {
            buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
            ActionButton { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
            ActionButton { text: confirmDlg.del ? qsTr("Delete") : qsTr("Confirm"); DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole }
        }
        onAccepted: lib.submit(lib.selectedIds.slice(), lib.pendingConfirm, "library")
    }

    Popup {
        id: sheet
        // Return presses Done.
        Shortcut {
            sequences: ["Return", "Enter"]
            autoRepeat: false
            enabled: sheet.opened
            onActivated: sheetDoneBtn.clicked()
        }
        Shortcut {
            sequences: [StandardKey.Close]
            enabled: sheet.opened
            onActivated: sheet.close()
        }
        modal: true
        anchors.centerIn: Overlay.overlay
        width: 360
        padding: Theme.spacing
        property string kind: "type"
        property var draft: []
        readonly property var options: sheet.kind === "type" ? lib.typeOptions : lib.deviceOptions
        function openFor(k) {
            sheet.kind = k;
            sheet.draft = (k === "type" ? lib.filters.type : lib.filters.device).slice();
            sheet.open();
        }
        ColumnLayout {
            width: parent.width
            Label { text: sheet.kind === "type" ? qsTr("Type") : qsTr("Device"); font.bold: true; color: Theme.text }
            // "Choose All", checked when anything is picked, partly checked
            // when only some are.
            AppCheckBox {
                text: qsTr("Choose All")
                tristate: true
                checkState: sheet.draft.length === 0 ? Qt.Unchecked
                          : sheet.draft.length === sheet.options.length ? Qt.Checked : Qt.PartiallyChecked
                nextCheckState: function () { return checkState === Qt.Checked ? Qt.Unchecked : Qt.Checked; }
                onClicked: sheet.draft = sheet.draft.length === sheet.options.length ? [] : sheet.options.map(function (o) { return o.id; })
            }
            Repeater {
                model: sheet.options
                delegate: AppCheckBox {
                    required property var modelData
                    text: modelData.label
                    checked: sheet.draft.indexOf(modelData.id) >= 0
                    onClicked: {
                        var a = sheet.draft.slice();
                        var i = a.indexOf(modelData.id);
                        if (i >= 0) a.splice(i, 1); else a.push(modelData.id);
                        sheet.draft = a;
                    }
                }
            }
            RowLayout {
                // Reset applies at once (sheet stays open); Done applies only
                // a change.
                ActionButton {
                    text: qsTr("Reset")
                    onClicked: {
                        sheet.draft = [];
                        if (lib.filters[sheet.kind].length) {
                            var f = Object.assign({}, lib.filters);
                            f[sheet.kind] = [];
                            lib.setFilters(f);
                        }
                    }
                }
                Item { Layout.fillWidth: true }
                ActionButton {
                    id: sheetDoneBtn
                    text: qsTr("Done")
                    primary: true
                    onClicked: {
                        var cur = lib.filters[sheet.kind].slice().sort().join("\n");
                        sheet.close();
                        if (sheet.draft.slice().sort().join("\n") === cur) return;
                        var f = Object.assign({}, lib.filters);
                        f[sheet.kind] = sheet.draft.slice();
                        lib.setFilters(f);
                    }
                }
            }
        }
    }

    AlertSampleDetailDialog {
        id: detail
        library: lib
        onClosedWith: (allDone, removed) => {
            if (allDone || removed) lib.reload();
            if (allDone) lib.toast(qsTr("All sample events reviewed"));
        }
    }
}
