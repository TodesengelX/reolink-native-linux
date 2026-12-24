import QtCore
import QtQuick
import QtQuick.Layouts
import ReolinkApp

// A titled group of settings rows. Rows (SettingsItem) draw the divider
// above themselves, so the card is just header + stacked rows.
// collapsible: the header toggles the rows (closed by default); the
// open/closed state is remembered per stateKey. A closed card shows
// `summary` (when set) in place of the description.
Rectangle {
    id: card
    property string title: ""
    property string description: ""
    property bool danger: false
    property string summary: ""
    property bool collapsible: false
    property string stateKey: title
    property bool expanded: !collapsible
    readonly property bool open: !collapsible || expanded
    default property alias rows: body.data

    Settings { id: cardStore; category: "settingsCards" }
    Component.onCompleted: {
        if (collapsible) {
            var v = cardStore.value(stateKey, false);
            expanded = v === true || v === "true";
        }
    }
    function toggle() {
        expanded = !expanded;
        cardStore.setValue(stateKey, expanded);
    }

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
        Item {
            Layout.fillWidth: true
            implicitHeight: head.implicitHeight + 32
            // Tinted header band so each card's title stands out from its
            // rows. Rounded on top to follow the card; squared below when
            // the rows show (filler rect), fully rounded when closed.
            readonly property color tint: card.danger ? Theme.danger : Theme.accent
            // Opaque blend, so the two band pieces don't double up where they overlap.
            readonly property color bandColor: Qt.tint(Theme.surface, Qt.rgba(tint.r, tint.g, tint.b, 0.16))
            Item {
                id: band
                anchors.fill: parent
                anchors.margins: 1
                anchors.bottomMargin: card.open ? 0 : 1
                Rectangle {
                    anchors.fill: parent
                    radius: Theme.cardRadius - 1
                    color: parent.parent.bandColor
                }
                Rectangle {
                    visible: card.open
                    anchors.left: parent.left; anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: Theme.cardRadius
                    color: parent.parent.bandColor
                }
                // Accent stripe down the left edge.
                Rectangle {
                    x: 0; y: 6
                    width: 3; height: parent.height - 12
                    radius: 1.5
                    color: parent.parent.tint
                }
                Rectangle {
                    anchors.fill: parent
                    radius: Theme.cardRadius - 1
                    color: Theme.text
                    opacity: headMouse.containsMouse ? 0.05 : 0
                }
            }

            ColumnLayout {
                id: head
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: 20
                anchors.rightMargin: card.collapsible ? 48 : 20
                anchors.topMargin: 18
                spacing: 4
                Text {
                    text: card.title
                    color: card.danger ? Theme.dangerText : Theme.text
                    font.pixelSize: 16
                    font.weight: Font.Bold
                }
                Text {
                    readonly property string shown: !card.open && card.summary.length > 0
                                                    ? card.summary : card.description
                    visible: shown.length > 0
                    Layout.fillWidth: true
                    text: shown
                    color: Theme.textMuted
                    font.pixelSize: 13
                    wrapMode: Text.WordWrap
                }
            }
            // Chevron: two bars, pointing down when closed, up when open.
            Item {
                visible: card.collapsible
                width: 16; height: 16
                anchors.right: parent.right
                anchors.rightMargin: 20
                anchors.verticalCenter: parent.verticalCenter
                rotation: card.open ? 180 : 0
                Behavior on rotation { NumberAnimation { duration: 120 } }
                Rectangle { width: 9; height: 2; radius: 1; color: Theme.textMuted
                    x: -1; y: 9; rotation: 40; transformOrigin: Item.Right }
                Rectangle { width: 9; height: 2; radius: 1; color: Theme.textMuted
                    x: 8; y: 9; rotation: -40; transformOrigin: Item.Left }
            }
            MouseArea {
                id: headMouse
                anchors.fill: parent
                enabled: card.collapsible
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: card.toggle()
            }
        }
        ColumnLayout {
            id: body
            visible: card.open
            Layout.fillWidth: true
            // Indent the rows under the header so the card reads as its
            // own area rather than one long list.
            Layout.leftMargin: 16
            Layout.bottomMargin: 4
            spacing: 0
        }
    }
}
