import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A themed information sheet with a single OK button. The caller sets the
// title, message and optional steps, then opens it. Return or Escape closes.
AppDialog {
    id: dialog
    width: 460

    property string message: ""
    property var steps: []   // short instruction lines, shown numbered

    initialFocus: okBtn
    defaultButton: okBtn

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        Text {
            Layout.fillWidth: true
            text: dialog.message
            color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
        }
        Repeater {
            model: dialog.steps
            Text {
                required property int index
                required property string modelData
                Layout.fillWidth: true
                text: (index + 1) + ".  " + modelData
                color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            Item { Layout.fillWidth: true }
            ActionButton {
                id: okBtn
                text: qsTr("OK")
                implicitWidth: Math.max(72, implicitContentWidth + leftPadding + rightPadding)
                onClicked: dialog.close()
            }
        }
    }
}
