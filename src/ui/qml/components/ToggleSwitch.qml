import QtQuick
import ReolinkApp

// Settings switch. `checked` follows the device; only a user's click or
// Space emits toggled(), so a device refresh never writes back by itself.
Item {
    id: root
    property bool checked: false
    property string accessibleName: ""
    signal toggled(bool on)

    implicitWidth: 44
    implicitHeight: 24
    opacity: enabled ? 1 : 0.45
    activeFocusOnTab: true

    Accessible.role: Accessible.CheckBox
    Accessible.name: accessibleName
    Accessible.checked: checked
    Accessible.onPressAction: flip()

    function flip() {
        if (enabled)
            toggled(!checked);
    }

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: root.checked ? Theme.accent : Theme.toggleOff
        Behavior on color { ColorAnimation { duration: 120 } }
        border.width: root.activeFocus ? 2 : 0
        border.color: Theme.text
    }
    Rectangle {
        width: 18; height: 18; radius: 9
        y: 3
        x: root.checked ? root.width - width - 3 : 3
        color: Theme.text
        Behavior on x { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }
    }
    HoverHandler { cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor }
    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: root.flip() }
    Keys.onSpacePressed: root.flip()
}
