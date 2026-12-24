import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Pairing a large-battery camera with its battery: the battery ID, checked
// (the range's length and white list, else "invalid ID"), is written as
// largeBatteryInfo.address (450); then the battery pack info and the battery
// info are read again. A failed write: "Operation failed. Please try again.".
// The ID is typed in.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    form: true
    width: Math.min(460, (Overlay.overlay ? Overlay.overlay.width : 460) - 80)

    property int row: -1
    property var range: ({})
    property bool busy: false
    property string note: ""

    title: qsTr("Pair")

    function start() {
        uid.text = "";
        note = "";
        busy = false;
        open();
        uid.forceActiveFocus();
    }
    function valid(v) {
        var min = range.addressMin, max = range.addressMax, wl = range.addressWhiteList;
        if (min === undefined || max === undefined || wl === undefined) return false;
        if (v.length < min || v.length > max) return false;
        for (var i = 0; i < v.length; i++)
            if (wl.indexOf(v[i]) < 0) return false;
        return true;
    }
    function submit() {
        var v = uid.text;
        if (!v.trim().length || busy) return;
        if (!valid(v)) { note = qsTr("invalid ID"); return; }
        note = "";
        busy = true;
        Devices.writeFeature(row, "largeBatteryInfo", { "address": v });
    }

    Connections {
        target: Devices
        function onSettingApplied(r, command, ok, err) {
            if (r !== dlg.row || command !== "feature:largeBatteryInfo" || !dlg.busy) return;
            dlg.busy = false;
            if (!ok) { dlg.note = qsTr("Operation failed. Please try again."); return; }
            Devices.fetchFeature(dlg.row, "largeBatteryInfo");
            Devices.fetchFeature(dlg.row, "batteryInfo");
            dlg.close();
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10
        Text {
            Layout.fillWidth: true
            text: qsTr("Type in the battery ID.")
            color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
        }
        AppTextField {
            id: uid
            Layout.fillWidth: true
            horizontalAlignment: TextInput.AlignHCenter
            placeholderText: qsTr("Type here...")
            enabled: !dlg.busy
            onTextEdited: dlg.note = ""
            onAccepted: dlg.submit()
        }
        Text {
            visible: dlg.note.length > 0
            Layout.fillWidth: true
            text: dlg.note
            color: Theme.danger; font.pixelSize: 12; wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            ActionButton { text: qsTr("Cancel"); enabled: !dlg.busy; onClicked: dlg.close() }
            Item { Layout.fillWidth: true }
            ActionButton {
                id: defaultBtn
                primary: true
                text: dlg.busy ? qsTr("Pairing…") : qsTr("Pair")
                enabled: !dlg.busy && uid.text.trim().length > 0
                onClicked: dlg.submit()
            }
        }
    }
}
