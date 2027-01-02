.pragma library
// Live view grid shape: how many columns and rows a preset uses in the space
// it has. Pure functions, so tests/test_live_grid.cpp can check them.

// Each shape must beat the one it replaces by this much in picture width
// (7 % wider is about 15 % more area).
var kMargin = 1.07;

// The shape each preset starts from: 2 is two side by side (issue #51),
// 6 is 3x2, 8 is 4x2, 9 is 3x3, 12 is 3x4, 16 is 4x4.
function classicShape(n) {
    var c = n <= 1 ? 1 : (n === 2 || n === 4) ? 2 : (n === 6 || n === 9 || n === 12) ? 3 : 4;
    var r = n <= 2 ? 1 : (n === 4 || n === 6 || n === 8) ? 2 : n === 9 ? 3 : 4;
    return [c, r];
}

// Width of a 16:9 picture fitted into one cell of a c x r grid.
function pictureWidth(c, r, w, h, gap) {
    return Math.min((w - gap * (c - 1)) / c, (h - gap * (r - 1)) / r * 16 / 9);
}

// The shape for preset n in a w x h area. Takes the column count that gives
// the widest pictures, but leaves `current` (the shape on screen, when the
// preset hasn't changed) or else the classic shape only when that is at
// least kMargin wider. So ordinary windows keep the classic shapes, a wide
// one (5120x1440) gets e.g. 6x2 for 12, and a window near the point where
// two shapes are about equal doesn't flip between them. All cells are the
// same size; the row count is the fewest that hold n, so no row is ever left
// empty (8 in a 16:9 window is 3x3 with one empty cell).
function shapeFor(n, w, h, gap, current) {
    var keep = classicShape(n);
    if (n <= 2 || w <= 0 || h <= 0)
        return keep;
    if (current && current.length === 2 && current[0] * current[1] >= n
            && (current[1] - 1) * current[0] < n)
        keep = [current[0], current[1]];
    var best = keep;
    var bestWidth = 0;
    for (var c = 1; c <= n; ++c) {
        var r = Math.ceil(n / c);
        var pw = pictureWidth(c, r, w, h, gap);
        if (pw > bestWidth) {
            best = [c, r];
            bestWidth = pw;
        }
    }
    return bestWidth > pictureWidth(keep[0], keep[1], w, h, gap) * kMargin ? best : keep;
}

// The device row in each pane now on screen, -1 for an empty one, for saving
// as a layout: the first n slots, or just the maximized one. A split-out second
// lens (lens2 + row) counts as its camera; next to it, its pane is empty.
function rowsOnScreen(slots, n, maximized, lens2) {
    var shown = maximized >= 0 ? [maximized] : slots.slice(0, n);
    return shown.map(function(id) {
        return id < lens2 ? id : shown.indexOf(id - lens2) >= 0 ? -1 : id - lens2;
    });
}
