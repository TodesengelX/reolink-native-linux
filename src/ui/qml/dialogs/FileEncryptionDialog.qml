import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The File Encryption steps (feature "recEncCfg").
// - auth: the login password, checked against the saved one: blank -> "Can't
//   be blank", else "Incorrect password". A LAN login is never a cloud
//   device, so every action asks.
// - type set / reset then go to code; pwdValid writes {mode 2, enable on} and
//   closes, or says "Operation failed."; close writes {mode 2, enable off}:
//   "File encryption disabled.", or "Operation failed." with the "File
//   encryption couldn't be turned off." Retry / Cancel dialog.
// - code: rule text, code + confirm (password inputs) and hint, max 63 each;
//   Save only when all three are filled. Code checks (on leaving the field
//   and on Save, Y): under 8 characters; a leading / trailing space or two
//   spaces in a row; fewer than three of digits, lower case, upper case's
//   special set. Confirm must match; the hint can't be blank or the code.
//   Save writes {mode 3, enable on, key, prompt}, re-reads, then shows
//   result; a failure says "Operation failed. Please try again."
// - result (no back gesture): set -> "File encryption enabled", reset ->
//   "Reset Successful", the stored-code note, Done and "Copy the code".
AppDialog {
    id: dlg
    width: Math.min(460, (Overlay.overlay ? Overlay.overlay.width : 460) - 80)
    closePolicy: step === "result" || busy ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property int deviceRow: -1
    property string deviceWord: ""
    property int keyMax: 63
    property string sessionKey: ""
    property string sessionPrompt: ""
    property string type: "set"          // set | reset | pwdValid | close
    property string step: "auth"         // auth | code | result | closeFailed
    property bool busy: false
    property string pendingOp: ""        // enable | close | code
    property string savedCode: ""
    signal codeSaved(string code, string hint)
    signal notice(string text)

    function openFor(t) {
        dlg.type = t;
        dlg.step = "auth";
        dlg.busy = false;
        dlg.pendingOp = "";
        dlg.savedCode = "";
        pwd.text = ""; pwdErr.text = "";
        code.text = ""; confirm.text = ""; hint.text = "";
        codeErr.text = ""; confirmErr.text = ""; hintErr.text = ""; failNote.text = "";
        dlg.open();
    }

    title: step === "auth" ? qsTr("Authentication")
         : step === "code" ? qsTr("Encryption Code")
         : step === "closeFailed" ? qsTr("File encryption couldn't be turned off.")
         : ""

    component Field: AppTextField {
        Layout.fillWidth: true
        enabled: !dlg.busy
    }
    component ErrorText: Text {
        Layout.fillWidth: true
        visible: text.length > 0
        color: Theme.danger; font.pixelSize: 11; wrapMode: Text.WordWrap
    }

    // ---- the writes -------------------------------------------------------
    function write(op, value) {
        dlg.busy = true;
        dlg.pendingOp = op;
        // The store's earlier fields of this session go along (see the card).
        if (value.key === undefined && dlg.sessionKey.length > 0) {
            value.key = dlg.sessionKey;
            value.prompt = dlg.sessionPrompt;
        }
        Devices.writeFeature(dlg.deviceRow, "recEncCfg", value);
    }
    function enableNow() { write("enable", { "mode": 2, "enable": true }); }
    function closeNow() { write("close", { "mode": 2, "enable": false }); }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== dlg.deviceRow || command !== "feature:recEncCfg" || !dlg.busy)
                return;
            dlg.busy = false;
            const op = dlg.pendingOp;
            dlg.pendingOp = "";
            if (op === "enable") {
                if (!ok)
                    dlg.notice(qsTr("Operation failed."));
                dlg.close();
            } else if (op === "close") {
                if (ok) {
                    dlg.notice(qsTr("File encryption disabled."));
                    dlg.close();
                } else {
                    dlg.notice(qsTr("Operation failed."));
                    dlg.step = "closeFailed";
                }
            } else if (op === "code") {
                if (ok) {
                    dlg.codeSaved(dlg.savedCode, hint.text);
                    dlg.step = "result";
                } else {
                    failNote.text = qsTr("Operation failed. Please try again.");
                }
            }
        }
    }

    function verify() {
        if (pwd.text.length === 0) {
            pwdErr.text = qsTr("Can't be blank");
            return;
        }
        if (!Devices.checkPassword(dlg.deviceRow, pwd.text)) {
            pwdErr.text = qsTr("Incorrect password");
            return;
        }
        pwd.text = "";
        if (dlg.type === "set" || dlg.type === "reset") {
            dlg.step = "code";
            code.forceActiveFocus();
        } else if (dlg.type === "pwdValid") {
            dlg.enableNow();
        } else {
            dlg.closeNow();
        }
    }

    // ---- validators -------------------------------------------------------
    // The device's special characters; its ")-+" is a range, which is why * and
    // + are listed twice.
    readonly property var classes: [/[0-9]/, /[a-z]/, /[A-Z]/, /[~!@#$%^&*()*+\\\/\[\]{}:;'",.<>?`|]/]
    function checkCode() {
        var x = code.text;
        if (x.length < 8) {
            codeErr.text = qsTr("At least %1 characters").arg(8);
            return false;
        }
        if (!/^(?!.*\s\s).*$/.test(x) || !/^\S(.*\S)?$/.test(x)) {
            codeErr.text = qsTr("No space at the start or end, and no two spaces in a row.");
            return false;
        }
        var n = 0;
        for (var i = 0; i < dlg.classes.length; i++)
            if (dlg.classes[i].test(x))
                n++;
        if (n < 3) {
            codeErr.text = qsTr("Mix at least three of these: capital letters, small letters, digits, special characters.");
            return false;
        }
        codeErr.text = "";
        return true;
    }
    function checkConfirm() {
        if (confirm.text.length === 0) {
            confirmErr.text = "";
            return false;
        }
        if (confirm.text !== code.text) {
            confirmErr.text = qsTr("The two codes are different.");
            return false;
        }
        confirmErr.text = "";
        return true;
    }
    function checkHint() {
        if (hint.text.length === 0) {
            hintErr.text = qsTr("Can't be blank");
            return false;
        }
        if (hint.text === code.text) {
            hintErr.text = qsTr("Don't use the code itself as the hint.");
            return false;
        }
        hintErr.text = "";
        return true;
    }
    function save() {
        failNote.text = "";
        if (!(checkCode() && checkConfirm() && checkHint()))
            return;
        dlg.savedCode = code.text;
        write("code", { "mode": 3, "enable": true, "key": code.text, "prompt": hint.text });
    }

    // Copy to the clipboard through a hidden text edit (QML has no clipboard API).
    TextEdit { id: clip; visible: false }
    function copyCode() {
        clip.text = dlg.savedCode;
        clip.selectAll();
        clip.copy();
        clip.text = "";
        copied.text = qsTr("Copied");
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

        // ---- auth ----
        Field {
            id: pwd
            visible: dlg.step === "auth"
            placeholderText: qsTr("Enter device password")
            echoMode: TextInput.Password
            onTextEdited: pwdErr.text = ""
            onAccepted: dlg.verify()
        }
        ErrorText { id: pwdErr }

        // ---- code ----
        Text {
            visible: dlg.step === "code"
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.textMuted; font.pixelSize: 12
            text: qsTr("The code needs 8 to 63 characters and at least three of these: capital letters, small letters, digits, special characters. Only English letters work.")
        }
        Field {
            id: code
            visible: dlg.step === "code"
            maximumLength: dlg.keyMax
            placeholderText: qsTr("Encryption Code")
            echoMode: TextInput.Password
            onEditingFinished: if (dlg.step === "code" && !dlg.busy) dlg.checkCode()
        }
        ErrorText { id: codeErr }
        Field {
            id: confirm
            visible: dlg.step === "code"
            maximumLength: dlg.keyMax
            placeholderText: qsTr("Confirm encryption code")
            echoMode: TextInput.Password
            onEditingFinished: if (dlg.step === "code" && !dlg.busy) dlg.checkConfirm()
        }
        ErrorText { id: confirmErr }
        Field {
            id: hint
            visible: dlg.step === "code"
            maximumLength: dlg.keyMax
            placeholderText: qsTr("Code hint")
            onEditingFinished: if (dlg.step === "code" && !dlg.busy) dlg.checkHint()
        }
        ErrorText { id: hintErr }
        ErrorText { id: failNote }

        // ---- result ----
        Text {
            visible: dlg.step === "result"
            Layout.alignment: Qt.AlignHCenter
            text: "✔"
            color: Theme.accent; font.pixelSize: 56
        }
        Text {
            visible: dlg.step === "result"
            Layout.alignment: Qt.AlignHCenter
            text: dlg.type === "set" ? qsTr("File encryption enabled") : qsTr("Reset Successful")
            color: Theme.text; font.pixelSize: 16; font.weight: Font.DemiBold
        }
        Text {
            visible: dlg.step === "result"
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            color: Theme.textMuted; font.pixelSize: 13
            text: qsTr("The code is kept nowhere but on %1, and a factory reset of %2 wipes it. Write it down somewhere safe.")
                  .arg(dlg.deviceWord).arg(dlg.deviceWord)
        }
        Text { id: copied; visible: dlg.step === "result" && text.length > 0; Layout.alignment: Qt.AlignHCenter
               color: Theme.textMuted; font.pixelSize: 12; text: "" }

        // ---- buttons ----
        RowLayout {
            Layout.alignment: Qt.AlignRight
            spacing: 8
            BusyIndicator { visible: dlg.busy; running: dlg.busy; implicitWidth: 24; implicitHeight: 24 }
            ActionButton {
                visible: dlg.step === "auth" || dlg.step === "code" || dlg.step === "closeFailed"
                enabled: !dlg.busy
                text: qsTr("Cancel")
                onClicked: dlg.close()
            }
            ActionButton {
                visible: dlg.step === "auth"
                enabled: !dlg.busy
                primary: true
                text: qsTr("OK")
                onClicked: dlg.verify()
            }
            ActionButton {
                visible: dlg.step === "code"
                enabled: !dlg.busy && code.text.length > 0 && confirm.text.length > 0 && hint.text.length > 0
                primary: true
                text: qsTr("Save")
                onClicked: dlg.save()
            }
            ActionButton {
                visible: dlg.step === "closeFailed"
                enabled: !dlg.busy
                primary: true
                text: qsTr("Retry")
                onClicked: dlg.closeNow()
            }
            ActionButton {
                visible: dlg.step === "result"
                text: qsTr("Copy the code")
                onClicked: dlg.copyCode()
            }
            ActionButton {
                visible: dlg.step === "result"
                primary: true
                text: qsTr("Done")
                onClicked: dlg.close()
            }
        }
    }
    onOpened: pwd.forceActiveFocus()
    onClosed: {
        pwd.text = ""; code.text = ""; confirm.text = ""; hint.text = "";
        dlg.savedCode = ""; copied.text = "";
    }
}
