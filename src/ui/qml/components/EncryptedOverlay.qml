import QtQuick
import QtQuick.Controls
import ReolinkApp
import ReolinkApp.Core

// The lock, "The file is encrypted." and a View button that asks for the
// code.
Rectangle {
    id: root
    property bool compact: false
    signal view()
    color: "#b0000000"
    Column {
        anchors.centerIn: parent
        spacing: root.compact ? 4 : 8
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: "🔒"; font.pixelSize: root.compact ? 22 : 36; color: "white"
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("The file is encrypted."); color: "white"; font.pixelSize: 13
        }
        ActionButton {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("View")
            onClicked: root.view()
        }
    }
    // Swallow clicks so the video below doesn't toggle play/pause.
    MouseArea { anchors.fill: parent; z: -1; acceptedButtons: Qt.AllButtons }
}
