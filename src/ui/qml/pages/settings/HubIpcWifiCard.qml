import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A Home Hub camera's Wi-Fi (features hubIpcWifi / hubIpcWifiSet /
// hubIpcWifiTest / hubIpcWifiSdb / hubIpcWifiSdbSet / hubIpcWifiSignal,
// BaichuanFeaturesHubIpcWifi.cpp, the hub's own access points come from
// "apCfg").
// - The restart tip, then Current Wi-Fi: the name ("Not connected" when
//   empty) and "Signal strength: NdBm".
// - Wi-Fi Band Preference: when the camera is on one of the hub's networks,
//   supports 5 GHz and the hub has a 5 GHz band. Value, or with neither a
//   policy range nor the single-band config the band of the one hub network
//   with the camera's name, else None.
// - Switch to another network: re-reads wifiCfg and the hub APs, then the
//   list dialog. Confirmation lists the tips; with a wired camera that
//   supports the Wi-Fi test the network is tested first. Wireless: after the
//   write, a wired link re-reads at once, otherwise there is a 20 s wait and
//   the name is checked. Manual input reports success right after the write.
//   A refused write opens the failure notice.
// - Sync Home Hub Wi-Fi: when the camera isn't on the hub's network; with 5
//   GHz support a band choice (Auto recommended), else 2.4 GHz only. The hub
//   AP of that band; the single-band config gets its first entry with the
//   name, password, tendency and country, else wifiCfg with the name,
//   password and (when the device lists policies) the policy. After a switch or
//   a failure the switch dialog closes and the card shows the result. The
//   country code is the computer's
//   locale (default US).
SettingsCard {
    id: hw
    readonly property var cfg: page.feat("hubIpcWifi")
    readonly property var info: cfg && cfg.wifiInfo ? cfg.wifiInfo : ({})
    readonly property var rng: cfg && cfg.range ? cfg.range : ({})
    readonly property var sdb: page.feat("hubIpcWifiSdb")
    readonly property var sig: page.feat("hubIpcWifiSignal")
    readonly property var hubAp: page.feat("apCfg")
    readonly property var hubAps: hubAp && hubAp.apCfg ? hubAp.apCfg : []
    readonly property bool hub5g: hubAp && hubAp.range ? (hubAp.range.wifiFreq || []).indexOf("5g") >= 0 : false
    visible: page.hostIsHub && page.isAdmin && cfg !== null && cfg !== undefined && cfg.wifiInfo !== undefined
    title: qsTr("Wi-Fi")
    collapsible: true
    stateKey: "network/hubIpcWifi"
    summary: info.ssid ? info.ssid : qsTr("Not connected")

    readonly property bool sdbMode: rng.supportWifiSdbCfg === true
    readonly property bool support5g: hw.hub5g && rng.supportWifi5G === true
    readonly property bool onHubNet: hw.hubAps.some(function (a) { return a.ssid === hw.info.ssid; })
    readonly property var policyRange: {
        if (rng.supportFreqPolicy !== true)
            return [];
        var l = cfg && cfg.supportFreqPolicy ? cfg.supportFreqPolicy : [];
        if (l.length === 0)
            return ["auto", "5gOnly", "2.4gOnly"];
        var names = { 1: "auto", 3: "5gPreferred", 4: "2.4gPreferred" };
        return l.map(function (p) { return names[p]; }).filter(function (n) { return n !== undefined; });
    }
    readonly property string freqPolicy: {
        if (hw.sdbMode) {
            var t = hw.sdb && hw.sdb.wifiInfo && hw.sdb.wifiInfo.length > 0 ? hw.sdb.wifiInfo[0].assocTendency : undefined;
            return t === 2 ? "5gOnly" : t === 1 ? "2.4gOnly" : "auto";
        }
        return info.freqPolicy !== undefined ? info.freqPolicy : "none";
    }
    readonly property var freqPolicyRange: {
        if (hw.sdbMode)
            return hw.support5g ? ["auto", "5gOnly", "2.4gOnly"] : ["auto", "2.4gOnly"];
        var t = hw.policyRange.indexOf("2.4gPreferred") >= 0 ? "2.4gPreferred" : "2.4gOnly";
        var l = hw.policyRange.indexOf("5gPreferred") >= 0 ? "5gPreferred" : "5gOnly";
        return hw.support5g ? [l, t] : [t];
    }
    readonly property string prefValue: {
        if (hw.policyRange.length > 0 || hw.sdbMode)
            return hw.freqPolicy;
        var m = hw.hubAps.filter(function (a) { return a.ssid === hw.info.ssid; });
        return m.length === 1 ? (m[0].wifiFreq === "5g" ? "5gOnly" : "2.4gOnly") : "none";
    }
    function policyLabel(p) {
        return ({ "2.4gOnly": qsTr("2.4GHz Only"), "5gOnly": qsTr("5GHz Only"), "5gPreferred": qsTr("5G Preferred"),
                  "2.4gPreferred": qsTr("2.4G Preferred"), "auto": qsTr("Auto") })[p] || qsTr("None");
    }
    function countryCode() {
        var parts = Qt.locale().name.split("_");
        return parts.length > 1 && parts[1].length === 2 ? parts[1] : "US";
    }
    function refetch() {
        page.readFeature(page.deviceRow, "hubIpcWifi");
        page.readFeature(page.deviceRow, "hubIpcWifiSignal");
        if (hw.sdbMode)
            page.readFeature(page.deviceRow, "hubIpcWifiSdb");
    }

    // ---- state of the running operation ----
    // op: {kind: "sync"|"pref"|"switch", step, ssid, password, item, manual}
    property var op: null
    property string note: ""
    property bool noteError: false
    function finish(text, error) {
        hw.op = null;
        hw.note = text;
        hw.noteError = error;
    }

    function switchFrequency(u, kind) {
        var five = hw.hubAps.filter(function (a) { return a.wifiFreq === "5g"; })[0];
        var two = hw.hubAps.filter(function (a) { return a.wifiFreq === "2.4g"; })[0];
        var ap, tendency;
        if (u === "5gOnly" || u === "5gPreferred") {
            ap = five; tendency = 2;
        } else if (u === "2.4gOnly" || u === "2.4gPreferred") {
            ap = two; tendency = 1;
        } else {
            ap = hw.support5g ? five : two; tendency = 0;
        }
        var ssid = ap ? ap.ssid : "", pwd = ap ? ap.password : "";
        hw.note = "";
        if (hw.sdbMode) {
            var first = hw.sdb && hw.sdb.wifiInfo && hw.sdb.wifiInfo.length > 0 ? hw.sdb.wifiInfo[0] : {};
            hw.op = { kind: kind, step: "sdb" };
            Devices.writeFeature(page.deviceRow, "hubIpcWifiSdbSet",
                                 { wifiInfo: [Object.assign({}, first, { ssid: ssid, assocTendency: tendency, key: pwd,
                                                                          countryCode: hw.countryCode() })] });
        } else {
            var w = Object.assign({}, hw.info, { ssid: ssid, password: pwd });
            if (hw.policyRange.length > 0)
                w.freqPolicy = u;
            else
                delete w.freqPolicy;
            hw.op = { kind: kind, step: "set" };
            Devices.writeFeature(page.deviceRow, "hubIpcWifiSet", { wifiInfo: w });
        }
    }

    function startSwitch(ssid, password, item) {
        var w = Object.assign({}, hw.info, item || {}, { ssid: ssid, password: password, countryCode: hw.countryCode() });
        var wired = hw.sig && hw.sig.isWiredConnect === true;
        hw.note = "";
        hw.op = { kind: "switch", ssid: ssid, manual: item === null, value: { wifiInfo: w },
                  step: wired && hw.rng.supportWifiTest === true ? "test" : "set", wired: wired };
        // h: the loading text from the first write.
        hw.note = qsTr("Connecting to Wi-Fi...");
        hw.noteError = false;
        // O / q: the test carries only the name and password.
        Devices.writeFeature(page.deviceRow, hw.op.step === "test" ? "hubIpcWifiTest" : "hubIpcWifiSet",
                             hw.op.step === "test" ? { wifiInfo: { ssid: ssid, password: password } } : hw.op.value);
    }
    function switchSucceeded() {
        switchDialog.close();
        hw.finish(qsTr("The camera is on another Wi-Fi network now."), false);
    }
    function switchFailed() {
        hw.op = null;
        failDialog.open();
    }

    Connections {
        target: Devices
        enabled: hw.op !== null
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || !command.startsWith("feature:hubIpcWifi"))
                return;
            var o = hw.op;
            if (o.kind !== "switch") {
                if (!ok) {
                    hw.finish(o.kind === "sync" ? qsTr("The camera didn't get the new Wi-Fi. Bring it nearer to %1 and try again.").arg(qsTr("Home Hub"))
                                                : qsTr("Operation failed. Please try again."), true);
                    return;
                }
                // the single-band write re-reads wifiCfg; the wifiCfg write
                // re-reads nothing.
                if (o.step === "sdb")
                    page.readFeature(page.deviceRow, "hubIpcWifi");
                hw.finish(o.kind === "sync" ? qsTr("Wi-Fi synced.") : "", false);
                if (o.kind === "sync")
                    syncDialog.close();
                return;
            }
            if (command === "feature:hubIpcWifiTest") {
                // O resolves on success and on a non-success code; only a
                // failed request stops the switch.
                if (!ok) {
                    hw.switchFailed();
                    return;
                }
                o.step = "set";
                Devices.writeFeature(page.deviceRow, "hubIpcWifiSet", o.value);
                return;
            }
            if (!ok) {
                hw.switchFailed();
                return;
            }
            if (o.manual || o.wired) {
                // Manual input and a wired link: re-read and report success.
                hw.refetch();
                hw.switchSucceeded();
                return;
            }
            o.step = "wait";
            waitTimer.restart();
        }
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.deviceRow || name !== "hubIpcWifi" || hw.op === null || hw.op.step !== "check")
                return;
            if (value && value.wifiInfo && value.wifiInfo.ssid === hw.op.ssid)
                hw.switchSucceeded();
            else
                hw.finish(qsTr("Operation failed. Please try again."), true);
        }
    }
    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row === page.deviceRow && name === "hubIpcWifi" && supported && value && value.range
                    && value.range.supportWifiSdbCfg === true && page.feat("hubIpcWifiSdb") === null)
                page.readFeature(page.deviceRow, "hubIpcWifiSdb");
        }
    }
    // a wireless camera is checked 20 s after the write.
    Timer {
        id: waitTimer
        interval: 20000
        onTriggered: {
            if (hw.op === null)
                return;
            hw.op.step = "check";
            hw.refetch();
        }
    }

    Text {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: Theme.textMuted; font.pixelSize: 12
        text: qsTr("Cameras that only have Wi-Fi restart and then find %1 on the new network. Give them 10 to 20 seconds before you do anything else.")
              .arg(qsTr("Home Hub"))
    }
    SettingsItem {
        label: qsTr("Current Wi-Fi")
        hint: hw.info.ssid && hw.sig && hw.sig.signal
              ? qsTr("Signal strength: %1dBm").arg(hw.sig.signal) : ""
        Text {
            text: hw.info.ssid ? hw.info.ssid : qsTr("Not connected")
            color: Theme.textSoft; font.pixelSize: 14
            elide: Text.ElideRight
            Layout.maximumWidth: 260
        }
    }
    EnumRow {
        visible: hw.onHubNet && hw.rng.supportWifi5G === true && hw.hub5g
        label: qsTr("Wi-Fi Band Preference")
        enabledCtl: hw.op === null
        options: hw.freqPolicyRange
        labels: hw.freqPolicyRange.map(hw.policyLabel)
        // A value outside the choices (None, a band the range lacks) shows
        // as the row's hint with nothing selected.
        value: hw.freqPolicyRange.indexOf(hw.prefValue) >= 0 ? hw.prefValue : ""
        hint: value === "" ? hw.policyLabel(hw.prefValue) : ""
        blankWhenEmpty: true
        onCommit: (v) => hw.switchFrequency(v, "pref")
    }
    ActionRow {
        label: qsTr("Switch to another network")
        button: qsTr("Switch")
        enabledCtl: hw.op === null
        onClicked: {
            hw.refetch();
            page.readFeature(page.deviceRow, "apCfg");
            switchDialog.scanning = true;
            switchDialog.openList();
        }
    }
    ActionRow {
        visible: !hw.onHubNet
        label: qsTr("Sync %1 Wi-Fi").arg(qsTr("Home Hub"))
        button: qsTr("Sync")
        enabledCtl: hw.op === null
        onClicked: {
            if (hw.rng.supportWifi5G === true && hw.hub5g)
                syncDialog.open();
            else
                hw.switchFrequency("2.4gOnly", "sync");
        }
    }
    SettingsItem {
        visible: hw.note.length > 0
        label: ""
        hint: hw.note
        hintIsWarning: hw.noteError
    }

    // The scan list's read state (the refresh button and the opening read).
    Connections {
        target: Devices
        enabled: switchDialog.visible
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.deviceRow || name !== "hubIpcWifi")
                return;
            switchDialog.scanning = false;
            switchDialog.scanFailed = !supported || !value || value.wifiInfo === undefined;
            // P: a failed refresh toasts.
            if (switchDialog.scanFailed)
                hw.finish(qsTr("Operation failed. Please try again."), true);
        }
    }
    HubIpcSwitchWifiDialog {
        id: switchDialog
        // the scan list without the current network.
        networks: (hw.cfg && hw.cfg.wifiList ? hw.cfg.wifiList : []).filter(function (n) { return n.ssid !== hw.info.ssid; })
        freqPolicy: hw.freqPolicy
        rangeHasAuto: hw.freqPolicyRange.indexOf("auto") >= 0
        onRefresh: {
            switchDialog.scanning = true;
            page.readFeature(page.deviceRow, "hubIpcWifi");
        }
        onBandConflict: (message) => { bandDialog.message = message; bandDialog.open(); }
        onSubmit: (ssid, password, item) => {
            confirmSwitch.payload = { ssid: ssid, password: password, item: item };
            // tip 2 (name and password) unless an open network.
            confirmSwitch.message = "• " + qsTr("The new Wi-Fi must be part of the network that %1 is on.").arg(qsTr("Home Hub"))
                + (item !== null && item.encrypt === "unEncrypted" ? "" : "\n• " + qsTr("The Wi-Fi name and password work."))
                + "\n\n" + qsTr("If it isn't, the camera loses its connection to %1. Go ahead?").arg(qsTr("Home Hub"));
            confirmSwitch.open();
        }
    }
    ConfirmDialog {
        id: confirmSwitch
        title: qsTr("Tip")
        confirmLabel: qsTr("Confirm")
        onConfirmed: (p) => hw.startSwitch(p.ssid, p.password, p.item)
    }
    ConfirmDialog {
        id: bandDialog
        title: qsTr("Tip")
        notice: true
        confirmLabel: qsTr("Got It")
    }
    ConfirmDialog {
        id: failDialog
        title: qsTr("The Wi-Fi network couldn't be changed.")
        notice: true
        confirmLabel: qsTr("Got It")
        message: qsTr("Possible causes:") + "\n• "
                 + qsTr("This Wi-Fi and %1 are on different networks.").arg(qsTr("Home Hub"))
                 + "\n• " + qsTr("Incorrect Wi-Fi name or password")
        detail: qsTr("A plug-in camera with only Wi-Fi may be cut off from %1 now. Reset it, set it up again and then add it to %2.\nA battery camera goes back to its old Wi-Fi by itself in about 3 minutes.")
                .arg(qsTr("Home Hub")).arg(qsTr("Home Hub"))
        onConfirmed: switchDialog.close()
    }
    // The band choice, Auto recommended.
    AppDialog {
        id: syncDialog
        width: 440
        title: qsTr("Wi-Fi Band Preference")
        contentItem: ColumnLayout {
            spacing: 6
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.textMuted; font.pixelSize: 12
                text: qsTr("Which band the camera should use when it gets the Wi-Fi of %1.").arg(qsTr("Home Hub"))
            }
            Repeater {
                model: hw.freqPolicyRange
                delegate: ItemDelegate {
                    required property string modelData
                    Layout.fillWidth: true
                    enabled: hw.op === null
                    onClicked: hw.switchFrequency(modelData, "sync")
                    contentItem: RowLayout {
                        Text { text: hw.policyLabel(modelData); color: Theme.text; font.pixelSize: 13 }
                        Text { visible: modelData === "auto"; text: qsTr("Recommended"); color: Theme.accent; font.pixelSize: 11 }
                        Item { Layout.fillWidth: true }
                        Text { text: "›"; color: Theme.textMuted; font.pixelSize: 14 }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                ActionButton { text: qsTr("Cancel"); onClicked: syncDialog.close() }
            }
        }
    }
}
