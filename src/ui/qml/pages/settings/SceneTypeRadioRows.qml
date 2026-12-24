import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The scene-mode type radio. `options` are the values, `titles` and
// `subtitles` what each row shows. Picking a row commits its value; the
// caller sets `busy` when it sent the sceneAlarm write.
ColumnLayout {
    id: rr
    property var options: []
    property var titles: []
    property var subtitles: []
    property string value: ""
    property bool enabledCtl: true
    property int deviceRow: -1
    property bool busy: false
    property string error: ""
    signal commit(string v)
    Layout.fillWidth: true
    spacing: 0

    function pick(v) {
        if (rr.busy || rr.value === v)
            return;
        rr.error = "";
        rr.commit(v);
    }
    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, err) {
            if (!rr.busy || row !== rr.deviceRow || command !== "feature:sceneAlarm") return;
            rr.busy = false;
            if (!ok) {
                rr.error = qsTr("Operation failed. Please try again.");
                errTimer.restart();
            }
        }
    }
    Timer { id: errTimer; interval: 3000; onTriggered: rr.error = "" }

    Repeater {
        model: rr.options
        SettingsItem {
            id: opt
            required property int index
            required property var modelData
            label: rr.titles[index] || modelData
            hint: rr.subtitles[index] || ""
            RowLayout {
                spacing: 6
                BusyIndicator {
                    running: rr.busy && opt.index === 0
                    visible: running
                    implicitWidth: 22; implicitHeight: 22
                }
                AppRadio {
                    // Not checkable: the checkmark follows the device value.
                    checkable: false
                    checked: rr.value === opt.modelData
                    enabled: rr.enabledCtl && !rr.busy
                    onClicked: rr.pick(opt.modelData)
                    Accessible.name: opt.label
                }
            }
        }
    }
    Text {
        visible: rr.error !== ""
        Layout.leftMargin: 20
        text: rr.error
        color: Theme.dangerText
        font.pixelSize: 12
    }
}
