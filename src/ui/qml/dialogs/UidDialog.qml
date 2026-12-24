import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The Device Info UID page: on an NVR that has the UID switch an admin gets
// the switch and its warning; the UID with a copy button, its QR code and
// "Save to Album" show while the UID is visible, else "Not enabled.".
AppDialog {
    id: dlg
    width: Math.min(460, (Overlay.overlay ? Overlay.overlay.width : 460) - 80)

    property int deviceRow: -1
    property string uid: ""
    property string deviceName: ""
    property bool switchSupported: false
    property bool canManage: false
    property bool p2pEnabled: false
    property bool busy: false
    readonly property bool uidVisible: !switchSupported || p2pEnabled
    readonly property string qrUrl: uidVisible && uid.length > 0 ? Devices.uidQrDataUrl(uid) : ""
    signal p2pChanged()

    title: qsTr("UID")

    // Copy to the clipboard through a hidden text edit (QML has no clipboard API).
    TextEdit { id: clip; visible: false }
    function copyUid() {
        clip.text = dlg.uid;
        clip.selectAll();
        clip.copy();
        note.text = qsTr("Copied");
    }

    FileDialog {
        id: saveQr
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("PNG image (*.png)")]
        currentFile: "file:///uid_qrcode_" + dlg.uid + ".png"
        onAccepted: note.text = Devices.saveUidQr(dlg.uid, dlg.deviceName, selectedFile.toString())
                                ? qsTr("Saved") : qsTr("Couldn't save the picture")
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== dlg.deviceRow || command !== "feature:p2p" || !dlg.busy)
                return;
            dlg.busy = false;
            if (!ok)
                note.text = qsTr("Operation failed. Try again.");
            dlg.p2pChanged();
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 12
        RowLayout {
            visible: dlg.switchSupported && dlg.canManage
            Layout.fillWidth: true
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text { text: qsTr("Enable UID"); color: Theme.text; font.pixelSize: 14 }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Lets apps reach this device over the internet by its UID.")
                    color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.Wrap
                }
            }
            ToggleSwitch {
                checked: dlg.p2pEnabled
                enabled: !dlg.busy
                accessibleName: qsTr("Enable UID")
                onToggled: (on) => {
                    dlg.busy = true;
                    note.text = "";
                    Devices.writeFeature(dlg.deviceRow, "p2p", { "enable": on });
                }
            }
        }
        Text {
            visible: dlg.switchSupported && dlg.canManage
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.dangerText; font.pixelSize: 12
            text: qsTr("With UID off, the device only works on your own network: no access, alerts or sharing from outside.")
                  + "\n" + qsTr("UID lets you reach the device from anywhere, over an encrypted connection.")
        }
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 6
            Text {
                text: dlg.uidVisible ? dlg.uid : qsTr("Not enabled.")
                color: Theme.textSoft; font.pixelSize: 16
            }
            ActionButton { visible: dlg.uidVisible && dlg.uid.length > 0; text: qsTr("Copy"); onClicked: dlg.copyUid() }
        }
        Image {
            visible: dlg.qrUrl.length > 0
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 240
            Layout.preferredHeight: 240
            source: dlg.qrUrl
            smooth: false
        }
        ActionButton {
            visible: dlg.qrUrl.length > 0
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("Save QR Code…")
            onClicked: saveQr.open()
        }
        Text { id: note; Layout.alignment: Qt.AlignHCenter; color: Theme.textMuted; font.pixelSize: 12; text: "" }
        ActionButton { Layout.alignment: Qt.AlignRight; text: qsTr("Close"); onClicked: dlg.close() }
    }
    onOpened: note.text = ""
}
