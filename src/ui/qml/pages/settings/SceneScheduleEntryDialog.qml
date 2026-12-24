import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "SceneSchedule.js" as Sched

// Add or edit one V2 schedule entry. New: every day, 09:00-18:00, the first
// schedulable scene (else id 2). Scenes: all but Disarmed. Start / End (an
// end of 00:00 is 24:00; an end before the start runs into the next day,
// "Next Day"). Repeat Daily or Weekly (switching to Weekly starts from Sunday
// alone). Editing: Save stays off until something changed; Delete drops the
// entry. Cancel with changes asks first.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    width: Math.min(520, (Overlay.overlay ? Overlay.overlay.width : 520) - 80)
    closePolicy: Popup.NoAutoClose

    property var sec: null
    property int editIndex: -1
    property var start: null           // N: the entry as opened
    property var draft: null           // L
    property string repeat: "everyday" // z
    readonly property var scenes: sec ? sec.allScenes.filter(function(s) { return s.name !== "disarm"; }) : []
    readonly property var weekNow: repeat === "everyday" ? Sched.WEEKS : (draft ? draft.week : [])
    readonly property bool changed: draft !== null && start !== null
        && (draft.sceneId !== start.sceneId || draft.startMinute !== start.startMinute
            || draft.endMinute !== start.endMinute || JSON.stringify(weekNow) !== JSON.stringify(start.week))
    // WEEKDAY: untranslated three-letter names.
    readonly property var dayLabels: ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"]

    function openFor(section, index, entry) {
        sec = section;
        editIndex = index;
        var first = scenes.length > 0 ? scenes[0].sceneId : 2;
        start = entry ? { "week": entry.week.slice(), "startMinute": entry.startMinute, "endMinute": entry.endMinute,
                          "sceneId": entry.sceneId }
                      : { "week": Sched.WEEKS.slice(), "startMinute": 540, "endMinute": 1080, "sceneId": first };
        draft = Object.assign({}, start, { "week": start.week.slice() });
        repeat = start.week.length === 7 ? "everyday" : "everyweek";
        title = index < 0 ? qsTr("Add Schedule") : qsTr("Edit Schedule");
        sh.value = Math.floor(draft.startMinute / 60); sm.value = draft.startMinute % 60;
        eh.value = draft.endMinute === 1440 ? 0 : Math.floor(draft.endMinute / 60);
        em.value = draft.endMinute === 1440 ? 0 : draft.endMinute % 60;
        open();
    }
    function sceneLabel(id) {
        for (var i = 0; i < scenes.length; ++i)
            if (scenes[i].sceneId === id) return sec.sceneName(scenes[i].name);
        return String(id);
    }
    function setStart() { draft = Object.assign({}, draft, { "startMinute": sh.value * 60 + sm.value }); }
    // 00:00 as an end is 24:00.
    function setEnd() {
        var m = eh.value * 60 + em.value;
        draft = Object.assign({}, draft, { "endMinute": m === 0 ? 1440 : m });
    }
    function toggleDay(d) {
        var on = draft.week.indexOf(d) >= 0;
        var w = on ? draft.week.filter(function(x) { return x !== d; })
                   : Sched.WEEKS.filter(function(x) { return draft.week.concat([d]).indexOf(x) >= 0; });
        draft = Object.assign({}, draft, { "week": w });
    }
    function save() {
        var cur = sec.entries;
        var res = Sched.prepare(cur, Object.assign({}, draft, { "week": weekNow.slice() }),
                                editIndex >= 0 ? editIndex : undefined, sec.maxEntry, sec.minInterval);
        if (!res.success) {
            var why = { "intervalTooShort": qsTr("Not saved: leave 10 minutes or more between two times."),
                        "coverageIntervalTooShort": qsTr("Not saved: move the time by 10 minutes or more."),
                        "invalidEntry": qsTr("Not saved: another schedule already covers part of this time."),
                        "entryLimit": qsTr("Not saved: another schedule already covers part of this time.") };
            page.toastRequested(why[res.reason]);
            return;
        }
        if (res.hasConflict) {
            ask.payload = { "entries": res.entries };
            ask.title = qsTr("This replaces the schedule you have now. Go ahead?");
            ask.message = "";
            ask.confirmLabel = qsTr("Confirm");
            ask.calm = true;
            ask.notice = false;
            ask.open();
        } else {
            commit(res.entries, qsTr("Saved. Click \"Schedule\" to turn it on."));
        }
    }
    function commit(list, toast) {
        sec.saveSchedule(list, toast, function() { dlg.close(); });
    }

    ConfirmDialog {
        id: ask
        onConfirmed: (payload) => {
            if (payload === "quit")
                dlg.close();
            else if (payload === "delete")
                dlg.commit(dlg.sec.entries.filter(function(e, i) { return i !== dlg.editIndex; }), qsTr("Deleted successfully."));
            else if (payload && payload.entries)
                dlg.commit(payload.entries, qsTr("Saved. Click \"Schedule\" to turn it on."));
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Scenes"); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
            AppComboBox {
                Layout.preferredWidth: 200
                model: dlg.scenes.map(function(s) { return dlg.sec.sceneName(s.name); })
                currentIndex: {
                    if (!dlg.draft) return -1;
                    for (var i = 0; i < dlg.scenes.length; ++i)
                        if (dlg.scenes[i].sceneId === dlg.draft.sceneId) return i;
                    return -1;
                }
                displayText: dlg.draft ? dlg.sceneLabel(dlg.draft.sceneId) : ""
                onActivated: (i) => dlg.draft = Object.assign({}, dlg.draft, { "sceneId": dlg.scenes[i].sceneId })
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Start Time"); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
            AppSpinBox { id: sh; from: 0; to: 23; editable: true; textFromValue: (v) => ("0" + v).slice(-2); onValueModified: dlg.setStart() }
            Text { text: ":"; color: Theme.text }
            AppSpinBox { id: sm; from: 0; to: 59; editable: true; textFromValue: (v) => ("0" + v).slice(-2); onValueModified: dlg.setStart() }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("End Time"); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
            Text {
                visible: dlg.draft !== null && dlg.draft.endMinute < dlg.draft.startMinute
                text: qsTr("Next Day"); color: Theme.textMuted; font.pixelSize: 12
            }
            AppSpinBox { id: eh; from: 0; to: 23; editable: true; textFromValue: (v) => ("0" + v).slice(-2); onValueModified: dlg.setEnd() }
            Text { text: ":"; color: Theme.text }
            AppSpinBox { id: em; from: 0; to: 59; editable: true; textFromValue: (v) => ("0" + v).slice(-2); onValueModified: dlg.setEnd() }
        }
        Text { text: qsTr("Repeat"); color: Theme.text; font.pixelSize: 13 }
        RowLayout {
            AppRadio { text: qsTr("Daily"); checked: dlg.repeat === "everyday"; onToggled: if (checked) dlg.repeat = "everyday" }
            AppRadio {
                text: qsTr("Weekly"); checked: dlg.repeat === "everyweek"
                onToggled: if (checked && dlg.repeat !== "everyweek") {
                    dlg.draft = Object.assign({}, dlg.draft, { "week": ["sunday"] });
                    dlg.repeat = "everyweek";
                }
            }
        }
        Flow {
            visible: dlg.repeat === "everyweek"
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: Sched.WEEKS
                ActionButton {
                    required property var modelData
                    required property int index
                    text: dlg.dayLabels[index]
                    primary: dlg.draft !== null && dlg.draft.week.indexOf(modelData) >= 0
                    onClicked: dlg.toggleDay(modelData)
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            ActionButton {
                visible: dlg.editIndex >= 0
                text: qsTr("Delete"); danger: true
                enabled: !dlg.sec || !dlg.sec.busy
                onClicked: {
                    ask.payload = "delete";
                    ask.title = qsTr("Delete This Schedule?");
                    ask.message = "";
                    ask.confirmLabel = qsTr("Delete");
                    ask.calm = false;
                    ask.notice = false;
                    ask.open();
                }
            }
            Item { Layout.fillWidth: true }
            BusyIndicator { running: dlg.sec !== null && dlg.sec.busy; visible: running; implicitWidth: 24; implicitHeight: 24 }
            ActionButton {
                text: qsTr("Cancel")
                onClicked: {
                    if (!dlg.changed) { dlg.close(); return; }
                    ask.payload = "quit";
                    ask.title = qsTr("If you leave now, your changes are lost.");
                    ask.message = "";
                    ask.confirmLabel = qsTr("Quit");
                    ask.calm = true;
                    ask.notice = false;
                    ask.open();
                }
            }
            ActionButton {
                id: defaultBtn
                text: qsTr("Save"); primary: true
                enabled: (dlg.sec === null || !dlg.sec.busy) && (dlg.editIndex < 0 || dlg.changed)
                onClicked: dlg.save()
            }
        }
    }
}
