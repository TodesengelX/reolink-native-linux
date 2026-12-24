import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A standalone camera's (or IoT light's) Wi-Fi. The test result comes through
// Devices.fetchWifiTestResult.
// - Wi-Fi Band Preference, when wifiCfg.range.freqPolicy isn't empty: the
//   policy names. Otherwise wifiCfg is written with the policy and re-read.
// - Current Wi-Fi: the name ("Not connected"), "Signal strength: NdBm" and,
//   on a wired link, the Ethernet note.
// Switch Wi-Fi: the scan list without the current network (the 429 list on an
// RTOS IoT device, else wifiCfg's), refresh (wifiCfg, the signal, the 429
// list on RTOS IoT). A pick passes the band check; an open network skips the
// password.
// - Add Other Network: Save writes at once; "Save after successful test."
//   (when the current link supports a test, never on the light) runs the test
//   as a pick does. The switch.
// - wired and range.supportWifiTest: the test (wire 200 with the name and
//   password) under "Trying to connect to the router…" with Skip and save.
//   Success writes wifiCfg and re-reads; Skip writes and closes.
// - wireless and supportWifiTestAtWireless: "Connecting to Wi-Fi, please wait
//   30~60s.", the test sent, then the device reached again and the result
//   read every 2 s while it answers 433 Testing.
// - otherwise wifiCfg is written; a list switch re-reads only on the light. A
//   failed test: 431 = "Incorrect Wi-Fi name or password", anything else (and
//   always on the light) "Wi-Fi connection failed." with Help. After a switch
//   the dialog closes. The
//   result is wire 553 (fetchWifiTestResult). The app keeps no session here, so
//   it retries the
//   result read until the device answers (status 0 = not reached). The Wi-Fi
//   Speed Test row opens a web speed test for the phone: not a device
//   setting, left out.
SettingsCard {
    id: cw
    readonly property var cfg: page.feat("wifiCfg")
    // The store keeps a written wifiCfg until the next read: localInfo is
    // that copy.
    property var localInfo: null
    readonly property var info: localInfo !== null ? localInfo : cfg && cfg.wifiInfo ? cfg.wifiInfo : ({})
    readonly property var rng: cfg && cfg.range ? cfg.range : ({})
    readonly property var sig: page.feat("wifiSignal")
    readonly property var scanAp: page.feat("scanApList")
    readonly property bool rtosIot: scanAp !== null && scanAp !== undefined
    readonly property bool light: page.isIotLight
    visible: !page.hostIsHub && page.camera.kind !== "nvr" && cfg !== null && cfg !== undefined
             && cfg.wifiInfo !== undefined && (page.isAdmin || page.isIotLight)
    title: qsTr("Wi-Fi")
    collapsible: true
    stateKey: "network/cameraWifi"
    summary: info.ssid ? info.ssid : qsTr("Not connected")

    readonly property bool wired: sig !== null && sig !== undefined && sig.isWiredConnect === true
    readonly property bool wireMode: wired && rng.supportWifiTest === true
    readonly property bool wirelessMode: !wired && rng.supportWifiTestAtWireless === true
    readonly property var policyRange: {
        if (rng.supportFreqPolicy !== true)
            return [];
        var l = cfg && cfg.supportFreqPolicy ? cfg.supportFreqPolicy : [];
        if (l.length === 0)
            return ["auto", "5gOnly", "2.4gOnly"];
        var names = { 1: "auto", 3: "5gPreferred", 4: "2.4gPreferred" };
        return l.map(function (p) { return names[p]; }).filter(function (n) { return n !== undefined; });
    }
    readonly property string freqPolicy: info.freqPolicy !== undefined ? info.freqPolicy : "none"
    function policyLabel(p) {
        return ({ "2.4gOnly": qsTr("2.4GHz Only"), "5gOnly": qsTr("5GHz Only"), "5gPreferred": qsTr("5G Preferred"),
                  "2.4gPreferred": qsTr("2.4G Preferred"), "auto": qsTr("Auto") })[p] || qsTr("None");
    }
    function countryCode() {
        var parts = Qt.locale().name.split("_");
        return parts.length > 1 && parts[1].length === 2 ? parts[1] : "US";
    }
    function refetch() {
        page.readFeature(page.deviceRow, "wifiCfg");
        page.readFeature(page.deviceRow, "wifiSignal");
        if (cw.rtosIot)
            page.readFeature(page.deviceRow, "scanApList");
    }

    // ---- the running operation ----
    // op: {kind: "pref"|"plain"|"wire"|"wireless", step, value, refetch}
    property var op: null
    property double started: 0
    function toastFail() { page.toastRequested(qsTr("Operation failed. Please try again.")); }
    function done() {
        busy.close();
        switchDialog.close();
    }
    // N (wire): the light always gets the connection notice; U (wireless) has
    // no light branch.
    function testFailed(status, wire) {
        cw.op = null;
        busy.close();
        if (!(wire && cw.light) && status === 431)
            wrongDialog.open();
        else
            failDialog.open();
    }
    // item: the list entry, or {ssid} for Add Other Network.
    function start(item, password, manual, test) {
        var w = Object.assign({}, cw.info, item, { password: password, countryCode: cw.countryCode() });
        var value = { wifiInfo: w };
        var testInfo = { wifiInfo: { ssid: item.ssid, password: password } };
        if (test && cw.wireMode) {
            cw.op = { kind: "wire", step: "test", value: value };
            busy.text = qsTr("Contacting the router. This takes a few seconds.");
            busy.skip = true;
            busy.open();
            Devices.writeFeature(page.deviceRow, "wifiTest", testInfo);
        } else if (test && cw.wirelessMode) {
            cw.op = { kind: "wireless", step: "test", value: value };
            cw.started = Date.now();
            busy.text = qsTr("Joining the Wi-Fi network. %1s left.").arg("30~60");
            busy.skip = false;
            busy.open();
            Devices.writeFeature(page.deviceRow, "wifiTest", testInfo);
            // 2 s later the device is closed and waited for.
            pollTimer.restart();
        } else {
            // M / Y: the light re-reads after a list switch, Add Other
            // Network always.
            cw.op = { kind: "plain", step: "set", value: value, refetch: manual || cw.light };
            busy.text = "";
            busy.skip = false;
            busy.open();
            Devices.writeFeature(page.deviceRow, "wifiCfgSet", value);
        }
    }

    Connections {
        target: Devices
        enabled: cw.op !== null
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow)
                return;
            var o = cw.op;
            if (command === "action:wifiTestRet") {
                if (o.kind !== "wireless")
                    return;
                var st = parseInt(error);
                if (ok) {
                    // U: re-read (a failed read = the connection notice),
                    // then back.
                    o.step = "reread";
                    cw.refetch();
                } else if (st === 433 || (st === 0 && Date.now() - cw.started < 65000)) {
                    pollTimer.restart();
                } else if (st === 0) {
                    cw.testFailed(0, false);     // never reached again: 'failed'
                } else {
                    cw.testFailed(st, false);
                }
                return;
            }
            if (!command.startsWith("feature:wifi"))
                return;
            if (o.kind === "pref") {
                // v: a failed write toasts and stops; else re-read.
                cw.op = null;
                if (!ok)
                    cw.toastFail();
                else
                    cw.refetch();
                return;
            }
            if (o.kind === "wireless")
                return; // The test's own answer is ignored
            if (command === "feature:wifiTest") {
                if (o.kind !== "wire" || o.step !== "test")
                    return;
                if (!ok) {
                    var m = /status (\d+)/.exec(error);
                    cw.testFailed(m ? parseInt(m[1]) : 0, true);
                    return;
                }
                o.step = "set";
                Devices.writeFeature(page.deviceRow, "wifiCfgSet", o.value);
                return;
            }
            if (command !== "feature:wifiCfgSet")
                return;
            if (o.kind === "wire") {
                // E: a failed write is only logged; re-read, back.
                cw.op = null;
                if (ok)
                    cw.localInfo = o.value.wifiInfo;
                cw.refetch();
                cw.done();
                return;
            }
            if (o.kind === "skip") {
                cw.op = null;
                if (ok)
                    cw.localInfo = o.value.wifiInfo;
                return;
            }
            // plain
            cw.op = null;
            if (!ok) {
                busy.close();
                cw.toastFail();
                return;
            }
            cw.localInfo = o.value.wifiInfo;
            if (o.refetch)
                cw.refetch();
            cw.done();
        }
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.deviceRow || name !== "wifiCfg" || cw.op === null || cw.op.step !== "reread")
                return;
            cw.op = null;
            if (supported && value && value.wifiInfo !== undefined) {
                cw.done();
            } else {
                busy.close();
                failDialog.open();
            }
        }
    }
    // A fresh read replaces the written copy.
    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row === page.deviceRow && name === "wifiCfg" && supported)
                cw.localInfo = null;
        }
    }
    Timer {
        id: pollTimer
        interval: 2000
        onTriggered: if (cw.op !== null && cw.op.kind === "wireless") Devices.fetchWifiTestResult(page.deviceRow)
    }

    // ---- rows ----
    EnumRow {
        visible: cw.policyRange.length > 0
        label: qsTr("Wi-Fi Band Preference")
        hint: qsTr("Which band to use when a network has both")
        enabledCtl: cw.op === null
        options: cw.policyRange
        labels: cw.policyRange.map(cw.policyLabel)
        value: cw.policyRange.indexOf(cw.freqPolicy) >= 0 ? cw.freqPolicy : ""
        blankWhenEmpty: true
        emptyText: cw.policyLabel(cw.freqPolicy)
        onCommit: (v) => {
            if (cw.info.ssid && ((v === "5gOnly" && cw.info.wifiFreq === "2.4g")
                                 || (v === "2.4gOnly" && cw.info.wifiFreq === "5g"))) {
                prefDialog.open();
                return;
            }
            cw.op = { kind: "pref" };
            Devices.writeFeature(page.deviceRow, "wifiCfgSet",
                                 { wifiInfo: Object.assign({}, cw.info, { freqPolicy: v }) });
        }
    }
    SettingsItem {
        label: qsTr("Current Wi-Fi")
        hint: {
            var l = [];
            if (cw.info.ssid && cw.sig && cw.sig.signal !== undefined)
                l.push(qsTr("Signal strength: %1dBm").arg(cw.sig.signal));
            if (cw.info.ssid && cw.wired)
                l.push(qsTr("Running on the network cable. If it's unplugged, the camera moves to Wi-Fi by itself."));
            return l.join("\n");
        }
        Text {
            text: cw.info.ssid ? cw.info.ssid : qsTr("Not connected")
            color: Theme.textSoft; font.pixelSize: 14
            elide: Text.ElideRight
            Layout.maximumWidth: 260
        }
    }
    ActionRow {
        label: qsTr("Switch Wi-Fi")
        button: qsTr("Switch")
        enabledCtl: cw.op === null
        onClicked: {
            cw.refetch();
            switchDialog.scanning = true;
            switchDialog.scanFailed = false;
            switchDialog.openList();
        }
    }

    // The scan list's read state.
    Connections {
        target: Devices
        enabled: switchDialog.visible
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.deviceRow || name !== (cw.rtosIot ? "scanApList" : "wifiCfg"))
                return;
            switchDialog.scanning = false;
            switchDialog.scanFailed = !supported || !value || value.wifiList === undefined;
        }
    }
    HubIpcSwitchWifiDialog {
        id: switchDialog
        hubMode: false
        // the test link when the link supports one, not the light.
        testButton: (cw.wireMode || cw.wirelessMode) && !cw.light
        networks: ((cw.rtosIot ? (cw.scanAp.wifiList || []) : (cw.cfg && cw.cfg.wifiList ? cw.cfg.wifiList : [])))
                  .filter(function (n) { return n.ssid !== cw.info.ssid; })
        freqPolicy: cw.freqPolicy
        rangeHasAuto: cw.policyRange.indexOf("auto") >= 0
        // The signal is re-read before the password and Add Other Network.
        onViewChanged: if (view !== "list") page.readFeature(page.deviceRow, "wifiSignal")
        onRefresh: {
            switchDialog.scanning = true;
            cw.refetch();
        }
        onBandConflict: (message) => { bandDialog.message = message; bandDialog.open(); }
        // A pick tests as the link allows; Add Other Network's Save writes.
        onSubmit: (ssid, password, item) => cw.start(item !== null ? item : { ssid: ssid }, password, item === null, item !== null)
        onTestAndSave: (ssid, password) => cw.start({ ssid: ssid }, password, true, true)
    }
    // the loading alert (Skip and save in wire mode).
    Popup {
        id: busy
        property string text: ""
        property bool skip: false
        modal: true
        closePolicy: Popup.NoAutoClose
        anchors.centerIn: Overlay.overlay
        width: 360
        padding: Theme.spacing * 2
        background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.radius }
        contentItem: ColumnLayout {
            spacing: 10
            BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: busy.visible }
            Text {
                visible: busy.text.length > 0
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: Theme.text; font.pixelSize: 13
                text: busy.text
            }
            ActionButton {
                visible: busy.skip
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Skip and save")
                onClicked: {
                    // N 'skipped': write without waiting, back.
                    var o = cw.op;
                    cw.op = { kind: "skip", value: o.value };
                    Devices.writeFeature(page.deviceRow, "wifiCfgSet", o.value);
                    cw.done();
                }
            }
        }
    }
    ConfirmDialog {
        id: bandDialog
        title: qsTr("Tip")
        notice: true
        confirmLabel: qsTr("Got It")
    }
    ConfirmDialog {
        id: prefDialog
        title: qsTr("Tip")
        notice: true
        confirmLabel: qsTr("Got It")
        message: qsTr("This network isn't on the band you prefer, so the connection may drop.")
    }
    ConfirmDialog {
        id: wrongDialog
        title: qsTr("Incorrect Wi-Fi name or password")
        notice: true
        confirmLabel: qsTr("Got It")
    }
    ConfirmDialog {
        id: failDialog
        title: qsTr("Wi-Fi connection failed.")
        confirmLabel: qsTr("Help")
        onConfirmed: Qt.openUrlExternally("https://support.reolink.com/hc/en-us/articles/360006893253-Wi-Fi-Test-Failed")
    }
}
