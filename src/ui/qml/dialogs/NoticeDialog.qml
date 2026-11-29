import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A themed information sheet with a single OK button. The caller sets the
// title, message and optional steps, then opens it.
Dialog {
    id: dialog
    modal: true
    width: 460
    anchors.centerIn: Overlay.overlay

    property string message: ""
    property var steps: []   // short instruction lines, shown numbered

    background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.radius }
    header: Text {
        text: dialog.title
        color: Theme.text; font.pixelSize: 14; font.bold: true
        wrapMode: Text.WordWrap
        topPadding: 16; leftPadding: 16; rightPadding: 16
    }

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
            Rectangle {
                implicitWidth: okTxt.implicitWidth + 32; implicitHeight: 32; radius: Theme.radius
                color: okHover.hovered ? Theme.surfaceAlt : "transparent"
                border.color: Theme.border
                Text { id: okTxt; anchors.centerIn: parent; text: qsTr("OK"); color: Theme.text; font.pixelSize: 12 }
                HoverHandler { id: okHover }
                TapHandler { onTapped: dialog.close() }
            }
        }
    }
}
