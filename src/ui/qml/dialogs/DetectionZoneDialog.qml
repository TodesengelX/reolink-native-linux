import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// Motion-detection zone editor. One bit per cell (1 = watch), row-major over
// columns x rows. This decodes it onto a picture of the camera, lets the user
// drag to toggle regions, and writes the re-encoded mask back.
// A dual-lens camera whose motion reply says <separateCfg><nonDetectArea>1
// keeps one zone per lens, read and written with <subChannel> in the request
// extension. On the X16 (NVR ch 6) lens 1's grid is 120x33 and lens 2's
// 96x64.
// A YOLO-World camera gets motion only.
// A camera without motion detection keeps one area per AI type instead:
// openForAi edits that type's cmd-342 <area> (width x height, row-major) and
// saves it with cmd 345 for that type alone, per lens when the 342 reply says
// <separateCfg><nonDetectArea>1.
AppDialog {
    id: dlg
    width: Math.min(900, (Overlay.overlay ? Overlay.overlay.width : 900) - 80)

    property int deviceRow: -1
    // The mask on the wire is <scope><columns> x <rows> with `columns` as the
    // row stride: on the X16's lens 2 a 60x33 area inside a 96x64 mask. Bits
    // outside the area are kept as read.
    property int cols: 120
    property int rows: 33
    property int stride: 120
    property var raw: []           // the whole wire mask, '0'/'1' chars
    property var cells: []
    property string snapshotPath: ""
    property real imgAspect: 16 / 9
    property bool perLens: false
    property int lens: -1          // the lens being edited; -1 = the channel
    property bool loading: false
    // Dual-lens cameras show the selected lens live behind the grid; other
    // cameras keep the snapshot.
    property bool liveBackdrop: false
    // "" edits the motion area; otherwise the cmd-342 type being edited.
    property string aiType: ""
    // cmd-345 types the motion area is copied to (see the header).
    property int aiMask: 0
    // Each lens keeps its edits while the other tab is shown: store[lens] =
    // { raw, cells, cols, rows, stride, orig } (orig = cells as last read or
    // saved). Apply writes every lens that changed; Save & Close also closes.
    property var store: ({})
    property string origBits: ""
    property int writesOut: 0
    property string saveError: ""
    property string status: ""
    property bool closeAfter: false

    title: aiType === "" ? qsTr("Detection Zone") : qsTr("%1 Detection Zone").arg(typeName(aiType))

    function typeName(t) {
        return t === "people" ? qsTr("Person") : t === "vehicle" ? qsTr("Vehicle")
             : t === "dog_cat" ? qsTr("Animal") : t === "package" ? qsTr("Package") : qsTr("Other");
    }
    // cmd-345 bit for a cmd-342 type.
    function typeBit(t) {
        return { "people": 2, "vehicle": 4, "dog_cat": 16, "other": 32, "package": 64 }[t] || 0;
    }
    // None for YOLO-World (bit 23).
    function maskFor(aiTypes) {
        if (aiTypes === undefined || aiTypes < 0 || (aiTypes & 0x800000))
            return 0;
        var m = 0;
        if (aiTypes & 0x2) m |= 2;
        if (aiTypes & 0x4) m |= 4;
        if (aiTypes & 0x10) m |= 16;
        if (aiTypes & 0x40) m |= 32;
        if (aiTypes & 0x20000) m |= 64;
        return m;
    }
    function aiBody(t) {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<AiDetectCfg version=\"1.1\">\n<chn>"
             + Devices.channelOf(deviceRow) + "</chn>\n<type>" + t + "</type>\n</AiDetectCfg>\n</body>\n";
    }
    function openFor(row, md) {
        aiType = "";
        aiMask = maskFor(Devices.cameraInfo(row).aiTypes);
        begin(row, md, "separateCfg/nonDetectArea");
    }
    function openForAi(row, type, cfg) {
        aiType = type;
        aiMask = 0;
        begin(row, cfg, "separateCfg/nonDetectArea");
    }
    function begin(row, md, sepKey) {
        deviceRow = row;
        var dual = (Devices.cameraInfo(row).lensCount || 1) > 1;
        perLens = dual && String(md[sepKey] || "0") === "1";
        liveBackdrop = dual;
        lens = perLens ? 0 : -1;
        loading = false;
        store = ({});
        status = "";
        saveError = "";
        writesOut = 0;
        closeAfter = false;
        loadZone(md);
        snapshotPath = "";
        imgAspect = 16 / 9;
        open();
        if (perLens)
            selectLens(0);        // lens 1's own zone; the channel read may differ
        else if (liveBackdrop)
            startBackdrop();
        else
            Devices.snapshot(row); // fetch a backdrop frame
    }
    function loadZone(md) {
        if (aiType !== "") {
            // cmd 342: <width> x <height> cells, <area> packed row-major.
            var aw = parseInt(md.width || "0"), ah = parseInt(md.height || "0");
            if (!(aw > 0 && ah > 0))
                return;
            var abits = Devices.mdZoneBits(md.area || "", aw * ah);
            raw = abits.split("");
            stride = aw;
            cols = aw;
            rows = ah;
            var a2 = new Array(aw * ah);
            for (var k = 0; k < aw * ah; ++k)
                a2[k] = abits.charAt(k) === '1';
            cells = a2;
            origBits = cellBits();
            grid.requestPaint();
            return;
        }
        var w = parseInt(md["MD/width"] || md.width || md.columns || "120");
        var h = parseInt(md["MD/height"] || md.height || md.rows || "33");
        var sc = parseInt(md["scope/columns"] || md.columns || w);
        var sr = parseInt(md["scope/rows"] || md.rows || h);
        if (sc < w) sc = w;
        if (sr < h) sr = h;
        var bits = Devices.mdZoneBits(md["scope/valueTable"] || md.valueTable || "", sc * sr);
        raw = bits.split("");
        stride = sc;
        cols = w;
        rows = h;
        var arr = new Array(w * h);
        for (var r = 0; r < h; ++r)
            for (var c = 0; c < w; ++c)
                arr[r * w + c] = bits.charAt(r * sc + c) === '1';
        cells = arr;
        origBits = cellBits();
        grid.requestPaint();
    }
    function stash() {
        if (loading || cells.length === 0)
            return;
        var st = Object.assign({}, store);
        st[String(lens)] = { raw: raw.slice(), cells: cells.slice(), cols: cols, rows: rows,
                             stride: stride, orig: origBits };
        store = st;
    }
    function entryCells(e) {
        var out = "";
        for (var i = 0; i < e.cols * e.rows; ++i)
            out += e.cells[i] ? "1" : "0";
        return out;
    }
    function entryRaw(e) {
        var out = e.raw.slice();
        for (var r = 0; r < e.rows; ++r)
            for (var c = 0; c < e.cols; ++c)
                out[r * e.stride + c] = e.cells[r * e.cols + c] ? '1' : '0';
        return out.join("");
    }
    // Write every lens whose area changed; `close` closes once all succeed.
    function apply(close) {
        if (loading || writesOut > 0)
            return;
        stash();
        saveError = "";
        closeAfter = close;
        var st = Object.assign({}, store), n = 0;
        for (var k in st) {
            var e = st[k], l = parseInt(k), bits = entryCells(e);
            if (bits === e.orig)
                continue;
            if (aiType !== "") {
                Devices.writeAlarmAreas(deviceRow, typeBit(aiType), e.cols, e.rows, bits, l);
                n += 1;
            } else {
                Devices.writeBcConfig(deviceRow, 46, 47,
                    { "valueTable": Devices.mdZoneTable(entryRaw(e)) }, "", l);
                n += 1;
                if (aiMask) {
                    Devices.writeAlarmAreas(deviceRow, aiMask, e.cols, e.rows, bits, l);
                    n += 1;
                }
            }
            e.orig = bits;
            if (l === lens)
                origBits = bits;
        }
        store = st;
        if (n === 0) {
            status = qsTr("No changes to save.");
            if (close)
                dlg.close();
            return;
        }
        writesOut = n;
        status = qsTr("Saving…");
    }
    function selectLens(l) {
        stash();
        lens = l;
        var e = store[String(l)];
        if (e) {
            raw = e.raw.slice(); cells = e.cells.slice(); cols = e.cols; rows = e.rows;
            stride = e.stride; origBits = e.orig; loading = false;
            grid.requestPaint();
            startBackdrop();
            return;
        }
        loading = true;
        if (aiType !== "")
            Devices.fetchBcConfig(deviceRow, 342, aiBody(aiType), l);
        else
            Devices.fetchBcConfig(deviceRow, 46, "", l);
        startBackdrop();
    }
    function startBackdrop() {
        backdrop.stop();
        // The light stream of the shown lens: sub (lens 1) or mobile (lens 2).
        Devices.startBaichuanLive(deviceRow, backdrop, false, Math.max(0, lens));
    }
    function touched() { if (writesOut === 0) { status = ""; saveError = ""; } }
    function fillAll(v) { touched(); for (var i = 0; i < cells.length; ++i) cells[i] = v; grid.requestPaint(); }
    function invertAll() { touched(); for (var i = 0; i < cells.length; ++i) cells[i] = !cells[i]; grid.requestPaint(); }
    function bitsString() {
        var out = raw.slice();
        for (var r = 0; r < rows; ++r)
            for (var c = 0; c < cols; ++c)
                out[r * stride + c] = cells[r * cols + c] ? '1' : '0';
        return out.join("");
    }
    // Just the editable width x height cells, as cmd 345 takes them.
    function cellBits() {
        var out = "";
        for (var i = 0; i < cols * rows; ++i)
            out += cells[i] ? "1" : "0";
        return out;
    }

    onClosed: backdrop.stop()
    StreamPlayer { id: backdrop; videoSink: liveVideo.videoSink }
    readonly property bool liveFrame: liveBackdrop && backdrop.state === StreamPlayer.Streaming
                                      && backdrop.framesDecoded > 0

    Connections {
        target: Devices
        function onSnapshotSaved(row, path) { if (row === dlg.deviceRow) dlg.snapshotPath = path; }
        function onSettingApplied(row, label, ok, err) {
            if (row !== dlg.deviceRow || dlg.writesOut <= 0
                    || (label !== "Set47" && label !== "Set345"))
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
        function onBcConfigLoaded(row, cmdId, values, lens) {
            if (row !== dlg.deviceRow || !dlg.loading || lens !== dlg.lens)
                return;
            if (dlg.aiType === "" ? cmdId !== 46 : (cmdId !== 342 || values.type !== dlg.aiType))
                return;
            dlg.loading = false;
            if (dlg.aiType !== "" ? values.area !== undefined : values.valueTable !== undefined)
                dlg.loadZone(values);
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        // Lens tabs, titled.
        RowLayout {
            visible: dlg.perLens
            spacing: 6
            Repeater {
                model: [Devices.lensName(dlg.deviceRow, 0), Devices.lensName(dlg.deviceRow, 1)]
                delegate: Rectangle {
                    required property int index
                    required property string modelData
                    implicitWidth: tabLbl.implicitWidth + 24; implicitHeight: 30; radius: Theme.radius
                    color: dlg.lens === index ? Theme.accent : (tabHover.hovered ? Theme.surfaceAlt : "transparent")
                    border.color: dlg.lens === index ? Theme.accent : Theme.border
                    Text {
                        id: tabLbl; anchors.centerIn: parent; text: modelData
                        color: dlg.lens === index ? Theme.window : Theme.text
                        font.pixelSize: 12; font.bold: true
                    }
                    HoverHandler { id: tabHover }
                    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: if (dlg.lens !== index) dlg.selectLens(index) }
                }
            }
        }

        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: (dlg.perLens ? qsTr("Each lens has its own area. ") : "")
                  + (dlg.aiType !== ""
                     ? qsTr("Drag over the image to toggle areas. Red areas are ignored — a %1 there won't trigger alarms.").arg(dlg.typeName(dlg.aiType).toLowerCase())
                     : dlg.aiMask
                       ? qsTr("Drag over the image to toggle areas. Red areas are ignored — motion and smart detections there won't trigger alarms.")
                       : qsTr("Drag over the image to toggle areas. Red areas are ignored — motion there won't trigger alarms."))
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
                id: snap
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
                busy: dlg.loading || (dlg.liveBackdrop ? !dlg.liveFrame
                                                : dlg.snapshotPath === "")
                text: dlg.perLens ? qsTr("Loading %1…").arg(Devices.lensName(dlg.deviceRow, dlg.lens === 1 ? 1 : 0))
                     : dlg.loading ? qsTr("Loading…") : qsTr("Loading camera image…")
            }

            Canvas {
                id: grid
                anchors.fill: parent
                visible: !dlg.loading   // not the other lens's area while this one loads
                onPaint: {
                    var ctx = getContext("2d");
                    ctx.reset();
                    var cw = width / dlg.cols, chh = height / dlg.rows;
                    ctx.fillStyle = "rgba(229,72,77,0.42)";
                    for (var r = 0; r < dlg.rows; ++r)
                        for (var c = 0; c < dlg.cols; ++c)
                            if (!dlg.cells[r * dlg.cols + c])
                                ctx.fillRect(c * cw, r * chh, cw + 0.6, chh + 0.6);
                    ctx.strokeStyle = "rgba(255,255,255,0.07)"; ctx.lineWidth = 1;
                    ctx.beginPath();
                    for (var x = 0; x <= dlg.cols; x += 5) { var px = Math.round(x * cw) + 0.5; ctx.moveTo(px, 0); ctx.lineTo(px, height); }
                    for (var y = 0; y <= dlg.rows; y += 3) { var py = Math.round(y * chh) + 0.5; ctx.moveTo(0, py); ctx.lineTo(width, py); }
                    ctx.stroke();
                }
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                MouseArea {
                    anchors.fill: parent
                    enabled: !dlg.loading
                    property bool paintVal: false
                    function idx(x, y) {
                        var c = Math.floor(x / (width / dlg.cols)), r = Math.floor(y / (height / dlg.rows));
                        return (c < 0 || c >= dlg.cols || r < 0 || r >= dlg.rows) ? -1 : r * dlg.cols + c;
                    }
                    onPressed: (m) => { dlg.touched(); var i = idx(m.x, m.y); if (i < 0) return;
                        paintVal = !dlg.cells[i]; dlg.cells[i] = paintVal; grid.requestPaint(); }
                    onPositionChanged: (m) => { if (!(m.buttons & Qt.LeftButton)) return;
                        var i = idx(m.x, m.y); if (i < 0 || dlg.cells[i] === paintVal) return;
                        dlg.cells[i] = paintVal; grid.requestPaint(); }
                }
            }
        }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing

            component TxtBtn: Rectangle {
                property string text: ""
                property color edge: Theme.border
                signal clicked()
                implicitWidth: lbl.implicitWidth + 24; implicitHeight: 32; radius: Theme.radius
                color: h.hovered ? Theme.surfaceAlt : "transparent"
                border.color: edge
                Text { id: lbl; anchors.centerIn: parent; text: parent.text; color: Theme.text; font.pixelSize: 12 }
                HoverHandler { id: h }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: parent.clicked() }
            }

            TxtBtn { text: qsTr("Watch all"); onClicked: dlg.fillAll(true) }
            TxtBtn { text: qsTr("Ignore all"); onClicked: dlg.fillAll(false) }
            TxtBtn { text: qsTr("Invert"); onClicked: dlg.invertAll() }
            Item { Layout.fillWidth: true }
            Text {
                text: dlg.status
                color: dlg.saveError !== "" ? Theme.dangerText : Theme.textMuted
                font.pixelSize: 12
            }
            TxtBtn { text: qsTr("Cancel"); onClicked: dlg.close() }
            // Apply saves every lens that changed and stays open.
            TxtBtn { text: qsTr("Apply"); onClicked: dlg.apply(false) }
            TxtBtn { text: qsTr("Save & Close"); edge: Theme.accent; onClicked: dlg.apply(true) }
        }
    }
}
