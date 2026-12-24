import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Edit one band's Wi-Fi name and password on an NVR or Home Hub. Name not
// blank, no leading / trailing / double spaces, 1-31 characters after
// trimming, not the other band's name; password not blank, same space rule,
// 8-63 characters after trimming. Save is off while the trimmed name is
// empty; it asks first, then hands the untrimmed values to `saved`.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    form: true
    width: 460

    property string freqTitle: ""
    property string otherSsid: ""     // the other band's name; "" = none
    property bool nvr: false
    property bool busy: false
    signal saved(string ssid, string password)

    readonly property int nameMax: 31
    readonly property int passwordMax: 63
    readonly property int passwordMin: 8

    title: freqTitle

    function openFor(ap, freqLabel, other, isNvr) {
        freqTitle = freqLabel;
        otherSsid = other || "";
        nvr = isNvr;
        busy = false;
        ssidField.text = ap.ssid || "";
        pwdField.text = ap.password || "";
        pwdField.shown = false;
        ssidErr.text = "";
        pwdErr.text = "";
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
        if (!v) return qsTr("Can't be blank");
        if (!spacesOk(v)) return qsTr("No space at the start or end, and no two spaces in a row.");
        var t = v.trim();
        if (t.length < passwordMin || t.length > passwordMax) return qsTr("The password needs 8 to 63 characters.");
        return "";
    }
    // Both fields at once; the name error wins.
    function validate() {
        var s = ssidError(ssidField.text);
        var sameName = otherSsid.length > 0 && ssidField.text === otherSsid
                       ? qsTr("Give the 5 GHz and 2.4 GHz networks different names.") : "";
        var p = passwordError(pwdField.text);
        ssidErr.text = s || sameName;
        pwdErr.text = p;
        return !(p || s || sameName);
    }

    component Field: AppTextField {
        Layout.fillWidth: true
        enabled: !dlg.busy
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

    contentItem: ColumnLayout {
        spacing: 8
        Note { text: qsTr("Note:"); font.weight: Font.DemiBold }
        Note { text: "• " + qsTr("Devices that are online get the new Wi-Fi details by themselves. Ones that are offline don't, and may not find the network again.") }
        Note {
            text: "• " + (dlg.nvr ? qsTr("Give the NVR's Wi-Fi a name that none of your other networks has.")
                                       : qsTr("Give the Home Hub's Wi-Fi a name that none of your other networks has."))
        }
        Item { implicitHeight: 4 }
        Field {
            id: ssidField
            placeholderText: qsTr("Wi-Fi Name")
            maximumLength: dlg.nameMax
            onTextEdited: ssidErr.text = ""
            onEditingFinished: dlg.validate()
        }
        ErrorText { id: ssidErr }
        RowLayout {
            Layout.fillWidth: true
            Field {
                id: pwdField
                property bool shown: false
                placeholderText: qsTr("Wi-Fi Password")
                maximumLength: dlg.passwordMax
                echoMode: shown ? TextInput.Normal : TextInput.Password
                onTextEdited: pwdErr.text = ""
                onEditingFinished: dlg.validate()
            }
            ActionButton {
                text: pwdField.shown ? qsTr("Hide") : qsTr("Show")
                onClicked: pwdField.shown = !pwdField.shown
            }
        }
        ErrorText { id: pwdErr }
        Note { text: qsTr("8 to 63 characters, without two spaces in a row.") }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Cancel"); enabled: !dlg.busy; onClicked: dlg.close() }
            ActionButton {
                id: defaultBtn
                text: qsTr("Save")
                primary: true
                enabled: !dlg.busy && ssidField.text.trim().length > 0
                onClicked: {
                    if (dlg.validate())
                        confirm.open();
                }
            }
        }
    }

    ConfirmDialog {
        id: confirm
        calm: true
        title: qsTr("Wi-Fi")
        message: qsTr("Devices that are offline now may not find this Wi-Fi again. Change it anyway?")
        confirmLabel: qsTr("OK")
        onConfirmed: {
            dlg.busy = true;
            dlg.saved(ssidField.text, pwdField.text);
        }
    }
}
