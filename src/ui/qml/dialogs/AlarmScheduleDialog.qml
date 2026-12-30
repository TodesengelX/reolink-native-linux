import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The alarm schedule editor (buzzer, email and FTP channel schedules).
// Schedule version 2.
//  * one 7x24 table shared by every selected detection type. The types are
//    the task's timeTable types the editor can offer. Smart AI rule types
//    (crossline0...): the screen waits while the channel's rules of the kinds
//    the task names are read; a type is offered when a rule's alarmType
//    (prefix + location) matches it. The picker nests them: the kind's title
//    checks all its rules; each rule shows its colour dot and name. Types
//    left out keep their tables on save. Every Smart AI type is dropped when
//    a read fails; here a failed read looks like an unsupported kind, so only
//    that kind's types are dropped.
//  * types start selected when their table has any hour set. The table starts
//    as the first selected type's, else the first type's.
//  * Paint and Erase modes, with Select All / Erase All (confirmed).
//  * saving writes each offered type: selected -> the table, else empty. The
//    entries merge into the task by type. When other online channels exist,
//    it asks whether to save only here or also to sync to channels whose
//    types cover the selected ones.
//  False, so Save is greyed out only when several types are offered and none
//  is selected. Legacy devices (scheduleVersion 1, the email/FTP
//  ScheduleList).
//  There is no type picker.
//  * one grid of 0 (off), 1 (alarm) and 2 (timer): the alarm types' hours
//    (first set table wins per hour), then the timer's as 2 where no alarm
//    hour is. With a timer type the toolbar is Alarm / Timer / Erase.
//  * saving writes the timer type the 2s and every other type the 1s; the
//    caller replaces the whole timeTable with them.
//  * an object of legacy descriptions shows the Event Triggered / Continuous
//    legend instead of the description; a string replaces the description.
//    saveRequested carries each channel's changed entries; the caller merges
//    them by type (version 2) or replaces the timeTable with them (legacy).
AppDialog {
    id: dlg
    onOpened: grid.requestPaint()
    // Only Save, Cancel or Ctrl+W leave the editor: a click outside or Escape
    // would drop the painted hours.
    closePolicy: Popup.NoAutoClose
    keyCloses: true
    closeAction: () => { dlg.loading = false; dlg.close(); }
    width: Math.min(880, (Overlay.overlay ? Overlay.overlay.width : 880) - 80)

    // Emitted with [{ row, timeTable }] to write: this channel first.
    signal saveRequested(var writes, bool synced)

    property int row: -1
    property string description: ""
    property var timeTable: []      // the channel's task timeTable (JSON types)
    property var others: []         // [{ row, channel, name, online, timeTable }]
    property var types: [] // Offered types, in order
    property var selected: []
    property var cells: []          // 168 ints: 0 off, 1 alarm, 2 timer
    property bool legacy: false
    property var legacyDescriptions: null // string or { alarm, timer }
    property string syncDescription: ""
    property int paintType: 1       // legacy: 1 alarm, 2 timer
    property string customTitle: "" // 's title option (timer cell)
    // Our addition: an On/Off switch over the whole schedule. Off saves every
    // offered type with no hours; the painted hours are kept while off.
    property string onOffLabel: ""
    property bool scheduleOn: true
    property bool initialOn: true
    // Continuous recording: the switch is "use a schedule";
    // off records around the clock (every hour set), on follows the grid.
    property bool offMeansAlways: false
    readonly property string fullTable: "1".repeat(168)
    property bool loading: false    // reading Smart AI rules
    property var pendingKinds: []   // Smart AI features still to answer
    property var smartRules: ({})   // alarmType -> { name, location, prefix }
    property var openOpts: ({})
    readonly property var smartKinds: [
        { "prefix": "crossline", "feature": "smartAiCrossline" },
        { "prefix": "intrusion", "feature": "smartAiIntrusion" },
        { "prefix": "loitering", "feature": "smartAiLoitering" },
        { "prefix": "legacy", "feature": "smartAiLegacy" },
        { "prefix": "loss", "feature": "smartAiLoss" }]
    // Rule colours by location, as SmartAiRulesDialog.colorOf.
    readonly property var ruleColors: ["#9254DE", "#F6AB59", "#0CC477"]
    function ruleColor(loc) { return ruleColors[((loc % ruleColors.length) + ruleColors.length) % ruleColors.length]; }
    function smartPrefix(t) {
        for (var i = 0; i < smartKinds.length; i++)
            if (t.indexOf(smartKinds[i].prefix) === 0) return smartKinds[i].prefix;
        return "";
    }
    // The picker's entries: normal types, then one group per Smart AI kind
    // with its rule types ({ type } or { prefix, children }).
    readonly property var pickerEntries: {
        var out = [], groups = {};
        for (var i = 0; i < dlg.types.length; i++) {
            var t = dlg.types[i], p = dlg.smartPrefix(t);
            if (!p) { out.push({ "type": t }); continue; }
            if (!groups[p]) { groups[p] = { "prefix": p, "children": [] }; out.push(groups[p]); }
            groups[p].children.push(t);
        }
        return out;
    }
    property string initialTable: ""
    property var initialSelected: []
    property bool erase: false
    property int step: 0            // 0 edit, 1 how to apply, 2 pick channels
    property var pickRows: []

    readonly property string emptyTable: "0".repeat(168)
    readonly property var labelOf: ({
        "md": qsTr("Any Motion"), "pir": qsTr("Others"), "rf": qsTr("Others"),
        "people": qsTr("Person"),
        "vehicle": qsTr("Vehicle"), "nonMotorVehicle": qsTr("Non-motorized Vehicles"),
        "animal": qsTr("Animal"), "dogCat": qsTr("Animal"), "face": qsTr("Face"),
        "package": qsTr("Package"), "other": qsTr("Others"), "visitor": qsTr("Ring"),
        "crossline": qsTr("Line Crossing Alert"), "intrusion": qsTr("Zone Intrusion Alert"),
        "loitering": qsTr("Zone Loitering Alert"), "legacy": qsTr("Forgotten Object"),
        "loss": qsTr("Object Removal"), "region_statistic": qsTr("Zone Crowding"),
        "cry": qsTr("Crying Sound"), "sound": qsTr("Sound"), "movementDetect": qsTr("Out of View Event"),
        "tamper": qsTr("Tamper Alert"), "lmsg": qsTr("Visitor Message"), "unlock": qsTr("Unlock"),
        "person": qsTr("Person"), "motor vehicle": qsTr("Motor Vehicles"),
        "non-motor vehicle": qsTr("Non-motorized Vehicles") })
    // A YOLO-World channel without <supportLabel>: vehicle reads "Motor
    // Vehicles".
    property bool yoloStandard: false
    function label(t) {
        var r = smartRules[t];
        if (r) return r.name;
        if (t === "vehicle" && yoloStandard) return qsTr("Motor Vehicles");
        return labelOf[t] || qsTr("Others");
    }
    readonly property var dayNames: [qsTr("Sun"), qsTr("Mon"), qsTr("Tue"), qsTr("Wed"),
                                     qsTr("Thu"), qsTr("Fri"), qsTr("Sat")]

    function enabledTable(t) { return t.replace(dlg.emptyTable, "").length !== 0; }
    function tableOf(type) {
        for (var i = 0; i < dlg.timeTable.length; i++)
            if (dlg.timeTable[i].type === type)
                return dlg.timeTable[i].valueTable;
        return dlg.emptyTable;
    }
    function tableString() {
        var s = "";
        for (var i = 0; i < 168; ++i) s += String(cells[i] || 0);
        return s;
    }
    readonly property bool multi: dlg.timeTable.length > 1
    readonly property bool changed: dlg.scheduleOn !== dlg.initialOn || dlg.tableString() !== dlg.initialTable
                                    || JSON.stringify(dlg.selected) !== JSON.stringify(dlg.initialSelected)
    readonly property bool saveDisabled: dlg.scheduleOn && dlg.multi && !dlg.legacy && dlg.selected.length === 0
    function setOn(on) {
        dlg.scheduleOn = on;
        if (!on) return;
        // Back on with nothing painted: all hours, and all types if none.
        if (dlg.tableString() === dlg.emptyTable) dlg.fill(1);
        if (dlg.multi && !dlg.legacy && dlg.selected.length === 0) dlg.selected = dlg.types.slice();
    }
    readonly property bool hasTimerTool: dlg.legacy && dlg.types.indexOf("timer") >= 0
    readonly property int paintValue: dlg.erase ? 0 : (dlg.legacy ? dlg.paintType : 1)

    // Keep a's hour unless it is 0, then take b's.
    function overlay(a, b) {
        var s = "";
        for (var i = 0; i < 168; ++i) s += a.charAt(i) === "0" ? b.charAt(i) : a.charAt(i);
        return s;
    }

    // opts: { legacy, legacyTypes: [keys that are on], legacyDescriptions, title,
    //         syncDescription }
    function openFor(row, timeTable, others, description, opts) {
        opts = opts || {};
        dlg.row = row;
        dlg.customTitle = opts.title || "";
        dlg.onOffLabel = opts.onOffLabel || "";
        dlg.offMeansAlways = opts.offMeansAlways === true;
        dlg.openOpts = { "timeTable": timeTable, "others": others, "description": description, "opts": opts };
        dlg.smartRules = ({});
        var kinds = [];
        if (opts.legacy !== true) {
            var tt0 = timeTable || [];
            for (var k = 0; k < dlg.smartKinds.length; k++)
                for (var m = 0; m < tt0.length; m++)
                    if (String(tt0[m].type).indexOf(dlg.smartKinds[k].prefix) === 0) {
                        kinds.push(dlg.smartKinds[k].feature);
                        break;
                    }
        }
        dlg.yoloStandard = false;
        var ai = Devices.cameraInfo(row).aiTypes;
        if (opts.legacy !== true && ai !== undefined && ai >= 0 && (ai & 0x800000))
            kinds.push("yoloWorld"); // its <supportLabel> picks the labels
        dlg.pendingKinds = kinds;
        dlg.loading = kinds.length > 0;
        if (!dlg.loading) {
            dlg.layOut();
            return;
        }
        dlg.timeTable = [];
        dlg.types = [];
        dlg.step = 0;
        open();
        for (var f = 0; f < kinds.length; f++)
            Devices.fetchFeature(row, kinds[f]);
    }
    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (!dlg.loading || row !== dlg.row || dlg.pendingKinds.indexOf(name) < 0)
                return;
            if (name === "yoloWorld")
                dlg.yoloStandard = supported && value && !value.supportLabel && value["@lens"] === undefined;
            var prefix = "";
            for (var k = 0; k < dlg.smartKinds.length; k++)
                if (dlg.smartKinds[k].feature === name) prefix = dlg.smartKinds[k].prefix;
            if (supported && value && value.items && name !== "yoloWorld") {
                var rules = Object.assign({}, dlg.smartRules);
                for (var i = 0; i < value.items.length; i++) {
                    var it = value.items[i];
                    rules[prefix + it.location] = { "name": it.name, "location": it.location, "prefix": prefix };
                }
                dlg.smartRules = rules;
            }
            dlg.pendingKinds = dlg.pendingKinds.filter(function(n) { return n !== name; });
            if (dlg.pendingKinds.length === 0) {
                dlg.loading = false;
                if (dlg.visible) dlg.layOut();
            }
        }
    }
    function layOut() {
        var timeTable = dlg.openOpts.timeTable, others = dlg.openOpts.others;
        var description = dlg.openOpts.description, opts = dlg.openOpts.opts;
        dlg.legacy = opts.legacy === true;
        dlg.legacyDescriptions = opts.legacyDescriptions !== undefined ? opts.legacyDescriptions : null;
        dlg.syncDescription = opts.syncDescription || "";
        var tt = timeTable || [];
        if (dlg.legacy) {
            var byType = {};
            for (var k = 0; k < tt.length; k++) byType[tt[k].type] = tt[k].valueTable;
            tt = (opts.legacyTypes || []).map(function(t) {
                return { "type": t, "valueTable": byType[t] !== undefined ? byType[t] : dlg.emptyTable };
            });
        }
        dlg.timeTable = tt;
        dlg.others = others || [];
        dlg.description = description;
        var keys = dlg.timeTable.map(function(e) { return e.type; });
        dlg.types = Devices.scheduleEditorTypes(keys, Object.keys(dlg.smartRules));
        if (dlg.legacy) {
            dlg.selected = dlg.types.slice();
            var alarm = "";
            for (var j = 0; j < keys.length; j++)
                if (keys[j] !== "timer")
                    alarm = alarm ? dlg.overlay(alarm, dlg.tableOf(keys[j])) : dlg.tableOf(keys[j]);
            var timer = keys.indexOf("timer") >= 0 ? dlg.tableOf("timer").split("1").join("2") : dlg.emptyTable;
            dlg.initialTable = alarm ? dlg.overlay(alarm, timer) : timer;
        } else {
            dlg.selected = keys.filter(function(k) { return dlg.enabledTable(dlg.tableOf(k)) && dlg.types.indexOf(k) >= 0; });
            var first = dlg.selected.length ? dlg.selected[0] : (keys.length ? keys[0] : "");
            dlg.initialTable = first ? dlg.tableOf(first) : dlg.emptyTable;
        }
        dlg.initialSelected = dlg.selected.slice();
        dlg.initialOn = dlg.offMeansAlways ? dlg.initialTable !== dlg.fullTable
                                           : dlg.initialTable !== dlg.emptyTable;
        dlg.scheduleOn = dlg.initialOn || dlg.onOffLabel === "";
        var arr = new Array(168);
        for (var i = 0; i < 168; ++i) arr[i] = parseInt(dlg.initialTable.charAt(i)) || 0;
        dlg.cells = arr;
        dlg.erase = dlg.initialTable !== dlg.emptyTable;
        dlg.paintType = 1;
        dlg.step = 0;
        grid.requestPaint();
        open();
    }
    function fill(v) {
        var a = new Array(168);
        for (var i = 0; i < 168; ++i) a[i] = v;
        dlg.cells = a;
        grid.requestPaint();
    }

    // The entries this save writes for this channel.
    function newEntries() {
        if (!dlg.scheduleOn)
            return dlg.types.map(function(k) {
                return { "type": k, "valueTable": dlg.offMeansAlways ? dlg.fullTable : dlg.emptyTable };
            });
        if (dlg.legacy) {
            var t = dlg.tableString();
            var timer = t.split("1").join("0").split("2").join("1");
            var alarm = t.split("2").join("0");
            return dlg.types.map(function(k) { return { "type": k, "valueTable": k === "timer" ? timer : alarm }; });
        }
        if (!dlg.multi)
            return dlg.types.length ? [{ "type": dlg.types[0], "valueTable": dlg.tableString() }] : [];
        var t = dlg.tableString();
        return dlg.types.map(function(k) {
            return { "type": k, "valueTable": dlg.selected.indexOf(k) >= 0 ? t : dlg.emptyTable };
        });
    }
    // Replace by type, keep the rest.
    function merged(existing, changes) {
        return existing.map(function(e) {
            for (var i = 0; i < changes.length; i++)
                if (changes[i].type === e.type) return changes[i];
            return e;
        });
    }
    readonly property var alias: ({ "animal": "dogCat", "dogCat": "animal" })
    function fullTypes(entries) {
        var n = entries.map(function(e) { return e.type; });
        for (var i = 0; i < n.length; i++)
            if (dlg.alias[n[i]] !== undefined) { n.push(dlg.alias[n[i]]); break; }
        return n;
    }
    // Online channels (and offline ones, disabled) with their sync status.
    function syncCandidates() {
        var mine = dlg.newEntries();
        var v = mine.filter(function(e) { return dlg.enabledTable(e.valueTable); });
        var none = v.length === 0;
        if (none) v = mine;
        var y = v.map(function(e) { return e.type; });
        var out = [];
        for (var i = 0; i < dlg.others.length; i++) {
            var o = dlg.others[i];
            if (o.online && (!o.timeTable || o.timeTable.length === 0))
                continue;
            var status = "disconnect";
            if (o.online) {
                var have = dlg.fullTypes(o.timeTable);
                status = none || y.every(function(t) { return have.indexOf(t) >= 0; })
                         ? "hasMatchingAlarmType" : "noMatchingAlarmType";
            }
            out.push({ "row": o.row, "channel": o.channel, "name": o.name, "status": status, "timeTable": o.timeTable });
        }
        return out;
    }
    function syncedTable(theirs) {
        var mine = dlg.newEntries();
        var u = dlg.fullTypes(mine.filter(function(e) { return dlg.enabledTable(e.valueTable); }));
        return theirs.map(function(n) {
            var val = dlg.emptyTable;
            if (u.indexOf(n.type) >= 0) {
                val = n.valueTable;
                for (var i = 0; i < mine.length; i++)
                    if (mine[i].type === n.type || dlg.alias[n.type] === mine[i].type) { val = mine[i].valueTable; break; }
            }
            return { "type": n.type, "valueTable": val };
        });
    }
    function saveHere() {
        dlg.saveRequested([{ "row": dlg.row, "timeTable": dlg.newEntries() }], false);
        dlg.close();
    }
    function saveSynced() {
        var writes = [{ "row": dlg.row, "timeTable": dlg.newEntries() }];
        var cands = dlg.syncCandidates();
        for (var i = 0; i < cands.length; i++)
            if (dlg.pickRows.indexOf(cands[i].row) >= 0)
                writes.push({ "row": cands[i].row, "timeTable": dlg.syncedTable(cands[i].timeTable) });
        dlg.saveRequested(writes, true);
        dlg.close();
    }

    title: dlg.step === 2 ? qsTr("Select Device") : (dlg.customTitle || qsTr("Schedule"))

    component ApplyOption: Rectangle {
        id: opt
        property string title: ""
        property string subtitle: ""
        property bool primary: false
        signal clicked()
        implicitHeight: optCol.implicitHeight + 24
        radius: Theme.radius
        color: optHover.hovered ? (primary ? Theme.accentDim : Theme.surfaceAlt) : Theme.surface
        border.color: optHover.hovered || primary ? Theme.accent : Theme.border
        border.width: 1
        ColumnLayout {
            id: optCol
            anchors { left: parent.left; right: arrow.left; verticalCenter: parent.verticalCenter
                      leftMargin: 16; rightMargin: 12 }
            spacing: 3
            Text { text: opt.title; color: Theme.text; font.pixelSize: 14; font.bold: true }
            Text { Layout.fillWidth: true; text: opt.subtitle; color: Theme.textMuted; font.pixelSize: 12
                   wrapMode: Text.WordWrap }
        }
        Text { id: arrow; text: "›"; anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
               color: opt.primary || optHover.hovered ? Theme.accent : Theme.textMuted; font.pixelSize: 22 }
        HoverHandler { id: optHover; cursorShape: Qt.PointingHandCursor }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: opt.clicked() }
    }
    component TypeChip: Rectangle {
        id: chip
        property bool sel: false
        property string mark: ""
        property string text: ""
        property color dot: "transparent"
        signal tapped()
        implicitWidth: chipRow.implicitWidth + 30
        height: 28; radius: 14
        color: sel ? Theme.accentDim : (chipHover.hovered ? Theme.surfaceAlt : Theme.surface)
        border.color: sel ? Theme.accent : Theme.border
        Row {
            id: chipRow
            anchors.centerIn: parent
            spacing: 6
            Rectangle { visible: chip.dot.a > 0; width: 10; height: 10; radius: 5; color: chip.dot
                        anchors.verticalCenter: parent.verticalCenter }
            Text { text: chip.mark + chip.text; color: chip.sel ? Theme.text : Theme.textMuted; font.pixelSize: 12 }
        }
        HoverHandler { id: chipHover }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: chip.tapped() }
    }
    component SBtn: Rectangle {
        property string text: ""
        property color edge: Theme.border
        property bool on: true
        signal clicked()
        implicitWidth: sl.implicitWidth + 24; implicitHeight: 32; radius: Theme.radius
        opacity: on ? 1 : 0.45
        color: sh.hovered && on ? Theme.surfaceAlt : "transparent"
        border.color: edge
        Text { id: sl; anchors.centerIn: parent; text: parent.text; color: Theme.text; font.pixelSize: 12 }
        HoverHandler { id: sh }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: if (parent.on) parent.clicked() }
    }

    ConfirmDialog {
        id: eraseConfirm
        title: qsTr("Delete Recipient?")
        message: qsTr("Delete this schedule?")
        confirmLabel: qsTr("Erase all")
        onConfirmed: dlg.fill(0)
    }

    StackLayout {
        anchors.fill: parent
        currentIndex: dlg.loading ? 3 : dlg.step

        // ---- the editor ----
        ColumnLayout {
            spacing: Theme.spacing
            // The header: legacy shows its string description, or nothing
            // when it has the alarm/timer pair (the legend below).
            Text {
                readonly property string shown: !dlg.legacy ? dlg.description
                    : (typeof dlg.legacyDescriptions === "string" ? dlg.legacyDescriptions : "")
                Layout.fillWidth: true
                visible: shown.length > 0
                text: shown
                color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                visible: dlg.onOffLabel !== ""
                spacing: 10
                Text { text: dlg.onOffLabel; color: Theme.text; font.pixelSize: 14; font.bold: true }
                Rectangle {
                    implicitWidth: stateText.implicitWidth + 16; implicitHeight: 22; radius: 11
                    color: dlg.scheduleOn ? "#1f7a45" : "#7a2730"
                    Text { id: stateText; anchors.centerIn: parent; text: dlg.scheduleOn ? qsTr("On") : qsTr("Off")
                           color: "white"; font.pixelSize: 12; font.bold: true }
                }
                Item { Layout.fillWidth: true }
                ToggleSwitch { checked: dlg.scheduleOn; accessibleName: dlg.onOffLabel
                               onToggled: (on) => dlg.setOn(on) }
            }
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                visible: dlg.onOffLabel !== "" && (!dlg.scheduleOn
                         || (dlg.offMeansAlways && dlg.tableString() === dlg.emptyTable))
                text: dlg.offMeansAlways
                      ? (dlg.scheduleOn ? qsTr("No hours picked: the camera won't record continuously at all.")
                                        : qsTr("Off: the camera records around the clock. Switch it on to record only at the hours you pick."))
                      : qsTr("Off: no hours are scheduled, so the camera won't record this way. Save to apply, or switch it on to pick hours.")
                color: "#e8a33d"; font.pixelSize: 12
            }
            // The legend: Event Triggered and Continuous, each with its
            // description.
            ColumnLayout {
                Layout.fillWidth: true
                visible: dlg.legacy && dlg.legacyDescriptions !== null && typeof dlg.legacyDescriptions === "object"
                spacing: 4
                Repeater {
                    model: [
                        { "color": "#1d6faa", "name": qsTr("Event Triggered"), "key": "alarm" },
                        { "color": "#e0842f", "name": qsTr("Continuous (Within Schedule)"), "key": "timer" } ]
                    RowLayout {
                        id: legendRow
                        required property var modelData
                        spacing: 6
                        Rectangle { width: 12; height: 12; radius: 2; color: legendRow.modelData.color }
                        Text { text: legendRow.modelData.name; color: Theme.text; font.pixelSize: 12 }
                        Text {
                            Layout.fillWidth: true; wrapMode: Text.WordWrap
                            text: dlg.legacyDescriptions && typeof dlg.legacyDescriptions === "object"
                                  ? (dlg.legacyDescriptions[legendRow.modelData.key] || "") : ""
                            color: Theme.textMuted; font.pixelSize: 11
                        }
                    }
                }
            }
            // Detection Type (only when the task has more than one type).
            ColumnLayout {
                Layout.fillWidth: true
                visible: dlg.multi && !dlg.legacy
                enabled: dlg.scheduleOn; opacity: enabled ? 1 : 0.35
                spacing: 4
                Text { text: qsTr("Detection Type"); color: Theme.text; font.pixelSize: 13 }
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: dlg.pickerEntries
                        // A type chip, or a Smart AI kind: its title chip
                        // (checks or clears all its rules), then its rules.
                        Row {
                            id: entry
                            required property var modelData
                            readonly property bool group: modelData.children !== undefined
                            readonly property var members: group ? modelData.children : [modelData.type]
                            readonly property int nSel: members.filter(function(t) { return dlg.selected.indexOf(t) >= 0; }).length
                            spacing: 6
                            function toggle(list, on) {
                                var s = dlg.selected.filter(function(t) { return list.indexOf(t) < 0; });
                                if (on) s = s.concat(list);
                                dlg.selected = dlg.types.filter(function(t) { return s.indexOf(t) >= 0; });
                            }
                            TypeChip {
                                sel: entry.nSel === entry.members.length
                                mark: sel ? "✓ " : (entry.nSel > 0 ? "– " : "")
                                text: entry.group ? dlg.label(entry.modelData.prefix) : dlg.label(entry.modelData.type)
                                onTapped: entry.toggle(entry.members, !sel)
                            }
                            Repeater {
                                model: entry.group ? entry.members : []
                                TypeChip {
                                    required property string modelData
                                    sel: dlg.selected.indexOf(modelData) >= 0
                                    mark: sel ? "✓ " : ""
                                    dot: dlg.smartRules[modelData] ? dlg.ruleColor(dlg.smartRules[modelData].location) : "transparent"
                                    text: dlg.label(modelData)
                                    onTapped: entry.toggle([modelData], !sel)
                                }
                            }
                        }
                    }
                }
                // Nothing picked: say why Save is off, in the warning colour.
                Text { visible: dlg.selected.length === 0
                       text: qsTr("⚠ No detection type selected. Pick at least one above, then Save turns on.")
                       color: "#e8a33d"; font.pixelSize: 12 }
            }

            // Hour labels over the grid (the grid starts 42 px in).
            Item {
                Layout.fillWidth: true
                implicitHeight: 12
                opacity: dlg.scheduleOn ? 1 : 0.35
                Repeater {
                    model: 8
                    Text { required property int index
                           x: 42 + (grid.width / 24) * index * 3
                           text: (index * 3) + ":00"; color: Theme.textMuted; font.pixelSize: 9 }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                enabled: dlg.scheduleOn; opacity: enabled ? 1 : 0.35
                Column {
                    Layout.preferredWidth: 36
                    Repeater {
                        model: dlg.dayNames
                        Text { required property string modelData; height: grid.height / 7
                               verticalAlignment: Text.AlignVCenter
                               text: modelData; color: Theme.textMuted; font.pixelSize: 11 }
                    }
                }
                Canvas {
                    id: grid
                    Layout.fillWidth: true
                    Layout.preferredHeight: 7 * 26
                    // Laid out after layOut() asks for a paint the first
                    // time the dialog opens: paint again once sized.
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    onVisibleChanged: if (visible) requestPaint()
                    onPaint: {
                        var ctx = getContext("2d");
                        ctx.reset();
                        var cw = width / 24, chh = height / 7;
                        for (var d = 0; d < 7; ++d)
                            for (var h = 0; h < 24; ++h) {
                                var c = dlg.cells[d * 24 + h];
                                ctx.fillStyle = c === 1 ? "#1d6faa" : c === 2 ? "#e0842f" : "#151d26";
                                ctx.fillRect(h * cw + 1, d * chh + 1, cw - 2, chh - 2);
                            }
                    }
                    MouseArea {
                        anchors.fill: parent
                        function idx(x, y) {
                            var h = Math.floor(x / (width / 24)), d = Math.floor(y / (height / 7));
                            return (h < 0 || h > 23 || d < 0 || d > 6) ? -1 : d * 24 + h;
                        }
                        function set(m) {
                            var i = idx(m.x, m.y);
                            if (i < 0 || dlg.cells[i] === dlg.paintValue) return;
                            var a = dlg.cells.slice(); a[i] = dlg.paintValue; dlg.cells = a; grid.requestPaint();
                        }
                        onPressed: (m) => set(m)
                        onPositionChanged: (m) => { if (m.buttons & Qt.LeftButton) set(m); }
                    }
                }
            }
            // Paint / Erase, and Select All or Erase All. The toolbar: with a
            // legacy timer type the tabs are Alarm / Timer / Erase, otherwise
            // Paint / Erase.
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: dlg.erase ? qsTr("Swipe to cancel the selected time")
                    : !dlg.hasTimerTool ? qsTr("Swipe to select the time")
                    : dlg.paintType === 1 ? qsTr("Click hours or drag over them to choose when events are recorded.")
                    : qsTr("Click hours or drag over them to choose when to record nonstop.")
                color: Theme.textMuted; font.pixelSize: 12
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing
                RowLayout {
                spacing: Theme.spacing
                enabled: dlg.scheduleOn; opacity: enabled ? 1 : 0.35
                SBtn { visible: !dlg.hasTimerTool; text: qsTr("Paint")
                       edge: dlg.erase ? Theme.border : Theme.accent; onClicked: dlg.erase = false }
                SBtn { visible: dlg.hasTimerTool; text: qsTr("Alarm")
                       edge: !dlg.erase && dlg.paintType === 1 ? "#1d6faa" : Theme.border
                       onClicked: { dlg.erase = false; dlg.paintType = 1; } }
                SBtn { visible: dlg.hasTimerTool; text: qsTr("Timer")
                       edge: !dlg.erase && dlg.paintType === 2 ? "#e0842f" : Theme.border
                       onClicked: { dlg.erase = false; dlg.paintType = 2; } }
                SBtn { text: qsTr("Erase"); edge: dlg.erase ? Theme.accent : Theme.border; onClicked: dlg.erase = true }
                SBtn {
                    text: dlg.erase ? qsTr("Erase All") : qsTr("Select All")
                    on: dlg.erase ? dlg.tableString() !== dlg.emptyTable
                                  : dlg.tableString() !== String(dlg.paintValue).repeat(168)
                    onClicked: {
                        if (dlg.erase) { eraseConfirm.open(); return; }
                        dlg.fill(dlg.paintValue);
                    }
                }
                }
                Item { Layout.fillWidth: true }
                Text { visible: dlg.saveDisabled; text: qsTr("Select a detection type to save")
                       color: "#e8a33d"; font.pixelSize: 12 }
                SBtn { text: qsTr("Cancel"); onClicked: dlg.close() }
                SBtn {
                    text: qsTr("Save"); edge: Theme.accent; on: !dlg.saveDisabled
                    onClicked: {
                        if (dlg.syncCandidates().length > 0) dlg.step = 1;
                        else dlg.saveHere();
                    }
                }
            }
        }

        // ---- how to apply ----
        ColumnLayout {
            spacing: Theme.spacing
            Text { text: qsTr("Where should this schedule apply?"); color: Theme.text; font.pixelSize: 14 }
            ApplyOption {
                Layout.fillWidth: true
                primary: true
                title: qsTr("Save Settings to This Camera")
                subtitle: qsTr("Only this camera gets the new schedule.")
                onClicked: dlg.saveHere()
            }
            // The channel picker opens empty; here every camera that can take
            // the schedule starts ticked, so the label holds.
            ApplyOption {
                Layout.fillWidth: true
                title: qsTr("Save Settings to All Cameras")
                subtitle: qsTr("Also copy it to your other cameras. You can untick any on the next step.")
                onClicked: {
                    dlg.pickRows = dlg.syncCandidates()
                        .filter(function(c) { return c.status === "hasMatchingAlarmType"; })
                        .map(function(c) { return c.row; });
                    dlg.step = 2;
                }
            }
            Item { Layout.fillHeight: true }
            SBtn { text: qsTr("Cancel"); onClicked: dlg.step = 0 }
        }

        // ---- pick channels ----
        ColumnLayout {
            spacing: Theme.spacing
            Text { Layout.fillWidth: true; wrapMode: Text.WordWrap
                   text: dlg.syncDescription.length > 0 ? dlg.syncDescription
                                                         : qsTr("Copy this schedule and its detection types to other cameras.")
                   color: Theme.textMuted; font.pixelSize: 12 }
            Repeater {
                model: dlg.step === 2 ? dlg.syncCandidates() : []
                RowLayout {
                    id: pickRow
                    required property var modelData
                    readonly property bool can: modelData.status === "hasMatchingAlarmType"
                    spacing: 8
                    opacity: can ? 1 : 0.5
                    AppCheckBox {
                        id: pickBox
                        enabled: pickRow.can
                        checked: dlg.pickRows.indexOf(pickRow.modelData.row) >= 0
                        onToggled: {
                            var p = dlg.pickRows.slice(), i = p.indexOf(pickRow.modelData.row);
                            if (pickBox.checked && i < 0) p.push(pickRow.modelData.row);
                            if (!pickBox.checked && i >= 0) p.splice(i, 1);
                            dlg.pickRows = p;
                        }
                    }
                    Text { text: "CH" + String(parent.modelData.channel + 1).padStart(2, "0"); color: Theme.accent; font.pixelSize: 12 }
                    Text { text: parent.modelData.name; color: Theme.text; font.pixelSize: 12 }
                    Text { visible: parent.modelData.status === "noMatchingAlarmType"
                           text: qsTr("No available alarm type."); color: "#e8a33d"; font.pixelSize: 11 }
                }
            }
            Item { Layout.fillHeight: true }
            RowLayout {
                SBtn { text: qsTr("Cancel"); onClicked: dlg.step = 1 }
                SBtn { text: qsTr("Save"); edge: Theme.accent; on: dlg.pickRows.length > 0; onClicked: dlg.saveSynced() }
            }
        }

        // ---- 3: reading the Smart AI rules --------------------------------
        ColumnLayout {
            spacing: Theme.spacing
            Item { Layout.fillHeight: true }
            BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: dlg.loading }
            Item { Layout.fillHeight: true }
            RowLayout {
                Item { Layout.fillWidth: true }
                SBtn { text: qsTr("Cancel"); onClicked: { dlg.loading = false; dlg.close(); } }
            }
        }
    }
}
