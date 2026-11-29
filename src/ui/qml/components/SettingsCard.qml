import QtQuick
import QtQuick.Layouts
import ReolinkApp

// A titled group of settings rows. Rows (SettingsItem) draw the divider
// above themselves, so the card is just header + stacked rows.
Rectangle {
    id: card
    property string title: ""
    property string description: ""
    property bool danger: false
    default property alias rows: body.data

    Layout.fillWidth: true
    implicitHeight: col.implicitHeight
    radius: Theme.cardRadius
    color: Theme.surface
    border.color: danger ? Theme.dangerBorder : Theme.border
    clip: true

    ColumnLayout {
        id: col
        width: parent.width
        spacing: 0
        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 20
            Layout.rightMargin: 20
            Layout.topMargin: 18
            Layout.bottomMargin: 14
            spacing: 4
            Text {
                text: card.title
                color: card.danger ? Theme.dangerText : Theme.text
                font.pixelSize: 15
                font.weight: Font.DemiBold
            }
            Text {
                visible: card.description.length > 0
                Layout.fillWidth: true
                text: card.description
                color: Theme.textMuted
                font.pixelSize: 13
                wrapMode: Text.WordWrap
            }
        }
        ColumnLayout {
            id: body
            Layout.fillWidth: true
            spacing: 0
        }
    }
}
