import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Cancel asks first; on failure Exit or Retry; on success the picture is
// saved.
AppDialog {
    id: dialog
    width: 460
    closePolicy: phase === "running" || phase === "confirm" ? Popup.NoAutoClose : Popup.CloseOnEscape

    // "intro" | "running" | "confirm" | "done" | "failed"
    property string phase: "intro"
    property bool timestamps: true
    property real progress: 0
    property string summary: ""
    property string filePath: ""

    signal generateRequested(bool timestamps)
    signal cancelRequested()
    signal exitRequested()

    function ask(summaryText) {
        phase = "intro";
        timestamps = true;
        summary = summaryText;
        filePath = "";
        progress = 0;
        open();
    }
    function running() { phase = "running"; progress = 0; }
    function finish(path) { phase = "done"; progress = 1; filePath = path; }
    function fail() { if (phase === "running" || phase === "confirm") phase = "failed"; }
    function fileUrl(p) { return "file://" + encodeURI(p); }

    header: Text {
        text: dialog.phase === "intro" ? qsTr("Motion Track")
            : dialog.phase === "done" ? qsTr("Motion Track")
            : qsTr("Generating motion track")
        color: Theme.text; font.pixelSize: 14; font.bold: true
        wrapMode: Text.WordWrap
        topPadding: 16; leftPadding: 16; rightPadding: 16
    }

    component DlgBtn: Rectangle {
        property string label: ""
        property bool primary: false
        signal clicked()
        implicitWidth: btnTxt.implicitWidth + 24; implicitHeight: 32; radius: Theme.radius
        color: primary ? (btnHover.hovered ? Qt.lighter(Theme.accent, 1.1) : Theme.accent)
                       : (btnHover.hovered ? Theme.surfaceAlt : "transparent")
        border.color: primary ? Theme.accent : Theme.border
        Text { id: btnTxt; anchors.centerIn: parent; text: parent.label
               color: parent.primary ? "white" : Theme.text; font.pixelSize: 12 }
        HoverHandler { id: btnHover }
        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: parent.clicked() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        Text {
            Layout.fillWidth: true
            text: dialog.summary
            visible: text.length > 0 && dialog.phase === "intro"
            color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
        }
        Text {
            Layout.fillWidth: true
            visible: dialog.phase === "intro"
            text: qsTr("One picture that shows the path of a person, vehicle or animal in this recording.")
            color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            visible: dialog.phase === "intro"
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text { text: qsTr("Motion Timestamp"); color: Theme.text; font.pixelSize: 13 }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Show when the target was at each spot.")
                    color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
                }
            }
            ToggleSwitch {
                checked: dialog.timestamps
                accessibleName: qsTr("Motion Timestamp")
                onToggled: (on) => dialog.timestamps = on
            }
        }

        Text {
            Layout.fillWidth: true
            visible: dialog.phase === "running" || dialog.phase === "confirm"
            text: qsTr("The recording is being searched. This can take a while.")
            color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
        }
        RowLayout {
            Layout.fillWidth: true
            visible: dialog.phase === "running" || dialog.phase === "confirm"
            spacing: 10
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 8
                radius: 4
                color: Theme.surfaceAlt
                border.color: Theme.border
                Rectangle {
                    width: parent.width * Math.max(0, Math.min(1, dialog.progress))
                    height: parent.height
                    radius: 4
                    color: Theme.accent
                    Behavior on width { NumberAnimation { duration: 200 } }
                }
            }
            Text {
                text: Math.round(dialog.progress * 100) + "%"
                color: Theme.textMuted; font.pixelSize: 12
                Layout.preferredWidth: 36
                horizontalAlignment: Text.AlignRight
            }
        }
        Text {
            Layout.fillWidth: true
            visible: dialog.phase === "confirm"
            text: qsTr("The part made so far will be lost. Cancel anyway?")
            color: Theme.dangerText; font.pixelSize: 12; wrapMode: Text.WordWrap
        }
        Text {
            Layout.fillWidth: true
            visible: dialog.phase === "done"
            text: qsTr("The motion track picture is ready. It's in your saved files.")
            color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
        }
        Text {
            Layout.fillWidth: true
            visible: dialog.phase === "done" && dialog.filePath !== ""
            text: dialog.filePath
            color: Theme.textMuted; font.pixelSize: 11; wrapMode: Text.WrapAnywhere
        }
        Text {
            Layout.fillWidth: true
            visible: dialog.phase === "failed"
            text: qsTr("The picture couldn't be made. Try once more.")
            color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 4
            spacing: 8
            Item { Layout.fillWidth: true }
            DlgBtn {
                visible: dialog.phase === "intro"
                label: qsTr("Close")
                onClicked: dialog.close()
            }
            DlgBtn {
                visible: dialog.phase === "intro"
                primary: true
                label: qsTr("Generate")
                onClicked: dialog.generateRequested(dialog.timestamps)
            }
            DlgBtn {
                visible: dialog.phase === "running"
                label: qsTr("Cancel")
                onClicked: dialog.phase = "confirm"
            }
            DlgBtn {
                visible: dialog.phase === "confirm"
                label: qsTr("Cancel")
                onClicked: dialog.phase = "running"
            }
            DlgBtn {
                visible: dialog.phase === "confirm"
                primary: true
                label: qsTr("OK")
                onClicked: { dialog.cancelRequested(); dialog.close(); }
            }
            DlgBtn {
                visible: dialog.phase === "done" && dialog.filePath !== ""
                label: qsTr("Open image")
                onClicked: Qt.openUrlExternally(dialog.fileUrl(dialog.filePath))
            }
            DlgBtn {
                visible: dialog.phase === "done"
                primary: true
                label: qsTr("Got It")
                onClicked: dialog.close()
            }
            DlgBtn {
                visible: dialog.phase === "failed"
                label: qsTr("Exit")
                onClicked: { dialog.exitRequested(); dialog.close(); }
            }
            DlgBtn {
                visible: dialog.phase === "failed"
                primary: true
                label: qsTr("Retry")
                onClicked: dialog.generateRequested(dialog.timestamps)
            }
        }
    }
}
