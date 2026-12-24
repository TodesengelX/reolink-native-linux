import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Motion sensitivity editors (feature mdSens, cmd 46/47, 51 minus the wire
// value)
//  Saving puts the frame first and renumbers priorities: first = maxNum,
//  then down; Save stays off until both times are set and differ.
//  Zero-length segments are greyed out.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    form: true
    width: 460

    property int row: -1
    property string mode: "frame"        // "frame" | "old"
    property var md: null                // the mdSens value
    // frame mode
    property string action: "ADD"        // "ADD" | "EDIT" | "EDIT_WHOLE_DAY"
    property var frame: ({})
    property var origFrame: null
    // old mode
    property bool unified: true
    property var segs: []                // customised segments (working copy)
    property int globalSens: 10
    property var savedCustom: null

    // 1-16 low, 17-33 middle, 34-50 high.
    function levelTitle(v) {
        return v <= 16 ? qsTr("Low") : v <= 33 ? qsTr("Middle") : qsTr("High");
    }
    function levelDescription(v) {
        return v <= 16
            ? qsTr("Low: reacts only to large movements, such as passing cars or people close by.")
            : v <= 33
            ? qsTr("Medium: also reacts to things like pets, or a person a little way off.")
            : qsTr("High: reacts even to small movements, such as someone creeping about far away.");
    }
    function two(n) { return n < 10 ? "0" + n : "" + n; }
    function hm(h, m) { return two(h) + ":" + two(m); }
    function span(f) { return hm(f.beginHour, f.beginMin) + " - " + hm(f.endHour, f.endMin); }

    // ---- new format -------------------------------------------------------
    function enabledFrames() { return (md && md.sens) ? md.sens.slice() : []; }
    function renumber(list) {
        var max = (md && md.maxNum) || 4;
        return list.slice(0, max).map(function(f, i) {
            return { "priority": max - i, "sensitivity": f.sensitivity,
                     "beginHour": f.beginHour, "beginMin": f.beginMin,
                     "endHour": f.endHour, "endMin": f.endMin };
        });
    }
    function writeFrames(list) {
        Devices.writeFeature(dlg.row, "mdSens", { "sens": renumber(list) });
    }
    function openAdd(row, md) {
        dlg.row = row; dlg.md = md; dlg.mode = "frame"; dlg.action = "ADD";
        dlg.origFrame = null;
        dlg.frame = { "sensitivity": md.sensDef, "beginHour": -1, "beginMin": -1, "endHour": -1, "endMin": -1 };
        dlg.title = qsTr("Add Sensitivity Schedule");
        open();
    }
    function openEdit(row, md, f) {
        dlg.row = row; dlg.md = md; dlg.mode = "frame"; dlg.action = "EDIT";
        dlg.origFrame = f;
        dlg.frame = Object.assign({}, f);
        dlg.title = qsTr("Edit Schedule");
        open();
    }
    function openWholeDay(row, md) {
        dlg.row = row; dlg.md = md; dlg.mode = "frame"; dlg.action = "EDIT_WHOLE_DAY";
        dlg.origFrame = null;
        dlg.frame = { "sensitivity": md.sensDef, "beginHour": 0, "beginMin": 0, "endHour": 23, "endMin": 59 };
        dlg.title = qsTr("Other Periods");
        open();
    }
    readonly property bool frameSaveDisabled: action !== "EDIT_WHOLE_DAY"
        && (frame.beginHour < 0 || frame.beginMin < 0 || frame.endHour < 0 || frame.endMin < 0
            || (frame.beginHour === frame.endHour && frame.beginMin === frame.endMin))
    function saveFrame() {
        if (action === "EDIT_WHOLE_DAY") {
            Devices.writeFeature(dlg.row, "mdSens", { "sensDef": frame.sensitivity });
            return;
        }
        var rest = enabledFrames();
        if (action === "EDIT")
            rest = rest.filter(function(f) { return f.priority !== origFrame.priority; });
        writeFrames([frame].concat(rest));
    }
    function deleteFrame() {
        writeFrames(enabledFrames().filter(function(f) { return f.priority !== origFrame.priority; }));
    }

    // ---- old format -------------------------------------------------------
    function defaultSegs(s) {
        return [{ "beginHour": 0, "beginMin": 0, "endHour": 6, "endMin": 0, "sensitivity": s },
                { "beginHour": 6, "beginMin": 0, "endHour": 12, "endMin": 0, "sensitivity": s },
                { "beginHour": 12, "beginMin": 0, "endHour": 18, "endMin": 0, "sensitivity": s },
                { "beginHour": 18, "beginMin": 0, "endHour": 23, "endMin": 59, "sensitivity": s }];
    }
    function isEmptySeg(s) { return s.beginHour === s.endHour && s.beginMin === s.endMin; }
    function openOld(row, md) {
        dlg.row = row; dlg.md = md; dlg.mode = "old";
        var f = (md.segments || []).map(function(s) { return Object.assign({}, s); });
        dlg.segs = f;
        dlg.savedCustom = null;
        dlg.globalSens = f.length > 0 ? f[0].sensitivity : 10;
        dlg.unified = f.every(function(s) { return s.sensitivity === f[0].sensitivity; });
        var real = f.filter(function(s) { return !isEmptySeg(s); });
        if (real.length === 1) {
            dlg.globalSens = real[0].sensitivity;
            dlg.unified = true;
        }
        dlg.title = qsTr("Motion Detection");
        open();
    }
    function toggleUnified() {
        if (unified) {
            segs = savedCustom ? savedCustom : defaultSegs(globalSens);
        } else {
            savedCustom = segs.map(function(s) { return Object.assign({}, s); });
        }
        unified = !unified;
    }
    // The boundary list: first segment's start, then each segment's end.
    function points() {
        var p = [];
        for (var i = 0; i < segs.length; i++) {
            if (i === 0) p.push(segs[0].beginHour * 60 + segs[0].beginMin);
            p.push(segs[i].endHour * 60 + segs[i].endMin);
        }
        return p;
    }
    function setPoint(n, minutes) {
        var p = points();
        for (var r = 0; r < p.length; r++)
            if ((r < n && p[r] > minutes) || (r > n && p[r] < minutes))
                p[r] = minutes;
        p[n] = minutes;
        var out = [];
        for (var i = 0; i + 1 < p.length; i++)
            out.push({ "beginHour": Math.floor(p[i] / 60), "beginMin": p[i] % 60,
                       "endHour": Math.floor(p[i + 1] / 60), "endMin": p[i + 1] % 60,
                       "sensitivity": segs[i].sensitivity });
        segs = out;
    }
    function setSegSens(i, v) {
        var out = segs.map(function(s) { return Object.assign({}, s); });
        out[i].sensitivity = v;
        segs = out;
    }
    function saveOld() {
        var out = unified
            ? (md.segments || []).map(function(s) { return Object.assign({}, s, { "sensitivity": globalSens }); })
            : segs;
        Devices.writeFeature(dlg.row, "mdSens", { "segments": out });
    }

    component TimePick: RowLayout {
        id: tp
        property string label: ""
        property int hour: -1
        property int minute: -1
        property bool editable: true
        signal changed(int h, int m)
        spacing: 6
        Text { text: tp.label; color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
        AppSpinBox {
            from: -1; to: 23; value: tp.hour; editable: true; enabled: tp.editable
            textFromValue: function(v) { return v < 0 ? "--" : dlg.two(v); }
            valueFromText: function(t) { var n = parseInt(t); return isNaN(n) ? -1 : n; }
            onValueModified: tp.changed(value, tp.minute < 0 ? 0 : tp.minute)
        }
        Text { text: ":"; color: Theme.text }
        AppSpinBox {
            from: -1; to: 59; value: tp.minute; editable: true; enabled: tp.editable
            textFromValue: function(v) { return v < 0 ? "--" : dlg.two(v); }
            valueFromText: function(t) { var n = parseInt(t); return isNaN(n) ? -1 : n; }
            onValueModified: tp.changed(tp.hour < 0 ? 0 : tp.hour, value)
        }
    }
    component SensSlider: ColumnLayout {
        id: ss
        property string label: qsTr("Sensitivity")
        property int value: 10
        property bool enabledCtl: true
        signal moved(int v)
        spacing: 2
        RowLayout {
            Text { text: ss.label; color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
            Text { text: dlg.levelTitle(ss.value) + " (" + ss.value + ")"; color: Theme.textSoft; font.pixelSize: 12 }
        }
        Slider {
            Layout.fillWidth: true
            from: 1; to: 50; stepSize: 1
            enabled: ss.enabledCtl
            value: ss.value
            onMoved: ss.moved(Math.round(value))
        }
    }

    contentItem: ColumnLayout {
        spacing: 12

        // ---- frame ----
        TimePick {
            visible: dlg.mode === "frame" && dlg.action !== "EDIT_WHOLE_DAY"
            label: qsTr("Start time")
            hour: dlg.frame.beginHour === undefined ? -1 : dlg.frame.beginHour
            minute: dlg.frame.beginMin === undefined ? -1 : dlg.frame.beginMin
            onChanged: (h, m) => dlg.frame = Object.assign({}, dlg.frame, { "beginHour": h, "beginMin": m })
        }
        TimePick {
            visible: dlg.mode === "frame" && dlg.action !== "EDIT_WHOLE_DAY"
            label: qsTr("End time")
            hour: dlg.frame.endHour === undefined ? -1 : dlg.frame.endHour
            minute: dlg.frame.endMin === undefined ? -1 : dlg.frame.endMin
            onChanged: (h, m) => dlg.frame = Object.assign({}, dlg.frame, { "endHour": h, "endMin": m })
        }
        SensSlider {
            visible: dlg.mode === "frame"
            Layout.fillWidth: true
            label: dlg.action === "EDIT_WHOLE_DAY" ? qsTr("All-Day Sensitivity") : qsTr("Sensitivity")
            value: dlg.frame.sensitivity || 10
            onMoved: (v) => dlg.frame = Object.assign({}, dlg.frame, { "sensitivity": v })
        }
        Text {
            visible: dlg.mode === "frame"
            Layout.fillWidth: true
            text: dlg.levelDescription(dlg.frame.sensitivity || 10)
            color: Theme.textSoft; font.pixelSize: 12; wrapMode: Text.WordWrap
        }
        ActionButton {
            visible: dlg.mode === "frame" && dlg.action === "EDIT"
            text: qsTr("Delete This Schedule")
            onClicked: { dlg.deleteFrame(); dlg.close(); }
        }

        // ---- old ----
        SensSlider {
            visible: dlg.mode === "old" && dlg.unified
            Layout.fillWidth: true
            value: dlg.globalSens
            onMoved: (v) => dlg.globalSens = v
        }
        Repeater {
            model: dlg.mode === "old" && !dlg.unified ? dlg.segs : []
            delegate: ColumnLayout {
                required property var modelData
                required property int index
                Layout.fillWidth: true
                spacing: 4
                TimePick {
                    Layout.fillWidth: true
                    label: index === 0 ? qsTr("Start") : ""
                    visible: index === 0
                    hour: modelData.beginHour; minute: modelData.beginMin
                    editable: false
                }
                SensSlider {
                    Layout.fillWidth: true
                    label: dlg.span(modelData)
                    value: modelData.sensitivity
                    enabledCtl: !dlg.isEmptySeg(modelData)
                    onMoved: (v) => dlg.setSegSens(index, v)
                }
                TimePick {
                    Layout.fillWidth: true
                    label: index === dlg.segs.length - 1 ? qsTr("End") : qsTr("Boundary")
                    hour: modelData.endHour; minute: modelData.endMin
                    editable: index !== dlg.segs.length - 1
                    onChanged: (h, m) => dlg.setPoint(index + 1, h * 60 + m)
                }
            }
        }
        ActionButton {
            visible: dlg.mode === "old"
            text: dlg.unified ? qsTr("Customize Sensitivity Schedule") : qsTr("Restore to Unified Sensitivity")
            onClicked: dlg.toggleUnified()
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
            ActionButton {
                id: defaultBtn
                text: qsTr("Save")
                primary: true
                enabled: dlg.mode === "old" || !dlg.frameSaveDisabled
                onClicked: {
                    if (dlg.mode === "old") dlg.saveOld(); else dlg.saveFrame();
                    dlg.close();
                }
            }
        }
    }
}
