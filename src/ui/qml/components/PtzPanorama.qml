import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Shown above the PTZ controls when the lens supports it.
//   - no stored panorama: the "Tap to generate a panoramic view" entry starts
//     one.
//   - a stored panorama: its strip, 80 px high, which scrolls sideways when
//     much wider than the panel; a tap there turns the camera to that spot
//     (setLocation) and marks it; "Update" asks "Update panorama?" and
//     generates a new one.
ColumnLayout {
    id: pano
    property int deviceRow: -1
    property int lens: -1
    property bool previewReady: true
    property var result: ({})        // Devices.panoramaResult
    property bool celebrate: false   // the success animation after a completion

    readonly property bool generated: result !== null && result.imagePath !== undefined && result.imagePath !== ""
    property bool confirmUpdate: false
    spacing: 6

    // A click within 500 ms of the view's last accepted one is dropped.
    property double entryClickAt: -601
    property double updateClickAt: -601
    function clickEnable(which) {
        const now = Date.now();
        if (now - pano[which] < 500)
            return false;
        pano[which] = now;
        return true;
    }
    // A new picture starts at scroll 0; only a changed result arrives here.
    readonly property string resultKey: generated
        ? result.imagePath + "|" + result.width + "|" + result.height : ""
    onResultKeyChanged: view.scrollOffset = 0

    function start() {
        // A refusal comes back as panoramaStitchControlDone(start, false) ->
        // "Operation failed.".
        confirmUpdate = false;
        Devices.panoramaStitchStart(deviceRow, lens, previewReady);
    }

    // The entry
    Rectangle {
        visible: !pano.generated
        Layout.fillWidth: true
        implicitHeight: 48
        radius: 10
        color: entryHover.hovered ? Theme.surfaceAlt : Theme.surface
        border.color: Theme.border
        Row {
            anchors.centerIn: parent
            spacing: 8
            Text {
                text: "◫"
                color: Theme.accent
                font.pixelSize: 18
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                textFormat: Text.StyledText
                text: qsTr("%1 to generate a panoramic view")
                      .arg("<font color=\"" + Theme.accent + "\">" + qsTr("Tap") + "</font>")
                color: Theme.text
                font.pixelSize: 13
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        HoverHandler { id: entryHover; cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: if (pano.clickEnable("entryClickAt")) pano.start() }
    }

    // ---- Generated: the thumbnail ----
    Rectangle {
        id: view
        visible: pano.generated
        Layout.fillWidth: true
        implicitHeight: 80
        radius: 12
        color: Theme.paneBackground
        clip: true
        readonly property var lay: pano.generated
            ? Devices.panoramaDisplayLayout(width, height, pano.result.width, pano.result.height)
            : ({ valid: false })
        property real scrollOffset: 0
        onLayChanged: scrollOffset = Math.max(0, Math.min(scrollOffset, lay.valid ? lay.maxScroll : 0))
        readonly property bool busyAnim: sweep.running || finish.running

        Image {
            id: img
            visible: view.lay.valid === true
            x: (view.lay.baseLeft || 0) - view.scrollOffset
            y: view.lay.baseTop || 0
            width: view.lay.displayWidth || 0
            height: view.lay.displayHeight || 0
            fillMode: Image.Stretch
            asynchronous: true
            cache: false
            sourceSize.height: 240
            source: pano.generated ? "file://" + pano.result.imagePath : ""
        }

        // Success: a light sweep, then a check; no touch at all until they're
        // done.
        Rectangle {
            id: sweepBar
            visible: sweep.running
            width: 60
            height: view.height
            opacity: 0.5
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: "transparent" }
                GradientStop { position: 0.5; color: "white" }
                GradientStop { position: 1; color: "transparent" }
            }
            NumberAnimation on x {
                id: sweep
                running: false
                from: -60
                to: view.width
                duration: 900
                onFinished: finish.restart()
            }
        }
        Text {
            id: check
            anchors.centerIn: parent
            text: "✓"
            color: "white"
            font.pixelSize: 40
            opacity: 0
            SequentialAnimation {
                id: finish
                NumberAnimation { target: check; property: "opacity"; from: 0; to: 1; duration: 250 }
                PauseAnimation { duration: 500 }
                NumberAnimation { target: check; property: "opacity"; to: 0; duration: 250 }
            }
        }
        Connections {
            target: pano
            function onCelebrateChanged() {
                if (pano.celebrate) {
                    sweep.restart();
                    pano.celebrate = false;
                }
            }
        }

        // The tapped spot (22 dp, played once).
        Rectangle {
            id: marker
            width: 22
            height: 22
            radius: 11
            color: "transparent"
            border.color: Theme.accent
            border.width: 3
            opacity: 0
            SequentialAnimation {
                id: markerAnim
                NumberAnimation { target: marker; property: "opacity"; from: 1; to: 1; duration: 600 }
                NumberAnimation { target: marker; property: "opacity"; to: 0; duration: 300 }
            }
        }

        // The scroll bar: a 72 x 6 track 2 px from the bottom, a 50 px thumb.
        Rectangle {
            visible: view.lay.scrollable === true
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 2
            width: 72
            height: 6
            radius: 3
            color: "#0f000000"
            Rectangle {
                x: 1 + Math.max(0, 72 - 2 - 50)
                   * (view.lay.maxScroll > 0 ? Math.max(0, Math.min(1, view.scrollOffset / view.lay.maxScroll)) : 0)
                y: 1
                width: 50
                height: 4
                radius: 2
                color: "white"
            }
        }

        MouseArea {
            anchors.fill: parent
            // Every touch, the drag too, is ignored while the success
            // animation plays.
            enabled: !view.busyAnim
            cursorShape: Qt.PointingHandCursor
            property real downX: 0
            property real downY: 0
            property real lastX: 0
            property bool dragging: false
            onPressed: (m) => { downX = m.x; downY = m.y; lastX = m.x; dragging = false; }
            onPositionChanged: (m) => {
                if (!view.lay.scrollable)
                    return;
                const dx = m.x - downX;
                if (!dragging && Math.abs(dx) > 10 && Math.abs(dx) > Math.abs(m.y - downY))
                    dragging = true;
                if (dragging)
                    view.scrollOffset = Math.max(0, Math.min(view.lay.maxScroll, view.scrollOffset + (lastX - m.x)));
                lastX = m.x;
            }
            onReleased: (m) => {
                if (dragging)
                    return;
                // Only inside the picture.
                const left = img.x, top = img.y;
                const right = Math.min(view.width, left + img.width), bottom = Math.min(view.height, top + img.height);
                if (m.x < Math.max(0, left) || m.x > right || m.y < Math.max(0, top) || m.y > bottom)
                    return;
                const box = Devices.panoramaTapLocation(pano.deviceRow, pano.lens, m.x - left, m.y - top,
                                                        img.width, img.height);
                if (box.width === undefined)
                    return;
                // Centred on the tap, kept inside.
                marker.x = Math.max(Math.max(0, left), Math.min(m.x - 11, right - 22));
                marker.y = Math.max(Math.max(0, top), Math.min(m.y - 11, bottom - 22));
                markerAnim.restart();
            }
        }
    }

    RowLayout {
        visible: pano.generated && !pano.confirmUpdate
        Layout.alignment: Qt.AlignRight
        spacing: 4
        Text { text: "↻"; color: Theme.accent; font.pixelSize: 14 }
        Text { text: qsTr("Update"); color: Theme.accent; font.pixelSize: 13 }
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: if (pano.clickEnable("updateClickAt")) pano.confirmUpdate = true }
    }
    ColumnLayout {
        visible: pano.generated && pano.confirmUpdate
        Layout.fillWidth: true
        spacing: 6
        Text {
            Layout.fillWidth: true
            text: qsTr("Update panorama?")
            color: Theme.text
            font.pixelSize: 12
            font.bold: true
            wrapMode: Text.WordWrap
        }
        Row {
            spacing: 6
            ActionButton { text: qsTr("Cancel"); onClicked: pano.confirmUpdate = false }
            ActionButton { text: qsTr("Refresh"); primary: true; onClicked: pano.start() }
        }
    }
}
