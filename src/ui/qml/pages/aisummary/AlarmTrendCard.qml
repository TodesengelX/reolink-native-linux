import QtQuick
import QtQuick.Layouts
import ReolinkApp
import "AiSummary.js" as AS

// AlarmTrendCard (weekly only): "Trends" with the week against the one
// before, then "Detections over Time" over the week's 7 days.
Rectangle {
    id: card
    property var currentWeek: []
    property var previousWeek: []
    property date start: new Date()
    property int dateFormat: 0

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
        spacing: 8
        Text { text: qsTr("Trends"); color: Theme.text; font.pixelSize: 14; font.bold: true }
        Text {
            Layout.fillWidth: true
            text: AS.trendText(card.currentWeek, card.previousWeek)
            color: Theme.textSoft
            font.pixelSize: 12
            wrapMode: Text.WordWrap
        }
        Text { text: qsTr("Detections over Time"); color: Theme.text; font.pixelSize: 13; topPadding: 6 }
        SummaryLineChart {
            Layout.fillWidth: true
            points: AS.trendLine(card.currentWeek, card.start, card.dateFormat)
        }
    }
}
