import QtQuick
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// - Image Stitching Distance: Distance (m), steps of 0.1 between
//   range.distance min and max, shown with one decimal.
// - Image Stitching Position: Horizontal (xPixel) and Vertical (yPixel),
//   steps of 1. Each control writes on release; a failure toasts "Operation
//   failed. Please try again." and puts the old value back. Restore Default
//   Value writes the device's defaults (initial) and is inert while every
//   value already equals them. Not ported: the live preview above the
//   controls (the stream is on the Live View page here).
SettingsCard {
    id: card
    readonly property var cfg: page.feat("binoStitchCfg")
    readonly property var val: cfg && cfg.value ? cfg.value : ({ "distance": 0, "xPixel": 0, "yPixel": 0 })
    readonly property var rng: cfg && cfg.range ? cfg.range : ({})
    readonly property var init: cfg && cfg.initial ? cfg.initial : ({ "distance": 0, "xPixel": 0, "yPixel": 0 })
    readonly property bool atDefault: Math.round(val.distance * 10) === Math.round(init.distance * 10)
                                      && val.xPixel === init.xPixel && val.yPixel === init.yPixel
    property bool busy: false

    visible: cfg !== null && cfg.value !== undefined
    title: qsTr("Image Stitching")
    collapsible: true
    stateKey: "display/binoStitch"

    function write(v) {
        card.busy = true;
        Devices.writeFeature(page.deviceRow, "binoStitchCfg", { "value": Object.assign({}, card.val, v) });
    }
    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:binoStitchCfg" || !card.busy) return;
            card.busy = false;
            if (!ok) {
                page.toastRequested(qsTr("Operation failed. Please try again."));
                // Rebind the sliders to the stored value.
                page.readFeature(page.deviceRow, "binoStitchCfg");
            }
        }
    }

    SettingsSubHeader { text: qsTr("Image Stitching Distance") }
    SliderRow {
        label: qsTr("Distance (m)")
        hint: qsTr("Things at this distance line up best in the joined picture.")
        enabledCtl: page.isAdmin && !card.busy
        decimals: 1
        from: Math.round((card.rng.distance ? card.rng.distance.min : 0) * 10)
        to: Math.round((card.rng.distance ? card.rng.distance.max : 1) * 10)
        value: Math.round(card.val.distance * 10)
        onCommit: (v) => card.write({ "distance": v / 10 })
    }
    SettingsSubHeader { text: qsTr("Image Stitching Position") }
    SliderRow {
        label: qsTr("Horizontal")
        hint: qsTr("Shift the two pictures sideways or up and down until they line up.")
        enabledCtl: page.isAdmin && !card.busy
        from: card.rng.xPixel ? card.rng.xPixel.min : -1
        to: card.rng.xPixel ? card.rng.xPixel.max : 1
        value: card.val.xPixel
        onCommit: (v) => card.write({ "xPixel": v })
    }
    SliderRow {
        label: qsTr("Vertical")
        enabledCtl: page.isAdmin && !card.busy
        from: card.rng.yPixel ? card.rng.yPixel.min : -1
        to: card.rng.yPixel ? card.rng.yPixel.max : 1
        value: card.val.yPixel
        onCommit: (v) => card.write({ "yPixel": v })
    }
    ActionRow {
        label: ""
        button: qsTr("Restore Default Value")
        enabledCtl: page.isAdmin && !card.busy && !card.atDefault
        onClicked: card.write({ "distance": card.init.distance, "xPixel": card.init.xPixel, "yPixel": card.init.yPixel })
    }
}
