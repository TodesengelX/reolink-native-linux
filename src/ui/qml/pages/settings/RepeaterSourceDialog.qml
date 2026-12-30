import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A repeater's Wi-Fi signal source.
// - The name field with a list toggle: the first open reads the scan list
//   (wire 116 with scanAp), later ones just show it; a retry button re-reads.
//   A row shows the name, the band, a lock when encrypted and the signal
//   level; picking one fills the name and band. Typing a name sets the band
//   to unknown.
// The device is then closed, re-opened after 30 s for up to 100 s and asked
// for the Wi-Fi test result (feature rptWifiTestRet, wire 553); success jumps
// to its home page, a failure shows "Wi-Fi connection failed." Here each read
// opens its own session, so the result is asked every 3 s until 100 s have
// passed (we call that a failure). The page validates nothing before saving.
AppDialog {
    id: dlg
    defaultButton: defaultBtn
    width: 480
    closePolicy: dlg.busy ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property var cfg: null           // the expandWifi value
    property string ssid: ""
    property string key: ""
    property string freq: "unknown"
    property bool listOpen: false
    property string scanState: "HIDE"  // HIDE / LOADING / SUCCESS / FAILED
    property var networks: []
    // "" / "saving" / "waiting" / "checking" / "done" / "failed"
    property string step: ""
    readonly property bool busy: step === "saving" || step === "waiting" || step === "checking"
    property double checkStart: 0
    signal finished(bool ok)

    title: qsTr("Signal Source")

    function openFor(value) {
        dlg.cfg = value;
        dlg.ssid = "";
        dlg.key = "";
        dlg.freq = "unknown";
        dlg.listOpen = false;
        dlg.scanState = "HIDE";
        dlg.networks = [];
        dlg.step = "";
        open();
    }
    function scan() {
        dlg.listOpen = true;
        dlg.scanState = "LOADING";
        Devices.fetchFeature(page.deviceRow, "rptWifiScan");
    }
    // $: the toggle.
    function toggleList() {
        if (dlg.scanState === "LOADING")
            return;
        if (dlg.listOpen)
            dlg.listOpen = false;
        else if (dlg.scanState === "SUCCESS")
            dlg.listOpen = true;
        else
            dlg.scan();
    }
    function save() {
        var v = JSON.parse(JSON.stringify(dlg.cfg));
        v.wifiIn = Object.assign({}, v.wifiIn || {}, { ssid: dlg.ssid, key: dlg.key, freq: dlg.freq });
        v.mode = "repeater";
        dlg.step = "saving";
        Devices.writeFeature(page.deviceRow, "expandWifiSet", v);
    }
    function check() {
        dlg.step = "checking";
        Devices.fetchFeature(page.deviceRow, "rptWifiTestRet");
    }
    function freqTitle(f) { return f === "2.4g" ? qsTr("2.4G") : f === "5g" ? qsTr("5G") : ""; }
    function signalBars(level) { return "▂▄▆█".slice(0, Math.max(1, Math.min(4, level || 1))); }

    Timer { id: waitTimer; interval: 30000; onTriggered: { dlg.checkStart = Date.now(); dlg.check(); } }
    Timer { id: retryTimer; interval: 3000; onTriggered: dlg.check() }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:expandWifiSet" || dlg.step !== "saving")
                return;
            if (!ok) {
                dlg.step = "failed";
                return;
            }
            dlg.step = "waiting";
            waitTimer.restart();
        }
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.deviceRow)
                return;
            if (name === "rptWifiScan" && dlg.scanState === "LOADING") {
                dlg.networks = supported && value && value.wifiList ? value.wifiList : [];
                dlg.scanState = supported && value ? "SUCCESS" : "FAILED";
            } else if (name === "rptWifiTestRet" && dlg.step === "checking") {
                if (supported && value && value.ok === true) {
                    dlg.step = "done";
                    dlg.finished(true);
                } else if (Date.now() - dlg.checkStart < 100000) {
                    retryTimer.restart();
                } else {
                    dlg.step = "failed";
                }
            }
        }
    }

    component Field: AppTextField {
        Layout.fillWidth: true
    }
    component Note: Text {
        Layout.fillWidth: true
        color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
    }

    contentItem: ColumnLayout {
        spacing: 8

        Note {
            visible: dlg.step === ""
            text: qsTr("Which Wi-Fi should be extended? Both 2.4GHz and 5GHz work.")
        }
        RowLayout {
            visible: dlg.step === ""
            Layout.fillWidth: true
            Field {
                placeholderText: qsTr("Wi-Fi Name")
                text: dlg.ssid
                onTextEdited: { dlg.ssid = text; dlg.freq = "unknown"; }
            }
            Text { visible: dlg.freq !== "unknown"; text: dlg.freqTitle(dlg.freq); color: Theme.textMuted; font.pixelSize: 12 }
            ActionButton {
                visible: dlg.scanState === "SUCCESS" || dlg.scanState === "FAILED"
                text: qsTr("Refresh")
                onClicked: dlg.scan()
            }
            ActionButton {
                text: dlg.listOpen ? qsTr("Hide list") : qsTr("Choose")
                enabled: dlg.scanState !== "LOADING"
                onClicked: dlg.toggleList()
            }
        }
        Note { visible: dlg.step === "" && dlg.listOpen && dlg.scanState === "LOADING"; text: qsTr("Searching...") }
        Note {
            visible: dlg.step === "" && dlg.scanState === "FAILED" // M: whatever the toggle
            text: qsTr("No Wi-Fi networks here. Search again.")
        }
        ListView {
            id: list
            visible: dlg.step === "" && dlg.listOpen && dlg.scanState === "SUCCESS"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 240)
            clip: true
            model: dlg.networks
            delegate: ItemDelegate {
                id: row
                required property var modelData
                required property int index
                width: list.width
                // A: only the first row matching the picked name and band is
                // checked.
                readonly property bool picked: modelData.ssid === dlg.ssid && modelData.wifiFreq === dlg.freq
                    && dlg.networks.findIndex(function (n) { return n.ssid === dlg.ssid && n.wifiFreq === dlg.freq; }) === index
                onClicked: { dlg.ssid = modelData.ssid; dlg.freq = modelData.wifiFreq || "unknown"; dlg.listOpen = false; }
                contentItem: RowLayout {
                    Text { text: row.picked ? "✓" : ""; color: Theme.accent; Layout.preferredWidth: 14 }
                    Text { text: modelData.ssid; color: Theme.text; font.pixelSize: 13; elide: Text.ElideRight; Layout.fillWidth: true }
                    Text { text: dlg.freqTitle(modelData.wifiFreq); color: Theme.textMuted; font.pixelSize: 11 }
                    Text { visible: modelData.encrypt === "encrypt"; text: "🔒"; color: Theme.textMuted; font.pixelSize: 11 }
                    Text { text: dlg.signalBars(modelData.level); color: Theme.textMuted; font.pixelSize: 12 }
                }
            }
        }
        Field {
            visible: dlg.step === ""
            placeholderText: qsTr("Please enter the password.")
            text: dlg.key
            onTextEdited: dlg.key = text
        }

        Note {
            visible: dlg.busy
            text: qsTr("Connecting to Wi-Fi...") + "\n" + qsTr("This can take %1 minutes.").arg(1)
        }
        BusyIndicator { visible: dlg.busy; running: visible; Layout.alignment: Qt.AlignHCenter }
        Note { visible: dlg.step === "done"; text: qsTr("Connected. The repeater is extending the new signal source.") }
        Text {
            visible: dlg.step === "failed"
            Layout.fillWidth: true
            color: Theme.text; font.pixelSize: 13; font.bold: true; wrapMode: Text.WordWrap
            text: qsTr("Wi-Fi connection failed.")
        }
        Note {
            visible: dlg.step === "failed"
            text: qsTr("The connection to the repeater is gone. Reset it before you connect again.")
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            Item { Layout.fillWidth: true }
            ActionButton {
                visible: !dlg.busy
                text: dlg.step === "" ? qsTr("Cancel") : qsTr("Close")
                onClicked: dlg.close()
            }
            ActionButton {
                id: defaultBtn
                visible: dlg.step === ""
                text: qsTr("Save")
                primary: true
                onClicked: dlg.save()
            }
        }
    }
}
