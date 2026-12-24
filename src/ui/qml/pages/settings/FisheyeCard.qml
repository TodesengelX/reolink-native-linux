import QtQuick
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Display group "Fisheye Cameras".
// - Image Layout: range.imageType without fourPanel / twoPanel; choosing one
//   asks first ("Important Notice", the camera restarts and privacy mask /
//   zones / object size are cleared), then writes and toasts "Saved. The
//   device is restarting." (the phone then jumps to its home page, here the
//   device simply reconnects). The row needs channelAbility.fishEye ver 1
//   (displayGates.fishEyeLayout).
// - Display Modes: Installation Method (range.installType ordered top, wall,
//   floor = Ceiling, Wall, Desktop) and Image Rotation (slider rotationAngle
//   min..max in degrees). Each write sends the whole value; failures toast
//   "Operation failed. Please try again.".
SettingsCard {
    id: card
    readonly property var cfg: page.feat("fishEyeCfg")
    readonly property var val: cfg && cfg.value ? cfg.value : ({})
    readonly property var rng: cfg && cfg.range ? cfg.range : ({})
    readonly property var layouts: (rng.imageType || []).filter(function (t) {
        return t !== "fourPanel" && t !== "twoPanel"; })
    readonly property var layoutLabel: ({ "original": qsTr("Fisheye View"), "fivePanel": qsTr("Quad + 1 View"),
                                         "fourPanel": qsTr("Expansion"), "twoPanel": qsTr("Dual Panoramic View"),
                                         "twoPanoramic": qsTr("Dual Panoramic View") })
    readonly property var installOrder: ["top", "wall", "floor"]
    readonly property var installLabel: ({ "top": qsTr("Ceiling"), "wall": qsTr("Wall"), "floor": qsTr("Desktop") })
    property string pending: ""
    property string busy: ""

    visible: cfg !== null && cfg.value !== undefined
    title: qsTr("Fisheye Cameras")
    collapsible: true
    stateKey: "display/fisheye"

    function write(changes) {
        var v = Object.assign({}, card.val, changes);
        card.busy = Object.keys(changes)[0];
        Devices.writeFeature(page.deviceRow, "fishEyeCfg", { "value": v });
    }
    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:fishEyeCfg" || card.busy === "") return;
            var what = card.busy;
            card.busy = "";
            if (!ok)
                page.toastRequested(qsTr("Operation failed. Please try again."));
            else if (what === "imageType")
                page.toastRequested(qsTr("Saved. The device is restarting."));
        }
    }

    EnumRow {
        visible: disp.gate("fishEyeLayout") && card.layouts.length > 0
        label: qsTr("Image Layout")
        enabledCtl: page.isAdmin && card.busy === ""
        options: card.layouts
        labels: card.layouts.map(function (t) { return card.layoutLabel[t] || t; })
        value: card.layouts.indexOf(card.val.imageType) >= 0 ? card.val.imageType : ""
        blankWhenEmpty: true
        onCommit: (v) => { if (v !== card.val.imageType) { card.pending = v; ask.open(); } }
    }
    EnumRow {
        visible: card.val.imageType !== "original"
        label: qsTr("Installation Method")
        enabledCtl: page.isAdmin && card.busy === ""
        options: card.installOrder.filter(function (t) { return (card.rng.installType || []).indexOf(t) >= 0; })
        labels: options.map(function (t) { return card.installLabel[t]; })
        value: card.val.installType || ""
        onCommit: (v) => card.write({ "installType": v })
    }
    SliderRow {
        visible: card.val.imageType !== "original"
        label: qsTr("Image Rotation")
        enabledCtl: page.isAdmin && card.busy === ""
        from: card.rng.rotationAngle ? card.rng.rotationAngle.min : 0
        to: card.rng.rotationAngle ? card.rng.rotationAngle.max : 0
        value: card.val.rotationAngle || 0
        unit: "°"
        onCommit: (v) => card.write({ "rotationAngle": v })
    }

    ConfirmDialog {
        id: ask
        title: qsTr("Important Notice")
        message: qsTr("The camera restarts and forgets its privacy masks, detection zones and object sizes. Go ahead?")
        confirmLabel: qsTr("Switch")
        onConfirmed: card.write({ "imageType": card.pending })
    }
}
