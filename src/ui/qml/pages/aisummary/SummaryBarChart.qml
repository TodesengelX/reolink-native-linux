import QtQuick
import ReolinkApp

// A plain bar chart: data [{x, y}], the largest value on top, the x labels
// under the bars. Our own drawing.
Item {
    id: chart
    property var points: []
    property color barColor: Theme.accent
    implicitHeight: 180

    readonly property real maxY: {
        var m = 0;
        for (var i = 0; i < points.length; i++) m = Math.max(m, Number(points[i].y) || 0);
        return m;
    }
    onPointsChanged: canvas.requestPaint()
    onWidthChanged: canvas.requestPaint()

    Text {
        id: topLabel
        text: chart.maxY
        color: Theme.textMuted
        font.pixelSize: 10
    }
    Canvas {
        id: canvas
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: topLabel.bottom
        anchors.bottom: labels.top
        anchors.topMargin: 4
        anchors.bottomMargin: 4
        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            var n = chart.points.length;
            if (n === 0) return;
            ctx.strokeStyle = Theme.divider;
            ctx.beginPath(); ctx.moveTo(0, height - 0.5); ctx.lineTo(width, height - 0.5); ctx.stroke();
            var slot = width / n, bw = Math.min(18, slot * 0.5);
            ctx.fillStyle = chart.barColor;
            for (var i = 0; i < n; i++) {
                var v = Number(chart.points[i].y) || 0;
                var h = chart.maxY > 0 ? (height - 1) * v / chart.maxY : 0;
                ctx.fillRect(slot * i + (slot - bw) / 2, height - 1 - h, bw, h);
            }
        }
    }
    Row {
        id: labels
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        Repeater {
            model: chart.points
            Text {
                required property var modelData
                width: chart.width / Math.max(1, chart.points.length)
                horizontalAlignment: Text.AlignHCenter
                text: modelData.x
                color: Theme.textMuted
                font.pixelSize: 10
                elide: Text.ElideRight
            }
        }
    }
}
