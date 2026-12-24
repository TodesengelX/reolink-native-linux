.pragma library
// The geometry of polygon privacy masks: corners are whole pixels of the main
// stream, distinct, and form a convex area. Shared by PolygonMaskDialog and
// its tests.

function cross(a, b, c) { return (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x); }

// Distinct corners, no turn against the others, and once around.
function isConvex(pts) {
    var n = pts.length, sign = 0, turn = 0;
    if (n < 3)
        return false;
    for (var i = 0; i < n; ++i) {
        for (var j = i + 1; j < n; ++j)
            if (pts[i].x === pts[j].x && pts[i].y === pts[j].y)
                return false;
        var a = pts[(i + n - 1) % n], b = pts[i], c = pts[(i + 1) % n];
        var k = cross(a, b, c);
        var dot = (b.x - a.x) * (c.x - b.x) + (b.y - a.y) * (c.y - b.y);
        if (k === 0 && dot < 0)
            return false; // back along the same line
        if (k !== 0) {
            if (sign !== 0 && (k > 0) !== (sign > 0))
                return false;
            sign = k > 0 ? 1 : -1;
        }
        turn += Math.atan2(k, dot);
    }
    return sign !== 0 && Math.abs(Math.abs(turn) - 2 * Math.PI) < 1e-6;
}

// The corner count sent for n corners: the smallest the camera takes; 0 = none.
function pointCount(n, maxPoints, validCounts) {
    var best = 0;
    if (n < 4 || n > maxPoints)
        return 0;
    for (var i = 0; i < validCounts.length; ++i) {
        var c = validCounts[i];
        if (c >= n && c <= maxPoints && (best === 0 || c < best))
            best = c;
    }
    return best;
}

function copy(pts) { return pts.map(function (p) { return { x: p.x, y: p.y }; }); }

// Corner i put on the nearest pixel that keeps the area convex; null = none
// within two pixels (rounding never needs more).
function fit(pts, i, want, w, h) {
    var out = copy(pts), found = null, best = 1e9;
    for (var dx = -2; dx <= 2; ++dx)
        for (var dy = -2; dy <= 2; ++dy) {
            var x = Math.round(want.x) + dx, y = Math.round(want.y) + dy;
            if (x < 0 || y < 0 || x > w || y > h)
                continue;
            var d = (x - want.x) * (x - want.x) + (y - want.y) * (y - want.y);
            if (d >= best)
                continue;
            out[i] = { x: x, y: y };
            if (isConvex(out)) {
                best = d;
                found = { x: x, y: y };
            }
        }
    if (found === null)
        return null;
    out[i] = found;
    return out;
}

// The whole area moved by (dx, dy), kept inside the picture.
function moved(pts, dx, dy, w, h) {
    var xs = pts.map(function (p) { return p.x; }), ys = pts.map(function (p) { return p.y; });
    dx = Math.round(Math.max(-Math.min.apply(Math, xs), Math.min(w - Math.max.apply(Math, xs), dx)));
    dy = Math.round(Math.max(-Math.min.apply(Math, ys), Math.min(h - Math.max.apply(Math, ys), dy)));
    return pts.map(function (p) { return { x: p.x + dx, y: p.y + dy }; });
}

// A new corner in the middle of the edge after corner i; null when it
// doesn't fit.
function withMidpoint(pts, i, w, h) {
    var a = pts[i], b = pts[(i + 1) % pts.length];
    var mid = { x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 };
    var out = copy(pts);
    out.splice(i + 1, 0, mid);
    return fit(out, i + 1, mid, w, h);
}

// The camera's areas in this picture's pixels. Rounding can bend a corner
// inwards: that one moves to the nearest pixel that fits.
function scaled(polygons, fromW, fromH, w, h) {
    if (fromW <= 0 || fromH <= 0)
        return [];
    return polygons.map(function (pts) {
        var exact = pts.map(function (p) {
            return { x: Math.max(0, Math.min(w, p.x * w / fromW)), y: Math.max(0, Math.min(h, p.y * h / fromH)) };
        });
        var out = exact.map(function (p) { return { x: Math.round(p.x), y: Math.round(p.y) }; });
        for (var i = 0; i < out.length && !isConvex(out); ++i)
            out = fit(out, i, exact[i], w, h) || out;
        return out;
    });
}

function defaultArea(w, h) {
    return [[.35, .35], [.65, .35], [.65, .65], [.35, .65]].map(function (p) {
        return { x: Math.round(p[0] * w), y: Math.round(p[1] * h) };
    });
}

function contains(pts, x, y) {
    var inside = false;
    for (var i = 0, j = pts.length - 1; i < pts.length; j = i++)
        if ((pts[i].y > y) !== (pts[j].y > y)
                && x < (pts[j].x - pts[i].x) * (y - pts[i].y) / (pts[j].y - pts[i].y) + pts[i].x)
            inside = !inside;
    return inside;
}
