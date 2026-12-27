import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Window
import ReolinkApp
import ReolinkApp.Core

// The app's log in its own window (Settings → This PC → General, issue #63),
// so it can sit beside the app while a problem is reproduced. Shows the lines
// kept in memory and follows new ones; passwords are already removed.
Window {
    id: win
    width: 960
    height: 560
    minimumWidth: 480
    minimumHeight: 240
    color: Theme.window
    title: qsTr("Log — Reolink Client")

    // Theme colours for any stock control that isn't one of ours, so it is
    // never drawn in the Basic style's light palette.
    palette {
        window: Theme.surface; windowText: Theme.text
        base: Theme.surfaceAlt; alternateBase: Theme.surface; text: Theme.text
        button: Theme.surfaceAlt; buttonText: Theme.text
        light: Theme.navActive; midlight: Theme.border; mid: Theme.border
        dark: Theme.accentDim; shadow: Theme.paneBackground
        highlight: Theme.accent; highlightedText: Theme.text; brightText: Theme.text
        placeholderText: Theme.textMuted; toolTipBase: Theme.surfaceAlt; toolTipText: Theme.text
        link: Theme.accent
        disabled.text: Theme.textMuted; disabled.windowText: Theme.textMuted
        disabled.buttonText: Theme.textMuted
    }

    property string status: ""

    Shortcut { sequences: [StandardKey.Close]; enabled: App.focusWindow === win; onActivated: win.close() }

    // Lines past this are dropped from the view and reloaded from the store,
    // which keeps only its last 5,000 anyway.
    readonly property int maxViewLines: 6000

    function reload() {
        area.text = Logs.text();
        follow();
    }
    // Stay at the bottom unless the user has scrolled up to read.
    property bool atBottom: true
    function follow() {
        if (win.atBottom)
            Qt.callLater(() => { flick.contentY = Math.max(0, flick.contentHeight - flick.height); });
    }

    Component.onCompleted: reload()
    onVisibleChanged: if (visible) reload()

    Connections {
        target: Logs
        function onLinesAdded(lines) {
            if (!win.visible)
                return;
            if (area.lineCount > win.maxViewLines) {
                win.reload();
                return;
            }
            area.append(lines);
            win.follow();
        }
        function onCleared() { area.text = ""; }
    }

    Timer { id: statusTimer; interval: 2500; onTriggered: win.status = "" }
    function flash(text) { win.status = text; statusTimer.restart(); }

    FileDialog {
        id: saveDialog
        title: qsTr("Save log")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "txt"
        nameFilters: [qsTr("Text files (*.txt *.log)")]
        onAccepted: win.flash(Logs.saveTo(selectedFile) ? qsTr("Saved") : qsTr("Couldn't save the log"))
    }

    component LogButton: Rectangle {
        id: tb
        property string text: ""
        signal clicked()
        implicitWidth: tbText.implicitWidth + 24
        implicitHeight: 30
        radius: 6
        color: tbHover.hovered ? Theme.navActive : Theme.surfaceAlt
        border.color: tb.activeFocus ? Theme.accent : Theme.border
        activeFocusOnTab: true
        Accessible.role: Accessible.Button
        Accessible.name: text
        Accessible.onPressAction: clicked()
        Text { id: tbText; anchors.centerIn: parent; text: tb.text; color: Theme.text; font.pixelSize: 13 }
        HoverHandler { id: tbHover; cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: tb.clicked() }
        Keys.onReturnPressed: clicked()
        Keys.onSpacePressed: clicked()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            LogButton { text: qsTr("Copy all"); onClicked: { Logs.copyAll(); win.flash(qsTr("Copied")); } }
            LogButton { text: qsTr("Save…"); onClicked: saveDialog.open() }
            LogButton { text: qsTr("Clear"); onClicked: Logs.clear() }
            LogButton { text: qsTr("Open folder"); visible: Logs.logDir.length > 0
                         onClicked: Logs.openFolder() }
            Text {
                Layout.fillWidth: true
                text: win.status
                color: Theme.textMuted
                font.pixelSize: 12
                elide: Text.ElideRight
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Theme.radius
            color: Theme.paneBackground
            border.color: Theme.border

            Flickable {
                id: flick
                anchors.fill: parent
                anchors.margins: 1
                clip: true
                contentWidth: width
                contentHeight: area.implicitHeight
                boundsBehavior: Flickable.StopAtBounds
                onContentYChanged: win.atBottom = contentY >= contentHeight - height - 4
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                TextArea {
                    id: area
                    width: flick.width
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.WrapAnywhere
                    textFormat: TextEdit.PlainText
                    font.family: "monospace"
                    font.pixelSize: 12
                    color: Theme.textSoft
                    selectionColor: Theme.accentDim
                    selectedTextColor: Theme.text
                    padding: 10
                    background: null
                    placeholderText: qsTr("Nothing logged yet.")
                    placeholderTextColor: Theme.textMuted
                }
            }
        }
    }
}
