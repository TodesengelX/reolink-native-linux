import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// NVR / Home Hub Wi-Fi (AP card, mesh band, edit, diagnosis, feature "apCfg",
// cmds 481/482). Listed on the admin pages of an NVR or Home Hub when the
// host <wifiVersion> has bit 3. Each access point whose band is in
// range.wifiFreq gets a card: an on/off switch when supportWifiEnable
// (turning off asks first), the name with an edit button (only while that
// band is on), the password with show / hide, and a channel picker (Auto +
// the band's channel list) when the device sends a list. Every change is one
// write of the whole config.
SettingsCard {
    id: ap
    readonly property var cfg: page.feat("apCfg")
    readonly property var rng: cfg && cfg.range ? cfg.range : ({})
    readonly property var freqs: rng.wifiFreq || []
    readonly property var aps: cfg && cfg.apCfg ? cfg.apCfg.filter(function (a) { return ap.freqs.indexOf(a.wifiFreq) >= 0; }) : []
    visible: page.isAdmin && !page.hubCamNetOnly && cfg !== null && cfg !== undefined && cfg.apCfg !== undefined
    title: qsTr("Wi-Fi")
    collapsible: true
    stateKey: "network/wifiAp"
    summary: ap.aps.map(function (a) { return ap.freqTitle(a.wifiFreq) + ": " + (a.enable ? a.ssid : qsTr("Off")); }).join(" · ")

    function freqTitle(f) { return f === "2.4g" ? qsTr("2.4G") : f === "5g" ? qsTr("5G") : f; }
    // The band's channel list: Auto first, then the list.
    function channelsFor(a) {
        var l = a.wifiFreq === "2.4g" ? (ap.cfg.wifi2D4GList || []) : a.wifiFreq === "5g" ? (ap.cfg.wifi5GList || []) : [];
        return l;
    }

    // ---- writes: the whole config with one AP or the mesh band changed ----
    property var pending: null
    property string note: ""
    property bool noteError: false
    function write(change, op) {
        var v = {};
        for (var k in ap.cfg)
            if (k !== "range")
                v[k] = ap.cfg[k];
        change(v);
        ap.pending = op;
        ap.note = "";
        Devices.writeFeature(page.deviceRow, "apCfg", v);
    }
    // Matches the AP by ssid and band for the switch, by ssid only for the
    // channel; matched by band for both here, so two bands with the same name
    // can't change the wrong one.
    function withAp(freq, fn) {
        return function (v) {
            v.apCfg = v.apCfg.map(function (a) {
                if (a.wifiFreq !== freq)
                    return a;
                var c = Object.assign({}, a);
                fn(c);
                return c;
            });
        };
    }
    function setEnable(a, on) {
        write(withAp(a.wifiFreq, function (c) { c.enable = on; }),
              { kind: "enable", on: on, title: freqTitle(a.wifiFreq) });
    }
    Connections {
        target: Devices
        enabled: ap.pending !== null
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:apCfg")
                return;
            var op = ap.pending;
            ap.pending = null;
            ap.noteError = !ok;
            if (op.kind === "enable")
                ap.note = ok ? (op.on ? qsTr("%1 Wi-Fi turned on.").arg(op.title) : qsTr("Wi-Fi is off."))
                             : (op.on ? qsTr("The Wi-Fi of %1 couldn't be turned on.").arg(op.title)
                                      : qsTr("The Wi-Fi of %1 couldn't be turned off.").arg(op.title));
            else if (op.kind === "channel")
                ap.note = ok ? qsTr("Channel modified.") : qsTr("Operation failed. Please try again.");
            else if (op.kind === "edit") {
                editDialog.busy = false;
                if (ok)
                    editDialog.close();
                ap.note = ok ? qsTr("%1 Wi-Fi information changed.").arg(op.title) : qsTr("Operation failed. Please try again.");
            } else // The mesh band: only logs a failure
                ap.note = ok ? "" : qsTr("Operation failed. Please try again.");
        }
    }

    Text {
        visible: ap.rng.homeHub === true
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: Theme.textMuted; font.pixelSize: 12
        text: qsTr("Wi-Fi that %1 makes itself. Cameras on %2 hold their connection best when they use it.")
              .arg(qsTr("Home Hub")).arg(qsTr("Home Hub"))
    }

    Repeater {
        model: ap.aps
        delegate: ColumnLayout {
            id: card
            required property var modelData
            readonly property var a: modelData
            readonly property var chans: ap.channelsFor(a)
            property bool showPwd: false
            Layout.fillWidth: true
            spacing: 0
            // The band name; the switch carries it when there is one.
            SettingsSubHeader { visible: ap.cfg.supportWifiEnable !== true; text: ap.freqTitle(card.a.wifiFreq) }
            SwitchRow {
                visible: ap.cfg.supportWifiEnable === true
                label: ap.freqTitle(card.a.wifiFreq)
                checked: card.a.enable === true
                enabledCtl: ap.pending === null
                onCommit: (v) => {
                    if (v) {
                        ap.setEnable(card.a, true);
                    } else {
                        offConfirm.target = card.a;
                        offConfirm.title = qsTr("Turn Off %1 Wi-Fi?").arg(ap.freqTitle(card.a.wifiFreq));
                        offConfirm.open();
                    }
                }
            }
            SettingsItem {
                label: qsTr("Name")
                RowLayout {
                    spacing: 8
                    Text { text: card.a.ssid; color: Theme.text; font.pixelSize: 13; elide: Text.ElideRight
                           Layout.maximumWidth: 260 }
                    ActionButton {
                        text: qsTr("Edit")
                        enabled: card.a.enable === true && ap.pending === null
                        onClicked: {
                            var other = (ap.cfg.apCfg || []).filter(function (o) { return o.wifiFreq !== card.a.wifiFreq; });
                            editDialog.freq = card.a.wifiFreq;
                            editDialog.openFor(card.a, ap.freqTitle(card.a.wifiFreq),
                                               other.length > 0 ? other[0].ssid : "", ap.rng.nvr === true);
                        }
                    }
                }
            }
            SettingsItem {
                label: qsTr("Password")
                RowLayout {
                    spacing: 8
                    Text {
                        text: card.showPwd ? card.a.password : "•".repeat(Math.min(16, (card.a.password || "").length))
                        color: Theme.text; font.pixelSize: 13; elide: Text.ElideRight
                        Layout.maximumWidth: 260
                    }
                    ActionButton { text: card.showPwd ? qsTr("Hide") : qsTr("Show"); onClicked: card.showPwd = !card.showPwd }
                }
            }
            EnumRow {
                visible: card.chans.length > 0
                label: qsTr("Channel")
                enabledCtl: ap.pending === null
                options: ["0"].concat(card.chans.map(function (c) { return String(c); }))
                labels: [qsTr("Auto")].concat(card.chans.map(function (c) { return String(c); }))
                // W: channel 0 or one not in the list shows Auto.
                value: card.a.channel !== 0 && card.chans.indexOf(card.a.channel) >= 0 ? String(card.a.channel) : "0"
                onCommit: (v) => ap.write(ap.withAp(card.a.wifiFreq, function (c) { c.channel = Number(v); }),
                                          { kind: "channel" })
            }
        }
    }

    // ---- Mesh: with supportMesh and a 5 GHz band --------------------------
    readonly property bool meshShown: rng.supportMesh === true && freqs.indexOf("5g") >= 0 && (rng.meshFreq || []).length > 0
    SettingsSubHeader { visible: ap.meshShown; text: qsTr("Mesh") }
    EnumRow {
        visible: ap.meshShown
        label: qsTr("Wi-Fi Band")
        hint: qsTr("A mesh works only with %1 repeaters.").arg("Reolink")
        enabledCtl: ap.pending === null
        options: (ap.rng.meshFreq || []).slice().sort(function (x, y) { return (x === "5g" ? 0 : 1) - (y === "5g" ? 0 : 1); })
        labels: options.map(ap.freqTitle)
        value: ap.cfg && ap.cfg.advance ? (ap.cfg.advance.meshFreq || "") : ""
        onCommit: (v) => ap.write(function (c) { c.advance = Object.assign({}, c.advance || {}, { meshFreq: v }); },
                                  { kind: "mesh" })
    }

    ActionRow {
        visible: ap.rng.supportDiagnosisData === true
        label: qsTr("Diagnosis")
        button: qsTr("Diagnose")
        onClicked: diagDialog.openFor(page.deviceRow)
    }
    SettingsItem {
        visible: ap.note.length > 0
        label: ""
        hint: ap.note
        hintIsWarning: ap.noteError
    }

    ConfirmDialog {
        id: offConfirm
        property var target: null
        message: qsTr("Everything on this Wi-Fi may lose its connection. Go ahead?")
        confirmLabel: qsTr("OK")
        onConfirmed: ap.setEnable(offConfirm.target, false)
    }
    WifiApEditDialog {
        id: editDialog
        property string freq: ""
        onSaved: (ssid, password) => ap.write(ap.withAp(editDialog.freq, function (c) { c.ssid = ssid; c.password = password; }),
                                              { kind: "edit", title: ap.freqTitle(editDialog.freq) })
    }
    WifiDiagnosisDialog { id: diagDialog }
}
