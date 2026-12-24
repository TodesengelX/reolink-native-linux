import QtQuick
import QtQuick.Controls
import ReolinkApp

// A radio button drawn from Theme: accent ring and dot, readable label.
RadioButton {
    id: rb
    font.pixelSize: 13
    spacing: 10
    indicator: Rectangle {
        implicitWidth: 18
        implicitHeight: 18
        x: rb.leftPadding
        y: (rb.height - height) / 2
        radius: 9
        color: "transparent"
        border.width: rb.visualFocus ? 2 : 1.5
        border.color: rb.checked || rb.visualFocus ? Theme.accent : rb.hovered ? Theme.textSoft : Theme.textMuted
        opacity: rb.enabled ? 1 : 0.5
        Rectangle {
            anchors.centerIn: parent
            width: 8; height: 8; radius: 4
            color: Theme.accent
            visible: rb.checked
        }
    }
    contentItem: Text {
        leftPadding: rb.indicator.width + rb.spacing
        text: rb.text
        font: rb.font
        color: rb.enabled ? Theme.text : Theme.textMuted
        verticalAlignment: Text.AlignVCenter
        wrapMode: Text.WordWrap
    }
}
