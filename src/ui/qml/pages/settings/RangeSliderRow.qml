import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A two-thumb slider that saves once, on release, with both ends.
SettingsItem {
    id: rr
    property int from: 0
    property int to: 255
    property int first: 0
    property int second: 255
    property bool enabledCtl: true
    signal commit(int lo, int hi)
    controlWidth: 300
    RangeSlider {
        id: rs
        Layout.fillWidth: true
        enabled: rr.enabledCtl
        from: rr.from; to: rr.to
        stepSize: 1
        first.value: rr.first
        second.value: rr.second
        first.onPressedChanged: if (!first.pressed) rr.commit(Math.round(first.value), Math.round(second.value))
        second.onPressedChanged: if (!second.pressed) rr.commit(Math.round(first.value), Math.round(second.value))
        Accessible.name: rr.label
        background: Rectangle {
            x: rs.leftPadding
            y: rs.topPadding + rs.availableHeight / 2 - height / 2
            width: rs.availableWidth
            height: 4
            radius: 2
            color: Theme.toggleOff
            Rectangle {
                x: rs.first.visualPosition * parent.width
                width: (rs.second.visualPosition - rs.first.visualPosition) * parent.width
                height: parent.height; radius: 2
                color: rs.enabled ? Theme.accent : Theme.textMuted
            }
        }
        first.handle: Rectangle {
            x: rs.leftPadding + rs.first.visualPosition * (rs.availableWidth - width)
            y: rs.topPadding + rs.availableHeight / 2 - height / 2
            width: 16; height: 16; radius: 8
            color: rs.enabled ? Theme.text : Theme.textMuted
            border.width: rs.first.handle.activeFocus ? 2 : 0
            border.color: Theme.accent
        }
        second.handle: Rectangle {
            x: rs.leftPadding + rs.second.visualPosition * (rs.availableWidth - width)
            y: rs.topPadding + rs.availableHeight / 2 - height / 2
            width: 16; height: 16; radius: 8
            color: rs.enabled ? Theme.text : Theme.textMuted
            border.width: rs.second.handle.activeFocus ? 2 : 0
            border.color: Theme.accent
        }
    }
    Text {
        Layout.preferredWidth: 72
        horizontalAlignment: Text.AlignRight
        text: Math.round(rs.first.value) + "–" + Math.round(rs.second.value)
        color: Theme.textSoft
        font.pixelSize: 13
    }
}
