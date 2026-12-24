import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "ArmingRules.js" as AR

// Rule create / edit: name (31), rule type (Motion Alarm / Scheduled
// Execution, changing it clears the actions), the time periods ("Within the
// Alarm Schedule": up to timeRangeMaxNum, "There's room for %1 rules."), When
// detecting (alarm rules: md, the normal or YOLO-World types, each Smart AI
// rule by name), the actions (timer rules: ftp / record only). Save is off
// until there is a name, a period, a detection type (when the list shows) and
// an action. New rules start with Record ticked when offered. Delete Rule
// removes it at once.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 560) - 80)
    height: Math.min(implicitHeight, (Overlay.overlay ? Overlay.overlay.height : 800) - 80)
    closePolicy: Popup.CloseOnEscape

    property var range: ({})
    property int maxTimes: 10
    property var base: null
    property bool timer: false
    property var times: []
    property var detect: []
    property var actions: []
    property string busyOp: ""
    signal saved()

    readonly property var dayNames: [qsTr("Sun."), qsTr("Mon."), qsTr("Tue."), qsTr("Wed."), qsTr("Thu."), qsTr("Fri."), qsTr("Sat.")]
    readonly property var labelOf: ({
        "md": qsTr("Any Motion"), "people": qsTr("Person"), "vehicle": qsTr("Vehicle"), "dogCat": qsTr("Animal"),
        "other": qsTr("Others"), "visitor": qsTr("Ring"), "package": qsTr("Package"), "person": qsTr("Person"),
        "motor vehicle": qsTr("Motor Vehicles"), "non-motor vehicle": qsTr("Non-motorized Vehicles"),
        "animal": qsTr("Animal"), "io": qsTr("Alarm Input"),
        "crossline": qsTr("Line Crossing Alert"), "intrusion": qsTr("Zone Intrusion Alert"),
        "loitering": qsTr("Zone Loitering Alert"), "legacy": qsTr("Forgotten Object"), "loss": qsTr("Object Removal") })
    readonly property var actionLabel: ({
        "record": qsTr("Record"), "ftp": qsTr("Upload to FTP"), "email": qsTr("Email Alerts"), "speaker": qsTr("Siren") })
    readonly property var smartFeature: ({
        "crossline": "smartAiCrossline", "intrusion": "smartAiIntrusion", "loitering": "smartAiLoitering",
        "legacy": "smartAiLegacy", "loss": "smartAiLoss" })

    // the YOLO-World types (with <supportLabel> the labelled set).
    readonly property var yoloKeys: {
        var y = dlg.range.yolo || [];
        if (y.length === 0) return [];
        var cfg = page.feat("yoloWorld");
        return cfg && cfg.supportLabel ? ["person", "vehicle", "animal", "package"] : y;
    }
    // [{key, label, group}]'s order.
    readonly property var detectOptions: {
        var out = [];
        if (dlg.range.md) out.push({ "key": "md", "label": dlg.labelOf.md, "group": "" });
        dlg.yoloKeys.forEach(function(k) { out.push({ "key": k, "label": dlg.labelOf[k] || k, "group": "" }); });
        if (dlg.yoloKeys.length === 0)
            (dlg.range.types || []).forEach(function(k) { out.push({ "key": k, "label": dlg.labelOf[k] || k, "group": "" }); });
        (dlg.range.smart || []).forEach(function(p) {
            var cfg = page.feat(dlg.smartFeature[p]);
            ((cfg && cfg.items) || []).slice().sort(function(a, b) { return a.location - b.location; }).forEach(function(it) {
                if (it.location >= 0 && it.location <= 2)
                    out.push({ "key": p + it.location, "label": it.name, "group": dlg.labelOf[p] });
            });
        });
        return out;
    }
    readonly property var actionOptions: (dlg.range.actions || []).filter(function(k) {
        return !dlg.timer || AR.TIMER_ACTIONS.indexOf(k) >= 0;
    })
    readonly property bool canSave: nameField.text.length > 0 && dlg.times.length > 0
        && (dlg.timer || dlg.detectOptions.length === 0 || dlg.detect.length > 0)
        && (dlg.actionOptions.length === 0 || dlg.actions.some(function(k) { return dlg.actionOptions.indexOf(k) >= 0; }))
        && dlg.busyOp === ""

    title: dlg.base ? qsTr("Edit Rule") : qsTr("New Rule")

    function openFor(rule) {
        base = rule;
        busyOp = "";
        nameField.text = rule ? rule.name : "";
        timer = rule ? rule.timer === true : false;
        times = rule ? (rule.timeRange || []).slice() : [];
        detect = rule ? AR.detectKeys(rule) : [];
        actions = rule ? AR.actionKeys(rule)
                       : ((range.actions || []).indexOf("record") >= 0 ? ["record"] : []);
        open();
    }
    function toggle(list, key) {
        var l = list.slice(), i = l.indexOf(key);
        if (i >= 0) l.splice(i, 1); else l.push(key);
        return l;
    }
    function save() {
        var form = { "name": nameField.text, "timer": timer, "timeRange": times, "detect": detect, "actions": actions };
        var r = AR.toRule(base, form, range.actions || [], yoloKeys);
        busyOp = base ? "iftttUpdate" : "iftttAdd";
        Devices.writeFeature(page.deviceRow, busyOp, r);
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || dlg.busyOp === "" || command !== "feature:" + dlg.busyOp)
                return;
            var op = dlg.busyOp;
            dlg.busyOp = "";
            if (!ok) {
                page.toastRequested(qsTr("Operation failed. Please try again."));
                // A failed delete closes too.
                if (op === "iftttDelete")
                    dlg.close();
                return;
            }
            if (op === "iftttDelete")
                page.toastRequested(qsTr("Deleted successfully."));
            dlg.saved();
            dlg.close();
        }
    }

    ArmingTimeDialog {
        id: timeDlg
        onPeriodSaved: (r, i) => {
            var t = dlg.times.slice();
            if (i >= 0) t[i] = r; else t.push(r);
            dlg.times = t;
        }
        onRemoved: (i) => { var t = dlg.times.slice(); t.splice(i, 1); dlg.times = t; }
    }

    contentItem: Flickable {
        implicitHeight: col.implicitHeight
        contentHeight: col.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        ColumnLayout {
            id: col
            width: parent.width
            spacing: Theme.spacing
            AppTextField {
                id: nameField
                Layout.fillWidth: true
                placeholderText: qsTr("Enter Name")
                maximumLength: 31
                onTextEdited: { var t = text.replace(/[\r\n]/g, ""); if (t !== text) text = t; }
            }
            // "Rule Type".
            Text { text: qsTr("Rule Type"); color: Theme.textMuted; font.pixelSize: 12 }
            AppRadio {
                text: qsTr("Motion Alarm")
                checked: !dlg.timer
                onClicked: if (dlg.timer) { dlg.timer = false; dlg.actions = []; dlg.detect = dlg.base ? AR.detectKeys(dlg.base) : []; }
            }
            AppRadio {
                text: qsTr("Scheduled Execution")
                checked: dlg.timer
                onClicked: if (!dlg.timer) { dlg.timer = true; dlg.actions = []; dlg.detect = []; }
            }

            Text { text: qsTr("Within the Alarm Schedule"); color: Theme.textMuted; font.pixelSize: 12 }
            Repeater {
                model: dlg.times
                delegate: RowLayout {
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: AR.rangeText(modelData, dlg.dayNames, qsTr("Daily"))
                        color: Theme.text; font.pixelSize: 13
                    }
                    ActionButton { text: qsTr("Edit"); onClicked: timeDlg.openFor(modelData, index) }
                }
            }
            ActionButton {
                text: qsTr("Add Time Period")
                onClicked: {
                    if (dlg.times.length >= dlg.maxTimes)
                        page.toastRequested(qsTr("There's room for %1 rules.").arg(dlg.maxTimes));
                    else
                        timeDlg.openFor(AR.DEFAULT_TIME, -1);
                }
            }

            Text {
                visible: !dlg.timer && dlg.detectOptions.length > 0
                // "When detecting".
                text: qsTr("When detecting"); color: Theme.textMuted; font.pixelSize: 12
            }
            Flow {
                Layout.fillWidth: true
                visible: !dlg.timer && dlg.detectOptions.length > 0
                spacing: 6
                Repeater {
                    model: dlg.detectOptions
                    AppCheckBox {
                        required property var modelData
                        text: (modelData.group ? modelData.group + ": " : "") + modelData.label
                        checked: dlg.detect.indexOf(modelData.key) >= 0
                        onClicked: dlg.detect = dlg.toggle(dlg.detect, modelData.key)
                    }
                }
            }

            Text {
                visible: dlg.actionOptions.length > 0
                text: qsTr("Then do this"); color: Theme.textMuted; font.pixelSize: 12
            }
            Flow {
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: dlg.actionOptions
                    AppCheckBox {
                        required property var modelData
                        text: dlg.actionLabel[modelData] || modelData
                        checked: dlg.actions.indexOf(modelData) >= 0
                        onClicked: dlg.actions = dlg.toggle(dlg.actions, modelData)
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: Theme.spacing
                ActionButton {
                    visible: dlg.base !== null
                    text: qsTr("Delete Rule")
                    danger: true
                    enabled: dlg.busyOp === ""
                    onClicked: {
                        dlg.busyOp = "iftttDelete";
                        Devices.writeFeature(page.deviceRow, "iftttDelete", { "id": dlg.base.id });
                    }
                }
                Item { Layout.fillWidth: true }
                BusyIndicator { running: dlg.busyOp !== ""; visible: running; implicitWidth: 24; implicitHeight: 24 }
                ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
                ActionButton { id: defaultBtn; text: qsTr("Save"); primary: true; enabled: dlg.canSave; onClicked: dlg.save() }
            }
        }
    }
}
