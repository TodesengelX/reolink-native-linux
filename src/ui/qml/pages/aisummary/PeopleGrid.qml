import QtQuick
import QtQuick.Layouts
import ReolinkApp
import "AiSummary.js" as AS

// The people clusters 4 to a row, each its target picture (a spinner until it
// is fetched, "No picture" once the dialog gave up on it) and "N time(s)" =
// the cluster's event count.
GridLayout {
    id: grid
    property var people: []          // sorted summary entries
    property var images: ({})        // "detailId|targetId" -> file URL
    property var failed: ({})        // "detailId|targetId" -> true when given up
    signal personPressed(var entry)
    columns: 4
    columnSpacing: 8
    rowSpacing: 8

    function targetOf(e) {
        var first = e.eventLogGroup.length ? e.eventLogGroup[0] : null;
        return first && first.trackInfo && first.trackInfo.targetId ? first.trackInfo.targetId : "";
    }

    Repeater {
        model: AS.sortPeople(grid.people)
        delegate: ColumnLayout {
            id: cell
            required property var modelData
            readonly property string key: modelData.detailId + "|" + grid.targetOf(modelData)
            readonly property string img: grid.images[key] || ""
            readonly property bool noPicture: img === "" && grid.failed[key] === true
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            spacing: 4
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: width * 4 / 3
                radius: Theme.radius
                color: Theme.surfaceAlt
                clip: true
                Image {
                    anchors.fill: parent
                    source: cell.img
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                    visible: cell.img !== ""
                }
                BusyIndicatorRing { anchors.centerIn: parent; visible: cell.img === "" && !cell.noPicture }
                Text {
                    anchors.centerIn: parent
                    width: parent.width - 8
                    visible: cell.noPicture
                    text: qsTr("No picture")
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    color: Theme.textMuted
                    font.pixelSize: 11
                }
                TapHandler { onTapped: grid.personPressed(cell.modelData) }
            }
            Text {
                Layout.alignment: Qt.AlignHCenter
                text: AS.timesText(cell.modelData.eventLogGroup.length)
                color: Theme.textSoft
                font.pixelSize: 12
            }
        }
    }
}
