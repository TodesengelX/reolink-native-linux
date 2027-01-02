import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "../pages/LiveGrid.js" as LiveGrid

// Makes or edits a saved layout: name, display, grid, and the camera in each pane.
AppDialog {
    id: dialog
    form: true
    width: Math.min(1000, parent ? parent.width - 40 : 1000)
    title: layoutId > 0 ? qsTr("Edit layout") : qsTr("New layout")
    initialFocus: nameField
    defaultButton: saveButton

    property var layoutId: 0         // 0 = a new one
    property int preset: 1
    property var cameras: []        // "hostId:channel" or "" per pane, always 16
    property string errorText: ""
    readonly property int cols: LiveGrid.classicShape(preset)[0]

    property var choices: []        // { key, name }, the empty choice first
    function loadChoices() {
        var out = [{ key: "", name: qsTr("(empty)") }];
        for (var r = 0; r < Devices.count; ++r) {
            var c = Devices.cameraInfo(r);
            if (c.hostId !== undefined && !c.noVideo)
                out.push({ key: c.hostId + ":" + c.channel, name: c.name });
        }
        choices = out;
    }

    signal saved(string name)

    // A new one, starting from this grid and these cameras.
    function openNew(preset, cameras) {
        openFor({ id: 0, name: qsTr("Layout %1").arg(SavedLayouts.layouts.length + 1),
                  preset: preset, cameras: cameras, fullScreen: true, autostart: false,
                  displayChosen: false, displayLabel: "", displayIndex: -1 });
    }
    // Edits a saved layout.
    function openFor(saved) {
        loadChoices();
        errorText = "";
        layoutId = saved.id;
        nameField.text = saved.name;
        preset = saved.preset;
        var c = saved.cameras.slice();
        // A camera that has been removed since leaves its pane empty.
        for (var i = 0; i < 16; ++i)
            c[i] = choices.some((o) => o.key === c[i]) ? c[i] : "";
        cameras = c;
        fullScreenSwitch.checked = saved.fullScreen;
        autostartSwitch.checked = saved.autostart;
        // The display it had, if that isn't connected, is a choice of its own.
        missingDisplay = saved.displayChosen && saved.displayIndex < 0 ? saved.displayLabel : "";
        displayBox.currentIndex = !saved.displayChosen ? 0 : missingDisplay !== "" ? 1 : saved.displayIndex + 1;
        open();
    }

    property string missingDisplay: ""

    // A camera that is already in another pane trades places with this one's.
    function place(pane, key) {
        var c = cameras.slice();
        var from = key === "" ? -1 : c.indexOf(key);
        if (from >= 0)
            c[from] = c[pane];
        c[pane] = key;
        cameras = c;
    }

    function save() {
        if (nameField.text.trim().length === 0) {
            errorText = qsTr("Give the layout a name.");
            return;
        }
        if (!cameras.slice(0, preset).some((k) => k !== "")) {
            errorText = qsTr("Choose at least one camera.");
            return;
        }
        var id = SavedLayouts.save({
            id: layoutId, name: nameField.text, preset: preset, cameras: cameras.slice(0, preset),
            fullScreen: fullScreenSwitch.checked, autostart: autostartSwitch.checked,
            displayChosen: displayBox.currentIndex > 0,
            displayIndex: displayBox.currentIndex - (missingDisplay !== "" ? 2 : 1)
        });
        if (id > 0) {
            close();
            saved(SavedLayouts.layout(id).name);
        } else
            errorText = qsTr("The layout couldn't be saved.");
    }

    component Label: Text { color: Theme.textMuted; font.pixelSize: 13; Layout.preferredWidth: 80 }

    ColumnLayout {
        anchors.fill: parent
        spacing: 14

        RowLayout {
            spacing: 12
            Label { text: qsTr("Name") }
            AppTextField {
                id: nameField
                Layout.fillWidth: true
                maximumLength: 60
                Accessible.name: qsTr("Name")
            }
        }
        RowLayout {
            spacing: 12
            Label { text: qsTr("Display") }
            AppComboBox {
                id: displayBox
                Layout.fillWidth: true
                Accessible.name: qsTr("Display")
                model: [qsTr("The one Reolink Client is on")]
                       .concat(dialog.missingDisplay !== ""
                               ? [qsTr("%1 (not connected)").arg(dialog.missingDisplay)] : [])
                       .concat(SavedLayouts.displays)
            }
        }
        RowLayout {
            spacing: 6
            Label { text: qsTr("Grid"); Layout.rightMargin: 6 }
            Repeater {
                model: [1, 2, 4, 6, 8, 9, 12, 16]
                ActionButton {
                    required property int modelData
                    implicitWidth: 44
                    text: modelData
                    primary: dialog.preset === modelData
                    onClicked: dialog.preset = modelData
                }
            }
        }

        Rectangle { // the layout, pane by pane
            Layout.fillWidth: true
            // As much as the window leaves for it, up to 16:9 panes.
            implicitHeight: Math.max(260, Math.min(560, (dialog.parent ? dialog.parent.height : 800) - 360))
            radius: Theme.radius
            color: Theme.paneBackground
            border.color: Theme.border
            GridLayout {
                anchors.fill: parent
                anchors.margins: 6
                columns: dialog.cols
                rowSpacing: 4
                columnSpacing: 4
                uniformCellWidths: true
                uniformCellHeights: true
                Repeater {
                    model: dialog.preset
                    Rectangle {
                        id: cell
                        required property int index
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        color: Theme.surface
                        border.color: Theme.border
                        CameraPreview {
                            anchors { left: parent.left; right: parent.right; top: picker.bottom; bottom: parent.bottom }
                            anchors.margins: 4
                            camera: dialog.visible ? dialog.cameras[cell.index] || "" : ""
                        }
                        AppComboBox {
                            id: picker
                            anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: 4 }
                            width: parent.width - 8
                            Accessible.name: qsTr("Camera in pane %1").arg(cell.index + 1)
                            model: dialog.choices.map((o) => o.name)
                            currentIndex: Math.max(0, dialog.choices.findIndex(
                                              (o) => o.key === (dialog.cameras[cell.index] || "")))
                            onActivated: (i) => {
                                dialog.place(cell.index, dialog.choices[i].key);
                                // Picking replaced the binding; other panes may move this one.
                                currentIndex = Qt.binding(() => Math.max(0, dialog.choices.findIndex(
                                              (o) => o.key === (dialog.cameras[cell.index] || ""))));
                            }
                        }
                    }
                }
            }
        }

        RowLayout {
            spacing: 12
            ToggleSwitch {
                id: fullScreenSwitch
                accessibleName: fullScreenText.text
                onToggled: (on) => checked = on
            }
            Text {
                id: fullScreenText
                Layout.fillWidth: true
                text: qsTr("Start full screen (off: in a window; F11 switches)")
                color: Theme.text
                font.pixelSize: 13
            }
        }
        RowLayout {
            spacing: 12
            ToggleSwitch {
                id: autostartSwitch
                accessibleName: autostartText.text
                onToggled: (on) => checked = on
            }
            Text {
                id: autostartText
                Layout.fillWidth: true
                text: qsTr("Show when Reolink Client starts")
                color: Theme.text
                font.pixelSize: 13
            }
        }
        Text {
            Layout.fillWidth: true
            visible: dialog.errorText.length > 0
            text: dialog.errorText
            color: Theme.dangerText
            font.pixelSize: 13
            wrapMode: Text.WordWrap
        }
        RowLayout {
            spacing: 8
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Cancel"); onClicked: dialog.close() }
            ActionButton { id: saveButton; text: qsTr("Save"); primary: true; onClicked: dialog.save() }
        }
    }
}
