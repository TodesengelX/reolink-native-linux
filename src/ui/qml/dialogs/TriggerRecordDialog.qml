import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Trigger Recording (the alarm card of an NVR channel's Settings page): which
// other cameras record when this one detects motion. The options are the
// host's other channels: connected ones, or on a host that takes battery
// cameras every channel with a camera, an offline one shown but not pickable.
// True at the picked channels, false everywhere else, this channel included.
// Saving with nothing picked is allowed.
AppDialog {
    id: dlg
    width: Math.min(680, (Overlay.overlay ? Overlay.overlay.width : 680) - 80)
    height: Math.min(560, (Overlay.overlay ? Overlay.overlay.height : 560) - 60)

    property int deviceRow: -1
    property var current: []
    property var picked: []
    property var channels: []         // { channel, name, online }
    property bool busy: false
    property string error: ""

    title: qsTr("Trigger Recording")

    function openFor(row, value, batteryHost) {
        deviceRow = row;
        current = value && value.channels ? value.channels : [];
        busy = false;
        error = "";
        var me = Devices.cameraInfo(row);
        var rows = Devices.rowsOfHost(me.hostId), list = [];
        for (var i = 0; i < rows.length; i++) {
            var ci = Devices.cameraInfo(rows[i]);
            if (ci.kind === "stream" || ci.channel === me.channel)
                continue;
            if (!batteryHost && !ci.online)
                continue;
            list.push({ channel: ci.channel, name: ci.name, online: ci.online === true });
        }
        list.sort(function(a, b) { return a.channel - b.channel; });
        channels = list;
        var on = [];
        for (var c = 0; c < current.length; c++)
            if (current[c] === true) on.push(c);
        picked = on;
        open();
    }
    function toggle(c) {
        var cur = picked.slice(), at = cur.indexOf(c);
        if (at >= 0) cur.splice(at, 1);
        else cur.push(c);
        picked = cur;
    }
    function save() {
        var len = current.length, hi = -1;
        for (var i = 0; i < picked.length; i++) hi = Math.max(hi, picked[i]);
        var n = Math.max(len, hi + 1), out = [];
        for (var c = 0; c < n; c++) out.push(picked.indexOf(c) >= 0);
        busy = true;
        Devices.writeFeature(deviceRow, "mdTriggerRecord", { "channels": out });
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, err) {
            if (!dlg.visible || row !== dlg.deviceRow || command !== "feature:mdTriggerRecord") return;
            dlg.busy = false;
            if (ok) dlg.close();
            else dlg.error = qsTr("Operation failed. Please try again.");
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Motion on this camera can make others record too. Choose which ones.")
            color: Theme.textMuted; font.pixelSize: 12
        }
        Text {
            visible: dlg.channels.length === 0
            Layout.fillWidth: true; Layout.topMargin: 24
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("No device")
            color: Theme.textMuted; font.pixelSize: 13
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            Flow {
                width: parent.width
                spacing: Theme.spacing
                Repeater {
                    model: dlg.channels
                    Rectangle {
                        id: card
                        required property var modelData
                        readonly property bool on: dlg.picked.indexOf(modelData.channel) >= 0
                        width: 200; height: 58
                        radius: Theme.radius
                        color: ch.hovered && modelData.online ? Theme.surfaceAlt : Theme.paneBackground
                        border.color: on ? Theme.accent : Theme.border
                        opacity: modelData.online ? 1 : 0.5
                        ColumnLayout {
                            anchors.left: parent.left; anchors.right: box.left
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: 12; anchors.rightMargin: 8
                            spacing: 2
                            Text { Layout.fillWidth: true; elide: Text.ElideRight
                                   text: card.modelData.name || ("CH " + String(card.modelData.channel + 1).padStart(2, "0"))
                                   color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
                            Text { text: card.modelData.online ? "CH " + String(card.modelData.channel + 1).padStart(2, "0")
                                                               : qsTr("Offline")
                                   color: Theme.textMuted; font.pixelSize: 12 }
                        }
                        Rectangle {
                            id: box
                            anchors.right: parent.right; anchors.rightMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            width: 18; height: 18; radius: 4
                            color: card.on ? Theme.accent : Theme.surfaceAlt
                            border.color: card.on ? Theme.accent : Theme.border
                            Text { anchors.centerIn: parent; text: "✓"; visible: card.on
                                   color: Theme.window; font.pixelSize: 12; font.bold: true }
                        }
                        HoverHandler { id: ch }
                        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds
                                     onTapped: if (!dlg.busy && card.modelData.online) dlg.toggle(card.modelData.channel) }
                    }
                }
            }
        }
        Text { visible: dlg.error !== ""; text: dlg.error; color: Theme.dangerText; font.pixelSize: 12 }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            BusyIndicator { running: dlg.busy; visible: dlg.busy; implicitWidth: 24; implicitHeight: 24 }
            ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
            ActionButton { text: qsTr("Save"); enabled: !dlg.busy; onClicked: dlg.save() }
        }
    }
}
