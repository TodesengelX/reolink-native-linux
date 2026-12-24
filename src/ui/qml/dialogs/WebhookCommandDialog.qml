import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A webhook command: name (15 characters), URL, icon (one not used by another
// command; a new one takes the first free), and up to scheduleMaxNum
// auto-trigger schedules {enable, hour, min, week}. Save needs a name and a
// URL. The whole list is written; Delete asks first.
AppDialog {
    id: dialog
    defaultButton: defaultBtn
    form: true
    width: 540
    height: Math.min(implicitHeight, (Overlay.overlay ? Overlay.overlay.height : 800) - 60)

    property var card: null
    property int index: -1          // -1: a new command
    property string name: ""
    property string url: ""
    property string icon: ""
    property var schedules: []
    property bool busy: false
    property string failure: ""
    property bool deleting: false

    readonly property var items: card ? card.commands : []
    readonly property int scheduleMax: card && card.cfgF ? (card.cfgF.scheduleMaxNum || 0) : 0
    // P: icons other commands use.
    readonly property var usedIcons: {
        var u = [];
        for (var i = 0; i < items.length; i++)
            if (i !== index) u.push(items[i].icon);
        return u;
    }
    function normalizedUrl(u) { return u.trim().replace(/\r?\n|\r/g, ""); }
    readonly property bool valid: name.trim().length > 0 && normalizedUrl(url).length > 0

    function openFor(i) {
        dialog.index = i;
        var it = i >= 0 ? items[i] : null;
        dialog.name = it ? it.name : "";
        dialog.url = it ? it.url : "";
        var icon = it ? it.icon : "";
        if (!it) {
            for (var k = 0; k < card.iconNames.length; k++)
                if (usedIcons.indexOf(card.iconNames[k]) < 0) { icon = card.iconNames[k]; break; }
            if (icon === "") icon = card.iconNames[0];
        }
        dialog.icon = icon;
        dialog.schedules = it ? JSON.parse(JSON.stringify(it.schedules || [])) : [];
        dialog.failure = "";
        dialog.busy = false;
        nameField.text = dialog.name;
        urlField.text = dialog.url;
        open();
    }
    function setSchedule(i, key, v) {
        var s = dialog.schedules.slice();
        var o = Object.assign({}, s[i]);
        o[key] = v;
        s[i] = o;
        dialog.schedules = s;
    }
    function toggleDay(i, day) {
        var w = (dialog.schedules[i].week || []).slice();
        var at = w.indexOf(day);
        if (at >= 0) w.splice(at, 1); else w.push(day);
        // Sunday first.
        w.sort(function (a, b) { return card.weekdays.indexOf(a) - card.weekdays.indexOf(b); });
        setSchedule(i, "week", w);
    }
    function addSchedule() {
        if (dialog.schedules.length >= dialog.scheduleMax) {
            dialog.failure = qsTr("Can't add more.");
            return;
        }
        // defaults: hour 0 (24-hour clock), minute 0, every day, on.
        dialog.schedules = dialog.schedules.concat([{ enable: true, hour: 0, min: 0, week: card.weekdays.slice() }]);
    }
    function write(list) {
        dialog.busy = true;
        dialog.failure = "";
        Devices.writeFeature(card.row, "webhook" + card.suffix, { "items": list });
    }
    function save() {
        var entry = { name: dialog.name, url: normalizedUrl(dialog.url), icon: dialog.icon, schedules: dialog.schedules };
        var list = items.slice();
        if (dialog.index >= 0) list[dialog.index] = entry; else list.push(entry);
        write(list);
    }
    function remove() {
        var list = items.slice();
        list.splice(dialog.index, 1);
        write(list);
    }

    title: index >= 0 ? qsTr("Webhook") : qsTr("Add Webhook")

    component Field: AppTextField {
        Layout.fillWidth: true
        enabled: !dialog.busy
    }
    component GroupTitle: Text {
        Layout.fillWidth: true
        Layout.topMargin: 6
        color: Theme.textMuted; font.pixelSize: 12; font.weight: Font.DemiBold
    }

    contentItem: ScrollView {
        id: scroll
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            width: scroll.availableWidth
            spacing: 8

            Field {
                id: nameField
                placeholderText: qsTr("Name this Webhook")
                maximumLength: 15
                onTextEdited: dialog.name = text
            }
            Text {
                Layout.alignment: Qt.AlignRight
                text: nameField.text.length + "/15"
                color: Theme.textMuted; font.pixelSize: 11
            }
            TextArea {
                id: urlField
                Layout.fillWidth: true
                Layout.preferredHeight: 84
                placeholderText: qsTr("Webhook URL")
                placeholderTextColor: Theme.textMuted
                color: Theme.text
                wrapMode: TextArea.WrapAnywhere
                enabled: !dialog.busy
                background: Rectangle {
                    color: Theme.surfaceAlt
                    border.color: urlField.activeFocus ? Theme.accent : Theme.border
                    radius: 4
                }
                onTextChanged: {
                    if (text.length > 1023) { text = text.slice(0, 1023); cursorPosition = text.length; }
                    dialog.url = text;
                }
            }

            GroupTitle { text: qsTr("Icon") }
            ComboBox {
                id: iconBox
                Layout.fillWidth: true
                enabled: !dialog.busy
                model: dialog.card ? dialog.card.iconNames.map(function (n, i) {
                    return { value: n, text: dialog.card.iconLabels[i], used: dialog.usedIcons.indexOf(n) >= 0 };
                }) : []
                textRole: "text"
                valueRole: "value"
                currentIndex: dialog.card ? dialog.card.iconNames.indexOf(dialog.icon) : -1
                onActivated: (i) => {
                    if (model[i].used) { currentIndex = dialog.card.iconNames.indexOf(dialog.icon); return; }
                    dialog.icon = model[i].value;
                }
                delegate: ItemDelegate {
                    required property var modelData
                    required property int index
                    width: iconBox.width
                    enabled: !modelData.used
                    text: modelData.used ? qsTr("%1 (in use)").arg(modelData.text) : modelData.text
                }
            }

            GroupTitle { text: qsTr("Auto-Trigger Schedule") }
            Repeater {
                model: dialog.schedules
                Rectangle {
                    id: sch
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    implicitHeight: schCol.implicitHeight + 16
                    color: Theme.surfaceAlt
                    radius: 6
                    ColumnLayout {
                        id: schCol
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 6
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            ToggleSwitch {
                                checked: sch.modelData.enable === true
                                enabled: !dialog.busy
                                onToggled: dialog.setSchedule(sch.index, "enable", !(sch.modelData.enable === true))
                            }
                            AppSpinBox {
                                from: 0; to: 23; editable: true
                                value: sch.modelData.hour || 0
                                enabled: !dialog.busy
                                textFromValue: function (v) { return (v < 10 ? "0" : "") + v; }
                                onValueModified: dialog.setSchedule(sch.index, "hour", value)
                            }
                            Text { text: ":"; color: Theme.text }
                            AppSpinBox {
                                from: 0; to: 59; editable: true
                                value: sch.modelData.min || 0
                                enabled: !dialog.busy
                                textFromValue: function (v) { return (v < 10 ? "0" : "") + v; }
                                onValueModified: dialog.setSchedule(sch.index, "min", value)
                            }
                            Item { Layout.fillWidth: true }
                            ActionButton {
                                text: qsTr("Delete")
                                danger: true
                                enabled: !dialog.busy
                                onClicked: {
                                    var s = dialog.schedules.slice();
                                    s.splice(sch.index, 1);
                                    dialog.schedules = s;
                                }
                            }
                        }
                        // Repeat: the week days.
                        RowLayout {
                            spacing: 4
                            Text { text: qsTr("Repeat"); color: Theme.textMuted; font.pixelSize: 12; Layout.rightMargin: 4 }
                            Repeater {
                                model: dialog.card ? dialog.card.weekdays : []
                                ActionButton {
                                    required property var modelData
                                    required property int index
                                    text: dialog.card.dayShort[index]
                                    enabled: !dialog.busy
                                    primary: (sch.modelData.week || []).indexOf(modelData) >= 0
                                    onClicked: dialog.toggleDay(sch.index, modelData)
                                }
                            }
                        }
                    }
                }
            }
            ActionButton {
                text: qsTr("Add Auto-Trigger Schedule")
                enabled: !dialog.busy
                onClicked: dialog.addSchedule()
            }

            Text {
                Layout.fillWidth: true
                visible: dialog.failure.length > 0
                text: dialog.failure
                color: Theme.danger; font.pixelSize: 11; wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 8
                ActionButton {
                    visible: dialog.index >= 0
                    text: qsTr("Delete")
                    enabled: !dialog.busy
                    onClicked: deleteConfirm.open()
                }
                Item { Layout.fillWidth: true }
                BusyIndicator { visible: dialog.busy; running: visible; implicitWidth: 24; implicitHeight: 24 }
                ActionButton { text: qsTr("Cancel"); enabled: !dialog.busy; onClicked: dialog.close() }
                ActionButton {
                    id: defaultBtn
                    text: dialog.index >= 0 ? qsTr("Save") : qsTr("Done")
                    enabled: !dialog.busy && dialog.valid
                    primary: true
                    onClicked: dialog.save()
                }
            }
        }
    }

    ConfirmDialog {
        id: deleteConfirm
        message: qsTr("Delete this Webhook?")
        confirmLabel: qsTr("Delete")
        onConfirmed: dialog.remove()
    }

    Connections {
        target: Devices
        enabled: dialog.busy
        function onSettingApplied(row, command, ok, error) {
            if (!dialog.card || row !== dialog.card.row || command !== "feature:webhook" + dialog.card.suffix)
                return;
            dialog.busy = false;
            if (!ok) {
                dialog.failure = qsTr("Operation failed. Please try again.");
                return;
            }
            dialog.close();
        }
    }
}
