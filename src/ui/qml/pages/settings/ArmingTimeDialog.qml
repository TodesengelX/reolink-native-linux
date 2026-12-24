import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "ArmingRules.js" as AR

// Start time / End time, Repeat Daily (127) or Weekly with the days (Sunday =
// bit 0), Delete schedule when editing; Save hands the period back (the rule
// is written by the rule's own Save).
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    width: Math.min(440, (Overlay.overlay ? Overlay.overlay.width : 440) - 80)
    closePolicy: Popup.CloseOnEscape

    property int index: -1
    property int weekday: AR.EVERY_DAY
    property bool weekly: false
    readonly property var dayNames: [qsTr("Sun."), qsTr("Mon."), qsTr("Tue."), qsTr("Wed."), qsTr("Thu."), qsTr("Fri."), qsTr("Sat.")]
    signal periodSaved(var range, int index)
    signal removed(int index)

    title: dlg.index >= 0 ? qsTr("Edit Schedule") : qsTr("New Schedule")

    function openFor(range, idx) {
        index = idx;
        sh.value = range.startHour; sm.value = range.startMin;
        eh.value = range.endHour; em.value = range.endMin;
        weekday = range.weekday & AR.EVERY_DAY;
        weekly = weekday !== AR.EVERY_DAY;
        open();
    }

    component Hm: AppSpinBox {
        editable: true
        textFromValue: (v) => ("0" + v).slice(-2)
        valueFromText: (t) => parseInt(t)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        RowLayout {
            Text { text: qsTr("Start time"); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
            Hm { id: sh; from: 0; to: 23 }
            Text { text: ":"; color: Theme.text }
            Hm { id: sm; from: 0; to: 59 }
        }
        RowLayout {
            Text { text: qsTr("End time"); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
            Hm { id: eh; from: 0; to: 23 }
            Text { text: ":"; color: Theme.text }
            Hm { id: em; from: 0; to: 59 }
        }
        Text { text: qsTr("Repeat"); color: Theme.textMuted; font.pixelSize: 12 }
        AppRadio {
            text: qsTr("Daily")
            checked: !dlg.weekly
            onClicked: dlg.weekly = false
        }
        AppRadio {
            text: qsTr("Weekly")
            checked: dlg.weekly
            onClicked: dlg.weekly = true
        }
        Flow {
            Layout.fillWidth: true
            visible: dlg.weekly
            spacing: 6
            Repeater {
                model: 7
                ActionButton {
                    required property int index
                    text: dlg.dayNames[index]
                    primary: (dlg.weekday & (1 << index)) !== 0
                    // the last selected day can't be cleared.
                    onClicked: { var n = dlg.weekday ^ (1 << index); if (n !== 0) dlg.weekday = n; }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            ActionButton {
                visible: dlg.index >= 0
                text: qsTr("Delete schedule")
                danger: true
                onClicked: { dlg.removed(dlg.index); dlg.close(); }
            }
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
            ActionButton {
                id: defaultBtn
                text: qsTr("Save"); primary: true
                onClicked: {
                    dlg.periodSaved({ "startHour": sh.value, "startMin": sm.value, "endHour": eh.value, "endMin": em.value,
                                    "weekday": dlg.weekly ? dlg.weekday : AR.EVERY_DAY }, dlg.index);
                    dlg.close();
                }
            }
        }
    }
}
