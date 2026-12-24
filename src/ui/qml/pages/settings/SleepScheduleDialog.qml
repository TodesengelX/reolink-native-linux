import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "SleepSchedule.js" as Sleep

// The Timed Sleep schedule editor. Days (at least one stays on, "Please
// select at least one option."), Sleep Time / Wake up Time in whole hours (at
// least 60 minutes long, so the two differ), Reset to 20:00-8:00 every day
// (off while already that), Save writes timeTable.valueTable
// (powerSavingSchedule, cmd 424) and closes; a failed write toasts "Operation
// failed. Please try again." and stays.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    width: Math.min(480, (Overlay.overlay ? Overlay.overlay.width : 480) - 80)
    closePolicy: Popup.CloseOnEscape

    property int deviceRow: -1
    property var draft: Sleep.defaultState()
    property bool busy: false
    readonly property var dayNames: [qsTr("Sun"), qsTr("Mon"), qsTr("Tue"), qsTr("Wed"), qsTr("Thu"), qsTr("Fri"), qsTr("Sat")]

    title: qsTr("Sleep Schedule")

    function openFor(row, state) {
        deviceRow = row;
        draft = { "startHours": state.startHours, "endHours": state.endHours, "weekdays": state.weekdays.slice() };
        busy = false;
        sh.value = draft.startHours;
        eh.value = draft.endHours;
        open();
    }
    function toggleDay(i) {
        var w = draft.weekdays.slice();
        w[i] = !w[i];
        if (!w.some(function(d) { return d; })) {
            page.toastRequested(qsTr("Please select at least one option."));
            return;
        }
        draft = Object.assign({}, draft, { "weekdays": w });
    }
    function resetToDefaults() {
        draft = Sleep.defaultState();
        sh.value = draft.startHours;
        eh.value = draft.endHours;
    }
    function save() {
        busy = true;
        Devices.writeFeature(deviceRow, "powerSavingSchedule", { "timeTable": Sleep.tableFromState(draft) });
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== dlg.deviceRow || command !== "feature:powerSavingSchedule" || !dlg.busy)
                return;
            dlg.busy = false;
            if (ok)
                dlg.close();
            else
                page.toastRequested(qsTr("Operation failed. Please try again."));
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        Flow {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: 7
                ActionButton {
                    required property int index
                    text: dlg.dayNames[index]
                    primary: dlg.draft.weekdays[index] === true
                    onClicked: dlg.toggleDay(index)
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Sleep Time"); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
            AppSpinBox {
                id: sh; from: 0; to: 23; editable: true
                textFromValue: (v) => v + ":00"
                valueFromText: (t) => parseInt(t)
                onValueModified: dlg.draft = Object.assign({}, dlg.draft, { "startHours": value })
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Wake up Time"); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
            AppSpinBox {
                id: eh; from: 0; to: 23; editable: true
                textFromValue: (v) => v + ":00"
                valueFromText: (t) => parseInt(t)
                onValueModified: dlg.draft = Object.assign({}, dlg.draft, { "endHours": value })
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            ActionButton {
                text: qsTr("Reset")
                enabled: !Sleep.isDefault(dlg.draft) && !dlg.busy
                onClicked: dlg.resetToDefaults()
            }
            Item { Layout.fillWidth: true }
            BusyIndicator { running: dlg.busy; visible: running; implicitWidth: 24; implicitHeight: 24 }
            ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
            ActionButton {
                id: defaultBtn
                text: qsTr("Save"); primary: true
                enabled: !dlg.busy && dlg.draft.startHours !== dlg.draft.endHours
                onClicked: dlg.save()
            }
        }
    }
}
