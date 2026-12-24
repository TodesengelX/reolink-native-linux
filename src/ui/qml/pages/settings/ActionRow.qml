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
    id: ar
    property string button: ""
    property bool danger: false
    property bool enabledCtl: true
    signal clicked()
    ActionButton { text: ar.button; visible: ar.button.length > 0; danger: ar.danger; enabled: ar.enabledCtl; onClicked: ar.clicked() }
}
