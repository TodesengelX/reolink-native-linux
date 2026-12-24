import QtQuick
import ReolinkApp

// A fisheye picture redrawn as one of the views in dewarp.frag. The part
// sourceRect of sourceItem is the picture, without black bars.
//
// expandType picks the view: 1 whole picture of a ceiling camera, 2 of a
// wall camera, 3 of a camera looking up; 4 drum, 5 four tiles, 6 and 7 two
// half panoramas (camera above / below), 8 straightened, 9 dome.
//
// While `interactive`, dragging moves the picture with the pointer and the
// wheel zooms; a double click always goes back to the start.
Item {
    id: root
    property Item sourceItem: null
    property rect sourceRect: Qt.rect(0, 0, 0, 0)
    property size frameSize: Qt.size(0, 0) // the decoded picture
    property int expandType: 1
    property bool interactive: false

    // Where a view looks, in degrees, and how close. `turn` goes around the
    // lens axis, or sideways for a wall camera; the drum's `open` is 0 for a
    // closed drum and 1 for a flat strip; x and y move the straightened view.
    readonly property bool tiled: expandType === 5
    readonly property var startLooks: tiled
        ? [0, 1, 2, 3].map(function(i) { return look({ "tilt": 60, "turn": 90 * i }); }) : [look({})]
    property var looks: startLooks
    readonly property bool transformed: JSON.stringify(looks) !== JSON.stringify(startLooks)

    function look(values) {
        return Object.assign({ "tilt": 0, "turn": 0, "zoom": 1, "open": 0, "x": 0, "y": 0 }, values);
    }
    function recover() { looks = startLooks; }
    onExpandTypeChanged: recover()

    // How far each view may tilt.
    readonly property var tiltRange: ({ 1: [0, 90], 2: [-40, 40], 3: [-90, 0], 5: [0, 90], 9: [-180, 180] })
    function within(v, low, high) { return Math.max(low, Math.min(high, v)); }

    function tileAt(x, y) { return tiled ? (x > width / 2 ? 1 : 0) + (y > height / 2 ? 2 : 0) : 0; }
    function change(tile, values) {
        var next = looks.slice();
        next[tile] = Object.assign({}, next[tile], values);
        looks = next;
    }

    function onDrag(dx, dy, downX, downY) {
        if (width <= 0 || height <= 0)
            return;
        var tile = tileAt(downX, downY), now = looks[tile];
        // A tile shows about 60 degrees from top to bottom, the others 180.
        var degrees = (tiled ? 120 : 180) / height / now.zoom;
        switch (expandType) {
        case 4:
            change(tile, { "turn": now.turn - dx * degrees * (1 - 0.8 * now.open),
                           "open": within(now.open - dy / height, 0, 1) });
            break;
        case 6: case 7:
            change(tile, { "turn": now.turn + dx * 180 / width * (expandType === 6 ? 1 : -1) });
            break;
        case 8:
            moveFlat(now.x - 2 * dx / width * flatShown(now.zoom).width,
                     now.y + 2 * dy / height * flatShown(now.zoom).height, now.zoom);
            break;
        default:
            // Tilted down, the far side of the ring is in view and turns the
            // other way.
            var limit = tiltRange[expandType];
            var turn = now.turn + dx * degrees * (expandType === 3 || now.tilt < 0 && expandType === 9 ? -1 : 1);
            change(tile, { "turn": expandType === 2 ? within(turn, -90, 90) : turn,
                           "tilt": within(now.tilt + dy * degrees, limit[0], limit[1]) });
        }
    }
    function onScaleChange(factor, x, y) {
        var tile = tileAt(x, y), now = looks[tile], zoom = within(now.zoom * factor, 1, 10);
        if (expandType === 8) {
            // What is under the pointer stays there.
            var before = flatShown(now.zoom), after = flatShown(zoom);
            var px = 2 * x / width - 1, py = 1 - 2 * y / height;
            moveFlat(now.x + px * (before.width - after.width), now.y + py * (before.height - after.height), zoom);
        } else if (expandType !== 4 && expandType !== 6 && expandType !== 7) {
            change(tile, { "zoom": zoom });
        }
    }

    // The straightened view runs from -1 to 1 both ways and is as wide as
    // the picture but only three quarters as high. This is half of what fits
    // in the item; more than 1 means empty bars.
    function flatShown(zoom) {
        var shape = frameSize.height > 0 ? frameSize.width / (0.75 * frameSize.height) : 4 / 3;
        var wider = height > 0 ? width / height / shape : 1;
        return Qt.size(Math.max(1, wider) / zoom, Math.max(1, 1 / wider) / zoom);
    }
    function moveFlat(x, y, zoom) {
        var shown = flatShown(zoom), roomX = Math.max(0, 1 - shown.width), roomY = Math.max(0, 1 - shown.height);
        change(0, { "x": within(x, -roomX, roomX), "y": within(y, -roomY, roomY), "zoom": zoom });
    }

    function radians(degrees) { return degrees * Math.PI / 180; }
    function lookVector(tile) {
        var l = looks[tile] || looks[0];
        return Qt.vector4d(radians(l.tilt), radians(l.turn), (tiled ? 0.25 : 1) / l.zoom, expandType === 2 ? 1 : 0);
    }
    function extraVector() {
        var l = looks[0];
        if (expandType === 4)
            return Qt.vector4d(1 - 0.9 * l.open, radians(l.turn), 0, 0);
        if (expandType === 8) {
            var shown = flatShown(l.zoom);
            return Qt.vector4d(l.x, l.y, shown.width, shown.height);
        }
        return Qt.vector4d(radians(l.turn), expandType === 6 ? 1 : 0, 0, 0);
    }

    ShaderEffectSource {
        id: capture
        sourceItem: root.sourceItem
        sourceRect: root.sourceRect
        textureSize: root.frameSize.width > 0 ? root.frameSize : Qt.size(root.sourceRect.width, root.sourceRect.height)
        live: root.visible
        hideSource: root.visible
        visible: false
    }

    ShaderEffect {
        anchors.fill: parent
        property variant source: capture
        property int view: root.expandType
        property size viewSize: Qt.size(width, height)
        property vector4d look0: root.lookVector(0)
        property vector4d look1: root.lookVector(1)
        property vector4d look2: root.lookVector(2)
        property vector4d look3: root.lookVector(3)
        property vector4d prm: root.extraVector()
        fragmentShader: "qrc:/qt/qml/ReolinkApp/shaders/dewarp.frag.qsb"
    }

    MouseArea {
        anchors.fill: parent
        enabled: root.interactive
        acceptedButtons: Qt.LeftButton
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        property point down
        property point last
        onPressed: (m) => { down = Qt.point(m.x, m.y); last = down; }
        onPositionChanged: (m) => {
            root.onDrag(m.x - last.x, m.y - last.y, down.x, down.y);
            last = Qt.point(m.x, m.y);
        }
        onDoubleClicked: root.recover()
        onWheel: (w) => root.onScaleChange(Math.pow(1.1, w.angleDelta.y / 120), w.x, w.y)
    }
    TapHandler {
        enabled: !root.interactive
        acceptedButtons: Qt.LeftButton
        onDoubleTapped: root.recover()
    }
}
