import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

//  * the mode switch, with "Smart Battery mode is now on." / "... is
//    disabled." after a write (a failure toasts the generic error).
//  * while on, "Scheduled Recording Settings by Battery Level": a two-thumb
//    0-100 % slider held inside range.minPercent..maxPercent that saves
//    lowPercent / highPercent (the smaller one as low), with the bands under
//    it: 0-low "Disable Scheduled Recording", low-high "Standard (Low Frame
//    Rate)", high-100 "Smooth", each only when it isn't empty.
//  * while on and range.fps lists rates, "Low Frame Rate (fps)" showing
//    value.fps when it is 5 or less, opening the frame rate picker.
AppDialog {
    id: dlg
    width: Math.min(640, (Overlay.overlay ? Overlay.overlay.width : 640) - 80)
    title: qsTr("Smart Battery Mode")

    property int deviceRow: -1
    property var pm: null            // the powerMode feature value
    property bool enabledCtl: true
    signal toast(string message)
    signal fpsRequested()

    property var pendingMode: undefined
    readonly property bool on: pm !== null && pm.mode === true
    readonly property int lo: pm ? Math.min(pm.lowPercent, pm.highPercent) : 0
    readonly property int hi: pm ? Math.max(pm.lowPercent, pm.highPercent) : 0
    function stop(v) {
        if (!pm || pm.maxPercent <= pm.minPercent) return v;
        return Math.max(pm.minPercent, Math.min(pm.maxPercent, v));
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, err) {
            if (row !== dlg.deviceRow || command !== "feature:powerMode" || dlg.pendingMode === undefined) return;
            var m = dlg.pendingMode;
            dlg.pendingMode = undefined;
            dlg.toast(!ok ? qsTr("Operation failed. Please try again.")
                          : m ? qsTr("Smart Battery mode is now on.") : qsTr("Smart Battery mode is now off."));
        }
    }

    ColumnLayout {
        width: parent.width
        spacing: Theme.spacing
        SwitchRow {
            Layout.fillWidth: true
            label: qsTr("Smart Battery Mode")
            enabledCtl: dlg.enabledCtl && dlg.pm !== null; checked: dlg.on
            onCommit: (v) => {
                dlg.pendingMode = v;
                Devices.writeFeature(dlg.deviceRow, "powerMode", { "mode": v });
            }
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("When on, PIR recordings stay smooth at any battery level. When off, recording on schedule stops as well once 1% is left.")
            color: Theme.textMuted; font.pixelSize: 12
        }
        RangeSliderRow {
            visible: dlg.on
            Layout.fillWidth: true
            label: qsTr("Scheduled Recording Settings by Battery Level")
            enabledCtl: dlg.enabledCtl
            // 0-100 with the range's stops.
            from: 0; to: 100
            first: dlg.lo; second: dlg.hi
            onCommit: (a, b) => Devices.writeFeature(dlg.deviceRow, "powerMode",
                                                     { "lowPercent": dlg.stop(Math.min(a, b)),
                                                       "highPercent": dlg.stop(Math.max(a, b)) })
        }
        ColumnLayout {
            visible: dlg.on
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: {
                    var p = dlg.pm, out = [];
                    if (!p) return out;
                    var v = p.lowPercent, v2 = p.highPercent;
                    if (v !== 0 && v2 !== 0 && dlg.lo > 0)
                        out.push({ c: Theme.dangerText, t: "0%-" + dlg.lo + "% " + qsTr("Disable Scheduled Recording") });
                    if (v !== v2 && dlg.lo < dlg.hi)
                        out.push({ c: Theme.textMuted, t: dlg.lo + "%-" + dlg.hi + "% " + qsTr("Standard (Low Frame Rate)") });
                    if (v !== 100 && v2 !== 100 && dlg.hi < 100)
                        out.push({ c: Theme.accent, t: dlg.hi + "%-100% " + qsTr("Smooth") });
                    return out;
                }
                RowLayout {
                    required property var modelData
                    spacing: 8
                    Rectangle { width: 10; height: 10; radius: 5; color: parent.modelData.c }
                    Text { text: parent.modelData.t; color: Theme.text; font.pixelSize: 12 }
                }
            }
        }
        ActionRow {
            visible: dlg.on && dlg.pm && dlg.pm.fpsList && dlg.pm.fpsList.length > 0
            Layout.fillWidth: true
            label: qsTr("Low Frame Rate (fps)")
            hint: qsTr("Fewer frames: less smooth, but easy on the battery. Good for recording for hours.")
            tag: dlg.pm && dlg.pm.fps <= 5 ? String(dlg.pm.fps) : ""
            button: qsTr("Change…"); enabledCtl: dlg.enabledCtl
            onClicked: dlg.fpsRequested()
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Close"); onClicked: dlg.close() }
        }
    }
}
