import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Entry, hub list + confirm, progress, success and failure. "export": this
// hub is the source (its Administration page); "import": it is the target
// (offered right after it is added). The cloud-account lines (rebind, account
// email) belong to its cloud login and are left out.
AppDialog {
    id: dlg
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 560) - 80)
    height: Math.min(640, (Overlay.overlay ? Overlay.overlay.height : 640) - 60)
    closePolicy: page === "process" || page === "success" || busy ? Popup.NoAutoClose
                                                                  : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)

    property int deviceRow: -1
    property string deviceName: ""
    property string type: "export"
    readonly property bool exporting: type === "export"
    // entry | list | process | success | error
    property string page: "entry"
    property string listState: "loading"
    property var hubs: []                // [{hostId, name, model, error}]
    property var selected: -1            // hostId
    property bool busy: false
    property bool loseChime: false       // export: the hub has a paired chime
    property string toast: ""
    property string notice: "" // The dialogs
    property real progress: 0
    property string statusText: ""
    property var errorInfo: null         // {type, canRetry, from}
    property double animStart: 0

    readonly property string warningText: qsTr("Both Hubs need power and the same network. Until it's done, leave this app open and don't let the computer sleep. An interruption can lose data or damage a Hub.")
    readonly property var stepTexts: [qsTr("Preparing devices from source Hub (1/3)"),
                                      qsTr("Transferring devices to target Hub (2/3)"),
                                      qsTr("Applying device settings to target Hub (3/3)")]

    title: qsTr("Device Migration")
    header: Text {
        text: dlg.deviceName.length > 0 ? dlg.title + " — " + dlg.deviceName : dlg.title
        color: Theme.text; font.pixelSize: 14; font.bold: true
        elide: Text.ElideRight
        topPadding: 16; leftPadding: 16; rightPadding: 16
    }

    function openFor(row, name, kind) {
        deviceRow = row; deviceName = name || ""; type = kind === "import" ? "import" : "export";
        page = "entry"; listState = "loading"; hubs = []; selected = -1; busy = false;
        toast = ""; notice = ""; progress = 0; statusText = ""; errorInfo = null;
        open();
    }
    function loadList() {
        page = "list"; listState = "loading"; hubs = []; selected = -1; toast = "";
        Devices.dataMigrate(deviceRow, "candidates", { type: type });
    }
    function itemErrorText(key, code) {
        switch (key) {
        case "firmware": return qsTr("Cannot migrate: Firmware incompatible.");
        case "deviceExists": return qsTr("Not possible: devices are already paired to it.");
        case "lessThan": return qsTr("Not possible: this Hub takes fewer devices than the old one.");
        case "moreThan": return qsTr("Not possible: the new Hub takes fewer devices than this one.");
        case "wifi": return qsTr("Not possible: the Hubs are on different networks.");
        default: return qsTr("Migration error: %1.").arg(code);
        }
    }
    function markError(text) {
        const list = [];
        let left = 0;
        for (let i = 0; i < hubs.length; i++) {
            const h = Object.assign({}, hubs[i]);
            if (h.hostId === selected)
                h.error = text;
            if (!h.error)
                left++;
            list.push(h);
        }
        hubs = list;
        selected = -1;
        // ae: nothing left to pick.
        if (left === 0)
            notice = "unqualified";
    }
    function startProcess(from) {
        page = "process"; errorInfo = null; animStart = 0;
        progress = from === "import" ? 0.01 : 0;
        statusText = stepTexts[from === "import" ? 1 : 0];
        Devices.dataMigrate(deviceRow, "migrate", { type: type, otherHostId: selected, from: from });
    }
    function complete(success) {
        Devices.dataMigrate(deviceRow, "complete", { type: type, otherHostId: selected, success: success });
    }

    // P: after the import, 2% to 99% over two minutes.
    Timer {
        interval: 100; repeat: true
        running: dlg.page === "process" && dlg.animStart > 0
        onTriggered: dlg.progress = Math.min(0.02 + (Date.now() - dlg.animStart) / 120000 * 0.97, 0.99)
    }

    Connections {
        target: Devices
        function onDataMigrateProgress(row, stage, f) {
            if (!dlg.visible || row !== dlg.deviceRow || dlg.page !== "process")
                return;
            if (stage === "export") {
                dlg.progress = 0; dlg.statusText = dlg.stepTexts[0];
            } else if (stage === "exported") {
                dlg.progress = 0.01; dlg.statusText = dlg.stepTexts[1];
            } else if (stage === "imported") {
                dlg.progress = 0.02; dlg.statusText = dlg.stepTexts[2];
                dlg.animStart = Date.now();
            }
        }
        function onDataMigrateDone(row, action, r) {
            if (!dlg.visible || row !== dlg.deviceRow)
                return;
            if (action === "candidates") {
                dlg.loseChime = r.chime === true;
                dlg.listState = r.page || "noExistDevice";
                dlg.hubs = (r.hubs || []).map(function(h) { return Object.assign({ error: "" }, h); });
            } else if (action === "check") {
                dlg.busy = false;
                if (r.ok === true) {
                    dlg.startProcess("export");
                    return;
                }
                if (r.dialog === "hasDevice") {
                    dlg.notice = "hasDevice";
                    return;
                }
                dlg.toast = r.toast === "connectFailed" ? qsTr("Connection failed. Please try again.")
                          : r.toast === "unqualified" ? qsTr("This Hub can't hand over its devices.")
                          : r.error ? r.error : qsTr("Operation failed. Please try again.");
                if (r.itemError)
                    dlg.markError(dlg.itemErrorText(r.itemError, r.code));
            } else if (action === "migrate") {
                dlg.animStart = 0;
                if (r.phase === "success") {
                    dlg.progress = 1;
                    dlg.page = "success";
                } else if (r.phase === "exportError") {
                    dlg.errorInfo = { type: "exportError", canRetry: true, from: "export" };
                    dlg.page = "error";
                } else if (r.phase === "importError") {
                    dlg.errorInfo = { type: "importError", canRetry: true, from: "import" };
                    dlg.page = "error";
                } else {
                    dlg.errorInfo = { type: "failure", canRetry: false, from: "export" };
                    dlg.page = "error";
                }
            } else if (action === "complete" && dlg.page === "success") {
                dlg.busy = false;
                dlg.close();
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacing

        component Tip: Rectangle {
            id: tip
            property string body: ""
            Layout.fillWidth: true
            implicitHeight: tipCol.implicitHeight + 20
            radius: Theme.radius
            color: Qt.rgba(Theme.scopeNvr.r, Theme.scopeNvr.g, Theme.scopeNvr.b, 0.12)
            ColumnLayout {
                id: tipCol
                anchors.fill: parent; anchors.margins: 10
                spacing: 4
                Text { text: "⚠ " + qsTr("Important:"); color: Theme.scopeNvr; font.pixelSize: 13; font.bold: true }
                Text {
                    Layout.fillWidth: true
                    text: tip.body
                    color: Theme.text; font.pixelSize: 12; wrapMode: Text.WordWrap
                }
            }
        }

        // ---- entry --------------------------------------------------------
        ColumnLayout {
            visible: dlg.page === "entry"
            Layout.fillWidth: true
            spacing: Theme.spacing
            Text {
                Layout.fillWidth: true
                text: dlg.exporting
                      ? qsTr("Move this Hub's devices and settings to a new one in one go, without setting them up again.")
                      : qsTr("Move everything from your old Hub in one go, without pairing or setting it up again.")
                color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
            }
            Tip {
                body: dlg.exporting
                      ? qsTr("This Hub is erased afterward, including its settings and paired devices.")
                      : qsTr("The old Hub is erased afterward, including its settings and paired devices.")
            }
        }

        // ---- hub list -----------------------------------------------------
        Text {
            visible: dlg.page === "list" && dlg.listState === "loading"
            text: qsTr("Loading…Please wait...")
            color: Theme.textMuted; font.pixelSize: 13
        }
        RowLayout {
            visible: dlg.page === "list" && dlg.listState === "connectFailed"
            spacing: 8
            Text { text: qsTr("Connection failed. Please try again."); color: Theme.textMuted; font.pixelSize: 13 }
            Text {
                text: qsTr("Retry"); color: Theme.accent; font.pixelSize: 13
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: dlg.loadList() }
            }
        }
        Text {
            visible: dlg.page === "list" && (dlg.listState === "noExistChannelDevice" || dlg.listState === "noExistDevice")
            Layout.fillWidth: true
            text: dlg.listState === "noExistChannelDevice"
                  ? qsTr("This Hub has no devices, so there's nothing to move.")
                  : qsTr("No other Hub here can take the devices.")
            color: Theme.textMuted; font.pixelSize: 13; wrapMode: Text.WordWrap
        }
        ColumnLayout {
            visible: dlg.page === "list" && dlg.listState === "none"
            Layout.fillWidth: true
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: dlg.exporting ? qsTr("Which Hub are you moving to?")
                                    : qsTr("Which Hub are you moving away from?")
                color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
            }
            Repeater {
                model: dlg.hubs
                RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 6
                    AppRadio {
                        Layout.alignment: Qt.AlignTop
                        enabled: !modelData.error && !dlg.busy
                        checked: dlg.selected === modelData.hostId
                        onClicked: dlg.selected = modelData.hostId
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 8
                        spacing: 2
                        opacity: modelData.error ? 0.6 : 1
                        Text {
                            Layout.fillWidth: true
                            text: modelData.name + ((modelData.model || "").length > 0 ? "  ·  " + modelData.model : "")
                            color: Theme.text; font.pixelSize: 13; elide: Text.ElideRight
                            MouseArea {
                                anchors.fill: parent
                                enabled: !modelData.error && !dlg.busy
                                onClicked: dlg.selected = modelData.hostId
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: !!modelData.error
                            text: modelData.error || ""
                            color: Theme.danger; font.pixelSize: 11; wrapMode: Text.WordWrap
                        }
                    }
                }
            }
            Text {
                text: qsTr("Learn more about device migration")
                color: Theme.accent; font.pixelSize: 12
                MouseArea {
                    anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                    onClicked: Qt.openUrlExternally("https://support.reolink.com/hc/en-us/articles/55617656217113-Introduction-to-Reolink-Home-Hub-Device-Migration-Feature/")
                }
            }
        }
        Text {
            visible: dlg.page === "list" && dlg.toast.length > 0
            Layout.fillWidth: true
            text: dlg.toast
            color: Theme.danger; font.pixelSize: 12; wrapMode: Text.WordWrap
        }

        // ---- progress -----------------------------------------------------
        ColumnLayout {
            visible: dlg.page === "process"
            Layout.fillWidth: true
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                ProgressBar {
                    id: bar
                    Layout.fillWidth: true
                    from: 0; to: 1; value: dlg.progress
                    background: Rectangle { implicitHeight: 6; radius: 3; color: Theme.surfaceAlt }
                    contentItem: Item {
                        implicitHeight: 6
                        Rectangle { width: bar.visualPosition * parent.width; height: parent.height; radius: 3; color: Theme.accent }
                    }
                }
                Text { text: (100 * dlg.progress).toFixed(0) + "%"; color: Theme.text; font.pixelSize: 13 }
            }
            Text {
                Layout.fillWidth: true
                text: dlg.statusText
                color: Theme.text; font.pixelSize: 15; wrapMode: Text.WordWrap
            }
        }

        // ---- success / failure --------------------------------------------
        Text {
            visible: dlg.page === "success"
            Layout.fillWidth: true
            text: "✓ " + qsTr("Migration Completed Successfully")
            color: Theme.text; font.pixelSize: 15; font.bold: true; wrapMode: Text.WordWrap
        }
        Text {
            visible: dlg.page === "error"
            Layout.fillWidth: true
            text: !dlg.errorInfo ? ""
                : dlg.errorInfo.type === "exportError" ? qsTr("The old Hub's devices couldn't be made ready to move.")
                : dlg.errorInfo.type === "importError" ? qsTr("The devices couldn't be moved to the new Hub.")
                : qsTr("Device Migration Failed")
            color: Theme.danger; font.pixelSize: 15; font.bold: true; wrapMode: Text.WordWrap
        }
        Tip {
            visible: dlg.page === "process" || dlg.page === "error"
            body: dlg.warningText
        }

        Item { Layout.fillHeight: true }

        // ---- actions ----
        ActionButton {
            Layout.fillWidth: true
            visible: dlg.page === "entry"
            primary: true
            text: qsTr("Get Started")
            onClicked: dlg.loadList()
        }
        ActionButton {
            Layout.fillWidth: true
            visible: dlg.page === "list" && dlg.listState === "none"
            primary: true
            enabled: dlg.selected !== -1 && !dlg.busy
            text: dlg.busy ? qsTr("Loading…Please wait...") : qsTr("Start migration")
            onClicked: confirm.open()
        }
        ActionButton {
            Layout.fillWidth: true
            visible: dlg.page === "error"
            primary: true
            text: dlg.errorInfo && dlg.errorInfo.canRetry ? qsTr("Retry") : qsTr("Got It")
            onClicked: {
                dlg.complete(false);
                if (dlg.errorInfo && dlg.errorInfo.canRetry)
                    dlg.startProcess(dlg.errorInfo.from);
                else if (dlg.exporting)
                    dlg.loadList();
                else
                    dlg.close();
            }
        }
        ActionButton {
            Layout.fillWidth: true
            visible: dlg.page === "error" && dlg.errorInfo !== null && dlg.errorInfo.canRetry
            text: qsTr("Back")
            onClicked: { dlg.complete(false); dlg.loadList(); }
        }
        ActionButton {
            Layout.fillWidth: true
            visible: dlg.page === "success"
            primary: true
            enabled: !dlg.busy
            text: qsTr("Done")
            onClicked: { dlg.busy = true; dlg.complete(true); }
        }
        ActionButton {
            Layout.fillWidth: true
            visible: dlg.page === "entry" || dlg.page === "list"
            text: dlg.exporting ? qsTr("Close") : (dlg.page === "entry" ? qsTr("Skip for Now") : qsTr("Skip"))
            enabled: !dlg.busy
            onClicked: dlg.close()
        }
    }

    // ne: what the migration will and won't do.
    AppDialog {
        id: confirm
        anchors.centerIn: parent
        width: Math.min(460, dlg.width - 40)
        title: qsTr("Device Migration")
        contentItem: ColumnLayout {
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: qsTr("Please confirm that this migration will:")
                color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
            }
            Repeater {
                model: [qsTr("Erase the old Hub, with all its settings and devices."),
                        dlg.exporting && !dlg.loseChime ? "" : qsTr("Disconnect the Reolink Chime from both Hubs."),
                        qsTr("End the cloud and smart home links of its devices.")].filter(function(s) { return s.length > 0; })
                Text {
                    required property string modelData
                    Layout.fillWidth: true
                    text: "•  " + modelData
                    color: Theme.text; font.pixelSize: 12; wrapMode: Text.WordWrap
                }
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("The following will NOT be affected:")
                color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
            }
            Text {
                Layout.fillWidth: true
                text: "•  " + qsTr("Recordings on the Hub's own storage.")
                color: Theme.text; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 8
                spacing: 8
                ActionButton { Layout.fillWidth: true; text: qsTr("Cancel"); onClicked: confirm.close() }
                ActionButton {
                    Layout.fillWidth: true
                    primary: true
                    text: qsTr("Start migration")
                    onClicked: {
                        confirm.close();
                        dlg.busy = true; dlg.toast = "";
                        Devices.dataMigrate(dlg.deviceRow, "check", { type: dlg.type, otherHostId: dlg.selected });
                    }
                }
            }
        }
    }

    // the target already has cameras / nothing left to pick.
    AppDialog {
        defaultButton: defaultBtn
        visible: dlg.notice.length > 0
        anchors.centerIn: parent
        width: Math.min(420, dlg.width - 40)
        closePolicy: Popup.NoAutoClose
        keyCloses: true
        closeAction: () => defaultBtn.clicked()
        contentItem: ColumnLayout {
            spacing: 12
            Text {
                Layout.fillWidth: true
                text: dlg.notice === "hasDevice"
                      ? qsTr("The new Hub must be empty, but it already has devices.")
                      : qsTr("This Hub can't hand over its devices, and there is no other Hub that can.")
                color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
            }
            ActionButton {
                id: defaultBtn
                Layout.fillWidth: true
                primary: true
                text: qsTr("Got It")
                onClicked: { dlg.notice = ""; dlg.close(); }
            }
        }
    }
}
