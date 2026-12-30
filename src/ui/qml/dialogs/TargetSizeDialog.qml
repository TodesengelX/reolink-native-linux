import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// Object size limits for AI detection. Each AI type's cmd-342 reply carries
// <minTargetWidth>/<minTargetHeight>/<maxTargetWidth>/ <maxTargetHeight>:
// fractions of the picture's width and height, 0 when that limit is off. The
// minimum box is drawn at the left edge and the maximum at the right, both
// centred vertically; adding one starts it as a 70 dp (minimum) or 120 dp
// (maximum) square, clamped to the other limit; a minimum may not grow past
// the maximum nor the maximum shrink below it. Saving writes cmd 343 per
// type.
// A dual-lens camera whose 342 reply says <separateCfg><targetSize>1 keeps
// limits per lens, read and written with <subChannel>.
AppDialog {
    id: dlg
    width: Math.min(900, (Overlay.overlay ? Overlay.overlay.width : 900) - 80)
    title: qsTr("Object Size")

    property int deviceRow: -1
    property var types: []          // cmd-342 types offered, in tab order
    // YOLO-World mode (feature yoloWorld, cmd 628/629): one document per lens
    // holds every type; write it back whole with the changed types patched.
    property bool yolo: false
    property var yoloNames: ({})
    property string type: ""        // the type shown
    property bool perLens: false
    property int lens: -1           // -1 = the channel
    property int pending: 0         // per-lens reads still out
    property bool liveBackdrop: false
    property string snapshotPath: ""
    property real imgAspect: 16 / 9
    // cfg[type] = { minW, minH, maxW, maxH } for the shown lens; orig is what
    // the device last said, to write only the types that changed.
    property var cfg: ({})
    property var orig: ({})
    property string warning: ""
    // Each lens keeps its edits while the other tab is shown: store[lens] =
    // { cfg, orig }. Apply writes every lens and type that changed.
    property var store: ({})
    property int writesOut: 0
    property string saveError: ""
    property string status: ""
    property bool closeAfter: false

    readonly property color minColor: "#f5a623"
    readonly property color maxColor: Theme.accent

    function typeName(t) {
        if (yolo)
            return yoloNames[t] || t;
        return t === "people" ? qsTr("Person") : t === "vehicle" ? qsTr("Vehicle")
             : t === "dog_cat" ? qsTr("Animal") : qsTr("Package");
    }
    function aiBody(t) {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<AiDetectCfg version=\"1.1\">\n<chn>"
             + Devices.channelOf(deviceRow) + "</chn>\n<type>" + t + "</type>\n</AiDetectCfg>\n</body>\n";
    }
    function sizesOf(v) {
        return { minW: parseFloat(v.minTargetWidth || "0") || 0, minH: parseFloat(v.minTargetHeight || "0") || 0,
                 maxW: parseFloat(v.maxTargetWidth || "0") || 0, maxH: parseFloat(v.maxTargetHeight || "0") || 0 };
    }
    // aiSens: the settings page's cmd-342 replies by type (lens -1).
    // y: the page's yoloWorld value (lens 1 / the channel); items in tab
    // order; names: type -> title.
    function openForYolo(row, y, items, names) {
        yolo = true;
        yoloNames = names;
        deviceRow = row;
        var t = [], c = {};
        for (var i = 0; i < items.length; ++i) {
            t.push(items[i].type);
            c[items[i].type] = sizesOf(items[i]);
        }
        var dual = (Devices.cameraInfo(row).lensCount || 1) > 1;
        // The second lens when separateCfg.targetSize says sizes are kept per
        // lens.
        start(row, t, c, dual && !!y.targetSizeSeparate, dual);
    }
    function start(row, t, c, sep, dual) {
        types = t;
        type = t.length ? t[0] : "";
        perLens = sep;
        liveBackdrop = dual;
        warning = "";
        snapshotPath = "";
        imgAspect = 16 / 9;
        orig = JSON.parse(JSON.stringify(c));
        cfg = c;
        lens = -1;
        pending = 0;
        store = ({});
        writesOut = 0;
        saveError = "";
        status = "";
        closeAfter = false;
        open();
        if (perLens)
            selectLens(0);
        else if (liveBackdrop)
            startBackdrop();
        else
            Devices.snapshot(row);
        placeBoxes();
    }
    function openFor(row, aiSens, offered) {
        yolo = false;
        deviceRow = row;
        var t = [];
        for (var i = 0; i < offered.length; ++i)
            if (aiSens[offered[i]] && aiSens[offered[i]].minTargetWidth !== undefined)
                t.push(offered[i]);
        types = t;
        type = t.length ? t[0] : "";
        var dual = (Devices.cameraInfo(row).lensCount || 1) > 1;
        var sep = false;
        for (var j = 0; j < t.length; ++j)
            if (String(aiSens[t[j]]["separateCfg/targetSize"] || "0") === "1")
                sep = true;
        perLens = dual && sep;
        liveBackdrop = dual;
        warning = "";
        snapshotPath = "";
        imgAspect = 16 / 9;
        var c = {};
        for (var k = 0; k < t.length; ++k)
            c[t[k]] = sizesOf(aiSens[t[k]]);
        orig = JSON.parse(JSON.stringify(c));
        cfg = c;
        lens = -1;
        pending = 0;
        store = ({});
        writesOut = 0;
        saveError = "";
        status = "";
        closeAfter = false;
        open();
        if (perLens)
            selectLens(0);
        else if (liveBackdrop)
            startBackdrop();
        else
            Devices.snapshot(row);
        placeBoxes();
    }
    function stash() {
        if (pending > 0)
            return;
        var st = Object.assign({}, store);
        st[String(lens)] = { cfg: JSON.parse(JSON.stringify(cfg)), orig: JSON.parse(JSON.stringify(orig)) };
        store = st;
    }
    function selectLens(l) {
        if (lens !== l && lens >= 0)
            stash();
        lens = l;
        warning = "";
        var e = store[String(l)];
        if (e) {
            cfg = JSON.parse(JSON.stringify(e.cfg));
            orig = JSON.parse(JSON.stringify(e.orig));
            pending = 0;
            startBackdrop();
            placeBoxes();
            return;
        }
        cfg = ({});
        orig = ({});
        if (yolo) {
            pending = 1;
            Devices.fetchFeature(deviceRow, "yoloWorld", { "lens": l });
            startBackdrop();
            placeBoxes();
            return;
        }
        pending = types.length;
        for (var i = 0; i < types.length; ++i)
            Devices.fetchBcConfig(deviceRow, 342, aiBody(types[i]), l);
        startBackdrop();
        placeBoxes();
    }
    function startBackdrop() {
        backdrop.stop();
        Devices.startBaichuanLive(deviceRow, backdrop, false, Math.max(0, lens));
    }
    function cur() { return cfg[type] || { minW: 0, minH: 0, maxW: 0, maxH: 0 }; }
    function setCur(v) {
        if (writesOut === 0) { status = ""; saveError = ""; }
        var c = Object.assign({}, cfg); c[type] = v; cfg = c;
    }
    // Minimum at the left edge, maximum at the right, both centred
    // vertically.
    function placeBoxes() {
        var v = cur();
        minBox.x = 0;
        minBox.y = (stage.height - v.minH * stage.height) / 2;
        maxBox.x = stage.width - v.maxW * stage.width;
        maxBox.y = (stage.height - v.maxH * stage.height) / 2;
    }
    function addLimit(isMin) {
        var v = Object.assign({}, cur());
        var side = Math.min(isMin ? 70 : 120, stage.height);
        var fw = side / stage.width, fh = side / stage.height;
        if (isMin) {
            if (v.maxW > 0 && fw > v.maxW) fw = v.maxW;
            if (v.maxH > 0 && fh > v.maxH) fh = v.maxH;
            v.minW = fw; v.minH = fh;
        } else {
            if (v.minW > 0 && fw < v.minW) fw = v.minW;
            if (v.minH > 0 && fh < v.minH) fh = v.minH;
            v.maxW = fw; v.maxH = fh;
        }
        setCur(v);
        placeBoxes();
    }
    function removeLimit(isMin) {
        var v = Object.assign({}, cur());
        if (isMin) { v.minW = 0; v.minH = 0; } else { v.maxW = 0; v.maxH = 0; }
        setCur(v);
        warning = "";
    }
    // A resize past the limits is refused.
    function resize(isMin, wPx, hPx) {
        var v = Object.assign({}, cur());
        var fw = Math.max(4, wPx) / stage.width, fh = Math.max(4, hPx) / stage.height;
        fw = Math.min(fw, 1); fh = Math.min(fh, 1);
        if (isMin && v.maxW > 0 && (fw > v.maxW || fh > v.maxH)) {
            warning = qsTr("That's above the largest size.");
            return;
        }
        if (!isMin && v.minW > 0 && (fw < v.minW || fh < v.minH)) {
            warning = qsTr("That's below the smallest size.");
            return;
        }
        warning = "";
        if (isMin) { v.minW = fw; v.minH = fh; } else { v.maxW = fw; v.maxH = fh; }
        setCur(v);
    }
    function differs(a, b) {
        if (!a || !b) return false;
        return Math.abs(a.minW - b.minW) > 1e-4 || Math.abs(a.minH - b.minH) > 1e-4
            || Math.abs(a.maxW - b.maxW) > 1e-4 || Math.abs(a.maxH - b.maxH) > 1e-4;
    }
    // Write every lens and type that changed; `close` closes once all succeed.
    function apply(close) {
        if (pending > 0 || writesOut > 0)
            return;
        stash();
        saveError = "";
        closeAfter = close;
        var st = JSON.parse(JSON.stringify(store)), n = 0;
        for (var k in st) {
            var e = st[k], l = parseInt(k);
            if (yolo) {
                var patch = [];
                for (var j = 0; j < types.length; ++j) {
                    var yt = types[j], yv = e.cfg[yt];
                    if (!differs(yv, e.orig[yt]))
                        continue;
                    patch.push({ "type": yt, "minTargetWidth": yv.minW, "minTargetHeight": yv.minH,
                                 "maxTargetWidth": yv.maxW, "maxTargetHeight": yv.maxH });
                    e.orig[yt] = JSON.parse(JSON.stringify(yv));
                }
                if (patch.length > 0) {
                    var val = { "patch": patch };
                    if (l >= 0)
                        val["lens"] = l;
                    Devices.writeFeature(deviceRow, "yoloWorld", val);
                    n += 1;
                }
                continue;
            }
            for (var i = 0; i < types.length; ++i) {
                var t = types[i], v = e.cfg[t];
                if (!differs(v, e.orig[t]))
                    continue;
                Devices.writeBcConfig(deviceRow, 342, 343,
                    { "minTargetWidth": v.minW, "minTargetHeight": v.minH,
                      "maxTargetWidth": v.maxW, "maxTargetHeight": v.maxH }, aiBody(t), l);
                e.orig[t] = JSON.parse(JSON.stringify(v));
                n += 1;
            }
        }
        store = st;
        var cur = st[String(lens)];
        if (cur)
            orig = JSON.parse(JSON.stringify(cur.orig));
        if (n === 0) {
            status = qsTr("No changes to save.");
            if (close)
                dlg.close();
            return;
        }
        writesOut = n;
        status = qsTr("Saving…");
    }

    onClosed: backdrop.stop()
    onTypeChanged: { warning = ""; placeBoxes(); }
    StreamPlayer { id: backdrop; videoSink: liveVideo.videoSink }
    readonly property bool liveFrame: liveBackdrop && backdrop.state === StreamPlayer.Streaming
                                      && backdrop.framesDecoded > 0

    Connections {
        target: Devices
        function onSnapshotSaved(row, path) { if (row === dlg.deviceRow) dlg.snapshotPath = path; }
        function onSettingApplied(row, label, ok, err) {
            if (row !== dlg.deviceRow || label !== (dlg.yolo ? "feature:yoloWorld" : "Set343") || dlg.writesOut <= 0)
                return;
            if (!ok)
                dlg.saveError = err || qsTr("the camera refused it");
            dlg.writesOut -= 1;
            if (dlg.writesOut > 0)
                return;
            if (dlg.saveError !== "") {
                dlg.status = qsTr("Couldn't save: %1").arg(dlg.saveError);
            } else {
                dlg.status = qsTr("Saved.");
                if (dlg.closeAfter)
                    dlg.close();
            }
        }
        function onFeatureLoaded(row, name, value, supported) {
            if (!dlg.yolo || name !== "yoloWorld" || row !== dlg.deviceRow || dlg.pending <= 0
                    || !value || value["@lens"] !== dlg.lens)
                return;
            var c = {}, items = value.items || [];
            for (var i = 0; i < items.length; ++i)
                if (dlg.types.indexOf(items[i].type) >= 0)
                    c[items[i].type] = dlg.sizesOf(items[i]);
            dlg.cfg = c;
            dlg.orig = JSON.parse(JSON.stringify(c));
            dlg.pending = 0;
            dlg.placeBoxes();
        }
        function onBcConfigLoaded(row, cmdId, values, lens) {
            if (dlg.yolo || row !== dlg.deviceRow || cmdId !== 342 || lens !== dlg.lens || dlg.pending <= 0
                    || dlg.types.indexOf(values.type) < 0)
                return;
            var c = Object.assign({}, dlg.cfg), o = Object.assign({}, dlg.orig);
            c[values.type] = dlg.sizesOf(values);
            o[values.type] = dlg.sizesOf(values);
            dlg.cfg = c;
            dlg.orig = o;
            dlg.pending -= 1;
            if (values.type === dlg.type)
                dlg.placeBoxes();
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        component Tab: Rectangle {
            property string text: ""
            property bool active: false
            signal clicked()
            implicitWidth: tl.implicitWidth + 24; implicitHeight: 30; radius: Theme.radius
            color: active ? Theme.accent : (th.hovered ? Theme.surfaceAlt : "transparent")
            border.color: active ? Theme.accent : Theme.border
            Text { id: tl; anchors.centerIn: parent; text: parent.text
                   color: parent.active ? Theme.window : Theme.text; font.pixelSize: 12; font.bold: true }
            HoverHandler { id: th }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: parent.clicked() }
        }

        RowLayout {
            spacing: 6
            // Lens tabs, titled.
            Repeater {
                model: dlg.perLens ? [Devices.lensName(dlg.deviceRow, 0), Devices.lensName(dlg.deviceRow, 1)] : []
                delegate: Tab {
                    required property int index
                    required property string modelData
                    text: modelData; active: dlg.lens === index
                    onClicked: if (dlg.lens !== index) dlg.selectLens(index)
                }
            }
            Item { visible: dlg.perLens; implicitWidth: 12 }
            Repeater {
                model: dlg.types
                delegate: Tab {
                    required property string modelData
                    text: dlg.typeName(modelData); active: dlg.type === modelData
                    onClicked: dlg.type = modelData
                }
            }
        }

        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: (dlg.perLens ? qsTr("Each lens has its own limits. ") : "")
                  + qsTr("Anything smaller than the first box or larger than the second is ignored.")
            color: Theme.textMuted; font.pixelSize: 12
        }

        // A fixed 16:9 frame, the picture letterboxed inside it: a dual-lens
        // camera's lenses differ in shape (the X16's 32:9 wide lens, 16:9
        // telephoto), and sizing the dialog to the picture made it jump on
        // every lens switch.
        Rectangle {
            id: frame
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(Math.min(width * 9 / 16,
                (Overlay.overlay ? Overlay.overlay.height : 900) - 320))
            color: Theme.paneBackground
            border.color: Theme.border
        Item {
            id: stage
            anchors.centerIn: parent
            width: Math.min(frame.width - 2, (frame.height - 2) * dlg.imgAspect)
            height: width / dlg.imgAspect
            clip: true
            onWidthChanged: dlg.placeBoxes()
            onHeightChanged: dlg.placeBoxes()

            VideoOutput {
                SoftwarePicture { anchors.fill: parent }
                id: liveVideo
                anchors.fill: parent
                // Only once the shown lens has a frame: the sink keeps the
                // last frame of the other lens until the new stream starts.
                visible: dlg.liveFrame
                fillMode: VideoOutput.Stretch
                onSourceRectChanged: if (dlg.liveBackdrop && sourceRect.width > 0 && sourceRect.height > 0)
                                         dlg.imgAspect = sourceRect.width / sourceRect.height
            }
            Image {
                anchors.fill: parent
                visible: !dlg.liveBackdrop
                fillMode: Image.Stretch
                cache: false
                source: dlg.snapshotPath ? ("file://" + dlg.snapshotPath) : ""
                onStatusChanged: if (status === Image.Ready && sourceSize.width > 0)
                                     dlg.imgAspect = sourceSize.width / sourceSize.height
            }
            // Over the grid and boxes while the shown lens's settings or
            // picture load (switching lenses restarts both).
            LoadingOverlay {
                busy: dlg.pending > 0 || (dlg.liveBackdrop ? !dlg.liveFrame
                                                : dlg.snapshotPath === "")
                text: dlg.perLens ? qsTr("Loading %1…").arg(Devices.lensName(dlg.deviceRow, dlg.lens === 1 ? 1 : 0))
                     : dlg.pending > 0 ? qsTr("Loading…") : qsTr("Loading camera image…")
            }

            component SizeBox: Rectangle {
                id: box
                property bool isMin: true
                property real fw: 0
                property real fh: 0
                visible: fw > 0 && fh > 0 && dlg.pending === 0
                width: fw * stage.width
                height: fh * stage.height
                color: Qt.rgba(border.color.r, border.color.g, border.color.b, 0.18)
                border.width: 2
                DragHandler {
                    target: box
                    // Never take the press from the resize handle below
                    // (that dragged the box while resizing).
                    grabPermissions: PointerHandler.CanTakeOverFromHandlersOfSameType
                                     | PointerHandler.ApprovesTakeOverByAnything
                    xAxis.minimum: 0; xAxis.maximum: stage.width - box.width
                    yAxis.minimum: 0; yAxis.maximum: stage.height - box.height
                }
                Text {
                    anchors.centerIn: parent
                    text: box.isMin ? qsTr("Min") : qsTr("Max")
                    color: "white"; style: Text.Outline; styleColor: "black"
                    font.pixelSize: 12; font.bold: true
                }
                // Resize from the corner away from the picture's edge the box
                // starts on: bottom-right for the minimum (left edge),
                // bottom-left for the maximum (right edge), within the picture.
                ResizeHandle {
                    area: stage
                    x: box.isMin ? box.width - width : 0
                    y: box.height - height
                    color: box.border.color
                    cursorShape: box.isMin ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
                    property real w0
                    property real h0
                    property real x0
                    onStarted: { w0 = box.width; h0 = box.height; x0 = box.x; }
                    onMoved: (dx, dy) => {
                        var h = Math.min(h0 + dy, stage.height - box.y);
                        if (box.isMin) {
                            dlg.resize(true, Math.min(w0 + dx, stage.width - box.x), h);
                        } else {
                            var right = x0 + w0;
                            var w = Math.min(w0 - dx, right);
                            dlg.resize(false, w, h);
                            box.x = right - box.width;
                        }
                    }
                }
            }
            SizeBox { id: minBox; isMin: true; border.color: dlg.minColor; fw: dlg.cur().minW; fh: dlg.cur().minH }
            SizeBox { id: maxBox; isMin: false; border.color: dlg.maxColor; fw: dlg.cur().maxW; fh: dlg.cur().maxH }
        }
        }

        Text {
            visible: dlg.warning !== ""
            text: dlg.warning
            color: Theme.dangerText
            font.pixelSize: 12
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing

            component TxtBtn: Rectangle {
                property string text: ""
                property color edge: Theme.border
                property bool on: true
                signal clicked()
                implicitWidth: lbl.implicitWidth + 24; implicitHeight: 32; radius: Theme.radius
                opacity: on ? 1 : 0.4
                color: h.hovered && on ? Theme.surfaceAlt : "transparent"
                border.color: edge
                Text { id: lbl; anchors.centerIn: parent; text: parent.text; color: Theme.text; font.pixelSize: 12 }
                HoverHandler { id: h }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: if (parent.on) parent.clicked() }
            }

            TxtBtn {
                on: dlg.type !== "" && dlg.pending === 0
                edge: dlg.minColor
                text: dlg.cur().minW > 0 ? qsTr("Remove minimum") : qsTr("Add minimum")
                onClicked: dlg.cur().minW > 0 ? dlg.removeLimit(true) : dlg.addLimit(true)
            }
            TxtBtn {
                on: dlg.type !== "" && dlg.pending === 0
                edge: dlg.maxColor
                text: dlg.cur().maxW > 0 ? qsTr("Remove maximum") : qsTr("Add maximum")
                onClicked: dlg.cur().maxW > 0 ? dlg.removeLimit(false) : dlg.addLimit(false)
            }
            Item { Layout.fillWidth: true }
            Text {
                text: dlg.status
                color: dlg.saveError !== "" ? Theme.dangerText : Theme.textMuted
                font.pixelSize: 12
            }
            TxtBtn { text: qsTr("Cancel"); onClicked: dlg.close() }
            // Apply saves every lens and type that changed and stays open.
            TxtBtn { text: qsTr("Apply"); on: dlg.pending === 0 && dlg.writesOut === 0; onClicked: dlg.apply(false) }
            TxtBtn { text: qsTr("Save & Close"); edge: Theme.accent; on: dlg.pending === 0 && dlg.writesOut === 0
                     onClicked: dlg.apply(true) }
        }
    }
}
