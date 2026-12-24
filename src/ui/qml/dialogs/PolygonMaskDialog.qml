import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "PolygonMask.js" as Poly

// Privacy masks as polygons (feature polygonMask, wire 820/821; with its
// polygon). Areas are convex, 4 corners or more, in pixels of the main stream
// (feature encodeCfg), whose size goes out with them. Drag an area or a
// corner; a dot on an edge adds a corner. No areas = masks off. On a two-lens
// camera each lens has its own list and Save writes every lens that changed.
AppDialog {
    id: dlg
    form: true
    locked: writesOut > 0
    width: Math.min(900, (Overlay.overlay ? Overlay.overlay.width : 900) - 80)
    title: qsTr("Privacy masks")

    property int deviceRow: -1
    property bool perLens: false
    property int lens: -1
    // lens -> {areas, orig (JSON), cfg, w, h}; a lens is ready with both
    // its masks and its stream size.
    property var store: ({})
    property var masksRead: ({})
    property var sizeRead: ({})
    property var areas: []
    property int selected: -1
    property int writesOut: 0
    property bool failed: false
    property string note: ""
    readonly property var cur: store[lens] || null
    readonly property int w: cur ? cur.w : 0
    readonly property int h: cur ? cur.h : 0
    readonly property int maxRegions: cur ? cur.cfg.maxRegions : 0
    readonly property bool canAdd: cur !== null && Poly.pointCount(4, cur.cfg.maxPoints, cur.cfg.validCounts) > 0

    function openFor(row) {
        deviceRow = row;
        perLens = (Devices.cameraInfo(row).lensCount || 1) > 1;
        store = ({}); masksRead = ({}); sizeRead = ({});
        areas = []; selected = -1; writesOut = 0; failed = false; note = "";
        lens = perLens ? 0 : -1;
        open();
        show(lens);
    }
    function show(l) {
        if (cur !== null)
            store[lens].areas = areas;
        lens = l;
        selected = -1;
        note = "";
        areas = store[l] ? store[l].areas : [];
        if (store[l]) {
            selected = areas.length - 1;
        } else {
            const a = l >= 0 ? { "lens": l } : ({});
            Devices.fetchFeature(deviceRow, "polygonMask", a);
            Devices.fetchFeature(deviceRow, "encodeCfg", a);
        }
        Qt.callLater(picture.start);
        canvas.requestPaint();
    }
    function take(l) {
        const m = masksRead[l], s = sizeRead[l];
        if (!m || !s || store[l])
            return;
        const list = Poly.scaled(m.polygons, m.width, m.height, s.w, s.h);
        const st = Object.assign({}, store);
        st[l] = { "areas": list, "orig": JSON.stringify(list), "cfg": m, "w": s.w, "h": s.h };
        store = st;
        if (l === lens) {
            areas = list;
            selected = list.length - 1;
        }
    }
    function change(list) { areas = list; note = ""; }
    function replaceArea(i, pts) {
        const list = areas.slice();
        list[i] = pts;
        change(list);
    }
    function add() {
        if (areas.length >= maxRegions)
            note = qsTr("No more can be added.");
        else if (!canAdd)
            note = qsTr("Not supported");
        else {
            change(areas.concat([Poly.defaultArea(w, h)]));
            selected = areas.length - 1;
        }
    }
    function removeSelected() {
        if (selected < 0)
            return;
        const list = areas.slice();
        list.splice(selected, 1);
        change(list);
        selected = list.length - 1;
    }
    function save() {
        store[lens].areas = areas;
        const out = [];
        for (const l in store)
            if (JSON.stringify(store[l].areas) !== store[l].orig) {
                const s = store[l];
                if (s.areas.length > s.cfg.maxRegions || s.areas.some((a) =>
                        !Poly.isConvex(a) || Poly.pointCount(a.length, s.cfg.maxPoints, s.cfg.validCounts) === 0)) {
                    note = qsTr("Operation failed. Please try again.");
                    return;
                }
                out.push(l);
            }
        if (out.length === 0) {
            close();
            return;
        }
        failed = false;
        note = "";
        writesOut = out.length;
        for (const l of out) {
            const v = { "polygons": store[l].areas, "width": store[l].w, "height": store[l].h };
            if (Number(l) >= 0)
                v.lens = Number(l);
            Devices.writeFeature(deviceRow, "polygonMask", v);
        }
    }

    onAreasChanged: canvas.requestPaint()
    onSelectedChanged: canvas.requestPaint()
    onClosed: picture.stop()

    Connections {
        target: Devices
        enabled: dlg.visible
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== dlg.deviceRow || (name !== "polygonMask" && name !== "encodeCfg"))
                return;
            // A failed read doesn't say which lens: the one asked for last.
            const l = value && value["@lens"] !== undefined ? value["@lens"] : supported ? -1 : dlg.lens;
            if (dlg.store[l])
                return;
            if (name === "polygonMask" && supported && value.polygons !== undefined)
                dlg.masksRead[l] = value;
            else if (name === "encodeCfg" && supported && value["mainStream/width"] > 0 && value["mainStream/height"] > 0)
                dlg.sizeRead[l] = { "w": value["mainStream/width"], "h": value["mainStream/height"] };
            else
                dlg.note = qsTr("Couldn't read the camera's masks.");
            dlg.take(l);
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== dlg.deviceRow || command !== "feature:polygonMask" || dlg.writesOut === 0)
                return;
            dlg.writesOut--;
            dlg.failed = dlg.failed || !ok;
            if (dlg.writesOut > 0)
                return;
            if (dlg.failed)
                dlg.note = qsTr("Operation failed. Please try again.");
            else
                dlg.close();
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        RowLayout {
            visible: dlg.perLens
            spacing: 6
            Repeater {
                model: dlg.perLens ? [0, 1] : []
                ActionButton {
                    required property int modelData
                    text: Devices.lensName(dlg.deviceRow, modelData)
                    checkable: true
                    autoExclusive: true
                    checked: dlg.lens === modelData
                    enabled: dlg.writesOut === 0
                    onClicked: if (dlg.lens !== modelData) dlg.show(modelData)
                }
            }
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Covered areas are blacked out on the camera, in live view and in recordings. Drag an area to move it and a corner to shape it; a small dot on an edge adds a corner.")
            color: Theme.textMuted; font.pixelSize: 12
        }
        Rectangle {
            id: frame
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(Math.min(width * 9 / 16,
                (Overlay.overlay ? Overlay.overlay.height : 900) - 300))
            color: Theme.paneBackground
            border.color: Theme.border
            LensPicture {
                id: picture
                anchors.centerIn: parent
                deviceRow: dlg.deviceRow
                lens: dlg.lens
                busy: dlg.cur === null && dlg.note === ""
                width: Math.min(frame.width - 2, (frame.height - 2) * aspect)
                height: width / aspect
                Canvas {
                    id: canvas
                    anchors.fill: parent
                    visible: dlg.cur !== null
                    readonly property real sx: dlg.w > 0 ? width / dlg.w : 0
                    readonly property real sy: dlg.h > 0 ? height / dlg.h : 0
                    onSxChanged: requestPaint()
                    onSyChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d");
                        ctx.reset();
                        dlg.areas.forEach((a, i) => {
                            const on = i === dlg.selected;
                            ctx.beginPath();
                            a.forEach((p, k) => k === 0 ? ctx.moveTo(p.x * sx, p.y * sy) : ctx.lineTo(p.x * sx, p.y * sy));
                            ctx.closePath();
                            ctx.fillStyle = "rgba(0,0,0,0.85)";
                            ctx.fill();
                            ctx.lineWidth = 2;
                            ctx.strokeStyle = on ? Theme.accent : "rgba(255,255,255,0.5)";
                            ctx.stroke();
                            if (!on)
                                return;
                            a.forEach((p, k) => {
                                const q = a[(k + 1) % a.length];
                                ctx.fillStyle = "#ffffff";
                                ctx.beginPath(); ctx.arc(p.x * sx, p.y * sy, 6, 0, 2 * Math.PI); ctx.fill(); ctx.stroke();
                                if (mouse.canInsert) {
                                    ctx.fillStyle = Theme.accent;
                                    ctx.beginPath();
                                    ctx.arc((p.x + q.x) / 2 * sx, (p.y + q.y) / 2 * sy, 4, 0, 2 * Math.PI);
                                    ctx.fill();
                                }
                            });
                        });
                    }
                }
                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    enabled: dlg.cur !== null && dlg.writesOut === 0
                    preventStealing: true
                    readonly property bool canInsert: dlg.selected >= 0 && dlg.selected < dlg.areas.length && dlg.cur !== null
                        && Poly.pointCount(dlg.areas[dlg.selected].length + 1, dlg.cur.cfg.maxPoints, dlg.cur.cfg.validCounts) > 0
                    onCanInsertChanged: canvas.requestPaint()
                    property int corner: -1 // the corner being dragged, -1 = the area
                    property bool dragging: false
                    property point from
                    property var base: []
                    function near(p, e, r) {
                        return Math.hypot(p.x * canvas.sx - e.x, p.y * canvas.sy - e.y) <= r;
                    }
                    onPressed: (e) => {
                        const i = dlg.selected, a = i >= 0 ? dlg.areas[i] : [];
                        corner = -1;
                        dragging = false;
                        for (let k = 0; k < a.length && corner < 0; ++k)
                            if (near(a[k], e, 12))
                                corner = k;
                        for (let k = 0; canInsert && k < a.length && corner < 0; ++k) {
                            const q = a[(k + 1) % a.length];
                            if (!near({ x: (a[k].x + q.x) / 2, y: (a[k].y + q.y) / 2 }, e, 10))
                                continue;
                            const more = Poly.withMidpoint(a, k, dlg.w, dlg.h);
                            if (more === null)
                                return;
                            dlg.replaceArea(i, more);
                            corner = k + 1;
                        }
                        if (corner < 0) {
                            let hit = -1;
                            for (let n = dlg.areas.length - 1; n >= 0 && hit < 0; --n)
                                if (Poly.contains(dlg.areas[n], e.x / canvas.sx, e.y / canvas.sy))
                                    hit = n;
                            dlg.selected = hit;
                            if (hit < 0)
                                return;
                        }
                        dragging = true;
                        from = Qt.point(e.x, e.y);
                        base = dlg.areas[dlg.selected];
                    }
                    onPositionChanged: (e) => {
                        if (!dragging)
                            return;
                        const dx = (e.x - from.x) / canvas.sx, dy = (e.y - from.y) / canvas.sy;
                        if (corner < 0) {
                            dlg.replaceArea(dlg.selected, Poly.moved(base, dx, dy, dlg.w, dlg.h));
                            return;
                        }
                        // A move that would dent the area is not taken.
                        const pts = Poly.copy(dlg.areas[dlg.selected]);
                        pts[corner] = { x: Math.max(0, Math.min(dlg.w, Math.round(base[corner].x + dx))),
                                        y: Math.max(0, Math.min(dlg.h, Math.round(base[corner].y + dy))) };
                        if (Poly.isConvex(pts))
                            dlg.replaceArea(dlg.selected, pts);
                    }
                    onReleased: dragging = false
                    onCanceled: dragging = false
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing
            ActionButton { text: qsTr("Add area"); enabled: mouse.enabled; onClicked: dlg.add() }
            ActionButton { text: qsTr("Delete area"); enabled: mouse.enabled && dlg.selected >= 0; onClicked: dlg.removeSelected() }
            ActionButton { text: qsTr("Clear all"); enabled: mouse.enabled && dlg.areas.length > 0
                onClicked: { dlg.change([]); dlg.selected = -1; } }
            Text {
                visible: dlg.cur !== null && dlg.note === ""
                text: qsTr("%1 of %2").arg(dlg.areas.length).arg(dlg.maxRegions)
                color: Theme.textMuted; font.pixelSize: 12
            }
            Text {
                Layout.fillWidth: true
                text: dlg.note
                color: Theme.dangerText; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
            ActionButton { text: qsTr("Cancel"); enabled: dlg.writesOut === 0; onClicked: dlg.close() }
            ActionButton { text: qsTr("Save"); primary: true; spinning: dlg.writesOut > 0; enabled: mouse.enabled; onClicked: dlg.save() }
        }
    }
}
