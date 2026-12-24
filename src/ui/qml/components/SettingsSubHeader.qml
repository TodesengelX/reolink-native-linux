import QtQuick
import QtQuick.Layouts
import ReolinkApp

// A small heading inside a SettingsCard, splitting its rows into groups
// (e.g. a feature's switch, then its server settings, then per-camera rows).
Item {
    id: sub
    property string text: ""
    property string hint: ""

    Layout.fillWidth: true
    implicitHeight: col.implicitHeight + 26

    Rectangle { width: parent.width; height: 1; color: Theme.divider }
    ColumnLayout {
        id: col
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.leftMargin: 20
        anchors.rightMargin: 20
        anchors.bottomMargin: 8
        spacing: 2
        Text {
            text: sub.text.toUpperCase()
            color: Theme.textMuted
            font.pixelSize: 11
            font.weight: Font.DemiBold
            font.letterSpacing: 0.8
        }
        Text {
            visible: sub.hint.length > 0
            Layout.fillWidth: true
            text: sub.hint
            color: Theme.textMuted
            font.pixelSize: 12
            wrapMode: Text.WordWrap
        }
    }
}
