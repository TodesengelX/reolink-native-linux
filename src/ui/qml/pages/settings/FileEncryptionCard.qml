import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// File Encryption (feature "recEncCfg", cmds 507/506). The page entry reads
// On / Off. Off: the introduction and "Set encryption code to enable", or
// "Enable" when a code is already stored (pwdValid). On: the protected-files
// note, "Reset Code" and "Disable File Encryption" (asks first). Every action
// asks for the login password before it writes; see FileEncryptionDialog.
SettingsCard {
    id: enc
    readonly property var cfg: page.feat("recEncCfg")
    readonly property var rng: cfg && cfg.range ? cfg.range : ({})
    readonly property bool on: cfg !== null && cfg.enable === true
    // R / j: the device word in the texts.
    readonly property string deviceWord: rng.homeHub === true ? qsTr("Home Hub")
                                       : rng.nvr === true ? qsTr("NVR") : qsTr("Devices")
    property string sessionKey: ""
    property string sessionPrompt: ""
    property string note: ""

    visible: page.isAdmin && (page.userRole === "" || page.userRole === "psd-super")
             && cfg !== null && cfg !== undefined && cfg.enable !== undefined
    title: qsTr("File Encryption")
    collapsible: true
    stateKey: "storage/fileEncryption"
    summary: enc.on ? qsTr("On") : qsTr("Off")

    function storedTip() {
        return qsTr("The code is kept nowhere but on %1, and a factory reset of %2 wipes it. Write it down somewhere safe.")
               .arg(enc.deviceWord).arg(enc.deviceWord);
    }
    function start(type) {
        enc.note = "";
        encDialog.openFor(type);
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.margins: 15
        spacing: 12
        Text {
            Layout.alignment: Qt.AlignHCenter
            text: enc.on ? qsTr("File encryption enabled") : qsTr("File Encryption")
            color: Theme.text; font.pixelSize: 16; font.weight: Font.DemiBold
        }
        Rectangle {
            visible: enc.on
            Layout.fillWidth: true
            implicitHeight: onTips.implicitHeight + 32
            radius: 12
            color: Theme.surfaceAlt
            ColumnLayout {
                id: onTips
                anchors.fill: parent
                anchors.margins: 16
                spacing: 8
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: Theme.textMuted; font.pixelSize: 12
                    text: "\u{1F512} " + qsTr("marks recordings that are encrypted.")
                }
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: Theme.textMuted; font.pixelSize: 12
                    text: enc.storedTip()
                }
            }
        }
        Text {
            visible: !enc.on
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            color: Theme.textMuted; font.pixelSize: 13
            text: qsTr("Locks your recordings with a code. If someone takes %1, they still can't watch or copy them.").arg(enc.deviceWord)
        }
        Text {
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("Learn more...")
            color: Theme.accent; font.pixelSize: 13
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: Qt.openUrlExternally("https://support-d.reolink.com/hc/en-us/articles/26326677447065-Learn-More-for-File-Encryption?source=search") }
        }
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 10
            ActionButton {
                visible: enc.on
                text: qsTr("Reset Code")
                onClicked: enc.start("reset")
            }
            ActionButton {
                visible: enc.on
                text: qsTr("Disable File Encryption")
                danger: true
                onClicked: closeAsk.open()
            }
            ActionButton {
                visible: !enc.on && enc.cfg !== null && enc.cfg.pwdValid === true
                text: qsTr("Enable")
                primary: true
                onClicked: enc.start("pwdValid")
            }
            ActionButton {
                visible: !enc.on && !(enc.cfg !== null && enc.cfg.pwdValid === true)
                text: qsTr("Set encryption code to enable")
                primary: true
                onClicked: enc.start("set")
            }
        }
        Text {
            visible: enc.note.length > 0
            Layout.alignment: Qt.AlignHCenter
            text: enc.note
            color: Theme.textMuted; font.pixelSize: 12
        }
    }

    // S: the disable warning, then Authentication (type close).
    ConfirmDialog {
        id: closeAsk
        title: qsTr("Tip")
        message: qsTr("New files will be stored without encryption. Files that are already encrypted still need the old code. Turn it off?")
        confirmLabel: qsTr("Close")
        onConfirmed: enc.start("close")
    }
    FileEncryptionDialog {
        id: encDialog
        deviceRow: page.deviceRow
        deviceWord: enc.deviceWord
        keyMax: enc.rng.keyMax || 63
        sessionKey: enc.sessionKey
        sessionPrompt: enc.sessionPrompt
        onCodeSaved: (code, hint) => { enc.sessionKey = code; enc.sessionPrompt = hint; }
        onNotice: (text) => enc.note = text
    }
}
