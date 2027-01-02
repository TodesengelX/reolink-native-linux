import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp

// The keyboard shortcuts, by page (F1 or Ctrl+/). Escape leaves fullscreen;
// these are our own.
AppDialog {
    id: dlg
    title: qsTr("Keyboard shortcuts")
    width: 480
    initialFocus: closeBtn
    defaultButton: closeBtn

    readonly property var groups: [
        { name: qsTr("Anywhere"), keys: [
            ["Ctrl+1 … Ctrl+5", qsTr("Live View, Playback, Events, Settings, Saved layouts")],
            ["Ctrl+B", qsTr("Hide or show the device list")],
            ["F11", qsTr("Fullscreen video")],
            ["Esc", qsTr("Leave fullscreen; close a dialog")],
            ["Ctrl+W", qsTr("Close the open dialog, or else the window")],
            ["Ctrl+Q", qsTr("Quit")],
            ["F1, Ctrl+/", qsTr("This list")] ] },
        { name: qsTr("Live View"), keys: [
            ["Enter", qsTr("Show the selected camera alone, or back to the grid")],
            ["Esc", qsTr("Back to the grid")],
            [qsTr("Arrows, + − [ ]"), qsTr("Steer, zoom and focus while PTZ controls are open")] ] },
        { name: qsTr("Playback"), keys: [
            ["Space", qsTr("Play or pause")],
            ["← →", qsTr("Back or forward 5 s")],
            ["PgUp PgDn, Shift+← →", qsTr("Previous or next event")],
            ["Ctrl+= Ctrl+−", qsTr("Zoom the timeline in or out")] ] },
        { name: qsTr("Events (wide window)"), keys: [
            ["↑ ↓", qsTr("Newer or older event, played beside the list")],
            ["Space", qsTr("Play or stop the event clip")],
            ["← →", qsTr("Back or forward 5 s in the clip")],
            ["Enter", qsTr("Open the event in Playback")] ] },
        { name: qsTr("Dialogs"), keys: [
            ["Enter", qsTr("The highlighted button (Save, OK…)")],
            ["Tab, Shift+Tab", qsTr("Move between fields and buttons")],
            ["Space", qsTr("Press the focused button")] ] }
    ]

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        Repeater {
            model: dlg.groups
            ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 4
                Text {
                    text: modelData.name
                    color: Theme.textMuted
                    font.pixelSize: 11
                    font.bold: true
                    font.capitalization: Font.AllUppercase
                    Layout.topMargin: 4
                }
                Repeater {
                    model: modelData.keys
                    RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: Theme.spacing * 2
                        Text {
                            Layout.preferredWidth: 150
                            text: modelData[0]
                            color: Theme.accent
                            font.pixelSize: 12
                        }
                        Text {
                            Layout.fillWidth: true
                            text: modelData[1]
                            color: Theme.text
                            font.pixelSize: 12
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            Item { Layout.fillWidth: true }
            ActionButton { id: closeBtn; text: qsTr("Close"); onClicked: dlg.close() }
        }
    }
}
