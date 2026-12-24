import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Customer Flow Analysis rules: People Counting (flowCross / flowCrossHost)
// and Zone Crowd Monitoring (flowRegion / flowRegionHost), on the shared
// Smart AI rule editor: up to the reply's maxNum rules, each saved on its own
// (op add / modify / delete), new rules at the first free location with index
// max+1, "Fence N" / "Area N", and the device's defConfig ("initial") times,
// upload and OSD fields.
// - People Counting draws a zone (areaPoints) with a counting line inside
//   (crossPoints) and a fence direction (default clockwise, zone 0.25-0.75
//   square, line 0.25..0.75 at y 0.5). Shape issues (messages per): zone
//   self-intersection, line self-intersection, a reflex (concave) zone corner
//   or line joint, and two adjacent line points on the same zone edge.
// - Zone Crowd Monitoring draws a zone (pointList; checks only self
//   intersection) with Short Stay Filter (delayTime 0-300 s) and the crowd
//   density alarm.
// - Changing a saved shape asks first ("Delete History & Save", checked by
//   default): with it the history goes first (flowDataDelete, type cross;
//   region with indexMap 1 << location). Deleting the last rule then switches
//   the application off (cross enable 0, region enableMap 0).
// The time range, OSD and crowd density rows below use startTime / endTime in
// hours and regionAlarm enable / type / three levels.
AppDialog {
    id: dlg
    form: true
    width: Math.min(1100, (Overlay.overlay ? Overlay.overlay.width : 1100) - 80)
    height: Math.min(820, (Overlay.overlay ? Overlay.overlay.height : 820) - 60)

    property int deviceRow: -1
    property string kind: ""
    property var cfg: ({})
    property var items: []
    property int sel: -1
    property var edit: null
    property bool dirty: false
    property string snapshotPath: ""
    property real imgAspect: 16 / 9
    property bool busy: false
    property string pendingOp: ""
    property int pendingLocation: -1
    property var pendingAfter: null     // a write to send once this one succeeded
    property string status: ""
    property string error: ""
    property bool confirmDelete: false
    property bool confirmShape: false // The question is showing
    property bool deleteHistory: true
    property bool closeAfter: false

    readonly property bool isCross: kind.indexOf("flowCross") === 0
    readonly property bool isHost: kind.indexOf("Host") > 0
    readonly property int maxNum: cfg && cfg.maxNum ? cfg.maxNum : 0
    readonly property var initial: cfg && cfg.initial ? cfg.initial : ({})
    // Reply limits; when a device leaves one out, a 4-corner zone or 2-point
    // line is drawn, in 8 point slots.
    readonly property int areaMin: isCross ? (cfg.areaPointMinNum || 3) : (cfg.pointMinNum || 3)
    readonly property int areaMax: isCross ? (cfg.areaPointMaxNum || 8) : (cfg.pointMaxNum || 8)
    readonly property int lineMin: cfg.crossPointMinNum || 2
    readonly property int lineMax: cfg.crossPointMaxNum || 8
    readonly property string areaKey: isCross ? "areaPoints" : "points"
    readonly property var colors: ["#9254DE", "#F6AB59", "#0CC477"]
    readonly property var defaultArea: [{ x: 0.25, y: 0.25 }, { x: 0.75, y: 0.25 }, { x: 0.75, y: 0.75 }, { x: 0.25, y: 0.75 }]
    readonly property var defaultLine: [{ x: 0.25, y: 0.5 }, { x: 0.75, y: 0.5 }]

    title: isCross ? qsTr("People Counting") : qsTr("Zone Crowd Monitoring")
    onItemsChanged: overlay.requestPaint()
    onEditChanged: overlay.requestPaint()

    function colorOf(loc) { return colors[((loc % colors.length) + colors.length) % colors.length]; }
    function copyItem(it) { return JSON.parse(JSON.stringify(it)); }
    function deleteFeature() { return isHost ? "flowDataDeleteHost" : "flowDataDelete"; }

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
        pendingAfter = null;
        status = "";
        error = "";
        confirmDelete = false;
        confirmShape = false;
        closeAfter = false;
        snapshotPath = "";
        imgAspect = 16 / 9;
        if (items.length > 0)
            select(0);
        open();
        Devices.snapshot(row);
    }
    function select(i) {
        sel = i;
        edit = i >= 0 && i < items.length ? copyItem(items[i]) : null;
        dirty = false;
        confirmDelete = false;
        confirmShape = false;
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
        var ini = initial;
        var it = { location: loc, index: idx + 1, aiType: ["people"],
                   startHour: ini.startHour || 0, endHour: ini.endHour || 0,
                   uploadEnable: ini.uploadEnable || 0, uploadType: ini.uploadType || "",
                   uploadInterval: ini.uploadInterval || 30,
                   osdEnable: ini.osdEnable || 0, osdTypeMap: ini.osdTypeMap || 0 };
        if (isCross) {
            it.name = "Fence " + (loc + 1);
            it.direction = "clockwise";
            it.areaPoints = defaultArea;
            it.crossPoints = defaultLine;
        } else {
            it.name = "Area " + (loc + 1);
            it.points = defaultArea;
            it.delayTime = ini.delayTime || 0;
            var ra = ini.regionAlarm || ({});
            it.regionAlarm = { enable: ra.enable || 0, type: ra.type || "", countThreshold: ra.countThreshold || 0,
                               dutyThreshold: 1, durationThreshold: 1 };
        }
        sel = -1;
        edit = it;
        dirty = true;
        confirmDelete = false;
        confirmShape = false;
        error = "";
        overlay.requestPaint();
    }
    function change(key, v) {
        var e = Object.assign({}, edit);
        e[key] = v;
        edit = e;
        dirty = true;
        error = "";
        confirmShape = false;
        overlay.requestPaint();
    }
    function changeAlarm(key, v) {
        var ra = Object.assign({}, edit.regionAlarm || ({}));
        ra[key] = v;
        change("regionAlarm", ra);
    }
    function resetShape() {
        var e = Object.assign({}, edit);
        e[areaKey] = defaultArea;
        if (isCross) { e.crossPoints = defaultLine; e.direction = "clockwise"; }
        edit = e;
        dirty = true;
        confirmShape = false;
        overlay.requestPaint();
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
    function selfIntersects(pts, closed) {
        var n = pts.length;
        if (n < 3) return false;
        var segs = closed ? n : n - 1;
        for (var i = 0; i < segs; i++)
            for (var j = i + 1; j < segs; j++) {
                if (j === i + 1 || (closed && i === 0 && j === n - 1)) continue;
                if (segmentsCross(pts[i], pts[(i + 1) % n], pts[j], pts[(j + 1) % n])) return true;
            }
        return false;
    }
    function signedArea(p) {
        var s = 0;
        for (var i = 0; i < p.length; i++) { var q = p[(i + 1) % p.length]; s += p[i].x * q.y - p[i].y * q.x; }
        return 0.5 * s;
    }
    function isReflex(p, i, o) {
        var n = p.length, a = p[(i - 1 + n) % n], b = p[i], c = p[(i + 1) % n];
        var z = (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x);
        return Math.abs(z) > 1e-9 && (o > 0 ? z < 0 : z > 0);
    }
    function hasReflex(p, closed) {
        if (p.length < 3) return false;
        var s = signedArea(p), o = s > 0 ? 1 : s < 0 ? -1 : 0;
        if (o === 0) return false;
        for (var i = closed ? 0 : 1; i < (closed ? p.length : p.length - 1); i++)
            if (isReflex(p, i, o)) return true;
        return false;
    }
    function onEdge(pt, area) {
        var best = -1, bestD = Number.MAX_VALUE, bestT = 0;
        for (var i = 0; i < area.length; i++) {
            var a = area[i], b = area[(i + 1) % area.length];
            var dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
            var t = l2 > 0 ? Math.max(0, Math.min(1, ((pt.x - a.x) * dx + (pt.y - a.y) * dy) / l2)) : 0;
            var d = Math.hypot(pt.x - (a.x + t * dx), pt.y - (a.y + t * dy));
            if (d < bestD) { bestD = d; best = i; bestT = t; }
        }
        var eps = 1e-6;
        return { edge: best, on: bestD <= eps && bestT > eps && bestT < 1 - eps };
    }
    function lineOnAreaEdge(line, area) {
        if (line.length < 2 || area.length < 3) return false;
        for (var i = 0; i + 1 < line.length; i++) {
            var a = onEdge(line[i], area), b = onEdge(line[i + 1], area);
            if (a.on && b.on && a.edge === b.edge) return true;
        }
        return false;
    }
    function shapeIssue() {
        var area = edit[areaKey] || [];
        if (selfIntersects(area, true)) return qsTr("The lines cross each other. Move them apart.");
        if (!isCross) return "";
        var line = edit.crossPoints || [];
        if (selfIntersects(line, false)) return qsTr("The lines cross each other. Move them apart.");
        if (hasReflex(area, true) || hasReflex(line, false))
            return qsTr("One corner points inward. Pull it out until the shape has no dent.");
        if (lineOnAreaEdge(line, area))
            return qsTr("The line has to join two different sides of the zone.");
        return "";
    }
    function issue() {
        if (!edit) return "";
        var n = nameIssue(edit.name);
        if (n !== "") return n;
        return shapeIssue();
    }
    function shapeOf(it) {
        return isCross ? JSON.stringify([it.areaPoints, it.crossPoints, it.direction]) : JSON.stringify(it.points);
    }

    function send(op, item, extra) {
        var it = Object.assign({}, item);
        it.name = (it.name || "").trim();
        busy = true;
        status = "";
        error = "";
        pendingOp = op;
        pendingLocation = it.location;
        var v = Object.assign({ "op": op, "item": it }, extra || ({}));
        Devices.writeFeature(deviceRow, kind, v);
    }
    function sendModify() {
        send("modify", edit);
        status = qsTr("Saving…");
    }
    function apply(close) {
        if (busy) return;
        if (!edit || !dirty) {
            status = qsTr("No changes to save.");
            if (close) dlg.close();
            return;
        }
        if (issue() !== "") return;
        closeAfter = close;
        if (sel < 0) {
            send("add", edit);
            status = qsTr("Saving…");
            return;
        }
        var orig = items[sel];
        if (JSON.stringify(orig) === JSON.stringify(edit)) {
            status = qsTr("Saved");
            if (close) dlg.close();
            return;
        }
        if (shapeOf(orig) !== shapeOf(edit)) {
            deleteHistory = true;
            confirmShape = true;
            return;
        }
        sendModify();
    }
    function confirmShapeSave() {
        confirmShape = false;
        if (!deleteHistory) { sendModify(); return; }
        busy = true;
        status = qsTr("Saving…");
        pendingOp = "history";
        var v = { "type": isCross ? "cross" : "region" };
        if (!isCross) v.indexMap = 1 << items[sel].location;
        Devices.writeFeature(deviceRow, deleteFeature(), v);
    }
    function removeSelected() {
        var it = items[sel];
        // Deleting the last rule switches the application off, with the
        // store's first rule.
        if (items.length === 1)
            pendingAfter = isCross ? { "op": "switch", "enable": false, "item": it }
                                   : { "op": "switch", "enableMap": 0, "item": it };
        send("delete", it);
    }

    Connections {
        target: Devices
        function onSnapshotSaved(row, path) { if (row === dlg.deviceRow) dlg.snapshotPath = path; }
        function onFeatureLoaded(row, name, value, supported) {
            if (!dlg.visible || row !== dlg.deviceRow || name !== dlg.kind || !supported || !value) return;
            dlg.cfg = value;
            dlg.items = value.items || [];
            if (dlg.pendingOp === "" || dlg.pendingOp === "history" || dlg.pendingAfter) return;
            var at = -1;
            for (var i = 0; i < dlg.items.length; i++)
                if (dlg.items[i].location === dlg.pendingLocation) at = i;
            if (dlg.pendingOp === "delete" || at < 0)
                dlg.select(dlg.items.length > 0 ? 0 : -1);
            else
                dlg.select(at);
        }
        function onSettingApplied(row, command, ok, err) {
            if (row !== dlg.deviceRow) return;
            if (command === "feature:" + dlg.deleteFeature() && dlg.pendingOp === "history") {
                if (!ok) {
                    dlg.busy = false;
                    dlg.pendingOp = "";
                    dlg.status = "";
                    dlg.error = qsTr("Operation failed. Please try again.");
                    return;
                }
                dlg.sendModify();
                return;
            }
            if (command !== "feature:" + dlg.kind) return;
            if (ok && dlg.pendingAfter) {
                var next = dlg.pendingAfter;
                dlg.pendingAfter = null;
                dlg.pendingOp = "switch";
                Devices.writeFeature(dlg.deviceRow, dlg.kind, next);
                return;
            }
            dlg.pendingAfter = null;
            var wasDelete = dlg.pendingOp === "delete" || dlg.pendingOp === "switch";
            dlg.busy = false;
            dlg.status = ok ? qsTr("Saved") : "";
            dlg.error = ok ? "" : (err || qsTr("Operation failed. Please try again."));
            dlg.pendingOp = "";
            if (ok && wasDelete) dlg.select(dlg.items.length > 0 ? 0 : -1);
            if (ok && dlg.closeAfter) dlg.close();
            dlg.closeAfter = false;
        }
    }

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
    component Label2: Text { color: Theme.text; font.pixelSize: 13 }
    component Hint: Text { color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap }
    component Check: CheckBox {
        id: cb
        indicator: Rectangle {
            implicitWidth: 18; implicitHeight: 18
            anchors.verticalCenter: parent.verticalCenter
            radius: 4
            color: cb.checked ? Theme.accent : Theme.surfaceAlt
            border.color: cb.checked ? Theme.accent : Theme.border
            Text { anchors.centerIn: parent; text: "\u2713"; visible: cb.checked
                   color: Theme.window; font.pixelSize: 12; font.bold: true }
        }
        contentItem: Text { text: cb.text; color: Theme.text; font.pixelSize: 12
                            leftPadding: cb.indicator.width + 8; verticalAlignment: Text.AlignVCenter }
    }

    RowLayout {
        anchors.fill: parent
        spacing: Theme.spacing * 2

        // Rule list.
        ColumnLayout {
            Layout.preferredWidth: 230
            Layout.fillHeight: true
            spacing: Theme.spacing

            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: dlg.isCross ? qsTr("Draw a zone with a line in it. Everyone who crosses the line is counted.")
                                  : qsTr("Draw a zone to see how many people enter and leave it and how long they stay. Good for finding busy spots.")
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
                    color: dlg.sel === index || rh.hovered ? Theme.surfaceAlt : "transparent"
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
                    text: dlg.isCross ? qsTr("New counting line") : qsTr("New crowd zone")
                    active: !dlg.busy && dlg.maxNum > dlg.items.length && !(dlg.edit !== null && dlg.sel < 0)
                    onClicked: dlg.startAdd()
                }
            }
            Text {
                visible: dlg.maxNum > 0
                text: qsTr("%1 of %2").arg(dlg.items.length).arg(dlg.maxNum)
                color: Theme.textMuted; font.pixelSize: 12
            }
            Item { Layout.fillHeight: true }
        }

        // Editor.
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spacing

            Text {
                visible: dlg.edit !== null
                text: dlg.sel < 0 ? (dlg.isCross ? qsTr("New counting line") : qsTr("New crowd zone"))
                                  : (dlg.isCross ? qsTr("Change counting line") : qsTr("Change crowd zone"))
                color: Theme.text; font.pixelSize: 13; font.bold: true
            }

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
                    // The fence direction arrows, as the Smart AI line editor
                    // draws them: left of p1->p2 for anticlockwise, right for clockwise.
                    function arrows(ctx, pts, dir, col) {
                        for (var i = 0; i + 1 < pts.length; i++) {
                            var ax = pts[i].x * width, ay = pts[i].y * height;
                            var bx = pts[i + 1].x * width, by = pts[i + 1].y * height;
                            var len = Math.hypot(bx - ax, by - ay);
                            if (len < 1) continue;
                            var s = dir === "clockwise" ? -1 : 1;
                            var ux = (by - ay) / len * s, uy = -(bx - ax) / len * s;
                            var mx = (ax + bx) / 2, my = (ay + by) / 2;
                            var tx = mx + ux * 30, ty = my + uy * 30, bx2 = mx + ux * 11, by2 = my + uy * 11;
                            ctx.beginPath();
                            ctx.moveTo(bx2, by2); ctx.lineTo(tx, ty);
                            ctx.moveTo(tx, ty); ctx.lineTo(tx - ux * 7 + uy * 5, ty - uy * 7 - ux * 5);
                            ctx.moveTo(tx, ty); ctx.lineTo(tx - ux * 7 - uy * 5, ty - uy * 7 + ux * 5);
                            ctx.strokeStyle = col; ctx.lineWidth = 2.5; ctx.stroke();
                        }
                    }
                    function draw(ctx, it, alpha, lw) {
                        var c = dlg.colorOf(it.location);
                        ctx.globalAlpha = alpha;
                        shape(ctx, it[dlg.areaKey] || [], true);
                        ctx.globalAlpha = alpha * 0.2; ctx.fillStyle = c; ctx.fill();
                        ctx.globalAlpha = alpha;
                        ctx.strokeStyle = c; ctx.lineWidth = lw; ctx.stroke();
                        if (dlg.isCross) {
                            shape(ctx, it.crossPoints || [], false);
                            ctx.strokeStyle = "white"; ctx.lineWidth = lw; ctx.stroke();
                            arrows(ctx, it.crossPoints || [], it.direction, "white");
                        }
                        ctx.globalAlpha = 1;
                    }
                    onPaint: {
                        var ctx = getContext("2d");
                        ctx.reset();
                        for (var i = 0; i < dlg.items.length; i++)
                            if (i !== dlg.sel) draw(ctx, dlg.items[i], 0.45, 2);
                        if (dlg.edit) draw(ctx, dlg.edit, 1, 3);
                    }
                }

                // Drag the zone (or the line) to move it; double-click an
                // edge to add a point there.
                MouseArea {
                    anchors.fill: parent
                    enabled: dlg.edit !== null && !dlg.busy
                    preventStealing: true
                    property string target: ""
                    property point start
                    property var pts0: []
                    function nearestSegment(pts, closed, px, py, maxD) {
                        var best = -1, bestD = maxD;
                        var segs = closed ? pts.length : pts.length - 1;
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
                    function inside(pts, px, py) {
                        var c = false;
                        for (var i = 0, j = pts.length - 1; i < pts.length; j = i++) {
                            var xi = pts[i].x * width, yi = pts[i].y * height, xj = pts[j].x * width, yj = pts[j].y * height;
                            if ((yi > py) !== (yj > py) && px < (xj - xi) * (py - yi) / (yj - yi) + xi) c = !c;
                        }
                        return c;
                    }
                    cursorShape: target !== "" ? Qt.ClosedHandCursor : Qt.ArrowCursor
                    onPressed: (e) => {
                        target = "";
                        if (dlg.isCross && nearestSegment(dlg.edit.crossPoints || [], false, e.x, e.y, 12) >= 0)
                            target = "crossPoints";
                        else if (inside(dlg.edit[dlg.areaKey] || [], e.x, e.y))
                            target = dlg.areaKey;
                        start = Qt.point(e.x, e.y);
                        pts0 = target !== "" ? (dlg.edit[target] || []).slice() : [];
                    }
                    onPositionChanged: (e) => {
                        if (target === "") return;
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
                        dlg.change(target, np);
                    }
                    onReleased: target = ""
                    onDoubleClicked: (e) => {
                        var key = dlg.areaKey, closed = true, max = dlg.areaMax;
                        var best = -1;
                        if (dlg.isCross) {
                            best = nearestSegment(dlg.edit.crossPoints || [], false, e.x, e.y, 14);
                            if (best >= 0) { key = "crossPoints"; closed = false; max = dlg.lineMax; }
                        }
                        if (best < 0) best = nearestSegment(dlg.edit[key] || [], closed, e.x, e.y, 14);
                        var pts = dlg.edit[key] || [];
                        if (best < 0 || pts.length >= max) return;
                        var np = pts.slice();
                        np.splice(best + 1, 0, { x: e.x / width, y: e.y / height });
                        dlg.change(key, np);
                    }
                }

                // Point handles: drag to move, right-click to remove.
                Repeater {
                    model: dlg.isCross ? [dlg.areaKey, "crossPoints"] : [dlg.areaKey]
                    Item {
                        id: handleSet
                        required property string modelData
                        readonly property bool isLine: modelData === "crossPoints"
                        anchors.fill: parent
                        Repeater {
                            model: dlg.edit && dlg.edit[handleSet.modelData] ? dlg.edit[handleSet.modelData].length : 0
                            ResizeHandle {
                                required property int index
                                readonly property var pts: dlg.edit && dlg.edit[handleSet.modelData] ? dlg.edit[handleSet.modelData] : []
                                readonly property var pt: index < pts.length ? pts[index] : ({ x: 0, y: 0 })
                                area: stage
                                active: !dlg.busy
                                x: pt.x * stage.width - width / 2
                                y: pt.y * stage.height - height / 2
                                color: handleSet.isLine ? "white" : (dlg.edit ? dlg.colorOf(dlg.edit.location) : Theme.accent)
                                border.color: handleSet.isLine ? (dlg.edit ? dlg.colorOf(dlg.edit.location) : Theme.accent) : "white"
                                border.width: 2
                                cursorShape: Qt.SizeAllCursor
                                property point p0
                                onStarted: p0 = Qt.point(pt.x, pt.y)
                                onMoved: (dx, dy) => {
                                    var np = pts.slice();
                                    np[index] = { x: Math.max(0, Math.min(1, p0.x + dx / stage.width)),
                                                  y: Math.max(0, Math.min(1, p0.y + dy / stage.height)) };
                                    dlg.change(handleSet.modelData, np);
                                }
                                onRightClicked: {
                                    if (pts.length <= (handleSet.isLine ? dlg.lineMin : dlg.areaMin)) return;
                                    var np = pts.slice(); np.splice(index, 1);
                                    dlg.change(handleSet.modelData, np);
                                }
                            }
                        }
                    }
                }
            }

            Hint {
                visible: dlg.edit !== null
                text: (dlg.isCross ? qsTr("Drag the zone or the counting line to move them, or their points to shape them.")
                                   : qsTr("Drag the zone to move it, or its corners to shape it."))
                      + " " + qsTr("Double-click an edge to add a point; right-click a point to remove it.")
            }
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                visible: dlg.edit === null
                text: dlg.items.length === 0 ? qsTr("No rules yet. Add one to draw it.") : qsTr("Pick a rule to edit it.")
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

                    Label2 { text: qsTr("Name") }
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
                        Hint { text: qsTr("1 to 31 characters, without two spaces in a row.") }
                    }

                    Label2 { visible: dlg.isCross; text: qsTr("Direction") }
                    RowLayout {
                        visible: dlg.isCross
                        spacing: Theme.spacing
                        TxtBtn {
                            active: !dlg.busy
                            text: dlg.edit && dlg.edit.direction === "anticlockwise" ? qsTr("Anti-clockwise") : qsTr("Clockwise")
                            onClicked: {
                                dlg.change("direction", dlg.edit.direction === "anticlockwise" ? "clockwise" : "anticlockwise");
                                dlg.status = qsTr("Triggering direction switched.");
                            }
                        }
                        Hint { text: qsTr("The arrows show the crossing direction that is counted.") }
                    }

                    // OSD Data Display.
                    Label2 { text: qsTr("OSD Data Display") }
                    RowLayout {
                        spacing: Theme.spacing
                        ToggleSwitch {
                            enabled: !dlg.busy
                            checked: dlg.edit ? dlg.edit.osdEnable !== 0 : false
                            onToggled: (on) => dlg.change("osdEnable", on ? 1 : 0)
                        }
                        Check {
                            id: osdBit
                            enabled: !dlg.busy && dlg.edit !== null && dlg.edit.osdEnable !== 0
                            text: dlg.isCross ? qsTr("Pass By") : qsTr("Occupancy")
                            checked: dlg.edit ? ((dlg.edit.osdTypeMap >> 2) & 1) === 1 : false
                            onToggled: dlg.change("osdTypeMap", checked ? (dlg.edit.osdTypeMap | 4) : (dlg.edit.osdTypeMap & ~4))
                        }
                    }

                    // Time range: startTime / endTime in hours.
                    Label2 { text: qsTr("Time Period") }
                    RowLayout {
                        spacing: Theme.spacing
                        AppSpinBox {
                            from: 0; to: 23; editable: true; enabled: !dlg.busy
                            value: dlg.edit ? dlg.edit.startHour : 0
                            textFromValue: function(v) { return (v < 10 ? "0" : "") + v + ":00"; }
                            valueFromText: function(t) { return parseInt(t, 10) || 0; }
                            onValueModified: dlg.change("startHour", value)
                        }
                        Text { text: "–"; color: Theme.text }
                        AppSpinBox {
                            from: 0; to: 23; editable: true; enabled: !dlg.busy
                            value: dlg.edit ? dlg.edit.endHour : 0
                            textFromValue: function(v) { return (v < 10 ? "0" : "") + v + ":00"; }
                            valueFromText: function(t) { return parseInt(t, 10) || 0; }
                            onValueModified: dlg.change("endHour", value)
                        }
                    }

                    // Short Stay Filter (0-300 s).
                    Label2 { visible: !dlg.isCross; text: qsTr("Short Stay Filter") }
                    RowLayout {
                        visible: !dlg.isCross
                        spacing: 4
                        AppSpinBox {
                            from: 0; to: 300; editable: true; enabled: !dlg.busy
                            value: dlg.edit && dlg.edit.delayTime !== undefined ? dlg.edit.delayTime : 0
                            onValueModified: dlg.change("delayTime", value)
                        }
                        Text { text: qsTr("s"); color: Theme.text; font.pixelSize: 12 }
                    }

                    // Crowd density alarm: enable, type and three levels.
                    Label2 { visible: !dlg.isCross; text: qsTr("Crowd Density Level"); Layout.alignment: Qt.AlignTop; topPadding: 4 }
                    ColumnLayout {
                        visible: !dlg.isCross
                        Layout.fillWidth: true
                        spacing: 4
                        readonly property var ra: dlg.edit && dlg.edit.regionAlarm ? dlg.edit.regionAlarm : ({})
                        RowLayout {
                            spacing: Theme.spacing
                            ToggleSwitch {
                                enabled: !dlg.busy
                                checked: parent.parent.ra.enable ? true : false
                                onToggled: (on) => dlg.changeAlarm("enable", on ? 1 : 0)
                            }
                            AppComboBox {
                                id: raType
                                enabled: !dlg.busy && parent.parent.ra.enable ? true : false
                                readonly property var keys: ["population", "areaRatio", "stayDuration"]
                                model: [qsTr("People count"), qsTr("Area ratio"), qsTr("Stay duration")]
                                currentIndex: Math.max(0, keys.indexOf(parent.parent.ra.type || "population"))
                                onActivated: (i) => dlg.changeAlarm("type", keys[i])
                            }
                        }
                        Repeater {
                            model: [{ k: "countThreshold", t: qsTr("Level 1") }, { k: "dutyThreshold", t: qsTr("Level 2") },
                                    { k: "durationThreshold", t: qsTr("Level 3") }]
                            RowLayout {
                                required property var modelData
                                spacing: Theme.spacing
                                Text { text: modelData.t; color: Theme.text; font.pixelSize: 12; Layout.preferredWidth: 60 }
                                AppSpinBox {
                                    from: 0; to: 9999; editable: true
                                    enabled: !dlg.busy && dlg.edit && dlg.edit.regionAlarm && dlg.edit.regionAlarm.enable ? true : false
                                    value: dlg.edit && dlg.edit.regionAlarm ? (dlg.edit.regionAlarm[modelData.k] || 0) : 0
                                    onValueModified: dlg.changeAlarm(modelData.k, value)
                                }
                            }
                        }
                    }

                    Item { Layout.columnSpan: 2; implicitHeight: 1 }
                }
            }

            // asked before saving a changed shape.
            Rectangle {
                visible: dlg.confirmShape
                Layout.fillWidth: true
                implicitHeight: confirmCol.implicitHeight + 16
                radius: Theme.radius
                color: Theme.surfaceAlt
                border.color: Theme.border
                ColumnLayout {
                    id: confirmCol
                    anchors.fill: parent; anchors.margins: 8
                    spacing: 6
                    Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.text; font.pixelSize: 12
                           text: qsTr("You changed the area, so new counts may not compare with old ones. Save it?") }
                    RowLayout {
                        spacing: Theme.spacing
                        Check {
                            id: delHist
                            checked: dlg.deleteHistory
                            onToggled: dlg.deleteHistory = checked
                            text: qsTr("Delete History & Save")
                        }
                        Item { Layout.fillWidth: true }
                        TxtBtn { text: qsTr("Cancel"); onClicked: dlg.confirmShape = false }
                        TxtBtn { text: qsTr("OK"); edge: Theme.accent; onClicked: dlg.confirmShapeSave() }
                    }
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
                                            : (dlg.isCross ? qsTr("Delete Fence") : qsTr("Delete Zone"))
                    edge: Theme.dangerBorder
                    active: !dlg.busy
                    onClicked: {
                        if (!dlg.confirmDelete) { dlg.confirmDelete = true; return; }
                        dlg.confirmDelete = false;
                        dlg.removeSelected();
                    }
                }
                TxtBtn {
                    visible: dlg.edit !== null
                    text: qsTr("Reset shape")
                    active: !dlg.busy
                    onClicked: dlg.resetShape()
                }
                BusyIndicator { running: dlg.busy; visible: dlg.busy; implicitWidth: 24; implicitHeight: 24 }
                Text { text: dlg.status; color: Theme.textMuted; font.pixelSize: 12 }
                Item { Layout.fillWidth: true }
                TxtBtn { text: qsTr("Cancel"); onClicked: dlg.close() }
                TxtBtn { text: qsTr("Apply"); active: !dlg.busy && !dlg.confirmShape && (dlg.edit === null || dlg.issue() === "")
                         onClicked: dlg.apply(false) }
                TxtBtn { text: qsTr("Save & Close"); edge: Theme.accent
                         active: !dlg.busy && !dlg.confirmShape && (dlg.edit === null || dlg.issue() === "")
                         onClicked: dlg.apply(true) }
            }
        }
    }
}
