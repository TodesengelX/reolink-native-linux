import QtQuick
import QtQuick.Layouts
import ReolinkApp

// No disk, or none formatted. Hub: the "pro" text when the storage range
// lists hardDisk, else the microSD one, naming the model when the summary is
// structured, else "Home Hub"; NVR: the "pro" text when the range lists
// sdCard, else the drive one naming "NVR". (The hub's picture of the card
// slot is a cloud asset: not shown.)
Item {
    id: page
    required property var dlg
    readonly property string pageTitle: qsTr("Smart Security Summary")
    readonly property var types: dlg.storageTypes

    function proText(name) {
        return qsTr("Turn %1 off, then:\n1. See if the hard drive or microSD card sits properly in its slot.\n2. See if it still works, for example in a computer.").arg(name);
    }
    readonly property string desc: {
        if (dlg.host.hub) {
            var name = dlg.structured && dlg.host.model ? dlg.host.model : qsTr("Home Hub");
            return types.indexOf("hardDisk") >= 0 ? proText(name)
                 : qsTr("Turn %1 off, then:\n1. See if the microSD card sits properly in its slot.\n2. See if the card still works, for example in a computer.").arg(name);
        }
        return types.indexOf("sdCard") >= 0 ? proText(qsTr("NVR"))
             : qsTr("Turn %1 off, then:\n1. See if the hard drive is seated and its cables are tight.\n2. See if the drive still works, for example in a computer.").arg(qsTr("NVR"));
    }

    ColumnLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        spacing: 12
        Text { Layout.fillWidth: true; text: qsTr("Storage medium is abnormal."); color: Theme.text
               font.pixelSize: 16; font.bold: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap }
        Text { Layout.fillWidth: true; text: page.desc; color: Theme.textSoft; font.pixelSize: 13; wrapMode: Text.WordWrap }
    }
}
