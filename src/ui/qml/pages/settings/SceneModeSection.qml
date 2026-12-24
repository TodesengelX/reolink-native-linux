import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "SceneSchedule.js" as Sched

// SceneScheduleEntryDialog. Not ported: the card's shortcut chips and the
// scene visibility switches (phone-local storage), the push schedule sync
// after an enable change (phone push), the Baby scene and its intro dialog.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: sec
    spacing: 16

    readonly property var cfg: page.feat("sceneMode")
    readonly property bool enabled_: cfg !== null && cfg.enable === true
    readonly property bool v1: cfg !== null && cfg.range !== undefined && cfg.range.supportSchedule === true
    readonly property bool v2: cfg !== null && cfg.range !== undefined && cfg.range.supportSceneScheduleV2 === true
    readonly property var schedV2: page.feat("sceneScheduleV2")
    readonly property var entries: schedV2 && schedV2.entry ? schedV2.entry : []
    readonly property int maxEntry: schedV2 && schedV2.limits && schedV2.limits.maxEntry !== undefined ? schedV2.limits.maxEntry : 0
    // 30 when there is no minInterval.
    readonly property int minInterval: schedV2 && schedV2.limits && schedV2.limits.minInterval !== undefined ? schedV2.limits.minInterval : 30
    // 603's ids, then 604 per id, in list order.
    property var sceneIds: []
    property var sceneMap: ({})
    readonly property var allScenes: {
        var out = [];
        for (var i = 0; i < sceneIds.length; ++i)
            if (sceneMap[sceneIds[i]] !== undefined)
                out.push(sceneMap[sceneIds[i]]);
        return out;
    }
    // All scenes, plus the schedule scene (id 0) with V1 or V2.
    readonly property var listed: {
        var out = allScenes.slice();
        if ((v1 || v2) && !out.some(function(s) { return s.sceneId === 0; }))
            out.push({ "valid": true, "sceneId": 0, "name": "schedule", "iconId": 0, "modeDelay": 0,
                       "iconColor": "", "description": "", "ipcTask": [], "iotTask": [] });
        return out;
    }
    readonly property var current: {
        if (!cfg) return null;
        for (var i = 0; i < listed.length; ++i)
            if (listed[i].sceneId === cfg.curSceneId) return listed[i];
        return null;
    }
    property bool busy: false
    property string pendingToast: ""
    property var afterWrite: null
    property bool statusAfter: false
    property bool showGuide: false

    function sceneName(n) {
        var m = { "schedule": qsTr("Schedule"), "away": qsTr("Away"), "home": qsTr("Home"),
                  "disarm": qsTr("Disarmed"), "baby": qsTr("Baby Mode") };
        return m[n] !== undefined ? m[n] : n;
    }
    function sceneDescription(s) {
        var m = { "schedule": qsTr("Manage using a schedule."), "away": qsTr("Activate it when away."),
                  "home": qsTr("For when you're at home."), "disarm": qsTr("No alarms and no recordings."),
                  "baby": qsTr("No disturbing infrared glow.") };
        return m[s.name] !== undefined ? m[s.name] : s.description;
    }
    function isDefault(s) { return ["schedule", "away", "home", "disarm", "baby"].indexOf(s.name) >= 0; }
    // icons: the default scenes' own, else the custom iconId.
    function iconName(s) {
        var d = { "schedule": qsTr("Schedule"), "away": qsTr("Away"), "home": qsTr("Home"),
                  "disarm": qsTr("Disarmed"), "baby": qsTr("Baby") };
        if (d[s.name] !== undefined) return d[s.name];
        var c = { 1: qsTr("Mute"), 2: qsTr("Alarm"), 3: qsTr("Book"), 4: qsTr("Sun"), 5: qsTr("Night"), 6: qsTr("Luggage") };
        return c[s.iconId] !== undefined ? c[s.iconId] : qsTr("Home");
    }
    // Away red, home green, disarm grey, baby orange, a custom scene its
    // iconColor, else by id.
    function sceneColor(s) {
        var fixed = { "away": "#e5484d", "home": "#30a46c", "disarm": "#8b8d98", "baby": "#f76b15" };
        if (fixed[s.name] !== undefined) return fixed[s.name];
        var named = { "blue_5": "#3e8ef7", "purple_5": "#8e4ec6", "cyan_5": "#05a2c2", "orange_5": "#f76b15" };
        if (named[s.iconColor] !== undefined) return named[s.iconColor];
        var pal = ["#3e8ef7", "#8e4ec6", "#05a2c2", "#f76b15"];
        return pal[Math.abs(s.sceneId) % pal.length];
    }
    // Look scenes up in allScenes only.
    function sceneById(id) {
        for (var i = 0; i < allScenes.length; ++i)
            if (allScenes[i].sceneId === id) return allScenes[i];
        return null;
    }

    // The read config with the change.
    function writeCfg(change, toast, after) {
        if (!cfg) return;
        // re-reads the status only when the write turns scene mode on or
        // changes the scene.
        statusAfter = change.enable === true && (!enabled_ || change.curSceneId !== cfg.curSceneId);
        busy = true;
        pendingToast = toast;
        afterWrite = after || null;
        Devices.writeFeature(page.deviceRow, "sceneMode", Object.assign({}, cfg, change));
    }
    // selectScene; L: the schedule scene with V2 and no entries asks to add
    // one first.
    function selectScene(s) {
        if (enabled_ && cfg.curSceneId === s.sceneId)
            return;
        if (s.sceneId === 0 && v2 && entries.length === 0) {
            ask.payload = "addSchedule";
            ask.title = qsTr("Set Up Schedule?");
            ask.message = qsTr("There's no schedule to follow yet. Set one up first.");
            ask.confirmLabel = qsTr("Add");
            ask.calm = true;
            ask.open();
            return;
        }
        writeCfg({ "enable": true, "curSceneId": s.sceneId }, qsTr("%1 scene is on.").arg(sceneName(s.name)));
    }
    // M: Get Started turns scene mode on with the "home" scene.
    function getStarted() {
        if (enabled_) {
            showGuide = false;
            return;
        }
        var home = allScenes.filter(function(s) { return s.name === "home"; });
        if (home.length === 0) {
            page.toastRequested(qsTr("Operation failed. Please try again."));
            return;
        }
        writeCfg({ "enable": true, "curSceneId": home[0].sceneId }, "");
    }
    function reloadScenes() { page.readFeature(page.deviceRow, "sceneIdList"); }
    function saveSchedule(list, toast, after) {
        if (!schedV2) return;
        busy = true;
        pendingToast = toast;
        afterWrite = after || null;
        Devices.writeFeature(page.deviceRow, "sceneScheduleV2", { "entry": Sched.normalize(list) });
    }

    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.deviceRow) return;
            // A failed 603 keeps the list as it was.
            if (name === "sceneIdList" && supported) {
                sec.sceneMap = ({});
                sec.sceneIds = supported && value && value.sceneId ? value.sceneId : [];
                for (var i = 0; i < sec.sceneIds.length; ++i)
                    page.readFeature(row, "sceneById", { "sceneId": sec.sceneIds[i] });
            } else if (name === "sceneById" && supported && value && value.sceneId !== undefined) {
                var m = Object.assign({}, sec.sceneMap);
                m[value.sceneId] = value;
                sec.sceneMap = m;
            }
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || !sec.busy) return;
            if (command !== "feature:sceneMode" && command !== "feature:sceneScheduleV2") return;
            sec.busy = false;
            if (!ok) {
                page.toastRequested(qsTr("Operation failed. Please try again."));
                return;
            }
            if (sec.pendingToast !== "")
                page.toastRequested(sec.pendingToast);
            if (command === "feature:sceneMode" && sec.statusAfter)
                page.readFeature(row, "sceneStatus");
            if (command === "feature:sceneMode")
                sec.showGuide = false;
            var f = sec.afterWrite;
            sec.afterWrite = null;
            if (f) f();
        }
    }

    ConfirmDialog {
        id: ask
        onConfirmed: (payload) => {
            if (payload === "addSchedule")
                entryDlg.openFor(sec, -1, null);
            else if (payload === "disable")
                sec.writeCfg({ "enable": false, "curSceneId": sec.cfg.curSceneId }, qsTr("Scenes disabled."));
            else if (payload === "deleteSchedule")
                sec.saveSchedule(Sched.removeSelected(sec.entries, schedCard.selected), qsTr("Deleted successfully."),
                                 function() { schedCard.selectMode = false; schedCard.selected = []; });
        }
    }
    SceneEditorDialog { id: editor; section: sec }
    SceneScheduleEntryDialog { id: entryDlg }

    // the first-use guide (the card opens it while scene mode is off).
    SettingsCard {
        visible: sec.cfg !== null && (!sec.enabled_ || sec.showGuide)
        title: qsTr("What Are Scene Modes?")
        description: qsTr("One click changes what the camera does: recording, alerts, siren and tracking together. Make a scene for each part of your day.")
        SettingsSubHeader { text: qsTr("Here are a few scenes to begin with:") }
        Repeater {
            model: [
                { "t": qsTr("Home"), "d": qsTr("For when you're home. It still records, but unless you change it, there are no alerts, sirens or tracking to bother you.") },
                { "t": qsTr("Away"), "d": qsTr("For when you're out. Unless you change it, it records, tracks, notifies you and sounds the siren.") },
                { "t": qsTr("Disarmed"), "d": qsTr("Everything off: unless you change it, nothing is recorded, followed or reported.") }]
            InfoRow { required property var modelData; label: modelData.t; hint: modelData.d; value: "" }
        }
        SettingsSubHeader { text: qsTr("Important Notice") }
        InfoRow { label: qsTr("When on, the device follows the scenes you set up."); value: "" }
        Repeater {
            model: [
                { "t": qsTr("Scene Mode Settings Take Precedence"), "d": qsTr("A scene is running and decides these settings. Turn it off to change them one by one.") },
                { "t": qsTr("Schedules Unavailable"), "d": qsTr("A scene that is running decides these, so its schedule counts, not this one.") },
                { "t": qsTr("Alerts and notifications"), "d": qsTr("This only lets the camera report what it detects. To get notified, notifications must also be on in this app's settings.") }]
            InfoRow { required property var modelData; label: modelData.t; hint: modelData.d; value: "" }
        }
        ActionRow {
            label: qsTr("Get Started")
            button: qsTr("Get Started")
            enabledCtl: page.isAdmin && !sec.busy
            onClicked: sec.getStarted()
        }
    }

    // The scene page: reached once scene mode is on.
    SettingsCard {
        visible: sec.cfg !== null && sec.enabled_
        title: qsTr("Scenes")
        description: sec.enabled_ && sec.current ? qsTr("%1 scene is on.").arg(sec.sceneName(sec.current.name))
                     : qsTr("One click changes what the camera does: recording, alerts, siren and tracking together. Make a scene for each part of your day.")
        Repeater {
            model: sec.listed
            SettingsItem {
                id: sRow
                required property var modelData
                readonly property bool active: sec.enabled_ && sec.cfg.curSceneId === modelData.sceneId
                label: sec.sceneName(modelData.name)
                hint: sec.sceneDescription(modelData)
                tag: active ? qsTr("On") : sec.iconName(modelData)
                tagStrong: active
                tagColor: sec.sceneColor(modelData)
                RowLayout {
                    spacing: 6
                    ActionButton {
                        text: qsTr("Turn On")
                        visible: !sRow.active
                        enabled: page.isAdmin && !sec.busy
                        onClicked: sec.selectScene(sRow.modelData)
                    }
                    // O: the schedule scene edits the V2 schedule.
                    ActionButton {
                        text: qsTr("Edit")
                        visible: sRow.modelData.sceneId !== 0 || sec.v2
                        enabled: page.isAdmin && !sec.busy
                        onClicked: {
                            if (sRow.modelData.sceneId === 0)
                                schedCard.expanded = true;
                            else
                                editor.openFor("edit", sRow.modelData);
                        }
                    }
                }
            }
        }
        ActionRow {
            visible: sec.allScenes.filter(function(s) { return s.name !== "baby"; }).length < 6
            label: qsTr("Customize")
            hint: qsTr("Add up to 3 scenes.")
            button: qsTr("Add")
            enabledCtl: page.isAdmin && !sec.busy
            onClicked: editor.openFor("add", null)
        }
        // range.supportKeyEnable; off and locked while the schedule scene is
        // on.
        SwitchRow {
            readonly property bool schedOn: sec.enabled_ && sec.cfg.curSceneId === 0
            visible: sec.cfg !== null && sec.cfg.supportKeyEnable === true
            label: qsTr("Switch Scene Mode")
            hint: qsTr("A short press of the device's button changes the scene. This doesn't work while scenes follow a schedule.")
            checked: !schedOn && sec.cfg !== null && sec.cfg.keyEnable !== -1 && sec.cfg.keyEnable !== 0
            enabledCtl: page.isAdmin && !schedOn && !sec.busy
            onCommit: (v) => sec.writeCfg({ "keyEnable": v ? 1 : 0 }, "")
        }
        // Header help -> the guide overview.
        ActionRow {
            label: qsTr("What Are Scene Modes?")
            button: sec.showGuide ? qsTr("Hide") : qsTr("Learn more")
            onClicked: sec.showGuide = !sec.showGuide
        }
        ActionRow {
            visible: sec.enabled_
            label: qsTr("Disable Scenes")
            button: qsTr("Disable Scenes")
            danger: true
            enabledCtl: page.isAdmin && !sec.busy
            onClicked: {
                ask.payload = "disable";
                ask.title = qsTr("Disable Scenes");
                ask.message = qsTr("A scene is running and decides these settings. Turn it off to change them one by one.");
                ask.confirmLabel = qsTr("Close");
                ask.calm = false;
                ask.open();
            }
        }
    }

    // the V2 schedule: Time Slots / Weekly Grid.
    SettingsCard {
        id: schedCard
        visible: sec.enabled_ && sec.v2 && sec.schedV2 !== null
        title: qsTr("Edit Time Slots")
        description: qsTr("Manage using a schedule.")
        collapsible: true
        stateKey: "scenes/schedule"
        property string view: "list"
        property bool selectMode: false
        property var selected: []
        // Schedulable scenes: all but Disarmed.
        readonly property var pickable: sec.allScenes.filter(function(s) { return s.name !== "disarm"; })

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            spacing: 8
            ActionButton { text: qsTr("Time Slots"); primary: schedCard.view === "list"
                           onClicked: { schedCard.view = "list"; schedCard.selectMode = false; schedCard.selected = []; } }
            ActionButton { text: qsTr("Weekly Grid"); primary: schedCard.view === "chart"
                           onClicked: { schedCard.view = "chart"; schedCard.selectMode = false; schedCard.selected = []; } }
            Item { Layout.fillWidth: true }
            ActionButton {
                visible: schedCard.view === "list" && sec.entries.length > 0
                text: schedCard.selectMode ? qsTr("Cancel") : qsTr("Edit")
                onClicked: { schedCard.selectMode = !schedCard.selectMode; schedCard.selected = []; }
            }
            ActionButton {
                visible: schedCard.selectMode
                text: schedCard.selected.length === Sched.allKeys(sec.entries).length ? qsTr("Deselect All") : qsTr("Select All")
                onClicked: schedCard.selected = schedCard.selected.length === Sched.allKeys(sec.entries).length
                                                ? [] : Sched.allKeys(sec.entries)
            }
            ActionButton {
                visible: !schedCard.selectMode && (sec.maxEntry <= 0 || sec.entries.length < sec.maxEntry)
                text: qsTr("Add"); primary: true
                enabled: page.isAdmin && !sec.busy
                onClicked: entryDlg.openFor(sec, -1, null)
            }
        }
        // Empty: "No rules." (the Add button above).
        InfoRow { visible: sec.entries.length === 0; label: qsTr("No rules."); value: "" }
        // per weekday, that day's entries by start time.
        Repeater {
            model: schedCard.view === "list" && sec.entries.length > 0 ? Sched.WEEKS : []
            ColumnLayout {
                id: dayCol
                required property var modelData
                required property int index
                readonly property var dayEntries: {
                    var out = [];
                    for (var i = 0; i < sec.entries.length; ++i)
                        if (sec.entries[i].week.indexOf(modelData) >= 0)
                            out.push({ "e": sec.entries[i], "i": i });
                    out.sort(function(a, b) { return a.e.startMinute - b.e.startMinute; });
                    return out;
                }
                visible: dayEntries.length > 0
                Layout.fillWidth: true
                spacing: 0
                SettingsSubHeader {
                    text: [qsTr("Sun."), qsTr("Mon."), qsTr("Tue."), qsTr("Wed."), qsTr("Thu."), qsTr("Fri."), qsTr("Sat.")][dayCol.index]
                }
                Repeater {
                    model: dayCol.dayEntries
                    SettingsItem {
                        id: eRow
                        required property var modelData
                        readonly property var scene: sec.sceneById(modelData.e.sceneId)
                        readonly property string key: Sched.selectionKey(modelData.i, dayCol.modelData)
                        label: scene ? sec.sceneName(scene.name) : String(modelData.e.sceneId)
                        hint: Sched.formatMinute(modelData.e.startMinute) + "-" + Sched.formatMinute(modelData.e.endMinute)
                        tag: scene ? sec.iconName(scene) : ""
                        tagColor: scene ? sec.sceneColor(scene) : Theme.scopeApp
                        RowLayout {
                            AppCheckBox {
                                visible: schedCard.selectMode
                                checked: schedCard.selected.indexOf(eRow.key) >= 0
                                onToggled: {
                                    var s = schedCard.selected.slice(), at = s.indexOf(eRow.key);
                                    if (at >= 0) s.splice(at, 1); else s.push(eRow.key);
                                    schedCard.selected = s;
                                }
                            }
                            ActionButton {
                                visible: !schedCard.selectMode
                                text: qsTr("Edit")
                                enabled: page.isAdmin && !sec.busy
                                onClicked: entryDlg.openFor(sec, eRow.modelData.i, eRow.modelData.e)
                            }
                        }
                    }
                }
            }
        }
        ActionRow {
            visible: schedCard.selectMode
            label: qsTr("Delete")
            button: qsTr("Delete")
            danger: true
            enabledCtl: schedCard.selected.length > 0 && !sec.busy
            onClicked: {
                ask.payload = "deleteSchedule";
                ask.title = qsTr("Delete This Schedule?");
                ask.message = "";
                ask.confirmLabel = qsTr("Delete");
                ask.calm = false;
                ask.open();
            }
        }
        // the week as 48 half-hour cells per day, coloured by scene (empty
        // cells grey), and a legend.
        ColumnLayout {
            id: gridCol
            visible: schedCard.view === "chart"
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            spacing: 2
            readonly property var grid: {
                var g = Sched.WEEKS.map(function() { var r = []; for (var k = 0; k < 48; ++k) r.push(null); return r; });
                for (var i = 0; i < sec.entries.length; ++i) {
                    var e = sec.entries[i], sc = sec.sceneById(e.sceneId);
                    if (!sc) continue;
                    var a = Math.floor(e.startMinute / 30), b = Math.ceil(e.endMinute / 30);
                    for (var d = 0; d < e.week.length; ++d) {
                        var di = Sched.WEEKS.indexOf(e.week[d]);
                        if (di < 0) continue;
                        for (var c = a; c < b && c < 48; ++c) g[di][c] = sec.sceneColor(sc);
                    }
                }
                return g;
            }
            Repeater {
                model: 7
                RowLayout {
                    id: gRow
                    required property int index
                    Layout.fillWidth: true
                    spacing: 1
                    Text {
                        Layout.preferredWidth: 36
                        text: [qsTr("Sun."), qsTr("Mon."), qsTr("Tue."), qsTr("Wed."), qsTr("Thu."), qsTr("Fri."), qsTr("Sat.")][gRow.index]
                        color: Theme.textMuted; font.pixelSize: 11
                    }
                    Repeater {
                        model: 48
                        Rectangle {
                            required property int index
                            Layout.fillWidth: true
                            implicitHeight: 14
                            color: gridCol.grid[gRow.index][index] || Theme.surfaceAlt
                        }
                    }
                }
            }
            Flow {
                Layout.fillWidth: true
                Layout.topMargin: 6
                spacing: 12
                Repeater {
                    model: sec.allScenes
                    Row {
                        required property var modelData
                        spacing: 4
                        Rectangle { width: 10; height: 10; radius: 5; anchors.verticalCenter: parent.verticalCenter
                                    color: sec.sceneColor(parent.modelData) }
                        Text { text: sec.sceneName(parent.modelData.name); color: Theme.text; font.pixelSize: 12 }
                    }
                }
            }
        }
    }
}
