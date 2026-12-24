import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The NVR / Home Hub downloads its Wi-Fi diagnosis (wire 357;
// Devices.deviceLogs "networkDiagnosis") and the result is shown line by
// line. "Diagnosing..." while it runs, the error state with Retry on a
// failure; "Open Folder" shows the result files.
AppDialog {
    id: dlg
    width: Math.min(820, (Overlay.overlay ? Overlay.overlay.width : 820) - 80)
    height: Math.min(680, (Overlay.overlay ? Overlay.overlay.height : 680) - 60)

    property int deviceRow: -1
    property bool loading: false
    property bool failed: false
    property string text: ""
    property string path: ""

    title: loading ? qsTr("Diagnosing...") : qsTr("Diagnosis")

    function start() {
        loading = true;
        failed = false;
        text = "";
        path = "";
        Devices.deviceLogs(deviceRow, "networkDiagnosis", {});
    }
    function openFor(row) {
        deviceRow = row;
        open();
        start();
    }

    Connections {
        target: Devices
        enabled: dlg.visible && dlg.loading
        function onDeviceLogsDone(row, action, r) {
            if (row !== dlg.deviceRow || action !== "networkDiagnosis")
                return;
            dlg.loading = false;
            dlg.failed = r.error !== undefined;
            dlg.text = r.text || "";
            dlg.path = r.path || "";
        }
    }

    contentItem: ColumnLayout {
        spacing: 10
        ColumnLayout {
            visible: dlg.loading
            Layout.fillWidth: true
            Layout.fillHeight: true
            Item { Layout.fillHeight: true }
            BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: dlg.loading }
            Text {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Checking the Wi-Fi…")
                color: Theme.textMuted; font.pixelSize: 13
            }
            Item { Layout.fillHeight: true }
        }
        ColumnLayout {
            visible: !dlg.loading && dlg.failed
            Layout.fillWidth: true
            Layout.fillHeight: true
            Item { Layout.fillHeight: true }
            Text {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Operation failed. Please try again.")
                color: Theme.textMuted; font.pixelSize: 13
            }
            ActionButton { Layout.alignment: Qt.AlignHCenter; text: qsTr("Retry"); onClicked: dlg.start() }
            Item { Layout.fillHeight: true }
        }
        ScrollView {
            visible: !dlg.loading && !dlg.failed
            Layout.fillWidth: true
            Layout.fillHeight: true
            TextArea {
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.NoWrap
                text: dlg.text
                color: Theme.text
                font.family: "monospace"
                font.pixelSize: 12
                background: Rectangle { color: Theme.surfaceAlt; radius: Theme.radius }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ActionButton {
                visible: !dlg.loading && !dlg.failed && dlg.path.length > 0
                text: qsTr("Open Folder")
                onClicked: Qt.openUrlExternally("file://" + dlg.path.substring(0, dlg.path.lastIndexOf("/")))
            }
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Close"); onClicked: dlg.close() }
        }
    }
}
