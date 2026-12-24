import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Zoom by multiples: "Zoom", "Quick Zoom" with the smallest, middle and
// largest multiple, and a scale ruler that snaps to a multiple and commits on
// release. Values and labels come from Devices.ptzZoomMultipleLoad (cmd 812);
// a commit sends cmd 813 unless the value is already shown.
ColumnLayout {
    id: zm
    property int deviceRow: -1
    property int lens: -1
    property var values: []       // [{ value, label, showLabel }]
    property var quick: []        // [{ value, label }]
    property real current: 0 // The value shown
    property int previewIndex: -1 // while dragging
    property bool loaded: false
    spacing: 6

    function load() {
        if (visible && deviceRow >= 0)
            Devices.ptzZoomMultipleLoad(deviceRow, lens);
    }
    onVisibleChanged: load()
    onLensChanged: load()
    onDeviceRowChanged: load()
    Component.onCompleted: load()

    function same(a, b) { return Math.abs(a - b) < 1e-4; }
    function nearestIndex(v) {
        var best = -1;
        for (var i = 0; i < values.length; ++i)
            if (best < 0 || Math.abs(values[i].value - v) < Math.abs(values[best].value - v))
                best = i;
        return best;
    }
    readonly property int currentIndex: nearestIndex(current)
    readonly property int shownIndex: previewIndex >= 0 ? previewIndex : currentIndex
    readonly property real shownValue: shownIndex >= 0 ? values[shownIndex].value : current
    function label(v) {
        var i = nearestIndex(v);
        return (i >= 0 && same(values[i].value, v) ? values[i].label : (Math.round(v * 100) / 100)) + "x";
    }
    // Nothing to send for the shown value.
    function commit(v) {
        previewIndex = -1;
        if (same(v, current))
            return;
        current = v;
        Devices.ptzZoomMultipleSet(deviceRow, lens, v);
    }

    Connections {
        target: Devices
        function onPtzZoomMultipleLoaded(row, state) {
            if (row !== zm.deviceRow)
                return;
            zm.loaded = state.ok === true;
            if (!zm.loaded)
                return;
            zm.values = state.values;
            zm.quick = state.quick;
            zm.current = state.current;
            zm.previewIndex = -1;
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Text { text: qsTr("Zoom"); color: Theme.text; font.pixelSize: 12; font.bold: true }
        Item { Layout.fillWidth: true }
        Text {
            text: zm.loaded && zm.values.length > 0 ? zm.label(zm.shownValue) : "—"
            color: Theme.textMuted
            font.pixelSize: 11
            font.family: "monospace"
        }
    }

    Text {
        visible: zm.loaded && zm.quick.length > 0
        text: qsTr("Quick Zoom")
        color: Theme.textMuted
        font.pixelSize: 11
    }
    RowLayout {
        visible: zm.loaded && zm.quick.length > 0
        Layout.fillWidth: true
        spacing: 6
        Repeater {
            model: zm.quick
            delegate: Rectangle {
                required property var modelData
                readonly property bool selected: zm.same(modelData.value, zm.shownValue)
                Layout.fillWidth: true
                implicitHeight: 26
                radius: 13
                color: selected ? Theme.accentDim : (qzHover.hovered ? Theme.navActive : Theme.surfaceAlt)
                border.color: selected ? Theme.accent : Theme.border
                Text {
                    anchors.centerIn: parent
                    text: modelData.label + "x"
                    color: Theme.text
                    font.pixelSize: 12
                }
                HoverHandler { id: qzHover; cursorShape: Qt.PointingHandCursor }
                TapHandler { onTapped: zm.commit(modelData.value) }
            }
        }
    }

    // The scale ruler: a tick per multiple, scrolled so the shown value sits
    // under the centre indicator. Drag or wheel to pick; release commits.
    Item {
        id: ruler
        visible: zm.loaded && zm.values.length > 0
        Layout.fillWidth: true
        implicitHeight: 58
        clip: true
        readonly property real gap: 14
        property real dragStart: 0
        property real dragOffset: 0
        readonly property real offset: (zm.shownIndex >= 0 ? zm.shownIndex : 0) * gap

        Repeater {
            model: zm.values
            delegate: Item {
                required property var modelData
                required property int index
                x: ruler.width / 2 + index * ruler.gap - (dragHandler.active ? ruler.dragOffset : ruler.offset)
                y: 18
                width: 1
                height: parent.height - 18
                Rectangle {
                    x: -1
                    width: 2
                    height: modelData.showLabel ? 20 : 12
                    radius: 1
                    color: Theme.textSoft
                    opacity: Math.abs(index - zm.shownIndex) > 0 ? 0.55 : 1
                }
                Text {
                    visible: modelData.showLabel
                    y: 24
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: modelData.label
                    color: Theme.textMuted
                    font.pixelSize: 10
                }
            }
        }
        // Centre indicator: a small triangle over a bar.
        Canvas {
            x: ruler.width / 2 - 5
            y: 4
            width: 10
            height: 8
            onPaint: {
                var c = getContext("2d");
                c.reset();
                c.fillStyle = Theme.accent;
                c.beginPath(); c.moveTo(0, 0); c.lineTo(10, 0); c.lineTo(5, 7); c.closePath(); c.fill();
            }
        }
        Rectangle { x: ruler.width / 2 - 1.5; y: 14; width: 3; height: 26; radius: 1.5; color: Theme.accent }

        function indexAt(off) {
            return Math.max(0, Math.min(zm.values.length - 1, Math.round(off / gap)));
        }
        DragHandler {
            id: dragHandler
            target: null
            xAxis.enabled: true
            yAxis.enabled: false
            onActiveChanged: {
                if (active) {
                    ruler.dragStart = ruler.offset;
                    ruler.dragOffset = ruler.offset;
                } else {
                    zm.commit(zm.values[ruler.indexAt(ruler.dragOffset)].value);
                }
            }
            onTranslationChanged: if (active) {
                var maxOff = (zm.values.length - 1) * ruler.gap;
                ruler.dragOffset = Math.max(0, Math.min(maxOff, ruler.dragStart - translation.x));
                zm.previewIndex = ruler.indexAt(ruler.dragOffset);
            }
        }
        TapHandler {
            onTapped: function (ev) {
                var off = ruler.offset + (ev.position.x - ruler.width / 2);
                zm.commit(zm.values[ruler.indexAt(off)].value);
            }
        }
        WheelHandler {
            onWheel: function (ev) {
                var step = ev.angleDelta.y > 0 || ev.angleDelta.x > 0 ? 1 : -1;
                var i = Math.max(0, Math.min(zm.values.length - 1, zm.currentIndex + step));
                zm.commit(zm.values[i].value);
            }
        }
    }
}
