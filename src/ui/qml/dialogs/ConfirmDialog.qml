import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A themed confirmation sheet for destructive actions. The caller sets the text
// and a `payload`, opens it, and handles `confirmed(payload)`.
// Keyboard: a destructive confirm opens with focus on Cancel, so Return can't
// delete by accident (Tab or → moves to the action); a notice or a calm
// confirm opens on OK and Return presses it. Escape cancels.
AppDialog {
    id: dialog
    width: 420

    property string message: ""
    property string detail: ""
    property string confirmLabel: qsTr("Confirm")
    property string cancelLabel: qsTr("Cancel")
    property var payload: null
    // A notice: one plain OK button, no Cancel.
    property bool notice: false
    // A plain (not destructive) confirmation: Cancel stays, OK in accent.
    property bool calm: false

    signal confirmed(var payload)
    // Closed any other way: Cancel, Escape or a click outside.
    signal canceled(var payload)
    property bool wasConfirmed: false
    onClosed: {
        cancelLabel = qsTr("Cancel");
        if (!wasConfirmed)
            canceled(payload);
        wasConfirmed = false;
    }

    title: qsTr("Are you sure?")
    initialFocus: notice || calm ? okBtn : cancelBtn
    defaultButton: notice || calm ? okBtn : null

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing
        Text {
            Layout.fillWidth: true
            text: dialog.message
            color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
            linkColor: Theme.accent
            onLinkActivated: (link) => Qt.openUrlExternally(link)
        }
        Text {
            Layout.fillWidth: true
            visible: dialog.detail.length > 0
            text: dialog.detail
            color: Theme.danger; font.pixelSize: 12; wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            spacing: Theme.spacing
            Item { Layout.fillWidth: true }
            ActionButton {
                id: cancelBtn
                visible: !dialog.notice
                text: dialog.cancelLabel
                KeyNavigation.right: okBtn
                onClicked: dialog.close()
            }
            ActionButton {
                id: okBtn
                text: dialog.confirmLabel
                danger: !dialog.notice && !dialog.calm
                primary: dialog.notice || dialog.calm
                KeyNavigation.left: cancelBtn
                onClicked: { dialog.wasConfirmed = true; dialog.confirmed(dialog.payload); dialog.close(); }
            }
        }
    }
}
