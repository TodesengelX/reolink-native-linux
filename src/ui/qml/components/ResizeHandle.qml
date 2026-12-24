import QtQuick

// The grab handle every box and shape editor uses (object size boxes, Smart
// AI lines and zones): a 20 px square with a 6 px wider grab area that keeps
// the press (no other handler steals the drag), reporting the drag as offsets
// in `area` coordinates from where the press started, so a handle that moves
// under the cursor keeps tracking it. Right-click reports separately.
Rectangle {
    id: handle
    property Item area: parent
    property alias cursorShape: ma.cursorShape
    property bool active: true
    signal started()
    signal moved(real dx, real dy)
    signal finished()
    signal rightClicked()

    width: 20; height: 20; radius: 4
    z: 1

    MouseArea {
        id: ma
        anchors.fill: parent
        anchors.margins: -6   // easier to grab
        enabled: handle.active
        preventStealing: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        property point start
        onPressed: (m) => {
            if (m.button !== Qt.LeftButton) return;
            start = mapToItem(handle.area, m.x, m.y);
            handle.started();
        }
        onPositionChanged: (m) => {
            if (!(m.buttons & Qt.LeftButton)) return;
            var p = mapToItem(handle.area, m.x, m.y);
            handle.moved(p.x - start.x, p.y - start.y);
        }
        onReleased: (m) => { if (m.button === Qt.LeftButton) handle.finished(); }
        onClicked: (m) => { if (m.button === Qt.RightButton) handle.rightClicked(); }
    }
}
