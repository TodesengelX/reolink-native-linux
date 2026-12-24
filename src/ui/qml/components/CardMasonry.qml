import QtQuick
import QtQuick.Layouts
import ReolinkApp

// Settings cards in `columns` columns (a masonry), so wide windows use their
// width and narrow ones get the usual single stack (columns: 1 lays out as
// the ColumnLayout it replaces).
//  - Each card keeps the column it was given. A card that appears goes under
//    the shortest column at that point; one that hides keeps its column for
//    when it shows again; one that opens, closes or grows only moves the
//    cards under it. Nothing jumps across columns while a section loads.
//  - The first time `ready` (the section's data arrived) holds for a moment,
//    the cards are dealt out once more, shortest column first, so the
//    columns end up balanced; after that they stay put, also through the
//    reloads that follow a save. A new `settleKey` (another device) allows
//    one more. A change of the column count deals them out again too.
//  - A child with `property bool fullSpan: true` (banners, notes, empty
//    cards) spans every column; the cards after it start a new row of
//    columns below it, so groups keep their order.
//  - A child with `property bool masonryGroup: true` (a plain Item holding
//    a set of cards under one visible condition) hands its cards over: they
//    are laid out as direct children, in order, and shown only while the
//    group is (hidden, they wait in an invisible holder).
//  - Children are sized as a ColumnLayout would: the column's width with
//    Layout.fillWidth (else their own width, up to the column's), their
//    implicit height (or Layout.preferredHeight), Layout.leftMargin and
//    Layout.alignment: Qt.AlignHCenter honoured. Repeaters' delegates are
//    laid out like any child; non-visual children are left alone.
//  - Tab moves down a column, then on to the next one: the children are
//    re-stacked in (row, column, order) when the columns are dealt, but
//    never while a control inside has keyboard focus.
//  - Hidden (page not shown), it keeps its last layout instead of folding up.
Item {
    id: root
    property int columns: 1
    property real spacing: Theme.settingsCardGap
    property bool ready: true
    property string settleKey: ""

    implicitHeight: _height
    property real _height: 0
    // How many visible cards share columns (full-width rows not counted).
    // Independent of `columns`, so a page can cap its columns at it.
    property int shownCards: 0

    readonly property real columnWidth: columns > 1
        ? Math.floor((width - (columns - 1) * spacing) / columns) : width

    // The cards (and Repeaters, as place markers) in the order written, the
    // column each card was given (-1: none yet), the group each came from
    // (null: a direct child), and the items whose signals are hooked.
    property var _order: []
    property var _cols: []
    property var _groups: []
    property var _hooked: []
    property int _dealtColumns: 0
    property bool _settled: false
    property bool _restack: false
    property bool _moving: false
    property string _stackSig: ""

    onChildrenChanged: if (!_moving) { _collect(); relayout(); }
    onWidthChanged: relayout()
    onColumnsChanged: relayout()
    onVisibleChanged: relayout()
    onReadyChanged: if (ready && !_settled) settleTimer.restart()
    onSettleKeyChanged: { _settled = false; if (ready) settleTimer.restart(); }
    Component.onCompleted: { _collect(); relayout(); if (ready) settleTimer.restart(); }
    // Children can still change while the section is torn down: let go of
    // them first, so no relayout runs on a destroyed masonry.
    Component.onDestruction: {
        for (var i = 0; i < _hooked.length; ++i) {
            var c = _hooked[i];
            if (!c)
                continue;
            try {
                c.visibleChanged.disconnect(root.relayout);
                if (c.masonryGroup === true) {
                    c.childrenChanged.disconnect(root._groupChanged);
                } else {
                    c.implicitHeightChanged.disconnect(root.relayout);
                    c.implicitWidthChanged.disconnect(root.relayout);
                }
            } catch (e) {
                // already gone
            }
        }
        _hooked = [];
    }

    function relayout() { Qt.callLater(root._layout); }
    // Deal every card out again (shortest column first) on the next layout.
    function rebalance() {
        var cols = [];
        for (var i = 0; i < _order.length; ++i) cols.push(-1);
        _cols = cols;
        relayout();
    }

    // The data has settled: one rebalance a moment later, then frozen.
    Timer {
        id: settleTimer
        interval: Theme.masonrySettleDelay
        onTriggered: {
            if (!root.ready || root._settled)
                return;
            root._settled = true;
            root.rebalance();
        }
    }
    // Restacking moves a child out to this item and back, to the end.
    Item { id: holder }
    // The cards of a hidden group wait here.
    Item { id: parked; visible: false }
    // Focus left the masonry: a restack that waited can run now.
    Connections {
        target: root.Window.window
        enabled: root._restack
        function onActiveFocusItemChanged() { root.relayout(); }
    }

    function _groupChanged() { if (!_moving) { _collect(); relayout(); } }
    function _hook(c) {
        if (_hooked.indexOf(c) >= 0)
            return;
        _hooked.push(c);
        c.visibleChanged.connect(root.relayout);
        if (c.masonryGroup === true) {
            c.childrenChanged.connect(root._groupChanged);
        } else {
            c.implicitHeightChanged.connect(root.relayout);
            c.implicitWidthChanged.connect(root.relayout);
        }
    }
    // Every card and Repeater in stacking order (a group's still inside it
    // at its place), then the parked ones; each with its group.
    function _flat() {
        var out = [];
        for (var i = 0; i < children.length; ++i) {
            var c = children[i];
            if (c === holder || c === parked)
                continue;
            if (c.masonryGroup === true) {
                _hook(c);
                for (var j = 0; j < c.children.length; ++j)
                    out.push({ item: c.children[j], group: c });
            } else {
                out.push({ item: c, group: undefined });
            }
        }
        for (var p = 0; p < parked.children.length; ++p)
            out.push({ item: parked.children[p], group: undefined });
        return out;
    }
    // Keep _order in written order. Children arrive in that order (a
    // group with its cards already in it), so a new one goes at the end,
    // unless a known one follows it in its own parent: then just before
    // that one, in its group (a Repeater's new delegate is stacked just
    // before its Repeater or its siblings, wherever they are now). Cards
    // found inside a group belong to it. Gone ones drop out; then the cards
    // still inside a group are taken over.
    function _collect() {
        var flat = _flat();
        var items = flat.map(function (e) { return e.item; });
        var order = [], cols = [], groups = [], k;
        for (k = 0; k < _order.length; ++k) {
            if (items.indexOf(_order[k]) >= 0) {
                order.push(_order[k]);
                cols.push(_cols[k]);
                groups.push(_groups[k]);
            }
        }
        var added = [];
        for (var i = 0; i < flat.length; ++i)
            if (order.indexOf(flat[i].item) < 0)
                added.push(flat[i]);
        for (var a = added.length - 1; a >= 0; --a) {
            var c = added[a].item, sibs = c.parent ? c.parent.children : [];
            var at = -1;
            for (var j = sibs.indexOf(c) + 1; j >= 1 && j < sibs.length; ++j) {
                at = order.indexOf(sibs[j]);
                if (at >= 0)
                    break;
            }
            var g = added[a].group !== undefined ? added[a].group : at >= 0 ? groups[at] : null;
            if (at < 0) {
                // No known one after it: at the end, but before the new ones
                // already placed after it in this pass.
                at = order.length;
                for (var b2 = a + 1; b2 < added.length; ++b2) {
                    var n = order.indexOf(added[b2].item);
                    if (n >= 0 && n < at) at = n;
                }
            }
            order.splice(at, 0, c);
            cols.splice(at, 0, -1);
            groups.splice(at, 0, g);
            if (!(c instanceof Repeater))
                _hook(c);
        }
        _order = order;
        _cols = cols;
        _groups = groups;
        _syncGroups();
    }
    // Each group's cards with this item while the group shows, parked while
    // it doesn't. Left alone while this item is hidden (its groups then look
    // hidden too).
    function _syncGroups() {
        if (!root.visible)
            return;
        _moving = true;
        for (var k = 0; k < _order.length; ++k) {
            var g = _groups[k];
            if (!g)
                continue;
            var want = g.visible ? root : parked;
            if (_order[k].parent !== want) {
                _order[k].parent = want;
                _restack = true;
            }
        }
        _moving = false;
    }

    function _isFullSpan(c) { return c.fullSpan === true || columns <= 1; }
    function _heightOf(c) {
        var ph = c.Layout.preferredHeight;
        return ph >= 0 ? ph : c.implicitHeight;
    }
    function _place(c, x, y, w) {
        var lm = c.Layout.leftMargin || 0;
        var avail = w - lm;
        var cw = c.Layout.fillWidth ? avail : Math.min(c.implicitWidth, avail);
        var cx = x + lm;
        if (!c.Layout.fillWidth && (c.Layout.alignment & Qt.AlignHCenter))
            cx = x + lm + (avail - cw) / 2;
        c.x = cx;
        c.y = y;
        c.width = cw;
        c.height = _heightOf(c);
        return c.height;
    }

    function _layout() {
        if (!root.visible)
            return;
        _syncGroups();
        var cols = Math.max(1, columns), k;
        if (cols !== _dealtColumns) {
            _dealtColumns = cols;
            for (k = 0; k < _cols.length; ++k) _cols[k] = -1;
        }
        // Stack each column in order; a full-width child starts a new row.
        // A card without a column takes the shortest one here.
        var colY = [];
        for (k = 0; k < cols; ++k) colY.push(0);
        var shown = 0, cards = 0, stackSig = String(cols);
        for (var p = 0; p < _order.length; ++p) {
            var c = _order[p];
            if (c instanceof Repeater || !c.visible || c.parent !== root)
                continue;
            ++shown;
            if (c.fullSpan !== true)
                ++cards;
            if (_isFullSpan(c)) {
                var y = Math.max.apply(null, colY);
                var h = _place(c, 0, y, width);
                for (k = 0; k < cols; ++k) colY[k] = y + h + spacing;
                stackSig += "|f" + p;
                continue;
            }
            var col = _cols[p];
            if (col === undefined || col < 0 || col >= cols) {
                col = 0;
                for (k = 1; k < cols; ++k)
                    if (colY[k] < colY[col] - 0.5) col = k;
                _cols[p] = col;
            }
            colY[col] += _place(c, col * (columnWidth + spacing), colY[col], columnWidth) + spacing;
            stackSig += "," + p + ":" + col;
        }
        _height = shown > 0 ? Math.max(0, Math.max.apply(null, colY) - spacing) : 0;
        if (shownCards !== cards)
            shownCards = cards;
        if (stackSig !== _stackSig)
            _restack = true;
        if (_restack)
            _restackTabOrder(stackSig);
    }

    // Tab order follows the stacking order, so re-stack the children: row
    // by row (full-width children split rows), each row column by column,
    // each column top to bottom.
    function _restackTabOrder(sig) {
        var f = root.Window.activeFocusItem;
        for (var a = f; a; a = a.parent)
            if (a === root)
                return; // later, when focus has left
        var rows = [], row = [], k, p;
        for (p = 0; p < _order.length; ++p) {
            var c = _order[p];
            if (c instanceof Repeater || c.parent !== root)
                continue;
            if (c.visible && _isFullSpan(c)) {
                rows.push(row);
                rows.push([{ item: c, col: 0, pos: p }]);
                row = [];
            } else {
                row.push({ item: c, col: _cols[p] >= 0 ? _cols[p] : columns, pos: p });
            }
        }
        rows.push(row);
        var wanted = [];
        for (k = 0; k < rows.length; ++k) {
            rows[k].sort(function (x, y) { return x.col - y.col || x.pos - y.pos; });
            for (p = 0; p < rows[k].length; ++p) wanted.push(rows[k][p].item);
        }
        // Already in that order (the usual case in one column): leave it.
        var now = [];
        for (k = 0; k < children.length; ++k)
            if (wanted.indexOf(children[k]) >= 0)
                now.push(children[k]);
        var same = now.length === wanted.length;
        for (k = 0; same && k < wanted.length; ++k)
            same = now[k] === wanted[k];
        if (!same) {
            _moving = true;
            for (k = 0; k < wanted.length; ++k) {
                wanted[k].parent = holder;
                wanted[k].parent = root;
            }
            _moving = false;
        }
        _restack = false;
        _stackSig = sig;
    }
}
