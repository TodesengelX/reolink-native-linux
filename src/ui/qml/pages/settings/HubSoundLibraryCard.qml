import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A Home Hub's sound library.
// - Default sounds: Siren (-1) and the ten tones.
// - Custom sounds, with range.supportAudioFileList (host <audioVersion> bit
//   6): the hub's files (feature hubAudioFileList, 347 on channel -1), each
//   renamed (rules, the whole list written back with the one name changed,
//   368) or deleted after "Delete this sound?" (348), then the list read
//   again.
// Not ported: Record Audio (phone microphone recording, as the doorbell's
// auto reply) and auditions.
SettingsCard {
    id: lib
    readonly property var cfg: page.feat("deviceAudioCfg")
    readonly property bool supported: cfg !== null && cfg.range !== undefined && cfg.range.supportAudioFileList === true
    readonly property var list: page.feat("hubAudioFileList")
    readonly property var files: list && list.files ? list.files : []
    property bool busy: false
    property int renameId: -1
    property int deleteId: -1
    property string nameError: ""
    property string pickedName: ""
    property int progress: -1

    visible: cfg !== null
    title: qsTr("Hub Sound Library")
    description: qsTr("The Hub's sounds for rings and alerts. You can add your own.")
    collapsible: true
    stateKey: "hubAudio/library"

    // The space rule runs on the input as typed, which is what gets saved.
    function nameProblem(raw) {
        if (raw.trim().length === 0)
            return qsTr("Can't be blank");
        var t = raw;
        if (!/^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(t))
            return qsTr("Use only one space at a time.");
        var black = "\\/:*?\"<>|";
        for (var i = 0; i < black.length; ++i)
            if (t.indexOf(black[i]) >= 0)
                return qsTr("Please enter valid characters.");
        return "";
    }
    function startAdd() {
        if (files.length >= 5) {
            page.toastRequested(qsTr("No more can be added."));
            return;
        }
        picker.open();
    }
    function saveRename() {
        nameError = nameProblem(nameField.text);
        if (nameError !== "")
            return;
        var t = nameField.text, out = [];
        for (var i = 0; i < files.length; ++i)
            out.push({ "id": files[i].id, "fileName": files[i].id === renameId ? t : files[i].fileName });
        busy = true;
        Devices.writeFeature(page.deviceRow, "hubAudioFileList", { "files": out });
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || !lib.busy)
                return;
            if (command === "action:prepareAudio") {
                if (ok) {
                    lib.progress = 0;
                    Devices.uploadReplyAudio(row, lib.pickedName, false, true);
                } else {
                    lib.busy = false;
                    page.toastRequested(error !== "" ? error : qsTr("Upload failed."));
                }
            } else if (command === "action:uploadAudio") {
                lib.busy = false; lib.progress = -1;
                page.toastRequested(ok ? qsTr("Uploaded.") : qsTr("Upload failed."));
                page.readFeature(row, "hubAudioFileList");
            } else if (command === "action:deleteAudio") {
                lib.busy = false; lib.deleteId = -1;
                page.toastRequested(ok ? qsTr("Deleted.") : qsTr("Operation failed. Please try again."));
                page.readFeature(row, "hubAudioFileList");
            } else if (command === "feature:hubAudioFileList") {
                lib.busy = false;
                if (ok)
                    lib.renameId = -1;
                else
                    page.toastRequested(qsTr("Operation failed. Please try again."));
            }
        }
        function onUploadProgress(row, percent) {
            if (row === page.deviceRow && lib.progress >= 0)
                lib.progress = percent;
        }
    }

    FileDialog {
        id: picker
        title: qsTr("Upload Audio File")
        nameFilters: [qsTr("Audio files") + " (*.mp3 *.wma *.wav *.ape *.flac *.ogg *.aac)"]
        onAccepted: {
            var path = decodeURIComponent(selectedFile.toString());
            lib.pickedName = path.substring(path.lastIndexOf("/") + 1);
            lib.busy = true;
            Devices.prepareReplyAudio(page.deviceRow, selectedFile);
        }
    }

    SettingsSubHeader { text: qsTr("Default sounds") }
    Repeater {
        model: [qsTr("Siren"), qsTr("City Bird"), qsTr("Original Tune"), qsTr("Piano Key"), qsTr("Loop"),
                qsTr("Attraction"), qsTr("Hop Hop"), qsTr("Good Day"), qsTr("Operetta"), qsTr("Moonlight"),
                qsTr("Way Back Home")]
        InfoRow { required property var modelData; label: modelData; value: "" }
    }
    ColumnLayout {
        visible: lib.supported
        Layout.fillWidth: true
        spacing: 0
        SettingsSubHeader { text: qsTr("Custom sounds") }
        Repeater {
            model: lib.files
            ColumnLayout {
                id: fileRow
                required property var modelData
                Layout.fillWidth: true
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 16
                    Layout.rightMargin: 16
                    Layout.topMargin: 6
                    Layout.bottomMargin: 6
                    spacing: 8
                    Text {
                        Layout.fillWidth: true
                        text: fileRow.modelData.fileName
                        color: Theme.text; font.pixelSize: 13
                        elide: Text.ElideRight
                    }
                    ActionButton {
                        text: qsTr("Rename")
                        enabled: page.isAdmin && !lib.busy
                        onClicked: {
                            lib.renameId = fileRow.modelData.id; lib.nameError = "";
                            nameField.text = fileRow.modelData.fileName; nameField.forceActiveFocus();
                        }
                    }
                    ActionButton {
                        text: qsTr("Delete"); danger: true
                        enabled: page.isAdmin && !lib.busy
                        onClicked: lib.deleteId = fileRow.modelData.id
                    }
                }
                RowLayout {
                    visible: lib.deleteId === fileRow.modelData.id
                    Layout.fillWidth: true
                    Layout.leftMargin: 16
                    Layout.rightMargin: 16
                    Layout.bottomMargin: 6
                    spacing: 8
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: qsTr("Delete this sound?")
                        color: Theme.text; font.pixelSize: 12
                    }
                    ActionButton { text: qsTr("Cancel"); onClicked: lib.deleteId = -1 }
                    ActionButton {
                        text: qsTr("Delete"); danger: true; enabled: !lib.busy
                        onClicked: { lib.busy = true; Devices.deleteAudioFile(page.deviceRow, fileRow.modelData.id, true); }
                    }
                }
            }
        }
        // Rename (maxLength 127).
        ColumnLayout {
            visible: lib.renameId >= 0
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            spacing: 4
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                TextField {
                    id: nameField
                    Layout.fillWidth: true
                    color: Theme.text
                    placeholderText: qsTr("Enter names")
                    maximumLength: 127
                    enabled: !lib.busy
                    background: Rectangle {
                        color: Theme.surfaceAlt
                        border.color: lib.nameError !== "" ? Theme.danger
                                    : parent.activeFocus ? Theme.accent : Theme.border
                        radius: 4
                    }
                    onTextEdited: lib.nameError = ""
                    onAccepted: lib.saveRename()
                }
                ActionButton { text: qsTr("Cancel"); enabled: !lib.busy; onClicked: lib.renameId = -1 }
                ActionButton { text: qsTr("Save"); primary: true
                               enabled: !lib.busy && nameField.text.trim().length > 0
                               onClicked: lib.saveRename() }
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: lib.nameError !== "" ? lib.nameError
                    : qsTr("Use 1 to 127 characters, without %1 and without two spaces in a row.").arg("\\ / : * ? \" < > |")
                color: lib.nameError !== "" ? Theme.dangerText : Theme.textMuted; font.pixelSize: 11
            }
        }
        ActionRow {
            label: qsTr("Upload Audio File")
            hint: qsTr("The sound may be %1s long at most.").arg(10)
            button: qsTr("Add")
            enabledCtl: page.isAdmin && !lib.busy
            onClicked: lib.startAdd()
        }
        ProgressBar {
            visible: lib.progress >= 0
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            from: 0; to: 100
            value: lib.progress
        }
    }
}
