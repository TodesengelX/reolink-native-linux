import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A Home Hub's own Audio page: Notification Volume (cuesVolume) and Alarm
// Volume (alarmVolume), 0-100, over feature deviceAudioCfg (cmd 504/505),
// then the sound library (HubSoundLibraryCard).
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    spacing: 16
    readonly property var cfg: page.feat("deviceAudioCfg")
    EmptyCard { visible: cfg === null; text: qsTr("Loading…") }
    SettingsCard {
        title: qsTr("Audio")
        visible: cfg !== null
        SliderRow { label: qsTr("Notification Volume"); from: 0; to: 100; enabledCtl: page.isAdmin
            hint: qsTr("%1 says something so you can hear the new volume.").arg(qsTr("Home Hub"))
            value: cfg !== null ? cfg.cuesVolume : 0
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "deviceAudioCfg", { "cuesVolume": v }) }
        SliderRow { label: qsTr("Alarm Volume"); from: 0; to: 100; enabledCtl: page.isAdmin
            hint: qsTr("%1 sounds an alarm so you can hear the new volume.").arg(qsTr("Home Hub"))
            value: cfg !== null ? cfg.alarmVolume : 0
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "deviceAudioCfg", { "alarmVolume": v }) }
    }
    HubSoundLibraryCard { Layout.fillWidth: true }
}
