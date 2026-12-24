import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Device Diagnostics: the device's log files of the last 8 days, newest
// first, each opened as text. "Open Folder" shows the exported files.
AppDialog {
    id: dlg
    width: Math.min(820, (Overlay.overlay ? Overlay.overlay.width : 820) - 80)
    height: Math.min(680, (Overlay.overlay ? Overlay.overlay.height : 680) - 60)

    property int deviceRow: -1
    property int channel: -1
    property var fileTypeRange: []
    property bool loading: false
    property var files: []
    property string dir: ""
    property string errorText: ""
    property bool cached: false
    property string viewing: ""      // the open file's name; "" = the list
    property string viewText: ""

    title: qsTr("Device Diagnostics")
    header: Text {
        text: dlg.viewing.length > 0 ? dlg.viewing : dlg.title
        color: Theme.text; font.pixelSize: 14; font.bold: true
        elide: Text.ElideMiddle
        topPadding: 16; leftPadding: 16; rightPadding: 16
    }

    function openFor(row, ch, types) {
        deviceRow = row; channel = ch; fileTypeRange = types || [];
        files = []; dir = ""; errorText = ""; cached = false; viewing = ""; viewText = "";
        loading = true;
        open();
        Devices.deviceLogs(row, "fetch", { "channel": ch, "fileTypeRange": fileTypeRange });
    }

    // The date in "@yyyyMMdd[HHmmss]" or "runtime.yyyyMMdd-", padded to
    // 14 digits; dated files first, newest first, then the rest in the
    // device's order.
    function fileDate(name) {
        var m = /@(\d{8}(?:\d{6})?)/.exec(name) || /runtime\.(\d{8})-/.exec(name);
        return m ? (m[1] + "000000").slice(0, 14) : null;
    }
    function sorted(list) {
        var items = list.map(function(f, i) { return { "f": f, "i": i, "d": dlg.fileDate(f.filename) }; });
        items.sort(function(a, b) {
            if (a.d && b.d && a.d !== b.d) return b.d.localeCompare(a.d);
            if (a.d && !b.d) return -1;
            if (!a.d && b.d) return 1;
            return a.i - b.i;
        });
        return items.map(function(x) { return x.f; });
    }

    Connections {
        target: Devices
        function onDeviceLogsDone(row, action, r) {
            if (row !== dlg.deviceRow)
                return;
            if (action === "fetch") {
                dlg.loading = false;
                dlg.files = dlg.sorted(r.files || []);
                dlg.dir = r.dir || "";
                dlg.errorText = r.error || "";
                dlg.cached = r.cached === true;
            } else if (action === "read" && r.path) {
                dlg.viewText = r.error ? r.error : (r.text || "");
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10
        Text {
            visible: dlg.loading
            text: qsTr("Processing…")
            color: Theme.textMuted; font.pixelSize: 13
        }
        Text {
            visible: !dlg.loading && dlg.errorText.length > 0 && dlg.viewing.length === 0
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.dangerText; font.pixelSize: 12
            text: (dlg.cached ? qsTr("Couldn't refresh the logs; showing the last copies.") + " " : "") + dlg.errorText
        }
        Text {
            visible: !dlg.loading && dlg.files.length === 0 && dlg.viewing.length === 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: Theme.textMuted; font.pixelSize: 13
            text: qsTr("There is nothing to show yet")
        }
        ListView {
            visible: dlg.viewing.length === 0 && dlg.files.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: dlg.files
            ScrollBar.vertical: ScrollBar {}
            delegate: ItemDelegate {
                required property var modelData
                width: ListView.view.width
                contentItem: Text { text: modelData.filename; color: Theme.text; font.pixelSize: 13; elide: Text.ElideMiddle }
                onClicked: {
                    dlg.viewing = modelData.filename;
                    dlg.viewText = qsTr("Processing…");
                    Devices.deviceLogs(dlg.deviceRow, "read", { "path": modelData.path });
                }
            }
        }
        ScrollView {
            visible: dlg.viewing.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            TextArea {
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.NoWrap
                text: dlg.viewText
                color: Theme.text
                font.family: "monospace"
                font.pixelSize: 12
                background: Rectangle { color: Theme.surfaceAlt; radius: Theme.radius }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            ActionButton { visible: dlg.viewing.length > 0; text: qsTr("Back"); onClicked: dlg.viewing = "" }
            ActionButton {
                visible: dlg.dir.length > 0 && dlg.files.length > 0
                text: qsTr("Open Folder")
                onClicked: Qt.openUrlExternally("file://" + dlg.dir)
            }
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Close"); onClicked: dlg.close() }
        }
    }
}
