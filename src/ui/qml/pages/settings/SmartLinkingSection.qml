import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Smart Linking: the lone camera's IoT actions (394, sorted by id, newest
// first). Each row: the camera -> its alarm types ("Unset" when none) -> the
// IoT device's name and "Turn on light <duration>" / "Turn off light", ",
// Siren". A row opens the editor (op MODIFY). New toasts at maxNum; otherwise
// Select Device: the logged-in IoT lights; picking one reads its bind list
// (393) and refuses at iotActionMaxNum (default 64), loads its audio files
// when it has audio, then opens the editor with {op ADD, content {},
// timeTable "1"x168, alarmType []}. A failed read toasts "Device in Abnormal
// Status". The module row's value (the action count) is the first row here.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: sec
    spacing: 16

    readonly property var act: page.feat("iotAction")
    readonly property var actions: {
        var l = sec.act && sec.act.actionList ? sec.act.actionList.slice() : [];
        return l.sort(function(a, b) { return b.id - a.id; });
    }
    readonly property int maxNum: sec.act && sec.act.range ? sec.act.range.maxNum : 0
    readonly property var gates: page.feat("iotLinkGates")
    readonly property var alarmTypes: sec.sortTypes(sec.gates && sec.gates.range && sec.gates.range.alarmType ? sec.gates.range.alarmType : [])
    readonly property var sceneTask: page.sceneTaskOf("linkage", 0)
    // The list and Add only while the scene leaves the task on (or doesn't
    // drive it).
    readonly property bool taskVisible: sec.sceneTask !== false
    readonly property string camName: page.camera.name || ""

    readonly property var order: ["BTC", "CTB", "pir", "visitor", "md", "people", "person", "vehicle", "nonMotorVehicle",
                                  "dogCat", "animal", "package", "cry", "sound", "lmsg", "unlock", "face", "crossline",
                                  "intrusion", "loitering", "legacy", "loss", "tamper", "other", "movementDetect"]
    readonly property var labelOf: ({
        "BTC": qsTr("When Image Turns Colorful"), "CTB": qsTr("When Image Turns Black & White"),
        "md": qsTr("Motion Detection"), "pir": qsTr("Any Motion"), "people": qsTr("Person"),
        "vehicle": qsTr("Vehicle"), "dogCat": qsTr("Animal"), "face": qsTr("Face"), "package": qsTr("Package"),
        "visitor": qsTr("Ring"), "sound": qsTr("Sound") })
    function sortTypes(types) {
        return types.slice().sort(function(a, b) { return sec.order.indexOf(a) - sec.order.indexOf(b); });
    }
    // The device's order (the editor sorts).
    function typesText(types) {
        if (!types || types.length === 0) return qsTr("Unset");
        return types.map(function(t) { return sec.labelOf[t] || t; }).join(", ");
    }
    function actionText(content) {
        if (!content) return "";
        var s = "", light = content.light, bell = content.bell;
        if (light && light.state !== undefined)
            s = light.state ? qsTr("Turn on light") + " " + page.humanizeSeconds(light.duration || 0) : qsTr("Turn off light");
        if (bell && bell.audioId !== undefined)
            s += (light && light.state !== undefined ? ", " : "") + qsTr("Siren");
        return s;
    }
    // The lights, one per uid, that are initialised and logged in (online
    // here).
    function iotRows() {
        var out = [], seen = {};
        for (var r = 0; r < Devices.count; ++r) {
            var c = Devices.cameraInfo(r);
            if (c.deviceType !== 11 || c.kind !== "camera" || r === page.deviceRow || !c.online || seen[c.uid])
                continue;
            seen[c.uid] = true;
            out.push({ "row": r, "name": c.name, "uid": c.uid });
        }
        return out;
    }
    function refresh() { page.readFeature(page.deviceRow, "iotAction"); }

    // Select Device: the picked device's reads.
    property int pickRow: -1
    property var pickInfo: null
    property var pickRange: null
    property bool pickBusy: false
    function pick(entry) {
        sec.pickRow = entry.row;
        sec.pickInfo = entry;
        sec.pickRange = null;
        sec.pickBusy = true;
        editor.files = [];
        page.readFeature(entry.row, "iotBindInfo");
    }
    function pickDone() {
        sec.pickBusy = false;
        selectDlg.close();
        editor.openNew(sec.pickInfo, sec.pickRange);
        sec.pickRow = -1;
    }
    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (!sec.pickBusy || row !== sec.pickRow) return;
            if (name === "iotBindInfo") {
                if (!supported || !value) {
                    sec.pickBusy = false;
                    page.toastRequested(qsTr("Device in Abnormal Status"));
                    return;
                }
                var max = value.range && value.range.iotActionMaxNum !== undefined ? value.range.iotActionMaxNum : 64;
                if ((value.bindInfoList || []).length >= max) {
                    sec.pickBusy = false;
                    page.toastRequested(qsTr("There are no more devices to link."));
                    return;
                }
                sec.pickRange = value.range || ({});
                // the audio list when channelAbility[0].audioCfg.
                page.readFeature(row, "iotLinkGates");
            } else if (name === "iotLinkGates" || name === "audioFileList") {
                // a failed ability or audio list read lands in the catch
                // (toast, stay on Select Device).
                if (!supported || !value) {
                    sec.pickBusy = false;
                    page.toastRequested(qsTr("Device in Abnormal Status"));
                } else if (name === "iotLinkGates" && value.range && value.range.audioCfg === true) {
                    page.readFeature(row, "audioFileList");
                } else {
                    if (name === "audioFileList")
                        editor.files = value.files || [];
                    sec.pickDone();
                }
            }
        }
    }

    SettingsCard {
        Layout.fillWidth: true
        title: qsTr("Smart Linking")

        InfoRow {
            label: qsTr("Smart Linking")
            value: sec.sceneTask !== undefined ? (sec.sceneTask ? qsTr("On") : qsTr("Off")) : String(sec.actions.length)
        }
        Text {
            Layout.fillWidth: true
            visible: sec.taskVisible && sec.actions.length === 0
            text: qsTr("Something happens on one device, and another one reacts.")
            wrapMode: Text.WordWrap
            color: Theme.textMuted; font.pixelSize: 13
        }
        Repeater {
            model: sec.taskVisible ? sec.actions : []
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: Theme.spacing
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        Layout.fillWidth: true
                        text: sec.camName + "  ↓  " + sec.typesText(modelData.alarmType)
                        color: Theme.textMuted; font.pixelSize: 12; elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: modelData.deviceName
                        color: Theme.text; font.pixelSize: 13; font.bold: true; elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: text.length > 0
                        text: sec.actionText(modelData.content)
                        color: Theme.textMuted; font.pixelSize: 12; elide: Text.ElideRight
                    }
                }
                ActionButton { text: qsTr("Edit"); onClicked: editor.openEdit(modelData, editor.files) }
            }
        }
        ActionRow {
            visible: sec.taskVisible
            label: ""
            button: qsTr("Add")
            onClicked: {
                if (sec.actions.length >= sec.maxNum)
                    page.toastRequested(qsTr("No more can be added."));
                else
                    selectDlg.open();
            }
        }
    }

    AppDialog {
        id: selectDlg
        width: Math.min(480, (Overlay.overlay ? Overlay.overlay.width : 480) - 80)
        title: qsTr("Select Device")
        property var rows: []
        onAboutToShow: rows = sec.iotRows()
        onClosed: sec.pickBusy = false
        contentItem: ColumnLayout {
            spacing: Theme.spacing
            Text {
                Layout.fillWidth: true
                text: qsTr("What should %1 work with?").arg(sec.camName)
                wrapMode: Text.WordWrap
                color: Theme.textMuted; font.pixelSize: 13
            }
            Repeater {
                model: selectDlg.rows
                delegate: ItemDelegate {
                    required property var modelData
                    Layout.fillWidth: true
                    enabled: !sec.pickBusy
                    contentItem: Text { text: modelData.name; color: Theme.text; font.pixelSize: 14 }
                    onClicked: sec.pick(modelData)
                }
            }
            Text {
                visible: selectDlg.rows.length === 0
                text: qsTr("No device")
                color: Theme.textMuted; font.pixelSize: 13
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                BusyIndicator { running: sec.pickBusy; visible: running; implicitWidth: 24; implicitHeight: 24 }
                ActionButton { text: qsTr("Cancel"); onClicked: selectDlg.close() }
            }
        }
    }

    SmartLinkEditorDialog {
        id: editor
        camName: sec.camName
        alarmTypes: sec.alarmTypes
        labelOf: sec.labelOf
        order: sec.order
        onDone: sec.refresh()
    }
}
