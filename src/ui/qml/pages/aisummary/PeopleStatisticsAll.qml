import QtQuick
import QtQuick.Controls
import ReolinkApp

// PeopleStatisticsAll: every people cluster of the day.
Flickable {
    id: all
    required property var dlg
    property var people: []
    property string date: ""
    readonly property string pageTitle: qsTr("People Detected (Grouped by Appearance)")

    contentHeight: grid.implicitHeight
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: ScrollBar {}
    PeopleGrid {
        id: grid
        width: parent.width
        people: all.people
        images: all.dlg.images
        failed: all.dlg.imageFailed
        onPersonPressed: (e) => all.dlg.openPerson(e, all.date)
    }
}
