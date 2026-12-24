import QtQuick
import QtQuick.Controls
import ReolinkApp

// A single-line text field drawn from Theme: surface fill, accent border
// while it has focus.
TextField {
    id: tf
    implicitHeight: Theme.controlHeight
    font.pixelSize: 13
    color: enabled ? Theme.text : Theme.textMuted
    placeholderTextColor: Theme.textMuted
    selectionColor: Theme.accentDim
    selectedTextColor: Theme.text
    leftPadding: 10
    rightPadding: 10
    background: Rectangle {
        radius: Theme.controlRadius
        color: Theme.surfaceAlt
        border.color: tf.activeFocus ? Theme.accent : tf.hovered ? Theme.textMuted : Theme.border
        opacity: tf.enabled ? 1 : 0.6
    }
}
