import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A DeviceSettingsPage section: `page` and the page's dialogs resolve
// through the page that loads it.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: snd
    spacing: 16
    // The Sounds page's cmd-199 gates (feature soundGates): audio = Record
    // Audio, denoise = Noise Reduction, volume = Device Volume, page = any of
    // them. Until the gates arrive nothing shows.
    readonly property var gates: {
        var f = page.feat("soundGates");
        return f && f.range ? f.range : ({});
    }
    // No cmd-199 abilities (gates unsupported): rows show by their replies.
    readonly property bool gatesKnown: page.feat("soundGates") !== null
    readonly property bool gatesDone: page.featuresLoaded(["soundGates"])
    function gate(k) { return snd.gatesDone && (!snd.gatesKnown || snd.gates[k] === true); }
    // With <audioVersion> bit 4 and a <talkVolume> in the reply the row sets
    // talkVolume (and volume with it), titled Speaker Volume.
    readonly property bool talk: snd.gatesKnown && snd.gates.volume === true && page.speakerBc.talkVolume !== undefined
    readonly property string volumeKey: talk ? "talkVolume" : "volume"
    // Doorbells: read the button tone, and the audio files and auto reply the
    // quick reply audition picks from, once the gates say this is one.
    readonly property bool doorbell: snd.gatesDone && snd.gatesKnown && snd.gates.doorbell === true
    onDoorbellChanged: snd.fetchDoorbell()
    readonly property bool autoReply: snd.gatesDone && snd.gatesKnown && snd.gates.autoReply === true
    onAutoReplyChanged: snd.fetchDoorbell()
    Component.onCompleted: snd.fetchDoorbell()
    function fetchDoorbell() {
        if (snd.doorbell && snd.gates.doorbellAudio === true)
            page.readFeature(page.deviceRow, "doorbellButtonAudio");
        if ((snd.doorbell && snd.gates.audioFileList === true) || snd.autoReply)
            page.readFeature(page.deviceRow, "audioFileList");
        if (snd.autoReply)
            page.readFeature(page.deviceRow, "autoReply");
    }
    // Off, else the reply file's name, or Not Selected when no device file
    // matches its audioId.
    readonly property string autoReplyValue: {
        var ar = page.feat("autoReply");
        if (!ar)
            return "";
        if (ar.enable !== true)
            return qsTr("Off");
        var list = page.feat("audioFileList"), files = list && list.files ? list.files : [];
        for (var i = 0; i < files.length; ++i)
            if (files[i].id === ar.audioId)
                return files[i].fileName;
        return qsTr("Not Selected");
    }
    AutoReplyDialog {
        id: autoReplyDialog
        cfg: page.feat("autoReply")
        fileList: page.feat("audioFileList")
        aac: snd.gates.aac === true
        isAdmin: page.isAdmin
    }
    readonly property bool buttonOn: parseInt(page.speakerBc.visitorLoudspeaker) === 1
    readonly property var buttonAudio: page.feat("doorbellButtonAudio")
    // The custom audio file, else the auto reply's file (> -1).
    readonly property int replyAudioId: {
        var list = page.feat("audioFileList"), files = list && list.files ? list.files : [];
        for (var i = 0; i < files.length; ++i)
            if (files[i].custom === true)
                return files[i].id;
        var ar = page.feat("autoReply");
        return ar && ar.audioId > -1 ? ar.audioId : -1;
    }
    // A doorbell's Device Volume gives way to the visitor, talk and reply,
    // and non-alarm volumes when the reply carries any of them.
    readonly property bool doorbellSplitVolumes: snd.doorbell
        && (page.speakerBc.visitorVolume !== undefined || page.speakerBc.talkAndReplyVolume !== undefined
            || page.speakerBc.nonAlarmVolume !== undefined)
    property string playNote: ""
    property bool playNoteError: false
    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "action:playAudio")
                return;
            snd.playNote = ok ? qsTr("Playing sound on device...") : qsTr("Operation failed. Please try again.");
            snd.playNoteError = !ok;
        }
    }
    EmptyCard { visible: !page.sectionLoaded; text: qsTr("Loading…") }
    EmptyCard {
        visible: page.sectionLoaded && snd.gatesKnown && snd.gates.page !== true
        text: qsTr("This camera has no sound settings.")
    }
    SettingsCard {
        title: qsTr("Audio")
        visible: snd.gate("page")
        // Record Audio over Baichuan (feature encodeCfg, cmd 56/57): on when
        // the main or sub stream records audio, or the extend (third) stream;
        // the switch sets all three.
        SwitchRow {
            readonly property var enc: page.feat("encodeCfg")
            label: qsTr("Record Audio")
            visible: snd.gate("audio") && enc !== null && enc["mainStream/present"] === true
            readonly property bool on: enc !== null && (enc["mainStream/audio"] === 1 || enc["subStream/audio"] === 1
                                       || (snd.gates.exStream === true && enc["thirdStream/audio"] === 1))
            hint: snd.gates.audioFrameSep === true ? qsTr("When off, recordings have no sound.")
                  : qsTr("When off, the live picture and recordings have no sound.")
            enabledCtl: page.isAdmin
            checked: on
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "encodeCfg",
                { "mainStream/audio": v ? 1 : 0, "subStream/audio": v ? 1 : 0, "thirdStream/audio": v ? 1 : 0 })
        }
        // the doorbell button sound (<visitorLoudspeaker>), its volume while
        // on, and a one-off audition of the button tone.
        SwitchRow {
            label: qsTr("Doorbell Button Sound")
            hint: page.speakerBc.visitorVolume === undefined
                  ? qsTr("When off, the doorbell makes no sound when pressed.") : ""
            visible: snd.gate("buttonSound")
            enabledCtl: page.isAdmin && page.speakerBc.visitorLoudspeaker !== undefined
            checked: snd.buttonOn
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 264, 265, { "visitorLoudspeaker": v ? 1 : 0 })
        }
        SliderRow {
            label: qsTr("Button sound volume")
            from: 0; to: 100
            visible: snd.gate("buttonSound") && snd.buttonOn && page.speakerBc.visitorVolume !== undefined
            enabledCtl: page.isAdmin
            value: parseInt(page.speakerBc.visitorVolume || "0")
            hint: value === 0 ? qsTr("Muted") : ""
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 264, 265, { "visitorVolume": v })
        }
        ActionRow {
            label: qsTr("Play button sound")
            hint: snd.playNote
            visible: snd.gate("buttonSound") && snd.buttonOn && snd.gates.doorbellAudio === true
            enabledCtl: page.isAdmin
            button: qsTr("Play")
            onClicked: Devices.playDeviceAudio(page.deviceRow, "button")
        }
        // The tone the button plays, shown while the button sound is on.
        // Other tones would need Reolink's cloud list, which isn't used here;
        // the default tone can be put back (id -3, type default).
        ActionRow {
            readonly property var cfg: snd.buttonAudio
            readonly property bool isDefault: !cfg || cfg.id === -3 || cfg.type === "default"
            label: qsTr("Tone")
            hint: !cfg ? "" : (isDefault || cfg.fileName === "" ? qsTr("Default") : cfg.fileName)
            visible: snd.gate("buttonSound") && snd.buttonOn && snd.gates.doorbellAudio === true && cfg !== null
            enabledCtl: page.isAdmin && !isDefault
            button: qsTr("Use default")
            onClicked: Devices.writeFeature(page.deviceRow, "doorbellButtonAudio",
                { "id": -3, "type": "default", "extId": "-3", "fileName": "Default Reply" })
        }
        // The talk and quick reply volume, with an audition of the reply file
        // when there is one.
        SliderRow {
            label: qsTr("Volume of talk and replies")
            from: 0; to: 100
            visible: snd.gate("replyVolume") && page.speakerBc.talkAndReplyVolume !== undefined
            enabledCtl: page.isAdmin
            value: parseInt(page.speakerBc.talkAndReplyVolume || "0")
            hint: value === 0 ? qsTr("Muted") : ""
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 264, 265, { "talkAndReplyVolume": v })
        }
        ActionRow {
            label: qsTr("Play quick reply")
            hint: snd.playNote
            visible: snd.gate("replyVolume") && page.speakerBc.talkAndReplyVolume !== undefined
                     && snd.replyAudioId > -1
            enabledCtl: page.isAdmin
            button: qsTr("Play")
            onClicked: Devices.playDeviceAudio(page.deviceRow, "file", snd.replyAudioId)
        }
        // the Auto-Reply entry, its value the reply's state.
        ActionRow {
            label: qsTr("Auto-Reply")
            hint: snd.autoReplyValue
            visible: snd.autoReply && page.feat("autoReply") !== null
            button: qsTr("Edit")
            onClicked: autoReplyDialog.openFor(page.deviceRow)
        }
        // the help dialog's text as the hint.
        SwitchRow { label: qsTr("Noise Reduction")
            hint: qsTr("More noise reduction makes voices thinner and picks up less from far away. Good starting points:")
                  + "\n" + qsTr("Quiet places (home, office): low")
                  + "\n" + qsTr("Loud places (street, garden): high")
            visible: snd.gate("denoise") && page.denoiseBc.enable !== undefined
            enabledCtl: page.isAdmin
            checked: parseInt(page.denoiseBc.enable) === 1
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 439, 440, { "enable": v ? 1 : 0 }) }
        // The level shows only while noise reduction is on, on a flipped
        // slider labelled Low at the left and High at the right, so level 5
        // sits under Low and 1 under High.
        SliderRow { label: qsTr("Noise reduction level"); from: 5; to: 1
            hint: qsTr("Left: Low · Right: High")
            visible: snd.gate("denoise") && page.denoiseBc.level !== undefined
                     && parseInt(page.denoiseBc.enable) === 1
            enabledCtl: page.isAdmin
            value: parseInt(page.denoiseBc.level || "3")
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 439, 440, { "level": v }) }
        SliderRow {
            // 0 toasts "Muted".
            label: talk ? qsTr("Speaker Volume") : qsTr("Device Volume")
            readonly property int current: parseInt(page.speakerBc[volumeKey] || "0")
            hint: current === 0 ? qsTr("Muted")
                                : (talk ? "" : qsTr("Siren and Two-Way Audio Volume"))
            from: 0; to: 100
            visible: snd.gate("volume") && page.speakerBc[volumeKey] !== undefined && !snd.doorbellSplitVolumes
            enabledCtl: page.isAdmin
            value: current
            onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 264, 265,
                talk ? { "talkVolume": v, "volume": v } : { "volume": v })
        }
        // duration 10, times 1.
        ActionRow {
            label: qsTr("Test sound")
            hint: qsTr("Plays a sound on the camera at this volume.")
            visible: snd.gate("volume") && page.speakerBc[volumeKey] !== undefined && !snd.doorbellSplitVolumes
            enabledCtl: page.isAdmin
            button: qsTr("Play")
            onClicked: Devices.playDeviceAudio(page.deviceRow, "volume", snd.gates.powerOnAudio === true ? 1 : 0)
        }
    }
}
