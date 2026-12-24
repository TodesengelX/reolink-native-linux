import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// A Wi-Fi repeater's Signal Source (features expandWifi / expandWifiSet /
// rptWifiSignal, BaichuanFeaturesRepeater.cpp).
// - Mode "router" / "repeater": Repeater's Operating Mode (Repeater Mode / AP
//   Mode). AP Mode needs a wired link (wifiSignal.isWiredConnect), else the
//   "No Ethernet cable" notice and the choice stays. Below it.
//   * AP Mode with no extended Wi-Fi password yet (wifiOut[0].key empty): the
//     extended Wi-Fi editor: Dual-Band Adaptivity (on when both bands share a
//     name), then one name/password pair, or a 2.4G and a 5G pair (the 5G
//     name defaults to the shared name + "-5G"), each with "Same as Wi-Fi
//     signal source's password". Validators / 1065.
//   * Repeater Mode with no source password: "Wi-Fi signal source not
//     configured" and Go to configure.
//   * Repeater Mode: the source's band, name and password, Modify. Save: AP
//     Mode with the editor writes both wifiOut entries (2.4g, 5g, the
//     computer's country, default US) and the mode; otherwise only the mode.
//     The device is then closed; here the device is reconnected.
// Mode "mesh" (the repeater is on a Home Hub's network): the hub's access
// point for the source band (the hub's apCfg) is shown with "Turn on Wi-Fi"
// when that band is off, opening the hub's Wi-Fi page. A repeater login can't
// read the hub, so the repeater's own source (wifiIn) is shown, with a
// pointer to the hub's settings.
// Status, re-read every 5 s while shown: the link (Wired, the signal in dBm,
// or "--" when the read failed) and "{n} device(s)" = both station lists
// (feature rptStations, wire 563).
// - Extend Wi-Fi: with mode not mesh and no extended password, "Extended
//   Wi-Fi Not Configured" and Go to configure (the management page);
//   otherwise one entry titled Dual-Band Adaptivity when both bands share the
//   name, else the 2.4g and 5g entries. Mesh adds the hub tip (so the entries
//   are the repeater's own).
// - Extended Wi-Fi Management (the entry shows with mode not mesh and an
//   extended password): the source (when set) and the editor; Save asks the
//   restart warning, then writes the extended Wi-Fi without touching the
//   mode. Invalid input is refused by the field errors.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: rs
    spacing: 16
    readonly property var cfg: page.feat("expandWifi")
    readonly property var sig: page.feat("rptWifiSignal")
    readonly property var inW: rs.cfg && rs.cfg.wifiIn ? rs.cfg.wifiIn : ({ ssid: "", key: "", freq: "unknown" })
    readonly property var outW: rs.cfg && rs.cfg.wifiOut ? rs.cfg.wifiOut : []
    function out(i) { return rs.outW.length > i ? rs.outW[i] : ({ ssid: "", key: "" }); }

    property string mode: ""
    property bool dual: false
    property string s1: ""
    property string k1: ""
    property string s5: ""
    property string k5: ""
    property string e1n: ""
    property string e1p: ""
    property string e5n: ""
    property string e5p: ""
    property bool writing: false
    // The management page is open.
    property bool managing: false

    function reset() {
        if (!rs.cfg)
            return;
        rs.mode = rs.cfg.mode || "";
        var a = rs.out(0), b = rs.out(1);
        rs.dual = a.ssid === b.ssid;
        rs.s1 = a.ssid || "";
        rs.k1 = a.key || "";
        rs.s5 = (a.ssid === b.ssid ? (b.ssid || "") + "-5G" : (b.ssid || ""));
        rs.k5 = b.key || "";
        rs.e1n = rs.e1p = rs.e5n = rs.e5p = "";
        rs.managing = false;
    }
    // M: each toggle builds fresh inputs from the stored wifiOut, so typed
    // text doesn't carry over.
    function setDual(v) {
        var a = rs.out(0), b = rs.out(1);
        rs.dual = v;
        rs.s1 = a.ssid || "";
        rs.k1 = a.key || "";
        rs.s5 = (a.ssid === b.ssid ? (b.ssid || "") + "-5G" : (b.ssid || ""));
        rs.k5 = b.key || "";
        rs.e1n = rs.e1p = rs.e5n = rs.e5p = "";
    }
    onCfgChanged: rs.reset()
    Component.onCompleted: rs.reset()

    readonly property bool editing: rs.managing || (rs.mode === "router" && (rs.out(0).key || "") === "")
    readonly property bool outSet: (rs.out(0).key || "") !== ""

    function spacesOk(t) { return /^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(t); }
    function nameError(n) {
        if (n === undefined || n === null || !n.trim())
            return qsTr("Can't be blank");
        return rs.spacesOk(n) ? "" : qsTr("No space at the start or end, and no two spaces in a row.");
    }
    function passwordError(n) {
        if (n === undefined || n === null || !n.trim())
            return qsTr("Can't be blank");
        if (n.length > 63 || n.length < 8)
            return qsTr("The password needs 8 to 63 characters.");
        return rs.spacesOk(n) ? "" : qsTr("No space at the start or end, and no two spaces in a row.");
    }
    // Q, after the fields' onblur.
    function editorValid() {
        rs.e1n = rs.nameError(rs.s1);
        rs.e1p = rs.passwordError(rs.k1);
        if (rs.dual)
            return rs.e1n === "" && rs.e1p === "";
        rs.e5n = rs.nameError(rs.s5);
        rs.e5p = rs.passwordError(rs.k5);
        if (rs.s1 === rs.s5) {
            rs.e1n = rs.e5n = qsTr("Give the 5 GHz and 2.4 GHz networks different names.");
            return false;
        }
        return rs.e1n === "" && rs.e1p === "" && rs.e5n === "" && rs.e5p === "";
    }
    function countryCode() {
        var parts = Qt.locale().name.split("_");
        return parts.length > 1 && parts[1].length === 2 ? parts[1] : "US";
    }
    function save() {
        var v = JSON.parse(JSON.stringify(rs.cfg));
        if (rs.editing) {
            if (!rs.editorValid()) {
                if (!rs.dual)
                    page.toastRequested(rs.managing ? qsTr("Please enter valid characters.") : qsTr("Operation failed."));
                return;
            }
            var five = rs.dual ? { ssid: rs.s1, key: rs.k1 } : { ssid: rs.s5, key: rs.k5 };
            var list = v.wifiOut || [];
            while (list.length < 2)
                list.push({ ssid: "", key: "", countryCode: "", channel: 0, freq: "2.4g" });
            var cc = rs.countryCode();
            list[0] = Object.assign({}, list[0], { ssid: rs.s1, key: rs.k1, freq: "2.4g", countryCode: cc });
            list[1] = Object.assign({}, list[1], { ssid: five.ssid, key: five.key, freq: "5g", countryCode: cc });
            v.wifiOut = list;
        }
        if (!rs.managing)
            v.mode = rs.mode;
        rs.writing = true;
        Devices.writeFeature(page.deviceRow, "expandWifiSet", v);
    }

    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:expandWifiSet" || !rs.writing)
                return;
            rs.writing = false;
            if (!ok) {
                page.toastRequested(qsTr("Operation failed."));
                return;
            }
            page.toastRequested(qsTr("Saved. The repeater is reconnecting."));
            Devices.reconnect(page.deviceRow);
        }
    }

    // ----: status ----------------------------------------------------------
    readonly property var stations: page.feat("rptStations")
    property bool linkOk: true
    Timer {
        interval: 5000; repeat: true; triggeredOnStart: false
        running: rs.visible && page.deviceRow >= 0
        onTriggered: {
            page.readFeature(page.deviceRow, "rptWifiSignal");
            page.readFeature(page.deviceRow, "rptStations");
        }
    }
    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row === page.deviceRow && name === "rptStations")
                rs.linkOk = supported && value !== null && value !== undefined;
        }
    }
    SettingsCard {
        Layout.fillWidth: true
        visible: rs.cfg !== null
        title: page.camera.name || ""
        InfoRow {
            label: qsTr("Connection")
            value: !rs.linkOk || !rs.sig ? "--" : rs.sig.isWiredConnect ? qsTr("Wired") : rs.sig.signal + "dbm"
        }
        InfoRow {
            label: qsTr("Connected devices")
            value: qsTr("%1 device(s)").arg(rs.linkOk && rs.stations
                ? (rs.stations.stationList24G || []).length + (rs.stations.stationList5G || []).length : 0)
        }
    }

    // ----: Extend Wi-Fi ----------------------------------------------------
    SettingsCard {
        Layout.fillWidth: true
        visible: rs.cfg !== null && !rs.managing
        title: qsTr("Extend Wi-Fi")
        ActionRow {
            visible: rs.mode !== "mesh" && !rs.outSet
            label: qsTr("Extended Wi-Fi Not Configured")
            hint: qsTr("Choose how the repeater works, and set up the Wi-Fi it offers to other devices.")
            button: qsTr("Go to configure")
            onClicked: { rs.reset(); rs.managing = true; }
        }
        Repeater {
            model: rs.mode === "mesh" || rs.outSet
                ? (rs.out(0).ssid === rs.out(1).ssid ? [-1] : [0, 1]) : []
            ColumnLayout {
                required property int modelData
                Layout.fillWidth: true
                spacing: 0
                readonly property var w: rs.out(modelData < 0 ? 0 : modelData)
                SettingsSubHeader {
                    text: modelData < 0 ? qsTr("Dual-Band Adaptivity") : (parent.w.freq || "")
                }
                InfoRow { Layout.fillWidth: true; label: qsTr("Name"); value: parent.w.ssid || "" }
                TextRow {
                    Layout.fillWidth: true
                    label: qsTr("Password"); secret: true; enabledCtl: false; value: parent.w.key || ""
                }
            }
        }
        Text {
            visible: rs.mode === "mesh"
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: Theme.textMuted; font.pixelSize: 12
            text: qsTr("Once connected to the Home Hub, the repeater passes on the Hub's own Wi-Fi.")
        }
        ActionRow {
            visible: rs.mode !== "mesh" && rs.outSet
            label: qsTr("Extended Wi-Fi Management")
            button: qsTr("Open")
            onClicked: { rs.reset(); rs.managing = true; }
        }
    }

    SettingsCard {
        Layout.fillWidth: true
        visible: rs.cfg !== null
        title: rs.managing ? qsTr("Extended Wi-Fi Management") : qsTr("Signal Source")

        // ---- mesh: on a Home Hub's network ----
        InfoRow {
            visible: rs.mode === "mesh" && !rs.managing
            label: qsTr("Mode")
            value: qsTr("Home Hub network")
            hint: qsTr("This repeater extends a Home Hub's Wi-Fi. Change the Wi-Fi in the Home Hub's settings.")
        }

        // ---- router / repeater ----
        EnumRow {
            visible: rs.mode !== "mesh" && !rs.managing
            label: qsTr("Repeater's Operating Mode")
            hint: qsTr("In AP mode, the repeater turns its wired network into Wi-Fi.")
            options: ["repeater", "router"]
            labels: [qsTr("Repeater Mode"), qsTr("AP Mode")]
            value: rs.mode
            enabledCtl: !rs.writing
            onCommit: (v) => {
                if (v === "router" && !(rs.sig && rs.sig.isWiredConnect === true)) {
                    cable.open();
                    // Put the selector back: re-run its index binding.
                    var keep = rs.mode;
                    rs.mode = "";
                    Qt.callLater(function () { rs.mode = keep; });
                    return;
                }
                rs.mode = v;
            }
        }

        // V: the extended Wi-Fi editor.
        SwitchRow {
            visible: rs.editing
            label: qsTr("Dual-Band Adaptivity")
            checked: rs.dual
            onCommit: (v) => rs.setDual(v)
        }
        SettingsSubHeader { visible: rs.editing && !rs.dual; text: qsTr("2.4G") }
        TextRow {
            applyLater: true
            visible: rs.editing
            label: qsTr("Name of Extended Wi-Fi")
            value: rs.s1
            hint: rs.e1n
            onCommit: (v) => { rs.s1 = v; rs.e1n = rs.nameError(v); }
        }
        TextRow {
            applyLater: true
            visible: rs.editing
            label: qsTr("Password of Extended Wi-Fi")
            secret: true
            placeholder: qsTr("Please enter the password.")
            value: rs.k1
            hint: rs.e1p
            onCommit: (v) => { rs.k1 = v; rs.e1p = rs.passwordError(v); }
        }
        ActionRow {
            visible: rs.editing
            label: qsTr("Use the source Wi-Fi's password")
            button: qsTr("Use")
            enabledCtl: rs.inW.key !== rs.k1
            onClicked: rs.k1 = rs.inW.key
        }
        SettingsSubHeader { visible: rs.editing && !rs.dual; text: qsTr("5G") }
        TextRow {
            applyLater: true
            visible: rs.editing && !rs.dual
            label: qsTr("Name of Extended Wi-Fi")
            value: rs.s5
            hint: rs.e5n
            onCommit: (v) => { rs.s5 = v; rs.e5n = rs.nameError(v); }
        }
        TextRow {
            applyLater: true
            visible: rs.editing && !rs.dual
            label: qsTr("Password of Extended Wi-Fi")
            secret: true
            placeholder: qsTr("Please enter the password.")
            value: rs.k5
            hint: rs.e5p
            onCommit: (v) => { rs.k5 = v; rs.e5p = rs.passwordError(v); }
        }
        ActionRow {
            visible: rs.editing && !rs.dual
            label: qsTr("Use the source Wi-Fi's password")
            button: qsTr("Use")
            enabledCtl: rs.inW.key !== rs.k5
            onClicked: rs.k5 = rs.inW.key
        }

        // A: Repeater Mode without a source.
        ActionRow {
            visible: rs.mode === "repeater" && (rs.inW.key || "") === "" && !rs.managing
            label: qsTr("Wi-Fi signal source not configured")
            hint: qsTr("Tell the repeater which Wi-Fi to extend once its network cable is unplugged.")
            button: qsTr("Go to configure")
            onClicked: source.openFor(rs.cfg)
        }

        // the source (Repeater Mode, or the mesh fallback).
        SettingsSubHeader {
            visible: (rs.mode === "repeater" || rs.mode === "mesh" || rs.managing) && (rs.inW.key || "") !== ""
            text: qsTr("Wi-Fi Signal Source") + (rs.inW.freq && rs.inW.freq !== "unknown" ? " · " + rs.inW.freq : "")
        }
        InfoRow {
            visible: (rs.mode === "repeater" || rs.mode === "mesh" || rs.managing) && (rs.inW.key || "") !== ""
            label: qsTr("Name")
            value: rs.inW.ssid || ""
        }
        TextRow {
            visible: (rs.mode === "repeater" || rs.mode === "mesh" || rs.managing) && (rs.inW.key || "") !== ""
            label: qsTr("Password")
            secret: true
            enabledCtl: false
            value: rs.inW.key || ""
        }
        ActionRow {
            visible: rs.mode === "repeater" && (rs.inW.key || "") !== "" && !rs.managing
            label: qsTr("Signal Source")
            button: qsTr("Modify")
            onClicked: source.openFor(rs.cfg)
        }

        ActionRow {
            visible: rs.mode !== "mesh" || rs.managing
            label: ""
            button: rs.writing ? qsTr("Saving…") : qsTr("Save")
            enabledCtl: !rs.writing && rs.mode !== ""
            // k: the restart warning first.
            onClicked: rs.managing ? restartWarn.open() : rs.save()
        }
        ActionRow {
            visible: rs.managing
            label: ""
            button: qsTr("Cancel")
            onClicked: rs.reset()
        }
    }

    ConfirmDialog {
        id: cable
        notice: true
        calm: true
        confirmLabel: qsTr("Got It")
        message: qsTr("The repeater has no network cable. Plug one in and make sure the network behind it works.")
    }
    ConfirmDialog {
        id: restartWarn
        calm: true
        message: qsTr("The Wi-Fi restarts with the new settings, and everything on it is cut off and has to join again. Go ahead?")
        onConfirmed: rs.save()
    }
    RepeaterSourceDialog {
        id: source
        onFinished: (ok) => { if (ok) Devices.reconnect(page.deviceRow); }
    }
}
