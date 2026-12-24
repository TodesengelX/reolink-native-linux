import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Copies recordings from the device's disks to a USB device plugged into it.
// Wire side: Devices.videoExport / videoExportWatch (see BaichuanFeatures'
// Video Export notes).
AppDialog {
    id: dlg
    width: 560
    height: Math.min(720, (parent ? parent.height : 800) - 40)
    padding: 0
    closePolicy: Popup.CloseOnEscape

    property int deviceRow: -1
    property string storeKey: "" // Per device, for the task stats

    // ---- state ------------------------------------------------------------
    property bool loaded: false
    property bool loadFailed: false
    property var usbInfo: null        // {count, parts:[{partId,label,usedSize,totalSize,isFormatted}]}
    property var deviceList: []       // [{uid, deviceName}]
    property var backupState: null    // {isRunning,totalFiles,backedSuccFiles,errorCode,currentFile,countDown}
    property string pagePhase: "export" // usbSelection | export
    property int partIndex: 0
    property var filter: ({ devices: [], startDate: "", startTime: "", endDate: "", endTime: "" })
    property var searchResult: null   // {fileCount, dataSize, encrypted}
    property bool searching: false
    property bool searchFailed: false
    property var finishState: null    // xe: the finished task to report
    property bool userCancelled: false
    property int formattingIndex: -1
    property bool justFormatted: false // pe
    property var pending: ({})
    property int searchSeq: 0
    property int skippedFiles: 0
    property int encryptedFiles: 0
    property bool userSelectedEncrypted: false
    property var savedStrategy: null   // v: "force" | "skip"
    property var encryptChoice: null   // T: true encrypted, false decrypted
    property bool wasRunning: false    // D
    property int lastErrorCode: 0      // R
    property string lastFailedFile: "" // x
    property string toastText: ""

    Settings { id: statsStore; category: "videoExportTaskStats" }

    function openFor(row, key) {
        deviceRow = row;
        storeKey = key;
        loaded = false; loadFailed = false;
        usbInfo = null; deviceList = []; backupState = null;
        pagePhase = "export"; partIndex = 0;
        resetFilter();
        finishState = null; userCancelled = false; formattingIndex = -1; justFormatted = false;
        savedStrategy = null; encryptChoice = null; wasRunning = false; lastErrorCode = 0; lastFailedFile = "";
        open();
        reload(false);
    }
    onClosed: Devices.videoExportWatch(deviceRow, false)

    function toast(t) { toastText = t; toastTimer.restart(); }
    Timer { id: toastTimer; interval: 3000; onTriggered: dlg.toastText = "" }

    function resetFilter() {
        filter = { devices: [], startDate: "", startTime: "", endDate: "", endTime: "" };
        searchResult = null; searching = false; searchFailed = false;
    }

    // The three reads together; any failure fails the load.
    function reload(keepPhase) {
        pending = { usbInfo: undefined, devices: undefined, state: undefined, keepPhase: keepPhase };
        Devices.videoExport(deviceRow, "usbInfo");
        Devices.videoExport(deviceRow, "devices");
        Devices.videoExport(deviceRow, "state");
    }
    function finishLoad() {
        var p = pending;
        if (!p.usbInfo.ok || !p.devices.ok || !p.state.ok) {
            loaded = true; loadFailed = !p.keepPhase;
            return;
        }
        var usb = p.usbInfo.count !== undefined ? p.usbInfo : { count: 0, parts: [] };
        var st = p.state.isRunning !== undefined ? p.state
               : { isRunning: false, totalFiles: 0, backedSuccFiles: 0, errorCode: 0, currentFile: "", countDown: 0 };
        usbInfo = usb;
        deviceList = p.devices.deviceList || [];
        var unformatted = (usb.parts || []).some(function(x) { return !x.isFormatted; });
        var phase = (!unformatted && !(usb.count > 1)) || st.isRunning || st.totalFiles !== 0 ? "export" : "usbSelection";
        if (!p.keepPhase || !loaded) {
            pagePhase = phase;
            // A running or finished task keeps its counts.
            if (st.isRunning || st.totalFiles > 0) restoreStats(); else clearStats();
        }
        applyState(st);
        loaded = true; loadFailed = false;
    }

    // ---- task stats -------------------------------------------------------
    function saveStats() {
        statsStore.setValue(storeKey, JSON.stringify({ skippedFilesCount: skippedFiles, encryptedFilesCount: encryptedFiles,
                                                      isUserSelectedEncryptedExport: userSelectedEncrypted }));
    }
    function restoreStats() {
        try {
            var t = JSON.parse(statsStore.value(storeKey, ""));
            skippedFiles = t.skippedFilesCount; encryptedFiles = t.encryptedFilesCount;
            userSelectedEncrypted = t.isUserSelectedEncryptedExport;
        } catch (e) {}
    }
    function clearStats() {
        skippedFiles = 0; encryptedFiles = 0; userSelectedEncrypted = false;
        statsStore.setValue(storeKey, "");
    }
    function resetStats() { skippedFiles = 0; encryptedFiles = 0; userSelectedEncrypted = false; saveStats(); }

    // A new backup state: the page's effects (timer, finish screen, decrypt failures).
    function applyState(st) {
        var running = st.isRunning === true;
        if (!wasRunning && running) {
            savedStrategy = null; lastErrorCode = 0; lastFailedFile = "";
        }
        if (wasRunning && !running)
            encryptChoice = null;
        if (lastErrorCode === -12 && st.errorCode !== -12)
            lastFailedFile = "";
        wasRunning = running;
        backupState = st;
        if (running) {
            finishState = null;
            Devices.videoExportWatch(deviceRow, true);
        } else if (st.totalFiles > 0) {
            finishState = st;
        }
        handleDecryptFailure(st);
    }

    // A file that can't be decrypted pauses the export.
    function handleDecryptFailure(st) {
        var code = st.errorCode || 0;
        if (!st.isRunning || code !== -12 || (st.countDown || 0) <= 0) {
            lastErrorCode = code;
            return;
        }
        var file = st.currentFile || "unknown_file";
        if (lastErrorCode !== -12 || lastFailedFile !== file) {
            lastFailedFile = file;
            if (encryptChoice === true) {
                savedStrategy = "force"; encryptedFiles++; saveStats();
                resume("force", true);
            } else if (savedStrategy !== null) {
                if (savedStrategy === "force") encryptedFiles++; else skippedFiles++;
                saveStats();
                resume(savedStrategy, savedStrategy === "force");
            } else {
                decryptDialog.openFor(file, st.countDown);
            }
        }
        lastErrorCode = code;
    }
    function resume(strategy, toastOnFail) {
        Devices.videoExport(deviceRow, "resume", { strategy: strategy, toastOnFail: toastOnFail });
    }

    // ---- computed ---------------------------------------------------------
    readonly property var currentPart: usbInfo && usbInfo.count !== 0 && usbInfo.parts && usbInfo.parts[partIndex] ? usbInfo.parts[partIndex] : null
    readonly property bool multipleUsb: (usbInfo ? usbInfo.count : 0) > 1
    function partState(p) {
        if (!p) return "notDetected";
        return p.isFormatted ? (p.usedSize >= p.totalSize ? "diskFull" : "normal") : "unFormatted";
    }
    readonly property string usbState: !usbInfo || usbInfo.count === 0 || !usbInfo.parts ? "notDetected" : partState(currentPart)
    readonly property string exportStatus: !backupState ? "none"
        : backupState.isRunning ? "inProgress"
        : backupState.totalFiles > 0 ? (backupState.errorCode === -4 ? "failed" : "success") : "none"

    // ---- filters ----------------------------------------------------------
    function dateOf(s) { var m = /^(\d{4})\/(\d{1,2})\/(\d{1,2})$/.exec(s); return m ? { y: +m[1], mo: +m[2], d: +m[3] } : null; }
    function timeOf(s) { var m = /^(\d{1,2}):(\d{2})$/.exec(s); return m && +m[1] < 24 && +m[2] < 60 ? { h: +m[1], mi: +m[2] } : null; }
    function allSet(f) { return f.devices.length > 0 && f.startDate !== "" && f.startTime !== "" && f.endDate !== "" && f.endTime !== ""; }
    function firstMissing(f) {
        if (f.devices.length === 0) return "device";
        if (f.startDate === "") return qsTr("Start Date");
        if (f.startTime === "") return qsTr("Start Time");
        if (f.endDate === "") return qsTr("End Date");
        if (f.endTime === "") return qsTr("End Time");
        return null;
    }
    function dayNum(d) { return d.y * 10000 + d.mo * 100 + d.d; }
    function rangeValid(f) {
        var s = dateOf(f.startDate), e = dateOf(f.endDate);
        if (!s || !e) return true;
        if (dayNum(e) < dayNum(s)) return false;
        if (dayNum(e) === dayNum(s) && f.startTime !== "" && f.endTime !== "") {
            var a = timeOf(f.startTime), b = timeOf(f.endTime);
            if (b.h * 60 + b.mi <= a.h * 60 + a.mi) return false;
        }
        return true;
    }
    function merged(date, time) {
        var d = dateOf(date), t = timeOf(time);
        return { year: d.y, month: d.mo, day: d.d, hour: t.h, minute: t.mi, second: 0 };
    }
    function devicesArg(f) {
        return f.devices.map(function(i) { return { uid: deviceList[i] ? deviceList[i].uid : "", logicChnBitmap: 255 }; });
    }
    function setFilter(key, value) {
        var f = Object.assign({}, filter);
        f[key] = value;
        filter = f;
        if (allSet(f)) search(f);
        else { searchResult = null; searchFailed = false; }
    }
    function search(f) {
        if (!rangeValid(f)) return;
        searching = true; searchFailed = false;
        searchSeq++;
        Devices.videoExport(deviceRow, "search", { devices: devicesArg(f), startTime: merged(f.startDate, f.startTime),
                                                   endTime: merged(f.endDate, f.endTime), seq: searchSeq });
    }
    function formatFileSize(b) {
        if (b < 1024) return "0 KB";
        var units = ["KB", "MB", "GB", "TB"], v = b / 1024, i = 0;
        while (v >= 1024 && i < 3) { v /= 1024; i++; }
        return Math.round(100 * v) / 100 + " " + units[i];
    }
    function bytesToGB(b) { return b === 0 ? "0" : (b / 1073741824).toFixed(2); }

    function exportPressed() {
        if (exportStatus === "inProgress") { toast(qsTr("Another export is still running. Wait until it's done.")); return; }
        var missing = firstMissing(filter);
        if (missing === "device") { toast(qsTr("Please select at least one device.")); return; }
        if (missing !== null) { toast(qsTr("%1 is required.").arg(missing)); return; }
        if (!rangeValid(filter)) { toast(qsTr("The end date is earlier than the start date.")); return; }
        if (searching) { toast(qsTr("Adding up the file sizes…")); return; }
        if (searchFailed) { toast(qsTr("The export stopped because the file sizes couldn't be worked out.")); return; }
        if (!searchResult || searchResult.fileCount === 0 || searchResult.dataSize === 0) {
            toast(qsTr("Nothing fits these filters. Try others.")); return;
        }
        var part = usbInfo && usbInfo.parts ? usbInfo.parts[partIndex] : null;
        if (!part) { toast(qsTr("Operation failed. Please try again.")); return; }
        if (part.totalSize - part.usedSize < searchResult.dataSize) {
            toast(qsTr("The export stopped because the external storage is full.")); return;
        }
        userCancelled = false; finishState = null; resetStats();
        if (searchResult.encrypted === 1) encryptedDialog.open();
        else startBackup(false);
    }
    function startBackup(force) {
        var part = usbInfo.parts[partIndex];
        Devices.videoExport(deviceRow, "start", { partId: part.partId, devices: devicesArg(filter),
                                                  startTime: merged(filter.startDate, filter.startTime),
                                                  endTime: merged(filter.endDate, filter.endTime), force: force });
    }
    function finishPressed() {
        finishState = null;
        clearStats();
        close();
    }

    Connections {
        target: Devices
        function onVideoExportDone(row, action, result) {
            if (row !== dlg.deviceRow || !dlg.visible) return;
            if (action === "usbInfo" || action === "devices" || (action === "state" && dlg.pending.state === undefined)) {
                var p = Object.assign({}, dlg.pending);
                if (action === "usbInfo") p.usbInfo = result;
                else if (action === "devices") p.devices = result;
                else p.state = result;
                dlg.pending = p;
                if (p.usbInfo !== undefined && p.devices !== undefined && p.state !== undefined) {
                    dlg.pending = Object.assign({}, p, { state: null });
                    dlg.finishLoad();
                }
                return;
            }
            if (action === "state") {
                if (result.ok) dlg.applyState(result);
            } else if (action === "search") {
                if (result.ok) { dlg.searchResult = result; dlg.searchFailed = false; }
                else { dlg.searchResult = null; dlg.searchFailed = true; }
                dlg.searching = false;
            } else if (action === "start") {
                if (result.ok) Devices.videoExportWatch(dlg.deviceRow, true);
                else dlg.toast(qsTr("Operation failed. Please try again."));
            } else if (action === "cancel") {
                Devices.videoExportWatch(dlg.deviceRow, false);
                if (result.ok) Devices.videoExport(dlg.deviceRow, "state");
                else dlg.toast(qsTr("Operation failed. Please try again."));
            } else if (action === "resume") {
                if (!result.ok && dlg.savedStrategy !== "skip") dlg.toast(qsTr("Operation failed. Please try again."));
            } else if (action === "format") {
                var idx = dlg.formattingIndex;
                dlg.formattingIndex = -1;
                if (result.ok) {
                    dlg.justFormatted = true;
                    if (dlg.usbInfo && dlg.usbInfo.count === 1) dlg.pagePhase = "usbSelection";
                    dlg.reload(true);
                    dlg.toast(qsTr("Format succeeded."));
                } else {
                    dlg.toast(qsTr("Format failed."));
                }
            }
        }
    }

    header: RowLayout {
        spacing: 8
        Text {
            Layout.fillWidth: true
            text: qsTr("Export Recordings")
            color: Theme.text; font.pixelSize: 15; font.bold: true
            leftPadding: 18; topPadding: 16; bottomPadding: 8
        }
        Text {
            text: "✕"; color: Theme.textMuted; font.pixelSize: 16
            rightPadding: 18; topPadding: 12
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: dlg.close() }
        }
    }

    contentItem: Item {
        // ---- which screen (the page's render order) ----
        readonly property string screen: {
            if (!dlg.loaded) return "loading";
            if (dlg.deviceList.length === 0) return "noData";
            if (dlg.backupState && dlg.backupState.isRunning) return "progress";
            if (dlg.finishState) return "finish";
            if (dlg.exportStatus === "inProgress") return "progress";
            if (dlg.exportStatus === "success" || dlg.exportStatus === "failed") return "finishState";
            if (dlg.usbState === "notDetected") return "noUsb";
            if (dlg.pagePhase === "usbSelection" && dlg.usbInfo) return "usbSelection";
            return "export";
        }
        id: body

        Text {
            visible: body.screen === "loading" || body.screen === "noData"
            anchors.centerIn: parent
            text: body.screen === "loading" ? qsTr("Loading…") : qsTr("No recording info")
            color: Theme.textMuted; font.pixelSize: 14
        }

        // no USB device.
        Text {
            visible: body.screen === "noUsb"
            anchors.centerIn: parent
            width: parent.width - 60
            horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
            text: qsTr("There's no external storage plugged in.")
            color: Theme.text; font.pixelSize: 15
        }

        ColumnLayout {
            visible: body.screen === "progress"
            anchors.centerIn: parent
            width: parent.width - 80
            spacing: 14
            readonly property int done: dlg.backupState ? dlg.backupState.backedSuccFiles : 0
            readonly property int total: dlg.backupState ? dlg.backupState.totalFiles : 0
            Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("Exporting files, please wait."); color: Theme.text; font.pixelSize: 15 }
            ProgressBar { Layout.fillWidth: true; value: parent.total > 0 ? parent.done / parent.total : 0 }
            Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("Exported %1/%2").arg(parent.done).arg(parent.total); color: Theme.textMuted; font.pixelSize: 13 }
            ActionButton {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Cancel")
                onClicked: cancelDialog.open()
            }
        }

        ColumnLayout {
            id: finishView
            visible: body.screen === "finish" || body.screen === "finishState"
            anchors.centerIn: parent
            width: parent.width - 80
            spacing: 10
            readonly property var st: body.screen === "finish" ? dlg.finishState : dlg.backupState
            readonly property int backed: st ? st.backedSuccFiles : 0
            readonly property int total: st ? st.totalFiles : 0
            readonly property bool pulled: st ? st.errorCode === -4 : false
            readonly property int shown: dlg.skippedFiles > 0 ? Math.max(0, backed - dlg.skippedFiles) : backed
            readonly property string amount: qsTr("%1 files exported in total").arg(shown + "/" + total)
            readonly property bool encWarn: dlg.encryptedFiles > 0 && !dlg.userSelectedEncrypted
            Text { Layout.alignment: Qt.AlignHCenter; text: finishView.pulled ? "⚠" : "✔"
                   color: finishView.pulled ? Theme.danger : Theme.accent; font.pixelSize: 56 }
            Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("Export completed"); color: Theme.text; font.pixelSize: 16; font.bold: true }
            Text {
                Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                color: Theme.textMuted; font.pixelSize: 13
                text: dlg.userCancelled ? qsTr("Task canceled. %1/%2 files exported.").arg(finishView.shown).arg(finishView.total)
                    : finishView.pulled ? qsTr("The USB drive was unplugged, so the export stopped.") + "\n" + finishView.amount
                    : finishView.amount
            }
            Text {
                visible: dlg.skippedFiles > 0
                Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                color: Theme.danger; font.pixelSize: 13
                text: "⚠ " + qsTr("%1 files couldn't be decrypted, so they were left out.").arg(dlg.skippedFiles)
            }
            Text {
                visible: finishView.encWarn
                Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                color: Theme.danger; font.pixelSize: 13
                text: "⚠ " + qsTr("%1 files couldn't be decrypted, so they were exported still encrypted.").arg(dlg.encryptedFiles)
            }
            ActionButton { Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 10; text: qsTr("Done"); primary: true; onClicked: dlg.finishPressed() }
        }

        // pick / format the USB device.
        ScrollView {
            visible: body.screen === "usbSelection"
            anchors.fill: parent
            anchors.margins: 18
            contentWidth: availableWidth
            ColumnLayout {
                width: parent.width
                spacing: 10
                Text {
                    visible: dlg.multipleUsb
                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("Choose the USB drive for the recordings.")
                    color: Theme.text; font.pixelSize: 13
                }
                Repeater {
                    model: dlg.usbInfo && dlg.usbInfo.parts ? dlg.usbInfo.parts : []
                    UsbCard {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        part: modelData
                        partIndex: index
                        clickable: dlg.multipleUsb && modelData.isFormatted
                        onPicked: {
                            dlg.partIndex = index;
                            dlg.pagePhase = "export";
                            dlg.justFormatted = false;
                            dlg.resetFilter();
                        }
                    }
                }
                ActionButton {
                    visible: !dlg.multipleUsb && dlg.usbInfo && dlg.usbInfo.parts && dlg.usbInfo.parts.length === 1
                             && dlg.usbInfo.parts[0].isFormatted
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: 12
                    text: qsTr("Go to Export")
                    primary: true
                    onClicked: { dlg.justFormatted = false; dlg.pagePhase = "export"; }
                }
            }
        }

        // The export page: USB header, filters and result, Export.
        ColumnLayout {
            visible: body.screen === "export"
            anchors.fill: parent
            anchors.margins: 18
            spacing: 10
            Text { text: qsTr("Export to"); color: Theme.textMuted; font.pixelSize: 12 }
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    Text { text: dlg.currentPart && dlg.currentPart.label ? dlg.currentPart.label : "USB"
                           color: Theme.text; font.pixelSize: 14; elide: Text.ElideRight; Layout.fillWidth: true }
                    Text {
                        visible: dlg.usbState === "unFormatted"
                        Layout.fillWidth: true; wrapMode: Text.WordWrap
                        text: qsTr("The USB drive is faulty or has a format the device can't read. Formatting it may help, but erases everything on it. Format it?")
                        color: Theme.danger; font.pixelSize: 12
                    }
                    ProgressBar {
                        visible: dlg.usbState === "normal" || dlg.usbState === "diskFull"
                        Layout.fillWidth: true
                        value: dlg.currentPart && dlg.currentPart.totalSize > 0 ? dlg.currentPart.usedSize / dlg.currentPart.totalSize : 0
                    }
                    Text {
                        visible: dlg.usbState === "normal" || dlg.usbState === "diskFull"
                        text: dlg.currentPart ? qsTr("Space: %1GB/%2GB").arg(dlg.bytesToGB(dlg.currentPart.usedSize)).arg(dlg.bytesToGB(dlg.currentPart.totalSize)) : ""
                        color: dlg.usbState === "diskFull" ? Theme.danger : Theme.textMuted; font.pixelSize: 12
                    }
                }
                ActionButton {
                    visible: dlg.multipleUsb && (dlg.usbState === "normal" || dlg.usbState === "diskFull")
                    text: qsTr("Change")
                    onClicked: dlg.pagePhase = "usbSelection"
                }
            }

            ScrollView {
                visible: dlg.usbState === "normal"
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                ColumnLayout {
                    width: parent.width
                    spacing: 6
                    Text { Layout.topMargin: 8; text: qsTr("Filter"); color: Theme.textMuted; font.pixelSize: 12 }
                    // Device: the record device list with Select All.
                    Text {
                        text: qsTr("Device") + ": " + (dlg.filter.devices.length === 0 ? qsTr("Not Set")
                              : dlg.filter.devices.length + " " + qsTr("Device(s)"))
                        color: Theme.text; font.pixelSize: 13
                    }
                    AppCheckBox {
                        text: qsTr("Select All")
                        tristate: true
                        checkable: false
                        checkState: dlg.filter.devices.length === 0 ? Qt.Unchecked
                                  : dlg.filter.devices.length === dlg.deviceList.length ? Qt.Checked : Qt.PartiallyChecked
                        onClicked: {
                            var all = dlg.filter.devices.length === dlg.deviceList.length;
                            dlg.setFilter("devices", all ? [] : dlg.deviceList.map(function(d, i) { return i; }));
                        }
                    }
                    Repeater {
                        model: dlg.deviceList
                        AppCheckBox {
                            required property var modelData
                            required property int index
                            leftPadding: 24
                            text: modelData.deviceName || modelData.uid
                            checkable: false
                            checked: dlg.filter.devices.indexOf(index) >= 0
                            onClicked: {
                                var s = dlg.filter.devices.filter(function(i) { return i !== index; });
                                if (!checked) s.push(index);
                                s.sort(function(a, b) { return a - b; });
                                dlg.setFilter("devices", s);
                            }
                        }
                    }
                    FilterField { label: qsTr("Start Date"); key: "startDate"; placeholder: "YYYY/MM/DD"; isDate: true }
                    FilterField { label: qsTr("Start Time"); key: "startTime"; placeholder: "HH:mm"; dateKey: "startDate" }
                    FilterField { label: qsTr("End Date"); key: "endDate"; placeholder: "YYYY/MM/DD"; isDate: true }
                    FilterField { label: qsTr("End Time"); key: "endTime"; placeholder: "HH:mm"; dateKey: "endDate" }

                    // Result (shown once every filter is set).
                    RowLayout {
                        visible: dlg.allSet(dlg.filter)
                        Layout.topMargin: 10
                        spacing: 8
                        Text {
                            text: dlg.searchFailed ? qsTr("Result") + " " + qsTr("Calculation failed.")
                                : dlg.searching ? qsTr("Result") + " " + qsTr("Calculating...") : qsTr("Result")
                            color: dlg.searchFailed ? Theme.danger : Theme.textMuted; font.pixelSize: 12
                        }
                        Text {
                            visible: dlg.searchFailed
                            text: qsTr("Retry"); color: Theme.accent; font.pixelSize: 12
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: dlg.search(dlg.filter) }
                        }
                    }
                    Text {
                        visible: dlg.allSet(dlg.filter)
                        text: qsTr("Number of Files: %1").arg(dlg.searching || dlg.searchFailed ? "-" : String(dlg.searchResult ? dlg.searchResult.fileCount : 0))
                        color: Theme.text; font.pixelSize: 13
                    }
                    Text {
                        visible: dlg.allSet(dlg.filter)
                        text: qsTr("File size: %1").arg(dlg.searching || dlg.searchFailed ? "-" : dlg.formatFileSize(dlg.searchResult ? dlg.searchResult.dataSize : 0))
                        color: Theme.text; font.pixelSize: 13
                    }
                }
            }
            Item { visible: dlg.usbState !== "normal"; Layout.fillHeight: true }
            ActionButton {
                visible: dlg.usbState === "normal"
                Layout.fillWidth: true
                text: qsTr("Export")
                primary: true
                onClicked: dlg.exportPressed()
            }
        }

        Rectangle {
            visible: dlg.toastText.length > 0
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 70
            width: Math.min(parent.width - 40, toastLabel.implicitWidth + 28)
            height: toastLabel.implicitHeight + 16
            radius: 8
            color: Theme.surfaceAlt
            border.color: Theme.border
            Text { id: toastLabel; anchors.centerIn: parent; width: Math.min(implicitWidth, parent.parent.width - 68)
                   text: dlg.toastText; color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap }
        }
    }

    // A date (YYYY/MM/DD) or time (HH:mm) filter. A time needs its date
    // first.
    component FilterField: RowLayout {
        id: ff
        property string label
        property string key
        property string placeholder
        property bool isDate: false
        property string dateKey: ""
        Layout.fillWidth: true
        Text { text: ff.label; color: Theme.text; font.pixelSize: 13; Layout.preferredWidth: 110 }
        AppTextField {
            Layout.fillWidth: true
            placeholderText: ff.placeholder
            text: dlg.filter[ff.key]
            onEditingFinished: {
                var v = text.trim();
                if (v === dlg.filter[ff.key]) return;
                if (v !== "" && !(ff.isDate ? dlg.dateOf(v) : dlg.timeOf(v))) { text = dlg.filter[ff.key]; return; }
                if (!ff.isDate && dlg.filter[ff.dateKey] === "") {
                    dlg.toast(qsTr("The end date is earlier than the start date."));
                    text = dlg.filter[ff.key];
                    return;
                }
                if (!ff.isDate && v !== "") {
                    var t = dlg.timeOf(v);
                    v = (t.h < 10 ? "0" : "") + t.h + ":" + (t.mi < 10 ? "0" : "") + t.mi;
                }
                if (ff.isDate && v !== "") {
                    var d = dlg.dateOf(v);
                    v = d.y + "/" + (d.mo < 10 ? "0" : "") + d.mo + "/" + (d.d < 10 ? "0" : "") + d.d;
                }
                dlg.setFilter(ff.key, v);
            }
        }
    }

    // one USB partition.
    component UsbCard: Rectangle {
        id: uc
        property var part
        property int partIndex: 0
        property bool clickable: false
        signal picked()
        readonly property string st: dlg.partState(part)
        implicitHeight: ucCol.implicitHeight + 24
        radius: 8
        color: ucHover.hovered && clickable ? Theme.surfaceAlt : "transparent"
        border.color: Theme.border
        HoverHandler { id: ucHover; cursorShape: uc.clickable ? Qt.PointingHandCursor : Qt.ArrowCursor }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; enabled: uc.clickable; onTapped: uc.picked() }
        RowLayout {
            id: ucCol
            anchors.left: parent.left; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
            anchors.margins: 12
            spacing: 10
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4
                Text {
                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: uc.st === "unFormatted" ? qsTr("USB drive can't be read") : (uc.part.label || "USB")
                    color: Theme.text; font.pixelSize: 14
                }
                Text {
                    visible: uc.st === "unFormatted"
                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("Formatting it may help, but erases everything on it.")
                    color: Theme.textMuted; font.pixelSize: 12
                }
                ProgressBar {
                    visible: uc.st !== "unFormatted"
                    Layout.fillWidth: true
                    value: uc.part.totalSize > 0 ? uc.part.usedSize / uc.part.totalSize : 0
                }
                Text {
                    visible: uc.st !== "unFormatted"
                    text: qsTr("Space: %1GB/%2GB").arg(dlg.bytesToGB(uc.part.usedSize)).arg(dlg.bytesToGB(uc.part.totalSize))
                    color: uc.st === "diskFull" ? Theme.danger : Theme.textMuted; font.pixelSize: 12
                }
            }
            ActionButton {
                visible: uc.st === "unFormatted"
                enabled: dlg.formattingIndex !== uc.partIndex
                text: dlg.formattingIndex === uc.partIndex ? qsTr("Formatting...") : qsTr("Format")
                onClicked: { formatDialog.partIndex = uc.partIndex; formatDialog.partId = uc.part.partId; formatDialog.open(); }
            }
            Text { visible: uc.clickable; text: "›"; color: Theme.textMuted; font.pixelSize: 20 }
        }
    }

    ChoiceDialog {
        id: formatDialog
        property int partIndex: -1
        property int partId: 0
        title: qsTr("Format")
        message: qsTr("Formatting erases everything on the external storage. Go ahead?")
        choices: [qsTr("Confirm"), qsTr("Cancel")]
        onChosen: (i) => {
            if (i !== 0) return;
            dlg.formattingIndex = partIndex;
            Devices.videoExport(dlg.deviceRow, "format", { partId: partId });
        }
    }
    ChoiceDialog {
        id: cancelDialog
        title: qsTr("Cancel task")
        message: qsTr("Files that are already on the external storage stay there, and the rest isn't copied. Cancel the export?")
        choices: [qsTr("Confirm"), qsTr("Cancel")]
        onChosen: (i) => {
            if (i !== 0) return;
            dlg.userCancelled = true;
            Devices.videoExport(dlg.deviceRow, "cancel");
        }
    }
    // the search found encrypted files.
    ChoiceDialog {
        id: encryptedDialog
        title: qsTr("The file is encrypted.")
        message: qsTr("Some of these files are encrypted. Export them as they are, or decrypt them first?")
        choices: [qsTr("Export in encrypted format"), qsTr("Export after decryption"), qsTr("Cancel")]
        onChosen: (i) => {
            if (i === 0) {
                dlg.encryptChoice = true;
                dlg.userSelectedEncrypted = true; dlg.saveStats();
                dlg.startBackup(true);
            } else if (i === 1) {
                dlg.encryptChoice = false;
                dlg.startBackup(false);
            }
        }
    }
    // a file failed to decrypt; exported encrypted when the countdown ends.
    ChoiceDialog {
        id: decryptDialog
        property int count: 1
        function openFor(file, countDown) {
            title = qsTr("File") + ": " + file + " " + qsTr("Decryption failed");
            count = Math.max(1, countDown);
            open();
            countTimer.restart();
        }
        message: qsTr("You won't be asked again. This choice also counts the next time files can't be decrypted.")
        choices: [qsTr("Export in encrypted format") + " (" + count + "s)", qsTr("Skip")]
        closePolicy: Popup.NoAutoClose
        onClosed: countTimer.stop()
        onChosen: (i) => {
            countTimer.stop();
            if (i === 0) {
                dlg.savedStrategy = "force"; dlg.encryptedFiles++; dlg.saveStats();
                dlg.resume("force", true);
            } else {
                dlg.savedStrategy = "skip"; dlg.skippedFiles++; dlg.saveStats();
                dlg.resume("skip", false);
            }
        }
        Timer {
            id: countTimer
            interval: 1000; repeat: true
            onTriggered: {
                if (decryptDialog.count <= 1) { stop(); decryptDialog.choose(0); }
                else decryptDialog.count--;
            }
        }
    }

    // A dialog with vertical choice buttons.
    component ChoiceDialog: AppDialog {
        id: cd
        property string message
        property var choices: []
        signal chosen(int index)
        function choose(i) { close(); chosen(i); }
        width: 420
        header: Text {
            text: cd.title; color: Theme.text; font.pixelSize: 14; font.bold: true
            horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
            topPadding: 16; leftPadding: 16; rightPadding: 16
        }
        ColumnLayout {
            anchors.fill: parent
            spacing: 8
            Text {
                Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                text: cd.message; color: Theme.textMuted; font.pixelSize: 13
                Layout.bottomMargin: 8
            }
            Repeater {
                model: cd.choices
                ActionButton {
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    text: modelData
                    primary: index === 0
                    onClicked: cd.choose(index)
                }
            }
        }
    }
}
