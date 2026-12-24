import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// "New Automation" / "Edit".
//  * If: the camera; Detection (multi-select of the camera's linkage alarm
//    types, "Detection Type", "Unset" when none) and Schedule.
//  * Then: the IoT device. Editing first reads the device's bind info (393)
//    for its action abilities ("Failed to load, please Retry." on failure).
//    Actions: Spotlight -> Action "Turn on light <d>" / "Turn off light",
//    Siren -> Siren Sound, each with a delete button; "No actions" when none.
//    Add Spotlight when light.supportDuration and no light yet ({state true,
//    duration 15, type alwaysOn}); Add Siren when bell.supportAudioId and no
//    siren yet ({audioId 0, state true, type times, times 1}).
//  * Save is off with no detection type, with neither a light state nor a
//    siren audio, or (editing) when nothing changed. New: 391 IOTBind on the
//    camera with the device's login, then 395 (channelBits 1, op ADD); an
//    edit: 395 op MODIFY; then 394 again. A failure toasts "Operation failed.
//    Please try again.".
//  * Delete action (editing): confirm, read 394, 395 op DELETE; when that was
//    the device's last action, 392 IOTUnbind both ways (errors only logged);
//    read 394, toast "Deleted.".
AppDialog {
    id: dlg
    defaultButton: saveBtn
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 560) - 80)
    height: Math.min(implicitHeight, (Overlay.overlay ? Overlay.overlay.height : 800) - 80)
    closePolicy: Popup.CloseOnEscape
    title: dlg.isEdit ? qsTr("Edit") : qsTr("New Automation")

    property string camName: ""
    property var alarmTypes: []
    property var labelOf: ({})
    property var order: []
    property var files: []
    property var bindRange: ({})
    property var action: null
    property string origin: ""
    property bool isEdit: false
    property int iotRow: -1
    property string loadState: ""   // "", "loading", "failed"
    property string busyOp: ""      // bind, set, delRead, delete, unbind
    property int delCount: 0
    signal done()

    readonly property var content: dlg.action && dlg.action.content ? dlg.action.content : ({})
    readonly property var lightRange: dlg.bindRange && dlg.bindRange.light ? dlg.bindRange.light : ({})
    readonly property var bellRange: dlg.bindRange && dlg.bindRange.bell ? dlg.bindRange.bell : ({})
    readonly property bool hasLight: dlg.content.light !== undefined && dlg.content.light.state !== undefined
    readonly property bool hasBell: dlg.content.bell !== undefined && dlg.content.bell.audioId !== undefined
    readonly property bool canAddLight: dlg.lightRange.supportDuration === true && !dlg.hasLight
    readonly property bool canAddBell: dlg.bellRange.supportAudioId === true && !dlg.hasBell
    readonly property bool canSave: {
        if (!dlg.action || dlg.busyOp !== "") return false;
        if ((dlg.action.alarmType || []).length === 0) return false;
        var c = dlg.content;
        if ((c.bell === undefined || c.bell.audioId === undefined) && (c.light === undefined || c.light.state === undefined))
            return false;
        return !dlg.isEdit || JSON.stringify(dlg.action) !== dlg.origin;
    }

    function copy(o) { return JSON.parse(JSON.stringify(o)); }
    function setAction(a) { dlg.action = a; }
    function withContent(c) { var a = dlg.copy(dlg.action); a.content = c; dlg.action = a; }
    function rowOfUid(uid) {
        for (var r = 0; r < Devices.count; ++r)
            if (Devices.cameraInfo(r).uid === uid && uid !== "") return r;
        return -1;
    }

    function openNew(info, range) {
        dlg.isEdit = false;
        dlg.iotRow = info.row;
        dlg.bindRange = range || ({});
        dlg.loadState = "";
        dlg.busyOp = "";
        dlg.action = { "op": "add", "content": {}, "timeTable": "1".repeat(168), "alarmType": [],
                       "uid": info.uid, "deviceType": "floodlight", "deviceName": info.name };
        dlg.origin = JSON.stringify(dlg.action);
        open();
    }
    function openEdit(a, files) {
        dlg.isEdit = true;
        var x = dlg.copy(a);
        x.op = "modify";
        dlg.action = x;
        dlg.origin = JSON.stringify(x);
        dlg.files = files || [];
        dlg.bindRange = ({});
        dlg.busyOp = "";
        dlg.iotRow = dlg.rowOfUid(a.uid);
        open();
        dlg.load();
    }
    // The device's 393 only (the siren file names come from the list already
    // read).
    function load() {
        if (dlg.iotRow < 0) {
            dlg.loadState = "failed";
            return;
        }
        dlg.loadState = "loading";
        Devices.fetchFeature(dlg.iotRow, "iotBindInfo");
    }
    function save() {
        if (!dlg.isEdit) {
            dlg.busyOp = "bind";
            Devices.iotLinkBind(page.deviceRow, dlg.iotRow, true);
        } else {
            dlg.writeAction(dlg.action.op);
        }
    }
    function writeAction(op) {
        dlg.busyOp = op === "delete" ? "delete" : "set";
        var a = dlg.copy(dlg.action);
        a.channelBits = op === "delete" ? a.channelBits : 1;
        a.op = op;
        Devices.writeFeature(page.deviceRow, "iotActionSet", a);
    }
    function fail() {
        dlg.busyOp = "";
        page.toastRequested(qsTr("Operation failed. Please try again."));
    }

    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (dlg.loadState === "loading" && row === dlg.iotRow) {
                if (name === "iotBindInfo") {
                    if (!supported || !value) { dlg.loadState = "failed"; return; }
                    dlg.bindRange = value.range || ({});
                    dlg.loadState = "";
                }
                return;
            }
            if (row !== page.deviceRow || name !== "iotAction") return;
            if (dlg.busyOp === "delRead") {
                if (!supported || !value) { dlg.fail(); return; }
                var uid = dlg.action.uid;
                dlg.delCount = (value.actionList || []).filter(function(x) { return x.uid === uid; }).length;
                dlg.writeAction("delete");
            }
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || dlg.busyOp === "") return;
            if (command === "action:iotBind" && dlg.busyOp === "bind") {
                if (ok) dlg.writeAction("add");
                else dlg.fail();
            } else if (command === "feature:iotActionSet" && dlg.busyOp === "set") {
                if (!ok) { dlg.fail(); return; }
                dlg.busyOp = "";
                dlg.done();
                dlg.close();
            } else if (command === "feature:iotActionSet" && dlg.busyOp === "delete") {
                if (!ok) { dlg.fail(); return; }
                if (dlg.delCount === 1 && dlg.iotRow >= 0) {
                    dlg.busyOp = "unbind";
                    Devices.iotLinkBind(page.deviceRow, dlg.iotRow, false);
                } else {
                    dlg.deleted();
                }
            } else if (command === "action:iotUnbind" && dlg.busyOp === "unbind") {
                dlg.deleted(); // Errors only logged
            }
        }
    }
    function deleted() {
        dlg.busyOp = "";
        page.toastRequested(qsTr("Deleted."));
        dlg.done();
        dlg.close();
    }

    ConfirmDialog {
        id: delConfirm
        title: qsTr("Delete")
        message: qsTr("Delete this action?")
        confirmLabel: qsTr("Delete")
        onConfirmed: {
            dlg.busyOp = "delRead";
            Devices.fetchFeature(page.deviceRow, "iotAction");
        }
    }
    AlarmScheduleDialog {
        id: schedule
        onSaveRequested: (writes, synced) => {
            if (writes.length === 0) return;
            var t = writes[0].timeTable.filter(e => e.type === "timer");
            if (t.length === 0) return;
            var a = dlg.copy(dlg.action);
            a.timeTable = t[0].valueTable;
            dlg.action = a;
        }
    }
    // Turn on light (with Light-on Duration) / Turn off light.
    AppDialog {
        id: lightDlg
        defaultButton: pickDoneBtn
        width: Math.min(420, (Overlay.overlay ? Overlay.overlay.width : 420) - 80)
        title: qsTr("Spotlight")
        property var initState: undefined
        property var initDuration: undefined
        property bool on: true
        property int duration: 15
        readonly property var durations: [15, 30, 45, 60, 120, 300, 600, 900]
        function openFor(light) {
            initState = light ? light.state : undefined;
            initDuration = light ? light.duration : undefined;
            on = initState === undefined || initState === true;
            duration = initDuration !== undefined ? initDuration : 15;
            open();
        }
        // L: !state && off || (state || state undefined) && on && same
        // duration.
        readonly property bool unchanged: (!lightDlg.initState && !lightDlg.on)
            || ((lightDlg.initState === undefined || lightDlg.initState === true) && lightDlg.on
                && lightDlg.duration === lightDlg.initDuration)
        contentItem: ColumnLayout {
            spacing: 4
            AppRadio {
                text: qsTr("Turn on light")
                checked: lightDlg.on
                onClicked: lightDlg.on = true
            }
            AppRadio {
                text: qsTr("Turn off light")
                checked: !lightDlg.on
                onClicked: lightDlg.on = false
            }
            Text {
                Layout.leftMargin: 32
                text: qsTr("Turn the light off even if another action turned it on")
                color: Theme.textMuted; font.pixelSize: 12
            }
            Text {
                visible: lightDlg.on
                Layout.topMargin: Theme.spacing
                text: qsTr("Light-on Duration")
                color: Theme.textMuted; font.pixelSize: 12
            }
            Repeater {
                model: lightDlg.on ? lightDlg.durations : []
                AppRadio {
                    required property int modelData
                    text: page.humanizeSeconds(modelData)
                    checked: lightDlg.duration === modelData
                    onClicked: lightDlg.duration = modelData
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: Theme.spacing
                Item { Layout.fillWidth: true }
                ActionButton { text: qsTr("Cancel"); onClicked: lightDlg.close() }
                ActionButton {
                    id: pickDoneBtn
                    text: qsTr("Done"); primary: true
                    enabled: !lightDlg.unchanged
                    onClicked: {
                        var c = dlg.copy(dlg.content);
                        var l = c.light || {};
                        l.state = lightDlg.on;
                        l.duration = lightDlg.duration;
                        c.light = l;
                        dlg.withContent(c);
                        lightDlg.close();
                    }
                }
            }
        }
    }
    // Ringtone over the IoT device's audio files; no local copy is kept, so no
    // preview.
    AppDialog {
        id: audioDlg
        defaultButton: pick2DoneBtn
        width: Math.min(420, (Overlay.overlay ? Overlay.overlay.width : 420) - 80)
        title: qsTr("Siren Sound")
        property int initial: 0
        property int picked: 0
        function openFor(id) { initial = id; picked = id; open(); }
        contentItem: ColumnLayout {
            spacing: 4
            Text { text: qsTr("Ringtone"); color: Theme.textMuted; font.pixelSize: 12 }
            Repeater {
                model: dlg.files
                AppRadio {
                    required property var modelData
                    text: modelData.fileName
                    checked: audioDlg.picked === modelData.id
                    onClicked: audioDlg.picked = modelData.id
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: Theme.spacing
                Item { Layout.fillWidth: true }
                ActionButton { text: qsTr("Cancel"); onClicked: audioDlg.close() }
                ActionButton {
                    id: pick2DoneBtn
                    text: qsTr("Done"); primary: true
                    enabled: audioDlg.picked !== audioDlg.initial
                    onClicked: {
                        var c = dlg.copy(dlg.content);
                        var b = c.bell || {};
                        b.state = true;
                        b.audioId = audioDlg.picked;
                        c.bell = b;
                        dlg.withContent(c);
                        audioDlg.close();
                    }
                }
            }
        }
    }

    contentItem: Flickable {
        implicitHeight: col.implicitHeight
        contentHeight: col.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        ColumnLayout {
            id: col
            width: parent.width
            spacing: Theme.spacing

            Text { text: qsTr("If"); color: Theme.accent; font.pixelSize: 13; font.bold: true }
            Text { text: dlg.camName; color: Theme.text; font.pixelSize: 14; font.bold: true }
            Text { text: qsTr("Detection"); color: Theme.textMuted; font.pixelSize: 12 }
            Text {
                visible: dlg.alarmTypes.length > 0
                text: qsTr("Detection Type"); color: Theme.textMuted; font.pixelSize: 11
            }
            Flow {
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: dlg.alarmTypes
                    AppCheckBox {
                        required property string modelData
                        text: dlg.labelOf[modelData] || modelData
                        checked: dlg.action !== null && (dlg.action.alarmType || []).indexOf(modelData) >= 0
                        onClicked: {
                            var a = dlg.copy(dlg.action);
                            var l = (a.alarmType || []).filter(function(t) { return t !== modelData; });
                            if (checked) l.push(modelData);
                            l.sort(function(x, y) { return dlg.order.indexOf(x) - dlg.order.indexOf(y); });
                            a.alarmType = l;
                            dlg.action = a;
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text { text: qsTr("Schedule"); color: Theme.text; font.pixelSize: 13 }
                    // The 7 x 24 table.
                    Grid {
                        columns: 24
                        spacing: 1
                        Repeater {
                            model: 168
                            Rectangle {
                                required property int index
                                width: 8; height: 6
                                color: dlg.action !== null && String(dlg.action.timeTable).charAt(index) === "1"
                                       ? Theme.accent : Theme.surfaceAlt
                            }
                        }
                    }
                }
                ActionButton {
                    text: qsTr("Edit")
                    onClicked: schedule.openFor(page.deviceRow, [{ "type": "timer", "valueTable": dlg.action.timeTable }], [],
                                                qsTr("When this device may detect things and set off other actions."),
                                                { "title": qsTr("Schedule") })
                }
            }

            Text { Layout.topMargin: Theme.spacing; text: qsTr("Then"); color: Theme.accent; font.pixelSize: 13; font.bold: true }
            Text { text: dlg.action ? dlg.action.deviceName : ""; color: Theme.text; font.pixelSize: 14; font.bold: true }
            BusyIndicator {
                visible: dlg.loadState === "loading"; running: visible
                implicitWidth: 24; implicitHeight: 24
            }
            RowLayout {
                visible: dlg.loadState === "failed"
                Text { text: qsTr("Failed to load, please %1.").arg(qsTr("Retry")); color: Theme.textMuted; font.pixelSize: 13 }
                ActionButton { text: qsTr("Retry"); onClicked: dlg.load() }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing
                // Content rows (hidden while an edit's 393 loads or failed):
                // light with 'duration', bell with a number audioId.
                RowLayout {
                    visible: dlg.loadState === "" && dlg.content.light !== undefined && dlg.content.light.duration !== undefined
                    Layout.fillWidth: true
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text { text: qsTr("Spotlight"); color: Theme.text; font.pixelSize: 13; font.bold: true }
                        Text {
                            readonly property var l: dlg.content.light || ({})
                            text: qsTr("Action") + ": " + (l.state ? qsTr("Turn on light") + " " + page.humanizeSeconds(l.duration !== undefined ? l.duration : 15)
                                                                   : qsTr("Turn off light"))
                            color: Theme.textMuted; font.pixelSize: 12
                        }
                    }
                    ActionButton { text: qsTr("Edit"); onClicked: lightDlg.openFor(dlg.content.light) }
                    ActionButton {
                        text: qsTr("Delete"); danger: true
                        onClicked: { var c = dlg.copy(dlg.content); delete c.light; dlg.withContent(c); }
                    }
                }
                RowLayout {
                    visible: dlg.loadState === "" && dlg.content.bell !== undefined && typeof dlg.content.bell.audioId === "number"
                    Layout.fillWidth: true
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text { text: qsTr("Siren"); color: Theme.text; font.pixelSize: 13; font.bold: true }
                        Text {
                            readonly property var b: dlg.content.bell || ({})
                            readonly property var f: dlg.files.filter(function(x) { return x.id === b.audioId; })
                            text: qsTr("Siren Sound") + ": " + (b.state && f.length > 0 ? f[0].fileName : "")
                            color: Theme.textMuted; font.pixelSize: 12
                        }
                    }
                    ActionButton {
                        text: qsTr("Edit")
                        onClicked: audioDlg.openFor(dlg.content.bell && dlg.content.bell.audioId !== undefined ? dlg.content.bell.audioId : 0)
                    }
                    ActionButton {
                        text: qsTr("Delete"); danger: true
                        onClicked: { var c = dlg.copy(dlg.content); delete c.bell; dlg.withContent(c); }
                    }
                }
                // A = light.state set, p = bell.audioId set.
                Text {
                    visible: !dlg.hasLight && !dlg.hasBell
                    text: qsTr("No actions"); color: Theme.textMuted; font.pixelSize: 13
                }
                Text {
                    visible: dlg.canAddLight || dlg.canAddBell
                    text: qsTr("Action(s)"); color: Theme.textMuted; font.pixelSize: 12
                }
                RowLayout {
                    ActionButton {
                        visible: dlg.canAddLight
                        text: qsTr("Spotlight")
                        onClicked: {
                            var c = dlg.copy(dlg.content);
                            c.light = { "state": true, "duration": 15, "type": "alwaysOn" };
                            dlg.withContent(c);
                        }
                    }
                    ActionButton {
                        visible: dlg.canAddBell
                        text: qsTr("Siren")
                        onClicked: {
                            var c = dlg.copy(dlg.content);
                            c.bell = { "audioId": 0, "state": true, "type": "times", "times": 1 };
                            dlg.withContent(c);
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: Theme.spacing
                ActionButton {
                    visible: dlg.isEdit
                    text: qsTr("Delete action")
                    danger: true
                    enabled: dlg.busyOp === ""
                    onClicked: delConfirm.open()
                }
                Item { Layout.fillWidth: true }
                BusyIndicator { running: dlg.busyOp !== ""; visible: running; implicitWidth: 24; implicitHeight: 24 }
                ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
                ActionButton { id: saveBtn; text: qsTr("Save"); primary: true; enabled: dlg.canSave; onClicked: dlg.save() }
            }
        }
    }
}
