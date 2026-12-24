import QtQuick
import QtQuick.Controls
import ReolinkApp

// A number field drawn from Theme: rounded field, − and + step buttons at
// the ends, accent border while it has focus.
SpinBox {
    id: sb
    implicitHeight: Theme.controlHeight
    implicitWidth: 120
    font.pixelSize: 13
    leftPadding: 34
    rightPadding: 34

    contentItem: TextInput {
        text: sb.displayText
        font: sb.font
        color: sb.enabled ? Theme.text : Theme.textMuted
        selectionColor: Theme.accentDim
        selectedTextColor: Theme.text
        horizontalAlignment: Qt.AlignHCenter
        verticalAlignment: Qt.AlignVCenter
        readOnly: !sb.editable
        validator: sb.validator
        inputMethodHints: sb.inputMethodHints
        clip: true
    }

    component Step: Rectangle {
        property bool pressed: false
        property bool hov: false
        property string glyph
        implicitWidth: 30
        implicitHeight: sb.height - 4
        y: 2
        radius: Theme.controlRadius - 2
        color: pressed ? Theme.accentDim : hov ? Theme.navActive : "transparent"
        opacity: enabled ? 1 : 0.4
        Text {
            anchors.centerIn: parent
            text: parent.glyph
            color: Theme.textSoft
            font.pixelSize: 16
        }
    }
    down.indicator: Step {
        x: 2
        glyph: "−"
        enabled: sb.enabled && sb.value > Math.min(sb.from, sb.to)
        pressed: sb.down.pressed
        hov: sb.down.hovered
    }
    up.indicator: Step {
        x: sb.width - width - 2
        glyph: "+"
        enabled: sb.enabled && sb.value < Math.max(sb.from, sb.to)
        pressed: sb.up.pressed
        hov: sb.up.hovered
    }
    background: Rectangle {
        radius: Theme.controlRadius
        color: Theme.surfaceAlt
        border.color: sb.activeFocus ? Theme.accent : sb.hovered ? Theme.textMuted : Theme.border
        border.width: sb.activeFocus ? 2 : 1
        opacity: sb.enabled ? 1 : 0.5
    }
}
