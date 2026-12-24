import QtQuick
import QtQuick.Controls
import ReolinkApp

// The app's one push button, drawn from Theme so it looks the same on every
// desktop. Plain (surface), primary (accent), danger (red outline) or flat
// (no fill until hovered); a checkable one shows its checked state in accent.
// It is an AbstractButton, so it takes Tab focus, works inside a
// DialogButtonBox and keeps the usual clicked/toggled signals. Return and
// Space press it when it has focus.
AbstractButton {
    id: ab
    property bool primary: false
    property bool danger: false
    property bool flat: false
    // A small spinner before the label while the button's action runs.
    property bool spinning: false

    readonly property bool _accent: primary || (checkable && checked)

    hoverEnabled: true
    focusPolicy: Qt.TabFocus
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Theme.controlHeight
    leftPadding: 14
    rightPadding: 14
    font.pixelSize: 13
    font.weight: Font.Medium
    opacity: enabled ? 1 : 0.45
    Accessible.name: text

    contentItem: Item {
        implicitWidth: abRow.implicitWidth
        implicitHeight: abRow.implicitHeight
        Row {
            id: abRow
            anchors.centerIn: parent
            spacing: 6
            BusyIndicator {
                visible: ab.spinning
                running: visible
                width: 14; height: 14
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: ab.text
                font: ab.font
                color: ab.danger ? Theme.dangerText : Theme.text
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    background: Rectangle {
        radius: Theme.controlRadius
        color: ab.danger ? (ab.hovered && ab.enabled ? Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.15) : "transparent")
             : ab._accent ? (ab.down ? Theme.accentDim : ab.hovered && ab.enabled ? Theme.accent : Theme.accentDim)
             : ab.flat ? (ab.down ? Theme.surfaceAlt : ab.hovered && ab.enabled ? Theme.navActive : "transparent")
             : (ab.down ? Theme.surfaceAlt : ab.hovered && ab.enabled ? Theme.navActive : Theme.surfaceAlt)
        border.color: ab.danger ? Theme.dangerBorder
                    : ab._accent ? Theme.accentDim
                    : ab.flat ? "transparent" : Theme.border
        // Keyboard focus ring.
        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            color: "transparent"
            border.width: ab.visualFocus ? 2 : 0
            border.color: Theme.accent
        }
    }

    HoverHandler { cursorShape: ab.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor }
    Keys.onReturnPressed: if (enabled) animateClick()
    Keys.onEnterPressed: if (enabled) animateClick()
}
