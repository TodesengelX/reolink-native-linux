import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Auto-Reply: the switch and description, the waiting time (range.timeout
// 2/5/ 10/15/20 s), the reply audio (the device's files) and My Audio (add
// from a file, rename, delete). Writes follow: the config read, merged and
// written whole; turning it on writes audioId 0 (EDefault), off writes -1.
// New audio comes from a picked file only (no microphone recording), decoded
// and checked to 10 s, named (rules) and uploaded. Reolink's cloud audio
// (server assets) isn't used.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    form: true
    width: Math.min(620, (Overlay.overlay ? Overlay.overlay.width : 620) - 80)
    height: Math.min(720, (Overlay.overlay ? Overlay.overlay.height : 720) - 60)

    property int deviceRow: -1
    property var cfg: null      // feature autoReply
    property var fileList: null // feature audioFileList
    property bool aac: false // soundGates aac
    property bool isAdmin: false
    property bool busy: false
    property string note: ""
    property bool noteError: false
    property int naming: 0       // 1 = a picked file waits for its name, 2 = renaming
    property int renameId: -1
    property string nameError: ""
    property int deleteId: -1
    property int progress: -1

    readonly property var files: fileList && fileList.files ? fileList.files : []
    readonly property int maxFiles: fileList && fileList.maxFiles ? fileList.maxFiles : 0
    readonly property bool enabledOn: cfg !== null && cfg.enable === true
    readonly property var timeouts: cfg && cfg.timeouts ? cfg.timeouts : []

    title: qsTr("Auto-Reply")

    function openFor(row) {
        deviceRow = row;
        naming = 0; deleteId = -1; note = ""; progress = -1; busy = false;
        Devices.fetchFeature(row, "autoReply");
        Devices.fetchFeature(row, "audioFileList");
        open();
    }
    function say(text, isError) { note = text; noteError = isError === true; }
    // The current config with the change merged in.
    function writeCfg(change) {
        if (!cfg)
            return;
        var v = {};
        for (var k in cfg)
            if (k !== "timeouts")
                v[k] = cfg[k];
        for (var c in change)
            v[c] = change[c];
        busy = true;
        Devices.writeFeature(deviceRow, "autoReply", v);
    }
    function nameProblem(raw) {
        var t = raw.trim();
        if (t.length === 0)
            return qsTr("Can't be blank");
        if (!/^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(t))
            return qsTr("Use only one space at a time.");
        var black = "\\/:*?\"<>|";
        for (var i = 0; i < black.length; ++i)
            if (t.indexOf(black[i]) >= 0)
                return qsTr("Please enter valid characters.");
        return "";
    }
    function startAdd() {
        if (maxFiles > 0 && files.length >= maxFiles) {
            say(qsTr("No more can be added."), true);
            return;
        }
        picker.open();
    }
    function saveName() {
        var t = nameField.text.trim();
        nameError = nameProblem(nameField.text);
        if (nameError !== "")
            return;
        busy = true;
        if (naming === 1) {
            progress = 0;
            say(qsTr("Uploading files..."), false);
            Devices.uploadReplyAudio(deviceRow, t, aac);
        } else {
            var list = [];
            for (var i = 0; i < files.length; ++i)
                list.push({ "id": files[i].id, "fileName": files[i].id === renameId ? t : files[i].fileName,
                            "extId": files[i].extId || "" });
            Devices.writeFeature(deviceRow, "audioFileList", { "files": list });
        }
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== dlg.deviceRow)
                return;
            if (command === "action:prepareAudio") {
                dlg.busy = false;
                if (ok) {
                    dlg.naming = 1; dlg.nameError = ""; nameField.text = ""; dlg.say("", false);
                    nameField.forceActiveFocus();
                } else {
                    dlg.say(error, true);
                }
            } else if (command === "action:uploadAudio") {
                dlg.busy = false; dlg.progress = -1;
                if (ok) dlg.naming = 0;
                dlg.say(ok ? qsTr("Uploaded.") : qsTr("Upload failed."), !ok);
                Devices.fetchFeature(row, "audioFileList");
            } else if (command === "action:deleteAudio") {
                dlg.busy = false; dlg.deleteId = -1;
                if (!ok) dlg.say(qsTr("Operation failed. Please try again."), true);
                Devices.fetchFeature(row, "autoReply");
                Devices.fetchFeature(row, "audioFileList");
            } else if (command === "feature:audioFileList") {
                dlg.busy = false;
                if (ok) { dlg.naming = 0; dlg.say(qsTr("Edited."), false); }
                else dlg.say(qsTr("Operation failed. Please try again."), true);
            } else if (command === "feature:autoReply") {
                dlg.busy = false;
                if (!ok) dlg.say(qsTr("Operation failed. Please try again."), true);
            }
        }
        function onUploadProgress(row, percent) {
            if (row === dlg.deviceRow)
                dlg.progress = percent;
        }
    }

    FileDialog {
        id: picker
        title: qsTr("Upload Audio File")
        nameFilters: [qsTr("Audio files") + " (*.mp3 *.wma *.wav *.ape *.flac *.ogg *.aac)"]
        onAccepted: {
            dlg.busy = true;
            dlg.say(qsTr("Uploading files..."), false);
            Devices.prepareReplyAudio(dlg.deviceRow, selectedFile);
        }
    }

    contentItem: ScrollView {
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            width: parent.width
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text { text: qsTr("Auto-Reply"); color: Theme.text; font.pixelSize: 13 }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: qsTr("Answers for you when you can't get to the door.")
                        color: Theme.textMuted; font.pixelSize: 11
                    }
                }
                ToggleSwitch {
                    enabled: dlg.isAdmin && dlg.cfg !== null && !dlg.busy
                    checked: dlg.enabledOn
                    accessibleName: qsTr("Auto-Reply")
                    onToggled: (on) => dlg.writeCfg({ "enable": on, "audioId": on ? 0 : -1 })
                }
            }

            // Waiting Time.
            RowLayout {
                visible: dlg.enabledOn
                Layout.fillWidth: true
                spacing: 12
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text { text: qsTr("Waiting Time"); color: Theme.text; font.pixelSize: 13 }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: qsTr("How long to wait after the ring before the reply plays.")
                        color: Theme.textMuted; font.pixelSize: 11
                    }
                }
                AppComboBox {
                    id: waitBox
                    enabled: dlg.isAdmin && !dlg.busy && dlg.timeouts.length > 0
                    model: dlg.timeouts.map(function (s) { return qsTr("%1s").arg(s); })
                    currentIndex: dlg.cfg ? dlg.timeouts.indexOf(dlg.cfg.timeout) : -1
                    displayText: currentIndex < 0 && dlg.cfg ? qsTr("%1s").arg(dlg.cfg.timeout) : currentText
                    onActivated: (i) => dlg.writeCfg({ "timeout": dlg.timeouts[i] })
                }
            }

            // the device's audio, one picked as the reply.
            RowLayout {
                visible: dlg.enabledOn
                Layout.fillWidth: true
                Layout.topMargin: 6
                Text { text: qsTr("Auto-Reply Audio"); color: Theme.text; font.pixelSize: 13; font.bold: true
                       Layout.fillWidth: true }
                ActionButton {
                    text: qsTr("Add")
                    enabled: dlg.isAdmin && !dlg.busy && dlg.naming === 0
                    onClicked: dlg.startAdd()
                }
            }
            Text {
                visible: dlg.enabledOn
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: qsTr("A file may be %1MB and %2s long at most.").arg(10).arg(10)
                color: Theme.textMuted; font.pixelSize: 11
            }
            Text {
                visible: dlg.enabledOn && dlg.files.length === 0
                text: qsTr("No data"); color: Theme.textMuted; font.pixelSize: 12
            }
            Repeater {
                model: dlg.enabledOn ? dlg.files : []
                delegate: Rectangle {
                    id: item
                    required property var modelData
                    readonly property bool selected: dlg.cfg && dlg.cfg.audioId === modelData.id
                    Layout.fillWidth: true
                    implicitHeight: itemCol.implicitHeight + 16
                    radius: 8
                    color: selected ? Theme.navActive : Theme.surfaceAlt
                    border.color: selected ? Theme.accent : Theme.border
                    ColumnLayout {
                        id: itemCol
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 6
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            AppRadio {
                                checked: item.selected
                                enabled: dlg.isAdmin && !dlg.busy
                                onClicked: dlg.writeCfg({ "enable": true, "audioId": item.modelData.id,
                                                          "fileName": item.modelData.fileName })
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 0
                                Text { text: item.modelData.fileName; color: Theme.text; font.pixelSize: 13
                                       elide: Text.ElideRight; Layout.fillWidth: true }
                                Text { visible: item.modelData.duration > 0
                                       text: qsTr("%1s").arg(item.modelData.duration)
                                       color: Theme.textMuted; font.pixelSize: 11 }
                            }
                            ActionButton {
                                text: qsTr("Play")
                                enabled: dlg.isAdmin && !dlg.busy
                                onClicked: Devices.playDeviceAudio(dlg.deviceRow, "file", item.modelData.id)
                            }
                            ActionButton {
                                text: qsTr("Rename")
                                enabled: dlg.isAdmin && !dlg.busy && dlg.naming === 0
                                onClicked: {
                                    dlg.renameId = item.modelData.id; dlg.naming = 2; dlg.nameError = "";
                                    nameField.text = item.modelData.fileName; nameField.forceActiveFocus();
                                }
                            }
                            ActionButton {
                                text: qsTr("Delete")
                                danger: true
                                enabled: dlg.isAdmin && !dlg.busy
                                onClicked: dlg.deleteId = item.modelData.id
                            }
                        }
                        RowLayout {
                            visible: dlg.deleteId === item.modelData.id
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                text: item.selected
                                      ? qsTr("This is the reply in use. If you delete it, visitors won't hear one.")
                                      : qsTr("Delete this recording?")
                                color: Theme.text; font.pixelSize: 12
                            }
                            ActionButton { text: qsTr("Cancel"); onClicked: dlg.deleteId = -1 }
                            ActionButton {
                                text: qsTr("Delete"); danger: true; enabled: !dlg.busy
                                onClicked: { dlg.busy = true; Devices.deleteAudioFile(dlg.deviceRow, item.modelData.id); }
                            }
                        }
                    }
                }
            }

            // Name Auto-Reply (a new upload) / Rename.
            ColumnLayout {
                visible: dlg.naming !== 0
                Layout.fillWidth: true
                spacing: 4
                Text { text: dlg.naming === 1 ? qsTr("Name Auto-Reply") : qsTr("Rename")
                       color: Theme.text; font.pixelSize: 13; font.bold: true }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    TextField {
                        id: nameField
                        Layout.fillWidth: true
                        color: Theme.text
                        placeholderText: qsTr("Enter Name")
                        maximumLength: 127
                        enabled: !dlg.busy
                        background: Rectangle {
                            color: Theme.surfaceAlt
                            border.color: dlg.nameError !== "" ? Theme.danger
                                        : parent.activeFocus ? Theme.accent : Theme.border
                            radius: 4
                        }
                        onTextEdited: dlg.nameError = ""
                        onAccepted: dlg.saveName()
                    }
                    ActionButton { text: qsTr("Cancel"); enabled: !dlg.busy; onClicked: dlg.naming = 0 }
                    ActionButton { id: defaultBtn; text: qsTr("Save"); primary: true
                                   enabled: !dlg.busy && nameField.text.trim().length > 0
                                   onClicked: dlg.saveName() }
                }
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: dlg.nameError !== "" ? dlg.nameError
                        : qsTr("Use 1 to 127 characters, without %1 and without two spaces in a row.").arg("\\ / : * ? \" < > |")
                    color: dlg.nameError !== "" ? Theme.dangerText : Theme.textMuted; font.pixelSize: 11
                }
            }

            ProgressBar {
                visible: dlg.progress >= 0
                Layout.fillWidth: true
                from: 0; to: 100
                value: dlg.progress
            }
            Text {
                visible: dlg.note !== ""
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: dlg.note
                color: dlg.noteError ? Theme.dangerText : Theme.textMuted; font.pixelSize: 12
            }
        }
    }

    footer: RowLayout {
        Item { Layout.fillWidth: true }
        ActionButton {
            Layout.margins: 12
            text: qsTr("Close")
            onClicked: dlg.close()
        }
    }
}
