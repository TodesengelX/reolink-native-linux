import QtQuick
import ReolinkApp

// A small spinning arc for "loading" spots.
Item {
    width: 22
    height: 22
    Canvas {
        anchors.fill: parent
        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            ctx.strokeStyle = Theme.accent;
            ctx.lineWidth = 2.5;
            ctx.beginPath();
            ctx.arc(width / 2, height / 2, width / 2 - 2, 0, Math.PI * 1.4);
            ctx.stroke();
        }
        RotationAnimator on rotation { from: 0; to: 360; duration: 900; loops: Animation.Infinite; running: parent.visible }
    }
}
