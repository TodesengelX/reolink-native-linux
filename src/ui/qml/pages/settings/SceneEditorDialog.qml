import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Add: a new scene (sceneId 0, modeDelay 1, the first custom icon 1-6
// and colour blue/purple/cyan no other custom scene uses, ipcTask [0]). Edit:
// the scene as listed (b(): Disarmed forced to ipcTask [0], a default scene
// without a description gets its default text) plus its defaults for Reset.
// - Icon (custom scenes; an icon another custom scene uses is disabled), name
//   (custom scenes; 15 characters, line breaks dropped; a default scene shows
//   its translated name), remark (52 characters).
// Device Working State: one switch entry the config's ipcTask lists, bit
// `bit` of ipcTask[0]; disabled on Disarmed.
// - Save (disabled with a blank name or nothing changed): 605 with the name
//   and remark trimmed and valid true, then all scenes read again.
// - Reset (default scenes): back to the defaults (or the scene as opened),
//   disabled when already equal. Delete (custom scenes): not while the scene
//   is the current one ("Go Back"), else confirm, 605 with valid false, then
//   the scenes and the config read again.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    form: true
    initialFocus: nameField
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 560) - 80)
    height: Math.min(640, (Overlay.overlay ? Overlay.overlay.height : 640) - 60)

    property var section: null
    property string mode: "add"
    property var orig: null      // j: the scene as opened (normalised)
    property var defs: null      // V: 847's defaults, when they came
    property var draft: null     // N
    property bool busy: false
    property string op: ""
    property var refresh: ({})
    property string error: ""

    readonly property bool isDefault: draft !== null && section !== null && section.isDefault(draft)
    readonly property bool isDisarm: draft !== null && draft.name === "disarm"
    readonly property var tasks: [
        { "bit": 0, "name": "record", "label": qsTr("Camera Recording") },
        { "bit": 1, "name": "ftp", "label": qsTr("FTP") },
        { "bit": 2, "name": "email", "label": qsTr("Email Alerts") },
        { "bit": 3, "name": "push", "label": qsTr("Push Notifications") },
        { "bit": 5, "name": "linkage", "label": qsTr("Link Device(s)") },
        { "bit": 6, "name": "speaker", "label": qsTr("Siren") },
        { "bit": 7, "name": "track", "label": qsTr("Auto Tracking") },
        { "bit": 8, "name": "light", "label": qsTr("Light Alarm") }]
    readonly property var shownTasks: {
        var have = section && section.cfg && section.cfg.ipcTask ? section.cfg.ipcTask : [];
        return tasks.filter(function(t) { return have.indexOf(t.name) >= 0; });
    }
    // Icons other custom scenes use (se).
    readonly property var takenIcons: {
        if (!section || !draft) return [];
        var me = draft.sceneId;
        return section.allScenes.filter(function(s) { return !section.isDefault(s) && s.sceneId !== me; })
                                .map(function(s) { return s.iconId; });
    }

    function norm(s) {
        var n = Object.assign({}, s);
        n.ipcTask = (s.ipcTask || []).slice();
        n.iotTask = (s.iotTask || []).slice();
        if (n.name === "disarm") n.ipcTask = [0];
        if (section.isDefault(n) && !n.description) n.description = section.sceneDescription(n);
        return n;
    }
    function fresh() {
        var custom = section.allScenes.filter(function(s) { return !section.isDefault(s); });
        var icons = custom.map(function(s) { return s.iconId; }), colors = custom.map(function(s) { return s.iconColor; });
        var icon = [1, 2, 3, 4, 5, 6].filter(function(i) { return icons.indexOf(i) < 0; })[0] || 1;
        var color = ["blue_5", "purple_5", "cyan_5"].filter(function(c) { return colors.indexOf(c) < 0; })[0] || "blue_5";
        return { "valid": true, "sceneId": 0, "modeDelay": 1, "iconId": icon, "name": "", "iconColor": color,
                 "description": "", "ipcTask": [0], "iotTask": [] };
    }
    // C() / p(): the compared fields.
    function key(s) {
        return JSON.stringify([s.modeDelay, s.iconId, s.iconColor, s.name.trim(), s.description.trim(), s.ipcTask, s.iotTask]);
    }
    function openFor(m, scene) {
        mode = m;
        orig = norm(scene !== null ? scene : fresh());
        draft = norm(orig);
        defs = null;
        busy = false; op = ""; error = "";
        title = m === "add" ? qsTr("Create Custom Scene") : qsTr("Edit Scene");
        nameField.text = isDefault ? section.sceneName(draft.name) : draft.name;
        remark.text = draft.description;
        if (scene !== null && scene.sceneId)
            Devices.fetchFeature(page.deviceRow, "sceneDefById", { "sceneId": scene.sceneId });
        open();
    }
    function taskOn(bit) { return ((draft.ipcTask[0] || 0) & (1 << bit)) !== 0; }
    function setTask(bit, on) {
        var w = draft.ipcTask[0] || 0;
        var d = Object.assign({}, draft);
        d.ipcTask = [on ? (w | (1 << bit)) : (w & ~(1 << bit))];
        draft = d;
    }
    function save() {
        var v = Object.assign({}, draft, { "name": draft.name.trim(), "description": draft.description.trim(), "valid": true });
        busy = true; op = "save"; error = "";
        Devices.writeFeature(page.deviceRow, "sceneSet", v);
    }
    function remove() {
        busy = true; op = "delete"; error = "";
        Devices.writeFeature(page.deviceRow, "sceneSet", Object.assign({}, draft, { "valid": false }));
    }
    function resetToDefaults() {
        draft = norm(defs !== null ? defs : orig);
        remark.text = draft.description;
        page.toastRequested(qsTr("Reset Successful"));
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, err) {
            if (!dlg.visible || row !== page.deviceRow || command !== "feature:sceneSet" || !dlg.busy) return;
            if (!ok) {
                dlg.busy = false;
                page.toastRequested(qsTr("Operation failed. Please try again."));
                return;
            }
            // A failed read toasts the failure and keeps the editor open.
            dlg.refresh = dlg.op === "save" ? { "sceneIdList": true }
                        : { "sceneIdList": true, "sceneMode": true, "sceneScheduleV1": true };
            dlg.section.reloadScenes();
            if (dlg.op !== "save") {
                Devices.fetchFeature(row, "sceneMode");
                Devices.fetchFeature(row, "sceneScheduleV1");
            }
        }
        function onFeatureLoaded(row, name, value, supported) {
            if (dlg.visible && row === page.deviceRow && name === "sceneDefById" && dlg.orig) {
                if (supported && value && value.sceneId === dlg.orig.sceneId)
                    dlg.defs = dlg.norm(value);
                return;
            }
            if (!dlg.visible || row !== page.deviceRow || !dlg.busy || dlg.refresh[name] !== true) return;
            var r = Object.assign({}, dlg.refresh);
            delete r[name];
            if (!supported) {
                dlg.refresh = ({});
                dlg.busy = false;
                page.toastRequested(qsTr("Operation failed. Please try again."));
                return;
            }
            dlg.refresh = r;
            if (Object.keys(r).length > 0) return;
            dlg.busy = false;
            if (dlg.op === "save")
                page.toastRequested(dlg.mode === "add" ? qsTr("A new scene added.") : qsTr("Scene setup succeeded."));
            else
                page.toastRequested(qsTr("%1 scene deleted.").arg(dlg.draft.name));
            dlg.close();
        }
    }

    ConfirmDialog {
        id: confirmDel
        // Ie: "Go Back" on the active-scene notice leaves the editor too.
        onConfirmed: (payload) => { if (payload === "delete") dlg.remove(); else dlg.close(); }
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
                spacing: 8
                visible: dlg.draft !== null
                Text { text: qsTr("Scene icon"); color: Theme.textMuted; font.pixelSize: 12 }
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: dlg.isDefault ? [] : [1, 2, 3, 4, 5, 6]
                        ActionButton {
                            required property var modelData
                            text: dlg.section ? dlg.section.iconName({ "name": "", "iconId": modelData }) : ""
                            primary: dlg.draft !== null && dlg.draft.iconId === modelData
                            enabled: !dlg.busy && dlg.takenIcons.indexOf(modelData) < 0
                            onClicked: dlg.draft = Object.assign({}, dlg.draft, { "iconId": modelData })
                        }
                    }
                    Text {
                        visible: dlg.isDefault
                        text: dlg.section && dlg.draft ? dlg.section.iconName(dlg.draft) : ""
                        color: Theme.text; font.pixelSize: 13
                    }
                }
                AppTextField {
                    id: nameField
                    Layout.fillWidth: true
                    enabled: !dlg.isDefault && !dlg.busy
                    placeholderText: qsTr("Scene name")
                    maximumLength: 15
                    onTextEdited: {
                        var t = text.replace(/[\r\n]/g, "");
                        if (t !== text) text = t;
                        dlg.draft = Object.assign({}, dlg.draft, { "name": t });
                    }
                }
                TextArea {
                    id: remark
                    Layout.fillWidth: true
                    Layout.preferredHeight: 70
                    color: Theme.text
                    wrapMode: TextEdit.Wrap
                    enabled: !dlg.busy
                    placeholderText: " " + qsTr("Scene remark")
                    background: Rectangle { color: Theme.surfaceAlt; radius: 4
                                            border.color: parent.activeFocus ? Theme.accent : Theme.border }
                    onTextChanged: {
                        if (text.length > 52) { text = text.substring(0, 52); return; }
                        if (dlg.draft && dlg.draft.description !== text)
                            dlg.draft = Object.assign({}, dlg.draft, { "description": text });
                    }
                }
                Text { text: remark.text.length + "/52"; color: Theme.textMuted; font.pixelSize: 11; Layout.alignment: Qt.AlignRight }
                SettingsSubHeader { text: qsTr("Device Working State") }
                Repeater {
                    model: dlg.shownTasks
                    SwitchRow {
                        required property var modelData
                        label: modelData.label
                        checked: dlg.draft !== null && dlg.taskOn(modelData.bit)
                        enabledCtl: !dlg.isDisarm && !dlg.busy
                        onCommit: (v) => dlg.setTask(modelData.bit, v)
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ActionButton {
                visible: dlg.mode === "edit" && dlg.isDefault
                text: qsTr("Reset")
                enabled: !dlg.busy && dlg.draft !== null
                         && dlg.key(dlg.draft) !== dlg.key(dlg.defs !== null ? dlg.defs : dlg.orig)
                onClicked: dlg.resetToDefaults()
            }
            ActionButton {
                visible: dlg.mode === "edit" && !dlg.isDefault
                text: qsTr("Delete"); danger: true
                enabled: !dlg.busy
                onClicked: {
                    var cur = dlg.section.cfg ? dlg.section.cfg.curSceneId : -1;
                    confirmDel.title = qsTr("Delete %1 Scene").arg(dlg.draft.name);
                    if (dlg.draft.sceneId !== cur) {
                        confirmDel.message = qsTr("Delete this scene?");
                        confirmDel.confirmLabel = qsTr("Delete");
                        confirmDel.notice = false;
                        confirmDel.payload = "delete";
                    } else {
                        confirmDel.message = qsTr("This scene is running. Start another one, then you can delete it.");
                        confirmDel.confirmLabel = qsTr("Go Back");
                        confirmDel.notice = true;
                        confirmDel.payload = null;
                    }
                    confirmDel.open();
                }
            }
            Item { Layout.fillWidth: true }
            BusyIndicator { running: dlg.busy; visible: dlg.busy; implicitWidth: 24; implicitHeight: 24 }
            ActionButton { text: qsTr("Cancel"); onClicked: dlg.close() }
            ActionButton {
                id: defaultBtn
                text: qsTr("Save"); primary: true
                enabled: !dlg.busy && dlg.draft !== null && dlg.draft.name.trim().length > 0
                         && dlg.key(dlg.draft) !== dlg.key(dlg.orig)
                onClicked: dlg.save()
            }
        }
    }
}
