import QtQuick
import QtQuick.Layouts
import ReolinkApp
import "AiSummary.js" as AS

// AlarmTypeSummaryCard: the total ("times" / "Total Events"), then one row
// per type (name, its feature tags, count), sorted by count then name; 5 rows
// until "View More" ("Collapse" folds them again). A row with 0 is disabled;
// the chevron shows when the page can open the type.
Rectangle {
    id: card
    property var rows: []                 // AS.summarize(...)
    property var chevronFor: function (row) { return true; }
    signal itemPressed(var row)
    property bool expanded: false

    readonly property int total: {
        var n = 0;
        for (var i = 0; i < rows.length; i++) n += rows[i].count;
        return n;
    }
    readonly property var visibleRows: expanded ? rows : rows.slice(0, AS.MAX_VISIBLE_TYPES)

    implicitHeight: col.implicitHeight + 24
    radius: Theme.cardRadius
    color: Theme.surface
    border.color: Theme.border

    ColumnLayout {
        id: col
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 12
        spacing: 4
        RowLayout {
            spacing: 7
            Text { text: card.total; color: Theme.text; font.pixelSize: 28 }
            Text { text: qsTr("times"); color: Theme.textMuted; font.pixelSize: 13
                   Layout.alignment: Qt.AlignBottom; bottomPadding: 5 }
        }
        Text { text: qsTr("Total Events"); color: Theme.textMuted; font.pixelSize: 12 }
        Item { implicitHeight: 6 }
        Repeater {
            model: card.visibleRows
            delegate: Rectangle {
                id: rowItem
                required property var modelData
                readonly property bool enabledRow: modelData.count > 0
                readonly property bool chevron: enabledRow && card.chevronFor(modelData)
                Layout.fillWidth: true
                implicitHeight: rowCol.implicitHeight + 16
                radius: Theme.radius
                color: rowHover.hovered && enabledRow ? Theme.surfaceAlt : "transparent"
                RowLayout {
                    id: rowLine
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 8
                    ColumnLayout {
                        id: rowCol
                        Layout.fillWidth: true
                        spacing: 4
                        Text { text: rowItem.modelData.name; color: Theme.text; font.pixelSize: 13 }
                        Flow {
                            Layout.fillWidth: true
                            visible: rowItem.modelData.labels.length > 0
                            spacing: 4
                            Repeater {
                                model: rowItem.modelData.labels.slice(0, 3)
                                Rectangle {
                                    required property var modelData
                                    implicitWidth: tagText.implicitWidth + 12
                                    implicitHeight: 18
                                    radius: 9
                                    color: Theme.surfaceAlt
                                    Text { id: tagText; anchors.centerIn: parent
                                           text: parent.modelData.text + " " + parent.modelData.count
                                           color: Theme.textSoft; font.pixelSize: 10 }
                                }
                            }
                            Text {
                                visible: rowItem.modelData.labels.length > 3
                                text: "+" + (rowItem.modelData.labels.length - 3)
                                color: Theme.textMuted; font.pixelSize: 10
                            }
                        }
                    }
                    Text { text: rowItem.modelData.count; color: Theme.text; font.pixelSize: 14 }
                    Text { text: "›"; color: Theme.textMuted; font.pixelSize: 16; opacity: rowItem.chevron ? 1 : 0 }
                }
                HoverHandler { id: rowHover }
                TapHandler { enabled: rowItem.enabledRow; onTapped: card.itemPressed(rowItem.modelData) }
            }
        }
        Text {
            visible: card.rows.length > AS.MAX_VISIBLE_TYPES
            Layout.alignment: Qt.AlignHCenter
            topPadding: 4
            text: card.expanded ? qsTr("Collapse") + " ▴" : qsTr("View More") + " ▾"
            color: Theme.accent
            font.pixelSize: 12
            TapHandler { onTapped: card.expanded = !card.expanded }
        }
    }
}
