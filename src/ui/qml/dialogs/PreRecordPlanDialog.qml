import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The long-run pre-record's Schedule page.
// - Starts from preRecord.value: mode (default alwaysOn) and planTime without
//   the entries whose planType is ''.
// - Modes from range.mode ("planTime"]): Always On / Custom. Custom lists the
//   entries: a switch (turning the last one off toasts "No custom schedule
//   enabled."), the title Daily or the picked weekdays (WEEKDAY index 0 =
//   Sunday), "HH:mm - HH:mm". Adding is refused past 21 entries; with none
//   the empty state offers New Schedule. Overlapping entries (an end before
//   its start running into the next day) show a note.
// - The editor: Start time / End time, Repeat from range.planTime.planType
//   (daily, weekly), weekly with the weekday row (the last picked day can't
//   be unpicked); a new entry is daily, all seven days, 00:00-23:59, on, and
//   goes to the front (unshift); an existing one can be deleted.
// - Save is disabled while unchanged; Custom with no entries asks "No enabled
//   schedule. Do you want to save?" first. The caller writes {mode, planTime}
//   through the battery-mode check as 'preRecordPlan'.
AppDialog {
    id: dlg
    form: true
    width: Math.min(600, (Overlay.overlay ? Overlay.overlay.width : 600) - 80)
    height: Math.min(640, (Overlay.overlay ? Overlay.overlay.height : 640) - 60)
    title: qsTr("Schedule")
    header: Text {
        text: dlg.editing ? (dlg.editIndex < dlg.plans.length ? qsTr("Edit Schedule") : qsTr("New Schedule")) : dlg.title
        color: Theme.text; font.pixelSize: 14; font.bold: true
        topPadding: 16; leftPadding: 16; rightPadding: 16
    }

    signal saved(string mode, var planTime)
    signal toast(string text)

    property string mode: "alwaysOn"
    property var plans: []
    property string startMode: "alwaysOn"
    property string startJson: "[]"
    property var modes: ["alwaysOn", "planTime"]
    property var planTypes: ["daily", "weekly"]
    readonly property var weekdays: [qsTr("Sun"), qsTr("Mon"), qsTr("Tue"), qsTr("Wed"), qsTr("Thu"), qsTr("Fri"), qsTr("Sat")]
    // Editor state: editIndex == plans.length is a new entry.
    property bool editing: false
    property int editIndex: 0
    property string eType: "daily"
    property var eWeek: [true, true, true, true, true, true, true]
    property int eSh: 0
    property int eSm: 0
    property int eEh: 23
    property int eEm: 59

    readonly property bool unchanged: mode === startMode && JSON.stringify(plans) === startJson

    function openFor(value) {
        var v = value || ({});
        mode = v.mode === "planTime" ? "planTime" : "alwaysOn";
        plans = JSON.parse(JSON.stringify((v.planTime || []).filter(function(e) {
            return (e.planType || "") !== "";
        })));
        startMode = mode;
        startJson = JSON.stringify(plans);
        editing = false;
        open();
    }
    function two(n) { return (n < 10 ? "0" : "") + n; }
    function hm(t) { return two(t.hour) + ":" + two(t.minute); }
    function picked(week) {
        var out = [];
        for (var i = 0; i < (week || []).length; i++)
            if (week[i]) out.push(i);
        return out;
    }
    function titleOf(e) {
        if (e.planType === "daily")
            return qsTr("Daily");
        var p = picked(e.weekTable);
        if (p.length === 7)
            return qsTr("Daily");
        return p.map(function(i) { return dlg.weekdays[i]; }).join(", ");
    }
    // Entries sharing a weekday whose spans overlap; an end before its start
    // runs into the next day.
    function overlap(list) {
        var days = list.map(function(e) { return picked(e.weekTable); }), idx = [];
        for (var i = 0; i < days.length; i++)
            for (var j = i + 1; j < days.length; j++)
                if (days[i].some(function(d) { return days[j].indexOf(d) >= 0; })) {
                    if (idx.indexOf(i) < 0) idx.push(i);
                    if (idx.indexOf(j) < 0) idx.push(j);
                }
        var spans = idx.map(function(k) {
            var s = list[k].startTime.hour * 60 + list[k].startTime.minute;
            var e = list[k].endTime.hour * 60 + list[k].endTime.minute;
            if (e < s) e += 1440;
            return { s: s, e: e };
        });
        for (var a = 0; a < spans.length; a++)
            for (var b = a + 1; b < spans.length; b++)
                if (!(spans[b].s >= spans[a].e || spans[b].e <= spans[a].s))
                    return true;
        return false;
    }
    function edit(i) {
        if (i === undefined && plans.length >= 21) {
            dlg.toast(qsTr("There's room for %1 schedules.").arg(21));
            return;
        }
        editIndex = i === undefined ? plans.length : i;
        var e = editIndex < plans.length ? plans[editIndex] : null;
        eType = e ? e.planType || "daily" : "daily";
        eWeek = e ? (e.weekTable || []).slice() : [true, true, true, true, true, true, true];
        eSh = e ? e.startTime.hour : 0;
        eSm = e ? e.startTime.minute : 0;
        eEh = e ? e.endTime.hour : 23;
        eEm = e ? e.endTime.minute : 59;
        editing = true;
    }
    function editDone() {
        var l = plans.slice(), entry = { "weekTable": eWeek, "startTime": { "hour": eSh, "minute": eSm },
                                         "endTime": { "hour": eEh, "minute": eEm }, "planType": eType };
        if (editIndex < l.length) {
            l[editIndex] = Object.assign({}, l[editIndex], entry);
        } else {
            entry.enable = true;
            l.unshift(entry);
        }
        plans = l;
        editing = false;
    }
    function editDelete() {
        var l = plans.slice();
        l.splice(editIndex, 1);
        plans = l;
        editing = false;
    }
    function toggleDay(d) {
        var p = picked(eWeek);
        if (p.length === 1 && p[0] === d)
            return;
        var w = eWeek.slice();
        w[d] = !w[d];
        eWeek = w;
    }
    function setEnable(i, on) {
        var l = plans.slice();
        l[i] = Object.assign({}, l[i], { "enable": on });
        if (l.filter(function(e) { return e.enable; }).length === 0)
            dlg.toast(qsTr("No custom schedule enabled."));
        plans = l;
    }
    function save() {
        if (mode === "planTime" && plans.length === 0) {
            emptyAsk.open();
            return;
        }
        doSave();
    }
    function doSave() {
        dlg.saved(mode, plans);
        dlg.close();
    }

    component TimeEdit: RowLayout {
        id: te
        property string label
        property int hour
        property int minute
        signal changed(int h, int m)
        spacing: 6
        Text { text: te.label; color: Theme.text; font.pixelSize: 13; Layout.preferredWidth: 110 }
        AppSpinBox { from: 0; to: 23; value: te.hour; editable: true
                  textFromValue: function(v) { return dlg.two(v); }
                  onValueModified: te.changed(value, te.minute) }
        Text { text: ":"; color: Theme.text }
        AppSpinBox { from: 0; to: 59; value: te.minute; editable: true
                  textFromValue: function(v) { return dlg.two(v); }
                  onValueModified: te.changed(te.hour, value) }
    }

    ConfirmDialog {
        id: emptyAsk
        title: qsTr("Schedule")
        message: qsTr("All schedules are off. Save anyway?")
        confirmLabel: qsTr("Save")
        onConfirmed: dlg.doSave()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        // ---- List view ----
        ColumnLayout {
            visible: !dlg.editing
            Layout.fillWidth: true
            spacing: 4
            Repeater {
                model: dlg.modes
                AppRadio {
                    required property string modelData
                    text: modelData === "alwaysOn" ? qsTr("Always On") : qsTr("Custom")
                    checked: dlg.mode === modelData
                    onClicked: dlg.mode = modelData
                }
            }
        }
        ColumnLayout {
            visible: !dlg.editing && dlg.mode === "planTime" && dlg.plans.length === 0
            Layout.fillWidth: true
            Layout.topMargin: 24
            spacing: 12
            Text { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                   text: qsTr("There's no schedule of your own yet, so nothing is recorded ahead of events.")
                   color: Theme.textMuted; font.pixelSize: 13 }
            ActionButton { Layout.alignment: Qt.AlignHCenter; text: qsTr("New Schedule"); onClicked: dlg.edit() }
        }
        RowLayout {
            visible: !dlg.editing && dlg.mode === "planTime" && dlg.plans.length > 0
            Layout.fillWidth: true
            Text { text: qsTr("Custom"); color: Theme.textMuted; font.pixelSize: 12; Layout.fillWidth: true }
            ActionButton { text: qsTr("+ New Schedule"); onClicked: dlg.edit() }
        }
        ScrollView {
            visible: !dlg.editing && dlg.mode === "planTime" && dlg.plans.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            ColumnLayout {
                width: parent.width
                spacing: 6
                Repeater {
                    model: dlg.plans
                    Rectangle {
                        id: ent
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        implicitHeight: entRow.implicitHeight + 16
                        radius: Theme.radius
                        color: Theme.paneBackground
                        border.color: Theme.border
                        RowLayout {
                            id: entRow
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 8
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text { text: dlg.titleOf(ent.modelData); color: Theme.text; font.pixelSize: 13 }
                                Text { text: dlg.hm(ent.modelData.startTime) + " - " + dlg.hm(ent.modelData.endTime)
                                       color: Theme.textMuted; font.pixelSize: 12 }
                            }
                            ActionButton { text: qsTr("Edit…"); onClicked: dlg.edit(ent.index) }
                            ToggleSwitch {
                                checked: ent.modelData.enable === true
                                accessibleName: dlg.titleOf(ent.modelData)
                                onToggled: (on) => dlg.setEnable(ent.index, on)
                            }
                        }
                    }
                }
                Text {
                    visible: dlg.overlap(dlg.plans)
                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                    text: qsTr("Where schedules overlap, pre-recording simply goes on.")
                    color: Theme.dangerText; font.pixelSize: 12
                }
            }
        }
        Item { visible: !dlg.editing && !(dlg.mode === "planTime" && dlg.plans.length > 0); Layout.fillHeight: true }

        // ---- Editor ----
        ColumnLayout {
            visible: dlg.editing
            Layout.fillWidth: true
            spacing: 8
            TimeEdit { label: qsTr("Start time"); hour: dlg.eSh; minute: dlg.eSm
                       onChanged: (h, m) => { dlg.eSh = h; dlg.eSm = m; } }
            TimeEdit { label: qsTr("End time"); hour: dlg.eEh; minute: dlg.eEm
                       onChanged: (h, m) => { dlg.eEh = h; dlg.eEm = m; } }
            Text { text: qsTr("Repeat"); color: Theme.textMuted; font.pixelSize: 12; Layout.topMargin: 6 }
            Repeater {
                model: dlg.planTypes
                AppRadio {
                    required property string modelData
                    text: modelData === "daily" ? qsTr("Daily") : qsTr("Weekly")
                    checked: dlg.eType === modelData
                    onClicked: dlg.eType = modelData
                }
            }
            Flow {
                visible: dlg.eType === "weekly"
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: 7
                    Rectangle {
                        id: day
                        required property int index
                        readonly property bool on: dlg.eWeek[index] === true
                        width: 52; height: 30; radius: 15
                        color: on ? Theme.accent : Theme.paneBackground
                        border.color: on ? Theme.accent : Theme.border
                        Text { anchors.centerIn: parent; text: dlg.weekdays[day.index]
                               color: day.on ? Theme.window : Theme.text; font.pixelSize: 12 }
                        Accessible.role: Accessible.CheckBox
                        Accessible.name: dlg.weekdays[day.index]
                        Accessible.checked: day.on
                        TapHandler { onTapped: dlg.toggleDay(day.index) }
                    }
                }
            }
            ActionButton {
                visible: dlg.editIndex < dlg.plans.length
                Layout.topMargin: 8
                text: qsTr("Delete schedule")
                onClicked: dlg.editDelete()
            }
        }
        Item { visible: dlg.editing; Layout.fillHeight: true }

        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Cancel"); onClicked: dlg.editing ? dlg.editing = false : dlg.close() }
            ActionButton {
                text: dlg.editing ? qsTr("Done") : qsTr("Save")
                enabled: dlg.editing || !dlg.unchanged
                onClicked: dlg.editing ? dlg.editDone() : dlg.save()
            }
        }
    }
}
