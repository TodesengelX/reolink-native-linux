import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The Add User and Change Password pages, over the Baichuan user list (cmd
// 59). A new password needs 8 to 31 characters with a special one among them
// (checkPwd; the recorder's camera list uses it too). The changed user with
// its action (add or modify), every other user as read (action none).
AppDialog {
    id: dialog
    defaultButton: defaultBtn
    form: true
    width: 460

    property int deviceRow: -1
    property string mode: "add"          // "add" | "password" | "channel"
    property string hostLabel: ""        // channel: the NVR's model or name
    property bool verified: false        // channel: the NVR password passed
    readonly property bool authStep: mode === "channel" && !verified
    readonly property string featureName: mode === "channel" ? "chPassword" : "userCfg"
    property string userLevel: "normal"  // add: the section's level
    property var target: null            // password: {userName, userLevel}
    property bool verifyCurrent: false   // password: the login user's own
    property bool updateLocal: false     // password: re-save this client's password
    property var users: []               // the list as read (userCfg.user)
    property var range: ({})             // userCfg.range
    property bool busy: false
    property string failure: ""

    readonly property var nameRange: range.userName || { min: 1, max: 31, whiteList: "" }
    readonly property var pwdRange: range.password || { min: 8, max: 31, whiteList: "" }

    // 1 weak, 2 medium, 3 strong.
    property int strength: 1

    title: mode === "add" ? (userLevel === "normal" ? qsTr("Add User") : qsTr("Add Admin"))
         : authStep ? qsTr("NVR Authentication")
         : mode === "channel" ? qsTr("Change Device Password")
         : qsTr("Change Password")

    component Field: AppTextField {
        Layout.fillWidth: true
        enabled: !dialog.busy
    }
    component ErrorText: Text {
        Layout.fillWidth: true
        visible: text.length > 0
        color: Theme.danger; font.pixelSize: 11; wrapMode: Text.WordWrap
    }
    component GroupTitle: Text {
        Layout.fillWidth: true
        color: Theme.textMuted; font.pixelSize: 12; font.weight: Font.DemiBold
        wrapMode: Text.WordWrap
    }

    readonly property string specialChars: "!#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"
    function inList(s, whiteList) {
        // ^[<escaped list>]+$
        var p = whiteList.replace(/[-[\]{}()*+?.,\\^$|#\s]/g, "\\$&");
        return new RegExp("^[" + p + "]+$").test(s);
    }
    function noIllegalSpace(s) { return /^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(s); }
    function classes(s) {
        return [/[a-z]/.test(s), /[A-Z]/.test(s), /[0-9]/.test(s),
                /[-!"#$%&'()*+,.\\/:;<=>?@[\]^_`|{}~ ]/.test(s)].filter(function (b) { return b; }).length;
    }
    function hasSpecialChar(s) { return s.split("").some(c => dialog.specialChars.indexOf(c) >= 0); }
    function calcStrength(s) {
        if (s.length < dialog.pwdRange.min) return 1;
        var n = classes(s);
        return n === 4 ? 3 : n === 3 ? 2 : 1;
    }
    function checkUserName(s) {
        var low = s.toLowerCase();
        if (low.indexOf("root") >= 0 || low.indexOf("admin") >= 0)
            return qsTr("Username cannot be root.");
        if (s.trim().length === 0)
            return qsTr("Can't be blank");
        var r = dialog.nameRange;
        if (s.length < r.min || s.length > r.max || (r.whiteList && !inList(s, r.whiteList)))
            return qsTr("Invalid Format");
        return "";
    }
    // The live check on each field: "" when the password is fine.
    function checkPwd(s) {
        var r = dialog.pwdRange;
        if (s.trim().length === 0) return qsTr("Can't be blank");
        if (!noIllegalSpace(s))
            return qsTr("No space at the start or end, and no two spaces in a row.");
        if (s.length < r.min) return qsTr("Use %1 characters or more.").arg(r.min);
        if (s.length > r.max) return qsTr("Use 31 characters or fewer.");
        if (!/^[ -~]+$/.test(s)) return qsTr("Invalid Format"); // plain keyboard characters only
        if (!hasSpecialChar(s)) return qsTr("Add a special character, such as ! # or @.");
        return "";
    }
    // sameAsOld stands in for comparing with the saved password, which never
    // reaches QML.
    function checkDouble(name, pwd, confirm, sameAsOld) {
        var blankConfirm = confirm === "" ? qsTr("Can't be blank") : "";
        if (pwd === name) return [qsTr("Password cannot be username."), blankConfirm];
        if (sameAsOld) return [qsTr("That's your current password. Choose another one."), blankConfirm];
        var e = checkPwd(pwd);
        if (e.length > 0) return [e, blankConfirm];
        if (pwd !== confirm)
            return ["", confirm === "" ? qsTr("Can't be blank") : qsTr("The two passwords are different.")];
        return ["", ""];
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 8

        // Add: the username group.
        GroupTitle {
            visible: dialog.mode === "add"
            text: dialog.userLevel === "normal" ? qsTr("Set username") : qsTr("Set admin username")
        }
        Field {
            id: nameField
            visible: dialog.mode === "add"
            placeholderText: qsTr("Enter username")
            maximumLength: 31
        }
        ErrorText { id: nameErr }

        // Channel, step 1: the NVR's model (or name) and its password.
        GroupTitle { visible: dialog.authStep; text: dialog.hostLabel }
        Field {
            id: hostPwdField
            visible: dialog.authStep
            placeholderText: qsTr("Enter NVR password")
            echoMode: TextInput.Password
            onTextEdited: hostPwdErr.text = ""
            onAccepted: dialog.verifyHost()
        }
        ErrorText { id: hostPwdErr }

        // Change password: the account it applies to.
        GroupTitle {
            visible: (dialog.mode === "password" || (dialog.mode === "channel" && !dialog.authStep)) && dialog.target !== null
            text: dialog.target ? dialog.target.userName : ""
        }
        Field {
            id: oldField
            visible: dialog.mode === "password" && dialog.verifyCurrent
            placeholderText: qsTr("Enter current password")
            echoMode: TextInput.Password
            onTextEdited: oldErr.text = text.trim().length === 0 ? qsTr("Can't be blank") : ""
        }
        ErrorText { id: oldErr }

        GroupTitle { visible: dialog.mode === "add"; text: qsTr("Create Password"); Layout.topMargin: 6 }
        Field {
            id: pwdField
            visible: !dialog.authStep
            placeholderText: dialog.mode === "add" ? qsTr("Enter password") : qsTr("Enter new password")
            echoMode: TextInput.Password
            maximumLength: 31
            onTextEdited: { dialog.strength = dialog.calcStrength(text); pwdErr.text = dialog.checkPwd(text); }
        }
        ErrorText { id: pwdErr }
        Field {
            id: confirmField
            visible: !dialog.authStep
            placeholderText: qsTr("Confirm password")
            echoMode: TextInput.Password
            maximumLength: 31
            onTextEdited: confirmErr.text = dialog.checkPwd(text)
        }
        ErrorText { id: confirmErr }

        // The strength meter under the confirm field, once a password is typed.
        ColumnLayout {
            visible: pwdField.text.length > 0
            Layout.fillWidth: true
            spacing: 4
            RowLayout {
                Layout.fillWidth: true
                spacing: 4
                Repeater {
                    model: 3
                    Rectangle {
                        required property int index
                        Layout.fillWidth: true
                        implicitHeight: 4
                        radius: 2
                        color: index < dialog.strength
                               ? (dialog.strength === 1 ? Theme.danger : dialog.strength === 2 ? "#e0a030" : "#3fb950")
                               : Theme.surfaceAlt
                    }
                }
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Password strength: %1").arg(dialog.strength === 3 ? qsTr("Strong")
                                                     : dialog.strength === 2 ? qsTr("Medium")
                                                     : qsTr("Easy to guess. A stronger password would be safer."))
                color: Theme.textMuted; font.pixelSize: 11; wrapMode: Text.WordWrap
            }
        }

        Text {
            visible: !dialog.authStep
            Layout.fillWidth: true
            Layout.topMargin: 4
            text: qsTr("Use %1 to %2 characters, with at least one special character: %3")
                  .arg(dialog.pwdRange.min).arg(dialog.pwdRange.max).arg(dialog.specialChars)
            color: Theme.textMuted; font.pixelSize: 11; wrapMode: Text.WordWrap
        }
        ErrorText { text: dialog.failure }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            Item { Layout.fillWidth: true }
            BusyIndicator { visible: dialog.busy; running: visible; implicitWidth: 24; implicitHeight: 24 }
            ActionButton { text: qsTr("Cancel"); enabled: !dialog.busy; onClicked: dialog.close() }
            ActionButton {
                id: defaultBtn
                text: dialog.authStep ? qsTr("Access") : qsTr("Save")
                enabled: !dialog.busy; primary: true
                onClicked: dialog.authStep ? dialog.verifyHost() : dialog.save()
            }
        }
    }

    function clearFields() {
        nameField.text = ""; oldField.text = ""; pwdField.text = ""; confirmField.text = "";
        nameErr.text = ""; oldErr.text = ""; pwdErr.text = ""; confirmErr.text = "";
        hostPwdField.text = ""; hostPwdErr.text = ""; dialog.verified = false;
        dialog.failure = ""; dialog.busy = false; dialog.strength = 1;
    }
    onOpened: {
        clearFields();
        (mode === "add" ? nameField : mode === "channel" ? hostPwdField
                        : (verifyCurrent ? oldField : pwdField)).forceActiveFocus();
    }

    // Blank -> "Can't be blank"; against the NVR's saved password, else
    // "Incorrect password".
    function verifyHost() {
        if (hostPwdField.text.trim().length === 0) {
            hostPwdErr.text = qsTr("Can't be blank");
            return;
        }
        if (!Devices.checkPassword(dialog.deviceRow, hostPwdField.text)) {
            hostPwdErr.text = qsTr("Incorrect password");
            return;
        }
        hostPwdField.text = "";
        dialog.verified = true;
        pwdField.forceActiveFocus();
    }
    onClosed: clearFields()

    // Every user as read, without a password or action.
    function baseList() {
        var out = [];
        for (var i = 0; i < dialog.users.length; i++)
            out.push({ userName: dialog.users[i].userName, userLevel: dialog.users[i].userLevel });
        return out;
    }

    function save() {
        dialog.failure = "";
        if (dialog.mode === "channel") {
            // The one user, action modify.
            var ce = checkDouble(dialog.target.userName, pwdField.text, confirmField.text, false);
            pwdErr.text = ce[0]; confirmErr.text = ce[1];
            if (ce[0].length > 0 || ce[1].length > 0)
                return;
            dialog.busy = true;
            Devices.writeFeature(dialog.deviceRow, "chPassword",
                                 { "user": [{ userName: dialog.target.userName, password: pwdField.text,
                                              action: "modify" }] });
            return;
        }
        var list = baseList();
        if (dialog.mode === "add") {
            var ne = checkUserName(nameField.text);
            var pe = checkDouble(nameField.text, pwdField.text, confirmField.text, false);
            nameErr.text = ne; pwdErr.text = pe[0]; confirmErr.text = pe[1];
            if (ne.length > 0 || pe[0].length > 0 || pe[1].length > 0)
                return;
            list.push({ userLevel: dialog.userLevel, userName: nameField.text,
                        password: pwdField.text, action: "add" });
        } else {
            var t = dialog.target;
            var oe = "";
            if (dialog.verifyCurrent) {
                if (oldField.text.trim().length === 0) oe = qsTr("Can't be blank");
                else if (!Devices.checkPassword(dialog.deviceRow, oldField.text)) oe = qsTr("Old password is incorrect.");
            }
            var sameAsOld = dialog.verifyCurrent && Devices.checkPassword(dialog.deviceRow, pwdField.text);
            var de = checkDouble(t.userName, pwdField.text, confirmField.text, sameAsOld);
            oldErr.text = oe; pwdErr.text = de[0]; confirmErr.text = de[1];
            if (oe.length > 0 || de[0].length > 0 || de[1].length > 0)
                return;
            var entry = { userName: t.userName, password: pwdField.text, userLevel: t.userLevel, action: "modify" };
            var idx = -1;
            for (var i = 0; i < list.length; i++)
                if (list[i].userName === t.userName) idx = i;
            if (idx < 0) list = [entry];
            else list[idx] = entry;
        }
        dialog.pendingPassword = pwdField.text;
        dialog.busy = true;
        Devices.writeFeature(dialog.deviceRow, "userCfg", { "user": list });
    }
    property string pendingPassword: ""

    Connections {
        target: Devices
        enabled: dialog.busy
        function onSettingApplied(row, command, ok, error) {
            if (row !== dialog.deviceRow || command !== "feature:" + dialog.featureName)
                return;
            dialog.busy = false;
            if (!ok) {
                dialog.failure = qsTr("Operation failed. Please try again.");
                return;
            }
            // The device password signed in with is saved again.
            if (dialog.mode === "password" && dialog.updateLocal)
                Devices.updateCredentials(dialog.deviceRow, "", dialog.pendingPassword);
            dialog.pendingPassword = "";
            dialog.close();
        }
    }
}
