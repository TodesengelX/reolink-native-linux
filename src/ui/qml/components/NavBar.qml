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
    property bool sidebarHidden: false
    signal sidebarToggleRequested()
    signal fullscreenRequested()

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.spacing * 2
        anchors.rightMargin: Theme.spacing * 2
        spacing: Theme.spacing

        // Show/hide the Devices sidebar; sits above it, at the left edge.
        Rectangle {
            width: 32
            height: 32
            radius: Theme.radius
            color: sidebarArea.containsMouse ? Theme.surfaceAlt : "transparent"
            // A window with a left panel, filled while the sidebar is shown.
            // Drawn here because no font glyph for it is reliably installed.
            Rectangle {
                anchors.centerIn: parent
                width: 18
                height: 14
                radius: 2
                color: "transparent"
                border.color: Theme.textMuted
                Rectangle {
                    x: 6
                    width: 1
                    height: parent.height
                    color: Theme.textMuted
                }
                Rectangle {
                    x: 2
                    y: 2
                    width: 3
                    height: parent.height - 4
                    color: Theme.textMuted
                    visible: !root.sidebarHidden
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
                // Left-aligned, not centred: centred would run off the window.
                x: 0
                y: parent.height + 6
                contentItem: Text {
                    text: root.sidebarHidden ? qsTr("Show devices sidebar (Ctrl+B)")
                                             : qsTr("Hide devices sidebar (Ctrl+B)")
                    color: Theme.text
                    font.pixelSize: 11
                }
                background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
            }
        }

        Text {
            text: qsTr("Reolink Client")
            color: Theme.accent
            font.pixelSize: 16
            font.bold: true
        }

        // App version, always visible (set via setApplicationVersion in main.cpp).
        Text {
            text: "v" + Qt.application.version
            color: Theme.textMuted
            font.pixelSize: 11
            Layout.alignment: Qt.AlignVCenter
            Layout.topMargin: 3
        }

        Item { width: Theme.spacing * 2; height: 1 }

        Repeater {
            model: [qsTr("Live View"), qsTr("Playback"), qsTr("Events"), qsTr("Settings")]

            Rectangle {
                required property int index
                required property string modelData
                Layout.fillHeight: true
                implicitWidth: tabLabel.implicitWidth + Theme.spacing * 4
                color: "transparent"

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
                    text: parent.modelData
                    color: root.currentIndex === parent.index ? Theme.text : Theme.textMuted
                    font.pixelSize: 14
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
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.currentIndex = parent.index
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
                contentItem: Text { text: qsTr("Fullscreen (F11)"); color: Theme.text; font.pixelSize: 11 }
                background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
            }
        }
    }
}
