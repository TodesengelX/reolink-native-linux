import QtQuick
import "ZoomPan.js" as ZoomPan

// The digital zoom of one picture. Views that show both lenses of a dual-lens
// camera keep one per lens, so each zooms on its own. Give `view` a
//   transform: [ Scale { … xScale: z.zoom … }, Translate { x: z.panX … } ]
// about its centre, inside a clipped cell.
QtObject {
    id: z
    required property var view // the VideoOutput
    property real zoom: 1.0
    property real panX: 0
    property real panY: 0

    function reset() { zoom = 1; panX = 0; panY = 0; }
    function clampPan() {
        panX = ZoomPan.clampPan(panX, view.contentRect.width, zoom);
        panY = ZoomPan.clampPan(panY, view.contentRect.height, zoom);
    }
    function panBy(dx, dy) { panX += dx; panY += dy; clampPan(); }
    // Zoom by `factor` around (x, y) of `from`: the spot there stays put.
    function zoomAt(factor, from, x, y) {
        const c = from.mapFromItem(view.parent, view.x + view.width / 2, view.y + view.height / 2);
        const s = ZoomPan.zoomBy(zoom, panX, panY, factor, x - c.x, y - c.y,
                                 view.contentRect.width, view.contentRect.height);
        zoom = s.zoom;
        panX = s.panX;
        panY = s.panY;
    }

    // The pan is in pixels: scale it with the picture when that is resized,
    // so the same spot stays in view.
    property size panBase: Qt.size(0, 0)
    readonly property rect content: view.contentRect
    onContentChanged: {
        if (content.width <= 0 || content.height <= 0)
            return;
        if (zoom > 1.0 && panBase.width > 0 && panBase.height > 0) {
            panX *= content.width / panBase.width;
            panY *= content.height / panBase.height;
            clampPan();
        }
        panBase = Qt.size(content.width, content.height);
    }
}
