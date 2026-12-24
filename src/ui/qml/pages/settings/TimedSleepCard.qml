import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "SleepSchedule.js" as Sleep

// The switch writes schedule.enable; the schedule cell shows "Sleep",
// start:00-end:00 and the days, from the time table (no hour on: 20:00-8:00
// every day). Editing while the sleep is on asks first, turns it off, then
// opens the editor.
SettingsCard {
    id: card
    readonly property var ps: page.feat("powerSavingSchedule")
    readonly property var st: {
        var s = card.ps ? Sleep.stateFromTable(card.ps.timeTable) : null;
        return s !== null ? s : Sleep.defaultState();
    }
    property bool pendingEdit: false
    property bool switching: false
    visible: card.ps !== null && page.isAdmin
    title: qsTr("Sleep Mode")
    description: qsTr("When on, the device sleeps during these hours and nothing wakes it.")

    function weekText() {
        return Sleep.weekText(card.st.weekdays,
                              [qsTr("Sun"), qsTr("Mon"), qsTr("Tue"), qsTr("Wed"), qsTr("Thu"), qsTr("Fri"), qsTr("Sat")],
                              { "everyDay": qsTr("Every Day"), "weekend": qsTr("Weekend"), "weekdays": qsTr("Weekdays") });
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:powerSavingSchedule")
                return;
            if (card.switching) {
                card.switching = false;
                if (!ok)
                    page.toastRequested(qsTr("Operation failed. Please try again."));
                return;
            }
            if (!card.pendingEdit)
                return;
            card.pendingEdit = false;
            if (ok)
                editor.openFor(page.deviceRow, card.st);
            else
                page.toastRequested(qsTr("Operation failed. Please try again."));
        }
    }

    SwitchRow {
        label: qsTr("Sleep Mode")
        checked: card.ps !== null && card.ps.enable === true
        onCommit: (v) => { card.switching = true; Devices.writeFeature(page.deviceRow, "powerSavingSchedule", { "enable": v }); }
    }
    ActionRow {
        label: qsTr("Sleep Schedule")
        hint: qsTr("Sleep") + "  " + card.st.startHours + ":00-" + card.st.endHours + ":00  " + card.weekText()
        button: qsTr("Edit")
        enabledCtl: !card.pendingEdit
        onClicked: {
            if (card.ps.enable === true)
                ask.open();
            else
                editor.openFor(page.deviceRow, card.st);
        }
    }

    ConfirmDialog {
        id: ask
        title: qsTr("Edit Sleep Schedule")
        message: qsTr("Sleep turns off when you change its schedule. Turn it on again yourself if you still want it. Go ahead?")
        confirmLabel: qsTr("Edit")
        calm: true
        onConfirmed: {
            card.pendingEdit = true;
            Devices.writeFeature(page.deviceRow, "powerSavingSchedule", { "enable": false });
        }
    }
    SleepScheduleDialog { id: editor }
}
