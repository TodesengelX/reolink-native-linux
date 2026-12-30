import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A Home Hub camera's "Switch to another network". Three views in one dialog.
// - list: the camera's scan list (wifiCfg.wifiList without the current
//   network), band and lock icons, the refresh button (re-reads wifiCfg),
//   "Searching..." while it runs, "No Wi-Fi scanned." when empty or after a
//   failed read; Manual Input below.
// - password: "Enter password for "<ssid>"", the same-network tip, 8-63
//   characters (then the space rule, then the length).
// - manual: Wi-Fi Name and password, the tip and, with a 2.4 / 5 GHz-only
//   preference, the "Do not enter … Wi-Fi" note. Save stays off while the
//   trimmed name is empty. A network picked from the list first passes the
//   band check; an open one skips the password. The card asks for
//   confirmation and does the switch. With hubMode false it serves a
//   standalone camera's Wi-Fi (CameraWifiCard): the list section is "Switch
//   Wi-Fi", the manual view is Add Other Network without the hub's
//   same-network tip, and with testButton the reminder and "Save after
//   successful test." below the fields.
AppDialog {
    id: dlg
    form: true
    width: 480

    property var networks: []
    property bool scanning: false
    property bool scanFailed: false
    property string freqPolicy: ""
    property bool rangeHasAuto: false // freqPolicyRange includes auto
    property string view: "list"
    property bool hubMode: true
    property bool testButton: false
    property var picked: null
    signal refresh()
    // item: the list entry, or null for manual input.
    signal submit(string ssid, string password, var item)
    signal bandConflict(string message)
    // The manual view's "Save after successful test." (camera mode).
    signal testAndSave(string ssid, string password)

    readonly property int nameMax: 31
    readonly property int passwordMax: 63
    readonly property int passwordMin: 8

    title: !hubMode ? (view === "manual" ? qsTr("Manual Input") : qsTr("Switch Wi-Fi"))
           : view === "manual" ? qsTr("Manual Input") : view === "password" ? qsTr("Switch Wi-Fi") : qsTr("Switch the device Wi-Fi")

    function openList() {
        view = "list";
        picked = null;
        open();
    }

    function spacesOk(t) { return /^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(t); }
    function ssidError(v) {
        if (!v) return qsTr("Can't be blank");
        if (!spacesOk(v)) return qsTr("No space at the start or end, and no two spaces in a row.");
        var t = v.trim();
        if (t.length < 1 || t.length > nameMax) return qsTr("At most %1 characters").arg(nameMax);
        return "";
    }
    function passwordError(v) {
        if (!v || !v.trim()) return "";
        if (!spacesOk(v)) return qsTr("No space at the start or end, and no two spaces in a row.");
        var t = v.trim();
        if (t.length < passwordMin || t.length > passwordMax) return qsTr("The password needs 8 to 63 characters.");
        return "";
    }
    function freqTitle(f) { return f === "2.4g" ? qsTr("2.4G") : f === "5g" ? qsTr("5G") : ""; }
    function signalBars(level) { return "▂▄▆█".slice(0, Math.max(1, Math.min(4, level || 1))); }

    function pick(item) {
        if (!item || !item.ssid)
            return;
        if ((item.wifiFreq === "2.4g" && dlg.freqPolicy === "5gOnly")
                || (item.wifiFreq === "5g" && dlg.freqPolicy === "2.4gOnly")) {
            dlg.bandConflict(dlg.rangeHasAuto
                ? qsTr("This Wi-Fi isn't on the band you prefer, so the camera may lose it. Set the Wi-Fi preference to Auto first.")
                : qsTr("This Wi-Fi isn't on the band you prefer, so the camera may not connect."));
            return;
        }
        if (item.encrypt === "unEncrypted") {
            dlg.submit(item.ssid, "", item);
            return;
        }
        dlg.picked = item;
        pwdField.text = "";
        pwdErr.text = "";
        dlg.view = "password";
    }

    component Field: AppTextField {
        Layout.fillWidth: true
    }
    component ErrorText: Text {
        Layout.fillWidth: true
        visible: text.length > 0
        color: Theme.danger; font.pixelSize: 11; wrapMode: Text.WordWrap
    }
    component Note: Text {
        Layout.fillWidth: true
        color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
    }
    component Warn: Note { color: Theme.textSoft }

    contentItem: ColumnLayout {
        spacing: 8

        // ---- list ----
        RowLayout {
            visible: dlg.view === "list"
            Layout.fillWidth: true
            Note { text: dlg.scanning ? qsTr("Searching...") : "" }
            ActionButton { text: qsTr("Refresh"); enabled: !dlg.scanning; onClicked: dlg.refresh() }
        }
        Note {
            visible: dlg.view === "list" && !dlg.scanning && (dlg.networks.length === 0 || dlg.scanFailed)
            text: qsTr("No Wi-Fi scanned.")
        }
        ListView {
            id: list
            visible: dlg.view === "list" && !dlg.scanning && dlg.networks.length > 0 && !dlg.scanFailed
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 320)
            clip: true
            model: dlg.networks
            delegate: ItemDelegate {
                required property var modelData
                width: list.width
                onClicked: dlg.pick(modelData)
                contentItem: RowLayout {
                    spacing: 8
                    Text { text: modelData.ssid; color: Theme.text; font.pixelSize: 13; elide: Text.ElideRight
                           Layout.fillWidth: true }
                    Text { text: dlg.freqTitle(modelData.wifiFreq); color: Theme.textMuted; font.pixelSize: 11 }
                    Text { text: modelData.encrypt === "encrypt" ? "🔒" : ""; color: Theme.textMuted; font.pixelSize: 11 }
                    Text { text: dlg.signalBars(modelData.level); color: Theme.textSoft; font.pixelSize: 12 }
                }
            }
        }
        ActionButton {
            visible: dlg.view === "list"
            text: dlg.hubMode ? qsTr("Manual Input") : qsTr("Add Other Network")
            onClicked: {
                ssidField.text = "";
                manualPwd.text = "";
                ssidErr.text = "";
                manualPwdErr.text = "";
                dlg.view = "manual";
            }
        }

        // ---- password for a picked network ----
        Note {
            visible: dlg.view === "password"
            color: Theme.text
            text: dlg.picked ? qsTr("Enter password for \"%1\"").arg(dlg.picked.ssid) : ""
        }
        Field {
            id: pwdField
            visible: dlg.view === "password"
            placeholderText: qsTr("Wi-Fi Password")
            maximumLength: dlg.passwordMax
            echoMode: TextInput.Password
            onTextEdited: pwdErr.text = ""
        }
        ErrorText { id: pwdErr; visible: dlg.view === "password" && text.length > 0 }

        // ---- manual input ----
        Field {
            id: ssidField
            visible: dlg.view === "manual"
            placeholderText: qsTr("Wi-Fi Name")
            maximumLength: dlg.hubMode ? 32767 : dlg.nameMax
            onTextEdited: ssidErr.text = ""
            onEditingFinished: ssidErr.text = dlg.ssidError(text)
        }
        ErrorText { id: ssidErr; visible: dlg.view === "manual" && text.length > 0 }
        Field {
            id: manualPwd
            visible: dlg.view === "manual"
            placeholderText: qsTr("Wi-Fi Password")
            maximumLength: dlg.hubMode ? 32767 : dlg.passwordMax
            echoMode: TextInput.Password
            onTextEdited: manualPwdErr.text = ""
            onEditingFinished: manualPwdErr.text = dlg.passwordError(text)
        }
        ErrorText { id: manualPwdErr; visible: dlg.view === "manual" && text.length > 0 }

        Warn {
            visible: dlg.hubMode && dlg.view !== "list"
            text: "⚠ " + qsTr("The new Wi-Fi must be part of the network that %1 is on.").arg(qsTr("Home Hub"))
        }
        Warn {
            visible: dlg.view === "manual" && (dlg.freqPolicy === "5gOnly" || dlg.freqPolicy === "2.4gOnly")
            text: "⚠ " + qsTr("Don't enter the Wi-Fi of %1 itself. The camera may not connect.")
                  .arg(dlg.freqPolicy === "2.4gOnly" ? qsTr("5GHz") : qsTr("2.4GHz"))
        }
        // the reminder, then the test link.
        Note {
            visible: !dlg.hubMode && dlg.testButton && dlg.view === "manual"
            text: qsTr("This saves without trying the Wi-Fi first. If the name or password is wrong, you'll have to reset the camera.")
        }
        ActionButton {
            visible: !dlg.hubMode && dlg.testButton && dlg.view === "manual"
            text: qsTr("Save after successful test.")
            onClicked: {
                // $: validate, then test.
                var s = dlg.ssidError(ssidField.text), p = dlg.passwordError(manualPwd.text);
                ssidErr.text = s;
                manualPwdErr.text = p;
                if (!s && !p)
                    dlg.testAndSave(ssidField.text.trim(), manualPwd.text);
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            Item { Layout.fillWidth: true }
            ActionButton {
                text: dlg.view === "list" ? qsTr("Close") : qsTr("Back")
                onClicked: dlg.view === "list" ? dlg.close() : (dlg.view = "list")
            }
            ActionButton {
                visible: dlg.view !== "list"
                text: qsTr("Save")
                enabled: dlg.view === "password" || ssidField.text.trim().length > 0
                onClicked: {
                    if (dlg.view === "password") {
                        var e = dlg.passwordError(pwdField.text);
                        pwdErr.text = e;
                        if (!e)
                            dlg.submit(dlg.picked.ssid, pwdField.text, dlg.picked);
                    } else {
                        var s = dlg.ssidError(ssidField.text), p = dlg.passwordError(manualPwd.text);
                        ssidErr.text = s;
                        manualPwdErr.text = p;
                        // Passes the trimmed name.
                        if (!s && !p)
                            dlg.submit(dlg.hubMode ? ssidField.text : ssidField.text.trim(), manualPwd.text, null);
                    }
                }
            }
        }
    }
}
