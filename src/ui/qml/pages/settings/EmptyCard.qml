import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A message card for a section that has nothing to show.
Rectangle {
    property alias text: emptyText.text
    // Spans every column of a CardMasonry.
    property bool fullSpan: true
    Layout.fillWidth: true
    implicitHeight: 96
    radius: Theme.cardRadius
    color: Theme.surface
    border.color: Theme.border
    Text { id: emptyText; anchors.centerIn: parent; width: parent.width - 48
           horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
           color: Theme.textMuted; font.pixelSize: 14 }
}
