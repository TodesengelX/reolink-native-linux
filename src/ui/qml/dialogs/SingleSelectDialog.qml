import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A title, a description that may hold one link, and a list of options with
// the current one ticked. Picking an option reports `picked(index)` and
// closes. Keyboard: focus opens on the ticked option; Up/Down (or Tab) move,
// Return or Space picks, Escape cancels.
AppDialog {
    id: dialog
    width: 420

    property string description: ""  // rich text; links reach linkActivated
    property var options: []         // labels
    property int selectedIndex: -1

    signal picked(int index)
    signal linkActivated(string link)

    function choose(i) { dialog.close(); dialog.picked(i); }

    onOpened: {
        var it = optionRepeater.itemAt(Math.max(0, selectedIndex));
        if (it)
            it.forceActiveFocus(Qt.TabFocusReason);
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        Text {
            Layout.fillWidth: true
            visible: dialog.description.length > 0
            text: dialog.description
            textFormat: Text.StyledText
            color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
            linkColor: Theme.accent
            onLinkActivated: (link) => dialog.linkActivated(link)
            HoverHandler { cursorShape: parent.hoveredLink ? Qt.PointingHandCursor : Qt.ArrowCursor }
        }
        Repeater {
            id: optionRepeater
            model: dialog.options
            Rectangle {
                id: opt
                required property int index
                required property string modelData
                Layout.fillWidth: true
                implicitHeight: 36
                radius: Theme.radius
                color: optHover.hovered || activeFocus ? Theme.surfaceAlt : "transparent"
                border.color: index === dialog.selectedIndex || activeFocus ? Theme.accent : Theme.border
                border.width: activeFocus ? 2 : 1
                activeFocusOnTab: true
                Accessible.role: Accessible.RadioButton
                Accessible.name: modelData
                Accessible.checked: index === dialog.selectedIndex
                Accessible.onPressAction: dialog.choose(index)
                Keys.onReturnPressed: dialog.choose(index)
                Keys.onEnterPressed: dialog.choose(index)
                Keys.onSpacePressed: dialog.choose(index)
                Keys.onUpPressed: { var it = optionRepeater.itemAt(index - 1); if (it) it.forceActiveFocus(Qt.TabFocusReason); }
                Keys.onDownPressed: { var it = optionRepeater.itemAt(index + 1); if (it) it.forceActiveFocus(Qt.TabFocusReason); }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left; anchors.leftMargin: 12
                    text: opt.modelData
                    color: Theme.text; font.pixelSize: 13
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right; anchors.rightMargin: 12
                    visible: opt.index === dialog.selectedIndex
                    text: "✓"
                    color: Theme.accent; font.pixelSize: 14
                }
                HoverHandler { id: optHover; cursorShape: Qt.PointingHandCursor }
                TapHandler {
                    gesturePolicy: TapHandler.ReleaseWithinBounds
                    onTapped: dialog.choose(opt.index)
                }
            }
        }
    }
}
