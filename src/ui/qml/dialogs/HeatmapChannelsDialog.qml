import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Heatmap channels: the device's channels as "CH NN" cards, at most 8 checked
// ("Supports up to 8 channels." past that), Save disabled with none; it
// writes heatmapCfg with the page's mainEnable and enableBitmap = the checked
// channels' bits. A channel without a camera shows "---" (state 'none').
AppDialog {
    id: dlg
    width: Math.min(680, (Overlay.overlay ? Overlay.overlay.width : 680) - 80)
    height: Math.min(620, (Overlay.overlay ? Overlay.overlay.height : 620) - 60)

    property int deviceRow: -1
    property var cfg: ({})
    property var checkedList: []
    property var channels: []        // { channel, name, connected }
    property bool busy: false
    property string error: ""
    readonly property int maxChannels: cfg && cfg.range && cfg.range.maxChannels ? cfg.range.maxChannels : 8

    title: Number(cfg.enableBitmap || 0) === 0 ? qsTr("Add Channel") : qsTr("Edit Channel")

    function openFor(row, value) {
        deviceRow = row;
        cfg = value || ({});
        busy = false;
        error = "";
        var host = Devices.cameraInfo(row).hostId;
        var rows = Devices.rowsOfHost(host), named = {};
        for (var i = 0; i < rows.length; i++) {
            var ci = Devices.cameraInfo(rows[i]);
            if (ci.kind !== "stream") named[ci.channel] = ci.name;
        }
        var n = cfg.range && cfg.range.channelNum ? cfg.range.channelNum : 1;
        var list = [], on = [];
        var bits = Number(cfg.enableBitmap || 0);
        for (var c = 0; c < n; c++) {
            list.push({ channel: c, name: named[c] !== undefined ? named[c] : "", connected: named[c] !== undefined });
            if (Math.floor(bits / Math.pow(2, c)) % 2 === 1) on.push(c);
        }
        channels = list;
        checkedList = on;
        open();
    }
    function toggle(c) {
        var cur = checkedList.slice(), at = cur.indexOf(c);
        if (at >= 0) cur.splice(at, 1);
        else if (cur.length >= maxChannels) { error = qsTr("Supports up to %1 channels.").arg(maxChannels); return; }
        else cur.push(c);
        error = "";
        checkedList = cur;
    }
    function save() {
        var bits = 0;
        for (var i = 0; i < checkedList.length; i++) bits += Math.pow(2, checkedList[i]);
        busy = true;
        Devices.writeFeature(deviceRow, "heatmapCfg", { mainEnable: cfg.mainEnable === true, enableBitmap: bits });
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, err) {
            if (!dlg.visible || row !== dlg.deviceRow || command !== "feature:heatmapCfg") return;
            dlg.busy = false;
            if (ok) dlg.close();
            else dlg.error = qsTr("Operation failed.");
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Up to 8 cameras can do this at once. Each keeps 15 days, then the oldest day is replaced.")
            color: Theme.textMuted; font.pixelSize: 12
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
                        readonly property bool on: dlg.checkedList.indexOf(modelData.channel) >= 0
                        readonly property bool blocked: !on && dlg.checkedList.length >= dlg.maxChannels
                        width: 200; height: 58
                        radius: Theme.radius
                        color: ch.hovered ? Theme.surfaceAlt : Theme.paneBackground
                        border.color: on ? Theme.accent : Theme.border
                        opacity: blocked ? 0.5 : 1
                        ColumnLayout {
                            anchors.left: parent.left; anchors.right: box.left
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: 12; anchors.rightMargin: 8
                            spacing: 2
                            Text { text: "CH " + String(card.modelData.channel + 1).padStart(2, "0")
                                   color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
                            Text { Layout.fillWidth: true; elide: Text.ElideRight
                                   text: card.modelData.connected ? card.modelData.name : "---"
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
                                     onTapped: if (!dlg.busy) dlg.toggle(card.modelData.channel) }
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
            ActionButton { text: qsTr("Save"); enabled: !dlg.busy && dlg.checkedList.length > 0; onClicked: dlg.save() }
        }
    }
}
