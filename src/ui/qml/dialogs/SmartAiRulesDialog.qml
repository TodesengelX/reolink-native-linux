import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Smart AI rules of one kind: line crossing (smartAiCrossline), zone
// intrusion, zone loitering, forgotten object (smartAiLegacy) and object
// removal (smartAiLoss). Up to the reply's maxNum rules, each saved on its
// own (one add / modify / delete per request), new rules take the first free
// location ("Fence N" / "Area N", N = location+1) and index max+1, with the
// defaults (sensitivity 50, delay 3 s, the default line or square). Colours
// per location. Areas may not cross themselves. Points are frame fractions.
AppDialog {
    id: dlg
    form: true
    width: Math.min(1100, (Overlay.overlay ? Overlay.overlay.width : 1100) - 80)
    height: Math.min(820, (Overlay.overlay ? Overlay.overlay.height : 820) - 60)

    property int deviceRow: -1
    property string kind: ""
    property var cfg: ({})
    property var items: []
    property int sel: -1            // index into items; -1 with edit set = a new rule
    property var edit: null         // working copy of the rule shown
    property bool dirty: false
    property string snapshotPath: ""
    property real imgAspect: 16 / 9
    property bool busy: false
    property string pendingOp: ""
    property int pendingIndex: -1
    property string status: ""
    property string error: ""
    property bool confirmDelete: false
    property bool closeAfter: false

    readonly property bool isLine: kind === "smartAiCrossline"
    readonly property bool hasAi: kind === "smartAiCrossline" || kind === "smartAiIntrusion" || kind === "smartAiLoitering"
    readonly property string delayKey: kind === "smartAiIntrusion" || kind === "smartAiLoitering" ? "stayTime"
                                     : kind === "smartAiLegacy" || kind === "smartAiLoss" ? "timeThresh" : ""
    readonly property int maxNum: cfg && cfg.maxNum ? cfg.maxNum : 0
    readonly property int pointMin: cfg && cfg.pointMinNum ? cfg.pointMinNum : (isLine ? 2 : 3)
    readonly property int pointMax: cfg && cfg.pointMaxNum ? cfg.pointMaxNum : 8
    readonly property var colors: ["#9254DE", "#F6AB59", "#0CC477"]

    title: kindTitle(kind)
    onItemsChanged: overlay.requestPaint()
    onEditChanged: overlay.requestPaint()

    function kindTitle(k) {
        return k === "smartAiCrossline" ? qsTr("Line Crossing Alert")
             : k === "smartAiIntrusion" ? qsTr("Zone Intrusion Alert")
             : k === "smartAiLoitering" ? qsTr("Zone Loitering Alert")
             : k === "smartAiLegacy" ? qsTr("Forgotten Object")
             : qsTr("Object Removal");
    }
    function kindDescription() {
        return kind === "smartAiCrossline" ? qsTr("Draw a line. You get an alert when a person, vehicle or animal crosses it in the direction you choose.")
             : kind === "smartAiIntrusion" ? qsTr("Draw a zone. You get an alert when a person, vehicle or animal comes in.")
             : kind === "smartAiLoitering" ? qsTr("Draw a zone. You get an alert when a person, vehicle or animal comes in and stays a while.")
             : kind === "smartAiLegacy" ? qsTr("Draw a zone. You get an alert when something shows up in it.")
             : qsTr("Draw a zone around something. You get an alert when it's gone.");
    }
    function sensitivityDescription() {
        return isLine ? qsTr("Higher values notice a crossing sooner.")
             : hasAi ? qsTr("Higher values notice sooner that something came in.")
             : qsTr("Higher values also find things that hardly stand out.");
    }
    function delayDescription() {
        return kind === "smartAiLoss" ? qsTr("You're alerted when the object has been gone from the zone for longer than this.")
             : qsTr("You're alerted only if it stays in the zone for longer than this.");
    }
    // The ranges, via value.range.
    function delayRange() {
        var r = cfg && cfg.range && cfg.range[delayKey];
        return r ? r : { min: 0, max: 10 };
    }
    function colorOf(loc) { return colors[((loc % colors.length) + colors.length) % colors.length]; }
    function copyItem(it) { return JSON.parse(JSON.stringify(it)); }

    function openFor(row, k, value) {
        deviceRow = row;
        kind = k;
        cfg = value || ({});
        items = cfg.items || [];
        sel = -1;
        edit = null;
        dirty = false;
        busy = false;
        pendingOp = "";
        status = "";
        error = "";
        confirmDelete = false;
        closeAfter = false;
        snapshotPath = "";
        imgAspect = 16 / 9;
        if (items.length > 0)
            select(0);
        open();
        Devices.snapshot(row);   // backdrop frame
    }
    function select(i) {
        sel = i;
        edit = i >= 0 && i < items.length ? copyItem(items[i]) : null;
        dirty = false;
        confirmDelete = false;
        error = "";
        overlay.requestPaint();
    }
    function startAdd() {
        var used = {};
        for (var i = 0; i < items.length; i++) used[items[i].location] = true;
        var loc = 0;
        while (used[loc]) loc++;
        var idx = 0;
        for (var j = 0; j < items.length; j++) idx = Math.max(idx, items[j].index);
        var it = { location: loc, index: idx + 1, sensitivity: 50 };
        if (isLine) {
            it.name = "Fence " + (loc + 1);
            it.points = [{ x: 0.25, y: 0.5 }, { x: 0.75, y: 0.5 }];
            it.direction = "both";
        } else {
            it.name = "Area " + (loc + 1);
            it.points = [{ x: 0.25, y: 0.25 }, { x: 0.75, y: 0.25 }, { x: 0.75, y: 0.75 }, { x: 0.25, y: 0.75 }];
        }
        if (hasAi) it.aiType = ["people", "vehicle", "dog_cat"];
        if (delayKey !== "") it[delayKey] = 3;
        sel = -1;
        edit = it;
        dirty = true;
        confirmDelete = false;
        error = "";
        overlay.requestPaint();
    }
    function change(key, v) {
        var e = Object.assign({}, edit);
        e[key] = v;
        edit = e;
        dirty = true;
        error = "";
        overlay.requestPaint();
    }
    function resetShape() {
        if (isLine) {
            var e = Object.assign({}, edit);
            e.points = [{ x: 0.25, y: 0.5 }, { x: 0.75, y: 0.5 }];
            e.direction = "both";
            edit = e;
            dirty = true;
            overlay.requestPaint();
        } else {
            change("points", [{ x: 0.25, y: 0.25 }, { x: 0.75, y: 0.25 }, { x: 0.75, y: 0.75 }, { x: 0.25, y: 0.75 }]);
        }
    }

    // trimmed, not blank, no leading/trailing or double spaces, 1-31
    // characters.
    function nameIssue(n) {
        var t = (n || "").trim();
        if (t === "") return qsTr("Can't be blank");
        if (!/^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(t)) return qsTr("Please enter valid characters.");
        if (t.length > 31) return qsTr("At most %1 characters").arg(31);
        return "";
    }
    function segmentsCross(a, b, c, d) {
        function orient(p, q, r) { return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x); }
        var o1 = orient(a, b, c), o2 = orient(a, b, d), o3 = orient(c, d, a), o4 = orient(c, d, b);
        return ((o1 > 0) !== (o2 > 0)) && ((o3 > 0) !== (o4 > 0)) && o1 !== 0 && o2 !== 0 && o3 !== 0 && o4 !== 0;
    }
    function selfIntersects(pts) {
        var n = pts.length;
        for (var i = 0; i < n; i++)
            for (var j = i + 1; j < n; j++) {
                if (j === i + 1 || (i === 0 && j === n - 1)) continue;   // neighbours share a corner
                if (segmentsCross(pts[i], pts[(i + 1) % n], pts[j], pts[(j + 1) % n])) return true;
            }
        return false;
    }
    function issue() {
        if (!edit) return "";
        var n = nameIssue(edit.name);
        if (n !== "") return n;
        if (hasAi && (!edit.aiType || edit.aiType.length === 0)) return qsTr("Please select at least one option.");
        if (!isLine && selfIntersects(edit.points || [])) return qsTr("The lines cross each other. Move them apart.");
        return "";
    }

    function send(op, item) {
        var it = Object.assign({}, item);
        it.name = (it.name || "").trim();
        busy = true;
        status = "";
        error = "";
        pendingOp = op;
        pendingIndex = it.index;
        Devices.writeFeature(deviceRow, kind, { "op": op, "item": it });
    }
    // As the zone and object size editors: Apply saves and stays open,
    // Save & Close closes once the camera took it.
    function apply(close) {
        if (busy) return;
        if (!edit || !dirty) {
            status = qsTr("No changes to save.");
            if (close) dlg.close();
            return;
        }
        if (issue() !== "") return;
        closeAfter = close;
        send(sel < 0 ? "add" : "modify", edit);
        status = qsTr("Saving…");
    }

    Connections {
        target: Devices
        function onSnapshotSaved(row, path) { if (row === dlg.deviceRow) dlg.snapshotPath = path; }
        function onFeatureLoaded(row, name, value, supported) {
            if (!dlg.visible || row !== dlg.deviceRow || name !== dlg.kind || !supported || !value) return;
            var keepRange = dlg.cfg.range;
            var v = Object.assign({}, value);
            if (v.range === undefined && keepRange !== undefined) v.range = keepRange;
            dlg.cfg = v;
            dlg.items = v.items || [];
            if (dlg.pendingOp === "") return;
            // Show the rule just written (or the first one after a delete).
            var at = -1;
            for (var i = 0; i < dlg.items.length; i++)
                if (dlg.items[i].index === dlg.pendingIndex) at = i;
            if (dlg.pendingOp === "delete" || at < 0)
                dlg.select(dlg.items.length > 0 ? 0 : -1);
            else
                dlg.select(at);
        }
        function onSettingApplied(row, command, ok, err) {
            if (row !== dlg.deviceRow || command !== "feature:" + dlg.kind) return;
            dlg.busy = false;
            dlg.status = ok ? qsTr("Saved") : "";
            dlg.error = ok ? "" : (err || qsTr("The camera did not accept the change."));
            dlg.pendingOp = "";
            if (ok && dlg.closeAfter) dlg.close();
            dlg.closeAfter = false;
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: Theme.spacing * 2

        component TxtBtn: Rectangle {
            property string text: ""
            property color edge: Theme.border
            property bool active: true
            signal clicked()
            opacity: active ? 1 : 0.4
            implicitWidth: lbl.implicitWidth + 24; implicitHeight: 32; radius: Theme.radius
            color: h.hovered && active ? Theme.surfaceAlt : "transparent"
            border.color: edge
            Text { id: lbl; anchors.centerIn: parent; text: parent.text; color: Theme.text; font.pixelSize: 12 }
            HoverHandler { id: h }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: if (parent.active) parent.clicked() }
        }

        // Rule list.
        ColumnLayout {
            Layout.preferredWidth: 230
            Layout.fillHeight: true
            spacing: Theme.spacing

            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: dlg.kindDescription()
                color: Theme.textMuted; font.pixelSize: 12
            }
            Repeater {
                model: dlg.items
                Rectangle {
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    implicitHeight: 34
                    radius: Theme.radius
                    color: dlg.sel === index ? Theme.surfaceAlt : (rh.hovered ? Theme.surfaceAlt : "transparent")
                    border.color: dlg.sel === index ? Theme.accent : Theme.border
                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: 10; anchors.rightMargin: 10; spacing: 8
                        Rectangle { width: 10; height: 10; radius: 5; color: dlg.colorOf(modelData.location) }
                        Text { Layout.fillWidth: true; text: modelData.name; elide: Text.ElideRight
                               color: Theme.text; font.pixelSize: 13 }
                    }
                    HoverHandler { id: rh }
                    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: if (!dlg.busy) dlg.select(index) }
                }
            }
            Rectangle {
                visible: dlg.edit !== null && dlg.sel < 0
                Layout.fillWidth: true
                implicitHeight: 34
                radius: Theme.radius
                color: Theme.surfaceAlt
                border.color: Theme.accent
                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 10; anchors.rightMargin: 10; spacing: 8
                    Rectangle { width: 10; height: 10; radius: 5; color: dlg.edit ? dlg.colorOf(dlg.edit.location) : "transparent" }
                    Text { Layout.fillWidth: true; text: dlg.edit ? dlg.edit.name + " " + qsTr("(new)") : ""
                           elide: Text.ElideRight; color: Theme.text; font.pixelSize: 13 }
                }
            }
            RowLayout {
                spacing: Theme.spacing
                TxtBtn {
                    text: qsTr("Add")
                    active: !dlg.busy && dlg.maxNum > dlg.items.length && !(dlg.edit !== null && dlg.sel < 0)
                    onClicked: dlg.startAdd()
                }
                Text {
                    visible: dlg.maxNum > 0
                    text: qsTr("%1 of %2").arg(dlg.items.length).arg(dlg.maxNum)
                    color: Theme.textMuted; font.pixelSize: 12
                }
            }
            Item { Layout.fillHeight: true }
        }

        // Editor.
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spacing

            Rectangle {
                id: stage
                Layout.fillWidth: true
                Layout.maximumHeight: dlg.height * 0.5
                Layout.preferredHeight: Math.min(Math.round(width / dlg.imgAspect), dlg.height * 0.5)
                Layout.preferredWidth: Layout.preferredHeight * dlg.imgAspect
                Layout.alignment: Qt.AlignHCenter
                color: Theme.paneBackground
                border.color: Theme.border
                clip: true

                Image {
                    anchors.fill: parent
                    fillMode: Image.Stretch
                    cache: false
                    source: dlg.snapshotPath ? ("file://" + dlg.snapshotPath) : ""
                    onStatusChanged: if (status === Image.Ready && sourceSize.width > 0)
                                         dlg.imgAspect = sourceSize.width / sourceSize.height
                }
                Text {
                    anchors.centerIn: parent
                    visible: dlg.snapshotPath === ""
                    text: qsTr("Loading camera image…")
                    color: Theme.textMuted; font.pixelSize: 12
                }

                Canvas {
                    id: overlay
                    anchors.fill: parent
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    function shape(ctx, pts, closed) {
                        ctx.beginPath();
                        for (var i = 0; i < pts.length; i++) {
                            var x = pts[i].x * width, y = pts[i].y * height;
                            if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
                        }
                        if (closed) ctx.closePath();
                    }
                    // Per segment, at its middle; the arrow points to the
                    // left of p1->p2 for antiClockwise, the right for
                    // clockwise (angle + pi), both for both.
                    function arrows(ctx, pts, dir, col) {
                        for (var i = 0; i + 1 < pts.length; i++) {
                            var ax = pts[i].x * width, ay = pts[i].y * height;
                            var bx = pts[i + 1].x * width, by = pts[i + 1].y * height;
                            var len = Math.hypot(bx - ax, by - ay);
                            if (len < 1) continue;
                            var nx = (by - ay) / len, ny = -(bx - ax) / len;   // left normal
                            var mx = (ax + bx) / 2, my = (ay + by) / 2;
                            var sides = dir === "clockwise" ? [-1] : dir === "antiClockwise" ? [1] : [1, -1];
                            for (var s = 0; s < sides.length; s++) {
                                var ux = nx * sides[s], uy = ny * sides[s];
                                var tx = mx + ux * 30, ty = my + uy * 30, bx2 = mx + ux * 11, by2 = my + uy * 11;
                                ctx.beginPath();
                                ctx.moveTo(bx2, by2); ctx.lineTo(tx, ty);
                                ctx.moveTo(tx, ty); ctx.lineTo(tx - ux * 7 + uy * 5, ty - uy * 7 - ux * 5);
                                ctx.moveTo(tx, ty); ctx.lineTo(tx - ux * 7 - uy * 5, ty - uy * 7 + ux * 5);
                                ctx.strokeStyle = col; ctx.lineWidth = 2.5; ctx.stroke();
                            }
                        }
                    }
                    onPaint: {
                        var ctx = getContext("2d");
                        ctx.reset();
                        for (var i = 0; i < dlg.items.length; i++) {
                            if (i === dlg.sel) continue;
                            var it = dlg.items[i];
                            ctx.globalAlpha = 0.45;
                            shape(ctx, it.points || [], !dlg.isLine);
                            if (!dlg.isLine) {
                                ctx.globalAlpha = 0.45 * 0.2; ctx.fillStyle = dlg.colorOf(it.location); ctx.fill();
                                ctx.globalAlpha = 0.45;
                            }
                            ctx.strokeStyle = dlg.colorOf(it.location); ctx.lineWidth = 2; ctx.stroke();
                        }
                        ctx.globalAlpha = 1;
                        if (dlg.edit) {
                            var c = dlg.colorOf(dlg.edit.location);
                            shape(ctx, dlg.edit.points || [], !dlg.isLine);
                            if (!dlg.isLine) { ctx.globalAlpha = 0.2; ctx.fillStyle = c; ctx.fill(); ctx.globalAlpha = 1; }
                            ctx.strokeStyle = c; ctx.lineWidth = 3; ctx.stroke();
                            if (dlg.isLine) arrows(ctx, dlg.edit.points || [], dlg.edit.direction, c);
                        }
                    }
                }

                // Drag inside the zone (or along the line) to move the whole
                // shape, as the object size boxes move; double-click an edge
                // to add a point there.
                MouseArea {
                    id: shapeArea
                    anchors.fill: parent
                    enabled: dlg.edit !== null && !dlg.busy
                    acceptedButtons: Qt.LeftButton
                    preventStealing: true
                    property bool moving: false
                    property point start
                    property var pts0: []
                    function nearestSegment(px, py, maxD) {
                        var pts = dlg.edit.points || [];
                        var best = -1, bestD = maxD;
                        var segs = dlg.isLine ? pts.length - 1 : pts.length;
                        for (var i = 0; i < segs; i++) {
                            var a = pts[i], b = pts[(i + 1) % pts.length];
                            var ax = a.x * width, ay = a.y * height, bx = b.x * width, by = b.y * height;
                            var l2 = (bx - ax) * (bx - ax) + (by - ay) * (by - ay);
                            var t = l2 > 0 ? Math.max(0, Math.min(1, ((px - ax) * (bx - ax) + (py - ay) * (by - ay)) / l2)) : 0;
                            var d = Math.hypot(px - (ax + t * (bx - ax)), py - (ay + t * (by - ay)));
                            if (d < bestD) { bestD = d; best = i; }
                        }
                        return best;
                    }
                    function inside(px, py) {
                        var pts = dlg.edit.points || [], c = false;
                        for (var i = 0, j = pts.length - 1; i < pts.length; j = i++) {
                            var xi = pts[i].x * width, yi = pts[i].y * height, xj = pts[j].x * width, yj = pts[j].y * height;
                            if ((yi > py) !== (yj > py) && px < (xj - xi) * (py - yi) / (yj - yi) + xi) c = !c;
                        }
                        return c;
                    }
                    cursorShape: moving ? Qt.ClosedHandCursor : Qt.ArrowCursor
                    onPressed: (e) => {
                        moving = dlg.isLine ? nearestSegment(e.x, e.y, 12) >= 0 : inside(e.x, e.y);
                        start = Qt.point(e.x, e.y);
                        pts0 = (dlg.edit.points || []).slice();
                    }
                    onPositionChanged: (e) => {
                        if (!moving) return;
                        // Keep every point inside the picture.
                        var dx = (e.x - start.x) / width, dy = (e.y - start.y) / height;
                        var minX = 1, maxX = 0, minY = 1, maxY = 0;
                        for (var i = 0; i < pts0.length; i++) {
                            minX = Math.min(minX, pts0[i].x); maxX = Math.max(maxX, pts0[i].x);
                            minY = Math.min(minY, pts0[i].y); maxY = Math.max(maxY, pts0[i].y);
                        }
                        dx = Math.max(-minX, Math.min(1 - maxX, dx));
                        dy = Math.max(-minY, Math.min(1 - maxY, dy));
                        var np = [];
                        for (var k = 0; k < pts0.length; k++) np.push({ x: pts0[k].x + dx, y: pts0[k].y + dy });
                        dlg.change("points", np);
                    }
                    onReleased: moving = false
                    onDoubleClicked: (e) => {
                        var pts = dlg.edit.points || [];
                        if (pts.length >= dlg.pointMax) return;
                        var best = nearestSegment(e.x, e.y, 14);
                        if (best < 0) return;
                        var np = pts.slice();
                        np.splice(best + 1, 0, { x: e.x / width, y: e.y / height });
                        dlg.change("points", np);
                    }
                }

                // Point handles (the shared ResizeHandle): drag to move,
                // right-click to remove. The model is the point count, so
                // moving a point keeps the handles and the one being dragged
                // keeps its grab.
                Repeater {
                    model: dlg.edit && dlg.edit.points ? dlg.edit.points.length : 0
                    ResizeHandle {
                        required property int index
                        readonly property var pt: dlg.edit && dlg.edit.points && index < dlg.edit.points.length
                                                  ? dlg.edit.points[index] : ({ x: 0, y: 0 })
                        area: stage
                        active: !dlg.busy
                        x: pt.x * stage.width - width / 2
                        y: pt.y * stage.height - height / 2
                        color: dlg.edit ? dlg.colorOf(dlg.edit.location) : Theme.accent
                        border.color: "white"; border.width: 2
                        cursorShape: Qt.SizeAllCursor
                        property point p0
                        onStarted: p0 = Qt.point(pt.x, pt.y)
                        onMoved: (dx, dy) => {
                            var np = dlg.edit.points.slice();
                            np[index] = { x: Math.max(0, Math.min(1, p0.x + dx / stage.width)),
                                          y: Math.max(0, Math.min(1, p0.y + dy / stage.height)) };
                            dlg.change("points", np);
                        }
                        onRightClicked: {
                            var pts = dlg.edit.points;
                            if (pts.length <= dlg.pointMin) return;
                            var np = pts.slice(); np.splice(index, 1);
                            dlg.change("points", np);
                        }
                    }
                }
            }

            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                visible: dlg.edit !== null
                text: (dlg.isLine ? qsTr("Drag the line or its points to place it.") : qsTr("Drag the zone to move it, or its corners to shape it."))
                      + " " + qsTr("Double-click an edge to add a point (up to %1); right-click a point to remove it (at least %2).")
                              .arg(dlg.pointMax).arg(dlg.pointMin)
                color: Theme.textMuted; font.pixelSize: 12
            }
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                visible: dlg.edit === null
                text: dlg.items.length === 0 ? qsTr("No rules yet. Click Add to draw one.") : qsTr("Pick a rule to edit it.")
                color: Theme.textMuted; font.pixelSize: 13
            }

            ScrollView {
                id: formScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: dlg.edit !== null
                clip: true
                contentWidth: availableWidth

                GridLayout {
                    width: formScroll.availableWidth
                    columns: 2
                    columnSpacing: Theme.spacing * 2
                    rowSpacing: Theme.spacing

                    Text { text: qsTr("Name"); color: Theme.text; font.pixelSize: 13 }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        AppTextField {
                            Layout.fillWidth: true
                            maximumLength: 31
                            enabled: !dlg.busy
                            text: dlg.edit ? dlg.edit.name : ""
                            onTextEdited: dlg.change("name", text)
                        }
                        Text { text: qsTr("1 to 31 characters, without two spaces in a row.")
                               color: Theme.textMuted; font.pixelSize: 11 }
                    }

                    Text { visible: dlg.isLine; text: qsTr("Direction"); color: Theme.text; font.pixelSize: 13 }
                    RowLayout {
                        visible: dlg.isLine
                        spacing: Theme.spacing
                        // Both -> clockwise -> antiClockwise -> both.
                        TxtBtn {
                            active: !dlg.busy
                            text: !dlg.edit ? "" : dlg.edit.direction === "clockwise" ? qsTr("Clockwise")
                                 : dlg.edit.direction === "antiClockwise" ? qsTr("Anti-clockwise") : qsTr("Both directions")
                            onClicked: {
                                var d = dlg.edit.direction;
                                dlg.change("direction", d === "both" ? "clockwise" : d === "clockwise" ? "antiClockwise" : "both");
                                dlg.status = qsTr("Triggering direction switched.");
                            }
                        }
                        Text { text: qsTr("The arrows show which way crossing the line triggers the alarm.")
                               color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap }
                    }

                    Text { visible: dlg.hasAi; text: qsTr("Detection Type"); color: Theme.text; font.pixelSize: 13 }
                    RowLayout {
                        visible: dlg.hasAi
                        spacing: Theme.spacing
                        Repeater {
                            model: [{ v: "people", t: qsTr("Person") }, { v: "vehicle", t: qsTr("Vehicle") },
                                    { v: "dog_cat", t: qsTr("Animal") }]
                            CheckBox {
                                id: aiBox
                                required property var modelData
                                enabled: !dlg.busy
                                text: modelData.t
                                indicator: Rectangle {
                                    implicitWidth: 18; implicitHeight: 18
                                    anchors.verticalCenter: parent.verticalCenter
                                    radius: 4
                                    color: aiBox.checked ? Theme.accent : Theme.surfaceAlt
                                    border.color: aiBox.checked ? Theme.accent : Theme.border
                                    Text {
                                        anchors.centerIn: parent
                                        text: "\u2713"; visible: aiBox.checked
                                        color: Theme.window; font.pixelSize: 12; font.bold: true
                                    }
                                }
                                contentItem: Text {
                                    text: aiBox.text
                                    color: Theme.text
                                    font.pixelSize: 12
                                    leftPadding: aiBox.indicator.width + 8
                                    verticalAlignment: Text.AlignVCenter
                                }
                                checked: dlg.edit && dlg.edit.aiType ? dlg.edit.aiType.indexOf(modelData.v) >= 0 : false
                                onToggled: {
                                    var cur = (dlg.edit.aiType || []).slice();
                                    var at = cur.indexOf(modelData.v);
                                    if (checked && at < 0) cur.push(modelData.v);
                                    if (!checked && at >= 0) cur.splice(at, 1);
                                    if (cur.length === 0) { // at least one
                                        checked = true;
                                        dlg.error = qsTr("Please select at least one option.");
                                        return;
                                    }
                                    dlg.change("aiType", cur);
                                }
                            }
                        }
                    }

                    Text { visible: dlg.delayKey !== ""; text: qsTr("Alarm Delay"); color: Theme.text; font.pixelSize: 13 }
                    ColumnLayout {
                        visible: dlg.delayKey !== ""
                        Layout.fillWidth: true
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            Slider {
                                id: delaySlider
                                Layout.fillWidth: true
                                enabled: !dlg.busy
                                from: dlg.delayRange().min; to: dlg.delayRange().max; stepSize: 1
                                value: dlg.edit && dlg.delayKey !== "" ? (dlg.edit[dlg.delayKey] || 0) : 0
                                onMoved: dlg.change(dlg.delayKey, Math.round(value))
                            }
                            Text { text: qsTr("%1 s").arg(dlg.edit && dlg.delayKey !== "" ? dlg.edit[dlg.delayKey] : 0)
                                   color: Theme.text; font.pixelSize: 12; Layout.preferredWidth: 40 }
                        }
                        Text { text: dlg.delayDescription(); color: Theme.textMuted; font.pixelSize: 11
                               Layout.fillWidth: true; wrapMode: Text.WordWrap }
                    }

                    Text { text: qsTr("Sensitivity"); color: Theme.text; font.pixelSize: 13 }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            Slider {
                                Layout.fillWidth: true
                                enabled: !dlg.busy
                                from: 0; to: 100; stepSize: 1
                                value: dlg.edit ? dlg.edit.sensitivity : 50
                                onMoved: dlg.change("sensitivity", Math.round(value))
                            }
                            Text { text: dlg.edit ? dlg.edit.sensitivity : ""; color: Theme.text; font.pixelSize: 12
                                   Layout.preferredWidth: 40 }
                        }
                        Text { text: dlg.sensitivityDescription(); color: Theme.textMuted; font.pixelSize: 11
                               Layout.fillWidth: true; wrapMode: Text.WordWrap }
                    }

                    // Sizes as frame fractions, at most half the frame.
                    Text { visible: !dlg.hasAi && dlg.cfg.supportTargetSize === true
                           text: qsTr("Object Size"); color: Theme.text; font.pixelSize: 13 }
                    ColumnLayout {
                        visible: !dlg.hasAi && dlg.cfg.supportTargetSize === true
                        Layout.fillWidth: true
                        spacing: 4
                        Text { text: qsTr("Filter out detection objects by size. Percent of the picture; 0 means no limit.")
                               color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap }
                        GridLayout {
                            columns: 2
                            columnSpacing: Theme.spacing
                            Repeater {
                                model: [{ k: "minTargetWidth", t: qsTr("Min width") }, { k: "maxTargetWidth", t: qsTr("Max width") },
                                        { k: "minTargetHeight", t: qsTr("Min height") }, { k: "maxTargetHeight", t: qsTr("Max height") }]
                                RowLayout {
                                    required property var modelData
                                    spacing: 4
                                    Text { text: modelData.t; color: Theme.text; font.pixelSize: 12 }
                                    AppSpinBox {
                                        from: 0; to: 50; editable: true
                                        enabled: !dlg.busy
                                        value: dlg.edit ? Math.round((dlg.edit[modelData.k] || 0) * 100) : 0
                                        onValueModified: dlg.change(modelData.k, value / 100)
                                    }
                                }
                            }
                        }
                    }

                    Item { Layout.columnSpan: 2; implicitHeight: 1 }
                }
            }

            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                visible: text !== ""
                text: dlg.error !== "" ? dlg.error : dlg.issue()
                color: Theme.dangerText; font.pixelSize: 12
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing

                TxtBtn {
                    visible: dlg.edit !== null && dlg.sel >= 0
                    text: dlg.confirmDelete ? qsTr("Delete this zone?")
                                            : (dlg.isLine ? qsTr("Delete Fence") : qsTr("Delete Zone"))
                    edge: Theme.dangerBorder
                    active: !dlg.busy
                    onClicked: {
                        if (!dlg.confirmDelete) { dlg.confirmDelete = true; return; }
                        dlg.confirmDelete = false;
                        dlg.send("delete", dlg.items[dlg.sel]);
                    }
                }
                TxtBtn {
                    visible: dlg.edit !== null
                    text: qsTr("Reset shape")
                    active: !dlg.busy
                    onClicked: dlg.resetShape()
                }
                BusyIndicator { running: dlg.busy; visible: dlg.busy; implicitWidth: 24; implicitHeight: 24 }
                Text { text: dlg.status; color: dlg.error !== "" ? Theme.dangerText : Theme.textMuted; font.pixelSize: 12 }
                Item { Layout.fillWidth: true }
                TxtBtn { text: qsTr("Cancel"); onClicked: dlg.close() }
                TxtBtn { text: qsTr("Apply"); active: !dlg.busy && (dlg.edit === null || dlg.issue() === "")
                         onClicked: dlg.apply(false) }
                TxtBtn { text: qsTr("Save & Close"); edge: Theme.accent
                         active: !dlg.busy && (dlg.edit === null || dlg.issue() === "")
                         onClicked: dlg.apply(true) }
            }
        }
    }
}
