import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A DeviceSettingsPage section: `page` and the page's dialogs resolve
// through the page that loads it.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: net
    spacing: 16
    // The service this app connects through can't be switched off here.
    function inUse(svc) {
        if (page.host.transport !== "http")
            return false;
        return page.host.https ? svc === "https" : svc === "http";
    }
    function portOf(svc) { return page.ports[svc] ? page.ports[svc].port : 0; }
    readonly property var np: page.feat("netPort")
    readonly property var nprng: np && np.range ? np.range : ({})
    function npSvc(svc) { return net.np && net.np[svc] ? net.np[svc] : ({ "port": 0, "enable": false, "enableValid": true }); }
    // The services Reolink Client itself connects through: the
    // Baichuan server port (every device's settings and HD playback
    // use it), and HTTP or HTTPS for an HTTP host. Not switched off
    // or moved from here.
    function npInUse(svc) { return svc === "server" || net.inUse(svc); }
    function npWrite(changes) {
        var v = {};
        for (var k in changes) {
            var cur = Object.assign({}, net.npSvc(k));
            for (var f in changes[k]) cur[f] = changes[k][f];
            v[k] = cur;
        }
        Devices.writeFeature(page.deviceRow, "netPort", v);
    }
    readonly property var openTips: ({
        "http": qsTr("HTTP isn't encrypted, so others on the network could read along. It's fine at home or at work, but not on a public network. HTTPS is the safer choice. Turn on HTTP?"),
        "https": qsTr("HTTPS uses a self-signed certificate by default. You can also import your own HTTPS certificate by Reolink Client and use it. Are you sure to enable HTTPS?"),
        "rtsp": qsTr("RTSP isn't encrypted, so others on the network could watch along. It's fine at home or at work, but not on a public network. Turn on RTSP?"),
        "onvif": qsTr("ONVIF isn't encrypted, so others on the network could read along. It's fine at home or at work, but not on a public network. Turn on ONVIF?"),
        "rtmp": qsTr("RTMP isn't encrypted, so others on the network could watch along. It's fine at home or at work, but not on a public network. Turn on RTMP?") })
    // Turning a service on asks first (Tip / the open tips / Confirm);
    // turning it off is written at once. (Its default-password check applies
    // to cloud devices only.) Turning off HTTPS or RTSP still warns what
    // Reolink Client loses.
    function npSwitch(svc, on) {
        if (on) {
            page.confirmFeature(qsTr("Tip"), net.openTips[svc], "", qsTr("Confirm"), "netPort",
                                net.npChange(svc, { "enable": true }));
        } else if (svc === "https" || svc === "rtsp") {
            page.confirmFeature(qsTr("Turn off %1?").arg(svc.toUpperCase()),
                svc === "rtsp" ? qsTr("The live grid and live audio use RTSP. Without it, cameras on this NVR show only in HD.")
                               : qsTr("Reolink Client uses HTTPS for PTZ, audio and several settings on this device."),
                "", qsTr("Turn off"), "netPort", net.npChange(svc, { "enable": false }));
        } else {
            net.npWrite(net.npChangeMap(svc, { "enable": false }));
        }
    }
    function npChangeMap(svc, fields) { var m = {}; m[svc] = fields; return m; }
    function npChange(svc, fields) {
        var cur = Object.assign({}, net.npSvc(svc));
        for (var f in fields) cur[f] = fields[f];
        var v = {};
        v[svc] = cur;
        return v;
    }
    // RTSP's and ONVIF's switches first check rtsp.enableValid: when the
    // device is on battery a tip is shown, and on Got It RTSP (and for ONVIF,
    // ONVIF too) goes off.
    function npRtspGuard(svc, on) {
        if (net.npSvc("rtsp").enableValid !== false) {
            net.npSwitch(svc, on);
            return;
        }
        var off = null;
        if (svc === "rtsp" && net.npSvc("rtsp").enable)
            off = net.npChange("rtsp", { "enable": false });
        else if (svc === "onvif") {
            off = net.npChange("rtsp", { "enable": false });
            if (net.npSvc("onvif").enable)
                off.onvif = Object.assign({}, net.npSvc("onvif"), { "enable": false });
        }
        confirmDialog.notice = true;
        confirmDialog.title = qsTr("Tip");
        confirmDialog.message = qsTr("This doesn't work on battery. Connect the wired power first.");
        confirmDialog.detail = "";
        confirmDialog.confirmLabel = qsTr("Got It");
        confirmDialog.payload = off ? { action: "feature", name: "netPort", value: off } : null;
        confirmDialog.open();
    }
    function onOf(svc) { return page.ports[svc] ? page.ports[svc].enable === true : false; }
    readonly property var ll: page.feat("localLink")
    readonly property var upnp: page.feat("upnp")
    readonly property var ddns: page.feat("ddns")
    readonly property var p2p: page.feat("p2p")
    readonly property var hyb: page.feat("hybridge")
    // read-only for a non-admin user, a battery camera or a floodlight
    // (localLink range.editable).
    readonly property bool llWritable: page.isAdmin && !(net.ll && net.ll.range && net.ll.range.editable === false)
    // UPnP, UID switch and DDNS (PC builds), Bridge Pattern and Services all
    // sit on that page. An HTTP host has no netPort read: not gated. Only the
    // super admin's General group has it.
    readonly property bool advance: (net.np === null || net.nprng.pageSupported === true)
                                    && page.userRole === "psd-super"
    function ipv4(v) {
        return /^((25[0-5]|2[0-4]\d|1\d{2}|[1-9]?\d)\.){3}(25[0-5]|2[0-4]\d|1\d{2}|[1-9]?\d)$/.test(v);
    }
    function ipError(v, required, other) {
        var t = (v || "").trim();
        if (!t) return required ? qsTr("Can't be blank") : "";
        if (!net.ipv4(t)) return qsTr("Invalid Format");
        if (other !== undefined && net.ipv4((other || "").trim()) && t === other.trim())
            return qsTr("The gateway needs a different address from the device.");
        return "";
    }
    // ---- A Home Hub camera's Wi-Fi (first on its General page) ------------
    HubIpcWifiCard { Layout.fillWidth: true }
    // ---- A standalone camera's / IoT light's Wi-Fi (first on General) -----
    CameraWifiCard { Layout.fillWidth: true }
    // ---- NVR / Home Hub Wi-Fi access point --------------------------------
    WifiApCard { Layout.fillWidth: true }
    SettingsCard {
        id: llCard
        visible: net.ll !== null
        title: qsTr("Network")
        collapsible: true
        stateKey: "network/address"
        summary: net.ll ? [net.ll.type === "DHCP" ? qsTr("DHCP") : qsTr("Static"), net.ll.ip || ""].filter(function (x) { return x; }).join(" · ") : ""
        property var draft: ({})
        function resetDraft() {
            llCard.draft = net.ll ? { type: net.ll.type, ip: net.ll.ip, mask: net.ll.mask, gateway: net.ll.gateway,
                                      dns1: net.ll.dns1, dns2: net.ll.dns2 } : ({});
        }
        Connections {
            target: net
            function onLlChanged() { llCard.resetDraft(); }
        }
        Component.onCompleted: llCard.resetDraft()
        function setField(k, v) { var d = Object.assign({}, llCard.draft); d[k] = v; llCard.draft = d; }
        readonly property bool isStatic: llCard.draft.type === "Static"
        readonly property bool editable: net.llWritable && llCard.isStatic
        readonly property string err: !llCard.isStatic ? ""
            : net.ipError(llCard.draft.ip, true, llCard.draft.gateway) || net.ipError(llCard.draft.mask, true)
              || net.ipError(llCard.draft.gateway, true, llCard.draft.ip)
              || net.ipError(llCard.draft.dns1, false) || net.ipError(llCard.draft.dns2, false)
        readonly property bool unchanged: !net.ll || !llCard.draft.type
            || (llCard.draft.type === "DHCP" && net.ll.type === "DHCP")
            || (llCard.isStatic && net.ll.type === "Static" && llCard.draft.ip === net.ll.ip
                && llCard.draft.mask === net.ll.mask && llCard.draft.gateway === net.ll.gateway
                && llCard.draft.dns1 === net.ll.dns1 && llCard.draft.dns2 === net.ll.dns2)
        EnumRow { label: qsTr("Connection Type")
            enabledCtl: net.llWritable
            options: ["DHCP", "Static"]
            labels: [qsTr("DHCP"), qsTr("Static")]
            value: llCard.draft.type || ""
            onCommit: (v) => llCard.setField("type", v) }
        TextRow { applyLater: true; label: qsTr("IP Address"); enabledCtl: llCard.editable
            value: llCard.draft.ip || ""; onCommit: (v) => llCard.setField("ip", v) }
        TextRow { applyLater: true; label: qsTr("Subnet Mask"); enabledCtl: llCard.editable
            value: llCard.draft.mask || ""; onCommit: (v) => llCard.setField("mask", v) }
        TextRow { applyLater: true; label: qsTr("Gateway"); enabledCtl: llCard.editable
            value: llCard.draft.gateway || ""; onCommit: (v) => llCard.setField("gateway", v) }
        TextRow { applyLater: true; label: qsTr("Preferred DNS"); enabledCtl: llCard.editable
            value: llCard.draft.dns1 || ""; onCommit: (v) => llCard.setField("dns1", v) }
        TextRow { applyLater: true; label: qsTr("Alternate DNS"); enabledCtl: llCard.editable
            value: llCard.draft.dns2 || ""; onCommit: (v) => llCard.setField("dns2", v) }
        InfoRow { label: qsTr("MAC Address"); value: net.ll ? net.ll.mac : "" }
        SettingsItem {
            visible: net.llWritable
            label: qsTr("Apply")
            hint: llCard.err !== "" ? llCard.err
                : !llCard.unchanged ? qsTr("The device may go offline for a moment. If its address changes, edit it in Reolink Client too.")
                : ""
            hintIsWarning: true
            RowLayout {
                spacing: 8
                ActionButton { text: qsTr("Cancel"); enabled: !llCard.unchanged; onClicked: llCard.resetDraft() }
                ActionButton {
                    text: qsTr("Save")
                    primary: true
                    enabled: !llCard.unchanged && llCard.err === ""
                    onClicked: {
                        var d = llCard.draft, dhcp = d.type === "DHCP";
                        // DNS is automatic with DHCP.
                        Devices.writeFeature(page.deviceRow, "localLink", {
                            "type": d.type, "dnsAuto": dhcp,
                            "dns1": (d.dns1 || "").trim(), "dns2": (d.dns2 || "").trim(),
                            "ip": (d.ip || "").trim(), "mask": (d.mask || "").trim(),
                            "gateway": (d.gateway || "").trim() });
                    }
                }
            }
        }
    }
    SettingsCard {
        // The web interface's GetLocalLink (HTTP hosts); a Baichuan device
        // without the Network page shows none.
        visible: net.ll === null && page.val("GetLocalLink","LocalLink","type") !== undefined
        title: qsTr("Connection")
        collapsible: true
        stateKey: "network/connection"
        summary: page.val("GetLocalLink","LocalLink","static","ip") || page.host.addr || ""
        InfoRow { label: qsTr("Connection"); value: page.val("GetLocalLink","LocalLink","activeLink") || "" }
        InfoRow { label: qsTr("Addressing")
            value: page.val("GetLocalLink","LocalLink","type") === "DHCP" ? qsTr("Automatic (DHCP)")
                 : page.val("GetLocalLink","LocalLink","type") !== undefined ? qsTr("Fixed") : "" }
        InfoRow { label: qsTr("IP address"); value: page.val("GetLocalLink","LocalLink","static","ip") || page.host.addr || "" }
        InfoRow { label: qsTr("Gateway"); value: page.val("GetLocalLink","LocalLink","static","gateway") || "" }
        InfoRow { label: qsTr("Subnet mask"); value: page.val("GetLocalLink","LocalLink","static","mask") || "" }
        InfoRow { label: qsTr("MAC address"); value: page.val("GetLocalLink","LocalLink","mac") || "" }
    }
    SettingsCard {
        visible: net.np !== null && net.advance
        title: qsTr("Services")
        collapsible: true
        stateKey: "network/services"
        summary: qsTr("HTTPS, RTSP and the other ways apps reach this device")
        description: qsTr("Ways other apps can reach this device. Reolink Client needs HTTPS and RTSP for PTZ, audio and the live grid.")
        // One group per service, in order.
        Repeater {
            model: [
                { "svc": "server", "show": net.nprng.showServer === true, "title": qsTr("Basic Service"),
                  "des": qsTr("Reolink's basic network services. With this, devices can be accessed via IP."), "sw": false },
                { "svc": "rtmp", "show": net.nprng.showRtmp === true, "title": qsTr("RTMP"),
                  "des": qsTr("Video streaming for older web players that use RTMP."),
                  "sw": net.nprng.supportRtmpEnable === true },
                { "svc": "http", "show": net.nprng.showHttp === true, "title": qsTr("HTTP"),
                  "des": qsTr("Web access to the device, for browsers and other software. (Some devices have no web page and only answer other software.) With HTTPS on and HTTP off, HTTP visitors are sent to HTTPS."),
                  "sw": net.nprng.supportHttpEnable === true },
                { "svc": "https", "show": net.nprng.showHttps === true, "title": qsTr("HTTPS"),
                  "des": qsTr("Encrypted web access to the device, for browsers and other software. (Some devices have no web page and only answer other software.)"),
                  "sw": net.nprng.supportHttpsEnable === true },
                { "svc": "rtsp", "show": net.nprng.supportRtsp === true, "title": qsTr("RTSP"),
                  "des": qsTr("Video streaming to other software, such as VLC or a home automation system."),
                  "sw": net.nprng.supportRtspEnable === true },
                { "svc": "onvif", "show": net.nprng.supportRtsp === true && net.nprng.supportOnvif === true
                                          && (net.nprng.supportRtspEnable !== true || net.npSvc("rtsp").enable === true),
                  "title": qsTr("ONVIF"),
                  "des": qsTr("Lets other camera software find and control the device. It needs RTSP on."),
                  "sw": net.nprng.supportOnvifEnable === true } ]
            ColumnLayout {
                id: svcGroup
                required property var modelData
                readonly property var cur: net.npSvc(modelData.svc)
                readonly property bool inUse: net.npInUse(modelData.svc)
                visible: modelData.show
                Layout.fillWidth: true
                spacing: 0
                SwitchRow { visible: svcGroup.modelData.sw
                    label: svcGroup.modelData.title
                    hint: svcGroup.inUse ? qsTr("Reolink Client connects through this.") : svcGroup.modelData.des
                    enabledCtl: page.isAdmin && !svcGroup.inUse
                    checked: svcGroup.cur.enable === true
                    onCommit: (v) => (svcGroup.modelData.svc === "rtsp" || svcGroup.modelData.svc === "onvif")
                                     ? net.npRtspGuard(svcGroup.modelData.svc, v)
                                     : net.npSwitch(svcGroup.modelData.svc, v) }
                InfoRow { visible: !svcGroup.modelData.sw
                    label: svcGroup.modelData.title
                    hint: svcGroup.inUse ? qsTr("Reolink Client connects through this.") : svcGroup.modelData.des
                    value: " " }
                ActionRow { visible: !svcGroup.modelData.sw || svcGroup.cur.enable === true
                    label: qsTr("Server Port")
                    hint: svcGroup.inUse ? qsTr("%1 · Reolink Client connects through this port.").arg(svcGroup.cur.port)
                                         : String(svcGroup.cur.port)
                    button: qsTr("Edit")
                    enabledCtl: page.isAdmin && !svcGroup.inUse
                    onClicked: portDialog.openFor(svcGroup.modelData.svc, net.np, net.nprng) }
                ActionRow { visible: svcGroup.modelData.svc === "https" && net.nprng.httpsCert === true
                                     && page.feat("httpsCert") !== null
                                     && (!svcGroup.modelData.sw || svcGroup.cur.enable === true)
                    label: qsTr("Certificate Setup")
                    hint: page.feat("httpsCert") && page.feat("httpsCert").certName
                          ? page.feat("httpsCert").certName : qsTr("Default")
                    button: qsTr("Edit")
                    enabledCtl: page.isAdmin
                    onClicked: certDialog.openFor(page.feat("httpsCert")) }
            }
        }
        InfoRow { visible: page.host.transport === "baichuan" && net.npSvc("https").enable === true
            label: qsTr("Use HTTPS in Reolink Client")
            hint: qsTr("This device was added without HTTPS. Right-click it in the sidebar, remove it and add it again to turn on PTZ and audio.")
            hintIsWarning: true }
    }
    SettingsCard {
        id: services
        visible: net.np === null && !page.netWifiOnly
        title: qsTr("Services")
        collapsible: true
        stateKey: "network/services"
        summary: qsTr("HTTPS, RTSP and the other ways apps reach this device")
        description: !page.portsReady ? qsTr("Loading…")
            : Object.keys(page.ports).length === 0 ? qsTr("The device didn't send its service settings. Try again in a moment.")
            : qsTr("Ways other apps can reach this device. Reolink Client needs HTTPS and RTSP for PTZ, audio and the live grid.")
        SwitchRow { visible: page.portsReady && page.ports.https !== undefined
            label: qsTr("HTTPS")
            hint: net.inUse("https") ? qsTr("Port %1 · Reolink Client connects through this").arg(net.portOf("https"))
                                                      : qsTr("Port %1 · secure web access, PTZ and audio").arg(net.portOf("https"))
            enabledCtl: page.isAdmin && !net.inUse("https")
            checked: net.onOf("https")
            onCommit: (v) => v ? Devices.setPortEnabled(page.deviceRow, "https", true) : page.confirmPortOff("https", "HTTPS") }
        SwitchRow { visible: page.portsReady && page.ports.rtsp !== undefined
            label: qsTr("RTSP")
            hint: qsTr("Port %1 · live grid and live audio").arg(net.portOf("rtsp"))
            enabledCtl: page.isAdmin
            checked: net.onOf("rtsp")
            onCommit: (v) => v ? Devices.setPortEnabled(page.deviceRow, "rtsp", true) : page.confirmPortOff("rtsp", "RTSP") }
        SwitchRow { visible: page.portsReady && page.ports.http !== undefined
            label: qsTr("HTTP")
            hint: net.inUse("http") ? qsTr("Port %1 · Reolink Client connects through this").arg(net.portOf("http"))
                                                     : qsTr("Port %1 · unencrypted web access").arg(net.portOf("http"))
            enabledCtl: page.isAdmin && !net.inUse("http")
            checked: net.onOf("http")
            onCommit: (v) => Devices.setPortEnabled(page.deviceRow, "http", v) }
        SwitchRow { visible: page.portsReady && page.ports.onvif !== undefined
            label: qsTr("ONVIF")
            hint: qsTr("Port %1 · for other recording software").arg(net.portOf("onvif"))
            enabledCtl: page.isAdmin
            checked: net.onOf("onvif")
            onCommit: (v) => Devices.setPortEnabled(page.deviceRow, "onvif", v) }
        SwitchRow { visible: page.portsReady && page.ports.rtmp !== undefined
            label: qsTr("RTMP")
            hint: qsTr("Port %1 · for streaming services").arg(net.portOf("rtmp"))
            enabledCtl: page.isAdmin
            checked: net.onOf("rtmp")
            onCommit: (v) => Devices.setPortEnabled(page.deviceRow, "rtmp", v) }
        InfoRow { visible: page.host.transport === "baichuan" && net.onOf("https")
            label: qsTr("Use HTTPS in Reolink Client")
            hint: qsTr("This device was added without HTTPS. Right-click it in the sidebar, remove it and add it again to turn on PTZ and audio.")
            hintIsWarning: true }
    }
    // Advanced Network Settings (UID, DDNS, then HyBridge Mode on an NVR)
    SettingsCard {
        id: advCard
        visible: net.advance && (net.upnp !== null || net.ddns !== null || net.hyb !== null
                                 || (net.p2p !== null && net.p2p.range && net.p2p.range.supportEnable))
                 || net.ddns !== null || net.hyb !== null
        title: qsTr("Advanced Network Settings")
        collapsible: true
        stateKey: "network/advanced"
        summary: [net.upnp !== null ? (net.upnp.enable === true ? qsTr("UPnP on") : qsTr("UPnP off")) : "",
                  net.p2p !== null && net.p2p.range && net.p2p.range.supportEnable === true ? (net.p2p.enable === true ? qsTr("UID on") : qsTr("UID off")) : "",
                  net.ddns !== null ? (net.ddns.enable === true ? qsTr("DDNS on") : qsTr("DDNS off")) : "",
                  net.hyb !== null ? (net.hyb.enable === true ? qsTr("HyBridge on") : qsTr("HyBridge off")) : ""]
                 .filter(function (x) { return x; }).join(" · ")
        SwitchRow { visible: net.upnp !== null
            label: qsTr("UPnP")
            enabledCtl: page.isAdmin
            checked: net.upnp ? net.upnp.enable === true : false
            onCommit: (v) => {
                if (v)
                    page.confirmFeature(qsTr("UPnP"),
                        qsTr("UPnP opens the device's ports on your router. That's fine at home or at work, but not on a public network. Turn it on?"),
                        "", qsTr("OK"), "upnp", { "enable": true });
                else
                    Devices.writeFeature(page.deviceRow, "upnp", { "enable": false });
            } }
        SwitchRow { visible: net.p2p !== null && net.p2p.range !== undefined && net.p2p.range.supportEnable === true
            label: qsTr("Enable UID")
            hint: qsTr("Lets apps reach this device over the internet by its UID.")
            enabledCtl: page.isAdmin
            checked: net.p2p ? net.p2p.enable === true : false
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "p2p", { "enable": v }) }
        SwitchRow { visible: net.ddns !== null
            label: qsTr("Enable DDNS")
            enabledCtl: page.isAdmin
            checked: net.ddns ? net.ddns.enable === true : false
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "ddns", { "enable": v }) }
        SwitchRow { visible: net.hyb !== null
            label: qsTr("HyBridge Mode")
            hint: qsTr("When on, the camera works with the NVR and by itself too.")
            enabledCtl: page.isAdmin
            checked: net.hyb ? net.hyb.enable === true : false
            onCommit: (v) => page.confirmFeature(qsTr("HyBridge Mode"),
                v ? qsTr("The NVR restarts, and its cameras join your router's network, so you can open each one directly. For that you need a camera's password: set one, or look it up in the NVR. Check these points first:")
                  : qsTr("Turning HyBridge Mode off restarts the NVR, which then runs its cameras on a network of its own again. Go ahead?"),
                v ? "• " + qsTr("The NVR is plugged into your router's network.") + "\n• "
                    + qsTr("Your router hands out addresses (DHCP is on).") : "",
                v ? qsTr("Enable") : qsTr("OK"), "hybridge", { "enable": v }) }
    }
    // DDNS settings, shown while DDNS is on.
    SettingsCard {
        id: ddnsCard
        visible: net.advance && net.ddns !== null && net.ddns.enable === true
        title: qsTr("DDNS Settings")
        collapsible: true
        stateKey: "network/ddns"
        summary: net.ddns ? net.ddns.domainName || "" : ""
        property var draft: ({})
        property string confirm: ""
        property bool tried: false
        function resetDraft() {
            ddnsCard.draft = net.ddns ? { type: net.ddns.type, domainName: net.ddns.domainName,
                                          userName: net.ddns.userName, password: net.ddns.password } : ({});
            ddnsCard.confirm = "";
            ddnsCard.tried = false;
        }
        Connections {
            target: net
            function onDdnsChanged() { ddnsCard.resetDraft(); }
        }
        Component.onCompleted: ddnsCard.resetDraft()
        function setField(k, v) { var d = Object.assign({}, ddnsCard.draft); d[k] = v; ddnsCard.draft = d; }
        readonly property var rng: net.ddns && net.ddns.range ? net.ddns.range : ({})
        // Only characters from the list.
        function onlyFrom(v, list) {
            for (var i = 0; i < v.length; i++) if (list.indexOf(v[i]) < 0) return false;
            return v.length > 0;
        }
        function domainError(v) {
            v = v || "";
            if (rng.domainChars && onlyFrom(v, rng.domainChars)) return "";
            if (v.length < 1 || v.length > (rng.domainMax || 127)) return qsTr("Invalid Format");
            return v.trim() ? "" : qsTr("Can't be blank");
        }
        function textError(v, max) {
            v = v || "";
            if (v.length > max || (rng.forbidden && onlyFrom(v, rng.forbidden))) return qsTr("Invalid Format");
            return v.trim() ? "" : qsTr("Can't be blank");
        }
        readonly property string err: domainError(draft.domainName) || textError(draft.userName, rng.userMax || 127)
            || textError(draft.password, rng.passwordMax || 127)
            || (draft.password !== confirm ? qsTr("The two passwords do not match") : "")
        function typeLabel(t) {
            return t === "no-ip" ? qsTr("NO-IP") : t === "dyndns" ? qsTr("DynDNS") : t;
        }
        EnumRow { label: qsTr("Server Type")
            enabledCtl: page.isAdmin
            options: ddnsCard.rng.types || []
            labels: (ddnsCard.rng.types || []).map(ddnsCard.typeLabel)
            value: ddnsCard.draft.type || ""
            onCommit: (v) => ddnsCard.setField("type", v) }
        TextRow { applyLater: true; label: qsTr("Server Domain Name"); enabledCtl: page.isAdmin
            placeholder: qsTr("Please enter"); value: ddnsCard.draft.domainName || ""
            onCommit: (v) => ddnsCard.setField("domainName", v) }
        TextRow { applyLater: true; label: qsTr("Username"); enabledCtl: page.isAdmin
            placeholder: qsTr("Please enter"); value: ddnsCard.draft.userName || ""
            onCommit: (v) => ddnsCard.setField("userName", v) }
        TextRow { applyLater: true; label: qsTr("Password"); enabledCtl: page.isAdmin; secret: true
            placeholder: qsTr("Please enter"); value: ddnsCard.draft.password || ""
            onCommit: (v) => ddnsCard.setField("password", v) }
        TextRow { applyLater: true; label: qsTr("Confirm Password"); enabledCtl: page.isAdmin; secret: true
            placeholder: qsTr("Please enter"); value: ddnsCard.confirm
            onCommit: (v) => ddnsCard.confirm = v }
        SettingsItem {
            visible: page.isAdmin
            label: qsTr("Apply")
            hint: ddnsCard.tried ? ddnsCard.err : ""
            hintIsWarning: true
            RowLayout {
                spacing: 8
                ActionButton { text: qsTr("Cancel"); onClicked: ddnsCard.resetDraft() }
                ActionButton {
                    text: qsTr("Save")
                    primary: true
                    onClicked: {
                        ddnsCard.tried = true;
                        if (ddnsCard.err !== "")
                            return;
                        var d = ddnsCard.draft;
                        Devices.writeFeature(page.deviceRow, "ddns", { "enable": true, "type": d.type,
                            "domainName": d.domainName, "userName": d.userName, "password": d.password });
                    }
                }
            }
        }
    }
    // ---- SNMP -------------------------------------------------------------
    SnmpCard { Layout.fillWidth: true }
}
