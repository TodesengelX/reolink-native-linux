import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core
import "../components/TimeText.js" as TimeText
import "settings/StreamTable.js" as StreamTable

// Settings, split by what a change affects:
//   Camera         the camera picked at the top of the rail (image, video, …)
//   NVR            the selected camera's NVR, shared by all its cameras
//   This computer  Reolink Client itself; changes no device
// A standalone camera has no NVR group: its device-wide sections sit under
// Camera. Each section loads its Get* commands (HTTP) and/or native Baichuan
// configs when shown; every control saves on change.
Item {
    id: page

    property int deviceRow: -1
    // Start Recording in Sports Mode opens the camera's live view; toasts go
    // to the window's.
    signal openLive(int row)
    signal openLivePtz(int row, string tab) // the camera alone, its PTZ panel on that tab
    signal toastRequested(string message)
    // Sports Mode status (cmd-860 pushes, Devices.sportWatchStatus) while a
    // camera with the cmd-199 bit is shown. While it records, the settings
    // are only the status card and the device info.
    property var sportStatus: ({})
    readonly property bool sportActive: sportStatus.valid === true && sportStatus.status !== undefined
                                        && sportStatus.status !== 0
    property int sportWatchRow: -1
    function syncSportWatch() {
        var want = deviceRow >= 0 && Devices.cameraInfo(deviceRow).capSportRecord === true ? deviceRow : -1;
        if (want === sportWatchRow)
            return;
        if (sportWatchRow >= 0)
            Devices.sportWatchStatus(sportWatchRow, false);
        sportWatchRow = want;
        if (want >= 0)
            Devices.sportWatchStatus(want, true);
        sportStatus = want >= 0 ? Devices.sportStatus(want) : ({});
    }
    // Page-wide reads (the sport state; the role and entry gates in
    // syncAdmin and what follows them; the scene probe; the battery mode a
    // pending write waits for) go out with Devices.fetchFeature, not
    // readFeature: they must survive a section change, so they carry no
    // section scope and are never dropped.
    function fetchSport() {
        if (page.sportActive && page.deviceRow >= 0)
            Devices.fetchFeature(page.deviceRow, "sportRecord");
    }
    onSportActiveChanged: { fetchSport(); if (sportActive && !shown(category)) showFirst(); }
    Component.onDestruction: if (sportWatchRow >= 0) Devices.sportWatchStatus(sportWatchRow, false)
    Connections {
        target: Devices
        function onSportStatusChanged(row) {
            if (row === page.sportWatchRow)
                page.sportStatus = Devices.sportStatus(row);
        }
    }
    // Detailed log (Settings → General): what the user did, so a log shows
    // which page or camera was up when something went wrong.
    function camName(row) { return row >= 0 ? (Devices.cameraInfo(row).name || ("row " + row)) : "none"; }
    onDeviceRowChanged: { Logs.uiDebug(["settings: device", camName(deviceRow)].join(" ")); syncSportWatch(); batteryTitlePower = false; pirPowered = false; scenesFailed = false; privacyOn = false; batteryDiyPending = null; }
    // A new section opens at its top, not at the last one's scroll position.
    onCategoryChanged: { contentFlick.contentY = 0; Logs.uiDebug(["settings:", category].join(" ")); }
    // Sections before 0.3.7 (Picture, On-screen text, Video & audio) are
    // now parts of Display and Sounds; their old keys still open them.
    function sectionKey(key) {
        return key === "image" || key === "encoding" ? "display" : key;
    }
    property string category: (typeof initialSettingsSection !== "undefined" && initialSettingsSection.length > 0)
                              ? sectionKey(initialSettingsSection) : "display"
    property var settings: ({})      // cmd -> value map from the last HTTP fetch
    property bool isAdmin: false
    property string loadNote: ""     // "Loading…" / what couldn't be read
    // The page's reads go through Devices.pageRead under this scope (camera
    // and section): when it changes, reads of the old one still waiting for
    // a device session are dropped, and their results are ignored here.
    readonly property string readScope: page.deviceRow + "|" + page.category
    // How many card columns a section lays out (CardMasonry): the page's
    // columns, less the one Display's preview takes beside them.
    readonly property int sectionColumns: contentArea.cardColumns - (contentArea.previewBeside ? 1 : 0)
    function readFeature(row, name, args) {
        Devices.pageRead(page.readScope, row, { "kind": "feature", "name": name, "args": args || ({}) });
    }
    function readBcConfig(row, cmdId, reqBody, lens) {
        Devices.pageRead(page.readScope, row, { "kind": "bc", "cmdId": cmdId, "reqBody": reqBody || "",
                                                "lens": lens === undefined ? -1 : lens });
    }
    function readAlerts(row) { Devices.pageRead(page.readScope, row, { "kind": "alerts" }); }
    function readPorts(row) { Devices.pageRead(page.readScope, row, { "kind": "ports" }); }
    // Reads of this scope that failed because the device couldn't be reached
    // (busy NVR, dropped network), keyed by camera and exactly what was read.
    // Retry asks each once more, the same way; a later answer to the same
    // read takes it off the list.
    property var unreachableReads: ({})
    onReadScopeChanged: unreachableReads = ({})
    function readKey(read) {
        return read.hostId + "|" + read.channel + "|"
               + JSON.stringify([read.kind, read.name, read.args, read.cmdId, read.reqBody, read.lens]);
    }
    function retryUnreachable() {
        var reads = page.unreachableReads;
        page.unreachableReads = ({});
        for (var k in reads) {
            var r = reads[k];
            // The camera's row now: rows move when hosts come and go.
            var row = Devices.rowOfHostChannel(r.hostId, r.channel);
            if (row < 0)
                continue;
            Devices.pageRead(page.readScope, row, { "kind": r.kind, "name": r.name, "args": r.args,
                                                    "cmdId": r.cmdId, "reqBody": r.reqBody, "lens": r.lens });
        }
    }
    property string saveState: ""    // "" | saving | saved | error
    property string saveError: ""
    property var camera: ({})        // Devices.cameraInfo(deviceRow)
    property var host: ({})          // Devices.hostInfo(camera.hostId)
    property var ports: ({})         // fetchPorts: { https: {enable, port}, … }
    property bool portsReady: false

    readonly property bool isNvr: host.kind === "nvr"
    // The user list's entry for the login; level admin -> psd-super for the
    // account named admin, else psd-admin; other levels psd-normal; psd-super
    // when the list can't be read. Picks the settings template. Until the
    // list answers (a failed read can't be told from a device not ready yet,
    // so it isn't kept), the login's own level stands in. hostIsHub: the same
    // reply's range.homeHub. "" while the device isn't up yet: nothing is
    // hidden then.
    property var roleCfg: null       // { hostId, role, hub }
    property bool hostUp: false
    property var roleAsked: ({})     // hostId -> list reads asked
    // The camera entries' own gates, for the camera row; null until read.
    property var entryCfg: null      // { row, gates }
    property var entryAsked: ({})    // row -> reads asked
    readonly property var entryGates: entryCfg && entryCfg.row === deviceRow ? entryCfg.gates : null
    // The device entries' ability gates (hostEntryGates), per host.
    property var hostEntryCfg: null  // { hostId, gates }
    readonly property var hostGates: hostEntryCfg && hostEntryCfg.hostId === camera.hostId ? hostEntryCfg.gates : null
    // A hub admin (not super) reaches Network only for the camera's Wi-Fi.
    readonly property bool hubCamNetOnly: hostIsHub && userRole !== "" && userRole !== "psd-super"
    // The light's General page has only Wi-Fi among the network pages; a hub
    // admin has only the camera's Wi-Fi.
    readonly property bool netWifiOnly: hubCamNetOnly || isIotLight
    readonly property string userRole: roleCfg && roleCfg.hostId === camera.hostId ? roleCfg.role
        : !hostUp ? "" : !isAdmin ? "psd-normal"
        : Devices.loginUserAt(deviceRow) === "admin" ? "psd-super" : "psd-admin"
    readonly property bool hostIsHub: roleCfg !== null && roleCfg.hostId === camera.hostId && roleCfg.hub
    // A Wi-Fi repeater's login (device type 14): gives it the "repeater"
    // template whatever the user's role.
    readonly property bool isRepeater: camera.deviceType === 14
    onIsRepeaterChanged: if (!page.shown(page.category)) Qt.callLater(page.showFirst)
    // An IoT light's login (device type 11): the "light" template and its
    // home page.
    readonly property bool isIotLight: camera.deviceType === 11
    // "" until the role is known.
    readonly property bool lightSuper: page.userRole === "" || page.userRole === "psd-super"
    onIsIotLightChanged: if (!page.shown(page.category)) Qt.callLater(page.showFirst)
    function takeRole(row, value, supported) {
        if (!supported || !value || !value.user)
            return;
        var hostId = Devices.cameraInfo(row).hostId;
        var login = Devices.loginUserAt(row);
        var role = "psd-normal";
        for (var i = 0; i < value.user.length; i++)
            if (value.user[i].userName === login)
                role = value.user[i].userLevel === "admin" ? (login === "admin" ? "psd-super" : "psd-admin") : "psd-normal";
        page.roleCfg = { "hostId": hostId, "role": role,
                         "hub": !!(value && value.range && value.range.homeHub === true) };
    }
    readonly property bool isStream: camera.kind === "stream"
    readonly property string cameraName: camera.name || ""
    readonly property string hostName: host.name || ""

    function syncAdmin() {
        page.isAdmin = page.deviceRow >= 0 ? Devices.isAdminAt(page.deviceRow) : false;
        var ci = page.deviceRow >= 0 ? Devices.cameraInfo(page.deviceRow) : ({});
        page.hostUp = ci.online === true && ci.kind !== "stream";
        // The gate and role reads go out only while the page is shown;
        // showing it runs this again.
        if (!page.visible)
            return;
        if (page.hostUp && !(page.entryCfg && page.entryCfg.row === page.deviceRow)) {
            var en = page.entryAsked[page.deviceRow] || 0;
            if (en < 3) {
                var ea = Object.assign({}, page.entryAsked);
                ea[page.deviceRow] = en + 1;
                page.entryAsked = ea;
                Devices.fetchFeature(page.deviceRow, "entryGates");
            }
        }
        // The user list for the role: once the device is up, a few tries.
        if (page.hostUp && !(page.roleCfg && page.roleCfg.hostId === ci.hostId)) {
            var n = page.roleAsked[ci.hostId] || 0;
            if (n < 3) {
                var a = Object.assign({}, page.roleAsked);
                a[ci.hostId] = n + 1;
                page.roleAsked = a;
                Devices.fetchFeature(page.deviceRow, "userCfg");
            }
        }
        if (page.hostUp && !(page.hostEntryCfg && page.hostEntryCfg.hostId === ci.hostId)) {
            var hn = page.roleAsked["g" + ci.hostId] || 0;
            if (hn < 3) {
                var ha = Object.assign({}, page.roleAsked);
                ha["g" + ci.hostId] = hn + 1;
                page.roleAsked = ha;
                Devices.fetchFeature(page.deviceRow, "hostEntryGates");
            }
        }
    }

    // Called from the sidebar's Settings action: focus this device row.
    function showDevice(row) {
        if (row >= 0 && row < Devices.count) {
            // Save a field still being edited to the camera it belongs to,
            // before the row changes under it.
            page.commitEdits();
            deviceCombo.currentIndex = row;
            if (scopeOf(page.category) === "app")
                page.category = "display";
            // Load it again even when it's the row already shown.
            page.stale = true;
            Qt.callLater(page.loadIfShown);
        }
    }

    property var held: null // the shown camera, while rows are being replaced
    function followCamera(hostId, channel, gates) {
        var row = Devices.rowOfHostChannel(hostId, channel);
        // What is kept per row may be another camera's now; the shown one's
        // gates move with it.
        page.entryCfg = gates !== null && row >= 0 && Devices.channelOf(row) === channel ? { "row": row, "gates": gates } : null;
        page.entryAsked = ({});
        if (row < 0) // the device itself was deleted
            row = Math.min(deviceCombo.currentIndex, Devices.count - 1);
        if (deviceCombo.currentIndex !== row)
            deviceCombo.currentIndex = row;
        page.deviceRow = row;
        page.refreshCamera();
        page.stale = true;
        Qt.callLater(page.loadIfShown);
    }

    function refreshCamera() {
        page.camera = page.deviceRow >= 0 ? Devices.cameraInfo(page.deviceRow) : ({});
        page.host = page.camera.hostId !== undefined ? Devices.hostInfo(page.camera.hostId) : ({});
    }

    // scope: camera | nvr | app. `cmds` are the HTTP Get* commands it loads.
    // Smart Detection, Display, Sounds, Light (then Recording). Set whenever
    // a batteryInfo read answers.
    property bool batteryTitlePower: false
    // The PIR entry hides on mains power, kept across categories and
    // refreshed by every batteryInfo read.
    property bool pirPowered: false
    // Run with the settings list (when entryGates says scenes) and again on
    // opening the page; a failed read of its own (config, scene list, status,
    // then the V2 or V1 schedule) sets support false and the Scenes entry
    // hides.
    property bool scenesFailed: false
    property var scenesPending: ({})
    property string scenesSched: ""
    // Privacy Mode on: the camera's settings shrink to the Privacy Mode
    // switch and the device info. Read with the entry gates and after each
    // privacyMode read.
    property bool privacyOn: false
    onPrivacyOnChanged: if (!shown(category)) showFirst()
    function probeScenes() {
        page.scenesFailed = false;
        page.scenesSched = "";
        page.scenesPending = { "sceneMode": true, "sceneIdList": true, "sceneStatus": true };
        Devices.fetchFeature(page.deviceRow, "sceneMode");
        Devices.fetchFeature(page.deviceRow, "sceneIdList");
        Devices.fetchFeature(page.deviceRow, "sceneStatus");
    }
    readonly property var categories: [
        // RepeaterSection. Users (login lock, users) stays before About &
        // maintenance (device info, reboot, restore), unlike's order.
        { key: "repeater",  scope: "camera", icon: "nav-network",   label: qsTr("Repeater"),           cmds: [] },
        // The IoT light's home page; LightHomeSection.
        { key: "lightHome", scope: "camera", icon: "nav-light",     label: qsTr("Light"),              cmds: [] },
        // The IoT light's MD row; LightMdSection.
        { key: "lightMd",   scope: "camera", icon: "nav-detection", label: qsTr("Motion Detection"),   cmds: [] },
        // The IoT light's Audio row; LightAudioSection.
        { key: "lightAudio", scope: "camera", icon: "volume-on",    label: qsTr("Sounds"),             cmds: [] },
        { key: "privacy",   scope: "camera", icon: "nav-general",   label: qsTr("Privacy Mode"),       cmds: [] },
        { key: "scenes",    scope: "camera", icon: "nav-general",   label: qsTr("Scenes"),             cmds: [] },
        { key: "detection", scope: "camera", icon: "nav-detection", label: qsTr("Smart detection"),    cmds: [] },
        // PIR comes after Detection on every camera template. PirSection.
        { key: "pir",       scope: "camera", icon: "nav-detection", label: qsTr("PIR Motion Sensor"),  cmds: [] },
        { key: "battery",   scope: "camera", icon: "battery",       label: qsTr("Battery"),            cmds: [] },
        { key: "display",   scope: "camera", icon: "nav-picture",   label: qsTr("Display"),            cmds: ["GetEnc", "GetOsd", "GetIsp"] },
        { key: "sounds",    scope: "camera", icon: "volume-on",     label: qsTr("Sounds"),             cmds: ["GetEnc"] },
        { key: "light",     scope: "camera", icon: "nav-light",     label: qsTr("Light"),              cmds: ["GetWhiteLed"] },
        { key: "chime",     scope: "camera", icon: "nav-chime",     label: qsTr("Chime"),              cmds: [] },
        // Tracking, patrol, focus settings; PtzSection.
        { key: "ptz",       scope: "camera", icon: "ptz",           label: qsTr("PTZ"),                cmds: [] },
        { key: "recording", scope: "camera", icon: "nav-recording", label: qsTr("Recording"),          cmds: [] },
        // Surveillance Rule, after the Display / Audio / Light / Chime group;
        // ArmingRulesSection.
        { key: "rules",     scope: "camera", icon: "nav-recording", label: qsTr("Surveillance Rule"),  cmds: [] },
        // A lone camera, super user or admin; SmartLinkingSection.
        { key: "linking",   scope: "camera", icon: "nav-light",     label: qsTr("Smart Linking"),      cmds: [] },
        // NVR / hub, super admin; CamerasSection.
        { key: "cameras",   scope: "nvr",    icon: "nav-video",   label: qsTr("Cameras"),            cmds: [] },
        { key: "hubAudio",  scope: "nvr",    icon: "volume-on",     label: qsTr("Audio"),              cmds: [] },
        { key: "network",   scope: "nvr",    icon: "nav-network",   label: qsTr("Network"),            cmds: ["GetLocalLink"] },
        { key: "notifications", scope: "nvr", icon: "siren",       label: qsTr("Notifications"),      cmds: [] },
        { key: "reoNeura",  scope: "nvr",    icon: "nav-detection", label: qsTr("ReoNeura"),           cmds: [] },
        { key: "storage",   scope: "nvr",    icon: "nav-storage",   label: qsTr("Storage"),            cmds: ["GetHddInfo"] },
        { key: "nvrRecord", scope: "nvr",    icon: "nav-recording", label: qsTr("Record"),             cmds: [] },
        { key: "users",     scope: "nvr",    icon: "nav-users",     label: qsTr("Users"),              cmds: ["GetUser"] },
        { key: "time",      scope: "nvr",    icon: "nav-time",      label: qsTr("Date & time"),        cmds: ["GetTime", "GetNtp"] },
        { key: "system",    scope: "nvr",    icon: "nav-about",     label: qsTr("About & maintenance"), cmds: ["GetDevInfo"] },
        { key: "general",   scope: "app",    icon: "nav-general",   label: qsTr("General"),            cmds: [] }
    ]
    function catOf(key) {
        for (var i = 0; i < categories.length; i++)
            if (categories[i].key === key) return categories[i];
        return categories[0];
    }
    function scopeOf(key) { return catOf(key).scope; }
    function labelOf(key) {
        // "Power" when the camera reports its supply, else "Battery".
        if (key === "battery")
            return page.batteryTitlePower ? qsTr("Power") : qsTr("Battery");
        // a camera with only the feature track.
        if (key === "ptz" && page.entryGates !== null && page.entryGates.autoFraming === true)
            return qsTr("Auto Framing");
        // The one light's name, else "Light".
        if (key === "light" && page.entryGates !== null) {
            var t = page.entryGates.lightTitle;
            return t === "ir" ? qsTr("Infrared Lights") : t === "spot" ? qsTr("Spotlight")
                 : t === "flood" ? qsTr("Floodlight") : t === "power" ? qsTr("Status LED")
                 : t === "tip" ? qsTr("Indicator light") : t === "button" ? qsTr("Button Ring Light") : qsTr("Light");
        }
        if (key === "light")
            return page.camera.lightType === "floodlight" ? qsTr("Floodlight")
                 : page.camera.lightType === "spotlight" ? qsTr("Spotlight") : qsTr("Light");
        return catOf(key).label;
    }
    // The open section left the list (the role answered): open the first
    // one still listed.
    function showFirst() {
        // Also called later, when the page may be fine again (a recorder's
        // rows were replaced and the shown camera is back).
        if (page.held !== null || page.shown(page.category))
            return;
        for (var i = 0; i < page.categories.length; i++) {
            var c = page.categories[i];
            if (c.scope !== "app" && page.shown(c.key)) {
                page.go(c.key);
                return;
            }
        }
        page.go("general");
    }
    onUserRoleChanged: if (!page.shown(page.category)) Qt.callLater(page.showFirst)
    onHostIsHubChanged: if (!page.shown(page.category)) Qt.callLater(page.showFirst)
    onEntryGatesChanged: if (!page.shown(page.category)) Qt.callLater(page.showFirst)
    onHostGatesChanged: if (!page.shown(page.category)) Qt.callLater(page.showFirst)
    onScenesFailedChanged: if (!page.shown(page.category)) Qt.callLater(page.showFirst)
    // Which settings a password login gets. Camera pages (Detection, Display, Audio,
    // Light) are psd-super and psd-admin on every template; a Home Hub's own
    // page is psd-super only (its admin and normal templates are empty).
    // Network: NVR every role, IPC super/admin; Email/FTP/Buzzer: super/admin
    // (gated inside Notifications, which also holds this computer's pop-ups);
    // Storage: NVR super/admin, IPC super; Every role; Every role.
    function shown(key) {
        var r = page.userRole;
        // Device Info, Signal Source, Administration (login lock, users,
        // reboot, restore) for every role.
        if (page.isRepeater)
            return key === "repeater" || key === "system" || key === "users" || key === "general";
        if (key === "repeater")
            return false;
        // The home page; MD and DC Output (a card on the home page) only;
        // (Wi-Fi, Email, Tutorial) = Email in Notifications. Users, date and
        // time, upgrade, reboot, restore = Users, Date & time and About &
        // maintenance. Never shown. (every role) = the Wi-Fi card on Network.
        // Audio = lightAudio; the Status LED card on the home page.
        if (page.isIotLight)
            return key === "lightHome" || key === "system" || key === "users" || key === "general"
                   || (key === "network" && (page.hostGates === null || page.hostGates.wifi === true))
                   || key === "notifications" || key === "time" || ((key === "lightMd" || key === "lightAudio") && page.lightSuper);
        if (key === "lightHome" || key === "lightMd" || key === "lightAudio")
            return false;
        // Sports Mode on: only the device info stays. Behind an NVR / hub
        // only the camera's own pages go.
        if (page.sportActive && key !== "system" && key !== "general"
                && (!page.isNvr || page.scopeOf(key) === "camera"))
            return false;
        if (key === "privacy")
            return page.privacyOn && (r === "" || r === "psd-super" || r === "psd-admin");
        if (page.privacyOn && key !== "system" && key !== "general"
                && (!page.isNvr || page.scopeOf(key) === "camera"))
            return false;
        // The entry lives in the Home Hub profile only.
        if (key === "reoNeura")
            return page.hostIsHub && (r === "" || r === "psd-super") && page.hostGates !== null
                   && (page.hostGates.crossCamera === true || page.hostGates.aiAlarmSample === true);
        if (key === "hubAudio")
            return page.isNvr && page.hostIsHub && (r === "" || r === "psd-super")
                   && page.hostGates !== null && page.hostGates.hubAudio === true;
        // super / admin templates.
        if (key === "battery")
            return page.entryGates !== null && page.entryGates.battery === true
                   && (r === "" || r === "psd-super" || r === "psd-admin"
                       || (page.isNvr && page.hostIsHub));
        // Iot.ver (host <IOTLink> bit 0), lone cameras.
        if (key === "linking")
            return (r === "" || r === "psd-super" || r === "psd-admin") && !page.isNvr
                   && page.camera.kind === "camera" && page.hostGates !== null && page.hostGates.iotLink === true;
        if (r === "")
            return true;
        var sup = r === "psd-super", adm = sup || r === "psd-admin";
        var dev = page.isNvr ? (page.hostIsHub ? "hub" : "nvr") : "ipc";
        switch (key) {
        case "display":
            return adm;
        case "detection": case "sounds": case "light": case "recording":
            return adm && (page.entryGates === null || page.entryGates[key] === true);
        case "scenes":
            // psd-super and psd-admin on a lone camera (entryGates).
            return adm && page.entryGates !== null && page.entryGates.scenes === true && !page.scenesFailed;
        case "cameras":
            // A hub has no ability for it: its super admin's.
            return sup && (dev === "hub" || (dev === "nvr" && page.hostGates !== null
                   && (page.hostGates.cameraManage === true || page.hostGates.autoAdd === true)));
        case "ptz":
            // Stays open while another camera's gates are read.
            return adm && (page.entryGates !== null ? page.entryGates.ptz === true : page.category === "ptz");
        case "rules":
            return adm && page.entryGates !== null && page.entryGates.rules === true;
        case "pir":
            return adm && page.entryGates !== null && page.entryGates.pir === true && !page.pirPowered;
        case "chime":
            // Doorbells only.
            return adm && page.entryGates !== null && page.entryGates.chime === true;
        case "network":
            // A Home Hub camera's Wi-Fi.
            if (dev === "hub" && adm && page.entryGates !== null && page.entryGates.hubIpcWifi === true)
                return true;
            if (!(dev === "hub" ? sup : dev === "nvr" ? true : adm))
                return false;
            if (dev !== "hub" && dev !== "nvr" && page.hostGates !== null && page.hostGates.wifi === true)
                return true;
            return page.hostGates === null || page.hostGates.netLocal === true
                   || (sup && page.hostGates.netAdvance === true);
        case "notifications":
            // Also holds this computer's Event Notifications; the device
            // cards inside follow the template (NotificationsSection).
            return true;
        case "nvrRecord":
            return dev === "nvr" && adm;
        case "storage":
            return (dev === "nvr" ? adm : sup) && (page.hostGates === null || page.hostGates.storage === true);
        case "users":
            return dev === "hub" ? sup : true;
        case "time":
            return sup;
        default:
            return true;
        }
    }
    // Device-wide sections of a standalone camera live under Camera.
    readonly property string effectiveScope: {
        var s = scopeOf(page.category);
        return s === "nvr" && !page.isNvr ? "camera" : s;
    }
    readonly property color scopeColor: effectiveScope === "nvr" ? Theme.scopeNvr
                                      : effectiveScope === "app" ? Theme.scopeApp : Theme.scopeCamera

    function cmdsFor(key) {
        if (key === "light" && page.camera.capLight !== true)
            return [];   // no spotlight or floodlight to read
        return catOf(key).cmds;
    }
    property bool fetched: false
    function has(cmd) { return page.settings.hasOwnProperty(cmd); }

    // Alert enables (email/ftp) come over native Baichuan — keys
    // ok/email/ftp, each 0/1 or -1. Empty until loaded.
    property var alerts: ({})
    // Image config over Baichuan (cmd 26 flat map, values as strings).
    property var img: ({})
    // Feature ispScene per scene (dayColor / nightBw / nightColor).
    property var ispScenes: ({})
    // Structured Baichuan features (Devices.fetchFeature): name -> { value, supported }.
    property var features: ({})
    // Storage: the overwrite setting comes from the record config of channel
    // 0, so it is read from that camera's row; disks being formatted, by
    // "number-type".
    property var storageRec: null
    // The time lapse cfg (channel 0) for the Storage page's overwrite switch.
    property var storageTl: null
    property int storageRecRow: -1
    property var storageBusy: ({})
    property string storageNote: ""
    property bool storageNoteError: false
    property bool storageEjecting: false
    // The Administration actions' result line.
    property string systemNote: ""
    property bool systemNoteError: false
    // The recommendation ids the user chose "Don't remind me again" for, per
    // device (keyed by uuid).
    Settings { id: recommendStore; category: "recordScheduleRecommend" }
    function recommendIgnored() {
        try { return JSON.parse(recommendStore.value(String(page.camera.hostId), "[]")); }
        catch (e) { return []; }
    }
    property int recommendIgnoreRev: 0
    function ignoreRecommend(id) {
        var ids = page.recommendIgnored();
        if (typeof id !== "number" || ids.indexOf(id) >= 0)
            return;
        ids.push(id);
        recommendStore.setValue(String(page.camera.hostId), JSON.stringify(ids));
        page.recommendIgnoreRev++;
    }
    function recordRow0() {
        var rows = Devices.rowsOfHost(page.camera.hostId);
        for (var i = 0; i < rows.length; i++)
            if (Devices.channelOf(rows[i]) === 0) return rows[i];
        return page.deviceRow;
    }
    // The NVR's per-camera buzzer tasks (feature buzzerTask): row -> { value, supported }.
    property var buzzerTasks: ({})
    // Row -> { value, supported }.
    property var buzzerMd: ({})
    // The NVR's per-camera email and FTP sources, by feature: name -> row ->
    // { value, supported }. Email: emailTask, else mdAlarmEmail, else
    // rfAlarmEmail; FTP: ftpTask. (Phone push settings stay in the phone app:
    // Reolink Client neither shows nor writes them.) Webhook on a camera
    // behind an NVR / hub: its own channel's config.
    readonly property var camFeatureNames: ["emailTask", "mdAlarmEmail", "rfAlarmEmail", "ftpTask",
                                            "webhookCh", "webhookNotifyCh", "tamperAlarm"]
    property var camFeat: ({})
    // The other channels' recordSchedule values (row -> value), for the
    // record schedule's channel sync on an NVR / hub camera.
    property var recSchedules: ({})

    function camMap(name) { return page.camFeat[name] || ({}); }
    // A legacy schedule replaces the timeTable, a version-2 one merges into
    // it by type.
    function writeSchedules(feature, writes, legacy) {
        for (var i = 0; i < writes.length; i++) {
            var w = writes[i];
            var cur = feature === "buzzerTask" ? page.buzzerTasks[w.row] : page.camMap(feature)[w.row];
            var full = cur && cur.value ? (cur.value.timeTable || []) : [];
            var tt = legacy ? w.timeTable : full.map(function(e) {
                for (var j = 0; j < w.timeTable.length; j++)
                    if (w.timeTable[j].type === e.type) return w.timeTable[j];
                return e;
            });
            Devices.writeFeature(w.row, feature, { "timeTable": tt });
        }
    }
    function feat(name) { var f = page.features[name]; return f && f.supported ? f.value : null; }
    // Out-of-View Detection on; read for the page's own device only.
    function pirOutOfViewOn(row) {
        var p = row === page.deviceRow ? page.feat("pirMotion") : null;
        return p !== null && p.enable === true;
    }
    // A lone camera paired with HomeKit (the read is gated on homeKitInfo.ver
    // > 0).
    readonly property bool homeKitPaired: {
        var h = page.feat("homeKitInfo");
        return !page.isNvr && h !== null && h.isPaired === true;
    }
    function humanizeSeconds(s) { return TimeText.words(s); }
    // The alarm type names for the light pages
    function typeName(t, motor) {
        if (t === "vehicle" && motor === true) return qsTr("Motor Vehicles");
        var m = { "people": qsTr("Person"), "vehicle": qsTr("Vehicle"), "animal": qsTr("Animal"),
                  "dogCat": qsTr("Animal"), "nonMotorVehicle": qsTr("Non-motorized Vehicles"),
                  "movementDetect": qsTr("Out of View Event"), "package": qsTr("Package"),
                  "crossline": qsTr("Line Crossing Alert"), "intrusion": qsTr("Zone Intrusion Alert"),
                  "loitering": qsTr("Zone Loitering Alert"), "legacy": qsTr("Forgotten Object"),
                  "loss": qsTr("Object Removal") };
        return m[t] || t;
    }
    // A lone camera (range.ipc, task listed in its ipcTask) reads word 0, a
    // hub camera (range.hub) its channel's. undefined = not scene-controlled.
    // The sceneMode / sceneStatus features are fetched for lone and hub
    // cameras only. The same reading as the PTZ panel's tracking switch.
    readonly property var sceneTaskBits: ({ "record": 0, "ftp": 1, "email": 2, "audio": 4, "linkage": 5, "light": 8 })
    // The scene config is in force for this task (scene mode on and
    // scheduled; an IPC lists the task).
    function sceneConfigActive(task) {
        var sc = page.feat("sceneMode");
        if (sc === null || !sc.range || sc.enable !== true || sc.range.supportSchedule !== true)
            return false;
        return sc.range.ipc === true ? (sc.ipcTask || []).indexOf(task) >= 0 : sc.range.hub === true;
    }
    function sceneTaskOf(task, channel) {
        var sc = page.feat("sceneMode"), st = page.feat("sceneStatus");
        if (sc === null || !sc.range || sc.enable !== true || sc.range.supportSchedule !== true)
            return undefined;
        if (sc.range.ipc === true ? (!sc.ipcTask || sc.ipcTask.indexOf(task) < 0) : sc.range.hub !== true)
            return undefined;
        // "disarm" is off before any ipcTask is read; a hub camera falls back
        // to its own store, which the same host-level 621 fills: word 0.
        var bit = page.sceneTaskBits[task];
        function read(status, index) {
            if (status === null || status.name === undefined)
                return undefined;
            if (status.name === "disarm")
                return false;
            var t = status.ipcTask ? status.ipcTask[index] : undefined;
            return typeof t === "number" ? ((t >> bit) & 1) === 1 : undefined;
        }
        if (sc.range.ipc === true)
            return read(st, 0);
        var v = read(st, channel);
        return v !== undefined ? v : read(st, 0);
    }
    // A scene-controlled switch doesn't change; it explains why.
    function sceneAlert() {
        var sc = page.feat("sceneMode");
        page.toastRequested(sc !== null && sc.baby === true
            ? qsTr("Baby Mode is on and locks these settings. Turn it off or change to another scene.")
            : qsTr("A scene is in charge of these settings. Change them on the Scene Mode page, or turn the scene off."));
    }
    // On the Notifications page every camera's sceneAlarm goes to camFeat
    // (the email / FTP scene pages).
    function camRoute(name) {
        return page.camFeatureNames.indexOf(name) >= 0 || (name === "sceneAlarm" && page.category === "notifications");
    }
    // Collapsed Smart AI card line: how many rules the shown kinds hold.
    function smartAiSummary(kinds) {
        var n = 0;
        for (var i = 0; i < kinds.length; i++) {
            var c = feat(kinds[i]);
            if (c && c.items) n += c.items.length;
        }
        return n === 0 ? qsTr("No rules") : qsTr("%n rule(s)", "", n);
    }
    // Every named feature has answered (supported or not).
    function featuresLoaded(names) {
        for (var i = 0; i < names.length; i++) if (page.features[names[i]] === undefined) return false;
        return true;
    }
    property bool imgReady: false
    // Per-AI-type detection config over Baichuan (cmd 342), by type.
    property var aiSens: ({})
    // Recording config over Baichuan (cmd 54) and weekly tables (cmd 81).
    property var rec: ({})
    property bool recReady: false
    // A write that waits for the battery's current mode, then the "Switched
    // to Custom Mode." toast when that mode's toast table flags the setting.
    property var batteryDiyPending: null
    // message: the toast instead of "Switched to Custom Mode." ("" for none).
    function batteryDiyWrite(configType, write, message) {
        var bi = page.feat("batteryInfo");
        if (bi === null || !bi.range || bi.range.supportBatteryMode !== true) {
            write();
            return;
        }
        // On mains with adapter modes, the adapter work mode is the one in force.
        var src = bi.powerSupplyStatus === "normal" && bi.range.supportAdapterMode === true ? "adapterWorkMode" : "batteryMode";
        page.batteryDiyPending = { "configType": configType, "write": write, "source": src, "message": message };
        // Unscoped (never dropped): the write waits for this answer.
        Devices.fetchFeature(page.deviceRow, src);
    }
    function batteryDiyFinish(mode) {
        var p = page.batteryDiyPending;
        page.batteryDiyPending = null;
        p.write();
        // Per mode, the settings whose change switches it to custom; the
        // Hub/NVR table drops timerSchedule from the adapter modes. diyMode /
        // diyModeV2 / custom have no table.
        function keys(l) { var o = {}; for (var i = 0; i < l.length; i++) o[l[i]] = true; return o; }
        var pre = ["timerSchedule", "powerModeFps", "preRecordPlan", "longRunModeFps", "preRecordEnable"];
        var c = keys(["recEnabled", "pirEnable", "pirCdSec", "pirSensitive", "recordTimeSec"]);
        var l = keys(["recEnabled", "pirEnable", "pirCdSec", "recordTimeSec", "aiExtendRecord"].concat(pre));
        var pv = keys(["recEnabled", "pirEnable", "pirCdSec"].concat(pre));
        var t = keys(["recEnabled", "pirEnable", "pirCdSec", "recordTimeSec", "aiExtendRecord", "alarmSchedule"].concat(pre));
        var tHub = Object.assign({}, t, { "timerSchedule": false });
        var table = { "optimizedMoniteringMode": c, "backupMode": c, "longrunMode": c, "balancedMoniteringMode": c,
                      "optimizedMoniteringModeV2": l, "balancedMoniteringModeV2": l, "AIDelayModeV2": l,
                      "preRecordModeV2": pv, "lowFpsRecordModeV2": keys(pre), "aovDiyModeV2": pv,
                      "alarm_based": page.isNvr ? tHub : t, "continuous": page.isNvr ? tHub : t };
        var flagged = table[mode] !== undefined && table[mode][p.configType] === true;
        if (flagged && ["diyMode", "diyModeV2", "aovDiyModeV2", "custom"].indexOf(mode) < 0
                && p.message !== "")
            page.toastRequested(p.message !== undefined ? p.message : qsTr("Switched to Custom Mode."));
    }
    // Motion detection config over Baichuan (cmd 46).
    property var md: ({})
    property bool mdReady: false
    // Native settings of a Duo 3 (issue #67), each empty when the camera
    // doesn't answer, which hides its row: speaker volume (264), noise
    // reduction (439), siren (232). IR lights: feature ledState.
    property var speakerBc: ({})
    property var denoiseBc: ({})
    property var sirenBc: ({})
    // The cmd-342 types to read: the channel's cmd-199 <aitype> bits
    // (ChannelCaps::aiTypes, AIVehicle bit 2, AIOther bit 6, AIPackage bit
    // 17), or the three every AI camera so far has answered when the device
    // didn't say.
    function aiTypeList() {
        var a = Devices.cameraInfo(page.deviceRow).aiTypes;
        if (a === undefined || a < 0)
            return ["people", "vehicle", "dog_cat"];
        var t = [];
        if (a & 0x2) t.push("people");
        if (a & 0x4) t.push("vehicle");
        if (a & 0x10) t.push("dog_cat");
        if (a & 0x40) t.push("other");
        if (a & 0x20000) t.push("package");
        return t;
    }
    // Object size limits, or any 342 reply carrying them when the device
    // didn't report <aitype>.
    function aiTargetSize() {
        var a = Devices.cameraInfo(page.deviceRow).aiTypes;
        if (a !== undefined && a >= 0)
            return (a & 0x400) !== 0;
        for (var k in page.aiSens)
            if (page.aiSens[k].minTargetWidth !== undefined)
                return true;
        return false;
    }
    // Description per AI type and level.
    function aiSensDescription(type, v) {
        var lvl = v <= 33 ? 0 : v <= 66 ? 1 : 2;
        var t = {
            "people": [qsTr("Low: reports only what is clearly a person."),
                       qsTr("Medium: reports what looks a good deal like a person."),
                       qsTr("High: also reports things that only look a little like a person.")],
            "vehicle": [qsTr("Low: reports only what is clearly a vehicle, so there are fewer false alarms."),
                        qsTr("Medium: reports what looks a good deal like a vehicle."),
                        qsTr("High: also reports things that only look a little like a vehicle.")],
            "dog_cat": [qsTr("Low: reports only what is clearly an animal, so there are fewer false alarms."),
                        qsTr("Medium: reports what looks a good deal like an animal."),
                        qsTr("High: also reports things that only look a little like an animal.")],
            "package": [qsTr("Low: reports only what looks fairly like a package."),
                        qsTr("Medium: reports what looks a good deal like a package."),
                        qsTr("High: also reports things that only look a little like a package.")]
        }[type];
        if (t)
            return t[lvl];
        // 's default branch (YOLO-World's non-motorized vehicles).
        return [qsTr("Low: reacts only to large movements, such as passing cars or people close by."),
                qsTr("Medium: also reacts to things like pets, or a person a little way off."),
                qsTr("High: reacts even to small movements, such as someone creeping about far away.")][lvl];
    }
    // YOLO-World channels keep AI sensitivity, alarm delay and object size in
    // feature yoloWorld (cmd 628/629) instead of the per-type cmd 342.
    function isYolo() {
        var a = Devices.cameraInfo(page.deviceRow).aiTypes;
        return a !== undefined && a >= 0 && (a & 0x800000) !== 0;
    }
    // Person, vehicle / motor vehicle, non-motor vehicle, animal, package.
    function yoloItems() {
        var y = page.feat("yoloWorld");
        if (!y || !y.items)
            return [];
        // Only the known types (else person / motor vehicle / non-motor
        // vehicle / animal / package). Others the camera lists (the X16 adds
        // label categories such as "personal wear") get no card but are
        // written back as read.
        var known = y.supportLabel ? ["person", "vehicle", "animal", "package"]
                                   : ["person", "motor vehicle", "non-motor vehicle", "animal", "package"];
        var order = { "person": 0, "vehicle": 1, "motor vehicle": 1, "non-motor vehicle": 2, "animal": 3, "package": 4 };
        return y.items.filter(function(it) { return known.indexOf(it.type) >= 0; }).sort(function(a, b) {
            var x = order[a.type] !== undefined ? order[a.type] : 9, z = order[b.type] !== undefined ? order[b.type] : 9;
            return x - z;
        });
    }
    // Names (STANDARD level, no <supportLabel>, shows vehicle as "Motor
    // Vehicles").
    function yoloTypeName(t) {
        var y = page.feat("yoloWorld");
        var labeled = !!(y && y.supportLabel);
        return t === "person" ? qsTr("Person")
             : t === "motor vehicle" || (t === "vehicle" && !labeled) ? qsTr("Motor Vehicles")
             : t === "vehicle" ? qsTr("Vehicle")
             : t === "non-motor vehicle" ? qsTr("Non-motorized Vehicles")
             : t === "animal" ? qsTr("Animal") : t === "package" ? qsTr("Package") : t;
    }
    // Hints by AI type.
    function yoloHintKey(t) {
        return t === "person" ? "people" : (t === "vehicle" || t === "motor vehicle") ? "vehicle"
             : t === "animal" ? "dog_cat" : t === "package" ? "package" : "";
    }
    function aiBody(type) {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<AiDetectCfg version=\"1.1\">\n<chn>"
             + Devices.channelOf(page.deviceRow) + "</chn>\n<type>" + type + "</type>\n</AiDetectCfg>\n</body>\n";
    }

    // A text field still being edited loses focus, so its value is saved
    // instead of being dropped with its section, or kept in a hidden field
    // that could later save it to another camera.
    function commitEdits() {
        var f = page.Window.activeFocusItem;
        for (var p = f; p; p = p.parent) {
            if (p === contentFlick) {
                f.focus = false;
                if (f.activeFocus)
                    contentFlick.forceActiveFocus();
                return;
            }
        }
    }

    function go(key) {
        page.commitEdits();
        page.category = key;
        page.reload();
    }

    // Device reads go out only while the page is shown. A camera picked,
    // a section opened or a re-read asked for while it's hidden marks it
    // stale, and showing it loads it then.
    property bool stale: true
    function reload() {
        if (page.visible)
            page.fetch();
        else
            page.stale = true;
    }
    function loadIfShown() {
        if (page.visible && page.stale)
            page.fetch();
    }
    Component.onCompleted: Qt.callLater(page.loadIfShown)

    // Whether the shown section has its data. A read can be lost: at start-up
    // the page loads before the device is ready, and that first reply never
    // arrived for the camera picked by default, so Picture sat on "Loading…"
    // until another camera was chosen (issue #54). Re-read when the tab is
    // opened, and retry a section that's still loading.
    readonly property bool sectionLoaded: {
        if (page.scopeOf(page.category) === "app" || page.deviceRow < 0 || page.isStream)
            return true;
        if (page.category === "display")
            return page.imgReady && (page.fetched || Devices.transportAt(page.deviceRow) === "baichuan");
        if (page.category === "recording") return page.recReady;
        if (page.category === "nvrRecord") return page.featuresLoaded(["recordEnable", "nvrRecordCfg"]);
        if (page.category === "chime") return page.featuresLoaded(["chimeGates"]);
        if (page.category === "cameras") return page.featuresLoaded(["uiCfg"]);
        if (page.category === "ptz") return page.featuresLoaded(["aiTrack"]);
        if (page.category === "repeater") return page.featuresLoaded(["expandWifi"]);
        if (page.category === "lightHome")
            return page.featuresLoaded(["whiteLed", "floodlightTaskV2", "dcOutPut", "lightGates", "ledState"]);
        if (page.category === "lightMd") return page.featuresLoaded(["rfAlarmIot"]);
        if (page.category === "linking") return page.featuresLoaded(["iotAction", "iotLinkGates"]);
        if (page.category === "lightAudio") return page.featuresLoaded(["soundGates", "audioFileList"]);
        if (page.category === "users")
            return page.fetched || page.featuresLoaded(["userCfg", "loginLock"]);
        if (page.category === "storage")
            return page.fetched || !page.isAdmin || page.featuresLoaded(["storage"]);
        if (page.category === "network" && page.hubCamNetOnly)
            return page.featuresLoaded(["hubIpcWifi", "apCfg"]);
        if (page.category === "network" && page.isIotLight)
            return page.featuresLoaded(["wifiCfg", "wifiSignal"]);
        if (page.category === "network")
            return (page.portsReady || page.featuresLoaded(["netPort"]))
                   && (page.fetched || page.featuresLoaded(["localLink"]));
        if (page.category === "notifications")
            return page.features.email !== undefined && page.features.ftp !== undefined
                   && page.features.buzzerEnable !== undefined;
        // Detection has no web-interface read: its motion read (cmd 46)
        // answering, even empty, is what loaded means.
        if (page.category === "detection")
            return page.mdReady || Devices.transportAt(page.deviceRow) === "baichuan";
        if (page.category === "light")
            return page.fetched || Devices.transportAt(page.deviceRow) === "baichuan"
                || page.camera.capLight !== true;
        return page.fetched;
    }
    property int retries: 0
    onVisibleChanged: {
        if (!visible) {
            commitEdits();
            return;
        }
        retries = 0;
        if (stale) {
            loadIfShown();
            return;
        }
        syncAdmin();
        if (!sectionLoaded)
            fetch();
    }
    Timer {
        id: retryTimer
        interval: 6000
        running: page.visible && !page.sectionLoaded && page.retries < 2
        // fetch() restarts this timer, which drops the binding above, so the
        // limit is checked here too: otherwise a section that never loads
        // re-read itself every 6 s for good, its values blinking each time.
        onTriggered: {
            if (page.sectionLoaded || page.retries >= 2 || !page.visible) {
                stop();
                return;
            }
            page.retries++;
            page.fetch();
        }
    }

    function fetch() {
        // A stale page (a new camera, or first shown) also asks for the
        // role and gates, whoever calls fetch() first.
        var wasStale = page.stale;
        page.stale = false;
        if (wasStale)
            page.syncAdmin();
        Qt.callLater(page.fetchSport);
        retryTimer.restart();
        page.settings = ({});
        page.fetched = false;
        page.saveState = "";
        page.refreshCamera();
        if (page.scopeOf(page.category) === "app") {
            page.loadNote = "";
            return;
        }
        if (page.deviceRow < 0 || page.isStream) {
            page.loadNote = "";
            return;
        }
        // The role (shown()) is read by syncAdmin().
        if (!page.shown(page.category)) {
            page.showFirst();
            return;
        }
        // Baichuan-only categories have no HTTP Get*: their own fetches below
        // drive their loading state.
        var httpCmds = cmdsFor(page.category);
        var isBaichuan = Devices.transportAt(page.deviceRow) === "baichuan";
        page.loadNote = httpCmds.length > 0 && !isBaichuan ? qsTr("Loading…") : "";
        if (httpCmds.length > 0 && !isBaichuan)
            Devices.fetchSettings(page.deviceRow, httpCmds);
        if (isBaichuan && page.category === "system")
            page.readBcConfig(page.deviceRow, 80);
        if (page.category === "system") {
            // Administration: the Restore screen's abilities, the auto reboot
            // config and the user list for the page's role.
            page.features = ({});
            page.systemNote = "";
            page.readFeature(page.deviceRow, "maintenance");
            page.readFeature(page.deviceRow, "autoReboot");
            page.readFeature(page.deviceRow, "userCfg");
            // Upgrade page: version info + the upgrade abilities, and auto
            // update when supported.
            page.readFeature(page.deviceRow, "firmware");
            page.readFeature(page.deviceRow, "autoUpdate");
            // IO page.
            page.readFeature(page.deviceRow, "ioIn");
            page.readFeature(page.deviceRow, "ioOut");
            // Customer Flow Analysis: the heatmap (host), the camera's people
            // counting / zone crowd rules, and on an NVR its own (channel
            // -1).
            page.readFeature(page.deviceRow, "heatmapCfg");
            if (page.camera.kind !== "stream") {
                page.readFeature(page.deviceRow, "flowCross");
                page.readFeature(page.deviceRow, "flowRegion");
            }
            if (page.isNvr) {
                page.readFeature(page.deviceRow, "flowCrossHost");
                page.readFeature(page.deviceRow, "flowRegionHost");
            }
            // Device Info: Network Information, the UID switch, Diagnostics;
            // a camera's own on an NVR / hub.
            page.readFeature(page.deviceRow, "localLink");
            page.readFeature(page.deviceRow, "p2p");
            page.readFeature(page.deviceRow, "wifiInfo");
            page.readFeature(page.deviceRow, "wifiSignal");
            page.readFeature(page.deviceRow, "simInfo");
            page.readFeature(page.deviceRow, "logFileCfg");
            if (page.isNvr) {
                page.readFeature(page.deviceRow, "chVersion");
                page.readFeature(page.deviceRow, "chLogFileCfg");
                // The camera's Advanced Settings "Change Device Password".
                page.readFeature(page.deviceRow, "chPassword");
            }
        }
        if (page.category === "network") {
            page.features = ({});
            // A Home Hub camera's Wi-Fi (the single-band config, the signal
            // and the hub's access points).
            if (page.hostIsHub && page.camera.kind !== "nvr") {
                page.readFeature(page.deviceRow, "hubIpcWifi");
                page.readFeature(page.deviceRow, "hubIpcWifiSignal");
                // The single-band config follows the wifiCfg read
                // (HubIpcWifiCard, p).
            }
            // A hub admin sees only that card: the hub APs it syncs from.
            if (page.hubCamNetOnly)
                page.readFeature(page.deviceRow, "apCfg");
            // A standalone camera's Wi-Fi (the signal, the 429 list on RTOS
            // IoT).
            if (!page.hostIsHub && page.camera.kind === "camera") {
                page.readFeature(page.deviceRow, "wifiCfg", { scanAp: false });
                page.readFeature(page.deviceRow, "wifiSignal");
                page.readFeature(page.deviceRow, "scanApList");
            }
        }
        if (page.category === "network" && !page.netWifiOnly) {
            page.ports = ({});
            page.portsReady = false;
            page.readPorts(page.deviceRow);
            page.readFeature(page.deviceRow, "localLink");
            page.readFeature(page.deviceRow, "upnp");
            page.readFeature(page.deviceRow, "ddns");
            page.readFeature(page.deviceRow, "p2p");
            page.readFeature(page.deviceRow, "hybridge");
            page.readFeature(page.deviceRow, "netPort");
            page.readFeature(page.deviceRow, "httpsCert");
            page.readFeature(page.deviceRow, "snmp");
            // NVR / Home Hub Wi-Fi (host <wifiVersion> bit 3).
            page.readFeature(page.deviceRow, "apCfg");
        }
        if (page.category === "detection") {
            page.alerts = ({});
            page.readAlerts(page.deviceRow);
            page.aiSens = ({});
            page.md = ({});
            page.mdReady = false;
            page.sirenBc = ({});
            page.readBcConfig(page.deviceRow, 46);
            page.readBcConfig(page.deviceRow, 232);
            page.features = ({});
            // A YOLO-World channel reads its one detect document; cmd 342
            // isn't read there.
            if (page.isYolo()) {
                page.readFeature(page.deviceRow, "yoloWorld");
            } else {
                var aiTypes = page.aiTypeList();
                for (var i = 0; i < aiTypes.length; i++)
                    page.readBcConfig(page.deviceRow, 342, page.aiBody(aiTypes[i]));
            }
            var smartAi = ["smartAiLegacy", "smartAiLoss", "smartAiCrossline", "smartAiIntrusion", "smartAiLoitering"];
            for (var s = 0; s < smartAi.length; s++)
                page.readFeature(page.deviceRow, smartAi[s]);
            // Which cards are offered (cmd 199 only), and the siren switch's
            // MD / PIR routes.
            page.readFeature(page.deviceRow, "detectGates");
            // Out-of-View Detection.
            page.readFeature(page.deviceRow, "pirMotion");
            page.readFeature(page.deviceRow, "mdSens");
            page.readFeature(page.deviceRow, "soundDetect");
            page.readFeature(page.deviceRow, "whistleMd");
            page.readFeature(page.deviceRow, "whistleRf");
            // Light Alarm and its scene-mode task (lone and hub cameras, as
            // on the Light page).
            page.readFeature(page.deviceRow, "whiteLed");
            if (page.camera.kind === "camera" || page.hostIsHub) {
                page.readFeature(page.deviceRow, "sceneMode");
                page.readFeature(page.deviceRow, "sceneStatus");
            }
        }
        if (page.category === "display") {
            page.img = ({});
            page.imgReady = false;
            page.ispScenes = ({});
            page.features = ({});
            page.readBcConfig(page.deviceRow, 26);
            page.readFeature(page.deviceRow, "dayNightThreshold");
            page.readFeature(page.deviceRow, "privacyMask");
            page.readFeature(page.deviceRow, "polygonMask");
            page.readFeature(page.deviceRow, "nightVisionMode");
            page.readFeature(page.deviceRow, "humanBlur");
            // The sleep state when the channel's sleepMode.ver > 0 (the
            // feature's gate).
            page.readFeature(page.deviceRow, "privacyMode");
            page.readFeature(page.deviceRow, "imageDetect");
            page.readFeature(page.deviceRow, "osd");
            page.readFeature(page.deviceRow, "encodeCfg");
            page.readFeature(page.deviceRow, "encodeDefaults");
            page.readFeature(page.deviceRow, "encodeTable");
            page.readFeature(page.deviceRow, "ispDefaults");
            page.readFeature(page.deviceRow, "displayGates");
            // On their abilities (the features' gates).
            page.readFeature(page.deviceRow, "fishEyeCfg");
            page.readFeature(page.deviceRow, "binoStitchCfg");
        }
        if (page.category === "notifications") {
            page.features = ({});
            page.readFeature(page.deviceRow, "email");
            page.readFeature(page.deviceRow, "ftp");
            page.readFeature(page.deviceRow, "buzzerEnable");
            page.readFeature(page.deviceRow, "emailEnable");
            page.readFeature(page.deviceRow, "ftpEnable");
            page.readFeature(page.deviceRow, "aiSnapTlps");
            page.readFeature(page.deviceRow, "snapTlpsEnable"); // A hub camera's
            // Webhook: commands and notifications.
            page.readFeature(page.deviceRow, "webhook");
            page.readFeature(page.deviceRow, "webhookNotify");
            // Tamper Alert: a lone camera's own.
            if (page.camera.kind !== "nvr" && !page.hostIsHub)
                page.readFeature(page.deviceRow, "tamperAlarm");
            // HomeKit pairing, and Out-of-View Detection for the scene type
            // picker's toast.
            if (!page.isNvr) {
                page.readFeature(page.deviceRow, "homeKitInfo");
                page.readFeature(page.deviceRow, "pirMotion");
            }
            if (!page.isNvr || page.hostIsHub) {
                page.readFeature(page.deviceRow, "sceneMode");
                page.readFeature(page.deviceRow, "sceneStatus");
            }
            // Home Hub Siren / Ring via Home Hub: the hub's deviceAudioCfg
            // (ringtones per channel), then its sound library when
            // range.supportAudioFileList.
            if (page.hostIsHub)
                page.readFeature(page.deviceRow, "deviceAudioCfg");
            page.buzzerTasks = ({});
            page.buzzerMd = ({});
            page.camFeat = ({});
            var hostRows = Devices.rowsOfHost(page.camera.hostId);
            for (var b = 0; b < hostRows.length; b++) {
                page.readFeature(hostRows[b], page.hostIsHub ? "hubRingTask" : "buzzerTask");
                // The hub page always uses the buzzer task.
                if (!page.hostIsHub)
                    page.readFeature(hostRows[b], "mdAlarmAudio");
                for (var cf = 0; cf < page.camFeatureNames.length; cf++)
                    page.readFeature(hostRows[b], page.camFeatureNames[cf]);
                // The email / FTP pages' scene-mode variants: a lone or hub
                // camera's.
                if (!page.isNvr || page.hostIsHub)
                    page.readFeature(hostRows[b], "sceneAlarm");
            }
        }
        if (page.category === "users") {
            // User list, online users; and the Administration page's
            // login-lock switch (SystemGeneral).
            page.features = ({});
            page.readFeature(page.deviceRow, "userCfg");
            page.readFeature(page.deviceRow, "onlineUsers");
            page.readFeature(page.deviceRow, "loginLock");
        }
        if (page.category === "storage") {
            // The disks and the record config only for an administrator; the
            // user list gives the NVR format right.
            page.features = ({});
            page.storageRec = null;
            page.storageNote = "";
            page.storageRecRow = page.recordRow0();
            if (page.isAdmin) {
                page.readFeature(page.deviceRow, "storage");
                page.readFeature(page.storageRecRow, "recordOverwrite");
                page.storageTl = null;
                page.readFeature(page.storageRecRow, "timeLapse");
                // Read only and the NVR's super/admin role (an administrator
                // login).
                page.readFeature(page.deviceRow, "recTaskStatus");
                // File Encryption: host <encryptRecord> bit 0, or a Home Hub;
                // only (the card checks the role once userCfg is read).
                page.readFeature(page.deviceRow, "recEncCfg");
            }
            page.readFeature(page.deviceRow, "userCfg");
        }
        if (page.category === "time") {
            page.features = ({});
            page.readFeature(page.deviceRow, "systemTime");
            page.readFeature(page.deviceRow, "dst");
            page.readFeature(page.deviceRow, "ntp");
        }
        if (page.category === "sounds") {
            page.speakerBc = ({});
            page.denoiseBc = ({});
            page.readBcConfig(page.deviceRow, 264);
            page.readBcConfig(page.deviceRow, 439);
            page.features = ({});
            page.readFeature(page.deviceRow, "soundGates");
            page.readFeature(page.deviceRow, "encodeCfg");
        }
        if (page.category === "chime") {
            page.features = ({});
            page.readFeature(page.deviceRow, "chimeGates");
        }
        if (page.category === "hubAudio") {
            page.features = ({});
            page.readFeature(page.deviceRow, "deviceAudioCfg");
        }
        if (page.category === "light") {
            page.features = ({});
            page.readFeature(page.deviceRow, "lightGates");
            page.readFeature(page.deviceRow, "whiteLed");
            page.readFeature(page.deviceRow, "ledState");
            page.readFeature(page.deviceRow, "doorbellLedRgb");
            // the baby scene lock applies to a lone camera or a hub camera,
            // not NVR channels.
            if (page.camera.kind === "camera" || page.hostIsHub)
                page.readFeature(page.deviceRow, "sceneMode");
        }
        if (page.category === "nvrRecord") {
            // The NVR's own Record page, both device-level.
            page.features = ({});
            page.readFeature(page.deviceRow, "recordEnable");
            page.readFeature(page.deviceRow, "nvrRecordCfg");
            // NVR super/admin only.
            if (page.isAdmin)
                page.readFeature(page.deviceRow, "recTaskStatus");
        }
        if (page.category === "pir") {
            // The siren check's gates; the battery mode for the switch to
            // Custom.
            page.features = ({});
            page.readFeature(page.deviceRow, "rfAlarmCfg");
            page.readFeature(page.deviceRow, "detectGates");
            page.readFeature(page.deviceRow, "batteryInfo");
        }
        if (page.category === "repeater") {
            // Reads wifiSignal too.
            page.features = ({});
            page.readFeature(page.deviceRow, "expandWifi");
            page.readFeature(page.deviceRow, "rptWifiSignal");
            page.readFeature(page.deviceRow, "rptStations");
        }
        if (page.category === "lightHome") {
            page.features = ({});
            page.readFeature(page.deviceRow, "whiteLed");
            page.readFeature(page.deviceRow, "floodlightTaskV2");
            page.readFeature(page.deviceRow, "dcOutPut");
            page.readFeature(page.deviceRow, "lightGates");
            page.readFeature(page.deviceRow, "ledState");
        }
        if (page.category === "lightAudio") {
            // audioCfg (264), the siren gate, the file list.
            page.speakerBc = ({});
            page.readBcConfig(page.deviceRow, 264);
            page.features = ({});
            page.readFeature(page.deviceRow, "soundGates");
            page.readFeature(page.deviceRow, "audioFileList");
        }
        if (page.category === "lightMd") {
            page.features = ({});
            page.readFeature(page.deviceRow, "rfAlarmIot");
        }
        if (page.category === "privacy") {
            page.features = ({});
            page.readFeature(page.deviceRow, "privacyMode");
        }
        if (page.category === "cameras") {
            page.features = ({}); // CamerasSection reads the camera list
            page.readFeature(page.deviceRow, "uiCfg");
            if (page.hostIsHub)
                page.readFeature(page.deviceRow, "aiAlarmSample");
        }
        if (page.category === "ptz") {
            // fetch: tracking, patrol and focus (PtzSection reads those two
            // through the PTZ link).
            page.features = ({});
            page.readFeature(page.deviceRow, "aiTrack");
            page.readFeature(page.deviceRow, "aiTrackSchedule");
            page.readFeature(page.deviceRow, "featureTrack",
                             page.camera.trackLimitLens >= 0 ? { "lens": page.camera.trackLimitLens } : ({}));
            page.readFeature(page.deviceRow, "sceneMode");
            page.readFeature(page.deviceRow, "sceneStatus");
        }
        if (page.category === "reoNeura")
            page.features = ({}); // CrossCameraSection reads what it lists
        if (page.category === "linking") {
            // The actions (394); the alarm types (channel <IOTLinkAbility>);
            // the scene task.
            page.features = ({});
            page.readFeature(page.deviceRow, "iotAction");
            page.readFeature(page.deviceRow, "iotLinkGates");
            page.readFeature(page.deviceRow, "sceneMode");
            page.readFeature(page.deviceRow, "sceneStatus");
        }
        if (page.category === "rules") {
            // The id list (685), then the rules (668, ArmingRulesSection);
            // the Smart AI rules and the YOLO-World config feed the detection
            // types.
            page.features = ({});
            page.readFeature(page.deviceRow, "iftttIds");
            ["smartAiCrossline", "smartAiIntrusion", "smartAiLoitering", "smartAiLegacy", "smartAiLoss", "yoloWorld"]
                .forEach(function(f) { page.readFeature(page.deviceRow, f); });
        }
        if (page.category === "scenes") {
            // The config, all scenes (603, then 604 per id; SceneModeSection
            // collects them) and the status; the V2 schedule follows the
            // config's range (onFeatureLoaded).
            page.features = ({});
            page.probeScenes();
        }
        if (page.category === "battery") {
            if (page.entryGates !== null && page.entryGates.pir === true)
                page.readFeature(page.deviceRow, "rfAlarmCfg");
            // The custom mode's post-record list (cmd 54).
            page.features = ({});
            page.readFeature(page.deviceRow, "batteryInfo");
            page.readFeature(page.deviceRow, "batteryMode");
            page.readFeature(page.deviceRow, "adapterWorkMode");
            page.readFeature(page.deviceRow, "adapterWorkModeDiy");
            page.readFeature(page.deviceRow, "postRecordTime");
            page.readFeature(page.deviceRow, "batteryType");
            page.readFeature(page.deviceRow, "sceneMode");
            page.readFeature(page.deviceRow, "largeBatteryInfo");
            // The battery mode's record rows: preRecord's frame-rate range,
            // the record schedule's version and ranges, powerMode's frame
            // rates.
            page.readFeature(page.deviceRow, "preRecord");
            page.readFeature(page.deviceRow, "recordSchedule");
            page.readFeature(page.deviceRow, "powerMode");
        }
        if (page.category === "recording") {
            page.rec = ({});
            page.recReady = false;
            page.readBcConfig(page.deviceRow, 54);
            page.features = ({});
            page.readFeature(page.deviceRow, "recordSchedule");
            page.readFeature(page.deviceRow, "timeLapse");
            page.readFeature(page.deviceRow, "postRecordTime");
            page.readFeature(page.deviceRow, "aiExtRec");
            page.readFeature(page.deviceRow, "aiEnhanceDetect");
            // Long-run pre-record.
            page.readFeature(page.deviceRow, "preRecord");
            // Camera Images: only a standalone camera's page has the module.
            if (page.camera.standalone === true) {
                page.readFeature(page.deviceRow, "photoRecord");
                // Timed Sleep (the feature's gate).
                page.readFeature(page.deviceRow, "powerSavingSchedule");
            }
            // A battery camera's battery info (its batteryMode read follows
            // in onFeatureLoaded).
            page.readFeature(page.deviceRow, "batteryInfo");
            // The NVR's Record switch: off hides the channel's recording.
            if (page.isNvr && !page.hostIsHub)
                page.readFeature(page.deviceRow, "recordEnable");
            // Sports Mode: a lone camera's.
            if (!page.isNvr)
                page.readFeature(page.deviceRow, "sportRecord");
            // The camera Record switch's routes and its scene-mode page: a
            // lone camera's or a hub camera's.
            if (!page.isNvr || page.hostIsHub) {
                page.readFeature(page.deviceRow, "mdRecordSelf");
                page.readFeature(page.deviceRow, "rfAlarmRec");
                page.readFeature(page.deviceRow, "largeBatteryInfo");
                page.readFeature(page.deviceRow, "sceneMode");
                page.readFeature(page.deviceRow, "sceneStatus");
                page.readFeature(page.deviceRow, "sceneAlarm");
            }
            // Out-of-View Detection for the scene type picker's toast.
            if (!page.isNvr)
                page.readFeature(page.deviceRow, "pirMotion");
            // Smart battery mode.
            page.readFeature(page.deviceRow, "powerMode");
            // The NVR channel's Settings page: Trigger Recording and, for
            // "sync to other channels", the other channels' record schedules.
            page.recSchedules = ({});
            if (page.isNvr) {
                page.readFeature(page.deviceRow, "mdTriggerRecord");
                var recRows = Devices.rowsOfHost(page.camera.hostId);
                for (var rr = 0; rr < recRows.length; rr++)
                    if (recRows[rr] !== page.deviceRow && Devices.cameraInfo(recRows[rr]).kind !== "stream")
                        page.readFeature(recRows[rr], "recordSchedule");
            }
        }
    }
    // Nested lookup helper: val("GetEnc","Enc","mainStream","size").
    function val() {
        var o = page.settings;
        for (var i = 0; i < arguments.length; i++) {
            if (o === undefined || o === null) return undefined;
            o = o[arguments[i]];
        }
        return o;
    }

    Connections {
        target: Devices
        function onDataChanged() { page.syncAdmin(); }
        // A recorder whose cameras changed gets new rows, and the ones below
        // move: stay on the camera, or on its recorder when it's gone.
        function onRowsAboutToBeRemoved() {
            if (page.held === null && page.camera.hostId !== undefined)
                page.held = { "hostId": page.camera.hostId, "channel": page.camera.channel, "gates": page.entryGates };
        }
        function onCountChanged() {
            var h = page.held;
            page.held = null;
            if (h !== null)
                page.followCamera(h.hostId, h.channel, h.gates);
            page.syncAdmin();
            page.unreachableReads = ({});
        }
        function onModelReset() { page.syncAdmin(); page.unreachableReads = ({}); }
        function onSettingsLoaded(row, values) {
            if (row !== page.deviceRow)
                return;
            page.settings = values;
            page.refreshCamera();
            page.fetched = true;
            var f = values["_failed"] || [];
            page.loadNote = f.length > 0 ? qsTr("Some settings couldn't be read from the device.") : "";
        }
        function onSettingsFailed(row, error) {
            if (row === page.deviceRow) {
                page.fetched = true;
                page.loadNote = qsTr("Couldn't read these settings: %1").arg(error);
            }
        }
        // The Notifications page also writes the NVR's other cameras (their
        // buzzer tasks): report those here too.
        function ownsRow(row, command) {
            return row === page.deviceRow
                   || (command === "Set55" && row === page.storageRecRow)
                   || ((command === "feature:buzzerTask" || command === "feature:mdAlarmAudio"
                        || page.camRoute(command.slice(8)))
                       && Devices.cameraInfo(row).hostId === page.camera.hostId);
        }
        function onSettingStarted(row, command) {
            if (ownsRow(row, command))
                page.saveState = "saving";
        }
        function onSettingApplied(row, command, ok, error) {
            if (!ownsRow(row, command))
                return;
            if (!ok && page.visible && page.Window.window && page.Window.window.visible) Toasts.claim(row, command); // shown inline while open: no catch-all toast
            page.saveState = ok ? "saved" : "error";
            page.saveError = ok ? "" : error;
            if (ok)
                savedTimer.restart();
            if (command === "SetWhiteLed" || command === "SetLightBrightness") {
                page.refreshCamera();
                if (page.category === "light")
                    page.reload();
            }
            if (ok && (command === "AddUser" || command === "DelUser" || command === "ModifyUser"))
                page.reload();
            // Switches only follow the device (ToggleSwitch never flips itself),
            // so after any other web-interface Set re-read this page's settings
            // quietly: without it the switch stayed put and the next click sent
            // the same value again (issue #58). Also undoes a refused change,
            // and shows what the camera kept after a stream change.
            if (command.startsWith("Set") && command !== "SetWhiteLed" // re-fetched above
                     && page.cmdsFor(page.category).indexOf("Get" + command.slice(3)) >= 0)
                Devices.fetchSettings(page.deviceRow, page.cmdsFor(page.category));
            if (command === "email" || command === "ftp")
                page.readAlerts(page.deviceRow);
            if (command === "Set25")
                page.readBcConfig(page.deviceRow, 26);
            // A feature write already re-read the device on success; after a
            // failure, re-read so the controls show what the camera kept.
            if (!ok && command.startsWith("feature:")) {
                var fname = command.slice(8), nvm = page.feat("nightVisionMode");
                if (fname === "nightVisionScene")
                    page.readFeature(page.deviceRow, fname, { "mode": nvm ? nvm.mode : "" });
                else if (fname === "timeLapse" && page.category === "storage")
                    page.readFeature(page.storageRecRow, fname);
                else if (fname === "buzzerTask" || fname === "mdAlarmAudio"
                         || page.camRoute(fname))
                    page.readFeature(row, fname);
                else
                    page.readFeature(page.deviceRow, fname);
            }
            // A new frame rate re-reads the ISP config (the frame rate
            // mode follows it).
            if (ok && command === "feature:encodeCfg" && page.encRefetchIsp) {
                page.encRefetchIsp = false;
                // Not from a restarting camera: that waits until it's back.
                if (page.encRestarts[page.encKey] === undefined)
                    page.readBcConfig(page.deviceRow, 26);
            }
            // The camera draws its device name: re-read the OSD after a rename.
            if (ok && (command === "feature:deviceName" || command === "feature:hubCamDeviceName")
                    && page.category === "display")
                page.readFeature(page.deviceRow, "osd");
            if (command === "Set55")
                page.readBcConfig(page.deviceRow, 54);
            if (command === "Set55" && page.category === "storage") {
                page.readFeature(page.storageRecRow, "recordOverwrite");
                if (!ok) {
                    page.storageNote = qsTr("Failed to set. Please try again.");
                    page.storageNoteError = true;
                }
            }
            if (command === "feature:timeLapse" && page.category === "storage" && !ok) {
                page.storageNote = qsTr("Operation failed. Please try again.");
                page.storageNoteError = true;
            }
            if (command === "feature:recTaskStatus" && !ok) {
                if (page.category === "storage") {
                    page.storageNote = qsTr("Operation failed. Please try again.");
                    page.storageNoteError = true;
                } else {
                    page.toastRequested(qsTr("Operation failed. Please try again."));
                }
            }
            if (command === "action:reboot") {
                page.systemNote = ok ? qsTr("Reboot command sent.") : qsTr("Operation failed. Please try again.");
                page.systemNoteError = !ok;
            }
            if (command === "action:restore") {
                restoreDialog.busy = false;
                restoreDialog.close();
                page.systemNote = ok ? qsTr("Reset Successful") : qsTr("Operation failed. Please try again.");
                page.systemNoteError = !ok;
            }
            if (command === "feature:autoReboot" && !ok) {
                page.systemNote = qsTr("Operation failed. Please try again.");
                page.systemNoteError = true;
            }
            if (command === "action:shutdown") {
                page.storageEjecting = false;
                // the "Storage ejected" toast and a fresh disk list, or the
                // failure toast.
                page.storageNote = ok ? qsTr("Storage ejected") : qsTr("Operation failed. Please try again.");
                page.storageNoteError = !ok;
                if (ok)
                    page.readFeature(page.deviceRow, "storage");
            }
            if (command === "feature:storage") {
                page.storageBusy = ({});
                page.storageNote = ok ? qsTr("Format succeeded.") : qsTr("Format failed.");
                page.storageNoteError = !ok;
            }
            if (command === "Set47")
                page.readBcConfig(page.deviceRow, 46);
            var reread = { "Set265": 264, "Set440": 439, "Set231": 232 };
            if (reread[command] !== undefined)
                page.readBcConfig(page.deviceRow, reread[command]);
            if (command === "Set343" || command === "Set345") {
                var ts = page.aiTypeList();
                for (var i = 0; i < ts.length; i++)
                    page.readBcConfig(page.deviceRow, 342, page.aiBody(ts[i]));
            }
        }
        // The Test buttons.
        function onFeatureTested(row, name, result) {
            if (row !== page.deviceRow)
                return;
            testBusy.close();
            var d = testResult;
            if (result.ok) {
                d.title = name === "email" ? qsTr("Email") : qsTr("FTP");
                d.message = name === "email"
                    ? qsTr("Test email sent. It should reach the recipient's inbox shortly.")
                    : qsTr("FTP upload test succeeded!");
                d.detail = "";
            } else if (result.error) {
                d.title = qsTr("Error");
                d.message = result.error;
                d.detail = "";
            } else if (name === "email") {
                // Title: the SMTP reply when non-zero, else the code; the
                // text by code (default 400).
                var code = result.code > 0 ? result.code : 400;
                var smtp = result.smtpRsp > 0 ? result.smtpRsp : 0;
                var msgs = {
                    400: qsTr("Something went wrong. Another email address may work."),
                    481: qsTr("The mail server didn't answer. Check its SMTP address and port."),
                    482: qsTr("The mail server refused the login. Two things to check:\n1. SMTP must be turned on for your mailbox. Your email provider's help pages say how.\n2. The address and password must be right. Some providers want a separate app password here, which you create in your email account."),
                    483: qsTr("The device has a network problem. Try once more."),
                    484: qsTr("Is the email address spelled right? If so, try a different one."),
                    485: qsTr("The device can't send email at the moment. Try again in a while.") };
                d.title = (smtp !== 0 ? smtp : code) + " " + qsTr("Error");
                d.message = msgs[code] !== undefined ? msgs[code] : msgs[400];
                d.detail = "";
            } else {
                var fcode = result.code > 0 ? result.code : 450;
                var fmsgs = {
                    450: qsTr("Unknown error. Please try again."),
                    451: qsTr("The server refused the login.\nAre the username and password right?\nMay this account log in?"),
                    452: qsTr("The FTP server wouldn't create the folder.\nIs it out of space?\nMay this account create folders?"),
                    453: qsTr("The FTP server wouldn't take the file.\nIs it out of space?\nMay this account upload files?"),
                    454: qsTr("Connection failed. Please check your network connection.") };
                d.title = fcode + " " + qsTr("Error");
                d.message = fmsgs[fcode] !== undefined ? fmsgs[fcode] : fmsgs[450];
                d.detail = "";
            }
            d.open();
        }
        function onPageReadDone(row, read, unreachable) {
            if (read.scope !== page.readScope)
                return; // asked for by another camera or section
            var key = page.readKey(read);
            if (unreachable === (page.unreachableReads[key] !== undefined))
                return;
            var m = Object.assign({}, page.unreachableReads);
            if (unreachable)
                m[key] = read;
            else
                delete m[key];
            page.unreachableReads = m;
        }
        function onFeatureLoaded(row, name, value, supported) {
            if (name === "privacyMode" && row === page.deviceRow)
                page.privacyOn = supported && value !== null && value !== undefined && value.state === true;
            if (name === "userCfg" && Devices.cameraInfo(row).hostId === page.camera.hostId)
                page.takeRole(row, value, supported);
            // The hub's files follow its audio config when it lists
            // supportAudioFileList (first read only: a write's read-back
            // carries no range).
            if (name === "deviceAudioCfg" && row === page.deviceRow && supported && value && value.range
                    && value.range.supportAudioFileList === true)
                page.readFeature(row, "hubAudioFileList");
            // the card fetch's own reads; with the config, the V2 schedule
            // (range.supportSceneScheduleV2), else the V1 one. The schedule
            // goes only after 601, 603 and 621 all succeeded.
            var probeRead = row === page.deviceRow && page.scenesPending[name] === true;
            if (probeRead) {
                var pend = Object.assign({}, page.scenesPending);
                delete pend[name];
                if (!supported) {
                    page.scenesFailed = true;
                    pend = ({});
                    page.scenesSched = "";
                } else {
                    if (name === "sceneMode" && value && value.range)
                        page.scenesSched = value.range.supportSceneScheduleV2 === true ? "sceneScheduleV2"
                                         : value.range.supportSchedule === true ? "sceneScheduleV1" : "";
                    if (Object.keys(pend).length === 0 && page.scenesSched !== "") {
                        pend[page.scenesSched] = true;
                        Devices.fetchFeature(row, page.scenesSched);
                        page.scenesSched = "";
                    }
                }
                page.scenesPending = pend;
            }
            // a failed later 601 read (after a scene delete) leaves the
            // stored config as it was.
            if (!probeRead && name === "sceneMode" && !supported && row === page.deviceRow
                    && page.features.sceneMode && page.features.sceneMode.supported)
                return;
            if (name === "hostEntryGates") {
                if (supported && value && value.range && Devices.cameraInfo(row).hostId === page.camera.hostId)
                    page.hostEntryCfg = { "hostId": page.camera.hostId, "gates": value.range };
                return;
            }
            if (name === "entryGates") {
                if (row === page.deviceRow && supported && value && value.range) {
                    page.entryCfg = { "row": row, "gates": value.range };
                    if (value.range.scenes === true)
                        page.probeScenes();
                    // the privacy state picks the settings tree. reads it for
                    // every role on a lone camera; behind an NVR / hub only's
                    // admin read does.
                    if (!page.isNvr || page.isAdmin)
                        Devices.fetchFeature(row, "privacyMode");
                    // The PIR entry's mains check.
                    if (value.range.pir === true && value.range.battery === true)
                        Devices.fetchFeature(row, "batteryInfo");
                }
                return;
            }
            // A second lens's read (the object-size dialog asks per lens) isn't
            // the page's copy, which is lens 1 / the channel.
            if (value && value["@lens"] !== undefined && value["@lens"] > 0)
                return;
            // A write's read-back carries no range (it skips the ability
            // read); keep the one the first read brought.
            var withRange = function(old) {
                if (!value || value.range !== undefined || !old || !old.value || old.value.range === undefined)
                    return value;
                var v = Object.assign({}, value);
                v.range = old.value.range;
                return v;
            };
            // Every camera on the NVR has its own buzzer task.
            // A hub camera's ungated read (hubRingTask) stands for its task.
            if (name === "buzzerTask" || name === "hubRingTask" || name === "mdAlarmAudio") {
                if (Devices.cameraInfo(row).hostId !== page.camera.hostId)
                    return;
                var isTask = name !== "mdAlarmAudio";
                var bt = Object.assign({}, isTask ? page.buzzerTasks : page.buzzerMd);
                bt[row] = { "value": withRange(bt[row]),
                            "supported": supported && (name !== "hubRingTask" || (value !== null && value !== undefined && Object.keys(value).length > 0)) };
                if (isTask)
                    page.buzzerTasks = bt;
                else
                    page.buzzerMd = bt;
                return;
            }
            if (page.camRoute(name)) {
                if (Devices.cameraInfo(row).hostId !== page.camera.hostId)
                    return;
                var all = Object.assign({}, page.camFeat);
                var m = Object.assign({}, all[name] || {});
                m[row] = { "value": withRange(m[row]), "supported": supported };
                all[name] = m;
                page.camFeat = all;
                return;
            }
            if (name === "timeLapse" && page.category === "storage") {
                if (row === page.storageRecRow) {
                    var keep = page.storageTl && page.storageTl.range;
                    var tv = supported && value ? Object.assign({}, value) : null;
                    if (tv && tv.range === undefined && keep) tv.range = page.storageTl.range;
                    page.storageTl = tv;
                }
                return;
            }
            if (name === "recordOverwrite") {
                if (row === page.storageRecRow)
                    page.storageRec = supported && value ? value : ({});
                return;
            }
            if (name === "recordSchedule" && row !== page.deviceRow) {
                if (page.category === "recording" && Devices.cameraInfo(row).hostId === page.camera.hostId) {
                    var rsm = Object.assign({}, page.recSchedules);
                    if (supported && value) rsm[row] = withRange(rsm[row] ? { "value": rsm[row] } : null);
                    else delete rsm[row];
                    page.recSchedules = rsm;
                }
                return;
            }
            if (row !== page.deviceRow)
                return;
            // The mask editors read each lens; the page keeps the camera's own.
            if ((name === "privacyMask" || name === "polygonMask" || name === "encodeCfg")
                    && value && value["@lens"] !== undefined)
                return;
            if (page.batteryDiyPending !== null && name === page.batteryDiyPending.source) {
                var bmode = supported && value ? (name === "batteryMode" ? value.mode : value.adapterWorkMode) : "";
                page.batteryDiyFinish(bmode || "");
            }
            // A hub's battery camera not on mains asks its battery mode.
            if (name === "batteryInfo" && row === page.deviceRow)
                page.pirPowered = supported === true && value && value.powerSupplyStatus === "normal";
            if (name === "batteryInfo" && row === page.deviceRow)
                page.batteryTitlePower = supported === true && value && value.range
                                         && value.range.supportAdapterMode === true && value.hasPowerSupplyStatus === true;
            if (name === "batteryInfo" && supported && value && value.range && page.category === "recording"
                    && page.hostIsHub && value.range.supportBatteryMode === true
                    && !(value.range.supportAdapterMode === true && value.hasPowerSupplyStatus === true
                         && value.powerSupplyStatus === "normal"))
                page.readFeature(page.deviceRow, "batteryMode");
            if (name === "ispScene") {
                if (supported && value && value.videoParamSet) {
                    var scs = Object.assign({}, page.ispScenes);
                    scs[value.videoParamSet] = value;
                    page.ispScenes = scs;
                }
                return;
            }
            if (name === "encodeCfg" || name === "encodeDefaults") {
                var restart = StreamTable.restartState(page.encRestarts, page.encKey, Date.now());
                // An answer without streams isn't the camera's either.
                var answered = supported && value["mainStream/present"] === true;
                // The defaults don't change: one failed read doesn't undo them.
                if (!answered && page.feat(name) !== null && (restart !== "" || name === "encodeDefaults"))
                    return;
                // The camera is back. (The read-back of a write has no range;
                // it isn't the camera's answer after the restart.) The picture
                // settings follow the frame rate, so they're read again too.
                if (answered && restart === "read" && name === "encodeCfg" && value.range !== undefined) {
                    page.encRestarts = StreamTable.withoutRestart(page.encRestarts, page.encKey);
                    page.readBcConfig(page.deviceRow, 26);
                }
            }
            var f = Object.assign({}, page.features);
            f[name] = { "value": withRange(f[name]), "supported": supported };
            page.features = f;
            // The scene is read for the mode in force, and again after the
            // mode changes.
            if (name === "nightVisionMode" && supported && value.mode)
                page.readFeature(page.deviceRow, "nightVisionScene", { "mode": value.mode });
        }
        function onAlertsLoaded(row, values) {
            if (row === page.deviceRow)
                page.alerts = values;
        }
        function onPortsLoaded(row, values) {
            if (row === page.deviceRow) {
                page.ports = values;
                page.portsReady = true;
            }
        }
        function onBcConfigLoaded(row, cmdId, values, lens) {
            // A one-lens read (the zone editor's) isn't the channel's config.
            if (row !== page.deviceRow || (lens !== undefined && lens >= 0))
                return;
            if (cmdId === 26) {
                page.img = values;
                page.imgReady = true;
                // each scene's picture, when the camera has them.
                if (values.videoParamSet && Object.keys(page.ispScenes).length === 0)
                    for (var sc of ["dayColor", "nightBw", "nightColor"])
                        page.readFeature(page.deviceRow, "ispScene", { "videoParamSet": sc });
            } else if (cmdId === 80) {
                var info = Object.assign({}, values);
                if (info.model === undefined && info.type !== undefined)
                    info.model = info.type;
                if (info.firmVer === undefined && info.firmwareVersion !== undefined)
                    info.firmVer = info.firmwareVersion;
                if (info.hardVer === undefined && info.hardwareVersion !== undefined)
                    info.hardVer = info.hardwareVersion;
                page.settings = ({ "GetDevInfo": { "DevInfo": info } });
                page.fetched = true;
            } else if (cmdId === 342 && values.type !== undefined) {
                var a = Object.assign({}, page.aiSens);
                a[values.type] = values;
                page.aiSens = a;
            } else if (cmdId === 54) {
                page.rec = values;
                page.recReady = true;
            } else if (cmdId === 46) {
                page.md = values;
                page.mdReady = true;
            } else if (cmdId === 264) {
                page.speakerBc = values;
            } else if (cmdId === 439) {
                page.denoiseBc = values;
            } else if (cmdId === 232) {
                page.sirenBc = values;
            }
        }
    }
    Timer { id: savedTimer; interval: 2500; onTriggered: if (page.saveState === "saved") page.saveState = "" }

    // App setting, not a device's (read by the player whenever a stream opens).
    Settings {
        id: videoStore
        category: "video"
        property bool hardwareDecode: true
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // ===================== Scope rail =====================
        Rectangle {
            Layout.preferredWidth: 300
            Layout.fillHeight: true
            color: Theme.rail

            Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.border }

            Flickable {
                anchors.fill: parent
                contentHeight: rail.implicitHeight + 40
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                ColumnLayout {
                    id: rail
                    x: 14; y: 20
                    width: parent.width - 28
                    spacing: 22

                    // ---- Camera ----
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        ScopeLabel { text: qsTr("CAMERA"); dot: Theme.scopeCamera }

                        CameraComboBox {
                            id: deviceCombo
                            Layout.fillWidth: true
                            implicitHeight: 66
                            // Headless runs (RL_SETTINGS_ROW) open a given camera.
                            property bool initialRowDone: typeof initialSettingsRow === "undefined"
                                                          || initialSettingsRow <= 0
                            function takeInitialRow() {
                                if (!initialRowDone && count > initialSettingsRow) {
                                    initialRowDone = true;
                                    page.held = null; // this choice counts
                                    currentIndex = initialSettingsRow;
                                }
                            }
                            onCountChanged: takeInitialRow()
                            Component.onCompleted: takeInitialRow()
                            onCurrentIndexChanged: {
                                page.retries = 0;
                                page.deviceRow = currentIndex;
                                page.refreshCamera();
                                // Loaded (role and gates too) once the change
                                // settles, and only while the page is shown.
                                page.stale = true;
                                Qt.callLater(page.loadIfShown);
                            }
                            background: Rectangle {
                                radius: 10
                                color: deviceCombo.hovered ? Theme.surfaceAlt : Theme.surface
                                border.color: deviceCombo.activeFocus ? Theme.accent : Theme.border
                            }
                            indicator: Item {}   // the ▾ is part of contentItem
                            contentItem: RowLayout {
                                spacing: 12
                                Rectangle {
                                    Layout.leftMargin: 10
                                    implicitWidth: 44; implicitHeight: 44; radius: 8
                                    color: Theme.cameraTile
                                    IconImage {
                                        anchors.centerIn: parent
                                        source: "qrc:/icons/ui/nav-video.png"
                                        sourceSize: Qt.size(20, 20)
                                        color: Theme.text
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Text {
                                        Layout.fillWidth: true
                                        text: page.cameraName.length > 0 ? page.cameraName : qsTr("Select a camera")
                                        color: Theme.text
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: page.isNvr ? qsTr("Channel %1 · %2").arg((page.camera.channel || 0) + 1).arg(page.hostName)
                                                         : (page.camera.model || page.camera.addr || "")
                                        color: Theme.textMuted
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                    }
                                }
                                Text {
                                    Layout.rightMargin: 12
                                    text: "▾"
                                    color: Theme.textMuted
                                    font.pixelSize: 12
                                }
                            }
                        }

                        Repeater {
                            model: page.categories
                            NavItem {
                                required property var modelData
                                visible: (modelData.scope === "camera" || (modelData.scope === "nvr" && !page.isNvr))
                                         && page.shown(modelData.key)
                                key: modelData.key
                                icon: modelData.icon
                            }
                        }
                    }

                    // ---- NVR ----
                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: page.isNvr
                        spacing: 8
                        ScopeLabel { text: qsTr("NVR"); dot: Theme.scopeNvr }
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 66
                            radius: 10
                            color: Theme.surface
                            border.color: Theme.border
                            RowLayout {
                                anchors.fill: parent
                                spacing: 12
                                Rectangle {
                                    Layout.leftMargin: 10
                                    implicitWidth: 44; implicitHeight: 44; radius: 8
                                    color: Theme.nvrTile
                                    IconImage {
                                        anchors.centerIn: parent
                                        source: "qrc:/icons/ui/nav-storage.png"
                                        sourceSize: Qt.size(20, 20)
                                        color: Theme.scopeNvr
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.rightMargin: 12
                                    spacing: 2
                                    Text {
                                        Layout.fillWidth: true
                                        text: page.hostName
                                        color: Theme.text
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: (page.host.model ? page.host.model + " · " : "")
                                              + page.cameraCount()
                                        color: Theme.textMuted
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                    }
                                }
                            }
                        }
                        Repeater {
                            model: page.categories
                            NavItem {
                                required property var modelData
                                // As the camera list: an entry that isn't
                                // shown() would open the first one that is.
                                visible: modelData.scope === "nvr" && page.shown(modelData.key)
                                key: modelData.key
                                icon: modelData.icon
                            }
                        }
                    }

                    // ---- This computer ----
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        ScopeLabel { text: qsTr("THIS COMPUTER"); dot: Theme.scopeApp }
                        Repeater {
                            model: page.categories
                            NavItem {
                                required property var modelData
                                visible: modelData.scope === "app"
                                key: modelData.key
                                icon: modelData.icon
                            }
                        }
                    }
                }
            }
        }

        // ===================== Content =====================
        // An Item, so the column's width comes from the window and never
        // from what it holds (sized from that width).
        Item {
            id: contentArea
            Layout.fillWidth: true
            Layout.fillHeight: true
            readonly property real baseMargin: Math.max(24, Math.min(48, width * 0.04))
            // Wide windows: the cards in up to Theme.settingsMaxColumns
            // columns (CardMasonry), each Theme.settingsCardMinWidth ..
            // settingsCardMaxWidth wide, never more columns than the section
            // has cards; the header spans exactly the columns in use and the
            // block is centred in the spare width.
            readonly property int fitColumns: Math.max(1, Math.min(Theme.settingsMaxColumns,
                Math.floor((width - 2 * baseMargin + Theme.settingsCardGap)
                           / (Theme.settingsCardMinWidth + Theme.settingsCardGap))))
            readonly property int sectionCards: sectionLoader.item && sectionLoader.item.shownCards !== undefined
                                                ? sectionLoader.item.shownCards : -1
            readonly property int cardColumns: sectionCards < 1 ? fitColumns
                : Math.max(1, Math.min(fitColumns, sectionCards + (previewShown ? 1 : 0)))
            readonly property real columnWidth: Math.min(cardColumns * Theme.settingsCardMaxWidth
                                                         + (cardColumns - 1) * Theme.settingsCardGap,
                                                         width - 2 * baseMargin)
            readonly property real sideMargin: Math.max(baseMargin, Math.floor((width - columnWidth) / 2))
            readonly property real cardWidth: (columnWidth - (cardColumns - 1) * Theme.settingsCardGap) / cardColumns
            // Display with two or more columns: the live preview takes the
            // first column and stays beside the cards.
            readonly property bool previewShown: page.visible && page.category === "display"
                                                 && page.deviceRow >= 0 && !page.isStream
            readonly property bool previewBeside: previewShown && cardColumns >= 2

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // ---- Scope header ----
                // Stays put while the section scrolls, and so does Display's
                // preview under it.
                // Never wider than the cards below: the wrapped subtitle's
                // unwrapped implicit width used to widen it, pushing the save
                // state past the column's right edge.
                RowLayout {
                    Layout.leftMargin: contentArea.sideMargin
                    Layout.topMargin: 28
                    Layout.preferredWidth: contentArea.columnWidth
                    Layout.maximumWidth: contentArea.columnWidth
                    spacing: 24
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 0
                        Layout.minimumWidth: 0
                        spacing: 8
                        Rectangle {
                            implicitWidth: pillRow.implicitWidth + 20
                            implicitHeight: 24
                            radius: 12
                            color: Qt.rgba(page.scopeColor.r, page.scopeColor.g, page.scopeColor.b, 0.12)
                            border.color: Qt.rgba(page.scopeColor.r, page.scopeColor.g, page.scopeColor.b, 0.35)
                            Row {
                                id: pillRow
                                anchors.centerIn: parent
                                spacing: 8
                                Rectangle { width: 7; height: 7; radius: 3.5; color: page.scopeColor
                                            anchors.verticalCenter: parent.verticalCenter }
                                Text {
                                    text: page.effectiveScope === "app" ? qsTr("This computer")
                                        : page.effectiveScope === "nvr" ? qsTr("NVR · %1").arg(page.hostName)
                                        : qsTr("Camera · %1").arg(page.cameraName)
                                    color: page.scopeColor
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                }
                            }
                        }
                        Text {
                            text: page.labelOf(page.category)
                            color: Theme.text
                            font.pixelSize: 26
                            font.weight: Font.Bold
                        }
                        Text {
                            Layout.fillWidth: true
                            text: page.effectiveScope === "app"
                                  ? qsTr("Saved in Reolink Client on this computer. Doesn't change any camera or NVR.")
                                  : page.effectiveScope === "nvr"
                                  ? ((page.host.channelCount || 0) === 1 ? qsTr("Changes apply to the NVR and its camera.")
                                                     : qsTr("Changes apply to the NVR and all %1 of its cameras.").arg(page.host.channelCount || 0))
                                  : qsTr("Changes apply to %1 only.").arg(page.cameraName)
                            color: Theme.textSoft
                            font.pixelSize: 14
                            wrapMode: Text.WordWrap
                        }
                    }
                    // Save state (wraps when long, e.g. a save error)
                    // Not filling (a nested layout does by default): its own
                    // width at the right edge, however wide the columns get.
                    RowLayout {
                        Layout.fillWidth: false
                        Layout.alignment: Qt.AlignBottom | Qt.AlignRight
                        Layout.maximumWidth: contentArea.columnWidth * 0.4
                        spacing: 6
                        visible: page.effectiveScope !== "app"
                        BusyIndicator {
                            visible: page.saveState === "saving"
                            running: visible
                            Layout.preferredWidth: 16; Layout.preferredHeight: 16
                            Layout.alignment: Qt.AlignVCenter
                        }
                        IconImage {
                            visible: page.saveState === "saved" || page.saveState === "error"
                            source: page.saveState === "error" ? "qrc:/icons/ui/warning.png" : "qrc:/icons/ui/check.png"
                            sourceSize: Qt.size(16, 16)
                            color: page.saveState === "error" ? Theme.danger : Theme.online
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Text {
                            text: page.saveState === "saving" ? qsTr("Saving…")
                                : page.saveState === "saved" ? qsTr("Saved")
                                : page.saveState === "error" ? qsTr("Couldn't save: %1").arg(page.saveError)
                                : qsTr("Changes save as you make them")
                            color: page.saveState === "error" ? Theme.dangerText : Theme.textMuted
                            font.pixelSize: 13
                            // Only as wide as it needs (so the icon sits next
                            // to it), wrapping past 40% of the column.
                            Layout.maximumWidth: contentArea.columnWidth * 0.4 - 22
                            wrapMode: Text.WordWrap
                            horizontalAlignment: Text.AlignRight
                            Layout.alignment: Qt.AlignVCenter
                        }
                    }
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.topMargin: 20

                    // Display: the camera's live picture
                    // One column: above the cards, at most
                    // Theme.settingsPreviewMaxShare of the page's height.
                    // Wider: in the first column, beside them.
                    CameraPreview {
                        id: preview
                        x: contentArea.sideMargin
                        width: contentArea.previewBeside ? contentArea.cardWidth : contentArea.columnWidth
                        height: implicitHeight
                        maxHeight: contentArea.previewBeside ? parent.height
                                 : Math.max(Theme.settingsPreviewNarrowMinHeight,
                                            Math.min(Theme.settingsPreviewMaxHeight,
                                                     page.height * Theme.settingsPreviewMaxShare))
                        minHeight: contentArea.previewBeside ? Theme.settingsPreviewMinHeight
                                                             : Theme.settingsPreviewNarrowMinHeight
                        visible: active
                        row: page.deviceRow
                        active: contentArea.previewShown
                    }

                    Flickable {
                        id: contentFlick
                        anchors.fill: parent
                        anchors.topMargin: preview.visible && !contentArea.previewBeside ? preview.height + 20 : 0
                        contentHeight: content.implicitHeight + 52
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                        ColumnLayout {
                            id: content
                            readonly property real besideShift: contentArea.previewBeside
                                                                ? contentArea.cardWidth + Theme.settingsCardGap : 0
                            x: contentArea.sideMargin + besideShift
                            width: contentArea.columnWidth - besideShift
                            spacing: 20

                            // ---- Banners ----
                            Banner {
                                visible: !page.isAdmin && page.deviceRow >= 0 && page.effectiveScope !== "app" && !page.isStream
                                icon: "lock"
                                text: qsTr("This account isn't an administrator, so these settings are read-only.")
                            }
                            Banner {
                                visible: page.loadNote.length > 0 && page.effectiveScope !== "app"
                                icon: "info"
                                text: page.loadNote
                            }
                            Banner {
                                visible: Object.keys(page.unreachableReads).length > 0 && page.effectiveScope !== "app"
                                icon: "info"
                                text: qsTr("Failed to load. Click to try again.")
                                actionText: qsTr("Retry")
                                onAction: page.retryUnreachable()
                            }

                            SportsStatusCard {
                                Layout.fillWidth: true
                                visible: page.sportActive && page.effectiveScope !== "app"
                                status: page.sportStatus
                            }

                            // ---- Section ----
                            Loader {
                                id: sectionLoader
                                Layout.fillWidth: true
                                sourceComponent: {
                                    if (page.scopeOf(page.category) !== "app" && (page.deviceRow < 0 || page.isStream))
                                        return noDevicePanel;
                                    switch (page.category) {
                                    case "light": return lightPanel;
                                    case "sounds": return soundsPanel;
                                    case "hubAudio": return hubAudioPanel;
                                    case "chime": return chimePanel;
                                    case "display": return displayPanel;
                                    case "detection": return detectionPanel;
                                    case "recording": return recordingPanel;
                                    case "battery": return batteryPanel;
                                    case "scenes": return scenesPanel;
                                    case "ptz": return ptzPanel;
                                    case "cameras": return camerasPanel;
                                    case "rules": return rulesPanel;
                                    case "linking": return linkingPanel;
                                    case "reoNeura": return reoNeuraPanel;
                                    case "privacy": return privacyPanel;
                                    case "repeater": return repeaterPanel;
                                    case "lightHome": return lightHomePanel;
                                    case "lightMd": return lightMdPanel;
                                    case "lightAudio": return lightAudioPanel;
                                    case "pir": return pirPanel;
                                    case "network": return networkPanel;
                                    case "notifications": return notificationsPanel;
                                    case "storage": return storagePanel;
                                    case "nvrRecord": return nvrRecordPanel;
                                    case "users": return usersPanel;
                                    case "time": return timePanel;
                                    case "system": return systemPanel;
                                    case "general": return generalPanel;
                                    default: return noDevicePanel;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Add-user / change-password dialog for the Users panel.
    UserEditDialog { id: userDialog; deviceRow: page.deviceRow }
    BcUserDialog { id: bcUserDialog; deviceRow: page.deviceRow }
    DetectionZoneDialog { id: zoneDialog }
    TargetSizeDialog { id: targetSizeDialog }
    MotionSensitivityDialog { id: mdSensDialog }
    // The old motion schedule (written back as <MD><timeBlockList>).
    AlarmScheduleDialog {
        id: mdSchedule
        onSaveRequested: (writes, synced) => {
            if (writes.length === 0 || writes[0].timeTable.length === 0) return;
            var md = writes[0].timeTable.filter(function(e) { return e.type === "md"; })[0]
                     || writes[0].timeTable[0];
            Devices.writeFeature(page.deviceRow, "mdSens", { "timeTable": md.valueTable });
        }
    }
    PrivacyMaskDialog { id: maskDialog }
    PolygonMaskDialog { id: polygonDialog }
    TrackMaskDialog { id: trackMaskDialog }
    SmartAiRulesDialog { id: smartAiDialog }
    FlowRulesDialog { id: flowRulesDialog }
    HeatmapChannelsDialog { id: heatmapChannelsDialog }
    // The record schedules. The camera Record page: the alarm cell passes the
    // non-timer types (legacy: all, with the alarm/timer legend); the timer
    // cell only the timer entry. Saving merges by type, or for legacy
    // replaces the timeTable. The alarm save goes through the battery-mode
    // check ('alarmSchedule'); its toast names this channel when a table
    // changed.
    TriggerRecordDialog { id: triggerRecordDialog }
    SceneAlarmTypeDialog { id: sceneAlarmTypeDialog }
    BatteryModeDialog { id: batteryModeDialog }
    PowerSwitchDialog { id: powerSwitchDialog }
    SmartBatteryModeDialog {
        id: smartBatteryDialog
        deviceRow: page.deviceRow
        pm: page.feat("powerMode")
        enabledCtl: page.isAdmin
        onToast: (m) => page.toastRequested(m)
        onFpsRequested: page.openPowerModeFps(qsTr("Low Frame Rate"))
    }
    PowerModeFpsDialog {
        id: powerModeFps
        onPicked: (fps) => page.batteryDiyWrite("powerModeFps",
                                                () => Devices.writeFeature(page.deviceRow, "powerMode", { "fps": fps }))
    }
    function openPowerModeFps(title) { powerModeFps.openFor(page.feat("powerMode"), title); }
    // The long-run pre-record's frame rate (saved through the battery-mode
    // check as 'longRunModeFps'), its Schedule and the first-enable notice.
    PowerModeFpsDialog {
        id: preRecordFps
        bottomTip: qsTr("Fewer frames per second save battery. More make the video smoother.")
        onPicked: (fps) => page.batteryDiyWrite("longRunModeFps",
                                                () => Devices.writeFeature(page.deviceRow, "preRecord", { "fps": fps }))
    }
    PreRecordPlanDialog {
        id: preRecordPlan
        onToast: (text) => page.toastRequested(text)
        onSaved: (mode, plans) => page.batteryDiyWrite("preRecordPlan",
            () => Devices.writeFeature(page.deviceRow, "preRecord", { "mode": mode, "planTime": plans }))
    }
    Settings { id: preRecordSeen; category: "preRecord"; property bool switchDialogShown: false }
    ConfirmDialog {
        id: preRecordAsk
        title: qsTr("Enable Pre-Recording")
        message: qsTr("The seconds before motion will be recorded too, which uses more battery. Turn it on?")
        onConfirmed: {
            page.writePreRecordEnable(true);
            preRecordSeen.switchDialogShown = true;
        }
    }
    function writePreRecordEnable(v) {
        page.batteryDiyWrite("preRecordEnable", () => Devices.writeFeature(page.deviceRow, "preRecord", { "enable": v }));
    }
    function switchPreRecord(v) {
        if (v && !preRecordSeen.switchDialogShown)
            preRecordAsk.open();
        else
            page.writePreRecordEnable(v);
    }
    AlarmScheduleDialog {
        id: recSchedule
        property bool legacySave: false
        property bool timerSave: false
        property var before: ({})       // row -> the entries offered, as read
        onSaveRequested: (writes, synced) => {
            if (writes.length === 0) return;
            var legacy = legacySave;
            var changed = writes.some(function(w) {
                var b = recSchedule.before[w.row] || [];
                return b.length !== w.timeTable.length || w.timeTable.some(function(e) {
                    var o = b.filter(function(x) { return x.type === e.type; })[0];
                    return !o || o.valueTable !== e.valueTable;
                });
            });
            var apply = function() {
                for (var i = 0; i < writes.length; i++) {
                    var row = writes[i].row, w = writes[i].timeTable;
                    var cur = row === page.deviceRow ? page.feat("recordSchedule") : page.recSchedules[row];
                    if (!cur) continue;
                    var tt = legacy ? w : (cur.timeTable || []).map(function(e) {
                        for (var j = 0; j < w.length; j++)
                            if (w[j].type === e.type) return w[j];
                        return e;
                    });
                    Devices.writeFeature(row, "recordSchedule", { "timeTable": tt });
                }
            };
            if (timerSave || !page.isNvr) {
                apply();
                return;
            }
            var ci = Devices.cameraInfo(page.deviceRow);
            var name = ci.name || qsTr("Channel %1").arg(String(ci.channel + 1).padStart(2, "0"));
            page.batteryDiyWrite("alarmSchedule", apply,
                                 changed ? qsTr("Schedule saved. %1 is now on Custom.").arg(name) : "");
        }
    }
    function openRecordSchedule(timer) {
        var rs = page.feat("recordSchedule");
        if (!rs) return;
        var rr = rs.range || {};
        var legacy = rs.scheduleVersion === 1;
        var all = rs.timeTable || [];
        var on = [];
        if (rr.supportTimingRecord) on.push("timer");
        if (rr.alarmInPortCount > 0) on.push("pir");
        if (rr.md) on.push("md");
        var pick = function(v) {
            var t = v && v.timeTable ? v.timeTable : [];
            if (timer) return t.filter(function(e) { return e.type === "timer"; });
            if (legacy) return on.map(function(k) {
                var f = t.filter(function(e) { return e.type === k; })[0];
                return f || { "type": k, "valueTable": "0".repeat(168) };
            });
            return t.filter(function(e) { return e.type !== "timer"; });
        };
        var others = [], before = {};
        if (page.isNvr) {
            for (var r in page.recSchedules) {
                var orow = parseInt(r), oci = Devices.cameraInfo(orow);
                if (!page.hostIsHub && !oci.online) continue;
                var ov = page.recSchedules[r];
                others.push({ "row": orow, "channel": oci.channel, "name": oci.name, "online": oci.online === true,
                              "timeTable": pick(ov) });
                before[orow] = pick(ov);
            }
            others.sort(function(a, b) { return a.channel - b.channel; });
        }
        recSchedule.legacySave = legacy && !timer;
        recSchedule.timerSave = timer;
        if (timer) {
            before[page.deviceRow] = pick(rs);
            recSchedule.before = before;
            recSchedule.openFor(page.deviceRow, pick(rs), others,
                qsTr("Choose the hours when the camera records without a break."),
                { "title": qsTr("Timer Schedule"), "onOffLabel": qsTr("Use a schedule"),
                  "offMeansAlways": true,
                  "syncDescription": qsTr("Copy the nonstop recording hours to other cameras.") });
            return;
        }
        // The camera Record page passes a legacy table whole.
        var tt = page.isNvr || !legacy ? pick(rs) : all;
        if (tt.length === 0) tt = [{ "type": "other", "valueTable": "0".repeat(168) }];
        before[page.deviceRow] = pick(rs);
        recSchedule.before = before;
        recSchedule.openFor(page.deviceRow, tt, others,
            qsTr("Choose which events are recorded, and when."), {
                "legacy": legacy,
                "onOffLabel": qsTr("Motion Recording"),
                "legacyTypes": on,
                "legacyDescriptions": rr.supportTimingRecord
                    ? { "alarm": qsTr("Records motion during the hours you choose."),
                        "timer": qsTr("Records nonstop during the hours you choose, and marks where something moved.") }
                    : qsTr("Record differently at different times."),
                "syncDescription": legacy ? qsTr("Copy this schedule to other cameras.")
                                          : qsTr("Copy this schedule and its detection types to other cameras.")
            });
    }
    AlarmScheduleDialog {
        id: buzzerSchedule
        onSaveRequested: (writes, synced) => page.writeSchedules("buzzerTask", writes, false)
    }
    // Event Notifications schedules: saved on this computer (Events), never
    // written to the device.
    AlarmScheduleDialog {
        id: notifySchedule
        onSaveRequested: (writes, synced) => {
            var cfg = Events.notifySettings(page.camera.hostId);
            var cams = cfg.cameras || {};
            for (var i = 0; i < writes.length; i++) {
                var ch = String(Devices.cameraInfo(writes[i].row).channel);
                var c = cams[ch] || {};
                c.timeTable = writes[i].timeTable;
                cams[ch] = c;
            }
            cfg.cameras = cams;
            Events.setNotifySettings(page.camera.hostId, cfg);
        }
    }
    // Camera Images schedule: each saved entry's table replaces the read
    // entry of that type.
    AlarmScheduleDialog {
        id: photoSchedule
        onSaveRequested: (writes, synced) => {
            var pr = page.feat("photoRecord");
            if (!pr || writes.length === 0) return;
            var saved = writes[0].timeTable;
            var tt = (pr.timeTable || []).map(function(e) {
                for (var j = 0; j < saved.length; j++)
                    if (saved[j].type === e.type) return { "type": e.type, "valueTable": saved[j].valueTable };
                return e;
            });
            Devices.writeFeature(page.deviceRow, "photoRecord", { "timeTable": tt });
        }
    }
    // The email and FTP channel schedules; the feature and legacy flag are
    // set by whoever opens it.
    AlarmScheduleDialog {
        id: taskSchedule
        property string feature: ""
        property bool legacySave: false
        onSaveRequested: (writes, synced) => page.writeSchedules(feature, writes, legacySave)
    }
    ConfirmDialog { id: testResult; notice: true; confirmLabel: qsTr("OK") }
    AppDialog {
        id: testBusy
        closePolicy: Popup.NoAutoClose
        property string text: ""
        contentItem: RowLayout {
            spacing: 12
            BusyIndicator { running: testBusy.visible; implicitWidth: 28; implicitHeight: 28 }
            Text { text: testBusy.text; color: Theme.text; font.pixelSize: 13 }
        }
    }
    function runTest(name) {
        testBusy.text = name === "email" ? qsTr("Email testing...")
                      : qsTr("Testing...");
        testBusy.open();
        Devices.testFeature(page.deviceRow, name, {});
    }

    // Digits only; blank, out of range and a port another service uses are
    // refused.
    AppDialog {
        id: portDialog
        defaultButton: portSaveBtn
        form: true
        property string svc: ""
        property var services: ({})
        property var rng: ({})
        property string error: ""
        width: 380
        title: qsTr("Server Port")
        function openFor(svc, services, rng) {
            portDialog.svc = svc;
            portDialog.services = services;
            portDialog.rng = rng;
            portDialog.error = "";
            portField.text = String((services[svc] || {}).port || "");
            open();
            portField.forceActiveFocus();
        }
        function save() {
            var t = portField.text.trim();
            if (t === "") { portDialog.error = qsTr("Can't be blank"); return; }
            var n = Number(t);
            var min = portDialog.rng.portMin, max = portDialog.rng.portMax;
            if (min !== undefined && (n < min || n > max)) {
                portDialog.error = qsTr("You can only type %1 here.")
                                   .arg(qsTr("Number ranging from 1 to 65535"));
                return;
            }
            var all = ["server", "http", "https", "onvif", "rtsp", "rtmp"];
            for (var i = 0; i < all.length; i++) {
                var o = portDialog.services[all[i]];
                if (all[i] !== portDialog.svc && o && o.port === n) {
                    portDialog.error = qsTr("Port is already in use.");
                    return;
                }
            }
            var v = {};
            v[portDialog.svc] = Object.assign({}, portDialog.services[portDialog.svc] || {}, { "port": n });
            Devices.writeFeature(page.deviceRow, "netPort", v);
            close();
        }
        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacing
            TextField {
                id: portField
                Layout.fillWidth: true
                validator: RegularExpressionValidator { regularExpression: /^\d*$/ }
                inputMethodHints: Qt.ImhDigitsOnly
                color: Theme.text
                font.pixelSize: 13
                leftPadding: 12
                background: Rectangle { radius: 8; color: Theme.surfaceAlt
                                        border.color: portField.activeFocus ? Theme.accent : Theme.border }
                onAccepted: portDialog.save()
                onTextChanged: portDialog.error = ""
            }
            Text { Layout.fillWidth: true; visible: portDialog.error.length > 0; text: portDialog.error
                   color: Theme.danger; font.pixelSize: 12; wrapMode: Text.WordWrap }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                ActionButton { text: qsTr("Cancel"); onClicked: portDialog.close() }
                ActionButton { id: portSaveBtn; text: qsTr("Save"); primary: true; onClicked: portDialog.save() }
            }
        }
    }

    // Default (the device's self-signed certificate) or Custom (a key file
    // ending in .key and a certificate, each read as base64). Save sends
    // clear or import. It opens on Custom only after an import in this
    // session (the device's read carries names, not files); this opens on
    // Custom when the device has a certificate name, showing it, and a new
    // import still needs both files picked again.
    AppDialog {
        id: certDialog
        defaultButton: certSaveBtn
        property string mode: "default"
        property var key: ({ "name": "", "value": "" })
        property var cert: ({ "name": "", "value": "" })
        property string note: ""
        readonly property var rng: page.features.httpsCert && page.features.httpsCert.value
                                   && page.features.httpsCert.value.range ? page.features.httpsCert.value.range : ({})
        readonly property bool keyFormatOk: certDialog.key.name === "" || certDialog.key.name.endsWith(".key")
        // !(default || (cert.name && key.name ends with.key)), and a custom
        // save needs both files' data.
        readonly property bool canSave: certDialog.mode === "default"
            || (certDialog.cert.name !== "" && certDialog.key.name.endsWith(".key")
                && certDialog.cert.value !== "" && certDialog.key.value !== "")
        width: 480
        title: qsTr("Certificate Setup")
        function openFor(cur) {
            var named = cur && (cur.certName || cur.keyName);
            certDialog.mode = named ? "custom" : "default";
            certDialog.cert = { "name": cur && cur.certName ? cur.certName : "", "value": "" };
            certDialog.key = { "name": cur && cur.keyName ? cur.keyName : "", "value": "" };
            certDialog.note = "";
            open();
        }
        function pick(which) {
            certFiles.which = which;
            certFiles.nameFilters = which === "certificate"
                ? [qsTr("Certificates (*.crt *.cer *.pem *.der)"), qsTr("All files (*)")]
                : [qsTr("All files (*)")];
            certFiles.open();
        }
        function loaded(which, url) {
            var max = certDialog.rng.maxData !== undefined ? Math.floor(certDialog.rng.maxData / 4) * 3 : 15357;
            var r = Devices.readFileBase64(url, max);
            if (!r.ok) {
                certDialog.note = qsTr("Upload failed.") + " " + (r.error || "");
                return;
            }
            var nameMax = certDialog.rng.maxName !== undefined ? certDialog.rng.maxName : 127;
            if (r.name.length > nameMax) {
                certDialog.note = qsTr("Upload failed.") + " " + qsTr("The file name is too long.");
                return;
            }
            if (which === "certificate")
                certDialog.cert = { "name": r.name, "value": r.value };
            else
                certDialog.key = { "name": r.name, "value": r.value };
            certDialog.note = qsTr("Uploaded.");
        }
        function save() {
            if (certDialog.mode === "default")
                Devices.writeFeature(page.deviceRow, "httpsCert", { "action": "clear" });
            else
                Devices.writeFeature(page.deviceRow, "httpsCert", {
                    "action": "import", "cert": certDialog.cert.value, "certName": certDialog.cert.name,
                    "key": certDialog.key.value, "keyName": certDialog.key.name });
            certDialog.key = { "name": "", "value": "" };
            certDialog.cert = { "name": "", "value": "" };
            close();
        }
        FileDialog {
            id: certFiles
            property string which: ""
            fileMode: FileDialog.OpenFile
            onAccepted: certDialog.loaded(which, selectedFile)
        }
        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacing
            Text { Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.textMuted; font.pixelSize: 12
                   text: qsTr("The device made its own certificate. You can replace it with yours.") }
            Repeater {
                model: [{ "k": "default", "t": qsTr("Default") }, { "k": "custom", "t": qsTr("Custom") }]
                RadioButton {
                    required property var modelData
                    checked: certDialog.mode === modelData.k
                    onClicked: certDialog.mode = modelData.k
                    contentItem: Text { leftPadding: 28; text: modelData.t; color: Theme.text; font.pixelSize: 13
                                        verticalAlignment: Text.AlignVCenter }
                }
            }
            Repeater {
                model: certDialog.mode === "custom"
                       ? [{ "w": "private_key", "t": qsTr("Keyfile") }, { "w": "certificate", "t": qsTr("Certificate") }] : []
                RowLayout {
                    required property var modelData
                    readonly property var file: modelData.w === "certificate" ? certDialog.cert : certDialog.key
                    Layout.fillWidth: true
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text { text: modelData.t; color: Theme.text; font.pixelSize: 13 }
                        Text { visible: file.name !== ""; text: file.name; color: Theme.textMuted; font.pixelSize: 12
                               elide: Text.ElideMiddle; Layout.fillWidth: true }
                        Text { visible: modelData.w === "private_key" && !certDialog.keyFormatOk
                               text: qsTr("Invalid Format"); color: Theme.danger; font.pixelSize: 12 }
                    }
                    ActionButton { text: file.name !== "" ? qsTr("Change") : qsTr("Upload")
                                   onClicked: certDialog.pick(modelData.w) }
                }
            }
            ActionButton { visible: certDialog.mode === "custom" && (certDialog.cert.name !== "" || certDialog.key.name !== "")
                           text: qsTr("Remove All"); danger: true
                           onClicked: { certDialog.cert = { "name": "", "value": "" };
                                        certDialog.key = { "name": "", "value": "" }; } }
            Text { Layout.fillWidth: true; visible: certDialog.note !== ""; text: certDialog.note
                   color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                ActionButton { text: qsTr("Cancel"); onClicked: certDialog.close() }
                ActionButton { id: certSaveBtn; text: qsTr("Save"); primary: true; enabled: certDialog.canSave; onClicked: certDialog.save() }
            }
        }
    }

    // Apply sets RecTaskStatus status 1 (cmd 828); Later with "Don't remind
    // me again" ticked stores the recommendation id as ignored for this
    // device.
    AppDialog {
        id: recommendDialog
        defaultButton: applyBtn
        width: 440
        property var recId: undefined
        function openFor(id) { recId = id; ignoreBox.checked = false; open(); }
        title: qsTr("Optimize Storage")
        header: Text {
            text: recommendDialog.title
            color: Theme.text; font.pixelSize: 14; font.bold: true
            horizontalAlignment: Text.AlignHCenter
            topPadding: 16; leftPadding: 16; rightPadding: 16
        }
        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacing
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("This device records to an SD card. Recording only motion saves space, so you can look further back. (This removes the recording schedule of every channel and records nothing but motion.)")
                color: Theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap
            }
            AppCheckBox { id: ignoreBox; text: qsTr("Don't remind me again") }
            ActionButton {
                id: applyBtn
                Layout.fillWidth: true
                text: qsTr("Apply")
                primary: true
                onClicked: {
                    recommendDialog.close();
                    Devices.writeFeature(page.deviceRow, "recTaskStatus", { "status": true });
                }
            }
            ActionButton {
                Layout.fillWidth: true
                text: qsTr("Later")
                onClicked: {
                    if (ignoreBox.checked)
                        page.ignoreRecommend(recommendDialog.recId);
                    recommendDialog.close();
                }
            }
        }
    }

    VideoExportDialog { id: videoExportDialog }
    TimeLapseDialog { id: timeLapseDialog }
    FirmwareDialog { id: firmwareDialog }
    DataMigrateDialog { id: dataMigrateDialog }

    // The Restore screen, as a sheet: its bullets and buttons. Not shown: the
    // cloud-plan / smart-home bullet (Reolink cloud account state, which a
    // LAN client can't read).
    AppDialog {
        id: restoreDialog
        width: 460
        property var rng: ({})
        property bool busy: false
        function openWith(range) { rng = range || ({}); busy = false; open(); }
        // The plain Restore: when the device can keep its password, a
        // proximity check is looked for first and warned about.
        function plainRestore() {
            if (rng.restoreKeepPassword === true && rng.proximityCheck === true) {
                confirmDialog.title = qsTr("Restore");
                confirmDialog.message = qsTr("You have 5 minutes to finish this. After that you'll be asked to confirm who you are.");
                confirmDialog.detail = "";
                confirmDialog.confirmLabel = qsTr("Restore");
                confirmDialog.payload = { action: "restore" };
                confirmDialog.open();
                return;
            }
            start(false);
        }
        function start(keep) {
            busy = true;
            Devices.restoreDevice(page.deviceRow, keep);
        }
        // What the reset clears, then the wait / log-in note.
        readonly property var bullets: {
            var out = [];
            if (rng.homeHub === true) {
                var hub = qsTr("Home Hub");
                out.push(qsTr("%1 forgets everything stored on it, passwords and file encryption codes included. Only the Wi-Fi details, recordings and event history stay.").arg(hub));
                out.push(qsTr("The cameras on %1 lose their connection when it's reset.").arg(hub));
            } else {
                var kept = [];
                if (rng.wifi === true) kept.push(qsTr("Wi-Fi Info"));
                if (rng.record === true) kept.push(qsTr("video recording"));
                var prefix = qsTr("A reset wipes every setting apart from ");
                if (kept.length === 0) out.push(qsTr("A reset wipes every setting on the device."));
                else if (kept.length === 1) out.push(prefix + kept[0]);
                else out.push(prefix + kept[0] + ", " + kept[1]);
            }
            out.push(rng.restoreKeepPassword === true
                     ? qsTr("Give the device 30 seconds to 3 minutes to come back, then log in.")
                     : qsTr("Give it 30 seconds to 3 minutes. Then set the device up again and log in."));
            return out;
        }
        title: qsTr("Restore")
        header: Item {
            implicitHeight: rdTitle.implicitHeight
            Text {
                id: rdTitle
                width: parent.width
                text: restoreDialog.title
                color: Theme.text; font.pixelSize: 14; font.bold: true
                horizontalAlignment: Text.AlignHCenter
                topPadding: 16; leftPadding: 16; rightPadding: 16
            }
        }
        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacing
            Repeater {
                model: restoreDialog.bullets
                RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 8
                    Rectangle {
                        Layout.alignment: Qt.AlignTop
                        Layout.topMargin: 6
                        width: 6; height: 6; radius: 3; color: Theme.textMuted
                    }
                    Text {
                        Layout.fillWidth: true
                        text: modelData
                        color: Theme.textMuted; font.pixelSize: 13; wrapMode: Text.WordWrap
                    }
                }
            }
            Text {
                Layout.fillWidth: true
                visible: restoreDialog.busy
                text: qsTr("Loading…Please wait...")
                color: Theme.textMuted; font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
            }
            ActionButton {
                Layout.fillWidth: true
                Layout.topMargin: Theme.spacing
                visible: restoreDialog.rng.restoreKeepPassword === true
                enabled: !restoreDialog.busy
                text: qsTr("Reset & Keep Device Password")
                onClicked: restoreDialog.start(true)
            }
            ActionButton {
                Layout.fillWidth: true
                Layout.topMargin: restoreDialog.rng.restoreKeepPassword === true ? 0 : Theme.spacing
                enabled: !restoreDialog.busy
                danger: true
                text: qsTr("Restore")
                onClicked: restoreDialog.plainRestore()
            }
            ActionButton {
                Layout.fillWidth: true
                enabled: !restoreDialog.busy
                text: qsTr("Cancel")
                onClicked: restoreDialog.close()
            }
        }
    }

    // Confirmation sheet for destructive actions.
    ConfirmDialog {
        id: confirmDialog
        onCanceled: (payload) => {
            if (payload && payload.action === "feature" && payload.name === "encodeCfg")
                page.streamChangeCanceled();
        }
        onConfirmed: (payload) => {
            if (!payload)
                return;
            if (payload.action === "format")
                Devices.applySetting(page.deviceRow, "Format", { "HddInfo": { "id": [payload.id] } });
            else if (payload.action === "reboot") {
                page.systemNote = "";
                Devices.reboot(payload.row !== undefined ? payload.row : page.deviceRow,
                               payload.channel !== undefined ? payload.channel : -1);
            }
            else if (payload.action === "restore")
                restoreDialog.start(false);
            else if (payload.action === "port")
                Devices.setPortEnabled(page.deviceRow, payload.service, payload.enable);
            else if (payload.action === "feature" && payload.name === "encodeCfg")
                page.writeStreams(payload.value);
            else if (payload.action === "feature")
                Devices.writeFeature(page.deviceRow, payload.name, payload.value);
            else if (payload.action === "bcWrite")
                Devices.writeBcConfig(page.deviceRow, payload.getCmd, payload.setCmd, payload.changes);
            else if (payload.action === "shutdown") {
                page.storageEjecting = true;
                Devices.shutdownDevice(page.deviceRow);
            }
            else if (payload.action === "storageInit") {
                var busy = Object.assign({}, page.storageBusy);
                busy[payload.key] = true;
                page.storageBusy = busy;
                page.storageNote = "";
                Devices.writeFeature(page.deviceRow, "storage",
                                     { "init": [{ "number": payload.number, "storageType": payload.storageType }] });
            }
        }
    }
    function confirmFormat(diskId, label) {
        confirmDialog.title = qsTr("Format %1?").arg(label);
        confirmDialog.message = qsTr("Every recording on this drive will be erased.");
        confirmDialog.detail = qsTr("This can't be undone.");
        confirmDialog.confirmLabel = qsTr("Format drive");
        confirmDialog.payload = { action: "format", id: diskId };
        confirmDialog.open();
    }
    // Its dialog, title and buttons. A camera on a Home Hub reboots on its
    // own channel.
    function confirmReboot(row, channel) {
        confirmDialog.title = qsTr("Reboot Device?");
        confirmDialog.message = row !== undefined ? Devices.nameAt(row) : "";
        confirmDialog.detail = "";
        confirmDialog.confirmLabel = qsTr("Reboot");
        confirmDialog.payload = row !== undefined ? { action: "reboot", row: row, channel: channel }
                                                  : { action: "reboot" };
        confirmDialog.open();
    }
    function confirmPortOff(service, label) {
        confirmDialog.title = qsTr("Turn off %1?").arg(label);
        confirmDialog.message = service === "rtsp"
            ? qsTr("The live grid and live audio use RTSP. Without it, cameras on this NVR show only in HD.")
            : qsTr("Reolink Client uses HTTPS for PTZ, audio and several settings on this device.");
        confirmDialog.detail = "";
        confirmDialog.confirmLabel = qsTr("Turn off");
        confirmDialog.payload = { action: "port", service: service, enable: false };
        confirmDialog.open();
    }
    // A feature write behind a confirmation dialog.
    function confirmFeature(title, message, detail, confirmLabel, name, value) {
        confirmDialog.notice = false;
        confirmDialog.title = title;
        confirmDialog.message = message;
        confirmDialog.detail = detail;
        confirmDialog.confirmLabel = confirmLabel;
        confirmDialog.payload = { action: "feature", name: name, value: value };
        confirmDialog.open();
    }
    // A cmd-25 style write behind a confirmation dialog.
    function confirmBcWrite(title, message, confirmLabel, getCmd, setCmd, changes) {
        confirmDialog.notice = false;
        confirmDialog.title = title;
        confirmDialog.message = message;
        confirmDialog.detail = "";
        confirmDialog.confirmLabel = confirmLabel;
        confirmDialog.payload = { action: "bcWrite", getCmd: getCmd, setCmd: setCmd, changes: changes };
        confirmDialog.open();
    }
    function openUserDialog(mode, name) {
        userDialog.mode = mode;
        userDialog.userName = name || "";
        userDialog.open();
    }

    // ===================== Building blocks =====================
    component ScopeLabel: RowLayout {
        property alias text: lbl.text
        property color dot: Theme.accent
        Layout.leftMargin: 8
        spacing: 8
        Rectangle { implicitWidth: 8; implicitHeight: 8; radius: 4; color: parent.dot }
        Text { id: lbl; color: Theme.textMuted; font.pixelSize: 11; font.weight: Font.DemiBold; font.letterSpacing: 0.9 }
    }

    component NavItem: Rectangle {
        id: nav
        property string key: ""
        property string icon: ""
        readonly property bool current: page.category === key
        readonly property color scopeTint: page.scopeOf(key) === "nvr" && page.isNvr ? Theme.scopeNvr
                                         : page.scopeOf(key) === "app" ? Theme.scopeApp : Theme.scopeCamera
        Layout.fillWidth: true
        implicitHeight: 38
        radius: 8
        color: current ? Theme.navActive : navHover.hovered ? Theme.surface : "transparent"
        activeFocusOnTab: true
        Accessible.role: Accessible.PageTab
        Accessible.name: navText.text
        Rectangle {
            visible: nav.current
            width: 3; height: parent.height - 12; radius: 1.5
            anchors.verticalCenter: parent.verticalCenter
            color: nav.scopeTint
        }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 12
            spacing: 12
            IconImage {
                source: "qrc:/icons/ui/" + nav.icon + ".png"
                sourceSize: Qt.size(18, 18)
                color: nav.current ? Theme.text : Theme.textSoft
            }
            Text {
                id: navText
                Layout.fillWidth: true
                text: page.labelOf(nav.key)
                color: nav.current ? Theme.text : Theme.textSoft
                font.pixelSize: 14
                elide: Text.ElideRight
            }
        }
        border.width: activeFocus ? 2 : 0
        border.color: Theme.accent
        HoverHandler { id: navHover; cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: page.go(nav.key) }
        Keys.onReturnPressed: page.go(nav.key)
        Keys.onSpacePressed: page.go(nav.key)
    }

    component Banner: Rectangle {
        id: banner
        property string icon: "info"
        property alias text: bannerText.text
        // A button at the end of the banner, when set.
        property string actionText: ""
        signal action()
        Layout.fillWidth: true
        implicitHeight: bannerRow.implicitHeight + 20
        radius: 10
        color: Theme.surface
        border.color: Theme.border
        RowLayout {
            id: bannerRow
            anchors.fill: parent
            anchors.margins: 10
            anchors.leftMargin: 14
            spacing: 10
            IconImage {
                source: "qrc:/icons/ui/" + (banner.icon === "lock" ? "lock" : "nav-about") + ".png"
                sourceSize: Qt.size(18, 18)
                color: Theme.textMuted
            }
            Text { id: bannerText; Layout.fillWidth: true; color: Theme.textSoft; font.pixelSize: 13; wrapMode: Text.WordWrap }
            ActionButton {
                visible: banner.actionText.length > 0
                text: banner.actionText
                onClicked: banner.action()
            }
        }
    }

    // The camera's live picture at the top of Display, so a change to the
    // picture shows as it's made. It plays the Fluent stream over RTSP: a
    // native (Baichuan) stream would hold the NVR's media session, which
    // Settings' own native reads need.
    component CameraPreview: Rectangle {
        id: pv
        property int row: -1
        property bool active: false
        // Not a binding: liveUrl() is empty until the device is ready, and
        // nothing about the call itself would change then. Re-asked below.
        property string url: ""
        function refresh() { pv.url = pv.active && pv.row >= 0 ? Devices.liveUrl(pv.row, false) : ""; }
        onActiveChanged: refresh()
        onRowChanged: refresh()
        Connections {
            target: Devices
            function onDataChanged(topLeft, bottomRight) {
                if (pv.row >= topLeft.row && pv.row <= bottomRight.row)
                    pv.refresh();
            }
            function onModelReset() { pv.refresh(); }
        }
        readonly property bool playable: url.startsWith("rtsp://")
        readonly property size declared: row >= 0 ? Devices.declaredSize(row, false) : Qt.size(0, 0)
        readonly property int turn: active ? (page.camera.rotationOverride || 0) : 0
        readonly property real aspect: {
            // The decoded picture's own shape once it plays, else what the
            // camera declares (a Duo 3's sub stream is 1536×432).
            var w = pvVideo.sourceRect.width, h = pvVideo.sourceRect.height;
            if (w <= 0 || h <= 0) { w = declared.width; h = declared.height; }
            if (w <= 0 || h <= 0) { w = 16; h = 9; }
            return turn % 180 === 0 ? w / h : h / w;
        }
        property real maxHeight: Theme.settingsPreviewMaxHeight
        property real minHeight: Theme.settingsPreviewMinHeight
        implicitHeight: Math.max(minHeight, Math.min(maxHeight, width / aspect))
        radius: 10
        color: "black"
        border.color: Theme.border
        clip: true

        // Reads url itself: from onUrlChanged, `playable` may not have
        // caught up yet.
        function restart() {
            if (pv.url.startsWith("rtsp://")) {
                pvPlayer.loop = false;
                pvPlayer.expectedSize = pv.declared;
                pvPlayer.source = pv.url;
                pvPlayer.start();
            } else {
                pvPlayer.stop();
            }
        }
        onUrlChanged: restart()
        Component.onCompleted: refresh()
        Component.onDestruction: pvPlayer.stop()

        StreamPlayer {
            id: pvPlayer
            videoSink: pvVideo.videoSink
            audioEnabled: false
            viewRotation: pv.turn
        }
        VideoOutput {
            SoftwarePicture { anchors.fill: parent }
            id: pvVideo
            anchors.fill: parent
            anchors.margins: 1
            fillMode: VideoOutput.PreserveAspectFit
            orientation: pv.turn
            visible: pvPlayer.state === StreamPlayer.Streaming
        }
        Column {
            anchors.centerIn: parent
            width: parent.width - 48
            spacing: 10
            visible: !pvVideo.visible
            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: pv.playable && pvPlayer.state === StreamPlayer.Connecting
                running: visible
                width: 28; height: 28
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: Theme.textMuted
                font.pixelSize: 13
                text: !pv.playable ? qsTr("No preview: this camera's live picture isn't available over RTSP.")
                    : pvPlayer.state === StreamPlayer.Error ? pvPlayer.errorString
                    : qsTr("Connecting…")
            }
        }
    }

    // ===================== Sections =====================
    Component {
        id: noDevicePanel
        ColumnLayout {
            spacing: 16
            EmptyCard {
                text: page.isStream ? qsTr("Stream URLs have no device settings.")
                                    : qsTr("Add a camera or NVR to see its settings.")
            }
        }
    }

    // ---- Light (Spotlight / Floodlight) ----
    Component { id: lightPanel; LightSection {} }

    // ---- Video & audio (HTTP GetEnc/SetEnc) -------------------------------
    // GetEnc's range lists the resolutions the camera offers, each with its
    // own frame rates and bit rates (a Duo 3: 7680×2160 or 4096×1152), so a
    // resolution change also moves frame rate and bit rate to that profile's
    // defaults. Saving sends the whole Enc object with one change, as
    // reolink_aio does (issue #55).
    // ---- Streams over Baichuan --------------------------------------------
    readonly property var encBc: feat("encodeCfg")
    readonly property var encInitial: feat("encodeDefaults")
    // The native table, or the web interface's range when the device refuses it.
    readonly property var encGroups: {
        var t = feat("encodeTable");
        return t && t.groups && t.groups.length > 0
                ? t.groups : StreamTable.groupsFromRange(page.val("GetEnc", "_range", "Enc"));
    }
    property bool encRefetchIsp: false
    // Cameras restarting for a stream change (StreamTable.withRestart). Each
    // is read again once it's back, as it picks its own video format; until
    // then a failed read keeps the streams already shown.
    property var encRestarts: ({})
    readonly property string encKey: page.camera.hostId + ":" + page.camera.channel
    signal streamChangeCanceled() // the restart question was answered no
    Timer {
        interval: 10000
        repeat: true
        running: page.visible && page.category === "display" && page.encRestarts[page.encKey] !== undefined
        onTriggered: {
            var st = StreamTable.restartState(page.encRestarts, page.encKey, Date.now());
            if (st === "read" && page.hostUp) {
                page.readFeature(page.deviceRow, "encodeCfg");
                page.readFeature(page.deviceRow, "encodeDefaults");
            }
        }
    }
    function writeStreams(w) {
        if (StreamTable.restartsCamera(w, page.encBc ? page.encBc.restartWhenResChanged : false))
            page.encRestarts = StreamTable.withRestart(page.encRestarts, page.encKey, Date.now());
        Devices.writeFeature(page.deviceRow, "encodeCfg", w);
    }
    // One stream's changes, as cmd-57 keys. A change of resolution,
    // encoding format or H.265+ asks first when the reply says the device
    // restarts for it (restartWhenResolutionChanged).
    function saveStream(stream, changes, restartCheck) {
        var w = {};
        for (var k in changes)
            w[stream + "/" + k] = changes[k];
        if (changes.frameRate !== undefined)
            page.encRefetchIsp = true;
        // A new resolution always asks: cameras restart for it (about a
        // minute offline) even when the reply says they don't.
        if (restartCheck && page.encBc && (page.encBc.restartWhenResChanged || changes.width !== undefined)) {
            page.confirmFeature(qsTr("Restart the device?"),
                qsTr("A new resolution or video format needs a restart of the device. Go ahead?"),
                "", qsTr("Continue"), "encodeCfg", w);
            return;
        }
        page.writeStreams(w);
    }
    function sizeLabel(sz) { return String(sz || "").replace("*", " × "); }
    function rateLabel(kbps) {
        var v = parseInt(kbps);
        return v >= 1024 ? qsTr("%1 Mbps").arg(Math.round(v / 1024 * 10) / 10) : qsTr("%1 kbps").arg(v);
    }
    function saveEnc(stream, changes) {
        var enc = JSON.parse(JSON.stringify(page.val("GetEnc","Enc") || {}));
        if (!enc[stream])
            return;
        for (var k in changes)
            enc[stream][k] = changes[k];
        if (changes.size !== undefined) {
            var wh = String(changes.size).split("*");
            enc[stream].width = parseInt(wh[0]);
            enc[stream].height = parseInt(wh[1]);
        }
        enc.channel = Devices.channelOf(page.deviceRow);
        Devices.applySetting(page.deviceRow, "SetEnc", { "Enc": enc });
    }
    // Video quality (HTTP GetEnc/SetEnc), on-screen text (GetOsd/SetOsd), day
    // and night and the image (Baichuan cmd 26/25; the 0-100 threshold and
    // anti-flicker are GetIsp/SetIsp), then the picture's orientation. The
    // live preview sits above the page (CameraPreview). Over Baichuan
    // (feature osd, cmd 44/45) the places are's x,y codes order; 0,0 is Hide.
    // Without it the web interface's GetOsd/SetOsd names stand in.
    readonly property var osdBc: feat("osd")
    readonly property var osdCodes: ["1,1", "1,65536", "65536,1", "65536,65536", "65537,1", "65537,65536"]
    readonly property var osdPositions: ["Upper Left", "Top Center", "Upper Right",
                                         "Lower Left", "Bottom Center", "Lower Right"]
    function osdPositionLabel(pos) {
        switch (pos) {
        case "1,1": case "Upper Left": return qsTr("Top left");
        case "65537,1": case "Top Center": return qsTr("Top center");
        case "65536,1": case "Upper Right": return qsTr("Top right");
        case "1,65536": case "Lower Left": return qsTr("Bottom left");
        case "65537,65536": case "Bottom Center": return qsTr("Bottom center");
        case "65536,65536": case "Lower Right": return qsTr("Bottom right");
        case "hide": return qsTr("Hide");
        default: return qsTr("Custom (%1)").arg(pos);
        }
    }
    function osdPrefix(part) { return part === "osdChannel" ? "name" : "time"; }
    // Part is osdChannel (the camera name) or osdTime (the timestamp). Over
    // HTTP the camera's own range lists the places it offers; Hide turns it
    // off. A place the camera reports that isn't one of the six stays listed.
    function osdOptions(part) {
        var out = [];
        if (page.osdBc) {
            out = page.osdCodes.slice();
            var cur = page.osdValue(part);
            if (cur !== "hide" && out.indexOf(cur) < 0)
                out.push(cur);
        } else {
            var range = page.val("GetOsd", "_range", "Osd", part, "pos");
            for (var i = 0; i < page.osdPositions.length; i++)
                if (!Array.isArray(range) || range.indexOf(page.osdPositions[i]) >= 0)
                    out.push(page.osdPositions[i]);
        }
        out.push("hide");
        return out;
    }
    function osdValue(part) {
        if (page.osdBc) {
            var p = page.osdPrefix(part), x = page.osdBc[p + "X"], y = page.osdBc[p + "Y"];
            if (x === undefined) return "";
            return x === 0 && y === 0 ? "hide" : x + "," + y;
        }
        var o = page.val("GetOsd", "Osd", part) || ({});
        return o.enable === 0 ? "hide" : (o.pos || "");
    }
    function osdOther(part) { return part === "osdChannel" ? "osdTime" : "osdChannel"; }
    // Mark the place the other text uses; over Baichuan that place can't be
    // picked (disabled: true).
    function osdLabel(pos, part) {
        var other = page.osdOther(part);
        var label = page.osdPositionLabel(pos);
        if (pos !== "hide" && page.osdValue(other) === pos)
            label = other === "osdTime" ? qsTr("%1 (timestamp)").arg(label) : qsTr("%1 (camera name)").arg(label);
        return label;
    }
    function osdTaken(part) {
        var o = page.osdValue(page.osdOther(part));
        return page.osdBc && o !== "hide" && o !== "" ? [o] : [];
    }
    // Hide is 0,0 with enable false, else enable true.
    function saveOsd(part, pos) {
        if (page.osdBc) {
            var p = page.osdPrefix(part), xy = pos === "hide" ? [0, 0] : pos.split(",").map(Number);
            var w = {};
            w[p + "X"] = xy[0];
            w[p + "Y"] = xy[1];
            w[p + "Enable"] = pos !== "hide";
            Devices.writeFeature(page.deviceRow, "osd", w);
            return;
        }
        var o = { "channel": Devices.channelOf(page.deviceRow) };
        o[part] = pos === "hide" ? { "enable": 0 } : { "enable": 1, "pos": pos };
        Devices.applySetting(page.deviceRow, "SetOsd", { "Osd": o });
    }
    // Saved as the OSD name on an NVR channel, as the device name
    // (SystemGeneral, cmd 105) on a camera of its own, and on a Home Hub
    // camera (the same 105 body on the camera's channel, feature
    // hubCamDeviceName).
    function osdNameError(v) {
        if (!v.trim() || v.length > 31 || !/^[a-zA-Z0-9\[\] {}=+()\-]+$/.test(v)
                || !/^(?! )(?!.* $)(?!.* {2,}).*$/.test(v))
            return qsTr("Use 1-31 letters, digits, spaces or [ ] { } = + ( ) -, with no leading, trailing or double spaces.");
        return "";
    }
    function saveOsdName(v) {
        var err = page.osdNameError(v);
        if (err) {
            page.saveState = "error";
            page.saveError = err;
            return;
        }
        if (!page.osdBc)
            Devices.applySetting(page.deviceRow, "SetOsd",
                { "Osd": { "channel": Devices.channelOf(page.deviceRow), "osdChannel": { "name": v } } });
        else if (page.isNvr && page.hostIsHub)
            Devices.writeFeature(page.deviceRow, "hubCamDeviceName", { "deviceName": v });
        else if (page.isNvr)
            Devices.writeFeature(page.deviceRow, "osd", { "name": v });
        else
            Devices.writeFeature(page.deviceRow, "deviceName", { "deviceName": v });
    }
    // Both scenes go out; in full colour and B&W modes one brightness is
    // shared, so it is written to both scenes.
    function saveScene(which, change) {
        var cur = page.feat("nightVisionScene");
        if (!cur) return;
        var v = { "mode": cur.mode };
        ["defaultScene", "detectedScene"].forEach(function (k) {
            var sc = cur[k] || {};
            v[k] = { "videoParamSet": sc.videoParamSet || "", "lightBrightness": sc.lightBrightness || 0 };
        });
        Object.assign(v[which], change);
        if (change.lightBrightness !== undefined && (cur.mode === "fullColor" || cur.mode === "infrared")) {
            var other = which === "defaultScene" ? "detectedScene" : "defaultScene";
            v[other].lightBrightness = change.lightBrightness;
        }
        Devices.writeFeature(page.deviceRow, "nightVisionScene", v);
    }
    // Floodlight when the camera has one, otherwise spotlight.
    function whiteLightWord() {
        return page.camera && page.camera.lightType === "floodlight" ? qsTr("Floodlight") : qsTr("Spotlight");
    }
    // Day/night threshold (feature "dayNightThreshold"): send the whole
    // setting, with `change` applied.
    function saveDnt(change) {
        var cur = page.feat("dayNightThreshold");
        if (!cur)
            return;
        var v = { "mode": cur.mode, "cur": cur.cur };
        if (cur.schedule)
            v.schedule = cur.schedule;
        for (var k in change)
            v[k] = change[k];
        Devices.writeFeature(page.deviceRow, "dayNightThreshold", v);
    }
    function hhmm(dnt, which) {
        if (!dnt || !dnt.schedule)
            return "";
        var h = dnt.schedule[which + "StartHour"], m = dnt.schedule[which + "StartMinute"];
        return (h < 10 ? "0" : "") + h + ":" + (m < 10 ? "0" : "") + m;
    }
    function saveDntTime(which, text) {
        var mm = /^\s*(\d{1,2}):(\d{2})\s*$/.exec(text);
        var cur = page.feat("dayNightThreshold");
        if (!mm || !cur || parseInt(mm[1]) > 23 || parseInt(mm[2]) > 59) {
            page.saveState = "error";
            page.saveError = qsTr("Enter a time as HH:MM, for example 06:30.");
            return;
        }
        var sch = Object.assign({ "dayStartHour": 6, "dayStartMinute": 0,
                                  "nightStartHour": 18, "nightStartMinute": 0 }, cur.schedule || {});
        sch[which + "StartHour"] = parseInt(mm[1]);
        sch[which + "StartMinute"] = parseInt(mm[2]);
        page.saveDnt({ "schedule": sch });
    }
    function saveIsp(changes) {
        var isp = { "channel": Devices.channelOf(page.deviceRow) };
        for (var k in changes)
            isp[k] = changes[k];
        Devices.applySetting(page.deviceRow, "SetIsp", { "Isp": isp });
    }
    function flickerLabel(v) {
        switch (v) {
        case "50HZ": return qsTr("50 Hz");
        case "60HZ": return qsTr("60 Hz");
        case "Off": return qsTr("Off");
        case "Other": return qsTr("Other");
        default: return v;
        }
    }
    Component { id: displayPanel; DisplaySection {} }

    // ---- Sounds (HTTP GetEnc audio; native noise reduction, speaker) ----
    Component { id: soundsPanel; SoundsSection {} }
    Component { id: hubAudioPanel; HubAudioSection {} }
    Component { id: chimePanel; ChimeCard {} }

    // ---- Recording (Baichuan cmd 54/55, schedule 81/82) ----
    Component { id: recordingPanel; RecordingSection {} }
    Component { id: batteryPanel; BatterySection {} }
    Component { id: scenesPanel; SceneModeSection {} }
    Component { id: ptzPanel; PtzSection {} }
    Component { id: camerasPanel; CamerasSection {} }
    Component { id: rulesPanel; ArmingRulesSection {} }
    Component { id: linkingPanel; SmartLinkingSection {} }
    Component { id: reoNeuraPanel; CrossCameraSection {} }
    Component { id: repeaterPanel; RepeaterSection {} }
    Component { id: lightHomePanel; LightHomeSection {} }
    Component { id: lightMdPanel; LightMdSection {} }
    Component { id: lightAudioPanel; LightAudioSection {} }
    Component { id: privacyPanel; CardMasonry { columns: page.sectionColumns; PrivacyModeCard { Layout.fillWidth: true } } }
    Component { id: pirPanel; PirSection {} }

    // ---- Detection & alerts ----
    Component { id: detectionPanel; DetectionSection {} }

    // ---- Network (GetLocalLink; services over Baichuan cmd 37/36) ----
    Component { id: networkPanel; NetworkSection {} }

    // ---- Storage ----------------------------------------------------------
    // Over Baichuan: the disks (feature storage, cmd 102. Format = cmd 103),
    // Overwrite Recordings (channel 0's RecordCfg <cycle>). Otherwise the web
    // interface's GetHddInfo / Format.
    Component { id: storagePanel; StorageSection {} }
    Component { id: nvrRecordPanel; NvrRecordSection {} }
    function cameraCount() {
        var n = page.host.channelCount || 0;
        return n === 1 ? qsTr("1 camera") : qsTr("%1 cameras").arg(n);
    }
    function setRotation(deg) {
        Devices.setRotationOverride(page.deviceRow, deg);
        page.refreshCamera();
    }
    function sizeText(gb) {
        return gb >= 1000 ? qsTr("%1 TB").arg((gb / 1000).toFixed(1)) : qsTr("%1 GB").arg(Math.round(gb));
    }

    // ---- Users ------------------------------------------------------------
    // HTTP devices: GetUser, AddUser/DelUser/ModifyUser. Baichuan: the user list (58/59) and online users (120), plus the Illegal Login Lockout switch (SystemGeneral loginLock). Devices with one account
    // (userVer 0, plugs, floodlights, repeaters, battery devices) get a
    // single "Change Password" row.
    Component { id: usersPanel; UsersSection {} }

    // ---- Date & time ------------------------------------------------------
    // HTTP devices: GetTime, GetNtp/SetNtp. Baichuan: SystemGeneral 104/105,
    // Dst 106/107 and Ntp 38/39: the device clock and zone, syncing with this
    // computer (DST first, then the clock, disabled while NTP is on), the DST
    // rule the device keeps, and the NTP server settings.
    Component { id: timePanel; TimeSection {} }

    // ---- Notifications: Email (Baichuan cmd 42/43, the "email" feature)
    // ----
    // Sender and SMTP server, the recipients, the email content and the
    // interval. Nickname, login name, anonymous and the interval come from
    // the device's cmd-199 <emailVersion>; the content choices from the
    // reply. The page itself is hidden on Wi-Fi cameras.
    Component { id: notificationsPanel; NotificationsSection {} }

    // ---- About & maintenance (GetDevInfo / Baichuan cmd 80, Reboot) ----
    Component { id: systemPanel; SystemSection {} }

    // ---- This computer: general (issue #63; video playback merged in) ----
    // One log window for the page; it outlives a switch to another section.
    property var logWindow: null
    function showLog() {
        if (!page.logWindow)
            page.logWindow = logWindowComponent.createObject(page);
        page.logWindow.show();
        page.logWindow.raise();
        page.logWindow.requestActivate();
    }
    Component { id: logWindowComponent; LogWindow {} }

    Component { id: generalPanel; GeneralSection {} }
}
