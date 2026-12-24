import QtQuick
import ReolinkApp

// A donut: slices [{value, color}], a title and a value in the middle. Our
// own drawing.
Item {
    id: chart
    property var slices: []
    property string centerTitle: ""
    property string centerValue: ""
    implicitWidth: 180
    implicitHeight: 180

    onSlicesChanged: canvas.requestPaint()

    Canvas {
        id: canvas
        anchors.fill: parent
        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            var total = 0;
            for (var i = 0; i < chart.slices.length; i++) total += Number(chart.slices[i].value) || 0;
            var r = Math.min(width, height) / 2 - 2, cx = width / 2, cy = height / 2;
            var inner = r * 60 / 78;
            if (total <= 0) return;
            var gap = chart.slices.length > 1 ? Math.PI / 180 * 2 : 0;
            var a = -Math.PI / 2;
            for (var k = 0; k < chart.slices.length; k++) {
                var sweep = 2 * Math.PI * (Number(chart.slices[k].value) || 0) / total;
                if (sweep <= 0) continue;
                ctx.beginPath();
                ctx.arc(cx, cy, r, a + gap / 2, a + sweep - gap / 2, false);
                ctx.arc(cx, cy, inner, a + sweep - gap / 2, a + gap / 2, true);
                ctx.closePath();
                ctx.fillStyle = chart.slices[k].color;
                ctx.fill();
                a += sweep;
            }
        }
    }
    Column {
        anchors.centerIn: parent
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: chart.centerTitle
            color: Theme.textMuted
            font.pixelSize: 11
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: chart.centerValue
            color: Theme.text
            font.pixelSize: 24
        }
    }
}
