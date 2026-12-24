import QtQuick
import QtQuick.Controls
import ReolinkApp

// A check box drawn from Theme: accent box and tick, readable label. A
// partly checked (tristate) box shows a dash.
CheckBox {
    id: cb
    font.pixelSize: 13
    spacing: 10
    indicator: Rectangle {
        implicitWidth: 18
        implicitHeight: 18
        x: cb.leftPadding
        y: (cb.height - height) / 2
        radius: 4
        color: cb.checkState !== Qt.Unchecked ? Theme.accentDim : "transparent"
        border.width: cb.visualFocus ? 2 : 1.5
        border.color: cb.checkState !== Qt.Unchecked || cb.visualFocus ? Theme.accent
                    : cb.hovered ? Theme.textSoft : Theme.textMuted
        opacity: cb.enabled ? 1 : 0.5
        Text {
            anchors.centerIn: parent
            text: cb.checkState === Qt.PartiallyChecked ? "–" : "✓"
            color: Theme.text
            font.pixelSize: 13
            font.bold: true
            visible: cb.checkState !== Qt.Unchecked
        }
    }
    contentItem: Text {
        leftPadding: cb.indicator.width + cb.spacing
        text: cb.text
        font: cb.font
        color: cb.enabled ? Theme.text : Theme.textMuted
        verticalAlignment: Text.AlignVCenter
        wrapMode: Text.WordWrap
    }
}
