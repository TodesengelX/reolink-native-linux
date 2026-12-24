import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Webhook: the device's notifications to third-party platforms (feature
// webhookNotify, cmds 838/839, test 840) and its commands (feature webhook,
// cmds 787/788, trigger 791). suffix "Ch": a camera behind an NVR / hub, read
// on its channel. The add buttons alone while both lists are empty; otherwise
// a Notifications list (platform, On / Off) and a Commands list (icon, name,
// send).
SettingsCard {
    id: wh
    property int row: page.deviceRow
    property string suffix: ""
    property string cameraName: ""
    property var cfgF: null      // the webhook feature value, null when unsupported
    property var notifyF: null   // the webhookNotify feature value
    readonly property bool cmdOn: cfgF !== null && cfgF !== undefined && cfgF.items !== undefined
    readonly property bool notifyOn: notifyF !== null && notifyF !== undefined && notifyF.items !== undefined
    readonly property var commands: cmdOn ? cfgF.items : []
    readonly property var notifications: notifyOn ? notifyF.items : []
    readonly property bool empty: commands.length === 0 && notifications.length === 0
    visible: cmdOn || notifyOn
    title: cameraName.length > 0 ? qsTr("Webhook · %1").arg(cameraName) : qsTr("Webhook")
    description: qsTr("With a Webhook, the device tells other services right away when something happens.")
    collapsible: true
    stateKey: "notifications/webhook" + suffix + (cameraName.length > 0 ? "/" + row : "")
    summary: empty ? qsTr("Not set up")
                   : [notifications.length > 0 ? qsTr("%n notification(s)", "", notifications.length) : "",
                      commands.length > 0 ? qsTr("%n command(s)", "", commands.length) : ""]
                         .filter(function (s) { return s.length > 0; }).join(" · ")

    function platformName(p) {
        return ({ "telegram": qsTr("Telegram"), "discord": qsTr("Discord"), "slack": qsTr("Slack"),
                  "microsoftTeams": qsTr("Microsoft Teams"), "line": qsTr("LINE") })[p] || p;
    }
    // The icon names, kept as they are so other clients show their own icons;
    // labelled here.
    readonly property var iconNames: ["co_opendoor_line", "co_chandelier_line", "co_openwindow_line", "co_curtain_line",
                                      "co_sounds_line", "co_videotape_line", "co_disarmed_line", "co_music_line",
                                      "co_petfeeting_line", "co_setting", "co_hummer_line", "co_scissors_line",
                                      "co_energysaving_line", "co_stars_line"]
    readonly property var iconLabels: [qsTr("Open door"), qsTr("Light"), qsTr("Open window"), qsTr("Curtain"),
                                       qsTr("Sound"), qsTr("Recording"), qsTr("Disarm"), qsTr("Music"),
                                       qsTr("Pet feeder"), qsTr("Settings"), qsTr("Hammer"), qsTr("Scissors"),
                                       qsTr("Energy saving"), qsTr("Stars")]
    function iconLabel(n) {
        var i = iconNames.indexOf(n);
        return i >= 0 ? iconLabels[i] : n;
    }
    readonly property var weekdays: ["sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"]
    readonly property var dayShort: [qsTr("Sun"), qsTr("Mon"), qsTr("Tue"), qsTr("Wed"), qsTr("Thu"), qsTr("Fri"), qsTr("Sat")]
    function pad(n) { return (n < 10 ? "0" : "") + n; }
    function scheduleTime(s) { return pad(s.hour || 0) + ":" + pad(s.min || 0); }
    function scheduleDays(s) {
        var w = s.week || [];
        if (w.length === 7) return qsTr("Every Day");
        return w.map(function (d) { return wh.dayShort[wh.weekdays.indexOf(d)] || d; }).join(", ");
    }
    function commandHint(it) {
        var parts = [iconLabel(it.icon)];
        var sch = it.schedules || [];
        for (var i = 0; i < sch.length; i++)
            if (sch[i].enable === true)
                parts.push(scheduleTime(sch[i]) + " " + scheduleDays(sch[i]));
        return parts.join(" · ");
    }

    property bool sending: false
    function send(it) {
        wh.sending = true;
        Devices.writeFeature(wh.row, "webhookTrigger" + wh.suffix, { "url": it.url });
    }
    Connections {
        target: Devices
        enabled: wh.sending
        function onSettingApplied(row, command, ok, error) {
            if (row !== wh.row || command !== "feature:webhookTrigger" + wh.suffix)
                return;
            wh.sending = false;
            testResult.title = qsTr("Webhook");
            testResult.message = ok ? qsTr("Test succeeded.") : qsTr("Operation failed. Please try again.");
            testResult.detail = "";
            testResult.open();
        }
    }

    // New Notification opens the platform list first.
    function addNotification(platform) {
        notifyDialog.openFor(-1, null, platform);
    }
    function addCommand() {
        if (wh.commands.length >= (wh.cfgF.webhookMaxNum || 0)) {
            limitNote.text = qsTr("Can't add more.");
            return;
        }
        limitNote.text = "";
        commandDialog.openFor(-1);
    }

    // ---- intro (Learn More: the disclaimer) -------------------------------
    Text {
        Layout.fillWidth: true
        Layout.leftMargin: 20
        Layout.rightMargin: 20
        Layout.bottomMargin: 8
        text: qsTr("This is an advanced custom Webhook feature. Once enabled, alerts or commands will be sent directly to your third-party platforms.")
        color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
    }

    // ---- Notifications ----
    SettingsSubHeader { visible: wh.notifyOn && !wh.empty; text: qsTr("Notifications") }
    Repeater {
        model: wh.notifyOn ? wh.notifications : []
        SettingsItem {
            required property var modelData
            required property int index
            label: wh.platformName(modelData.platform)
            tag: modelData.enable === true ? qsTr("On") : qsTr("Off")
            tagStrong: modelData.enable === true
            ActionButton {
                text: qsTr("Edit")
                enabled: page.isAdmin
                onClicked: notifyDialog.openFor(index, modelData, modelData.platform)
            }
        }
    }
    SettingsItem {
        visible: wh.notifyOn
        label: qsTr("New Notification")
        hint: qsTr("Get alerts in Telegram, Discord, Microsoft Teams or LINE.")
        ActionButton {
            id: addNotifyBtn
            text: qsTr("Add")
            enabled: page.isAdmin && wh.notifyOn && (wh.notifyF.platforms || []).length > 0
            onClicked: platformMenu.popup(addNotifyBtn, 0, addNotifyBtn.height)
        }
        ThemedMenu {
            id: platformMenu
            Repeater {
                model: wh.notifyOn ? (wh.notifyF.platforms || []) : []
                ThemedMenuItem {
                    required property var modelData
                    text: wh.platformName(modelData)
                    onTriggered: wh.addNotification(modelData)
                }
            }
        }
    }

    // ---- Commands ----
    SettingsSubHeader { visible: wh.cmdOn && !wh.empty; text: qsTr("Commands") }
    Repeater {
        model: wh.cmdOn ? wh.commands : []
        SettingsItem {
            required property var modelData
            required property int index
            label: modelData.name
            hint: wh.commandHint(modelData)
            RowLayout {
                spacing: 8
                ActionButton {
                    text: qsTr("Send")
                    enabled: !wh.sending && (modelData.url || "").length > 0
                    onClicked: wh.send(modelData)
                }
                ActionButton {
                    text: qsTr("Edit")
                    enabled: page.isAdmin
                    onClicked: commandDialog.openFor(index)
                }
            }
        }
    }
    SettingsItem {
        visible: wh.cmdOn
        label: qsTr("New Command")
        hint: limitNote.text.length > 0 ? limitNote.text
                                        : qsTr("Make other smart devices or services do something.")
        hintIsWarning: limitNote.text.length > 0
        Text { id: limitNote; visible: false }
        ActionButton { text: qsTr("Add"); enabled: page.isAdmin; onClicked: wh.addCommand() }
    }

    WebhookCommandDialog {
        id: commandDialog
        card: wh
    }
    WebhookNotificationDialog {
        id: notifyDialog
        card: wh
    }
}
