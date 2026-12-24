import QtQuick
import ReolinkApp

// A plain line chart: data [{x, y}] with y null for days still to come.
Item {
    id: chart
    property var points: []
    implicitHeight: 180

    readonly property real maxY: {
        var m = 0;
        for (var i = 0; i < points.length; i++) if (points[i].y !== null) m = Math.max(m, Number(points[i].y) || 0);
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
        anchors.margins: 4
        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            var n = chart.points.length;
            if (n === 0) return;
            ctx.strokeStyle = Theme.divider;
            ctx.beginPath(); ctx.moveTo(0, height - 0.5); ctx.lineTo(width, height - 0.5); ctx.stroke();
            var slot = width / n;
            function px(i) { return slot * i + slot / 2; }
            function py(v) { return chart.maxY > 0 ? (height - 4) - (height - 8) * v / chart.maxY : height - 4; }
            ctx.strokeStyle = Theme.accent;
            ctx.lineWidth = 2;
            ctx.beginPath();
            var open = false;
            for (var i = 0; i < n; i++) {
                var y = chart.points[i].y;
                if (y === null || y === undefined) { open = false; continue; }
                if (!open) ctx.moveTo(px(i), py(y)); else ctx.lineTo(px(i), py(y));
                open = true;
            }
            ctx.stroke();
            ctx.fillStyle = Theme.accent;
            for (var k = 0; k < n; k++) {
                var v = chart.points[k].y;
                if (v === null || v === undefined) continue;
                ctx.beginPath(); ctx.arc(px(k), py(v), 3, 0, 2 * Math.PI); ctx.fill();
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
            }
        }
    }
}
