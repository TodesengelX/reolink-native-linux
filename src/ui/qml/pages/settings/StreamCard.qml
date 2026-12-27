import QtQuick
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "StreamTable.js" as StreamTable

// One stream card, edited, over Baichuan (feature encodeCfg, cmd 56/57). Each
// row saves on its own; a save carries the same follow-up changes.
SettingsCard {
    id: sc
    property string stream: "mainStream"   // the cmd-56 element
    readonly property string tableKey: stream === "thirdStream" ? "extendStream" : stream
    readonly property var cfg: page.encBc || ({})
    readonly property var rng: cfg.range || ({})
    readonly property var groups: page.encGroups
    function v(k) { return cfg[stream + "/" + k]; }
    function initialOf(k) { return page.encInitial ? page.encInitial[stream + "/" + k] : undefined; }
    function sizeOf(e) { return e ? e.width + "*" + e.height : ""; }
    readonly property string curSize: v("width") + "*" + v("height")

    // The main stream's choices are the table's main entries; the others' are
    // the entries grouped under the current main resolution.
    readonly property var entries: {
        var out = [], seen = {};
        var mw = cfg["mainStream/width"], mh = cfg["mainStream/height"];
        for (var i = 0; i < groups.length; i++) {
            var g = groups[i];
            if (stream === "mainStream") {
                var k = sizeOf(g.mainStream);
                if (!seen[k]) { seen[k] = true; out.push(g.mainStream); }
            } else if (g.mainStream && g.mainStream.width === mw && g.mainStream.height === mh
                       && g[tableKey]) {
                out.push(g[tableKey]);
            }
        }
        return out;
    }
    // The entry at this resolution, else the first.
    function entryFor(size) {
        for (var i = 0; i < entries.length; i++)
            if (sizeOf(entries[i]) === size)
                return entries[i];
        return entries.length > 0 ? entries[0] : null;
    }
    readonly property var cur: entryFor(curSize)
    readonly property var rates: StreamTable.withCurrent(cur ? cur.frameRate : [], v("frameRate"))
    readonly property var bitRates: StreamTable.withCurrent(cur ? cur.bitRate : [], v("bitRate"))

    // xe/ke: the encoding format choices. The range lists h264/h265 when
    // <encCtrl> allows it for main (bit 1) or sub (bit 2); otherwise only
    // H.265 when the stream is H.265 and supports H.265+.
    readonly property bool smartOk: stream !== "thirdStream" && v("videoEncType") === 1
                                    && v("smartH265Support") === true
    readonly property var fmtOptions: {
        var gate = stream === "mainStream" ? rng.mainEncTypeCfg : stream === "subStream" ? rng.subEncTypeCfg : false;
        return gate ? ["0", "1"] : smartOk ? ["1"] : [];
    }
    // Ee: gop min..max from the reply when the range has it (<encCtrl> bit 0;
    // main and sub only). The reply's <ability><gopRange> list (per H.265+
    // level) isn't read: both probed devices send it empty.
    readonly property var gopOptions: {
        if (stream === "thirdStream" || !rng.gopCfg || !(v("gopMax") > 0))
            return [];
        var out = [];
        for (var g = v("gopMin"); g <= v("gopMax"); g++)
            out.push(String(g));
        return out;
    }
    readonly property bool smartOn: v("smartH265Enable") === true

    function withDefault(list, def, fmt) {
        return list.map(function (x) {
            return x === def ? qsTr("%1 (Default)").arg(fmt(x)) : fmt(x);
        });
    }
    function fmtLabel(t) {
        return t === "1" ? (sc.smartOn ? qsTr("Intelligent H.265+") : "H.265") : "H.264";
    }
    // A new resolution takes its entry's default frame rate and bitrate
    // (or the first), and the defaults' (cmd 112) I-frame interval and
    // encoding format.
    function pickResolution(size) {
        var e = entryFor(size);
        if (!e || sizeOf(e) !== size) // the size in use, which isn't in the table
            return;
        var wh = size.split("*");
        var c = { width: parseInt(wh[0]), height: parseInt(wh[1]),
                  frameRate: e.frameRate.indexOf(e.defFrameRate) >= 0 ? e.defFrameRate : e.frameRate[0],
                  bitRate: e.bitRate.indexOf(e.defBitRate) >= 0 ? e.defBitRate : e.bitRate[0] };
        if (initialOf("gop") !== undefined) c.gop = initialOf("gop");
        if (initialOf("videoEncType") !== undefined) c.videoEncType = initialOf("videoEncType");
        page.saveStream(stream, c, true);
    }
    // H.265+ forces a 4x I-frame interval; turning it off goes back to
    // the default interval.
    function setSmart(on) {
        var c = { smartH265Enable: on };
        if (on) c.gop = 4;
        else if (initialOf("gop") !== undefined) c.gop = initialOf("gop");
        page.saveStream(stream, c, true);
    }

    collapsible: true
    summary: [page.sizeLabel(curSize),
              v("frameRate") ? qsTr("%1 fps").arg(v("frameRate")) : "",
              v("bitRate") ? page.rateLabel(v("bitRate")) : "",
              fmtOptions.length > 0 ? fmtLabel(String(v("videoEncType"))) : ""]
              .filter(function (x) { return x; }).join(" · ")

    Connections {
        target: page
        function onStreamChangeCanceled() {
            sizeRow.revert();
            formatRow.revert();
        }
    }
    EnumRow {
        id: sizeRow
        label: qsTr("Resolution")
        hint: qsTr("A higher resolution shows more detail.")
        enabledCtl: page.isAdmin && options.length > 1
        options: StreamTable.withCurrent(sc.entries.map(sc.sizeOf), sc.curSize)
        labels: options.map(page.sizeLabel)
        value: sc.curSize
        onCommit: (val) => sc.pickResolution(val)
    }
    EnumRow {
        visible: !!sc.v("frameRate")
        label: qsTr("Frame rate")
        hint: qsTr("More frames per second make movement look smoother.")
        enabledCtl: page.isAdmin && options.length > 1
        options: sc.rates.map(String)
        labels: sc.withDefault(sc.rates, sc.cur ? sc.cur.defFrameRate : 0,
                               function (x) { return qsTr("%1 fps").arg(x); })
        value: String(sc.v("frameRate"))
        onCommit: (val) => page.saveStream(sc.stream, { frameRate: parseInt(val) }, false)
    }
    EnumRow {
        visible: !!sc.v("bitRate")
        label: qsTr("Max bitrate")
        hint: qsTr("At the same resolution and frame rate, a higher bitrate looks better but needs more bandwidth.")
        enabledCtl: page.isAdmin && options.length > 1
        options: sc.bitRates.map(String)
        labels: sc.withDefault(sc.bitRates, sc.cur ? sc.cur.defBitRate : 0, page.rateLabel)
        value: String(sc.v("bitRate"))
        onCommit: (val) => page.saveStream(sc.stream, { bitRate: parseInt(val) }, false)
    }
    EnumRow {
        id: formatRow
        visible: sc.fmtOptions.length > 0
        label: qsTr("Encoding format")
        hint: qsTr("Compared with H.264, H.265 compresses better for higher-quality video, and needs more computing power and newer hardware to play.")
        enabledCtl: page.isAdmin && options.length > 1
        options: sc.fmtOptions
        labels: options.map(sc.fmtLabel)
        value: String(sc.v("videoEncType"))
        onCommit: (val) => {
            var c = { videoEncType: parseInt(val) };
            if (val !== "1" && sc.smartOn) {
                c.smartH265Enable = false;
                if (sc.initialOf("gop") !== undefined) c.gop = sc.initialOf("gop");
            }
            page.saveStream(sc.stream, c, true);
        }
    }
    SwitchRow {
        visible: sc.smartOk
        label: qsTr("Intelligent H.265+")
        hint: qsTr("A lower bitrate saves space but can cost picture quality.")
        enabledCtl: page.isAdmin
        checked: sc.smartOn
        onCommit: (on) => sc.setSmart(on)
    }
    EnumRow {
        visible: sc.v("gop") > 0
        label: qsTr("I-frame interval")
        hint: sc.smartOn ? qsTr("Intelligent H.265+ uses a 4x interval.")
                         : qsTr("A smaller interval gives a sharper picture and bigger files; a larger one, a softer picture and smaller files.")
        enabledCtl: page.isAdmin && !sc.smartOn && sc.gopOptions.length > 1
        options: sc.gopOptions.length > 0 ? sc.gopOptions : [String(sc.v("gop"))]
        labels: options.map(function (g) { return g + "x"; })
        value: String(sc.v("gop"))
        onCommit: (val) => page.saveStream(sc.stream, { gop: parseInt(val) }, false)
    }
}
