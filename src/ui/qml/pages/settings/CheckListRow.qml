import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp

// A multiple choice row: `options` are the values, `labels` what's shown,
// `values` the ticked ones. Every tick commits the whole new list.
SettingsItem {
    id: cl
    property var options: []
    property var labels: []
    property var values: []
    property bool enabledCtl: true
    property bool keepOne: false // the last tick stays; commit([]) still says so
    signal commit(var list)
    controlWidth: 360
    Flow {
        Layout.fillWidth: true
        spacing: 10
        Repeater {
            model: cl.options
            AppCheckBox {
                required property int index
                required property var modelData
                text: cl.labels[index] || modelData
                checked: cl.values.indexOf(modelData) >= 0
                enabled: cl.enabledCtl
                onToggled: {
                    var next = cl.options.filter((o) => o === modelData ? checked : cl.values.indexOf(o) >= 0);
                    cl.commit(next);
                    if (cl.keepOne && next.length === 0)
                        checked = Qt.binding(() => cl.values.indexOf(modelData) >= 0);
                }
            }
        }
    }
}
