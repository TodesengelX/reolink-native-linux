.pragma library
// Digital zoom on a video view: the item is scaled by `zoom` about its centre,
// then moved by (panX, panY). Pure functions, so tests/test_zoom_pan.cpp can
// check them.

var kStep = 1.25;   // zoom factor per wheel click (120 units of angleDelta)
var kMaxZoom = 8.0;

// Limit a pan so the zoomed picture always covers the area the unzoomed one
// did: black bars never get bigger, and zooming out reels the picture back in.
// contentSize is the picture's size at 1x (the VideoOutput's contentRect).
function clampPan(pan, contentSize, zoom) {
    var m = Math.max(0, contentSize * (zoom - 1) / 2);
    return Math.max(-m, Math.min(m, pan));
}

// The zoom factor for a wheel event: kStep per click, in proportion to the
// scroll amount, as smooth-scrolling devices send several small deltas per
// notch.
function wheelFactor(delta) {
    return Math.pow(kStep, delta / 120);
}

// Zoom by `factor` (a wheel step or a pinch update): the new {zoom, panX, panY}.
// (dx, dy) is the cursor's or the pinch centre's offset from the item's centre;
// the spot there stays put, as far as clampPan allows.
function zoomBy(zoom, panX, panY, factor, dx, dy, contentW, contentH) {
    var z = Math.max(1.0, Math.min(kMaxZoom, zoom * factor));
    if (z <= 1.0)
        return { zoom: 1.0, panX: 0, panY: 0 };
    var r = z / zoom;
    return {
        zoom: z,
        panX: clampPan(dx * (1 - r) + panX * r, contentW, z),
        panY: clampPan(dy * (1 - r) + panY * r, contentH, z)
    };
}
