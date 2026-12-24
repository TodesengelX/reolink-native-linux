import QtQuick
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The scene's picture (when the camera has scene pictures) and the Brightness
// Settings (EV and WDR). entry: { type:
// bdDayCtrl|bdNightCtrl|bdColorNightCtrl, scene, title }. The block's <mode>,
// <bright><cur> (brightness) and <dark><cur> (shadows).
ColumnLayout {
    id: ls
    property var entry: ({})
    readonly property string tag: dn.tags[entry.type] || ""
    function v(k) { return page.img[tag + "/" + k]; }
    function n(k, d) { var x = parseInt(v(k)); return isNaN(x) ? d : x; }
    // ispCfg.initial (cmd 132).
    function initial(k) {
        var d = disp.def(tag + "/" + k);
        return d === undefined ? 0 : parseInt(d);
    }
    readonly property bool manual: v("mode") === "manual"
    function save(changes) {
        var c = {};
        for (var k in changes) c[tag + "/" + k] = changes[k];
        Devices.writeBcConfig(page.deviceRow, 26, 25, c);
    }
    // The scene's own picture (feature ispScene), each slider when the ISP
    // lists it.
    readonly property var sceneCfg: disp.sceneAdj ? (page.ispScenes[entry.scene] || null) : null
    readonly property var sceneKeys: [["bright", 8, qsTr("Brightness")], ["contrast", 9, qsTr("Contrast")],
                                      ["saturation", 10, qsTr("Saturation")], ["hue", 11, qsTr("Tint")],
                                      ["sharpen", 12, qsTr("Sharpness")]]
        .filter(function (k) { return disp.ispOk(k[1]); })
    function saveScene(changes) {
        Devices.writeFeature(page.deviceRow, "ispScene", Object.assign({}, ls.sceneCfg, changes));
    }

    Layout.fillWidth: true
    spacing: 0

    SettingsSubHeader { text: ls.entry.title || "" }

    // Image Settings for this scene.
    Repeater {
        model: ls.sceneCfg ? ls.sceneKeys : []
        SliderRow {
            required property var modelData
            label: modelData[2]
            enabledCtl: page.isAdmin
            value: ls.sceneCfg[modelData[0]]
            onCommit: (x) => { var c = {}; c[modelData[0]] = x; ls.saveScene(c); } }
    }
    ActionRow { label: qsTr("Restore Default Value"); button: qsTr("Restore")
        visible: ls.sceneCfg !== null && ls.sceneKeys.length > 0 && disp.ispDef !== null
        readonly property var changes: {
            var c = {};
            if (!ls.sceneCfg) return c;
            for (var i = 0; i < ls.sceneKeys.length; i++) {
                var k = ls.sceneKeys[i][0], d = disp.def(k);
                if (d !== undefined && parseInt(d) !== ls.sceneCfg[k]) c[k] = parseInt(d);
            }
            return c;
        }
        enabledCtl: page.isAdmin && Object.keys(changes).length > 0
        onClicked: ls.saveScene(changes) }

    // Brightness Settings.
    EnumRow { label: qsTr("Brightness Settings"); enabledCtl: page.isAdmin
        options: ["auto", "manual"]
        labels: [qsTr("Auto"), qsTr("Manual")]
        value: ls.v("mode") || "auto"
        onCommit: (x) => ls.save({ "mode": x }) }
    SliderRow { label: qsTr("EV Compensation"); visible: ls.manual; enabledCtl: page.isAdmin
        from: ls.n("bright/min", 0); to: ls.n("bright/max", 255)
        value: ls.n("bright/cur", 128)
        onCommit: (x) => ls.save({ "bright/cur": x }) }
    SliderRow { label: qsTr("WDR"); visible: ls.manual; enabledCtl: page.isAdmin
        from: ls.n("dark/min", 0); to: ls.n("dark/max", 255)
        value: ls.n("dark/cur", 128)
        onCommit: (x) => ls.save({ "dark/cur": x }) }
    ActionRow { label: qsTr("Restore Default Value"); button: qsTr("Restore")
        visible: ls.manual
        enabledCtl: page.isAdmin && (ls.n("bright/cur", 0) !== ls.initial("bright/cur")
                                     || ls.n("dark/cur", 0) !== ls.initial("dark/cur"))
        onClicked: ls.save({ "bright/cur": ls.initial("bright/cur"), "dark/cur": ls.initial("dark/cur") }) }
}
