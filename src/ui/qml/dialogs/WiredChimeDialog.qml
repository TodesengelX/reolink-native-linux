import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The doorbell's existing wired chime.
// "type" = Advanced > Chime Type: the current type from
// getMachineDingDongState, a radio (None, Mechanical Chime, Digital Chime 1 /
// 2); a new one is setMachineDingDongState {type, open: type != none}.
// - "setup" = Connect Your Existing Chime, the guide's device steps: checking
//   (getMachineDingDongState -> checkResultType), chime type, ring or power
//   only (Ring sets machine, or the digital wave the check found, positive
//   when none; Power Only sets none and finishes), then verify (a second
//   "Still No Sound" after one switch ends on "Unable to connect"). Not here:
//   the guide's model-specific install pages and pictures (device profile
//   from Reolink's cloud), and a battery doorbell's power-supply switch (the
//   battery port).
AppDialog {
    id: dlg
    closePolicy: Popup.NoAutoClose
    keyCloses: !busy
    width: 520

    property int row: -1
    property string mode: "type"
    property string step: "check"   // check | type | ring | verify | reverify | done | failed
    property var ctrl: null         // the getMachineDingDongState value
    property string current: "none"
    property string kind: "mechanical" // the guide's chime type choice
    property bool ring: true
    property string lastSet: "machine"
    property bool switched: false     // the reverify page's one switch
    property bool busy: false
    property string note: ""
    property bool noteError: false
    readonly property var types: ["none", "machine", "negativeWave", "positiveWave"]
    readonly property var typeLabels: [qsTr("None"), qsTr("Mechanical Chime"), qsTr("Digital Chime 1"), qsTr("Digital Chime 2")]
    readonly property var channels: ["machine", "negativeWave", "positiveWave"]

    function openFor(m) {
        mode = m; ctrl = null; note = ""; busy = true; switched = false;
        step = "check";
        Devices.chime(row, "ctrl", { ctrl: "getMachineDingDongState" });
        open();
    }
    function setType(t, open_) {
        busy = true; note = "";
        Devices.chime(row, "ctrl", { ctrl: "setMachineDingDongState", type: t, open: open_ });
    }
    function nextChannel(t) {
        var i = channels.indexOf(t);
        return channels[(i + 1) % channels.length];
    }
    property string pending: "" // what the set was for

    Connections {
        target: Devices
        enabled: dlg.visible
        function onChimeDone(r, action, res) {
            if (r !== dlg.row || action !== "ctrl") return;
            dlg.busy = false;
            if (res.ctrl === "getMachineDingDongState") {
                if (!res.ok) { dlg.note = qsTr("Operation failed. Please try again."); dlg.noteError = true; return; }
                dlg.ctrl = res.value;
                dlg.current = res.value.type || "none";
                if (dlg.mode === "setup") {
                    var c = res.value.checkResultType;
                    dlg.kind = c === "negativeWave" || c === "positiveWave" ? "digital" : "mechanical";
                    dlg.note = qsTr("Checked."); dlg.noteError = false;
                    dlg.step = "type";
                }
                return;
            }
            if (!res.ok) { dlg.note = qsTr("Operation failed. Please try again."); dlg.noteError = true; return; }
            if (dlg.mode === "type") {
                dlg.current = dlg.pending;
                dlg.close();
                return;
            }
            if (dlg.pending === "none") { dlg.step = "done"; return; }
            if (dlg.step === "ring") { dlg.lastSet = dlg.pending; dlg.step = "verify"; }
            else if (dlg.step === "verify") { dlg.lastSet = dlg.pending; dlg.step = "reverify"; }
            else if (dlg.step === "reverify") {
                dlg.lastSet = dlg.pending; dlg.switched = true;
                dlg.note = qsTr("Switch Successful"); dlg.noteError = false;
            }
        }
    }

    title: mode === "type" ? qsTr("Chime Type") : qsTr("Connect Your Existing Chime")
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
    component Choice: RadioButton {
        property string sub: ""
        Layout.fillWidth: true
        contentItem: ColumnLayout {
            spacing: 0
            Text { leftPadding: 32; text: parent.parent.text; color: Theme.text; font.pixelSize: 13 }
            Text {
                visible: text.length > 0
                Layout.fillWidth: true; leftPadding: 32; wrapMode: Text.WordWrap
                text: parent.parent.sub; color: Theme.textMuted; font.pixelSize: 11
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: 8

        RowLayout {
            visible: dlg.step === "check" && dlg.busy
            Layout.alignment: Qt.AlignHCenter
            BusyIndicator { implicitWidth: 24; implicitHeight: 24; running: parent.visible }
            Note { Layout.fillWidth: false; text: dlg.mode === "setup" ? qsTr("Checking your doorbell system...") : qsTr("Loading…") }
        }

        // ---- Chime Type ---------------------------------------------------
        ColumnLayout {
            visible: dlg.mode === "type" && dlg.ctrl !== null
            Layout.fillWidth: true
            spacing: 2
            Repeater {
                model: dlg.types.length
                delegate: AppRadio {
                    required property int index
                    text: dlg.typeLabels[index]
                    checked: dlg.current === dlg.types[index]
                    enabled: !dlg.busy && page.isAdmin
                    onClicked: {
                        if (dlg.types[index] === dlg.current) return;
                        dlg.pending = dlg.types[index];
                        dlg.setType(dlg.types[index], dlg.types[index] !== "none");
                    }
                }
            }
            Note {
                horizontalAlignment: Text.AlignLeft
                text: qsTr("A mechanical chime goes ding-dong, a digital one plays a tune. If yours stays silent on \"Digital Chime 1\", use \"Digital Chime 2\".")
            }
        }

        // ---- guide ----
        ColumnLayout {
            visible: dlg.mode === "setup" && dlg.step === "type"
            Layout.fillWidth: true
            Choice { text: qsTr("Mechanical Chime"); sub: qsTr("Goes \"ding-dong\", made by a real striker")
                     checked: dlg.kind === "mechanical"; onClicked: dlg.kind = "mechanical" }
            Choice { text: qsTr("Digital Chime"); sub: qsTr("A tune instead of a bell")
                     checked: dlg.kind === "digital"; onClicked: dlg.kind = "digital" }
        }
        ColumnLayout {
            visible: dlg.mode === "setup" && dlg.step === "ring"
            Layout.fillWidth: true
            Title { text: qsTr("Should the chime ring for the doorbell?") }
            Choice { text: qsTr("Ring"); sub: qsTr("The chime rings for the doorbell and also passes power to it.")
                     checked: dlg.ring; onClicked: dlg.ring = true }
            Choice { text: qsTr("Power Only"); sub: qsTr("The chime stays silent and only passes power to the doorbell.")
                     checked: !dlg.ring; onClicked: dlg.ring = false }
        }
        Title {
            visible: dlg.mode === "setup" && (dlg.step === "verify" || dlg.step === "reverify")
            text: dlg.step === "verify" ? qsTr("Press the doorbell. Did the chime ring as it should?")
                                        : qsTr("Press the doorbell once more. Did the chime ring as it should?")
        }
        Title { visible: dlg.step === "done"; text: qsTr("Chime set up.") }
        Title { visible: dlg.step === "failed"; text: qsTr("Unable to connect to your chime") }
        Note {
            visible: dlg.step === "failed"
            text: qsTr("The %1 Chime needs no wiring. Plug it into any socket and hear the doorbell there.").arg("Reolink")
        }

        Note { visible: dlg.note.length > 0; text: dlg.note; color: dlg.noteError ? Theme.danger : Theme.textMuted }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            ActionButton {
                text: dlg.step === "done" || dlg.step === "failed" ? qsTr("Finish") : qsTr("Close")
                enabled: !dlg.busy
                onClicked: dlg.close()
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                visible: dlg.mode === "setup" && (dlg.step === "verify" || dlg.step === "reverify")
                enabled: !dlg.busy
                text: dlg.step === "verify" ? qsTr("No Sound") : qsTr("Still No Sound")
                onClicked: {
                    if (dlg.step === "reverify" && dlg.switched) { dlg.note = ""; dlg.step = "failed"; return; }
                    dlg.pending = dlg.nextChannel(dlg.lastSet);
                    dlg.setType(dlg.pending, true);
                }
            }
            ActionButton {
                primary: true
                visible: dlg.mode === "setup" && (dlg.step === "type" || dlg.step === "ring"
                                                  || dlg.step === "verify" || dlg.step === "reverify")
                enabled: !dlg.busy && page.isAdmin
                text: dlg.step === "verify" || dlg.step === "reverify" ? qsTr("Ring") : qsTr("Next")
                onClicked: {
                    dlg.note = "";
                    if (dlg.step === "type") { dlg.ring = true; dlg.step = "ring"; }
                    else if (dlg.step === "ring") {
                        var c = dlg.ctrl ? dlg.ctrl.checkResultType : "unknow";
                        dlg.pending = !dlg.ring ? "none" : dlg.kind === "mechanical" ? "machine"
                                      : c === "negativeWave" ? "negativeWave" : "positiveWave";
                        dlg.setType(dlg.pending, dlg.ring);
                    } else dlg.step = "done";
                }
            }
        }
    }
}
