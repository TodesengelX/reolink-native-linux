import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The battery doorbell's power switch: one dialog walking through its steps.
// Opening it toward wired power first turns off the electric strike link.
// Switch to Wired Power ->: "Checking power", no power -> Doorbell terminal
// not connected (its Check Power Again only toasts when there is still none),
// dry run refused -> Insufficient Wired Power, else switch -> Successfully
// Switched. Switch to Battery Power (the alkaline warning when the battery is
// dry) ->: 132 -> Battery Not Detected, else Successfully Switched. If the
// re-read ability no longer has the switch, the wired chime guide's type step
// opens. Got It / Done close it (back to the Battery page).
AppDialog {
    id: dlg
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 560) - 80)
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape

    // "toWired" | "toBattery" | "notPowered" | "insufficient" | "noBattery"
    // | "wiredDone" | "batteryDone"
    property string screen: "toWired"
    property bool busy: false
    property bool redetect: false
    property string toastText: ""
    readonly property var bi: page.feat("batteryInfo")
    readonly property var rg: bi !== null && bi.range ? bi.range : ({})
    readonly property var args: ({ "supportDoorLock": rg.supportDoorLock === true })
    // te: the electric strike link goes off on the Battery page (plain
    // spinner) before the Switch to Wired Power screen opens; a failure
    // toasts there and opens nothing.
    property bool preparing: false

    function start(toWired) {
        screen = toWired ? "toWired" : "toBattery";
        toastText = "";
        busy = false;
        if (!toWired) {
            open();
            return;
        }
        if (preparing)
            return;
        preparing = true;
        Devices.batteryPower(page.deviceRow, "prepareWired", args);
    }
    function run(action, again) {
        toastText = "";
        redetect = again === true;
        busy = true;
        Devices.batteryPower(page.deviceRow, action, args);
    }
    function toast(t) { toastText = t; toastTimer.restart(); }

    WiredChimeDialog { id: chimeDialog; row: page.deviceRow }
    Timer { id: toastTimer; interval: 3000; onTriggered: dlg.toastText = "" }
    Connections {
        target: Devices
        function onBatteryPowerDone(row, action, r) {
            if (row !== page.deviceRow)
                return;
            if (action === "prepareWired") {
                if (!dlg.preparing)
                    return;
                dlg.preparing = false;
                if (r.error === true)
                    page.toastRequested(qsTr("Operation failed. Please try again."));
                else
                    dlg.open();
                return;
            }
            if (!dlg.visible)
                return;
            dlg.busy = false;
            // A /: the store's battery info is read again on every outcome,
            // so the Battery page shows it after Got It.
            if (action === "toWired" || r.state === "switched")
                Devices.fetchFeature(page.deviceRow, "batteryInfo");
            if (r.error === true) {
                dlg.toast(qsTr("Operation failed. Please try again."));
                return;
            }
            if (r.state === "switched") {
                dlg.screen = action === "toWired" ? "wiredDone" : "batteryDone";
            } else if (r.state === "typeChoose") {
                dlg.close();
                chimeDialog.openFor("setup");
            } else if (r.state === "notPowered" && dlg.redetect) {
                dlg.toast(qsTr("No power source was found. Try once more."));
            } else if (r.state) {
                dlg.screen = r.state;
            }
        }
    }

    readonly property bool warnIcon: screen === "notPowered" || screen === "insufficient" || screen === "noBattery"
    readonly property bool doneIcon: screen === "wiredDone" || screen === "batteryDone"
    readonly property string kit: qsTr("Jumper Cable")
    readonly property string powerKit: qsTr("Power Kit")
    readonly property string screenTitle: {
        switch (screen) {
        case "toWired": return qsTr("Switch to Wired Power");
        case "toBattery": return qsTr("Switch to Battery Power");
        case "notPowered": return qsTr("Doorbell terminal not connected to power");
        case "insufficient": return qsTr("Insufficient Wired Power");
        case "noBattery": return qsTr("Battery Not Detected");
        case "wiredDone": return qsTr("Successfully Switched to Wired Power");
        case "batteryDone": return qsTr("Successfully Switched to Battery Power");
        }
        return "";
    }
    readonly property var steps: {
        switch (screen) {
        case "toWired": return [qsTr("The doorbell will then run on the wires. Make sure they supply enough power."),
                                qsTr("With wired power, the doorbell can record around the clock and keep the moments before an event.")];
        case "toBattery": return [qsTr("The doorbell will then run on its battery."),
                                  qsTr("It will then no longer record around the clock or keep the moments before an event."),
                                  qsTr("RTSP and ONVIF don't work on battery and will be off.")];
        case "notPowered": return [qsTr("Can't change to wired power. Your chime's transformer must supply 16 to 24V."),
                                   qsTr("Check that the wires from the chime are tight on the back of the doorbell.")];
        }
        return [];
    }
    readonly property string description: {
        switch (screen) {
        case "insufficient": return qsTr("Can't change to wired power. Your chime's transformer must supply 16 to 24V.");
        case "noBattery": return qsTr("Can't change to battery. Are the batteries in, and are they charged?");
        case "wiredDone": return qsTr("It can now record around the clock, including the moments before an event.");
        case "batteryDone": return qsTr("If your wired chime has a %1 on it, take it off to make the chime ring again. How to do that: [%2].")
                                .arg(kit).arg(qsTr("Settings") + "-" + qsTr("Chime") + "-" + qsTr("Existing Wired Chime"));
        }
        return "";
    }
    // The warning card: [title, text] or [].
    readonly property var warning: {
        switch (screen) {
        case "toWired": return [qsTr("First Connect the %1 or %2").arg(kit).arg(powerKit),
                                qsTr("Put in the jumper cable or the power kit before you change to wired power. Without one, the doorbell can be damaged. Read the guide below first.")];
        case "wiredDone": return [qsTr("Ensure the %1 or %2 Is Connected").arg(kit).arg(powerKit),
                                  qsTr("Without these parts, wired power can damage the doorbell. Read the guide below first.")];
        case "toBattery":
            if (bi !== null && bi.batteryType === "dry")
                return [qsTr("Alkaline Batteries Cannot Be Recharged"),
                        qsTr("Alkaline batteries don't charge, even with the wires connected. Once you run on battery, keep an eye on them and replace them when they're low.")];
        }
        return [];
    }

    contentItem: ColumnLayout {
        spacing: 12
        RowLayout {
            spacing: 8
            Layout.fillWidth: true
            Text {
                visible: dlg.warnIcon || dlg.doneIcon
                text: dlg.doneIcon ? "✔" : "⚠"
                color: dlg.doneIcon ? Theme.online : Theme.scopeNvr
                font.pixelSize: 18
            }
            Text {
                Layout.fillWidth: true
                text: dlg.screenTitle
                color: Theme.text; font.pixelSize: 15; font.bold: true
                wrapMode: Text.WordWrap
            }
        }
        Repeater {
            model: dlg.steps
            delegate: Text {
                required property int index
                required property string modelData
                Layout.fillWidth: true
                text: (dlg.steps.length > 1 ? (index + 1) + ". " : "") + modelData
                color: Theme.text; font.pixelSize: 13
                wrapMode: Text.WordWrap
            }
        }
        Text {
            visible: dlg.description !== ""
            Layout.fillWidth: true
            text: dlg.description
            color: Theme.text; font.pixelSize: 13
            wrapMode: Text.WordWrap
        }
        Rectangle {
            visible: dlg.warning.length === 2
            Layout.fillWidth: true
            implicitHeight: warnCol.implicitHeight + 20
            radius: Theme.radius
            color: Qt.rgba(Theme.scopeNvr.r, Theme.scopeNvr.g, Theme.scopeNvr.b, 0.12)
            ColumnLayout {
                id: warnCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 4
                Text {
                    Layout.fillWidth: true
                    text: dlg.warning.length === 2 ? dlg.warning[0] : ""
                    color: Theme.scopeNvr; font.pixelSize: 13; font.bold: true
                    wrapMode: Text.WordWrap
                }
                Text {
                    Layout.fillWidth: true
                    text: dlg.warning.length === 2 ? dlg.warning[1] : ""
                    color: Theme.text; font.pixelSize: 12
                    wrapMode: Text.WordWrap
                }
            }
        }
        RowLayout {
            visible: dlg.busy
            spacing: 8
            BusyIndicator { running: dlg.busy; implicitWidth: 24; implicitHeight: 24 }
            Text {
                text: dlg.screen === "toWired" || dlg.screen === "notPowered" || dlg.screen === "insufficient"
                      ? qsTr("Checking power") : qsTr("Loading…")
                color: Theme.textMuted; font.pixelSize: 12
            }
        }
        Text {
            visible: dlg.toastText !== ""
            Layout.fillWidth: true
            text: dlg.toastText
            color: Theme.danger; font.pixelSize: 12
            wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            spacing: 8
            Item { Layout.fillWidth: true }
            ActionButton {
                visible: dlg.screen === "toWired" || dlg.screen === "toBattery"
                text: qsTr("Cancel")
                enabled: !dlg.busy
                onClicked: dlg.close()
            }
            ActionButton {
                visible: dlg.warnIcon
                text: qsTr("Check Power Again")
                enabled: !dlg.busy
                onClicked: dlg.screen === "noBattery" ? dlg.run("toBattery") : dlg.run("toWired", dlg.screen === "notPowered")
            }
            ActionButton {
                primary: true
                enabled: !dlg.busy
                text: dlg.screen === "toWired" || dlg.screen === "toBattery" ? qsTr("Switch")
                      : dlg.doneIcon ? qsTr("Done") : qsTr("Got It")
                onClicked: {
                    if (dlg.screen === "toWired")
                        dlg.run("toWired");
                    else if (dlg.screen === "toBattery")
                        dlg.run("toBattery");
                    else
                        dlg.close();
                }
            }
        }
    }
}
