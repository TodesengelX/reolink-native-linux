import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "../../components/TimeText.js" as TimeText

// Sports Mode (with: remaining time, countdown, OSD group match name /
// timestamp / logo, stream group, stop tips -> guide, intro, Start
// Recording). Feature sportRecord (852/853, BaichuanFeaturesSport.cpp). A
// standalone camera, super user. Each row saves at once; the countdown stays
// here and goes with Start Recording.
SettingsCard {
    id: sp
    readonly property var cfg: page.feat("sportRecord")
    readonly property bool on: cfg !== null && cfg !== undefined && cfg.current !== undefined
    readonly property int osd: on ? cfg.osdAbility : 0
    readonly property var cur: on ? cfg.current : ({})
    readonly property var opts: on ? cfg.options : []
    property bool countdown: false
    property bool starting: false
    visible: on && !page.isNvr && (page.userRole === "" || page.userRole === "psd-super")
    title: qsTr("Sports Mode")
    description: qsTr("Sports Mode is a recording mode specifically designed for sporting events. It supports high-frame-rate, ultra-high-definition capture and continuous local storage, faithfully preserving every thrilling moment of the game and providing high-quality, complete footage for post-match tactical analysis and highlight editing.")
    collapsible: true
    stateKey: "recording/sportsMode"
    summary: on ? cur.width + "*" + cur.height + " · " + cur.framerate + " " + qsTr("FPS") : ""

    function humanize(s) { return TimeText.words(s); }
    function nameError(v) {
        if (!v.trim() || v.length > 31 || !/^[a-zA-Z0-9\[\] {}=+()\-]+$/.test(v)
                || !/^(?! )(?!.* $)(?!.* {2,}).*$/.test(v))
            return qsTr("Please enter valid characters.");
        return "";
    }
    function write(v) { Devices.writeFeature(page.deviceRow, "sportRecord", v); }
    function block(name, change) { return Object.assign({}, cfg[name], change); }
    function resKey(o) { return o.width + "*" + o.height; }
    function uniq(list) { return list.filter(function (x, i) { return list.indexOf(x) === i; }); }
    readonly property var resolutions: uniq(opts.map(resKey))
    readonly property var sameRes: opts.filter(function (o) { return resKey(o) === resKey(cur); })
    readonly property var bitrates: uniq(sameRes.map(function (o) { return String(o.bitrate); }))
    readonly property var framerates: uniq(sameRes.map(function (o) { return String(o.framerate); }))
    // the timestamp positions.
    readonly property var tsKeys: ["topLeft", "topCenter", "topRight", "bottomLeft", "bottomCenter", "bottomRight"]
    readonly property var tsPos: ({ "topLeft": [1, 1], "topCenter": [65537, 1], "topRight": [65536, 1],
                                    "bottomLeft": [1, 65536], "bottomCenter": [65537, 65536], "bottomRight": [65536, 65536] })
    function tsValue() {
        var t = on ? cfg.timestampCfg : null;
        if (!t || !t.enable) return "disabled";
        for (var k in tsPos)
            if (tsPos[k][0] === t.topLeftX && tsPos[k][1] === t.topLeftY) return k;
        return "disabled";
    }

    // Start Recording checks the storage first (hardDisk non-empty), then
    // sends enable 1 with the countdown and opens the camera's live view.
    function start() {
        if (cfg.recordName.enable) {
            var err = nameError(cfg.recordName.name);
            if (err) { page.saveState = "error"; page.saveError = err; return; }
        }
        starting = true;
        page.readFeature(page.deviceRow, "storage");
    }
    Connections {
        target: Devices
        enabled: sp.starting
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.deviceRow || name !== "storage")
                return;
            if (!value || !value.hardDisk || value.hardDisk.length === 0) {
                sp.starting = false;
                failDialog.open();
                return;
            }
            sp.write({ "enable": true, "countdown": sp.countdown ? 10 : 0 });
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:sportRecord")
                return;
            sp.starting = false;
            if (ok)
                page.openLive(page.deviceRow);
        }
    }

    InfoRow {
        label: qsTr("Recording time left")
        value: sp.on ? sp.humanize(Math.min(sp.cur.batteryDuration, sp.cur.sdCardDuration)) : ""
    }
    SwitchRow {
        label: qsTr("Countdown")
        hint: qsTr("Recording starts after a 10-second countdown.")
        checked: sp.countdown
        onCommit: (v) => sp.countdown = v
    }
    SettingsSubHeader { visible: sp.osd !== 0; text: qsTr("OSD") }
    SwitchRow {
        visible: (sp.osd & 1) !== 0
        label: qsTr("Match Name")
        checked: sp.on && sp.cfg.recordName.enable === true
        onCommit: (v) => sp.write({ "recordName": sp.block("recordName", { "enable": v }) })
    }
    TextRow {
        visible: (sp.osd & 1) !== 0 && sp.on && sp.cfg.recordName.enable === true
        label: qsTr("Match name")
        placeholder: qsTr("Enter match name")
        maxLength: 31
        value: sp.on ? sp.cfg.recordName.name : ""
        onCommit: (v) => {
            var err = sp.nameError(v);
            if (err) { page.saveState = "error"; page.saveError = err; return; }
            if (v !== sp.cfg.recordName.name)
                sp.write({ "recordName": sp.block("recordName", { "name": v }) });
        }
    }
    EnumRow {
        visible: (sp.osd & 4) !== 0
        label: qsTr("Timestamp")
        options: ["disabled"].concat(sp.tsKeys)
        disabledOptions: ["disabled"]
        labels: [qsTr("Off"), qsTr("Top Left"), qsTr("Top Center"), qsTr("Top Right"),
                 qsTr("Bottom Left"), qsTr("Bottom Center"), qsTr("Bottom Right")]
        value: sp.tsValue()
        onCommit: (v) => sp.write({ "timestampCfg": sp.block("timestampCfg",
                                    { "enable": true, "topLeftX": sp.tsPos[v][0], "topLeftY": sp.tsPos[v][1] }) })
    }
    SwitchRow {
        visible: (sp.osd & 2) !== 0
        label: qsTr("Logo Watermark")
        checked: sp.on && sp.cfg.logoCfg.enable === true
        onCommit: (v) => sp.write({ "logoCfg": sp.block("logoCfg", { "enable": v }) })
    }
    SettingsSubHeader { text: qsTr("Video") }
    EnumRow {
        label: qsTr("Resolution")
        options: sp.resolutions.length > 0 ? sp.resolutions : [sp.resKey(sp.cur)]
        value: sp.resKey(sp.cur)
        enabledCtl: sp.resolutions.length > 1
        // the first option with that resolution brings its frame rate and
        // bitrate.
        onCommit: (v) => {
            var o = sp.opts.filter(function (x) { return sp.resKey(x) === v; })[0];
            if (o)
                sp.write({ "resolution": { "width": o.width, "height": o.height },
                           "framerate": o.framerate, "bitrate": o.bitrate });
        }
    }
    EnumRow {
        label: qsTr("Video Bitrate (Kbps)")
        options: sp.bitrates.length > 0 ? sp.bitrates : [String(sp.cur.bitrate)]
        value: String(sp.cur.bitrate)
        enabledCtl: sp.bitrates.length > 1
        onCommit: (v) => sp.write({ "bitrate": Number(v) })
    }
    EnumRow {
        label: qsTr("Frame Rate (FPS)")
        options: sp.framerates.length > 0 ? sp.framerates : [String(sp.cur.framerate)]
        value: String(sp.cur.framerate)
        enabledCtl: sp.framerates.length > 1
        onCommit: (v) => sp.write({ "framerate": Number(v) })
    }
    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 6
        spacing: 16
        Text {
            text: qsTr("How to Stop Sports Mode and View Recordings")
            color: Theme.accent; font.pixelSize: 13; font.underline: true
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: guideDialog.open() }
        }
        Text {
            text: qsTr("Learn More About Sports Mode")
            color: Theme.accent; font.pixelSize: 13
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: Qt.openUrlExternally("https://support.reolink.com/articles/61105293031449-Introduction-to-Reolink-Sports-Mode/") }
        }
        Item { Layout.fillWidth: true }
        ActionButton {
            primary: true
            text: sp.starting ? qsTr("Starting…") : qsTr("Start Recording")
            enabled: !sp.starting && page.isAdmin
            onClicked: sp.start()
        }
    }

    NoticeDialog {
        id: guideDialog
        title: qsTr("Sports Mode Guide")
        message: qsTr("1. How to Exit Sports Mode")
        steps: [qsTr("To exit Sports Mode, click the recording icon in the top-right corner of the Live View screen, or go to Settings to stop recording."),
                qsTr("When you leave, the videos are stored on the camera."),
                qsTr("2. Watching the videos: they're stored on the camera. The app can't play or download Sports Mode videos."),
                qsTr("To watch them, put the camera's card into a card reader on a computer.")]
    }
    NoticeDialog {
        id: failDialog
        title: qsTr("Recording can't start")
        message: qsTr("There's a problem with the storage. Check the card or drive.")
    }
}
