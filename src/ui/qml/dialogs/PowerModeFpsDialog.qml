import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// It starts on value.fps (else the range's first). Saving an unchanged rate
// does nothing; a change goes out through the battery-mode check as
// 'powerModeFps' (the caller's picked handler). The long-run pre-record's
// frame rate uses the same rules over preRecord's range (same keys), saving
// as 'longRunModeFps'.
AppDialog {
    id: dlg
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 560) - 80)

    signal picked(int fps)
    property string bottomTip: ""
    property var options: []      // { fps, recommended, desc }
    property int current: 0
    property int choice: 0

    function openFor(value, title) {
        dlg.title = title;
        var list = value && value.fpsList ? value.fpsList : [];
        var cfg = value && value.fpsConfig ? value.fpsConfig : ({});
        var rec = value ? value.recommendFps : undefined;
        options = list.filter(function(f) { return f <= 5; })
                      .sort(function(a, b) { return a - b; })
                      .map(function(f) {
                          var c = cfg[String(f)];
                          return { fps: f, recommended: rec === f,
                                   desc: c ? qsTr("A full battery lasts %1 days.").arg(c.runningTime)
                                             + "\n" + qsTr("About %1 minutes of sun a day keep it running around the clock.").arg(c.sunshineTime)
                                           : "" };
                      });
        current = value && value.fps !== undefined ? value.fps : (list.length > 0 ? list[0] : 0);
        choice = current;
        open();
    }

    ColumnLayout {
        width: parent.width
        spacing: Theme.spacing
        Repeater {
            model: dlg.options
            Rectangle {
                id: opt
                required property var modelData
                readonly property bool on: dlg.choice === modelData.fps
                Layout.fillWidth: true
                implicitHeight: col.implicitHeight + 20
                radius: Theme.radius
                color: hov.hovered ? Theme.surfaceAlt : Theme.paneBackground
                border.color: on ? Theme.accent : Theme.border
                ColumnLayout {
                    id: col
                    anchors.left: parent.left; anchors.right: mark.left
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: 12; anchors.rightMargin: 8
                    spacing: 4
                    RowLayout {
                        spacing: 8
                        Text { text: qsTr("%1 fps").arg(opt.modelData.fps); color: Theme.text; font.pixelSize: 13 }
                        Rectangle {
                            visible: opt.modelData.recommended
                            radius: 3; color: Theme.accent
                            implicitWidth: rt.implicitWidth + 10; implicitHeight: rt.implicitHeight + 4
                            Text { id: rt; anchors.centerIn: parent; text: qsTr("Recommended")
                                   color: Theme.window; font.pixelSize: 11 }
                        }
                    }
                    Text { visible: opt.modelData.desc !== ""; Layout.fillWidth: true; wrapMode: Text.WordWrap
                           text: opt.modelData.desc; color: Theme.textMuted; font.pixelSize: 12 }
                }
                Text {
                    id: mark
                    anchors.right: parent.right; anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: "✓"; visible: opt.on; color: Theme.accent; font.pixelSize: 16; font.bold: true
                }
                HoverHandler { id: hov }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: dlg.choice = opt.modelData.fps }
            }
        }
        Text {
            visible: dlg.bottomTip.length > 0
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: dlg.bottomTip
            color: Theme.textMuted; font.pixelSize: 12
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
            ActionButton {
                text: qsTr("Save")
                onClicked: {
                    if (dlg.choice !== dlg.current) dlg.picked(dlg.choice);
                    dlg.close();
                }
            }
        }
    }
}
