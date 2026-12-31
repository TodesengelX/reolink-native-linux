import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A DeviceSettingsPage section: `page` and the page's dialogs resolve
// through the page that loads it.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    spacing: 16
    SettingsCard {
        title: qsTr("Language")
        // Each language in its own words, so it can be found from any other.
        EnumRow { label: qsTr("Interface language")
            hint: qsTr("Applies when Reolink Client restarts.")
            options: ["", "en", "de", "es", "ru"]
            labels: [qsTr("System default"), "English", "Deutsch", "Español", "Русский"]
            value: App.language
            onCommit: (v) => App.language = v }
        ActionRow { label: qsTr("Restart to use the new language")
            visible: App.language !== App.startLanguage
            button: qsTr("Restart now")
            onClicked: { videoStore.sync(); App.restart(); } }
    }
    SettingsCard {
        title: qsTr("Startup and closing")
        // Both are also in the tray menu, which is easy to miss on GNOME (#59).
        SwitchRow { label: qsTr("Start on login")
            hint: Tray.available
                  ? qsTr("Reolink Client starts in the system tray when you log in, so event notifications keep coming.")
                  : qsTr("Reolink Client opens when you log in.")
            checked: Tray.startOnLogin
            // Held while the Flatpak portal's question is open.
            enabledCtl: !Tray.startOnLoginPending
            onCommit: (v) => Tray.startOnLogin = v }
        SwitchRow { label: qsTr("Keep running when closed")
            visible: Tray.available
            hint: qsTr("Reolink Client stays in the system tray and keeps showing event notifications. To quit, choose Quit in its tray menu.")
            checked: Tray.closeToTray
            onCommit: (v) => Tray.closeToTray = v }
    }
    SettingsCard {
        title: qsTr("Video")
        SwitchRow { label: qsTr("Hardware video decoding")
            hint: qsTr("Decodes on the graphics card. Turn it off if games or other apps need the graphics card. Applies to video opened after the change.")
            checked: videoStore.hardwareDecode
            onCommit: (v) => videoStore.hardwareDecode = v }
        SwitchRow { label: qsTr("HD in the 1- and 2-camera layouts")
            hint: qsTr("Live view plays the main stream when one or two cameras fill the window. A camera falls back to the sub stream if its main stream won't start. Turn off to use the sub stream there, as in larger grids.")
            checked: App.hdFewPanes
            onCommit: (v) => App.hdFewPanes = v }
        EnumRow { label: qsTr("Streams per camera")
            hint: qsTr("How many times one camera may play at once, in Live View and open saved layouts together. Any more copies rest and say where it is playing. Many NVRs and cameras serve only a few streams.")
            options: ["1", "2", "3", "4", "0"]
            labels: ["1", "2", "3", "4", qsTr("No limit")]
            value: String(SavedLayouts.streamLimit)
            onCommit: (v) => SavedLayouts.streamLimit = Number(v) }
        // Video already playing keeps its decoder until it reopens.
        ActionRow { label: qsTr("Restart to apply it to video that's already open")
            visible: videoStore.hardwareDecode !== App.startHardwareDecode
            button: qsTr("Restart now")
            onClicked: { videoStore.sync(); App.restart(); } }
    }
    SettingsCard {
        title: qsTr("Finding devices")
        TextRow { label: qsTr("Other networks to scan")
            readonly property bool valid: Discovery.subnetsValid(text)
            hint: valid ? qsTr("For cameras on a different subnet from this computer. Separate several with commas.")
                        : qsTr("Not saved. Enter private subnets such as 192.168.20, separated by commas.")
            hintIsWarning: !valid
            placeholder: "192.168.20"
            value: Discovery.extraSubnets
            onCommit: (v) => {
                Discovery.extraSubnets = v;
                if (valid)
                    text = Discovery.extraSubnets; // as saved: "192.168.20.0/24" becomes "192.168.20"
            } }
    }
    SettingsCard {
        title: qsTr("Troubleshooting")
        description: qsTr("What Reolink Client has been doing, for a bug report. Passwords are removed.")
        ActionRow { label: qsTr("Log")
            hint: qsTr("The latest lines, updating as they come in.")
            button: qsTr("Show log")
            onClicked: page.showLog() }
        SwitchRow { label: qsTr("Detailed logging")
            hint: qsTr("Also logs every command sent to your devices. Turn on while reproducing a problem; it makes the log much longer.")
            checked: Logs.detailed
            onCommit: (v) => Logs.detailed = v }
        ActionRow { label: qsTr("Log files")
            hint: qsTr("This run and the one before, in %1").arg(Logs.logDir)
            visible: Logs.logDir.length > 0
            button: qsTr("Open folder")
            onClicked: Logs.openFolder() }
    }
    SettingsCard {
        title: qsTr("About")
        InfoRow { label: qsTr("Version"); value: qsTr("Reolink Client %1").arg(Qt.application.version) }
    }
}
