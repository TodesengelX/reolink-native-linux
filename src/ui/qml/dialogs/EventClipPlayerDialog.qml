import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp

// The event clip player in a dialog, for narrow windows and the inline pane's
// Pop out.
//  - "Open in Playback" jumps to the timeline at the current progress.
//  - Closing it stops the stream and frees the device's event clip.
//  - The picture is never taller than the window allows, so the bar and the
//    cluster strip stay on screen in short windows.
AppDialog {
    id: dlg
    width: Math.min(Overlay.overlay ? Overlay.overlay.width - 80 : 900, 900)
    closePolicy: Popup.CloseOnEscape
    padding: 0

    // The player's state, read by the Events page.
    readonly property alias deviceRow: player.deviceRow
    readonly property alias event: player.event
    readonly property alias trackId: player.trackId

    signal openInPlayback(int row, real epoch)
    // Closed and its clip freed; lastState is where it was (row -1: none).
    signal finished()
    property var lastState: null

    function show(row, ev, start, end, name, at) {
        player.show(row, ev, start, end, name, at);
        open();
    }
    function showList(items, isFollowing, track, from) {
        player.showList(items, isFollowing, track, from);
        if (player.playlist.length > 0)
            open();
    }
    function updatePlaylist(items) { player.updatePlaylist(items); }

    onClosed: {
        lastState = player.snapshot();
        player.release();
        finished();
    }

    header: RowLayout {
        spacing: 8
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: 12
            Layout.leftMargin: 16
            spacing: 2
            Text {
                text: player.cameraName
                color: Theme.text; font.pixelSize: 14; font.bold: true
                elide: Text.ElideRight; Layout.fillWidth: true
            }
            Text {
                text: player.t0 > 0 ? Qt.formatDateTime(new Date(player.t0 * 1000), "yyyy-MM-dd HH:mm:ss") : ""
                color: Theme.textMuted; font.pixelSize: 12
            }
        }
        // The cluster's search still going.
        BusyIndicator {
            Layout.topMargin: 12
            Layout.preferredWidth: 24
            Layout.preferredHeight: 24
            visible: player.following
            running: visible
        }
        ActionButton {
            Layout.topMargin: 12
            visible: player.barEnabled
            text: qsTr("Open in Playback")
            flat: true
            onClicked: {
                var row = player.deviceRow, at = Math.floor(player.cur);
                dlg.close();
                dlg.openInPlayback(row, at);
            }
        }
        ToolButton {
            Layout.topMargin: 12
            Layout.rightMargin: 8
            text: "✕"
            onClicked: dlg.close()
        }
    }

    contentItem: Item {
        implicitWidth: player.implicitWidth
        implicitHeight: player.implicitHeight + Theme.clipVideoTopMargin
        EventClipPlayer {
            id: player
            anchors.fill: parent
            anchors.topMargin: Theme.clipVideoTopMargin
            keysEnabled: dlg.opened
            // The header, bar and strip need about this much besides the
            // picture; the dialog keeps a margin to the window's edges.
            maxVideoHeight: (Overlay.overlay ? Overlay.overlay.height : 900)
                            - Theme.clipDialogChrome
        }
    }
}
