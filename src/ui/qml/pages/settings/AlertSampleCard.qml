import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The sample image cropped around its target (centred on it and kept inside
// the image, the whole image when that window doesn't fit), the target
// outlined, the device name on a gradient at the bottom, a badge with the
// type icon (here: its label) and "?" while unmarked, a retry icon when the
// image failed, and a check box in selection mode.
Rectangle {
    id: card
    property var sample: ({})
    property string imageUrl: ""      // "" loading, "error" failed, else a file URL
    property string typeLabel: ""
    property var selected: undefined  // undefined: not selecting
    signal pressed()
    signal retry()

    radius: 6
    color: Theme.surfaceAlt
    clip: true

    readonly property bool failed: card.imageUrl === "error" || img.status === Image.Error
    readonly property bool ready: img.status === Image.Ready && img.sourceSize.width > 0
    // The visible window of the image, in image pixels.
    readonly property rect win: {
        var iw = img.sourceSize.width, ih = img.sourceSize.height;
        if (!(iw > 0 && ih > 0)) return Qt.rect(0, 0, 1, 1);
        var w = Qt.rect(0, 0, iw, ih);
        var s = card.sample || {};
        if (isFinite(s.x) && isFinite(s.y) && s.w > 0 && s.h > 0) {
            function cl(v) { return Math.max(0, Math.min(1, v)); }
            var x0 = cl(s.x) * iw, y0 = cl(s.y) * ih, x1 = cl(s.x + s.w) * iw, y1 = cl(s.y + s.h) * ih;
            var cw = Math.max(1.5 * (x1 - x0), 1.5 * (y1 - y0) * 16 / 9, 160), ch = 9 * cw / 16;
            if (x1 > x0 && y1 > y0 && cw <= iw && ch <= ih)
                w = Qt.rect(Math.max(0, Math.min((x0 + x1 - cw) / 2, iw - cw)),
                            Math.max(0, Math.min((y0 + y1 - ch) / 2, ih - ch)), cw, ch);
        }
        return w;
    }
    readonly property real scale_: card.ready ? Math.min(card.width / card.win.width, card.height / card.win.height) : 1

    Image {
        id: img
        source: card.imageUrl !== "" && card.imageUrl !== "error" ? card.imageUrl : ""
        asynchronous: true
        cache: false
        visible: card.ready
        width: sourceSize.width * card.scale_
        height: sourceSize.height * card.scale_
        x: (card.width - card.win.width * card.scale_) / 2 - card.win.x * card.scale_
        y: (card.height - card.win.height * card.scale_) / 2 - card.win.y * card.scale_
    }
    Rectangle {
        readonly property var s: card.sample || {}
        readonly property real x0: Math.max(0, Math.min(1, s.x || 0))
        readonly property real y0: Math.max(0, Math.min(1, s.y || 0))
        readonly property real x1: Math.max(0, Math.min(1, (s.x || 0) + (s.w || 0)))
        readonly property real y1: Math.max(0, Math.min(1, (s.y || 0) + (s.h || 0)))
        visible: card.ready && x1 > x0 && y1 > y0
        x: img.x + x0 * img.width
        y: img.y + y0 * img.height
        width: (x1 - x0) * img.width
        height: (y1 - y0) * img.height
        color: "transparent"
        border.color: "#ffb020"
        border.width: 2
    }
    BusyIndicator {
        anchors.centerIn: parent
        running: !card.ready && !card.failed
        visible: running
        width: 32; height: 32
    }
    ToolButton {
        anchors.centerIn: parent
        visible: card.failed
        text: "↻"
        ToolTip.visible: hovered
        ToolTip.text: qsTr("Retry")
        onClicked: card.retry()
    }
    Rectangle {
        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
        height: 26
        gradient: Gradient {
            GradientStop { position: 0; color: "transparent" }
            GradientStop { position: 1; color: "#b0000000" }
        }
        Text {
            anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 6
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            text: card.sample.deviceName || ""
            color: "white"
            font.pixelSize: 11
        }
    }
    Rectangle {
        anchors.top: parent.top; anchors.right: parent.right; anchors.margins: 4
        radius: 4
        color: "#a0000000"
        width: badgeRow.implicitWidth + 8
        height: badgeRow.implicitHeight + 4
        Row {
            id: badgeRow
            anchors.centerIn: parent
            spacing: 4
            Text { text: card.typeLabel; color: "white"; font.pixelSize: 11 }
            Rectangle {
                visible: card.sample.status === "unmarked"
                width: 14; height: 14; radius: 7
                color: "#ff8a00"
                Text { anchors.centerIn: parent; text: "?"; color: "white"; font.pixelSize: 10; font.bold: true }
            }
        }
    }
    AppCheckBox {
        visible: card.selected !== undefined
        anchors.top: parent.top; anchors.left: parent.left
        checked: card.selected === true
        enabled: false
    }
    MouseArea {
        anchors.fill: parent
        z: -1
        onClicked: card.pressed()
    }
}
