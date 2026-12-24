import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// The camera's PTZ page (on every camera template for super and admin, shown
// with AI tracking or the feature track).
//  * Auto Tracking / SyncTrack / Auto Framing: the switch and its Settings
//    page (Auto Framing, type, method, range, schedule, time to stop), here
//    as cards that show while tracking is on.
//  * Auto-Run Patrol Route and Patrol Settings.
//  * Focus Settings. Tracking is TrackingModel, shared with the Live View PTZ
//    panel. Setting the range's two ends and building a route need the live
//    picture and the pad: those go to that panel.
CardMasonry {
    id: sec
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    spacing: 16

    readonly property int row: page.deviceRow
    readonly property var cam: page.camera
    // The tracking reads are the page's (its fetch, so its Retry covers them).
    onRowChanged: {
        track.reset();
        routes = [];
        patrolRead = false;
        patrolOn = false;
        focusCfg = ({});
        focusBusy = false;
        Qt.callLater(readPatrol);
        Qt.callLater(readFocus);
    }
    // What the camera has is known a moment after the camera is picked.
    onCanPatrolChanged: Qt.callLater(readPatrol)
    onCanFocusChanged: Qt.callLater(readFocus)
    Component.onCompleted: { Qt.callLater(readPatrol); Qt.callLater(readFocus); }
    function readPatrol() {
        if (row >= 0 && canPatrol)
            Devices.fetchPtzState(row);
    }
    function readFocus() {
        if (row >= 0 && canFocus)
            Devices.loadPtzFocus(row);
    }

    TrackingModel {
        id: track
        deviceRow: sec.row
        cam: sec.cam
        onMessage: (text) => page.toastRequested(text)
        onAskAutoCalibChanged: if (askAutoCalib) calibAsk.open()
        onSceneAlertChanged: if (sceneAlert) sceneNote.open()
        onErrorChanged: if (error !== "") page.toastRequested(error)
    }

    // With the feature track alone the entry is "Auto Framing" and opens just
    // that page: no patrol or focus there.
    readonly property bool framingOnly: page.entryGates !== null && page.entryGates.autoFraming === true

    // ---- Patrol -----------------------------------------------------------
    // The first lens that patrols answers for the camera.
    readonly property bool canPatrol: cam.lensPtz && cam.lensPtz.length > 0
        ? cam.lensPtz.some(function (l) { return l.patrol === true && l.patrolSettings === true; })
        : cam.capPtzPatrolSettings === true
    property var routes: []
    property bool patrolRead: false
    property bool patrolOn: false
    property int interval: 0
    property var intervals: []
    property bool scheduleSaving: false
    // The first enabled route with a stop.
    readonly property var route: {
        for (var i = 0; i < routes.length; i++)
            if (Number(routes[i].enable) !== 0 && (routes[i].preset || []).length > 0)
                return routes[i];
        return null;
    }
    function applyPatrol(p) {
        if (!p || p.native !== true)
            return;
        patrolRead = true;
        routes = p.PtzPatrol || [];
        interval = p.intervalTime || 0;
        intervals = p.intervals || [];
        patrolOn = routes.some(function (r) { return r.running === true; });
    }
    function changeRoute(patch) {
        const id = route.id;
        routes = routes.map(function (r) { return r.id === id ? Object.assign({}, r, patch) : r; });
    }
    function setPatrolTrack(on) {
        changeRoute({ trackEnable: on });
        Devices.ptzPatrolSettings(row, route.id, { mainTrackEnable: on });
    }

    // ---- Focus ------------------------------------------------------------
    readonly property bool canFocus: cam.capFocusDefaultMode === true || cam.capAutoFocus === true
                                     || cam.capFocusAlgorithm === true
    property var focusCfg: ({})
    property bool focusBusy: false
    function setFocus(key, value) {
        focusBusy = true;
        Devices.setPtzFocus(row, key, value);
    }

    Connections {
        target: Devices
        function onPtzStateLoaded(row, values) {
            if (row === sec.row && values.GetPtzPatrol)
                sec.applyPatrol(values.GetPtzPatrol);
        }
        function onPtzCommandDone(row, command, ok, error) {
            if (row === sec.row && command === "SetPtzCruise" && sec.scheduleSaving) {
                sec.scheduleSaving = false;
                if (ok)
                    page.toastRequested(qsTr("Setting succeeded."));
            }
            if (row !== sec.row || ok || (command !== "StartPatrol" && command !== "StopPatrol" && command !== "SetPtzCruise"))
                return;
            page.toastRequested(qsTr("Operation failed. Please try again."));
            Devices.fetchPtzState(row); // what the camera kept
        }
        function onPtzFocusLoaded(row, state) {
            if (row === sec.row)
                sec.focusCfg = state;
        }
        function onPtzFocusDone(row, key, ok) {
            if (row !== sec.row)
                return;
            sec.focusBusy = false;
            // Only the focus mode says so (don't).
            if (!ok || key === "mode")
                page.toastRequested(ok ? qsTr("Setting succeeded.") : qsTr("Operation failed. Please try again."));
            Devices.loadPtzFocus(row);
        }
    }

    // ---- Tracking ----
    SettingsCard {
        visible: track.present
        title: track.title
        description: track.description
        SwitchRow {
            label: track.title
            hint: track.recalibTip ? qsTr("The Bullet Camera was moved, so tracking may miss. Run auto-calibration once more.") : ""
            hintIsWarning: true
            enabledCtl: page.isAdmin && !track.calibChecking && !track.askAutoCalib
            checked: track.switchOn
            onCommit: (v) => track.setTracking(v)
        }
        SwitchRow {
            visible: track.ftBoth && track.rowsShown
            label: qsTr("Auto Framing")
            enabledCtl: page.isAdmin
            checked: track.ft !== null && track.ft.enable === true
            onCommit: (v) => track.writeFeatureTrack({ enable: v })
        }
        ActionRow {
            visible: track.rowsShown && track.hasSchedule
            label: qsTr("Schedule")
            button: qsTr("Edit")
            enabledCtl: page.isAdmin
            onClicked: trackSchedule.openFor(sec.row, [{ "type": "other", "valueTable": track.trackSched.timeTable }], [], "",
                                             { "title": qsTr("Schedule") })
        }
    }
    SettingsCard {
        visible: track.present && track.rowsShown
                 && ((track.hasTypes && track.rangeTypes.length > 0) || track.methods.length > 1)
        title: qsTr("Tracking Type")
        CheckListRow {
            visible: track.hasTypes && track.rangeTypes.length > 0
            label: qsTr("Tracking Type")
            options: track.rangeTypes
            labels: track.rangeTypes.map(track.typeLabel)
            values: track.chosen
            enabledCtl: page.isAdmin
            keepOne: true
            onCommit: (list) => track.setTypes(list)
        }
        SettingsSubHeader {
            visible: track.canPrioritize && track.order.length > 1
            text: qsTr("Tracking Priority (what's at the top is followed first)")
        }
        Repeater {
            model: track.canPrioritize && track.order.length > 1 ? track.order : []
            SettingsItem {
                id: prio
                required property string modelData
                required property int index
                label: (index + 1) + ". " + track.priorityLabel(modelData)
                ActionButton {
                    text: "↑"; Accessible.name: qsTr("Move up")
                    enabled: page.isAdmin && prio.index > 0
                    onClicked: track.movePriority(prio.index, -1)
                }
                ActionButton {
                    text: "↓"; Accessible.name: qsTr("Move down")
                    enabled: page.isAdmin && prio.index < track.order.length - 1
                    onClicked: track.movePriority(prio.index, 1)
                }
            }
        }
        EnumRow {
            visible: track.methods.length > 1
            label: qsTr("Tracking Method")
            options: track.methods
            labels: track.methods.map(track.methodLabel)
            value: track.ai !== null ? track.ai.mode : ""
            enabledCtl: page.isAdmin
            onCommit: (v) => track.writeAiTrack({ mode: v })
        }
    }
    SettingsCard {
        visible: track.present && track.limitShown
        title: qsTr("Horizontal Tracking Range")
        description: qsTr("Follow only between a left and a right limit.")
        readonly property bool isSet: track.range !== null && track.range.set === true
        id: rangeCard
        RowLayout { // the two ends' pictures
            visible: rangeCard.isSet
            Layout.fillWidth: true
            Layout.margins: 20
            Layout.topMargin: 4
            spacing: 12
            Repeater {
                model: [{ key: "L", path: track.range ? track.range.leftPath || "" : "" },
                        { key: "R", path: track.range ? track.range.rightPath || "" : "" }]
                Rectangle {
                    id: end
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.round(width * 9 / 16)
                    radius: 8
                    clip: true
                    color: Theme.paneBackground
                    border.color: Theme.border
                    Image {
                        id: pic
                        anchors.fill: parent
                        anchors.margins: 1
                        fillMode: Image.PreserveAspectCrop
                        cache: false
                        asynchronous: true
                        source: end.modelData.path ? "file://" + end.modelData.path + "?" + track.stamp : ""
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: pic.status !== Image.Ready
                        text: track.range && track.range.imagesOk === false ? qsTr("No picture") : ""
                        color: Theme.textMuted
                        font.pixelSize: 12
                    }
                    Rectangle {
                        x: 6; y: 6; width: 22; height: 22; radius: 11
                        color: "#cc0d141b"
                        Text { anchors.centerIn: parent; text: end.modelData.key; color: Theme.text; font.pixelSize: 12; font.bold: true }
                    }
                }
            }
        }
        ActionRow {
            label: qsTr("Set the two ends")
            hint: qsTr("Opens the camera in Live View, where you turn it to each end.")
            button: qsTr("Open Live View")
            enabledCtl: page.isAdmin
            onClicked: page.openLivePtz(sec.row, "tracking")
        }
        ActionRow {
            visible: rangeCard.isSet
            label: qsTr("Remove the limit")
            button: qsTr("Clear")
            danger: true
            enabledCtl: page.isAdmin && !track.busy
            onClicked: clearAsk.open()
        }
    }
    SettingsCard {
        visible: track.present && track.rowsShown && track.ai !== null && !track.ftOnly
                 && (track.ai.stopDelay !== -1 || track.ai.disappearDelay !== -1)
        title: qsTr("Time to Stop Tracking")
        EnumRow {
            visible: track.ai !== null && track.ai.stopDelay !== -1
            label: qsTr("Object Stops")
            options: track.delays.map(String)
            labels: track.delays.map(function (s) { return qsTr("%1 Seconds").arg(s); })
            value: track.ai !== null ? String(track.ai.stopDelay) : ""
            enabledCtl: page.isAdmin
            onCommit: (v) => track.writeAiTrack({ stopDelay: parseInt(v) })
        }
        EnumRow {
            visible: track.ai !== null && track.ai.disappearDelay !== -1
            label: qsTr("Object Disappears")
            options: track.delays.map(String)
            labels: track.delays.map(function (s) { return qsTr("%1 Seconds").arg(s); })
            value: track.ai !== null ? String(track.ai.disappearDelay) : ""
            enabledCtl: page.isAdmin
            onCommit: (v) => track.writeAiTrack({ disappearDelay: parseInt(v) })
        }
    }

    // ---- Patrol ----
    SettingsCard {
        visible: sec.canPatrol && sec.patrolRead && !sec.framingOnly
        title: qsTr("Patrol Route")
        description: qsTr("Moves along a route you set, to see more of the area.")
        SwitchRow {
            label: qsTr("Auto-Run %1").arg(qsTr("Patrol Route"))
            enabledCtl: page.isAdmin
            checked: sec.patrolOn
            onCommit: (v) => {
                if (sec.route === null) {
                    if (v) routeAsk.open();
                    return;
                }
                sec.patrolOn = v;
                Devices.ptzPatrol(sec.row, sec.route.id, v);
            }
        }
        SwitchRow {
            visible: sec.route !== null
            label: qsTr("Track During Patrol")
            // Set, but tracking itself is off.
            readonly property bool idle: checked && !track.trackingOn
            hint: idle ? qsTr("\"%2\" needs \"%1\", which is off.").arg(track.title).arg(label)
                       : qsTr("%1 may interrupt a patrol. The patrol goes on once it's done.").arg(track.title)
            hintIsWarning: idle
            enabledCtl: page.isAdmin
            checked: sec.route !== null && sec.route.trackEnable === true
            // On with tracking off asks first; Enable turns this one on.
            onCommit: (v) => { if (v && !track.trackingOn) patrolTrackAsk.open(); else sec.setPatrolTrack(v); }
        }
        EnumRow {
            visible: sec.route !== null && sec.intervals.length > 1
            label: qsTr("Patrol Interval")
            options: sec.intervals.map(String)
            labels: sec.intervals.map(function (s) { return qsTr("%1min").arg(s / 60); })
            value: String(sec.interval)
            enabledCtl: page.isAdmin
            onCommit: (v) => {
                sec.interval = parseInt(v);
                Devices.ptzPatrolSettings(sec.row, -1, { intervalTime: sec.interval });
            }
        }
        ActionRow {
            visible: sec.route !== null && sec.route.hasSchedule === true
            label: qsTr("Patrol Schedule")
            hint: qsTr("Patrol must be on for this schedule to do anything.")
            button: qsTr("Edit")
            enabledCtl: page.isAdmin
            onClicked: patrolSchedule.openFor(sec.row, [{ "type": "other", "valueTable": sec.route.valueTable || "" }], [],
                                              qsTr("Patrol must be on for this schedule to do anything."),
                                              { "title": qsTr("Patrol Schedule") })
        }
        ActionRow {
            label: qsTr("Edit the route")
            hint: qsTr("Opens the camera's PTZ panel in Live View.")
            button: qsTr("Open Live View")
            onClicked: page.openLivePtz(sec.row, "patrol")
        }
        ActionRow {
            visible: sec.route !== null && sec.interval > 0
            label: qsTr("About Patrol")
            button: qsTr("View")
            onClicked: aboutPatrol.open()
        }
    }

    // ---- Focus ----
    SettingsCard {
        visible: sec.canFocus && !sec.framingOnly && (sec.focusCfg.mode !== undefined || sec.focusCfg.autoFocus !== undefined
                                  || sec.focusCfg.algorithm !== undefined)
        title: qsTr("Focus Settings")
        EnumRow {
            visible: sec.cam.capFocusDefaultMode === true && sec.focusCfg.mode !== undefined
            label: qsTr("Default Focus Mode")
            hint: sec.focusCfg.mode === 1 ? qsTr("Keeps the middle of the picture sharp.")
                                          : qsTr("Keeps the whole picture as sharp as possible.")
            options: ["0", "1"]
            labels: [qsTr("Global Focus"), qsTr("Center Focus")]
            value: String(sec.focusCfg.mode)
            enabledCtl: page.isAdmin && !sec.focusBusy
            onCommit: (v) => sec.setFocus("mode", parseInt(v))
        }
        SwitchRow {
            visible: sec.cam.capAutoFocus === true && sec.focusCfg.autoFocus !== undefined
            label: qsTr("Auto Focus")
            hint: qsTr("Focuses again by itself after a power cut or an empty battery.")
            enabledCtl: page.isAdmin && !sec.focusBusy
            checked: sec.focusCfg.autoFocus === true
            onCommit: (v) => sec.setFocus("autoFocus", v ? 1 : 0)
        }
        SwitchRow {
            visible: sec.cam.capFocusAlgorithm === true && sec.focusCfg.algorithm !== undefined
            label: qsTr("Night Mode Focus enhancement")
            hint: qsTr("Better focus when it's half dark")
            enabledCtl: page.isAdmin && !sec.focusBusy
            checked: sec.focusCfg.algorithm === 1
            onCommit: (v) => sec.setFocus("algorithm", v ? 1 : 0)
        }
    }

    // ---- Dialogs ----
    NoticeDialog {
        id: sceneNote
        title: track.title
        message: track.sceneText
        onClosed: track.sceneAlert = false
    }
    ConfirmDialog { // Later tracks uncalibrated, Start calibrates
        id: calibAsk
        property bool started: false
        title: qsTr("Run Auto-Calibration?")
        message: qsTr("The camera has to calibrate itself first. You can't steer it for about a minute. \nThe best time is right after mounting it.")
        confirmLabel: qsTr("Start")
        calm: true
        onAboutToShow: { cancelLabel = qsTr("Later"); started = false; }
        onConfirmed: { 
            // Progress, Stop and the outcome are on the Live View panel.
            started = true;
            const row = sec.row;
            page.openLivePtz(row, "advanced");
            Devices.ptzAutoCalibStart(row);
        }
        onClosed: {
            if (!track.askAutoCalib)
                return;
            track.askAutoCalib = false;
            if (!started)
                track.writeAiTrack({ enable: true });
        }
    }
    ConfirmDialog {
        id: clearAsk
        title: qsTr("Horizontal Tracking Range")
        message: qsTr("Remove the left and right tracking limits?")
        confirmLabel: qsTr("Clear")
        onConfirmed: { track.busy = true; Devices.clearTrackLimit(sec.row); }
    }
    ConfirmDialog {
        id: routeAsk
        title: qsTr("No Route Set")
        message: qsTr("Set up a route in the PTZ panel first.")
        confirmLabel: qsTr("Set Up")
        calm: true
        onConfirmed: page.openLivePtz(sec.row, "patrol")
    }
    ConfirmDialog {
        id: patrolTrackAsk
        title: qsTr("Track During Patrol")
        message: qsTr("This needs \"%1\" and the settings that belong to it. Turn them on?").arg(track.title)
        confirmLabel: qsTr("Enable")
        calm: true
        onConfirmed: sec.setPatrolTrack(true)
    }
    NoticeDialog {
        id: aboutPatrol
        title: qsTr("About Patrol")
        message: (sec.intervals.length > 1
                  ? qsTr("The camera goes from preset to preset, by itself or the way you set it up.\n\nIf it sees something, it alerts you and follows. Afterward it turns back and the patrol goes on. Between rounds it rests for %1 minutes.").arg(sec.interval / 60)
                  : qsTr("The camera goes from preset to preset and looks around. \n\nIf something happens, it raises an alarm and follows. Once it loses sight of it, the patrol goes on."))
                 + "\n\n" + qsTr("Patrol keeps the motor running and wears it out sooner. Turn it off when you don't need it.")
    }
    AlarmScheduleDialog {
        id: trackSchedule
        onSaveRequested: (writes, synced) => {
            if (writes.length > 0 && writes[0].timeTable.length > 0)
                track.writeSchedule(writes[0].timeTable[0].valueTable);
        }
    }
    AlarmScheduleDialog {
        id: patrolSchedule
        onSaveRequested: (writes, synced) => {
            if (writes.length === 0 || writes[0].timeTable.length === 0 || sec.route === null)
                return;
            const table = writes[0].timeTable[0].valueTable;
            sec.changeRoute({ valueTable: table });
            sec.scheduleSaving = true;
            Devices.ptzPatrolSettings(sec.row, sec.route.id, { "valueTable": table });
        }
    }
}
