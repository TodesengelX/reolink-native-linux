import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The scene-mode type picker of the Record, Email and FTP pages, by
// configKey. Options = the task's schedule timeTable alarm types (not timer
// or periodicClip). Ticks only change listed types. Save is disabled while
// nothing is picked or the picks equal the starting value as a set. Ticking
// movementDetect while Out-of-View Detection is off toasts. On save the list
// (plus 'timer' when the type is Timer) replaces
// sceneAlarmCfg.sceneAlarm[key]. Our write starts from a fresh device read
// (DeviceManager::writeFeature merges onto the read) so the other tasks keep
// their types. The cell is hidden when there are no options.
AppDialog {
    id: dlg
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 560) - 80)
    height: Math.min(520, (Overlay.overlay ? Overlay.overlay.height : 520) - 60)

    property int deviceRow: -1
    property var value: null          // the sceneAlarm feature as read
    property var types: []            // available types
    property var picked: []
    property var initial: [] // The starting selection
    property bool pirOn: false        // Out-of-View Detection enabled
    property string toastText: ""
    property bool timer: false        // the task's type is Timer
    property string key: "record"     // configKey: record, email, ftp
    property bool busy: false
    property string error: ""

    readonly property var labelOf: ({
        "md": qsTr("Any Motion"), "pir": qsTr("Others"), "rf": qsTr("Others"),
        "people": qsTr("Person"), "vehicle": qsTr("Vehicle"), "animal": qsTr("Animal"), "dogCat": qsTr("Animal"),
        "package": qsTr("Package"), "other": qsTr("Others"), "visitor": qsTr("Ring"),
        "crossline": qsTr("Line Crossing Alert"), "intrusion": qsTr("Zone Intrusion Alert"),
        "loitering": qsTr("Zone Loitering Alert"), "legacy": qsTr("Forgotten Object"),
        "loss": qsTr("Object Removal"), "cry": qsTr("Crying Sound"), "lmsg": qsTr("Visitor Message"),
        "movementDetect": qsTr("Out of View Event") })
    // Smart AI rule types end in their rule index (crossline0..2).
    function label(t) {
        var m = /^(crossline|intrusion|loitering|legacy|loss)(\d)$/.exec(t);
        if (m) return (labelOf[m[1]] || m[1]) + " " + (parseInt(m[2]) + 1);
        return labelOf[t] || qsTr("Others");
    }
    // dogCat and animal are one bit.
    function norm(t) { return t === "animal" ? "dogCat" : t; }

    // A QVariantList reaches QML as a sequence, not a JS array: copy it.
    function list(x) { return x ? Array.prototype.slice.call(x) : []; }
    function has(l, t) { return l.some(function(c) { return norm(c) === norm(t); }); }

    function openFor(row, sceneAlarm, available, isTimer, heading, configKey, pirEnabled) {
        deviceRow = row;
        key = configKey || "record";
        value = sceneAlarm;
        // drops 'none' from the options.
        types = list(available).filter(function(t) { return t !== "none"; });
        timer = isTimer;
        title = heading;
        busy = false;
        error = "";
        toastText = "";
        pirOn = pirEnabled === true;
        initial = list(sceneAlarm ? sceneAlarm[key] : null)
            .filter(function(t) { return t !== "timer" && t !== "periodicClip"; });
        var p = [];
        initial.forEach(function(t) { if (t !== "unlock" && p.indexOf(t) < 0) p.push(t); });
        picked = p;
        open();
    }
    function setPicked(next) {
        if (!pirOn && !has(picked, "movementDetect") && has(next, "movementDetect"))
            toast(qsTr("Please enable Out-of-View Detection"));
        picked = next;
    }
    function toggle(t) {
        setPicked(has(picked, t) ? picked.filter(function(c) { return norm(c) !== norm(t); }) : picked.concat([t]));
    }
    // Ticked while the picks are exactly the options, a dash while something
    // else is picked, empty with nothing. Tapping it with nothing picked
    // picks every option; with exactly all picked clears; otherwise picks
    // exactly the options (picked types the schedule doesn't list are
    // dropped, passes i).
    readonly property bool allPicked: picked.length === types.length
        && types.every(function(t) { return has(picked, t); })
        && picked.every(function(t) { return has(types, t); })
    function toggleAll() {
        setPicked(picked.length === 0 ? types.slice() : allPicked ? [] : types.slice());
    }
    function toast(t) { toastText = t; toastTimer.restart(); }
    Timer { id: toastTimer; interval: 3000; onTriggered: dlg.toastText = "" }
    readonly property bool saveDisabled: picked.length === 0
        || (picked.length === initial.length && picked.every(function(t) { return initial.indexOf(t) >= 0; }))
    function save() {
        var out = picked.slice();
        if (timer && out.indexOf("timer") < 0) out.push("timer");
        var v = Object.assign({}, value);
        v[key] = out;
        busy = true;
        Devices.writeFeature(deviceRow, "sceneAlarm", v);
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, err) {
            if (!dlg.visible || row !== dlg.deviceRow || command !== "feature:sceneAlarm") return;
            dlg.busy = false;
            if (ok) dlg.close();
            else dlg.error = qsTr("Operation failed. Please try again.");
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            ColumnLayout {
                width: parent.width
                spacing: 6
                Rectangle {
                    id: allCard
                    visible: dlg.types.length > 0
                    readonly property bool some: dlg.picked.length > 0
                    Layout.fillWidth: true
                    height: 40
                    radius: Theme.radius
                    color: ah.hovered ? Theme.surfaceAlt : Theme.paneBackground
                    border.color: allCard.some ? Theme.accent : Theme.border
                    Text {
                        anchors.left: parent.left; anchors.leftMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Choose All")
                        color: Theme.text; font.pixelSize: 13; font.bold: true
                    }
                    Rectangle {
                        anchors.right: parent.right; anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: 18; height: 18; radius: 4
                        color: allCard.some ? Theme.accent : Theme.surfaceAlt
                        border.color: allCard.some ? Theme.accent : Theme.border
                        Text { anchors.centerIn: parent; visible: allCard.some
                               text: dlg.allPicked ? "✓" : "–"
                               color: Theme.window; font.pixelSize: 12; font.bold: true }
                    }
                    HoverHandler { id: ah }
                    TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds
                                 onTapped: if (!dlg.busy) dlg.toggleAll() }
                }
                Repeater {
                    model: dlg.types
                    Rectangle {
                        id: card
                        required property var modelData
                        readonly property bool on: dlg.has(dlg.picked, modelData)
                        Layout.fillWidth: true
                        height: 40
                        radius: Theme.radius
                        color: ch.hovered ? Theme.surfaceAlt : Theme.paneBackground
                        border.color: on ? Theme.accent : Theme.border
                        Text {
                            anchors.left: parent.left; anchors.leftMargin: 12
                            anchors.right: box.left; anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            elide: Text.ElideRight
                            text: dlg.label(card.modelData)
                            color: Theme.text; font.pixelSize: 13
                        }
                        Rectangle {
                            id: box
                            anchors.right: parent.right; anchors.rightMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            width: 18; height: 18; radius: 4
                            color: card.on ? Theme.accent : Theme.surfaceAlt
                            border.color: card.on ? Theme.accent : Theme.border
                            Text { anchors.centerIn: parent; text: "✓"; visible: card.on
                                   color: Theme.window; font.pixelSize: 12; font.bold: true }
                        }
                        HoverHandler { id: ch }
                        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds
                                     onTapped: if (!dlg.busy) dlg.toggle(card.modelData) }
                    }
                }
            }
        }
        Text { visible: dlg.error !== ""; text: dlg.error; color: Theme.dangerText; font.pixelSize: 12 }
        Text { visible: dlg.toastText !== ""; text: dlg.toastText; color: Theme.dangerText; font.pixelSize: 12 }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            BusyIndicator { running: dlg.busy; visible: dlg.busy; implicitWidth: 24; implicitHeight: 24 }
            ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
            ActionButton { text: qsTr("Save"); enabled: !dlg.busy && !dlg.saveDisabled; onClicked: dlg.save() }
        }
    }
}
