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
    id: ir
    property string value: ""
    Text {
        text: ir.value.length > 0 ? ir.value : "—"
        color: Theme.textSoft
        font.pixelSize: 14
        horizontalAlignment: Text.AlignRight
    }
}
