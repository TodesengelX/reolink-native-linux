import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Saved layouts: named groups of cameras, to show on their display or this one.
Item {
    id: page

    function cameraNames(saved) {
        Devices.count; // names follow the device list
        var out = [];
        for (var i = 0; i < saved.cameras.length; ++i) {
            if (saved.cameras[i] === "")
                continue;
            var p = saved.cameras[i].split(":");
            var row = Devices.rowOfHostChannel(Number(p[0]), Number(p[1]));
            out.push(row >= 0 ? Devices.cameraInfo(row).name : qsTr("(removed camera)"));
        }
        return out.join(", ");
    }

    Flickable {
        anchors.fill: parent
        contentHeight: column.implicitHeight + 56
        clip: true
        ScrollBar.vertical: ScrollBar {}

        ColumnLayout {
            id: column
            x: 32
            y: 28
            width: Math.min(parent.width - 64, 900)
            spacing: 16

            RowLayout {
                spacing: 8
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Saved layouts")
                    color: Theme.text
                    font.pixelSize: 26
                    font.bold: true
                }
                ActionButton {
                    text: qsTr("Stop all")
                    visible: SavedLayouts.windows.length > 1
                    onClicked: SavedLayouts.stopAll()
                }
                ActionButton {
                    text: qsTr("New layout")
                    primary: true
                    onClicked: layoutDialog.openNew(1, [])
                }
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("A saved layout shows the cameras you pick, full screen or in a window, on the display you choose or the one this window is on. A full-screen layout replaces the one already full screen on that display. Press Esc to close a full-screen layout, or F11 to switch it to a window and back. “Save layout” in Live View makes one from what is on screen there.")
                color: Theme.textMuted
                font.pixelSize: 14
                wrapMode: Text.WordWrap
            }

            Text {
                visible: SavedLayouts.layouts.length === 0
                Layout.topMargin: 24
                text: qsTr("No saved layouts yet.")
                color: Theme.textMuted
                font.pixelSize: 14
            }

            Repeater {
                model: SavedLayouts.layouts
                Rectangle {
                    id: card
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: cardRow.implicitHeight + 32
                    radius: Theme.cardRadius
                    color: Theme.surface
                    border.color: modelData.showing ? Theme.accent : Theme.border

                    RowLayout {
                        id: cardRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: 20
                        anchors.rightMargin: 16
                        spacing: 8
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            Text {
                                Layout.fillWidth: true
                                text: card.modelData.name
                                color: Theme.text
                                font.pixelSize: 15
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                text: (card.modelData.fullScreen ? qsTr("Full screen") : qsTr("In a window"))
                                      + (card.modelData.displayChosen ? " · " + card.modelData.displayLabel : "")
                                      + (card.modelData.showing ? " · " + qsTr("showing now")
                                       : card.modelData.waiting ? " · " + qsTr("waiting for its display")
                                       : card.modelData.displayChosen && card.modelData.displayIndex < 0
                                         ? " · " + qsTr("not connected") : "")
                                      + (card.modelData.autostart ? " · " + qsTr("shown at start") : "")
                                color: card.modelData.showing ? Theme.accent : Theme.textSoft
                                font.pixelSize: 13
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                text: page.cameraNames(card.modelData)
                                color: Theme.textMuted
                                font.pixelSize: 13
                                wrapMode: Text.WordWrap
                            }
                        }
                        ActionButton {
                            readonly property bool on: card.modelData.showing || card.modelData.waiting
                            text: on ? qsTr("Stop") : qsTr("Show")
                            primary: !on
                            onClicked: on ? SavedLayouts.stop(card.modelData.id)
                                          : SavedLayouts.start(card.modelData.id, Screen.name)
                        }
                        ActionButton {
                            text: qsTr("Edit")
                            onClicked: layoutDialog.openFor(card.modelData)
                        }
                        ActionButton {
                            text: qsTr("Duplicate")
                            onClicked: SavedLayouts.duplicate(card.modelData.id)
                        }
                        ActionButton {
                            text: qsTr("Delete")
                            danger: true
                            onClicked: {
                                confirmDelete.payload = card.modelData.id;
                                confirmDelete.message = qsTr("Delete the layout “%1”? The cameras stay.")
                                                            .arg(card.modelData.name);
                                confirmDelete.open();
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.topMargin: 8
                spacing: 12
                ToggleSwitch {
                    accessibleName: awakeText.text
                    checked: SavedLayouts.keepAwake
                    onToggled: (on) => SavedLayouts.keepAwake = on
                }
                Text {
                    id: awakeText
                    Layout.fillWidth: true
                    text: qsTr("Keep the displays on while a saved layout is showing. The computer won't lock itself meanwhile.")
                    color: Theme.text
                    font.pixelSize: 13
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    SavedLayoutDialog { id: layoutDialog; anchors.centerIn: parent }
    ConfirmDialog {
        id: confirmDelete
        confirmLabel: qsTr("Delete")
        onConfirmed: (id) => SavedLayouts.remove(id)
    }
}
