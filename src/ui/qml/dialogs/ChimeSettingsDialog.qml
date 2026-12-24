import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// One Reolink Chime's pages (DeviceManagerChime.cpp).
// "info": the name, Firmware Ver. and Reset Device.
AppDialog {
    id: dlg
    defaultButton: saveBtn
    form: true
    initialFocus: mode === "info" ? nameField : null
    width: 520

    property int row: -1
    property bool silentMode: false
    property var cfgPaired: []
    property string resetTip: ""
    signal changed()

    property var cfg: []           // the working copy of cfgPaired
    property var chimeId: -1
    property var chimeData: ({})
    property string mode: "sound" // sound | info | mute | tone
    property var option: null
    property var silent: null
    property var toneItem: null
    property int toneValue: 10
    property bool muteOn: false
    property int muteDuration: 1800
    property bool busy: false
    property string note: ""
    property bool noteError: false
    property bool dirty: false

    readonly property int musicCount: 10
    readonly property var toneNames: [qsTr("City Bird"), qsTr("Original Tune"), qsTr("Piano Key"), qsTr("Loop"),
                                      qsTr("Attraction"), qsTr("Hop Hop"), qsTr("Good Day"), qsTr("Operetta"),
                                      qsTr("Moonlight"), qsTr("Way Back Home")]
    readonly property var order: ["BTC", "CTB", "pir", "visitor", "md", "people", "person", "vehicle", "nonMotorVehicle",
                                  "dogCat", "animal", "package", "cry", "sound", "lmsg", "unlock", "face", "crossline",
                                  "intrusion", "loitering", "legacy", "loss", "tamper", "other", "movementDetect"]
    function typeLabel(t) {
        var m = { "md": qsTr("Motion"), "people": qsTr("Person"), "vehicle": qsTr("Vehicle"), "dogCat": qsTr("Animal"),
                  "package": qsTr("Package"), "other": qsTr("Others"), "visitor": qsTr("Ring"), "face": qsTr("Face"),
                  "pir": qsTr("PIR"), "rf": qsTr("PIR"), "io": qsTr("IO Alarm"), "videoLoss": qsTr("Video Loss"),
                  "timer": qsTr("Timer") };
        return m[t] || qsTr("Sound");
    }
    readonly property var cfgItem: {
        for (var i = 0; i < cfg.length; i++)
            if (cfg[i].id === chimeId) return cfg[i];
        return null;
    }
    readonly property var alarms: {
        var l = cfgItem && cfgItem.alarm ? cfgItem.alarm.slice() : [];
        return l.sort(function (a, b) { return dlg.order.indexOf(a.type) - dlg.order.indexOf(b.type); });
    }
    readonly property bool silentActive: silent !== null && silent.enable === true && silent.remainTime > 0
    function toneText(a) {
        return a.enable ? (toneNames[a.musicId] || toneNames[0]) : qsTr("Off");
    }
    function endText(secs) {
        return qsTr("Expected ending at %1").arg(Qt.formatDateTime(new Date(Date.now() + secs * 1000), "yyyy/MM/dd HH:mm"));
    }
    function durationLabel(s) {
        var h = s / 3600;
        return h < 1 ? qsTr("%1min").arg(Math.round(h * 60)) : qsTr("%1h").arg(h);
    }
    function nameError(v) {
        if (!v.trim()) return qsTr("Can't be blank");
        if (!/^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(v))
            return qsTr("No space at the start or end, and no two spaces in a row.");
        if (!/^[a-zA-Z0-9()\-_+=[\]{}.\s]*$/.test(v)) return qsTr("Please enter valid characters.");
        if (v.length < 1 || v.length > 31) return qsTr("At most %1 characters").arg(31);
        return "";
    }

    function openFor(c, m) {
        chimeId = c.id; chimeData = c; mode = m; option = null; silent = null; cfg = cfgPaired;
        note = ""; busy = false; dirty = false;
        nameField.text = c.optionName || c.name || "";
        Devices.chime(row, "option", { id: c.id });
        if (silentMode) Devices.chime(row, "silent", { id: c.id });
        open();
    }
    onClosed: if (dirty) changed()

    Connections {
        target: Devices
        enabled: dlg.visible
        function onChimeDone(r, action, res) {
            if (r !== dlg.row || res.id !== dlg.chimeId) return;
            if (action === "option") {
                if (!res.error) { dlg.option = res.option; if (!nameField.activeFocus) nameField.text = res.option.name; }
            } else if (action === "silent" || action === "setSilent") {
                if (res.silentMode) dlg.silent = res.silentMode;
                if (action === "setSilent") {
                    dlg.busy = false;
                    if (res.ok) dlg.mode = "sound";
                    else { dlg.note = qsTr("Operation failed. Please try again."); dlg.noteError = true; }
                }
            } else if (action === "setOption") {
                dlg.busy = false;
                dlg.dirty = true;
                if (!res.ok) { dlg.note = qsTr("Operation failed. Please try again."); dlg.noteError = true; return; }
                dlg.option = res.option;
                if (res.rang === false) { dlg.note = qsTr("The tune didn't play. Check the doorbell and the chime."); dlg.noteError = true; }
                else if (dlg.mode === "info") { dlg.note = qsTr("Saved"); dlg.noteError = false; }
            } else if (action === "setCfg") {
                dlg.busy = false;
                dlg.dirty = true;
                if (res.ok) {
                    if (res.cfg && res.cfg.paired) dlg.cfg = res.cfg.paired;
                    dlg.mode = "sound";
                } else {
                    dlg.note = qsTr("Operation failed. Please try again."); dlg.noteError = true;
                }
            }
        }
    }

    title: mode === "info" ? qsTr("Device Info") : mode === "mute" ? qsTr("Silent")
           : mode === "tone" ? (toneItem ? typeLabel(toneItem.type) : qsTr("Ringtone")) : qsTr("Sound")

    contentItem: ColumnLayout {
        spacing: 6

        // ---- sound --------------------------------------------------------
        ColumnLayout {
            visible: dlg.mode === "sound"
            Layout.fillWidth: true
            spacing: 0
            SliderRow {
                label: qsTr("Volume")
                hint: qsTr("The chime plays a tune so you can hear the new volume.")
                visible: dlg.option !== null
                from: dlg.option ? dlg.option.volumeMin : 0
                to: dlg.option ? Math.max(dlg.option.volumeMax, dlg.option.volumeMin + 1) : 100
                value: dlg.option ? dlg.option.volume : 0
                enabledCtl: !dlg.busy
                onCommit: (v) => {
                    dlg.note = "";
                    if (dlg.silentActive) {
                        dlg.note = qsTr("The chime is silenced right now, so this didn't work."); dlg.noteError = true;
                        var o = dlg.option; dlg.option = null; dlg.option = o; // snap back
                        return;
                    }
                    dlg.busy = true;
                    Devices.chime(dlg.row, "setOption", { id: dlg.chimeId, volume: v, ringAfter: true });
                }
            }
            ActionRow {
                visible: dlg.silentMode
                label: qsTr("Silent")
                hint: dlg.silentActive ? dlg.endText(dlg.silent.remainTime) : ""
                button: dlg.silent === null ? "" : dlg.silentActive ? qsTr("On") : qsTr("Off")
                onClicked: {
                    dlg.muteOn = dlg.silentActive;
                    var d = (dlg.silent && dlg.silent.duration) ? dlg.silent.duration : 1800;
                    dlg.muteDuration = d;
                    dlg.note = "";
                    dlg.mode = "mute";
                }
            }
            SettingsSubHeader { visible: dlg.alarms.length > 0; Layout.fillWidth: true; text: qsTr("Ringtone") }
            Repeater {
                model: dlg.alarms
                delegate: ActionRow {
                    required property var modelData
                    Layout.fillWidth: true
                    label: dlg.typeLabel(modelData.type)
                    hint: dlg.toneText(modelData)
                    button: qsTr("Change")
                    onClicked: {
                        dlg.toneItem = modelData;
                        dlg.toneValue = modelData.enable ? modelData.musicId : dlg.musicCount;
                        dlg.note = "";
                        dlg.mode = "tone";
                    }
                }
            }
        }

        // ---- silent -------------------------------------------------------
        ColumnLayout {
            visible: dlg.mode === "mute"
            Layout.fillWidth: true
            spacing: 4
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                color: Theme.textMuted; font.pixelSize: 12
                text: qsTr("Starts now: the chime stays quiet for the time you chose.")
            }
            SwitchRow {
                label: qsTr("Silent")
                checked: dlg.muteOn
                onCommit: (v) => { dlg.muteOn = v; if (v) dlg.muteDuration = 1800; }
            }
            Text {
                visible: dlg.muteOn
                color: Theme.textMuted; font.pixelSize: 12
                text: dlg.endText(dlg.muteDuration)
            }
            Repeater {
                model: dlg.muteOn ? [1800, 3600, 7200, 21600, 43200] : []
                delegate: AppRadio {
                    required property var modelData
                    text: dlg.durationLabel(modelData)
                    checked: dlg.muteDuration === modelData
                    onClicked: dlg.muteDuration = modelData
                }
            }
        }

        // ---- ringtone -----------------------------------------------------
        ColumnLayout {
            visible: dlg.mode === "tone"
            Layout.fillWidth: true
            spacing: 0
            Repeater {
                model: dlg.musicCount + 1
                delegate: AppRadio {
                    required property int index
                    text: index < dlg.musicCount ? dlg.toneNames[index] : qsTr("Off")
                    checked: dlg.toneValue === index
                    // The chime plays the tune.
                    onClicked: {
                        dlg.toneValue = index;
                        if (index < dlg.musicCount)
                            Devices.chime(dlg.row, "ring", { id: dlg.chimeId, musicId: index });
                    }
                }
            }
        }

        // ---- device info --------------------------------------------------
        ColumnLayout {
            visible: dlg.mode === "info"
            Layout.fillWidth: true
            spacing: 4
            Text { text: qsTr("Edit Names"); color: Theme.text; font.pixelSize: 12; font.bold: true }
            RowLayout {
                Layout.fillWidth: true
                AppTextField {
                    id: nameField
                    Layout.fillWidth: true
                    placeholderText: qsTr("Enter Name")
                    maximumLength: 31
                    enabled: !dlg.busy && page.isAdmin
                    onTextEdited: nameErr.text = dlg.nameError(text)
                }
                ActionButton {
                    text: qsTr("Save")
                    enabled: !dlg.busy && page.isAdmin && !nameErr.text && dlg.option !== null
                             && nameField.text !== dlg.option.name
                    onClicked: {
                        var e = dlg.nameError(nameField.text);
                        nameErr.text = e;
                        if (e) return;
                        dlg.busy = true; dlg.note = "";
                        Devices.chime(dlg.row, "setOption", { id: dlg.chimeId, name: nameField.text });
                    }
                }
            }
            Text { id: nameErr; visible: text.length > 0; color: Theme.danger; font.pixelSize: 12; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                color: Theme.textMuted; font.pixelSize: 11
                text: qsTr("1 to 31 characters: English letters, digits, spaces and [] {} () - = + only.")
            }
            InfoRow {
                label: qsTr("Firmware Ver.")
                value: dlg.cfgItem && dlg.cfgItem.version ? dlg.cfgItem.version : "--"
            }
            SettingsSubHeader { Layout.fillWidth: true; text: qsTr("Reset Device") }
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                color: Theme.textMuted; font.pixelSize: 12
                text: dlg.resetTip
            }
        }

        Text {
            visible: dlg.note.length > 0
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            color: dlg.noteError ? Theme.danger : Theme.textMuted; font.pixelSize: 12
            text: dlg.note
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            ActionButton {
                text: qsTr("Back")
                visible: dlg.mode === "mute" || dlg.mode === "tone"
                enabled: !dlg.busy
                onClicked: { dlg.note = ""; dlg.mode = "sound"; }
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                id: saveBtn
                primary: true
                visible: dlg.mode === "mute" || dlg.mode === "tone"
                enabled: !dlg.busy && page.isAdmin
                         && (dlg.mode !== "tone" || !dlg.toneItem
                             || dlg.toneValue !== (dlg.toneItem.enable ? dlg.toneItem.musicId : dlg.musicCount))
                text: qsTr("Save")
                onClicked: {
                    dlg.busy = true; dlg.note = "";
                    if (dlg.mode === "mute") {
                        Devices.chime(dlg.row, "setSilent", { id: dlg.chimeId, enable: dlg.muteOn, duration: dlg.muteDuration });
                        return;
                    }
                    // This chime's alarm entry gets musicId (0 when Off) and
                    // enable.
                    var on = dlg.toneValue !== dlg.musicCount;
                    var list = JSON.parse(JSON.stringify(dlg.cfg));
                    for (var i = 0; i < list.length; i++) {
                        if (list[i].id !== dlg.chimeId) continue;
                        for (var j = 0; j < (list[i].alarm || []).length; j++)
                            if (list[i].alarm[j].type === dlg.toneItem.type) {
                                list[i].alarm[j].musicId = on ? dlg.toneValue : 0;
                                list[i].alarm[j].enable = on;
                            }
                    }
                    Devices.chime(dlg.row, "setCfg", { paired: list });
                }
            }
            ActionButton {
                visible: dlg.mode === "sound" || dlg.mode === "info"
                text: qsTr("Close")
                onClicked: dlg.close()
            }
        }
    }
}
