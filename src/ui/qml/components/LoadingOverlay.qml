import QtQuick
import QtQuick.Controls
import ReolinkApp

// A spinner and a line of text centred over a picture while it (or the
// settings drawn on it) loads; dims what is underneath. Lets clicks through.
Rectangle {
    id: root
    property bool busy: false
    property string text: qsTr("Loading…")
    anchors.fill: parent
    visible: busy
    color: Qt.rgba(0, 0, 0, 0.55)
    z: 10
    Column {
        anchors.centerIn: parent
        spacing: Theme.spacing
        BusyIndicator {
            anchors.horizontalCenter: parent.horizontalCenter
            running: root.busy
            width: 36; height: 36
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: root.text
            color: Theme.text
            font.pixelSize: 13
        }
    }
}
