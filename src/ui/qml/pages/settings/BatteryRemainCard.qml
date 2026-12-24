import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Daily remaining battery (cell, chart, wire 259,
// BaichuanFeaturesBatteryStats.cpp). Shown with supportBatteryAnalysis, and
// on a large-battery camera only once its pack is paired; read when it
// becomes visible (the module's fetch). The chart: the values >= 0, padded at
// the front with 0 to 30 days, labelled MM/DD back from today (every sixth
// labelled), 0-100 % with 0/50/100 on the right. Hovering a bar above 0 shows
// its value. Hidden for a hub camera's normal user.
SettingsCard {
    id: rc
    property bool paired: false
    readonly property var bi: page.feat("batteryInfo")
    readonly property var rg: bi !== null && bi.range ? bi.range : ({})
    readonly property var ba: page.feat("batteryAnalysis")
    readonly property bool shown: rg.supportBatteryAnalysis === true && (rg.supportLargeBattery !== true || paired)
    readonly property var values: {
        var l = ba !== null && ba.batteryRemain ? ba.batteryRemain.filter(function (v) { return v >= 0; }) : [];
        var pad = Math.max(0, 30 - l.length), out = [];
        for (var i = 0; i < pad; i++) out.push(0);
        return out.concat(l);
    }
    function dayLabel(i) {
        var d = new Date();
        d.setDate(d.getDate() - (values.length - 1 - i));
        return ("0" + (d.getMonth() + 1)).slice(-2) + "/" + ("0" + d.getDate()).slice(-2);
    }
    property int hover: -1
    property bool readOnlyUser: false

    visible: shown && !readOnlyUser
    title: qsTr("Battery level for each of the last 30 days.")
    readonly property bool wanted: shown && !readOnlyUser
    onWantedChanged: if (wanted) page.readFeature(page.deviceRow, "batteryAnalysis")
    Component.onCompleted: if (wanted) page.readFeature(page.deviceRow, "batteryAnalysis")

    Text {
        Layout.fillWidth: true; wrapMode: Text.WordWrap
        text: qsTr("A restart of the device starts these figures over.")
        color: Theme.textMuted; font.pixelSize: 12
    }
    Text {
        Layout.fillWidth: true
        text: rc.hover >= 0 ? rc.dayLabel(rc.hover) + "  " + rc.values[rc.hover] + "%" : qsTr("Remaining Battery (%)")
        color: Theme.text; font.pixelSize: 12; font.bold: rc.hover >= 0
    }
    Item {
        Layout.fillWidth: true
        Layout.preferredHeight: 180
        // three Y labels (0, half, max) on the right.
        Repeater {
            model: 3
            delegate: Item {
                required property int index
                y: plot.y + plot.height * (1 - index / 2)
                width: parent.width; height: 1
                Rectangle { x: plot.x; width: plot.width; height: 1; color: Theme.divider }
                Text {
                    x: plot.x + plot.width + 5
                    anchors.verticalCenter: parent.verticalCenter
                    text: index * 50 + "%"; color: Theme.textMuted; font.pixelSize: 10
                }
            }
        }
        Item {
            id: plot
            x: 0; y: 6
            width: parent.width - 40
            height: parent.height - 26
            Row {
                anchors.fill: parent
                spacing: 2
                Repeater {
                    model: rc.values
                    delegate: Item {
                        required property int index
                        required property var modelData
                        width: (plot.width - 29 * 2) / 30
                        height: plot.height
                        Rectangle {
                            anchors.bottom: parent.bottom
                            width: parent.width
                            height: parent.height * Math.min(100, Math.max(0, modelData)) / 100
                            radius: 2
                            color: rc.hover === index ? Qt.lighter(Theme.online, 1.3) : Theme.online
                        }
                        // Only bars above 0 select.
                        HoverHandler { onHoveredChanged: rc.hover = hovered && modelData > 0 ? index : (rc.hover === index ? -1 : rc.hover) }
                    }
                }
            }
        }
        // X labels: q, every sixth day from the first (0, 6 ... 24).
        Repeater {
            model: rc.values.length
            delegate: Text {
                required property int index
                visible: index % 6 === 0
                x: plot.x + (index + 0.5) * plot.width / 30 - width / 2
                y: plot.y + plot.height + 4
                text: rc.dayLabel(index); color: Theme.textMuted; font.pixelSize: 10
            }
        }
    }
}
