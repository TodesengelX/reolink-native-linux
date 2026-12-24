import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Set Time (hour / minute), the days (none = only once), Action (Turn on /
// Turn off Light), Delete when editing. Valid true, dayMap in Sunday-first
// order, time = today at the picked hour:minute (seconds 0), moved to
// tomorrow when it has passed and no day is picked, timeStamp = now. V2
// (supportScheduleModeV2): writeItem({op add|modify...item}); delete = {op
// delete, index: list position...item} (the item's own device index wins).
// Otherwise writeList(the list with the item put back in time order: before
// the first entry at or after its minute of day). The dialog closes only once
// the page reports the write succeeded.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    width: Math.min(460, (Overlay.overlay ? Overlay.overlay.width : 460) - 80)
    closePolicy: Popup.CloseOnEscape

    property var schedules: []
    property bool v2: false
    property int index: -1
    property var base: ({})
    property int days: 0 // bit 0 Sunday
    property bool action: true
    property bool busy: false
    readonly property var dayKeys: ["sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"]
    readonly property var dayNames: [qsTr("Sun."), qsTr("Mon."), qsTr("Tue."), qsTr("Wed."), qsTr("Thu."), qsTr("Fri."), qsTr("Sat.")]
    signal writeItem(var item)
    signal writeList(var list)

    title: dlg.index >= 0 ? qsTr("Edit Schedule") : qsTr("New Schedule")

    function openFor(i) {
        index = i;
        var now = new Date();
        base = i >= 0 ? JSON.parse(JSON.stringify(schedules[i]))
                      : { "valid": true, "action": true, "dayMap": [],
                          "time": { "year": now.getFullYear(), "month": now.getMonth() + 1, "day": now.getDate(),
                                    "hour": now.getHours(), "min": now.getMinutes(), "second": now.getSeconds() } };
        var d = 0;
        (base.dayMap || []).forEach((k) => { var b = dayKeys.indexOf(k); if (b >= 0) d |= 1 << b; });
        days = d;
        action = base.action !== false;
        hh.value = base.time.hour;
        mm.value = base.time.min;
        open();
    }
    function buildItem() {
        var e = JSON.parse(JSON.stringify(base));
        e.valid = true;
        e.action = dlg.action;
        e.dayMap = dayKeys.filter((k, b) => (dlg.days & (1 << b)) !== 0);
        delete e.days;
        // A switch time that has passed today and does not repeat is for tomorrow.
        var now = new Date();
        var t = new Date(now.getFullYear(), now.getMonth(), now.getDate(), hh.value, mm.value);
        if (now > t && e.dayMap.length === 0)
            t.setDate(t.getDate() + 1);
        e.time = { "year": t.getFullYear(), "month": t.getMonth() + 1, "day": t.getDate(),
                   "hour": t.getHours(), "min": t.getMinutes(), "second": t.getSeconds() };
        e.timeStamp = Math.floor(now.getTime() / 1000);
        return e;
    }
    function save() {
        var e = buildItem();
        if (v2) {
            e.op = index >= 0 ? "modify" : "add";
            busy = true;
            writeItem(e);
        } else {
            var minuteOf = function(s) { return 60 * s.time.hour + s.time.min; };
            var l = [e].concat(schedules.filter((s, i) => i !== index));
            l.sort((a, b) => minuteOf(a) - minuteOf(b));
            busy = true;
            writeList(l);
        }
    }
    // The page reports the write: close on success, stay with the edits on
    // failure (the page toasts).
    function writeDone(ok) {
        busy = false;
        if (ok) close();
    }
    function remove() {
        if (v2) {
            writeItem(Object.assign({ "op": "delete", "index": index }, base));
        } else {
            var l = JSON.parse(JSON.stringify(schedules));
            l.splice(index, 1);
            writeList(l);
        }
        busy = true;
    }

    component Hm: AppSpinBox {
        editable: true
        textFromValue: (v) => ("0" + v).slice(-2)
        valueFromText: (t) => parseInt(t)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        Text { text: qsTr("Set Time"); color: Theme.textMuted; font.pixelSize: 12 }
        RowLayout {
            Hm { id: hh; from: 0; to: 23 }
            Text { text: ":"; color: Theme.text }
            Hm { id: mm; from: 0; to: 59 }
        }
        Flow {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: 7
                ActionButton {
                    required property int index
                    text: dlg.dayNames[index]
                    primary: (dlg.days & (1 << index)) !== 0
                    onClicked: dlg.days ^= (1 << index)
                }
            }
        }
        Text {
            text: dlg.days === 0 ? qsTr("Only Once") : ""
            visible: text !== ""
            color: Theme.textMuted; font.pixelSize: 12
        }
        Text { text: qsTr("Action"); color: Theme.textMuted; font.pixelSize: 12 }
        AppRadio { text: qsTr("Turn on Light"); checked: dlg.action; onClicked: dlg.action = true }
        AppRadio { text: qsTr("Turn off Light"); checked: !dlg.action; onClicked: dlg.action = false }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            ActionButton {
                visible: dlg.index >= 0
                text: qsTr("Delete")
                danger: true
                enabled: !dlg.busy
                onClicked: dlg.remove()
            }
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
            ActionButton { id: defaultBtn; text: qsTr("Save"); primary: true; enabled: !dlg.busy; onClicked: dlg.save() }
        }
    }
}
