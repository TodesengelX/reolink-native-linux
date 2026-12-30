import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Battery pack pairing (reached from the Extended Device page's type list):
// the intro, 1 turn on, 2 enter pairing mode, 3 scan ("Searching..." with the
// found battery packs, each with Pair, after 30 s with none the "ensure it's
// on" hint, a report with timeout > 0 is a failed scan, the third in a row
// "Failed to search", failing to enter pairing mode "Searching failed to
// start", pairing exits pairing mode), 4 complete (waits 5 s with "Checking
// battery pack version...", an upgrading pack opens the upgrading pages, a
// failed check their connection-lost page), then Name Your Battery Pack (Save
// / Skip).
AppDialog {
    id: dlg
    closePolicy: Popup.NoAutoClose
    // While its Cancel or Skip button is there.
    keyCloses: step === "name" ? !busy
             : !pairing && ["intro", "on", "enter", "scan"].indexOf(step) >= 0
    closeAction: () => dlg.finish()
    width: 500

    property int row: -1
    property var nameRule: function (v) { return ""; }
    signal changed()

    property string step: "intro" // intro | on | enter | scan | done | checking | upgrade | name
    property var dongles: []
    property int scanFailures: 0
    property bool scanFailed: false
    property bool enterFailed: false
    property bool timedOut: false
    property bool pairing: false
    property var pairingId: -1
    property var paired: null
    property var upgradeState: null
    property bool upgradeError: false
    property bool busy: false
    property string note: ""
    readonly property int maxScanFailures: 3

    function openFor() {
        step = "intro"; paired = null; note = ""; busy = false;
        open();
    }
    function startScan() {
        dongles = []; scanFailed = false; enterFailed = false; timedOut = false;
        if (scanFailures >= maxScanFailures) scanFailures = 0;
        pairing = false; pairingId = -1;
        discovery.restart();
        Devices.expansionScan(row, true);
    }
    function stopScan() { discovery.stop(); Devices.expansionScan(row, false); }
    function finish() {
        stopScan();
        if (paired) changed();
        close();
    }
    onStepChanged: {
        if (step === "scan") { scanFailures = 0; startScan(); }
        else stopScan();
    }
    onClosed: stopScan()

    Timer { id: discovery; interval: 30000; onTriggered: dlg.timedOut = true }
    Timer {
        id: checkDelay
        interval: 5000
        onTriggered: Devices.expansionDevice(dlg.row, "upgradeState")
    }
    Connections {
        target: Devices
        enabled: dlg.visible
        function onExpansionScanUpdate(r, m) {
            if (r !== dlg.row || dlg.step !== "scan") return;
            if (m.error) {
                if (m.error === "enterFailed") dlg.enterFailed = true;
                else dlg.scanFailed = true;
                return;
            }
            dlg.dongles = (m.dongleList || []).filter(function (d) { return d.deviceType === "batteryPack"; });
            if (m.timeout > 0) {
                dlg.scanFailures += 1;
                dlg.scanFailed = true;
            }
        }
        function onExpansionDeviceDone(r, action, res) {
            if (r !== dlg.row) return;
            if (action === "pair") {
                dlg.pairing = false;
                if (res.ok) {
                    dlg.paired = dlg.dongles.filter(function (d) { return d.id === res.id; })[0] || { id: res.id, name: "" };
                    dlg.step = "done";
                } else {
                    dlg.pairingId = -1;
                    dlg.note = qsTr("Pairing failed. Please try again.");
                }
            } else if (action === "upgradeState" && dlg.step === "checking") {
                var l = res.upgradeStateList || [];
                if (res.error) { dlg.upgradeError = true; dlg.step = "upgrade"; return; }
                if (l.length > 0 && l[0].state === "upgrading") { dlg.upgradeState = l[0]; dlg.upgradeError = false; dlg.step = "upgrade"; }
                else dlg.step = "name";
            } else if (action === "rename" && dlg.step === "name") {
                dlg.busy = false;
                if (res.ok) dlg.finish();
                else dlg.note = qsTr("Operation failed. Please try again later.");
            }
        }
    }

    title: qsTr("Battery Pack Pairing")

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

    readonly property int stepNo: ({ "on": 1, "enter": 2, "scan": 3, "done": 4 })[step] || 0
    readonly property bool scanError: step === "scan" && (scanFailed || enterFailed || scanFailures >= maxScanFailures)

    contentItem: ColumnLayout {
        spacing: 10
        RowLayout {
            visible: dlg.stepNo > 0
            Layout.fillWidth: true
            spacing: 4
            Repeater {
                model: 4
                Rectangle {
                    required property int index
                    Layout.fillWidth: true
                    implicitHeight: 4; radius: 2
                    color: index < dlg.stepNo ? Theme.accent : Theme.border
                }
            }
        }

        // ---- intro --------------------------------------------------------
        Title { visible: dlg.step === "intro"; text: qsTr("Battery Pack Pairing") }
        Note { visible: dlg.step === "intro"; text: qsTr("Pair a battery pack to see how full it is.") }
        // ---- steps 1 and 2 ----
        Title { visible: dlg.step === "on"; text: qsTr("Turn on Battery Pack") }
        Note { visible: dlg.step === "on"; text: qsTr("Hold the battery pack's switch for 3 seconds to turn it on.") }
        Title { visible: dlg.step === "enter"; text: qsTr("Enter Pairing Mode") }
        Note { visible: dlg.step === "enter"; text: qsTr("Press the switch three times in a row to start pairing.") }

        // ---- step 3: scan -------------------------------------------------
        ColumnLayout {
            visible: dlg.step === "scan"
            Layout.fillWidth: true
            spacing: 8
            Note {
                visible: dlg.scanError
                color: Theme.danger
                text: dlg.scanFailures >= dlg.maxScanFailures ? qsTr("The search failed. Is your network working?")
                      : qsTr("The search didn't start. Click the button to try again.")
            }
            ActionButton {
                visible: dlg.scanError
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Retry")
                onClicked: dlg.startScan()
            }
            RowLayout {
                visible: !dlg.scanError
                Layout.alignment: Qt.AlignHCenter
                Title { Layout.fillWidth: false; text: qsTr("Searching...") }
                BusyIndicator { implicitWidth: 24; implicitHeight: 24; running: parent.visible }
            }
            Note { visible: !dlg.scanError; text: qsTr("Which battery pack do you want to pair?") }
            Repeater {
                model: dlg.scanError ? [] : dlg.dongles
                delegate: SettingsItem {
                    required property var modelData
                    Layout.fillWidth: true
                    label: modelData.name
                    ActionButton {
                        text: dlg.pairing && dlg.pairingId === modelData.id ? qsTr("Pairing...") : qsTr("Pair")
                        enabled: !dlg.pairing
                        onClicked: {
                            dlg.note = "";
                            dlg.pairing = true;
                            dlg.pairingId = modelData.id;
                            Devices.expansionPair(modelData.id);
                        }
                    }
                }
            }
            Note {
                visible: !dlg.scanError && dlg.timedOut && dlg.dongles.length === 0
                text: qsTr("With the battery pack on, press its switch three times. It's then ready to pair.")
            }
        }

        // ---- step 4 -------------------------------------------------------
        Title { visible: dlg.step === "done" || dlg.step === "checking"; text: qsTr("Pairing Complete") }
        RowLayout {
            visible: dlg.step === "checking"
            Layout.alignment: Qt.AlignHCenter
            BusyIndicator { implicitWidth: 24; implicitHeight: 24; running: parent.visible }
            Note { Layout.fillWidth: false; text: qsTr("Checking battery pack version...") }
        }

        // ---- upgrading ----------------------------------------------------
        ExpansionUpgradeView {
            visible: dlg.step === "upgrade"
            Layout.fillWidth: true
            state0: dlg.upgradeState
            errorOnly: dlg.upgradeError
            active: dlg.step === "upgrade"
            onFinished: dlg.step = "name"
            // Back to the Extended Device page.
            onFailed: dlg.finish()
        }

        // ---- name ---------------------------------------------------------
        ColumnLayout {
            visible: dlg.step === "name"
            Layout.fillWidth: true
            spacing: 6
            Title { text: qsTr("Name Your Battery Pack") }
            AppTextField {
                id: nameField
                Layout.fillWidth: true
                placeholderText: qsTr("What should this battery pack be called?")
                maximumLength: 31
                enabled: !dlg.busy
                onTextEdited: nameErr.text = dlg.nameRule(text)
            }
            Note { id: nameErr; visible: text.length > 0; color: Theme.danger; horizontalAlignment: Text.AlignLeft }
            Note {
                horizontalAlignment: Text.AlignLeft
                text: qsTr("1 to 31 characters: English letters, digits, spaces and [] {} - = + only.")
            }
        }

        Note { visible: dlg.note.length > 0; text: dlg.note; color: Theme.danger }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            ActionButton {
                text: qsTr("Cancel")
                visible: dlg.step === "intro" || dlg.step === "on" || dlg.step === "enter" || dlg.step === "scan"
                enabled: !dlg.pairing
                onClicked: dlg.finish()
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                text: qsTr("Skip")
                visible: dlg.step === "name"
                enabled: !dlg.busy
                onClicked: dlg.finish()
            }
            ActionButton {
                primary: true
                visible: dlg.step === "intro" || dlg.step === "on" || dlg.step === "enter" || dlg.step === "done" || dlg.step === "name"
                enabled: !dlg.busy && (dlg.step !== "name" || (nameField.text.trim().length > 0 && !nameErr.text))
                text: dlg.step === "intro" ? qsTr("Go to Pairing")
                      : dlg.step === "done" ? qsTr("Continue")
                      : dlg.step === "name" ? qsTr("Save") : qsTr("Next")
                onClicked: {
                    if (dlg.step === "intro") dlg.step = "on";
                    else if (dlg.step === "on") dlg.step = "enter";
                    else if (dlg.step === "enter") dlg.step = "scan";
                    else if (dlg.step === "done") { dlg.step = "checking"; checkDelay.restart(); }
                    else if (dlg.step === "name") {
                        var e = dlg.nameRule(nameField.text);
                        nameErr.text = e;
                        if (e || !dlg.paired) return;
                        dlg.busy = true; dlg.note = "";
                        Devices.expansionDevice(dlg.row, "rename",
                                                { deviceId: dlg.paired.id, deviceType: "batteryPack", name: nameField.text });
                    }
                }
            }
        }
    }
}
