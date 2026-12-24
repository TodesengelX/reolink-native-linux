import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A webhook notification (actions): platform with its switch and Change, the
// platform's fields (LINE / Telegram / Slack: bot token and chat id; LINE
// calls them Channel Access Token and User ID; Discord / Microsoft Teams: a
// webhook URL), Notification Attachment (a choice when the range lists more
// than one), detection types and, on an NVR / hub, the trigger devices. Test
// sends {platform, botToken, chatId, webhookUrl} (trimmed); Save writes the
// whole list. Blank required fields show "Can't be blank". On, picture when
// listed else gif, Person / Vehicle / Animal where supported, every connected
// channel.
AppDialog {
    id: dialog
    defaultButton: defaultBtn
    form: true
    width: 540
    height: Math.min(implicitHeight, (Overlay.overlay ? Overlay.overlay.height : 800) - 60)

    property var card: null
    property int index: -1
    property string platform: ""
    property bool enable: true
    property string botToken: ""
    property string chatId: ""
    property string webhookUrl: ""
    property string content: ""
    property var alarmType: []      // display types (crossline, not crossline0)
    property var channels: []       // selected channel numbers
    property var errors: ({})
    property bool busy: false
    property string busyWhat: ""    // "save" | "test"
    property string failure: ""

    readonly property var nf: card ? card.notifyF : null
    readonly property var rng: nf && nf.range ? nf.range : ({})
    readonly property bool ipc: rng.ipc !== false
    readonly property var chatBot: ["line", "telegram", "slack"]
    readonly property var urlPlatforms: ["discord", "microsoftTeams"]
    readonly property var smartPrefixes: ["crossline", "intrusion", "loitering", "legacy", "loss"]
    readonly property var order: ["BTC", "CTB", "pir", "visitor", "md", "people", "person", "vehicle", "nonMotorVehicle",
                                  "dogCat", "animal", "package", "cry", "sound", "lmsg", "unlock", "face", "crossline",
                                  "intrusion", "loitering", "legacy", "loss", "tamper", "other", "movementDetect"]
    readonly property var labelOf: ({
        "md": qsTr("Motion"), "people": qsTr("Person"), "vehicle": qsTr("Vehicle"), "dogCat": qsTr("Animal"),
        "package": qsTr("Package"), "other": qsTr("Others"), "visitor": qsTr("Ring"),
        "crossline": qsTr("Line Crossing Alert"), "intrusion": qsTr("Zone Intrusion Alert"),
        "loitering": qsTr("Zone Loitering Alert"), "legacy": qsTr("Forgotten Object"),
        "loss": qsTr("Object Removal"), "cry": qsTr("Crying Sound"), "lmsg": qsTr("Visitor Message") })

    // collapse / expand: Smart AI types by their display prefix.
    function collapse(types) {
        var out = [];
        for (var i = 0; i < types.length; i++) {
            var t = types[i];
            for (var p = 0; p < smartPrefixes.length; p++)
                if (/^[a-z]+[0-2]$/.test(t) && t.slice(0, -1) === smartPrefixes[p]) t = smartPrefixes[p];
            if (out.indexOf(t) < 0) out.push(t);
        }
        return out.sort(function (a, b) { return dialog.order.indexOf(a) - dialog.order.indexOf(b); });
    }
    function expand(types) {
        var out = [];
        var c = collapse(types);
        for (var i = 0; i < c.length; i++) {
            if (smartPrefixes.indexOf(c[i]) >= 0) out.push(c[i] + "0", c[i] + "1", c[i] + "2");
            else out.push(c[i]);
        }
        return out;
    }

    // The host's cameras: {channel, name, online, uid}.
    readonly property var hostChannels: {
        if (!card || ipc) return [];
        var rows = Devices.rowsOfHost(page.camera.hostId), out = [];
        for (var i = 0; i < rows.length; i++) {
            var c = Devices.cameraInfo(rows[i]);
            out.push({ channel: c.channel, name: c.name, online: c.online === true, uid: c.uid || "" });
        }
        return out;
    }
    function channelTypes(ch) {
        var by = rng.byChannel || ({});
        return by[String(ch)] || [];
    }
    // An IPC's own list, else the union over the read channels; Connected.
    readonly property var typeRange: {
        if (ipc) return collapse(rng.alarmTypes || []);
        var u = [];
        for (var i = 0; i < hostChannels.length; i++)
            if (hostChannels[i].online)
                u = u.concat(channelTypes(hostChannels[i].channel));
        return collapse(u);
    }
    // cameras grouped by uid (a multi-lens camera is one row). A channel
    // without a uid here is its own row.
    readonly property var channelGroups: {
        var groups = [], byKey = ({});
        for (var i = 0; i < hostChannels.length; i++) {
            var c = hostChannels[i];
            var key = c.uid.length > 0 ? c.uid : "ch" + c.channel;
            if (byKey[key] === undefined) {
                byKey[key] = groups.length;
                groups.push({ name: c.name, channels: [], online: false });
            }
            var g = groups[byKey[key]];
            g.channels.push(c.channel);
            g.online = g.online || c.online;
        }
        return groups;
    }
    function unsupportedFor(group) {
        var miss = [];
        for (var i = 0; i < group.channels.length; i++) {
            var has = collapse(channelTypes(group.channels[i]));
            for (var k = 0; k < alarmType.length; k++) {
                var t = alarmType[k];
                if (t !== "md" && t !== "other" && has.indexOf(t) < 0 && miss.indexOf(t) < 0) miss.push(t);
            }
        }
        return miss.map(function (t) { return dialog.labelOf[t] || t; });
    }

    function openFor(i, entry, platform) {
        dialog.index = i;
        dialog.errors = ({});
        dialog.failure = "";
        dialog.busy = false;
        var contents = (nf && nf.contents) || [];
        if (entry) {
            dialog.platform = entry.platform;
            dialog.enable = entry.enable === true;
            dialog.botToken = entry.botToken || "";
            dialog.chatId = entry.chatId || "";
            dialog.webhookUrl = entry.webhookUrl || "";
            dialog.content = entry.notificationContent || "";
            dialog.alarmType = collapse(entry.alarmType || []).filter(function (t) { return dialog.typeRange.indexOf(t) >= 0; });
            var known = hostChannels.map(function (c) { return c.channel; });
            dialog.channels = (entry.channelBits || []).filter(function (c) { return known.indexOf(c) >= 0; });
        } else {
            dialog.platform = platform;
            dialog.enable = true;
            dialog.botToken = ""; dialog.chatId = ""; dialog.webhookUrl = "";
            dialog.content = contents.indexOf("picture") >= 0 ? "picture" : "gif";
            dialog.alarmType = ["people", "vehicle", "dogCat"].filter(function (t) { return dialog.typeRange.indexOf(t) >= 0; });
            dialog.channels = hostChannels.filter(function (c) { return c.online; }).map(function (c) { return c.channel; });
        }
        tokenField.text = dialog.botToken;
        chatField.text = dialog.chatId;
        urlField.text = dialog.webhookUrl;
        open();
    }
    // A new platform clears the platform's fields.
    function changePlatform(p) {
        if (p !== dialog.platform) {
            dialog.botToken = ""; dialog.chatId = ""; dialog.webhookUrl = "";
            tokenField.text = ""; chatField.text = ""; urlField.text = "";
        }
        dialog.platform = p;
        dialog.errors = ({});
    }
    function validate() {
        var e = {}, blank = qsTr("Can't be blank");
        if (chatBot.indexOf(platform) >= 0) {
            if (botToken.trim().length === 0) e.botToken = blank;
            if (chatId.trim().length === 0) e.chatId = blank;
        } else if (urlPlatforms.indexOf(platform) >= 0) {
            if (webhookUrl.trim().length === 0) e.webhookUrl = blank;
        }
        dialog.errors = e;
        return Object.keys(e).length === 0;
    }
    function normalizedUrl(u) { return u.trim().replace(/\r?\n|\r/g, ""); }
    function fields() {
        var bot = chatBot.indexOf(platform) >= 0, url = urlPlatforms.indexOf(platform) >= 0;
        return { platform: platform,
                 botToken: bot ? botToken.trim() : "", chatId: bot ? chatId.trim() : "",
                 webhookUrl: url ? normalizedUrl(webhookUrl) : "" };
    }
    function test() {
        if (!validate()) return;
        dialog.busy = true; dialog.busyWhat = "test"; dialog.failure = "";
        Devices.writeFeature(card.row, "webhookTest" + card.suffix, fields());
    }
    function writeList(list) {
        dialog.busy = true; dialog.busyWhat = "save"; dialog.failure = "";
        Devices.writeFeature(card.row, "webhookNotify" + card.suffix, { "items": list });
    }
    function save() {
        if (!validate()) return;
        var f = fields();
        var entry = { platform: f.platform, enable: dialog.enable, botToken: f.botToken, chatId: f.chatId,
                      webhookUrl: f.webhookUrl, notificationContent: dialog.content,
                      alarmType: expand(dialog.alarmType), channelBits: ipc ? [] : dialog.channels };
        var list = card.notifications.slice();
        if (dialog.index >= 0) list[dialog.index] = entry; else list.push(entry);
        writeList(list);
    }
    function remove() {
        var list = card.notifications.slice();
        list.splice(dialog.index, 1);
        writeList(list);
    }

    title: index >= 0 ? qsTr("Edit Notification") : qsTr("New Notification")

    component Field: AppTextField {
        Layout.fillWidth: true
        placeholderText: qsTr("Type here")
        enabled: !dialog.busy
    }
    component GroupTitle: Text {
        Layout.fillWidth: true
        Layout.topMargin: 6
        color: Theme.textMuted; font.pixelSize: 12; font.weight: Font.DemiBold
    }
    component ErrorText: Text {
        Layout.fillWidth: true
        visible: text.length > 0
        color: Theme.danger; font.pixelSize: 11; wrapMode: Text.WordWrap
    }

    contentItem: ScrollView {
        id: scroll
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            width: scroll.availableWidth
            spacing: 6

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Text {
                    Layout.fillWidth: true
                    text: dialog.card ? dialog.card.platformName(dialog.platform) : ""
                    color: Theme.text; font.pixelSize: 14; font.weight: Font.DemiBold
                }
                ToggleSwitch {
                    checked: dialog.enable
                    enabled: !dialog.busy
                    onToggled: (on) => dialog.enable = on
                }
                ActionButton {
                    id: changeBtn
                    text: qsTr("Change")
                    enabled: !dialog.busy
                    onClicked: changeMenu.popup(changeBtn, 0, changeBtn.height)
                }
                ThemedMenu {
                    id: changeMenu
                    Repeater {
                        model: dialog.nf ? (dialog.nf.platforms || []) : []
                        ThemedMenuItem {
                            required property var modelData
                            text: dialog.card.platformName(modelData)
                            onTriggered: dialog.changePlatform(modelData)
                        }
                    }
                }
            }

            GroupTitle {
                visible: dialog.chatBot.indexOf(dialog.platform) >= 0
                text: dialog.platform === "line" ? qsTr("Channel Access Token")
                    : qsTr("%1 Bot Token").arg(dialog.card ? dialog.card.platformName(dialog.platform) : "")
            }
            Field {
                id: tokenField
                visible: dialog.chatBot.indexOf(dialog.platform) >= 0
                maximumLength: 127
                onTextEdited: { dialog.botToken = text; dialog.errors = Object.assign({}, dialog.errors, { botToken: "" }); }
            }
            ErrorText { visible: tokenField.visible && text.length > 0; text: dialog.errors.botToken || "" }
            GroupTitle {
                visible: dialog.chatBot.indexOf(dialog.platform) >= 0
                text: dialog.platform === "line" ? qsTr("User ID") : qsTr("Chat ID")
            }
            Field {
                id: chatField
                visible: dialog.chatBot.indexOf(dialog.platform) >= 0
                maximumLength: 127
                onTextEdited: { dialog.chatId = text; dialog.errors = Object.assign({}, dialog.errors, { chatId: "" }); }
            }
            ErrorText { visible: chatField.visible && text.length > 0; text: dialog.errors.chatId || "" }
            GroupTitle { visible: dialog.urlPlatforms.indexOf(dialog.platform) >= 0; text: qsTr("Webhook URL") }
            Field {
                id: urlField
                visible: dialog.urlPlatforms.indexOf(dialog.platform) >= 0
                maximumLength: 1023
                onTextEdited: { dialog.webhookUrl = text; dialog.errors = Object.assign({}, dialog.errors, { webhookUrl: "" }); }
            }
            ErrorText { visible: urlField.visible && text.length > 0; text: dialog.errors.webhookUrl || "" }

            // Notification Attachment: a choice only when more than one.
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 6
                readonly property var contents: dialog.nf ? (dialog.nf.contents || []) : []
                Text { Layout.fillWidth: true; text: qsTr("Notification Attachment"); color: Theme.text; font.pixelSize: 13 }
                Text {
                    visible: parent.contents.length <= 1
                    text: dialog.content === "gif" ? qsTr("GIF") : qsTr("Picture")
                    color: Theme.textMuted; font.pixelSize: 13
                }
                AppComboBox {
                    visible: parent.contents.length > 1
                    enabled: !dialog.busy
                    model: parent.contents.map(function (c) { return { value: c, text: c === "gif" ? qsTr("GIF") : c === "picture" ? qsTr("Picture") : c }; })
                    textRole: "text"
                    valueRole: "value"
                    currentIndex: parent.contents.indexOf(dialog.content)
                    onActivated: (i) => dialog.content = model[i].value
                }
            }

            // Detection types: at least one.
            GroupTitle { visible: dialog.typeRange.length > 0; text: qsTr("Detection Types") }
            Flow {
                Layout.fillWidth: true
                visible: dialog.typeRange.length > 0
                spacing: 6
                Repeater {
                    model: dialog.typeRange
                    Row {
                        id: typeItem
                        required property var modelData
                        spacing: 2
                        AppCheckBox {
                            id: typeBox
                            enabled: !dialog.busy
                            checked: dialog.alarmType.indexOf(typeItem.modelData) >= 0
                            onClicked: {
                                var a = dialog.alarmType.slice(), at = a.indexOf(typeItem.modelData);
                                if (at >= 0) {
                                    if (a.length === 1) { checked = true; typeNote.text = qsTr("Select at least one type."); return; }
                                    a.splice(at, 1);
                                } else {
                                    a.push(typeItem.modelData);
                                }
                                typeNote.text = "";
                                dialog.alarmType = dialog.collapse(a);
                            }
                        }
                        Text {
                            anchors.verticalCenter: typeBox.verticalCenter
                            rightPadding: 10
                            text: dialog.labelOf[typeItem.modelData] || typeItem.modelData
                            color: Theme.text; font.pixelSize: 12
                        }
                    }
                }
            }
            ErrorText { id: typeNote }

            // Trigger devices, NVR / hub only: at least one.
            GroupTitle { visible: !dialog.ipc && dialog.channelGroups.length > 0; text: qsTr("Trigger Device") }
            Repeater {
                model: dialog.ipc ? [] : dialog.channelGroups
                ColumnLayout {
                    id: grp
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 0
                    readonly property bool on: modelData.channels.some(function (c) { return dialog.channels.indexOf(c) >= 0; })
                    readonly property var missing: dialog.unsupportedFor(modelData)
                    RowLayout {
                        spacing: 2
                        AppCheckBox {
                            enabled: !dialog.busy && grp.modelData.online
                            checked: grp.on
                            onClicked: {
                                var sel = dialog.channels.filter(function (c) { return grp.modelData.channels.indexOf(c) < 0; });
                                if (!grp.on) sel = sel.concat(grp.modelData.channels);
                                if (sel.length === 0) { checked = true; devNote.text = qsTr("Select at least one type."); return; }
                                devNote.text = "";
                                dialog.channels = sel;
                            }
                        }
                        Text { text: grp.modelData.name; color: Theme.text; font.pixelSize: 12 }
                        Text {
                            visible: !grp.modelData.online
                            text: qsTr("Device in Abnormal Status")
                            color: Theme.danger; font.pixelSize: 11
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.leftMargin: 32
                        visible: grp.modelData.online && grp.missing.length > 0
                        text: qsTr("This device can't detect \"%1\", so you won't get alerts for it.")
                              .arg(grp.missing.join(", "))
                        color: "#e0a030"; font.pixelSize: 11; wrapMode: Text.WordWrap
                    }
                }
            }
            ErrorText { id: devNote }
            ErrorText { text: dialog.failure }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 8
                ActionButton {
                    visible: dialog.index >= 0
                    text: qsTr("Delete")
                    enabled: !dialog.busy
                    onClicked: deleteConfirm.open()
                }
                ActionButton { text: qsTr("Test"); enabled: !dialog.busy; onClicked: dialog.test() }
                Item { Layout.fillWidth: true }
                BusyIndicator { visible: dialog.busy; running: visible; implicitWidth: 24; implicitHeight: 24 }
                ActionButton { text: qsTr("Cancel"); enabled: !dialog.busy; onClicked: dialog.close() }
                ActionButton { id: defaultBtn; text: qsTr("Save"); enabled: !dialog.busy; primary: true; onClicked: dialog.save() }
            }
        }
    }

    ConfirmDialog {
        id: deleteConfirm
        message: qsTr("Delete this Webhook notification?")
        confirmLabel: qsTr("Delete")
        onConfirmed: dialog.remove()
    }

    Connections {
        target: Devices
        enabled: dialog.busy
        function onSettingApplied(row, command, ok, error) {
            if (!dialog.card || row !== dialog.card.row)
                return;
            var what = dialog.busyWhat === "test" ? "webhookTest" : "webhookNotify";
            if (command !== "feature:" + what + dialog.card.suffix)
                return;
            dialog.busy = false;
            if (dialog.busyWhat === "test") {
                testResult.title = qsTr("Webhook");
                testResult.message = ok ? qsTr("Test sent. See if it arrived at the other service.")
                                        : qsTr("Operation failed. Please try again.");
                testResult.detail = "";
                testResult.open();
                return;
            }
            if (!ok) {
                dialog.failure = qsTr("Operation failed. Please try again.");
                return;
            }
            dialog.close();
        }
    }
}
