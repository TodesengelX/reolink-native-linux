import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import "AiSummary.js" as AS

// AiSummaryTypeDetail: "Events Over the Last 7 Days" (the type, its sum, bars
// per day) and/or "Feature Tag Statistics": a donut of the slices > 0 by
// value, the top 10 drawn with "Total" + the sum of every slice in the
// middle, a "Top 10" legend, the rest listed under "Others".
Flickable {
    id: detail
    property var dlg: null
    property string barType: ""
    property var bars: []
    property var slices: []
    property bool showPie: false
    readonly property string pageTitle: "" // Header: i18n empty, no title

    readonly property int barSum: {
        var n = 0;
        for (var i = 0; i < bars.length; i++) n += bars[i].y;
        return n;
    }
    readonly property int pieSum: {
        var n = 0;
        for (var i = 0; i < slices.length; i++) n += slices[i].value;
        return n;
    }
    readonly property var sorted: slices.filter(function (s) { return s.value > 0; })
                                        .sort(function (a, b) { return b.value - a.value; })
    readonly property var topSlices: sorted.slice(0, AS.PIE_MAX_SLICES)
    readonly property var restSlices: sorted.slice(AS.PIE_MAX_SLICES)

    contentHeight: col.implicitHeight
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: ScrollBar {}

    ColumnLayout {
        id: col
        width: parent.width
        spacing: 12
        Text { visible: detail.barType !== ""; text: qsTr("Events Over the Last 7 Days")
               color: Theme.text; font.pixelSize: 14; font.bold: true }
        Rectangle {
            visible: detail.barType !== ""
            Layout.fillWidth: true
            implicitHeight: barCol.implicitHeight + 24
            radius: Theme.cardRadius; color: Theme.surface; border.color: Theme.border
            ColumnLayout {
                id: barCol
                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                anchors.margins: 12
                spacing: 10
                RowLayout {
                    Text { Layout.fillWidth: true; text: AS.typeName(detail.barType); color: Theme.text; font.pixelSize: 13 }
                    Text { text: detail.barSum; color: Theme.text; font.pixelSize: 18 }
                }
                SummaryBarChart { Layout.fillWidth: true; points: detail.bars }
            }
        }
        Text { visible: detail.showPie; text: qsTr("Feature Tag Statistics")
               color: Theme.text; font.pixelSize: 14; font.bold: true; topPadding: 6 }
        Rectangle {
            visible: detail.showPie
            Layout.fillWidth: true
            implicitHeight: pieCol.implicitHeight + 24
            radius: Theme.cardRadius; color: Theme.surface; border.color: Theme.border
            ColumnLayout {
                id: pieCol
                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                anchors.margins: 12
                spacing: 12
                Text {
                    visible: detail.topSlices.length === 0 || detail.pieSum <= 0
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: qsTr("Nothing yet on what people wore or carried (clothing, backpacks, hats).")
                    color: Theme.textMuted; font.pixelSize: 12
                }
                SummaryPieChart {
                    visible: detail.topSlices.length > 0 && detail.pieSum > 0
                    Layout.alignment: Qt.AlignHCenter
                    slices: detail.topSlices
                    centerTitle: qsTr("Total")
                    centerValue: detail.pieSum
                }
                Text { visible: detail.topSlices.length > 0 && detail.pieSum > 0
                       // `${t} ${10}`, en "Top " -> "Top 10"
                       text: qsTr("Top ") + " " + AS.PIE_MAX_SLICES; color: Theme.textMuted; font.pixelSize: 12 }
                Flow {
                    visible: detail.topSlices.length > 0 && detail.pieSum > 0
                    Layout.fillWidth: true
                    spacing: 12
                    Repeater {
                        model: detail.topSlices
                        Row {
                            required property var modelData
                            spacing: 6
                            Rectangle { width: 10; height: 10; radius: 5; color: parent.modelData.color
                                        anchors.verticalCenter: parent.verticalCenter }
                            Text { text: parent.modelData.label + "  " + parent.modelData.value
                                   color: Theme.textSoft; font.pixelSize: 12 }
                        }
                    }
                }
                Rectangle { visible: detail.restSlices.length > 0; Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }
                Text { visible: detail.restSlices.length > 0; text: qsTr("Others"); color: Theme.textMuted; font.pixelSize: 12 }
                Repeater {
                    model: detail.restSlices
                    RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        Text { Layout.fillWidth: true; text: parent.modelData.label; elide: Text.ElideRight
                               color: Theme.textSoft; font.pixelSize: 12 }
                        Text { text: parent.modelData.value; color: Theme.text; font.pixelSize: 12 }
                    }
                }
            }
        }
    }
}
