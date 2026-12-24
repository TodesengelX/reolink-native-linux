import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Privacy Mode (when the channel's sleepMode.ver > 0 = the privacyMode
// feature's gate, <remoteAbility> bit 0). The switch asks first ("Enable
// Privacy Mode?" / "Turn Off Privacy Mode?"), then writes the sleep state
// (cmd 575 operate 2) and toasts "Privacy Mode set successfully." / "Failed
// to set Privacy Mode". Point Settings (when range.supportSleepModePosition,
// <remoteAbility> bit 1): "Configured" or "At current position", opening the
// point page.
SettingsCard {
    id: card
    readonly property var pm: page.feat("privacyMode")
    property bool writing: false
    property bool writingOn: false
    visible: card.pm !== null && page.isAdmin
    title: qsTr("Privacy Mode")
    collapsible: true
    stateKey: "display/privacyMode"
    summary: card.pm === null ? "" : card.pm.state ? qsTr("On") : qsTr("Off")
    description: qsTr("While it's on, part of the camera is switched off.")

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:privacyMode" || !card.writing)
                return;
            card.writing = false;
            // Turning on. Turning off happens on the privacy-mode settings.
            if (card.writingOn)
                page.toastRequested(ok ? qsTr("Privacy Mode set successfully.") : qsTr("Failed to set Privacy Mode"));
            else
                page.toastRequested(ok ? qsTr("Privacy Mode disabled.") : qsTr("Operation failed. Please try again."));
        }
    }

    SwitchRow {
        label: qsTr("Privacy Mode")
        checked: card.pm !== null && card.pm.state === true
        enabledCtl: !card.writing
        onCommit: (v) => {
            ask.payload = v;
            ask.title = v ? qsTr("Enable Privacy Mode?") : qsTr("Turn Off Privacy Mode?");
            ask.message = v ? qsTr("The camera stops watching, alerting and recording, and there's no live picture. Old recordings and device details stay available, and the doorbell still tells you when it rings.")
                            : qsTr("The camera watches, alerts and records again, and the live picture is back.");
            ask.open();
        }
    }
    ActionRow {
        visible: card.pm !== null && card.pm.state !== true && card.pm.range !== undefined
                 && card.pm.range.supportSleepModePosition === true
        label: qsTr("Point Settings")
        hint: (card.pm !== null && card.pm.mode ? qsTr("Configured") : qsTr("At current position"))
              + " — " + qsTr("In Privacy Mode, the camera turns to this point.")
        button: qsTr("Open")
        onClicked: pointDialog.openFor(page.deviceRow, card.pm)
    }

    ConfirmDialog {
        id: ask
        confirmLabel: qsTr("Confirm")
        calm: true
        onConfirmed: (payload) => {
            card.writing = true;
            card.writingOn = payload === true;
            Devices.writeFeature(page.deviceRow, "privacyMode", { "state": payload === true });
        }
    }
    PrivacyPointDialog { id: pointDialog }
}
