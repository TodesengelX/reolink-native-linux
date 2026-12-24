import QtQuick
import QtQuick.Layouts
import ReolinkApp

// One settings row: label and an optional hint on the left, the control on
// the right. Put the control(s) as children. Draws the divider above itself.
Item {
    id: item
    property string label: ""
    property string hint: ""
    property bool hintIsWarning: false
    property string tag: ""   // a small chip after the label, e.g. "This computer"
    property color tagColor: Theme.scopeApp
    property bool tagStrong: false // brighter fill, for status chips (On / Off)
    property int controlWidth: 0
    default property alias control: ctl.data

    Layout.fillWidth: true
    implicitHeight: row.implicitHeight + 28

    Rectangle { width: parent.width; height: 1; color: Theme.divider }

    RowLayout {
        id: row
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 20
        anchors.rightMargin: 20
        spacing: 24
        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 160
            spacing: 3
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text {
                    Layout.maximumWidth: implicitWidth + 1
                    Layout.fillWidth: true
                    text: item.label
                    color: Theme.text
                    font.pixelSize: 14
                    font.weight: Font.Medium
                    wrapMode: Text.WordWrap
                }
                Rectangle {
                    visible: item.tag.length > 0
                    implicitWidth: tagText.implicitWidth + 14
                    implicitHeight: item.tagStrong ? 22 : 20
                    radius: implicitHeight / 2
                    color: Qt.rgba(item.tagColor.r, item.tagColor.g, item.tagColor.b, item.tagStrong ? 0.85 : 0.14)
                    border.color: Qt.rgba(item.tagColor.r, item.tagColor.g, item.tagColor.b, item.tagStrong ? 1 : 0.4)
                    Text { id: tagText; anchors.centerIn: parent; text: item.tag
                           color: item.tagStrong ? "white" : item.tagColor
                           font.pixelSize: item.tagStrong ? 12 : 11; font.weight: item.tagStrong ? Font.Bold : Font.DemiBold }
                }
                Item { Layout.fillWidth: true }
            }
            Text {
                visible: item.hint.length > 0
                Layout.fillWidth: true
                text: item.hint
                color: item.hintIsWarning ? Theme.scopeNvr : Theme.textMuted
                font.pixelSize: 13
                lineHeight: 1.15
                wrapMode: Text.WordWrap
            }
        }
        // Natural width (a switch, a button) unless the row asks for a fixed
        // width (sliders and dropdowns line up at 300 px).
        RowLayout {
            id: ctl
            Layout.fillWidth: false // a nested layout stretches by default
            Layout.preferredWidth: item.controlWidth > 0 ? item.controlWidth : -1
            Layout.maximumWidth: item.controlWidth > 0 ? item.controlWidth : Number.POSITIVE_INFINITY
            Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
            spacing: 12
        }
    }
}
