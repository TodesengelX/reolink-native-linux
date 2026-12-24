import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A doorbell's Chime page (DeviceManagerChime.cpp). Existing Wired Chime
// (<doorbellVersion> bit 1), the Reolink Chime list (bit 0 two-way or bit 5
// one-way) and, for a doorbell with neither that isn't on a Home Hub, the old
// doorbell's chime tips. The Home Hub ring entry (hub cameras) and smart
// integration (cloud) are not here.
ColumnLayout {
    id: chime
    spacing: 16
    readonly property var gates: {
        var f = page.feat("chimeGates");
        return f && f.range ? f.range : ({});
    }
    readonly property bool gatesDone: page.featuresLoaded(["chimeGates"])
    readonly property bool reolink: gates.reolinkChime === true
    readonly property bool wired: gates.wiredChime === true
    readonly property bool oldDoorbell: gatesDone && gates.doorbell === true && !reolink && !page.hostIsHub
    readonly property string supported: gates.twoWay && gates.oneWay ? "oneAndTwoWay"
                                        : gates.twoWay ? "twoWay" : gates.oneWay ? "oneWay" : "none"

    property var info: null       // the load result
    property string loadState: "loading" // loading | success | error
    property int failures: 0
    property string note: ""
    property bool noteError: false
    readonly property var paired: info && info.paired ? info.paired : []
    readonly property int maxPaired: info && info.maxPairedNum ? info.maxPairedNum : 5
    readonly property var cfgPaired: info && info.cfg && info.cfg.paired ? info.cfg.paired : []

    function load() {
        if (!reolink || page.deviceRow < 0) return;
        loadState = "loading";
        Devices.chime(page.deviceRow, "load");
    }
    onReolinkChanged: loadWhenShown()
    // Loads only while the Settings page is shown; a camera picked while
    // it's hidden loads when it's shown again.
    property bool loadPending: false
    function loadWhenShown() {
        if (page.visible) { loadPending = false; load(); } else loadPending = true;
    }
    Connections {
        target: page
        function onVisibleChanged() { if (page.visible && chime.loadPending) chime.loadWhenShown(); }
    }
    Component.onCompleted: loadWhenShown()
    Connections {
        target: page
        function onDeviceRowChanged() { chime.info = null; chime.failures = 0; chime.loadWhenShown(); }
    }
    function say(t, err) { note = t; noteError = err === true; }
    function chimeName(c) {
        var n = c.optionName || c.name;
        return n ? n : qsTr("Chime");
    }
    function cfgOf(id) {
        for (var i = 0; i < cfgPaired.length; i++)
            if (cfgPaired[i].id === id) return cfgPaired[i];
        return null;
    }
    function startPair() {
        if (paired.length >= maxPaired) {
            say(qsTr("This doorbell already has %1 %2s, which is all it can take. Delete one first.")
                .arg(maxPaired).arg(qsTr("Chime")), true);
            return;
        }
        say("");
        pairDialog.openFor(chime.supported);
    }

    Connections {
        target: Devices
        function onChimeDone(row, action, r) {
            if (row !== page.deviceRow) return;
            if (action === "load") {
                if (r.error) { chime.failures += 1; chime.loadState = "error"; return; }
                chime.failures = 0;
                chime.info = r;
                chime.loadState = "success";
            } else if (action === "unpair") {
                chime.say(r.ok ? qsTr("Deleted.") : qsTr("Operation failed. Please try again."), !r.ok);
                chime.load();
            } else if (action === "ring" && !settingsDialog.visible) {
                if (r.silent) chime.say(qsTr("The chime is silenced right now, so this didn't work."), true);
                else chime.say(r.ok ? qsTr("Sent. Your chime should say something now.")
                                    : qsTr("Operation failed. Please try again."), !r.ok);
            } else if (action === "setOption" && !settingsDialog.visible) {
                if (!r.ok) chime.say(qsTr("Operation failed. Please try again."), true);
                chime.load();
            }
        }
    }

    EmptyCard { visible: !chime.gatesDone; text: qsTr("Loading…") }
    EmptyCard {
        visible: chime.gatesDone && !chime.reolink && !chime.wired && !chime.oldDoorbell
        text: qsTr("This device has no chime settings.")
    }

    // ---- Existing Wired Chime ---------------------------------------------
    SettingsCard {
        visible: chime.wired
        title: qsTr("Existing Wired Chime")
        ActionRow {
            label: qsTr("Connect Your Existing Chime")
            hint: qsTr("Find your chime and set it up here.")
            button: qsTr("Set Up")
            enabledCtl: page.isAdmin
            onClicked: wiredDialog.openFor("setup")
        }
        ActionRow {
            label: qsTr("Advanced")
            hint: qsTr("Set the ringtone of your chime")
            button: qsTr("Chime Type")
            enabledCtl: page.isAdmin
            onClicked: wiredDialog.openFor("type")
        }
    }

    // ---- Reolink Chime ----------------------------------------------------
    SettingsCard {
        visible: chime.reolink
        title: qsTr("%1 Chime").arg("Reolink")
        EmptyCard {
            visible: chime.loadState === "loading" && chime.info === null
            Layout.fillWidth: true
            text: qsTr("Loading…")
        }
        ColumnLayout {
            visible: chime.loadState === "error"
            Layout.fillWidth: true
            SettingsItem {
                label: ""
                hint: chime.failures >= 3 ? qsTr("That didn't load. Check your network, the doorbell and the chime.")
                                          : qsTr("Load failed")
                hintIsWarning: true
            }
            ActionButton { text: qsTr("Retry"); onClicked: chime.load() }
        }
        // Empty state.
        ActionRow {
            visible: chime.loadState === "success" && chime.paired.length === 0
            label: qsTr("The doorbell needs a %1 paired to it first.").arg(qsTr("Chime"))
            button: qsTr("Go to Pair")
            enabledCtl: page.isAdmin
            onClicked: chime.startPair()
        }
        Repeater {
            model: chime.loadState !== "error" ? chime.paired : []
            delegate: ColumnLayout {
                id: cell
                required property var modelData
                required property int index
                readonly property bool online: modelData.netState !== "offline"
                Layout.fillWidth: true
                spacing: 0
                SettingsSubHeader { Layout.fillWidth: true; text: chime.chimeName(cell.modelData) }
                ActionRow {
                    label: chime.chimeName(cell.modelData)
                    hint: cell.online ? "" : qsTr("Not connected")
                    hintIsWarning: !cell.online
                    button: cell.online ? qsTr("Test") : ""
                    enabledCtl: page.isAdmin
                    onClicked: Devices.chime(page.deviceRow, "ring",
                                             { id: cell.modelData.id, musicId: 0, checkSilent: chime.gates.silentMode === true })
                }
                ActionRow {
                    visible: !cell.online
                    label: qsTr("Reset Device")
                    button: qsTr("How To")
                    onClicked: tipDialog.show(qsTr("Reset Device"), chimeResetTip)
                }
                SwitchRow {
                    visible: cell.online
                    label: qsTr("Light")
                    checked: cell.modelData.ledState === "on"
                    enabledCtl: page.isAdmin
                    onCommit: (v) => Devices.chime(page.deviceRow, "setOption", { id: cell.modelData.id, ledState: v ? "on" : "off" })
                }
                ActionRow {
                    visible: cell.online
                    label: qsTr("Sound")
                    button: qsTr("Settings")
                    enabledCtl: page.isAdmin
                    onClicked: settingsDialog.openFor(cell.modelData, "sound")
                }
                ActionRow {
                    visible: cell.online
                    label: qsTr("Device Info")
                    button: qsTr("Details")
                    onClicked: settingsDialog.openFor(cell.modelData, "info")
                }
                ActionRow {
                    label: qsTr("Delete")
                    button: qsTr("Delete")
                    danger: true
                    enabledCtl: page.isAdmin
                    onClicked: { deleteConfirm.chimeId = cell.modelData.id; deleteConfirm.open(); }
                }
            }
        }
        ActionRow {
            visible: chime.loadState === "success" && chime.paired.length > 0
            label: qsTr("Add Chime")
            button: qsTr("Add")
            enabledCtl: page.isAdmin
            onClicked: chime.startPair()
        }
        SettingsItem {
            visible: chime.note.length > 0
            label: ""
            hint: chime.note
            hintIsWarning: chime.noteError
        }
    }

    // ---- The old doorbell's chime -----------------------------------------
    SettingsCard {
        visible: chime.oldDoorbell
        title: qsTr("%1 Chime").arg("Reolink")
        ActionRow { label: qsTr("Pair"); button: qsTr("How To"); onClicked: tipDialog.show(qsTr("Pair"), chimeSyncTip) }
        ActionRow { label: qsTr("Set Volume"); button: qsTr("How To"); onClicked: tipDialog.show(qsTr("Set Volume"), chimeVolumeTip) }
        ActionRow { label: qsTr("Set Audio"); button: qsTr("How To"); onClicked: tipDialog.show(qsTr("Set Audio"), chimeAudioTip) }
        ActionRow { label: qsTr("Reset Device"); button: qsTr("How To"); onClicked: tipDialog.show(qsTr("Reset Device"), chimeResetTip) }
    }

    readonly property string chimeResetTip: qsTr("1. Unplug the chime.\n2. Hold its volume button while you plug it back in. Let go after 10 slow beeps and 4 quick ones: the chime is reset.")
    readonly property string chimeSyncTip: qsTr("A chime from the same box as the doorbell is already paired. To pair it again:\n1. Unplug the chime.\n2. Hold its setting button while you plug it back in, for about 5 seconds, until its light comes on.\n3. Press the doorbell once. Two flashes and two beeps from the chime mean it worked.")
    readonly property string chimeVolumeTip: qsTr("1. There are 5 steps: mute, low, moderate, loud and very loud.\n2. Two beeps tell you that you've reached low or very loud.\n3. On mute, the chime only blinks.")
    readonly property string chimeAudioTip: qsTr("The ringtone button moves to the next tune")

    ConfirmDialog {
        id: deleteConfirm
        property var chimeId: -1
        title: qsTr("Delete")
        calm: false
        message: qsTr("The doorbell will no longer ring this %1. Delete it?").arg(qsTr("Chime"))
        confirmLabel: qsTr("Delete")
        onConfirmed: { chime.say(""); Devices.chime(page.deviceRow, "unpair", { id: chimeId }); }
    }
    ConfirmDialog {
        id: tipDialog
        notice: true
        confirmLabel: qsTr("OK")
        function show(t, m) { title = t; message = m; open(); }
    }
    ChimeSettingsDialog {
        id: settingsDialog
        row: page.deviceRow
        silentMode: chime.gates.silentMode === true
        cfgPaired: chime.cfgPaired
        resetTip: chime.chimeResetTip
        onChanged: chime.load()
    }
    ChimePairDialog {
        id: pairDialog
        row: page.deviceRow
        update: chime.gates.update === true
        onChanged: chime.load()
    }
    WiredChimeDialog {
        id: wiredDialog
        row: page.deviceRow
    }
}
