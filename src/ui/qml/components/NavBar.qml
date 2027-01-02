import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

Rectangle {
    id: root
    height: Theme.navHeight
    color: Theme.surface

    property int currentIndex: (typeof initialPage !== "undefined") ? initialPage : 0
    signal fullscreenRequested()
    // Whether the device list beside the pages is shown; the button at the
    // left end hides or shows it (Ctrl+B).
    property bool sidebarShown: true
    signal sidebarToggleRequested()

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.spacing
        anchors.rightMargin: Theme.spacing * 2
        spacing: Theme.spacing

        Rectangle {
            width: 32
            height: 32
            radius: Theme.radius
            color: sidebarArea.containsMouse ? Theme.surfaceAlt : "transparent"
            // A window outline with its left column: filled while the list shows.
            Rectangle {
                id: sbFrame
                anchors.centerIn: parent
                width: 18; height: 14; radius: 2
                color: "transparent"
                border.color: Theme.textMuted
                border.width: 1.5
                Rectangle {
                    x: 0; y: 0
                    width: 6; height: parent.height
                    radius: 2
                    color: root.sidebarShown ? Theme.textMuted : "transparent"
                    border.color: Theme.textMuted
                    border.width: 1.5
                }
            }
            MouseArea {
                id: sidebarArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.sidebarToggleRequested()
            }
            ToolTip {
                visible: sidebarArea.containsMouse
                delay: 500
                x: 0
                y: parent.height + 6
                contentItem: Text {
                    text: root.sidebarShown ? qsTr("Hide device list (Ctrl+B)") : qsTr("Show device list (Ctrl+B)")
                    color: Theme.text; font.pixelSize: Theme.fontCaption
                }
                background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
            }
        }

        Text {
            text: qsTr("Reolink Client")
            color: Theme.accent
            font.pixelSize: Theme.fontHeading
            font.bold: true
        }

        // App version, always visible (set via setApplicationVersion in main.cpp).
        Text {
            text: "v" + Qt.application.version
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            Layout.alignment: Qt.AlignVCenter
            Layout.topMargin: 3
        }

        Item { width: Theme.spacing * 2; height: 1 }

        Repeater {
            // In display order; `page` is the index in Main.qml's stack.
            model: [{ page: 0, label: qsTr("Live View") }, { page: 4, label: qsTr("Saved layouts") },
                    { page: 1, label: qsTr("Playback") }, { page: 2, label: qsTr("Events") },
                    { page: 3, label: qsTr("Settings") }]

            Rectangle {
                required property var modelData
                readonly property int index: modelData.page
                Layout.fillHeight: true
                implicitWidth: tabLabel.implicitWidth + Theme.spacing * 4
                color: tabArea.containsMouse && root.currentIndex !== index ? Theme.navActive : "transparent"

                Rectangle { // active-tab underline
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: 2
                    color: Theme.accent
                    visible: root.currentIndex === parent.index
                }
                Text {
                    id: tabLabel
                    anchors.centerIn: parent
                    text: parent.modelData.label
                    color: root.currentIndex === parent.index ? Theme.text : Theme.textMuted
                    font.pixelSize: Theme.fontTitle
                }
                // Unread badge on the Events tab (index 2).
                Rectangle {
                    visible: parent.index === 2 && Events.unread > 0
                    anchors.left: tabLabel.right
                    anchors.leftMargin: 2
                    anchors.verticalCenter: tabLabel.verticalCenter
                    anchors.verticalCenterOffset: -6
                    width: Math.max(16, badgeText.implicitWidth + 8)
                    height: 16
                    radius: 8
                    color: Theme.danger
                    Text {
                        id: badgeText
                        anchors.centerIn: parent
                        text: Events.unread > 99 ? "99+" : Events.unread
                        color: "white"
                        font.pixelSize: 10
                        font.bold: true
                    }
                }
                MouseArea {
                    id: tabArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.currentIndex = parent.index
                }
                ToolTip {
                    visible: tabArea.containsMouse
                    delay: 800
                    x: (parent.width - width) / 2
                    y: parent.height + 6
                    contentItem: Text { text: "Ctrl+" + (tabArea.parent.index + 1); color: Theme.text; font.pixelSize: Theme.fontCaption }
                    background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                }
            }
        }

        Item { Layout.fillWidth: true }

        Rectangle {
            width: 32
            height: 32
            radius: Theme.radius
            color: fullscreenArea.containsMouse ? Theme.surfaceAlt : "transparent"
            Text {
                anchors.centerIn: parent
                text: "⛶"
                color: Theme.textMuted
                font.pixelSize: 16
            }
            MouseArea {
                id: fullscreenArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.fullscreenRequested()
            }
            ToolTip {
                visible: fullscreenArea.containsMouse
                delay: 500
                x: (parent.width - width) / 2
                y: parent.height + 6
                contentItem: Text { text: qsTr("Fullscreen (F11)"); color: Theme.text; font.pixelSize: Theme.fontCaption }
                background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
            }
        }
    }
}
