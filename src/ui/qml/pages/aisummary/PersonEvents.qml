import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// end HH:MM:59 and on a Hub / NVR the channel selector. No match -> "No event
// is found based on the current filters" + clear.
Item {
    id: page
    required property var dlg
    property var entry: ({})
    property string date: ""
    readonly property string pageTitle: qsTr("Person Detection Events")

    property string fromText: "00:00"
    property string toText: "23:59"
    property var channels: []          // selected; [] = every allowed one
    readonly property var allowed: {
        var out = [], rows = Devices.rowsOfHost(dlg.host.hostId);
        for (var i = 0; i < rows.length; i++) {
            var ci = Devices.cameraInfo(rows[i]);
            if (ci.kind === "stream" || !Events.cameraListed(dlg.host.hostId, ci.channel)) continue;
            out.push({ channel: ci.channel, name: ci.name });
        }
        return out;
    }

    function hm(s) {
        var m = /^(\d{1,2}):(\d{2})$/.exec(s);
        return m ? Math.min(23, Number(m[1])) * 60 + Math.min(59, Number(m[2])) : -1;
    }
    readonly property bool filtered: fromText !== "00:00" || toText !== "23:59" || channels.length > 0
    readonly property var items: {
        var p = date.split("-").map(Number), a = hm(fromText), b = hm(toText);
        if (a < 0) a = 0;
        if (b < 0) b = 23 * 60 + 59;
        var lo = new Date(p[0], p[1] - 1, p[2], Math.floor(a / 60), a % 60, 0).getTime() / 1000;
        var hi = new Date(p[0], p[1] - 1, p[2], Math.floor(b / 60), b % 60, 59).getTime() / 1000;
        var min = Math.min(lo, hi), max = Math.max(lo, hi);
        var list = Events.summaryItems(dlg.host.hostId, entry.eventLogGroup || []);
        var chans = channels.length ? channels : allowed.map(function (c) { return c.channel; });
        return list.filter(function (it) {
            return it.start >= min && it.start <= max && chans.indexOf(it.channel) >= 0;
        });
    }
    function clear() { fromText = "00:00"; toText = "23:59"; channels = []; }
    function toggleChannel(c) {
        var cur = channels.slice(), at = cur.indexOf(c);
        if (at >= 0) cur.splice(at, 1); else cur.push(c);
        channels = cur;
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10
        Flow {
            Layout.fillWidth: true
            spacing: 8
            Text { text: qsTr("From"); color: Theme.textMuted; font.pixelSize: 12; height: 30
                   verticalAlignment: Text.AlignVCenter }
            AppTextField {
                implicitWidth: 70
                text: page.fromText
                validator: RegularExpressionValidator { regularExpression: /^([01]?\d|2[0-3]):[0-5]\d$/ }
                onEditingFinished: page.fromText = text
            }
            Text { text: qsTr("to"); color: Theme.textMuted; font.pixelSize: 12; height: 30
                   verticalAlignment: Text.AlignVCenter }
            AppTextField {
                implicitWidth: 70
                text: page.toText
                validator: RegularExpressionValidator { regularExpression: /^([01]?\d|2[0-3]):[0-5]\d$/ }
                onEditingFinished: page.toText = text
            }
            ActionButton {
                visible: page.dlg.host.hub || page.dlg.host.nvr
                text: page.channels.length ? qsTr("%n channel(s)", "", page.channels.length) : qsTr("All channels")
                onClicked: chanMenu.popup()
                Menu {
                    id: chanMenu
                    Repeater {
                        model: page.allowed
                        MenuItem {
                            required property var modelData
                            text: modelData.name
                            checkable: true
                            checked: page.channels.indexOf(modelData.channel) >= 0
                            onTriggered: page.toggleChannel(modelData.channel)
                        }
                    }
                }
            }
        }
        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 4
            model: page.items
            ScrollBar.vertical: ScrollBar {}
            delegate: Rectangle {
                id: rowItem
                required property var modelData
                width: ListView.view.width
                implicitHeight: 48
                radius: Theme.radius
                color: rowHover.hovered ? Theme.surfaceAlt : Theme.surface
                border.color: Theme.border
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    Text { text: new Date(rowItem.modelData.start * 1000).toLocaleTimeString(Qt.locale(), "HH:mm:ss")
                           color: Theme.text; font.pixelSize: 13 }
                    Text { Layout.fillWidth: true; text: rowItem.modelData.camera; elide: Text.ElideRight
                           color: Theme.textSoft; font.pixelSize: 12 }
                    Text { text: "▶"; color: Theme.accent; font.pixelSize: 12 }
                }
                HoverHandler { id: rowHover }
                TapHandler { onTapped: page.dlg.playItem(rowItem.modelData) }
            }
        }
        ColumnLayout {
            visible: page.items.length === 0
            Layout.alignment: Qt.AlignHCenter
            spacing: 8
            Text { text: page.filtered ? qsTr("Nothing matches these filters") : qsTr("No Events")
                   color: Theme.textMuted; font.pixelSize: 13; Layout.alignment: Qt.AlignHCenter }
            ActionButton { visible: page.filtered; text: qsTr("Clear Filters"); Layout.alignment: Qt.AlignHCenter
                     onClicked: page.clear() }
        }
    }
}
