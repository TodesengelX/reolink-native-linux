import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp

// A time of day as hour and minute boxes. Commits once: when focus leaves a
// changed box, or 1.5 s after the last step, not per step.
SettingsItem {
    id: tr
    property int hour: 0
    property int minute: 0
    property bool enabledCtl: true
    signal commit(int hour, int minute)
    controlWidth: 190
    function send() {
        pending.stop();
        if (hb.value !== tr.hour || mb.value !== tr.minute)
            tr.commit(hb.value, mb.value);
    }
    // A step breaks the boxes' bindings: follow the device's value again.
    onHourChanged: if (!pending.running) hb.value = tr.hour
    onMinuteChanged: if (!pending.running) mb.value = tr.minute
    Timer { id: pending; interval: 1500; onTriggered: tr.send() }
    RowLayout {
        spacing: 6
        AppSpinBox {
            id: hb
            from: 0; to: 23
            value: tr.hour
            editable: true
            enabled: tr.enabledCtl
            Accessible.name: tr.label + " " + qsTr("hour")
            textFromValue: (v) => ("0" + v).slice(-2)
            onValueModified: pending.restart()
            onActiveFocusChanged: if (!activeFocus && pending.running) tr.send()
        }
        Text { text: ":"; color: Theme.text; font.pixelSize: 14 }
        AppSpinBox {
            id: mb
            from: 0; to: 59
            value: tr.minute
            editable: true
            enabled: tr.enabledCtl
            Accessible.name: tr.label + " " + qsTr("minute")
            textFromValue: (v) => ("0" + v).slice(-2)
            onValueModified: pending.restart()
            onActiveFocusChanged: if (!activeFocus && pending.running) tr.send()
        }
    }
}
