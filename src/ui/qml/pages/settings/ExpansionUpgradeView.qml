import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// "noneed" means done (Continue), three failed polls in a row or a missing
// state mean the camera dropped ("Connection lost.", Continue). state0 = the
// first upgradeStateList item. errorOnly: open on the connection-lost page
// (the pairing flow's failed version check).
ColumnLayout {
    id: up
    property var state0: null
    property bool active: false
    property bool errorOnly: false
    signal finished()
    signal failed()

    property var cur: state0
    property int failures: 0
    property string page_: "progress" // progress | complete | error
    spacing: 8

    onState0Changed: { cur = state0; failures = 0; page_ = errorOnly ? "error" : (state0 ? "progress" : "error"); }
    onErrorOnlyChanged: if (errorOnly) page_ = "error"

    Timer {
        interval: 1000
        repeat: true
        running: up.active && up.page_ === "progress"
        onTriggered: Devices.expansionDevice(page.deviceRow, "upgradeState")
    }
    Connections {
        target: Devices
        enabled: up.active && up.page_ === "progress"
        function onExpansionDeviceDone(row, action, r) {
            if (row !== page.deviceRow || action !== "upgradeState") return;
            var l = r.upgradeStateList || [];
            if (r.error || l.length === 0) {
                up.failures += 1;
                if (up.failures >= 3) up.page_ = "error";
                return;
            }
            up.failures = 0;
            up.cur = l[0];
            if (l[0].state === "noneed") up.page_ = "complete";
        }
    }

    Text {
        Layout.fillWidth: true
        text: up.page_ === "complete" ? qsTr("Done")
              : up.page_ === "error" ? qsTr("Connection lost.") : qsTr("Upgrading...")
        color: Theme.text; font.pixelSize: 15; font.bold: true
        horizontalAlignment: Text.AlignHCenter
    }
    Text {
        Layout.fillWidth: true
        visible: up.cur !== null && up.cur.modelName
        text: up.cur ? up.cur.modelName : ""
        color: Theme.textMuted; font.pixelSize: 12
        horizontalAlignment: Text.AlignHCenter
    }
    Text {
        Layout.fillWidth: true
        visible: up.page_ !== "complete"
        // the kit's own name for the dongle, else the device's.
        text: up.page_ === "error"
              ? qsTr("Don't cut the power until the update is done.")
              : qsTr("The %1 needs an update.\nIt takes 2 to 3 minutes.\nDon't cut the power until it's done.")
                    .arg(up.cur && up.cur.deviceType === "dongle" ? qsTr("Expansion Devices") : (up.cur ? up.cur.deviceName : ""))
        color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
        horizontalAlignment: Text.AlignHCenter
    }
    BusyIndicator {
        Layout.alignment: Qt.AlignHCenter
        visible: up.page_ === "progress"
        running: visible
    }
    ActionButton {
        Layout.alignment: Qt.AlignHCenter
        visible: up.page_ !== "progress"
        primary: true
        text: qsTr("Continue")
        onClicked: up.page_ === "complete" ? up.finished() : up.failed()
    }
}
