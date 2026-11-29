import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Progress window for a clip export. Closing it while the export runs only
// hides the window: the export carries on and the page's status line reports
// the result. When it finishes the saved file and its folder can be opened.
Dialog {
    id: dialog
    modal: true
    width: 460
    anchors.centerIn: Overlay.overlay
    closePolicy: Popup.CloseOnEscape

    // "running" | "done" | "failed"
    property string phase: "running"
    property real progress: 0      // 0..1
    property string summary: ""    // what is being saved, e.g. "Front Yard · 14:02–14:12 · HD"
    property string folder: ""     // where it goes
    property string filePath: ""   // the saved file, once done
    property string error: ""

    signal cancelRequested()

    function start(summaryText, folderPath) {
        phase = "running";
        progress = 0;
        summary = summaryText;
        folder = folderPath;
        filePath = "";
        error = "";
        open();
    }
    function finish(path) {
        phase = "done";
        progress = 1;
        filePath = path;
        var slash = path.lastIndexOf("/");
        if (slash > 0)
            folder = path.slice(0, slash);
    }
    function fail(message) {
        phase = "failed";
        error = message;
    }
    function fileUrl(p) { return "file://" + encodeURI(p); }

    title: phase === "running" ? qsTr("Exporting clip…")
         : phase === "done" ? qsTr("Clip saved")
         : qsTr("Export failed")

    background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.radius }
    header: Text {
        text: dialog.title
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
        TapHandler { onTapped: parent.clicked() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        Text {
            Layout.fillWidth: true
            text: dialog.summary
            visible: text.length > 0
            color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
        }

        // Progress bar with the percentage beside it.
        RowLayout {
            Layout.fillWidth: true
            visible: dialog.phase !== "failed"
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
            text: dialog.phase === "done"
                  ? qsTr("Saved to %1").arg(dialog.filePath)
                  : dialog.phase === "failed" ? dialog.error
                  : qsTr("Saving to %1. You can close this window; the export keeps going.")
                        .arg(dialog.folder)
            color: dialog.phase === "failed" ? Theme.danger : Theme.textMuted
            font.pixelSize: 12; wrapMode: Text.WrapAnywhere
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            spacing: 8
            DlgBtn {
                visible: dialog.phase === "running"
                label: qsTr("Cancel export")
                onClicked: dialog.cancelRequested()
            }
            Item { Layout.fillWidth: true }
            DlgBtn {
                visible: dialog.phase === "done"
                label: qsTr("Open folder")
                onClicked: Qt.openUrlExternally(dialog.fileUrl(dialog.folder))
            }
            DlgBtn {
                visible: dialog.phase === "done"
                label: qsTr("Open file")
                primary: true
                onClicked: Qt.openUrlExternally(dialog.fileUrl(dialog.filePath))
            }
            DlgBtn {
                label: qsTr("Close")
                onClicked: dialog.close()
            }
        }
    }
}
