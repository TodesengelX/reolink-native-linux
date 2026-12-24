import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// It stands in for the controls while the camera sweeps: our own panorama
// shows its progress and "Cancel Panorama"; another user's only says the PTZ
// is unavailable.
Rectangle {
    id: busy
    property int deviceRow: -1
    property int lens: -1
    property string busyState: ""   // Devices.panoramaBusyState
    property int percent: 0
    property bool confirmStop: false
    implicitHeight: col.implicitHeight + 24
    radius: 10
    color: Theme.surface
    onBusyStateChanged: if (busyState === "") confirmStop = false

    ColumnLayout {
        id: col
        anchors.fill: parent
        anchors.margins: 12
        spacing: 8
        BusyIndicator {
            Layout.alignment: Qt.AlignHCenter
            implicitWidth: 32
            implicitHeight: 32
            running: busy.busyState !== ""
        }
        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: Theme.text
            font.pixelSize: 13
            font.bold: busy.busyState !== "thirdParty"
            text: busy.busyState === "selfChecking" ? qsTr("Calibrating...")
                : busy.busyState === "generating" ? qsTr("Generating… %1").arg(Math.max(0, Math.min(100, busy.percent)) + "%")
                : qsTr("Someone else is making a panorama right now. You can use %1 afterward.").arg(qsTr("PTZ"))
        }
        Text {
            visible: busy.busyState !== "thirdParty"
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: Theme.textMuted
            font.pixelSize: 11
            text: qsTr("%1 is temporarily unavailable.").arg(qsTr("PTZ"))
        }
        ActionButton {
            visible: busy.busyState !== "thirdParty" && !busy.confirmStop
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("Cancel Panorama")
            onClicked: busy.confirmStop = true
        }
        ColumnLayout {
            visible: busy.busyState !== "thirdParty" && busy.confirmStop
            Layout.fillWidth: true
            spacing: 6
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.text
                font.pixelSize: 12
                font.bold: true
                text: qsTr("Stop generating panorama?")
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.textMuted
                font.pixelSize: 11
                text: qsTr("Progress will be lost.")
            }
            Row {
                spacing: 6
                ActionButton { text: qsTr("Cancel"); onClicked: busy.confirmStop = false }
                ActionButton {
                    text: qsTr("Stop")
                    primary: true
                    onClicked: {
                        busy.confirmStop = false;
                        Devices.panoramaStitchStop(busy.deviceRow, busy.lens);
                    }
                }
            }
        }
    }
}
