import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// "Display Modes", the install position (Ceiling 0 / Wall 1 / Desktop 2) and
// the view (expand type). Picking a position resets the view to Fisheye View;
// each position offers its own views: Ceiling 0 1 2 3, Wall 0 4, Desktop 0 1
// 5. Every pick reports `selected(install, expand)` at once; the dialog stays
// open until closed.
AppDialog {
    id: dialog
    width: 420
    title: qsTr("Display Modes")

    property int installType: 0
    property int expandType: 0
    signal selected(int installType, int expandType)

    readonly property var expandNames: [qsTr("Fisheye View"), qsTr("Dual Panoramic View"), qsTr("Quad View"),
                                        qsTr("Cylindrical View"), qsTr("Defished View"), qsTr("Hemispheric View")]
    readonly property var allowed: installType === 0 ? [0, 1, 2, 3] : installType === 1 ? [0, 4] : [0, 1, 5]

    function pickInstall(i) {
        installType = i;
        expandType = 0;
        selected(installType, expandType);
    }
    function pickExpand(e) {
        expandType = e;
        selected(installType, expandType);
    }

    footer: DialogButtonBox {

        buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
        background: null
        ActionButton { text: qsTr("Close"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Repeater {
                model: [qsTr("Ceiling"), qsTr("Wall"), qsTr("Desktop")]
                Rectangle {
                    required property int index
                    required property string modelData
                    Layout.fillWidth: true
                    implicitHeight: 34
                    radius: Theme.radius
                    color: index === dialog.installType ? Theme.surfaceAlt : (instHover.hovered ? Theme.surfaceAlt : "transparent")
                    border.color: index === dialog.installType ? Theme.accent : Theme.border
                    Text { anchors.centerIn: parent; text: parent.modelData; color: Theme.text; font.pixelSize: 13 }
                    HoverHandler { id: instHover }
                    TapHandler { onTapped: dialog.pickInstall(parent.index) }
                }
            }
        }
        Repeater {
            model: dialog.allowed
            Rectangle {
                required property int modelData
                Layout.fillWidth: true
                implicitHeight: 36
                radius: Theme.radius
                color: viewHover.hovered ? Theme.surfaceAlt : "transparent"
                border.color: modelData === dialog.expandType ? Theme.accent : Theme.border
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left; anchors.leftMargin: 12
                    text: dialog.expandNames[parent.modelData]
                    color: Theme.text; font.pixelSize: 13
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right; anchors.rightMargin: 12
                    visible: parent.modelData === dialog.expandType
                    text: "✓"
                    color: Theme.accent; font.pixelSize: 14
                }
                HoverHandler { id: viewHover }
                TapHandler { onTapped: dialog.pickExpand(parent.modelData) }
            }
        }
    }
}
