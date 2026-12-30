import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Reolink Chime pairing from the Chime page.
// - "model" (only when the doorbell does both kinds): Chime (Hardware V2) and
//   Chime Plus pair two-way, Hardware V2.1 one-way.
// - "plug" (step 1), "press" (step 2; the one-way page adds the "not several
//   at once" tip). Next: two-way -> "scan" (enterPairingMode, the wire-490
//   scan reports, exitPairingMode on leaving, a refused enter says another
//   device is operating the doorbell, the third failure the check-status
//   text); one-way -> enterOneWayPairingMode then "hear" (step 3: Next once
//   "I heard the sound" is ticked sends oneWaySucc, whose reply id is the new
//   chime; "Didn't hear" -> "tips", step 5, re-pair = enterOneWayPairingMode
//   again).
// upgrading / fail / success opens "upgrade" (polled); else "name" (Skip /
// Finish).
AppDialog {
    id: dlg
    defaultButton: nextBtn
    closePolicy: Popup.NoAutoClose
    keyCloses: !pairing && !busy && step !== "success"
    closeAction: () => dlg.finish()
    width: 520

    property int row: -1
    property bool update: false
    signal changed()

    property string supported: "none"
    property string step: "model"
    property bool twoWay: true
    property var scanned: []
    property string scanError: ""  // "" | busy | failed
    property int scanFailures: 0
    property bool pairing: false
    property var pairingId: -1
    property var pairedId: -1
    property bool heard: false
    property int upgradeTries: 0
    property var upgradeState: null
    property bool busy: false
    property bool didPair: false
    property string note: ""

    function openFor(sup) {
        supported = sup;
        twoWay = sup !== "oneWay";
        step = sup === "oneAndTwoWay" ? "model" : "plug";
        note = ""; busy = false; didPair = false; pairedId = -1; heard = false;
        open();
    }
    function startScan() {
        scanned = []; scanError = ""; pairing = false; pairingId = -1;
        Devices.chimeScan(row, true);
    }
    function stopScan() { Devices.chimeScan(row, false); }
    function finish() {
        stopScan();
        upgradePoll.stop();
        if (didPair) changed();
        close();
    }
    onStepChanged: {
        if (step === "scan") { scanFailures = 0; startScan(); }
        else stopScan();
    }
    onClosed: { stopScan(); upgradePoll.stop(); }

    function pairDone() {
        if (twoWay && update) {
            busy = true; upgradeTries = 0;
            Devices.chime(row, "upgradeState");
            return;
        }
        toName();
    }
    function toName() {
        busy = false; step = "name";
        nameField.text = "";
        Devices.chime(row, "option", { id: pairedId });
    }
    function nameError(v) {
        if (!v.trim()) return qsTr("Can't be blank");
        if (!/^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(v))
            return qsTr("No space at the start or end, and no two spaces in a row.");
        if (!/^[a-zA-Z0-9()\-_+=[\]{}.\s]*$/.test(v)) return qsTr("Please enter valid characters.");
        if (v.length < 1 || v.length > 31) return qsTr("At most %1 characters").arg(31);
        return "";
    }
    function stateOf(list) {
        for (var i = 0; i < (list || []).length; i++)
            if (list[i].id === pairedId) return list[i];
        return null;
    }

    Timer {
        id: upgradePoll
        interval: 1000; repeat: true
        onTriggered: Devices.chime(dlg.row, "upgradeState")
    }
    Connections {
        target: Devices
        enabled: dlg.visible
        function onChimeScanUpdate(r, m) {
            if (r !== dlg.row || dlg.step !== "scan") return;
            if (m.error) {
                dlg.scanFailures += 1;
                dlg.scanError = m.error === "busy" ? "busy" : "failed";
                return;
            }
            if (!m.scanned) { dlg.scanFailures += 1; dlg.scanError = "failed"; return; }
            dlg.scanned = m.scanned;
        }
        function onChimeDone(r, action, res) {
            if (r !== dlg.row) return;
            if (action === "pair") {
                dlg.pairing = false;
                if (res.ok) {
                    dlg.didPair = true; dlg.pairedId = res.id; dlg.step = "success";
                } else {
                    dlg.pairingId = -1;
                    dlg.note = qsTr("Pairing failed. Please try again.");
                }
            } else if (action === "ctrl") {
                dlg.busy = false;
                if (!res.ok) { dlg.note = qsTr("Operation failed. Please try again."); return; }
                if (res.ctrl === "enterOneWayPairingMode") {
                    dlg.heard = false; dlg.step = "hear";
                } else if (res.ctrl === "oneWaySucc") {
                    dlg.didPair = true;
                    dlg.pairedId = res.value && res.value.id !== undefined ? res.value.id : 0;
                    dlg.step = "success";
                }
            } else if (action === "upgradeState" && (dlg.step === "success" || dlg.step === "upgrade")) {
                var s = res.error ? null : dlg.stateOf(res.upgradeStateList);
                if (dlg.step === "success") {
                    if (s && s.state === "unknow" && dlg.upgradeTries < 3) {
                        dlg.upgradeTries += 1;
                        Devices.chime(dlg.row, "upgradeState");
                        return;
                    }
                    if (s && (s.state === "upgrading" || s.state === "fail" || s.state === "success")) {
                        dlg.busy = false; dlg.upgradeState = s; dlg.step = "upgrade";
                        if (s.state === "upgrading") upgradePoll.start();
                        return;
                    }
                    dlg.toName();
                } else if (s) {
                    dlg.upgradeState = s;
                    if (s.state !== "upgrading") upgradePoll.stop();
                }
            } else if (action === "option" && dlg.step === "name" && res.id === dlg.pairedId) {
                if (!res.error && !nameField.text) nameField.text = res.option.name;
            } else if (action === "setOption" && dlg.step === "name") {
                dlg.busy = false;
                if (res.ok) dlg.finish();
                else dlg.note = qsTr("Operation failed. Please try again.");
            }
        }
    }

    title: qsTr("Chime Connection")
    component Title: Text {
        Layout.fillWidth: true
        color: Theme.text; font.pixelSize: 15; font.bold: true; wrapMode: Text.WordWrap
        horizontalAlignment: Text.AlignHCenter
    }
    component Note: Text {
        Layout.fillWidth: true
        color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
        horizontalAlignment: Text.AlignHCenter
    }

    contentItem: ColumnLayout {
        spacing: 10

        // ---- step 0: which chime ----
        Title { visible: dlg.step === "model"; text: qsTr("Which chime do you want to pair?") }
        Repeater {
            model: dlg.step === "model" ? [{ t: qsTr("%1 Chime (Hardware V2)").arg("Reolink"), two: true },
                                           { t: qsTr("%1 Chime (Hardware V2.1)").arg("Reolink"), two: false },
                                           { t: qsTr("%1 Chime Plus").arg("Reolink"), two: true }] : []
            delegate: ActionButton {
                required property var modelData
                Layout.fillWidth: true
                text: modelData.t
                onClicked: { dlg.twoWay = modelData.two; dlg.step = "plug"; }
            }
        }

        // ---- steps 1 and 2 ----
        Title { visible: dlg.step === "plug"; text: qsTr("Plug Chime into socket.") }
        Title { visible: dlg.step === "press"; text: qsTr("Hold the setting button on the %1 until pairing starts.").arg(qsTr("Chime")) }
        Note {
            visible: dlg.step === "press" && !dlg.twoWay
            color: Theme.dangerText
            text: qsTr("Hold the setting button on one chime at a time, not on several.")
        }

        // ---- two-way scan -------------------------------------------------
        ColumnLayout {
            visible: dlg.step === "scan"
            Layout.fillWidth: true
            spacing: 8
            Note {
                visible: dlg.scanError !== ""
                color: Theme.danger
                text: dlg.scanError === "busy" ? qsTr("The search didn't start because someone else is using the doorbell.")
                      : dlg.scanFailures >= 3 ? qsTr("Nothing found. Check your network, the %1 and the chime.").arg(qsTr("Doorbell"))
                      : qsTr("The search didn't start. Click the button to try again.")
            }
            ActionButton {
                visible: dlg.scanError !== ""
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Retry")
                onClicked: dlg.startScan()
            }
            RowLayout {
                visible: dlg.scanError === ""
                Layout.alignment: Qt.AlignHCenter
                Title { Layout.fillWidth: false; text: qsTr("Searching…") }
                BusyIndicator { implicitWidth: 24; implicitHeight: 24; running: parent.visible }
            }
            Note { visible: dlg.scanError === ""; text: qsTr("Which %1 should ring for this doorbell?").arg(qsTr("Chime")) }
            Repeater {
                model: dlg.scanError === "" ? dlg.scanned : []
                delegate: SettingsItem {
                    required property var modelData
                    Layout.fillWidth: true
                    label: modelData.name
                    hint: "ID: " + modelData.id
                    ActionButton {
                        text: dlg.pairing && dlg.pairingId === modelData.id ? qsTr("Pairing") : qsTr("Pair")
                        enabled: !dlg.pairing
                        onClicked: {
                            dlg.note = "";
                            dlg.pairing = true;
                            dlg.pairingId = modelData.id;
                            Devices.chimePair(modelData.id);
                        }
                    }
                }
            }
        }

        // ---- one-way step 3 and 5 ----
        Title { visible: dlg.step === "hear"; text: qsTr("Pairing… The chime goes \"didi\" when it's done.") }
        AppCheckBox {
            visible: dlg.step === "hear"
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("I heard the sound")
            checked: dlg.heard
            onToggled: dlg.heard = checked
        }
        Title { visible: dlg.step === "tips"; text: qsTr("No \"didi\" from the chime?") }
        Note {
            visible: dlg.step === "tips"
            horizontalAlignment: Text.AlignLeft
            text: qsTr("Try the following steps:") + "\n1. "
                  + qsTr("The chime should be no more than 10m from the doorbell.") + "\n2. "
                  + qsTr("The doorbell and the chime both need power and a network connection.") + "\n3. "
                  + qsTr("To start pairing, hold the chime's setting button once more.")
        }

        // ---- step 4 ----
        Title { visible: dlg.step === "success"; text: qsTr("Pairing succeeded") }
        Note { visible: dlg.step === "success"; text: qsTr("Press the doorbell. The %1 should ring or blink.").arg(qsTr("Chime")) }

        // ---- upgrade ------------------------------------------------------
        ColumnLayout {
            visible: dlg.step === "upgrade"
            Layout.fillWidth: true
            spacing: 6
            Title {
                text: dlg.upgradeState === null ? "" : dlg.upgradeState.state === "upgrading" ? qsTr("Upgrading...")
                      : dlg.upgradeState.state === "fail" ? qsTr("Failed") : qsTr("Done")
            }
            RowLayout {
                visible: dlg.upgradeState !== null && dlg.upgradeState.state === "upgrading"
                Layout.alignment: Qt.AlignHCenter
                BusyIndicator { implicitWidth: 24; implicitHeight: 24; running: parent.visible }
            }
            Note {
                text: dlg.upgradeState === null ? ""
                      : dlg.upgradeState.state === "upgrading"
                        ? qsTr("The %1 needs newer firmware.\nThe update takes 2 to 3 minutes.\nDon't unplug the %2 until it's done.").arg(qsTr("Chime")).arg(qsTr("Chime"))
                      : dlg.upgradeState.state === "fail" ? qsTr("Add %1 once more in the settings.").arg(qsTr("Chime")) : ""
                color: dlg.upgradeState && dlg.upgradeState.state === "fail" ? Theme.danger : Theme.textMuted
            }
        }

        // ---- name ---------------------------------------------------------
        ColumnLayout {
            visible: dlg.step === "name"
            Layout.fillWidth: true
            spacing: 6
            Title { text: qsTr("Device added") }
            Note { text: qsTr("Name %1").arg(qsTr("Chime")) }
            AppTextField {
                id: nameField
                Layout.fillWidth: true
                placeholderText: qsTr("Enter Name")
                maximumLength: 31
                enabled: !dlg.busy
                onTextEdited: nameErr.text = dlg.nameError(text)
            }
            Note { id: nameErr; visible: text.length > 0; color: Theme.danger; horizontalAlignment: Text.AlignLeft }
            Note {
                horizontalAlignment: Text.AlignLeft
                text: qsTr("1 to 31 characters: English letters, digits, spaces and [] {} () - = + only.")
            }
        }

        Note { visible: dlg.note.length > 0; text: dlg.note; color: Theme.danger }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            ActionButton {
                text: dlg.step === "scan" || dlg.step === "name" || dlg.step === "upgrade" ? qsTr("Finish") : qsTr("Cancel")
                visible: dlg.step !== "success"
                enabled: !dlg.pairing && !dlg.busy
                onClicked: dlg.finish()
            }
            ActionButton {
                text: qsTr("No \"didi\" from the chime?")
                visible: dlg.step === "hear"
                enabled: !dlg.busy
                onClicked: dlg.step = "tips"
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                id: nextBtn
                primary: true
                visible: dlg.step === "plug" || dlg.step === "press" || dlg.step === "hear" || dlg.step === "tips"
                         || dlg.step === "success" || dlg.step === "name"
                         || (dlg.step === "upgrade" && dlg.upgradeState !== null && dlg.upgradeState.state === "success")
                enabled: !dlg.busy && (dlg.step !== "hear" || dlg.heard)
                         && (dlg.step !== "name" || (nameField.text.trim().length > 0 && !nameErr.text))
                text: dlg.step === "tips" ? qsTr("re-pair") : dlg.step === "name" ? qsTr("Finish") : qsTr("Next")
                onClicked: {
                    dlg.note = "";
                    if (dlg.step === "plug") dlg.step = "press";
                    else if (dlg.step === "press" || dlg.step === "tips") {
                        if (dlg.twoWay) dlg.step = "scan";
                        else { dlg.busy = true; Devices.chime(dlg.row, "ctrl", { ctrl: "enterOneWayPairingMode" }); }
                    } else if (dlg.step === "hear") {
                        dlg.busy = true;
                        Devices.chime(dlg.row, "ctrl", { ctrl: "oneWaySucc" });
                    } else if (dlg.step === "success") dlg.pairDone();
                    else if (dlg.step === "upgrade") dlg.toName();
                    else if (dlg.step === "name") {
                        var e = dlg.nameError(nameField.text);
                        nameErr.text = e;
                        if (e) return;
                        dlg.busy = true;
                        Devices.chime(dlg.row, "setOption", { id: dlg.pairedId, name: nameField.text });
                    }
                }
            }
        }
    }
}
