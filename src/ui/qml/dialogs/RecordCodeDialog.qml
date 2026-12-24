import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Title "Encryption Code", the field's tip "Code hint: <prompt>" (the 431
// reply's prompt), a password field ("Please input", not empty, at most 63),
// Cancel / Confirm. Confirm sends the code (type RECORD = 508): a 431 says
// "That's not the right encryption code.", any other failure "Decryption
// failed"; success closes and `decrypted` fires, so the caller plays the file
// again.
AppDialog {
    id: dlg
    property int deviceRow: -1
    property string prompt: ""
    property string fileName: ""
    property string error: ""
    property bool trying: false
    signal decrypted()

    function ask(row, info) {
        deviceRow = row;
        prompt = info && info.prompt ? info.prompt : "";
        fileName = info && info.fileName ? info.fileName : "";
        error = "";
        trying = false;
        codeField.text = "";
        open();
        codeField.forceActiveFocus();
    }
    function confirm() {
        if (trying) return;
        if (codeField.text === "") { error = qsTr("Can't be blank"); return; }
        trying = true;
        Devices.decryptRecording(deviceRow, codeField.text, fileName);
    }

    width: 400
    // Cancelling is blocked while the try is running.
    closePolicy: trying ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    title: qsTr("Encryption Code")
    contentItem: ColumnLayout {
        spacing: 8
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Code hint") + ": " + dlg.prompt; color: Theme.textMuted; font.pixelSize: 12
        }
        AppTextField {
            id: codeField
            Layout.fillWidth: true
            echoMode: TextInput.Password
            maximumLength: 63
            enabled: !dlg.trying
            placeholderText: qsTr("Please input")
            onTextChanged: dlg.error = ""
            onAccepted: dlg.confirm()
        }
        Text {
            visible: dlg.error !== ""
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: dlg.error; color: Theme.danger; font.pixelSize: 12
        }
    }
    footer: DialogButtonBox {
        buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
        background: Item {}
        ActionButton { text: qsTr("Cancel"); enabled: !dlg.trying; DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
        ActionButton {
            text: dlg.trying ? qsTr("Checking…") : qsTr("Confirm")
            enabled: !dlg.trying
            onClicked: dlg.confirm()
        }
    }

    Connections {
        target: Devices
        enabled: dlg.visible
        function onRecordingDecryptDone(row, ok, mismatch) {
            if (row !== dlg.deviceRow || !dlg.trying) return;
            dlg.trying = false;
            if (!ok) {
                dlg.error = mismatch ? qsTr("That's not the right encryption code.")
                                     : qsTr("Decryption failed");
                return;
            }
            dlg.close();
            dlg.decrypted();
        }
    }
}
