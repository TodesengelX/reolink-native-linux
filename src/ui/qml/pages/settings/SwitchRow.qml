import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

SettingsItem {
    id: sw
    property bool checked: false
    property bool enabledCtl: true
    signal commit(bool v)
    ToggleSwitch {
        enabled: sw.enabledCtl
        checked: sw.checked
        accessibleName: sw.label
        onToggled: (on) => sw.commit(on)
    }
}
