import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A slider that saves once, on release, so dragging doesn't flood the device.
SettingsItem {
    id: sr
    property int from: 0
    property int to: 255
    property int value: 0
    property string unit: ""
    // Shown value = slider value / 10^decimals (e.g. 1 for 0.1 steps).
    property int decimals: 0
    property bool enabledCtl: true
    signal commit(int v)
    controlWidth: 300
    Slider {
        id: sld
        Layout.fillWidth: true
        enabled: sr.enabledCtl
        from: sr.from; to: sr.to
        value: sr.value
        stepSize: 1
        onPressedChanged: if (!pressed) sr.commit(Math.round(value))
        Accessible.name: sr.label
        background: Rectangle {
            x: sld.leftPadding
            y: sld.topPadding + sld.availableHeight / 2 - height / 2
            width: sld.availableWidth
            height: 4
            radius: 2
            color: Theme.toggleOff
            Rectangle { width: sld.visualPosition * parent.width; height: parent.height; radius: 2
                        color: sld.enabled ? Theme.accent : Theme.textMuted }
        }
        handle: Rectangle {
            x: sld.leftPadding + sld.visualPosition * (sld.availableWidth - width)
            y: sld.topPadding + sld.availableHeight / 2 - height / 2
            width: 16; height: 16; radius: 8
            color: sld.enabled ? Theme.text : Theme.textMuted
            border.width: sld.activeFocus ? 2 : 0
            border.color: Theme.accent
        }
    }
    Text {
        Layout.preferredWidth: 48
        horizontalAlignment: Text.AlignRight
        text: (sr.decimals > 0 ? (Math.round(sld.value) / Math.pow(10, sr.decimals)).toFixed(sr.decimals)
                               : Math.round(sld.value)) + sr.unit
        color: Theme.textSoft
        font.pixelSize: 13
    }
}
