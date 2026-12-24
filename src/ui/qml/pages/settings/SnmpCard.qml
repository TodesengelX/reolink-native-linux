import QtQuick
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// SNMP (fields, cfg <->, feature "snmp", cmds 680/681). Listed under Network
// > Advanced when the host <SNMPVersion> has bit 0 (v1/v2c) or bit 1 (v3).
// Save is enabled once every visible field passes its checks. Groups shown:
// v1/v2 while v1 or v2c is checked; v3 and "Other SNMP Settings" while
// v3 is checked.
SettingsCard {
    id: snmp
    readonly property var cfg: page.feat("snmp")
    readonly property var rng: cfg && cfg.range ? cfg.range : ({})
    visible: cfg !== null && cfg !== undefined && cfg.port !== undefined
    title: qsTr("SNMP")
    description: qsTr("Lets network monitoring software read this device's status.")
    collapsible: true
    stateKey: "network/snmp"
    summary: !cfg ? "" : [cfg.v1Enable === true ? "v1" : "", cfg.v2cEnable === true ? "v2c" : "",
                          cfg.v3Enable === true ? "v3" : ""].filter(function (x) { return x; }).join(" · ")
                         || qsTr("Off")

    property var draft: ({})
    function userCopy(u) {
        u = u || {};
        return { userName: u.userName || "", securityLevel: u.securityLevel || "none", authAlgo: u.authAlgo || "md5",
                 authPasswd: u.authPasswd || "", privAlgo: u.privAlgo || "DES", privPasswd: u.privPasswd || "" };
    }
    function resetDraft() {
        if (!snmp.cfg) { snmp.draft = ({}); return; }
        var t = snmp.cfg.trap || {};
        snmp.draft = { port: String(snmp.cfg.port), v1Enable: snmp.cfg.v1Enable === true,
                       v2cEnable: snmp.cfg.v2cEnable === true, v3Enable: snmp.cfg.v3Enable === true,
                       readCommunity: snmp.cfg.readCommunity || "", writeCommunity: snmp.cfg.writeCommunity || "",
                       trapIp: t.ipAddr || "", trapPort: String(t.port || ""), trapCommunity: t.community || "",
                       read: userCopy(snmp.cfg.read), write: userCopy(snmp.cfg.write) };
    }
    onCfgChanged: resetDraft()
    Component.onCompleted: resetDraft()
    function setField(k, v) { var d = Object.assign({}, snmp.draft); d[k] = v; snmp.draft = d; }
    function setUser(which, k, v) {
        var d = Object.assign({}, snmp.draft), u = Object.assign({}, d[which]);
        u[k] = v;
        // Leaving authPriv resets the privacy fields.
        if (k === "securityLevel" && v !== "authAndPrivate") { u.privAlgo = "DES"; u.privPasswd = ""; }
        d[which] = u;
        snmp.draft = d;
    }

    readonly property bool v12: draft.v1Enable === true || draft.v2cEnable === true
    readonly property bool v3: draft.v3Enable === true

    // required (blank after trim) + validators.
    function blank(v) { return String(v === undefined || v === null ? "" : v).trim() === ""; }
    function asciiError(v) {
        if (blank(v)) return qsTr("Can't be blank");
        return /^[\x20-\x7E]+$/.test(v) ? "" : qsTr("Please enter valid characters.");
    }
    function portError(v) {
        if (blank(v)) return qsTr("Can't be blank");
        if (!/^\d+$/.test(v)) return qsTr("Incorrect format.");
        var n = Number(v);
        return n < 1 || n > 65535 ? qsTr("Please enter %1.").arg(qsTr("Number ranging from 1 to 65535")) : "";
    }
    function ipError(v) {
        if (blank(v)) return qsTr("Can't be blank");
        var o = "(\\d{1,2}|1\\d\\d|2[0-4]\\d|25[0-5])";
        return new RegExp("^" + o + "\\." + o + "\\." + o + "\\." + o + "$").test(v) ? "" : qsTr("Please enter valid characters.");
    }
    function userError(u) {
        if (!u) return "";
        var e = asciiError(u.userName);
        if (e) return e;
        if (u.securityLevel !== "none" && blank(u.authPasswd)) return qsTr("Can't be blank");
        if (u.securityLevel === "authAndPrivate" && blank(u.privPasswd)) return qsTr("Can't be blank");
        return "";
    }
    readonly property string errV12: !v12 ? "" : asciiError(draft.readCommunity) || asciiError(draft.writeCommunity)
        || ipError(draft.trapIp) || portError(draft.trapPort) || asciiError(draft.trapCommunity)
    readonly property string errV3: !v3 ? "" : userError(draft.read) || userError(draft.write)
    // checks "Other SNMP Settings" always.
    readonly property string err: errV12 || errV3 || portError(draft.port)
    readonly property bool unchanged: {
        if (!cfg || draft.read === undefined) return true;
        var c = cfg, d = draft, t = c.trap || {};
        function sameUser(a, b) {
            a = a || {}; b = b || {};
            return a.userName === (b.userName || "") && a.securityLevel === (b.securityLevel || "none")
                && a.authAlgo === (b.authAlgo || "md5") && a.authPasswd === (b.authPasswd || "")
                && a.privAlgo === (b.privAlgo || "DES") && a.privPasswd === (b.privPasswd || "");
        }
        return d.port === String(c.port) && d.v1Enable === (c.v1Enable === true) && d.v2cEnable === (c.v2cEnable === true)
            && d.v3Enable === (c.v3Enable === true) && d.readCommunity === (c.readCommunity || "")
            && d.writeCommunity === (c.writeCommunity || "") && d.trapIp === (t.ipAddr || "")
            && d.trapPort === String(t.port || "") && d.trapCommunity === (t.community || "")
            && sameUser(d.read, c.read) && sameUser(d.write, c.write);
    }

    readonly property var levels: rng.securityLevel || ["none", "auth", "authAndPrivate"]
    // The level labels are the standard noAuthNoPriv / authNoPriv / authPriv;
    // auth algorithms upper-cased; privacy as listed.
    function levelLabel(l) {
        return l === "none" ? qsTr("noAuthNoPriv") : l === "auth" ? qsTr("authNoPriv")
             : l === "authAndPrivate" ? qsTr("authPriv") : l;
    }
    readonly property var authAlgos: rng.authAlgo || ["md5", "sha1", "sha224", "sha256", "sha384", "sha512"]
    readonly property var privAlgos: rng.privAlgo || ["DES", "AES"]
    readonly property int keyMax: rng.keyMax || 31
    readonly property int textMax: rng.textMax || 32
    readonly property string riskText: qsTr("SNMP v1 and v2 send everything in plain text, so others could read it. Version 3 is safer.")

    // ---- Application Layer Protocol ----
    SettingsSubHeader { text: qsTr("Application Layer Protocol") }
    SwitchRow {
        label: qsTr("Enable SNMP v1")
        enabledCtl: page.isAdmin
        checked: snmp.draft.v1Enable === true
        hint: checked ? snmp.riskText : ""
        hintIsWarning: true
        onCommit: (v) => snmp.setField("v1Enable", v)
    }
    SwitchRow {
        label: qsTr("Enable SNMP v2c")
        enabledCtl: page.isAdmin
        checked: snmp.draft.v2cEnable === true
        hint: checked && snmp.draft.v1Enable !== true ? snmp.riskText : ""
        hintIsWarning: true
        onCommit: (v) => snmp.setField("v2cEnable", v)
    }
    SwitchRow {
        label: qsTr("Enable SNMP v3")
        enabledCtl: page.isAdmin
        checked: snmp.draft.v3Enable === true
        onCommit: (v) => snmp.setField("v3Enable", v)
    }

    // ---- SNMP v1/v2 ----
    SettingsSubHeader { visible: snmp.v12; text: qsTr("SNMP v1/v2") }
    TextRow { applyLater: true; visible: snmp.v12; label: qsTr("Read SNMP Community"); enabledCtl: page.isAdmin
        maxLength: snmp.textMax; placeholder: qsTr("Type here"); value: snmp.draft.readCommunity || ""
        onCommit: (v) => snmp.setField("readCommunity", v) }
    TextRow { applyLater: true; visible: snmp.v12; label: qsTr("Write SNMP Community"); enabledCtl: page.isAdmin
        maxLength: snmp.textMax; placeholder: qsTr("Type here"); value: snmp.draft.writeCommunity || ""
        onCommit: (v) => snmp.setField("writeCommunity", v) }
    TextRow { applyLater: true; visible: snmp.v12; label: qsTr("Trap Address"); enabledCtl: page.isAdmin
        maxLength: snmp.textMax; placeholder: qsTr("Type here"); value: snmp.draft.trapIp || ""
        onCommit: (v) => snmp.setField("trapIp", v) }
    TextRow { applyLater: true; visible: snmp.v12; label: qsTr("Trap Port"); enabledCtl: page.isAdmin
        maxLength: snmp.textMax; placeholder: qsTr("Type here"); value: snmp.draft.trapPort || ""
        onCommit: (v) => snmp.setField("trapPort", v) }
    TextRow { applyLater: true; visible: snmp.v12; label: qsTr("Trap Community"); enabledCtl: page.isAdmin
        maxLength: snmp.textMax; placeholder: qsTr("Type here"); value: snmp.draft.trapCommunity || ""
        onCommit: (v) => snmp.setField("trapCommunity", v) }

    // ---- SNMP v3: a read user and a write user ----
    component UserRows: ColumnLayout {
        id: ur
        property string which: "read"
        property string nameLabel: ""
        readonly property var u: snmp.draft[ur.which] || ({})
        Layout.fillWidth: true
        spacing: 0
        TextRow { applyLater: true; label: ur.nameLabel; enabledCtl: page.isAdmin; maxLength: snmp.textMax
            placeholder: qsTr("Type here"); value: ur.u.userName || ""
            onCommit: (v) => snmp.setUser(ur.which, "userName", v) }
        EnumRow { label: qsTr("Security Level"); enabledCtl: page.isAdmin
            options: snmp.levels; labels: snmp.levels.map(snmp.levelLabel)
            value: ur.u.securityLevel || "none"
            onCommit: (v) => snmp.setUser(ur.which, "securityLevel", v) }
        EnumRow { visible: (ur.u.securityLevel || "none") !== "none"
            label: qsTr("Authentication Protocol"); enabledCtl: page.isAdmin
            options: snmp.authAlgos; labels: snmp.authAlgos.map(function (a) { return a.toUpperCase(); })
            value: ur.u.authAlgo || "md5"
            onCommit: (v) => snmp.setUser(ur.which, "authAlgo", v) }
        TextRow { applyLater: true; visible: (ur.u.securityLevel || "none") !== "none"
            label: qsTr("Authentication Key"); enabledCtl: page.isAdmin; secret: true; maxLength: snmp.keyMax
            placeholder: qsTr("Type here"); value: ur.u.authPasswd || ""
            onCommit: (v) => snmp.setUser(ur.which, "authPasswd", v) }
        EnumRow { visible: ur.u.securityLevel === "authAndPrivate"
            label: qsTr("Privacy Protocol"); enabledCtl: page.isAdmin
            options: snmp.privAlgos; labels: snmp.privAlgos
            value: ur.u.privAlgo || "DES"
            onCommit: (v) => snmp.setUser(ur.which, "privAlgo", v) }
        TextRow { applyLater: true; visible: ur.u.securityLevel === "authAndPrivate"
            label: qsTr("Privacy Key"); enabledCtl: page.isAdmin; secret: true; maxLength: snmp.keyMax
            placeholder: qsTr("Type here"); value: ur.u.privPasswd || ""
            onCommit: (v) => snmp.setUser(ur.which, "privPasswd", v) }
    }
    SettingsSubHeader { visible: snmp.v3; text: qsTr("SNMP v3") }
    UserRows { visible: snmp.v3; which: "read"; nameLabel: qsTr("Read UserName") }
    UserRows { visible: snmp.v3; which: "write"; nameLabel: qsTr("Write UserName") }

    // ---- Other SNMP Settings ----
    SettingsSubHeader { visible: snmp.v3; text: qsTr("Other SNMP Settings") }
    TextRow { applyLater: true; visible: snmp.v3; label: qsTr("SNMP Port"); enabledCtl: page.isAdmin
        maxLength: snmp.textMax; placeholder: qsTr("Type here"); value: snmp.draft.port || ""
        onCommit: (v) => snmp.setField("port", v) }

    SettingsItem {
        visible: page.isAdmin
        label: qsTr("Apply")
        hint: !snmp.unchanged ? snmp.err : ""
        hintIsWarning: true
        RowLayout {
            spacing: 8
            ActionButton { text: qsTr("Cancel"); enabled: !snmp.unchanged; onClicked: snmp.resetDraft() }
            ActionButton {
                text: qsTr("Save")
                primary: true
                enabled: !snmp.unchanged && snmp.err === ""
                onClicked: {
                    var d = snmp.draft;
                    // (the user fields are trimmed and reset by buildSnmpCfg
                    // the same way).
                    Devices.writeFeature(page.deviceRow, "snmp", {
                        "port": Number(d.port), "v1Enable": d.v1Enable, "v2cEnable": d.v2cEnable,
                        "readCommunity": d.readCommunity.trim(), "writeCommunity": d.writeCommunity.trim(),
                        // A hidden, invalid trap port keeps the device's value.
                        "trap": { "ipAddr": d.trapIp, "community": d.trapCommunity.trim(),
                                  "port": snmp.portError(d.trapPort) === "" ? Number(d.trapPort)
                                                                         : (snmp.cfg.trap || {}).port },
                        "v3Enable": d.v3Enable, "read": d.read, "write": d.write });
                }
            }
        }
    }
}
