import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Out-of-View Detection, feature pirMotion (cmd 694/695,
// BaichuanFeaturesPir.cpp), on the Detection page after the Smart AI cards.
// Hidden unless newRfCfg bit 2 (the feature's gate) and the read answered.
//  * Detection Angle: with the switch on and range.panDegrees listing 180 or
//    270; a pick writes panDegrees and toasts "Setting succeeded.".
//  * Detection Sensitivity: with the switch on, one stepped slider per zone
//    (left, middle, right; range.position is always all three) over
//    range.sensitivity min..max, writing that zone's pirCfg item. The zone
//    illustration is left out.
SettingsCard {
    id: card
    readonly property var pm: page.feat("pirMotion")
    readonly property bool on: pm !== null && pm.enable === true
    readonly property var angles: pm !== null ? pm.degreesRange.filter(d => d === 180 || d === 270) : []
    visible: pm !== null
    title: qsTr("Out-of-View Detection")
    description: qsTr("If something moves to the left, in the middle or to the right while the camera looks elsewhere, it turns there to look.")

    function item(pos) {
        var l = pm !== null ? pm.pirCfg : [];
        for (var i = 0; i < l.length; i++)
            if (l[i].position === pos) return l[i];
        return null;
    }
    function writeZone(pos, v) {
        var l = pm.pirCfg.map(function(it) {
            return { "position": it.position, "sensitivity": it.position === pos ? v : it.sensitivity };
        });
        Devices.writeFeature(page.deviceRow, "pirMotion", { "pirCfg": l });
    }

    SwitchRow {
        label: qsTr("Out-of-View Detection")
        enabledCtl: page.isAdmin
        checked: card.on
        onCommit: (v) => Devices.writeFeature(page.deviceRow, "pirMotion", { "enable": v })
    }
    EnumRow {
        id: angleRow
        visible: card.on && card.angles.length > 0
        label: qsTr("Detection Angle")
        hint: card.pm === null ? ""
              : card.pm.panDegrees === 180 ? qsTr("For a camera on a wall: it looks where it matters and leaves out the rest.")
              : card.pm.panDegrees === 270 ? qsTr("For a camera on the ceiling: it sees much more around it.")
              : ""
        options: card.angles.map(d => String(d))
        labels: card.angles.map(d => d + "°")
        value: card.pm !== null ? String(card.pm.panDegrees) : ""
        blankWhenEmpty: true
        enabledCtl: page.isAdmin
        property bool pending: false
        onCommit: (v) => { pending = true; Devices.writeFeature(page.deviceRow, "pirMotion", { "panDegrees": parseInt(v) }); }
    }
    Repeater {
        model: card.on ? ["left", "middle", "right"] : []
        delegate: SliderRow {
            required property string modelData
            Layout.fillWidth: true
            label: modelData === "left" ? qsTr("Left Zone") : modelData === "middle" ? qsTr("Middle Zone") : qsTr("Right Zone")
            hint: modelData === "left" ? qsTr("Detection Sensitivity") : ""
            from: card.pm.sensMin; to: card.pm.sensMax
            value: card.item(modelData) !== null ? card.item(modelData).sensitivity : card.pm.sensMin
            enabledCtl: page.isAdmin
            onCommit: (v) => card.writeZone(modelData, v)
        }
    }
    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:pirMotion" || !angleRow.pending) return;
            angleRow.pending = false;
            page.toastRequested(ok ? qsTr("Setting succeeded.") : qsTr("Operation failed. Please try again."));
        }
    }
}
