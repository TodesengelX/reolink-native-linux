import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// An IoT light's Sounds page. cmd 264.
//  * Linked Alarm: <linkageCtrlEnable>.
//  * With it on: Device Volume (audioCfg volume over range.volume, "Muted" at
//    0, duration 10, times 1, then "Please pay attention to the sound from
//    Device.") and Linked Alarm Sounds.
//  * Library: audioFileList (347, channel); default files have no actions;
//    custom ones rename (EDIT: the whole list written with the name changed,
//    368; name rules, max range fileName.max 127) or delete (348) after
//    "Delete this recording?". A new sound is an audio file of at most 10 s,
//    picked here, named, then imported and saved as {type 'replay',
//    fileFormat 'adpcm'}.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: snd
    spacing: 16
    readonly property var gates: page.feat("soundGates")
    readonly property var gr: gates !== null && gates.range ? gates.range : ({})
    readonly property var cfg: page.speakerBc
    readonly property bool linkSupported: gr.page === true && cfg.linkageCtrlEnable !== undefined
    readonly property bool volumeShown: linked && gr.volume === true && cfg.volume !== undefined
    property bool muteWanted: false
    readonly property bool linked: parseInt(cfg.linkageCtrlEnable || "0") === 1
    readonly property var list: page.feat("audioFileList")
    readonly property var files: list && list.files ? list.files : []
    readonly property int maxFiles: list && list.maxFiles > 0 ? list.maxFiles : 13
    property bool busy: false
    property int renameId: -1      // -2: naming a new upload
    property int deleteId: -1
    property string nameError: ""
    property int progress: -1
    property url picked
    property string originalName: ""

    function nameProblem(raw) {
        if (raw.trim().length === 0)
            return qsTr("Can't be blank");
        if (!/^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(raw))
            return qsTr("Use only one space at a time.");
        var black = "\\/:*?\"<>|";
        for (var i = 0; i < black.length; ++i)
            if (raw.indexOf(black[i]) >= 0)
                return qsTr("Please enter valid characters.");
        return "";
    }
    function setLinked(on) {
        Devices.writeBcConfig(page.deviceRow, 264, 265, { "linkageCtrlEnable": on ? 1 : 0 });
        if (!on && snd.gr.siren === true)
            Devices.writeBcConfig(page.deviceRow, 232, 231, { "enable": 0 });
    }
    function startAdd() {
        if (files.length >= maxFiles) {
            page.toastRequested(qsTr("No more can be added."));
            return;
        }
        picker.open();
    }
    function saveName() {
        var t = nameField.text.trim();
        nameError = nameProblem(t);
        if (nameError !== "")
            return;
        busy = true;
        if (renameId === -2) {
            Devices.prepareReplyAudio(page.deviceRow, snd.picked);
            return;
        }
        var out = [];
        for (var i = 0; i < files.length; ++i)
            out.push({ "id": files[i].id, "fileName": files[i].id === renameId ? t : files[i].fileName });
        Devices.writeFeature(page.deviceRow, "audioFileList", { "files": out });
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow)
                return;
            if (command === "Set265" && snd.muteWanted) {
                snd.muteWanted = false;
                page.toastRequested(ok ? qsTr("Muted") : qsTr("Operation failed. Please try again."));
                return;
            }
            if (command === "action:playAudio" && snd.busy) {
                snd.busy = false;
                page.toastRequested(ok ? qsTr("Listen: %1 should make a sound now.").arg(qsTr("Device"))
                                       : qsTr("Operation failed. Please try again."));
                return;
            }
            if (!snd.busy)
                return;
            if (command === "action:prepareAudio") {
                if (ok) {
                    snd.progress = 0;
                    Devices.uploadReplyAudio(row, nameField.text.trim(), false, false);
                } else {
                    snd.busy = false;
                    page.toastRequested(error !== "" ? error : qsTr("Operation failed. Please try again."));
                }
            } else if (command === "action:uploadAudio") {
                snd.busy = false; snd.progress = -1;
                if (ok) snd.renameId = -1;
                page.toastRequested(ok ? qsTr("Uploaded.") : qsTr("Operation failed. Please try again."));
                page.readFeature(row, "audioFileList");
            } else if (command === "action:deleteAudio") {
                snd.busy = false; snd.deleteId = -1;
                if (!ok) page.toastRequested(qsTr("Operation failed. Please try again."));
                page.readFeature(row, "audioFileList");
            } else if (command === "feature:audioFileList") {
                snd.busy = false;
                if (ok) snd.renameId = -1;
                else page.toastRequested(qsTr("Operation failed. Please try again."));
            }
        }
        function onUploadProgress(row, percent) {
            if (row === page.deviceRow && snd.progress >= 0)
                snd.progress = percent;
        }
    }

    FileDialog {
        id: picker
        title: qsTr("Upload Audio File")
        nameFilters: [qsTr("Audio files") + " (*.mp3 *.wma *.wav *.ape *.flac *.ogg *.aac)"]
        onAccepted: {
            snd.picked = selectedFile;
            var path = decodeURIComponent(selectedFile.toString());
            var base = path.substring(path.lastIndexOf("/") + 1);
            var dot = base.lastIndexOf(".");
            snd.renameId = -2; snd.nameError = ""; snd.originalName = "";
            nameField.text = dot > 0 ? base.substring(0, dot) : base;
            nameField.forceActiveFocus();
        }
    }

    // The entry is hidden without the gate; our tree shows the page for the
    // super user and says so here.
    SettingsCard {
        visible: !snd.linkSupported
        title: qsTr("Sounds")
        InfoRow { label: qsTr("Not supported by this device"); value: "" }
    }
    SettingsCard {
        visible: snd.linkSupported
        title: qsTr("Sounds")
        SwitchRow {
            label: qsTr("Linked Alarm")
            enabledCtl: page.isAdmin
            checked: snd.linked
            onCommit: (v) => {
                snd.setLinked(v);
                checked = Qt.binding(function() { return snd.linked; });
            }
        }
        SliderRow {
            visible: snd.volumeShown
            label: qsTr("Device Volume")
            from: 0; to: 100
            value: parseInt(snd.cfg.volume || "0")
            enabledCtl: page.isAdmin
            onCommit: (v) => {
                // "Muted" only after a successful write of 0.
                snd.muteWanted = v === 0;
                Devices.writeBcConfig(page.deviceRow, 264, 265, { "volume": v });
            }
        }
        ActionRow {
            visible: snd.volumeShown
            label: qsTr("Sound Test")
            button: qsTr("Sound Test")
            enabledCtl: page.isAdmin && !snd.busy
            onClicked: { snd.busy = true; Devices.playDeviceAudio(page.deviceRow, "volume", 0); }
        }
    }

    SettingsCard {
        visible: snd.linkSupported && snd.linked
        title: qsTr("Linked Alarm Sounds")
        description: snd.files.length > 0 ? qsTr("Linked actions can play these sounds.")
                                          : qsTr("This sound only plays as part of a linked action.")
        Repeater {
            model: snd.files
            ColumnLayout {
                id: fileRow
                required property var modelData
                Layout.fillWidth: true
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 16; Layout.rightMargin: 16
                    Layout.topMargin: 6; Layout.bottomMargin: 6
                    spacing: 8
                    Text {
                        Layout.fillWidth: true
                        text: fileRow.modelData.fileName
                        color: Theme.text; font.pixelSize: 13
                        elide: Text.ElideRight
                    }
                    ActionButton {
                        visible: fileRow.modelData.custom === true
                        text: qsTr("Rename")
                        enabled: page.isAdmin && !snd.busy
                        onClicked: {
                            snd.renameId = fileRow.modelData.id; snd.nameError = "";
                            snd.originalName = fileRow.modelData.fileName;
                            nameField.text = fileRow.modelData.fileName; nameField.forceActiveFocus();
                        }
                    }
                    ActionButton {
                        visible: fileRow.modelData.custom === true
                        text: qsTr("Delete"); danger: true
                        enabled: page.isAdmin && !snd.busy
                        onClicked: snd.deleteId = fileRow.modelData.id
                    }
                }
                RowLayout {
                    visible: snd.deleteId === fileRow.modelData.id
                    Layout.fillWidth: true
                    Layout.leftMargin: 16; Layout.rightMargin: 16; Layout.bottomMargin: 6
                    spacing: 8
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: qsTr("Delete this recording?")
                        color: Theme.text; font.pixelSize: 12
                    }
                    ActionButton { text: qsTr("Cancel"); onClicked: snd.deleteId = -1 }
                    ActionButton {
                        text: qsTr("Delete"); danger: true; enabled: !snd.busy
                        onClicked: { snd.busy = true; Devices.deleteAudioFile(page.deviceRow, fileRow.modelData.id, false); }
                    }
                }
            }
        }
        // Name Recording (add) / Rename (edit), maxLength 127.
        ColumnLayout {
            visible: snd.renameId !== -1
            Layout.fillWidth: true
            Layout.leftMargin: 16; Layout.rightMargin: 16
            spacing: 4
            Text {
                text: qsTr("Name Recording")
                color: Theme.text; font.pixelSize: 13; font.bold: true
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                TextField {
                    id: nameField
                    Layout.fillWidth: true
                    color: Theme.text
                    placeholderText: qsTr("Enter Name")
                    maximumLength: 127
                    enabled: !snd.busy
                    background: Rectangle {
                        color: Theme.surfaceAlt
                        border.color: snd.nameError !== "" ? Theme.danger
                                    : parent.activeFocus ? Theme.accent : Theme.border
                        radius: 4
                    }
                    onTextEdited: snd.nameError = ""
                    onAccepted: snd.saveName()
                }
                ActionButton { text: qsTr("Cancel"); enabled: !snd.busy; onClicked: snd.renameId = -1 }
                // Save stays off while blank or unchanged.
                ActionButton { text: qsTr("Save"); primary: true
                               enabled: !snd.busy && nameField.text.trim().length > 0
                                        && nameField.text !== snd.originalName
                               onClicked: snd.saveName() }
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: snd.nameError !== "" ? snd.nameError
                    : qsTr("Use 1 to 127 characters, without %1 and without two spaces in a row.").arg("\\ / : * ? \" < > |")
                color: snd.nameError !== "" ? Theme.dangerText : Theme.textMuted; font.pixelSize: 11
            }
        }
        ActionRow {
            label: qsTr("Upload Audio File")
            hint: qsTr("The sound may be %1s long at most.").arg(10)
            button: qsTr("Add")
            enabledCtl: page.isAdmin && !snd.busy
            onClicked: snd.startAdd()
        }
        ProgressBar {
            visible: snd.progress >= 0
            Layout.fillWidth: true
            Layout.leftMargin: 16; Layout.rightMargin: 16
            from: 0; to: 100; value: snd.progress
        }
    }
}
