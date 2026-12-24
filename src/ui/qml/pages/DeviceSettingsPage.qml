import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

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
    // Detailed log (Settings → General): what the user did, so a log shows
    // which page or camera was up when something went wrong.
    function camName(row) { return row >= 0 ? (Devices.cameraInfo(row).name || ("row " + row)) : "none"; }
    onDeviceRowChanged: Logs.uiDebug(["settings: device", camName(deviceRow)].join(" "))
    onCategoryChanged: Logs.uiDebug(["settings:", category].join(" "))
    property string category: (typeof initialSettingsSection !== "undefined" && initialSettingsSection.length > 0)
                              ? initialSettingsSection : "image"
    property var settings: ({})      // cmd -> value map from the last HTTP fetch
    property bool isAdmin: false
    property string loadNote: ""     // "Loading…" / what couldn't be read
    property string saveState: ""    // "" | saving | saved | error
    property string saveError: ""
    property var camera: ({})        // Devices.cameraInfo(deviceRow)
    property var host: ({})          // Devices.hostInfo(camera.hostId)
    property var lightBc: ({})       // native cmd-289 FloodlightTask (flat)
    property var ports: ({})         // fetchPorts: { https: {enable, port}, … }
    property bool portsReady: false

    readonly property bool isNvr: host.kind === "nvr"
    readonly property bool isStream: camera.kind === "stream"
    readonly property string cameraName: camera.name || ""
    readonly property string hostName: host.name || ""

    function syncAdmin() {
        page.isAdmin = page.deviceRow >= 0 ? Devices.isAdminAt(page.deviceRow) : false;
    }

    // Called from the sidebar's Settings action: focus this device row.
    function showDevice(row) {
        if (row >= 0 && row < Devices.count) {
            deviceCombo.currentIndex = row;
            page.syncAdmin();
            if (scopeOf(page.category) === "app")
                page.category = "image";
            // The same row emits no change signal: load explicitly.
            if (page.deviceRow === row)
                page.fetch();
        }
    }

    function refreshCamera() {
        page.camera = page.deviceRow >= 0 ? Devices.cameraInfo(page.deviceRow) : ({});
        page.host = page.camera.hostId !== undefined ? Devices.hostInfo(page.camera.hostId) : ({});
    }

    // scope: camera | nvr | app. `cmds` are the HTTP Get* commands it loads.
    readonly property var categories: [
        { key: "image",     scope: "camera", icon: "nav-picture",   label: qsTr("Picture"),            cmds: [] },
        { key: "light",     scope: "camera", icon: "nav-light",     label: qsTr("Light"),              cmds: ["GetWhiteLed"] },
        { key: "display",   scope: "camera", icon: "nav-osd",       label: qsTr("On-screen text"),     cmds: ["GetOsd"] },
        { key: "encoding",  scope: "camera", icon: "nav-video",     label: qsTr("Video & audio"),      cmds: ["GetEnc"] },
        { key: "recording", scope: "camera", icon: "nav-recording", label: qsTr("Recording"),          cmds: [] },
        { key: "detection", scope: "camera", icon: "nav-detection", label: qsTr("Detection & alerts"), cmds: ["GetAiCfg"] },
        { key: "network",   scope: "nvr",    icon: "nav-network",   label: qsTr("Network"),            cmds: ["GetLocalLink"] },
        { key: "storage",   scope: "nvr",    icon: "nav-storage",   label: qsTr("Storage"),            cmds: ["GetHddInfo"] },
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
        if (key === "light")
            return page.camera.lightType === "floodlight" ? qsTr("Floodlight")
                 : page.camera.lightType === "spotlight" ? qsTr("Spotlight") : qsTr("Light");
        return catOf(key).label;
    }
    function shown(key) {
        if (key === "light")
            return page.camera.capLight === true;
        return true;
    }
    // Device-wide sections of a standalone camera live under Camera.
    readonly property string effectiveScope: {
        var s = scopeOf(page.category);
        return s === "nvr" && !page.isNvr ? "camera" : s;
    }
    readonly property color scopeColor: effectiveScope === "nvr" ? Theme.scopeNvr
                                      : effectiveScope === "app" ? Theme.scopeApp : Theme.scopeCamera

    function cmdsFor(key) { return catOf(key).cmds; }
    property bool fetched: false
    function has(cmd) { return page.settings.hasOwnProperty(cmd); }

    // Alert enables (push/email/ftp) come over native Baichuan — keys
    // ok/push/email/ftp, each 0/1 or -1. Empty until loaded.
    property var alerts: ({})
    // Image config over Baichuan (cmd 26 flat map, values as strings).
    property var img: ({})
    property bool imgReady: false
    // Per-AI-type detection config over Baichuan (cmd 342), by type.
    property var aiSens: ({})
    // Recording config over Baichuan (cmd 54) and weekly tables (cmd 81).
    property var rec: ({})
    property var recSched: ({})
    property bool recReady: false
    // Motion detection config over Baichuan (cmd 46).
    property var md: ({})
    function aiBody(type) {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<AiDetectCfg version=\"1.1\">\n<chn>"
             + Devices.channelOf(page.deviceRow) + "</chn>\n<type>" + type + "</type>\n</AiDetectCfg>\n</body>\n";
    }

    function go(key) {
        page.category = key;
        page.fetch();
    }

    // Whether the shown section has its data. A read can be lost: at start-up
    // the page loads before the device is ready, and that first reply never
    // arrived for the camera picked by default, so Picture sat on "Loading…"
    // until another camera was chosen (issue #54). Re-read when the tab is
    // opened, and retry a section that's still loading.
    readonly property bool sectionLoaded: {
        if (page.scopeOf(page.category) === "app" || page.deviceRow < 0 || page.isStream)
            return true;
        if (page.category === "image") return page.imgReady;
        if (page.category === "recording") return page.recReady;
        if (page.category === "network") return page.portsReady && page.fetched;
        if (page.category === "detection" || page.category === "light")
            return page.fetched || Devices.transportAt(page.deviceRow) === "baichuan";
        return page.fetched;
    }
    property int retries: 0
    onVisibleChanged: if (visible && !sectionLoaded) { retries = 0; fetch(); }
    Timer {
        id: retryTimer
        interval: 6000
        running: page.visible && !page.sectionLoaded && page.retries < 2
        onTriggered: { page.retries++; page.fetch(); }
    }

    function fetch() {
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
        // Baichuan-only categories have no HTTP Get*: their own fetches below
        // drive their loading state.
        var httpCmds = cmdsFor(page.category);
        var isBaichuan = Devices.transportAt(page.deviceRow) === "baichuan";
        page.loadNote = httpCmds.length > 0 && !isBaichuan ? qsTr("Loading…") : "";
        if (httpCmds.length > 0 && !isBaichuan)
            Devices.fetchSettings(page.deviceRow, httpCmds);
        if (isBaichuan && page.category === "system")
            Devices.fetchBcConfig(page.deviceRow, 80);
        if (page.category === "network") {
            page.ports = ({});
            page.portsReady = false;
            Devices.fetchPorts(page.deviceRow);
        }
        if (page.category === "detection") {
            page.alerts = ({});
            Devices.fetchAlerts(page.deviceRow);
            page.aiSens = ({});
            page.md = ({});
            Devices.fetchBcConfig(page.deviceRow, 46);
            var aiTypes = ["people", "vehicle", "dog_cat"];
            for (var i = 0; i < aiTypes.length; i++)
                Devices.fetchBcConfig(page.deviceRow, 342, page.aiBody(aiTypes[i]));
        }
        if (page.category === "image") {
            page.img = ({});
            page.imgReady = false;
            Devices.fetchBcConfig(page.deviceRow, 26);
        }
        if (page.category === "light") {
            page.lightBc = ({});
            Devices.fetchBcConfig(page.deviceRow, 289);
        }
        if (page.category === "recording") {
            page.rec = ({});
            page.recSched = ({});
            page.recReady = false;
            Devices.fetchBcConfig(page.deviceRow, 54);
            Devices.fetchRecSchedule(page.deviceRow);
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
        function onCountChanged() { page.syncAdmin(); }
        function onModelReset() { page.syncAdmin(); }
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
        function onSettingStarted(row, command) {
            if (row === page.deviceRow)
                page.saveState = "saving";
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow)
                return;
            page.saveState = ok ? "saved" : "error";
            page.saveError = ok ? "" : error;
            if (ok)
                savedTimer.restart();
            if (command === "SetWhiteLed" || command === "SetLightBrightness") {
                page.refreshCamera();
                if (page.category === "light")
                    page.fetch();
            }
            if (ok && (command === "AddUser" || command === "DelUser" || command === "ModifyUser"))
                page.fetch();
            if (command === "SetEnc" && page.category === "encoding")
                page.fetch();  // show what the camera actually kept
            // Switches only follow the device (ToggleSwitch never flips itself),
            // so after any other web-interface Set re-read this page's settings
            // quietly: without it the switch stayed put and the next click sent
            // the same value again (issue #58). Also undoes a refused change.
            else if (command.startsWith("Set") && command !== "SetWhiteLed" // re-fetched above
                     && page.cmdsFor(page.category).indexOf("Get" + command.slice(3)) >= 0)
                Devices.fetchSettings(page.deviceRow, page.cmdsFor(page.category));
            if (command === "push" || command === "email" || command === "ftp")
                Devices.fetchAlerts(page.deviceRow);
            if (command === "Set25")
                Devices.fetchBcConfig(page.deviceRow, 26);
            if (command === "Set55")
                Devices.fetchBcConfig(page.deviceRow, 54);
            if (command === "Set47")
                Devices.fetchBcConfig(page.deviceRow, 46);
            if (command === "Set343") {
                var ts = ["people", "vehicle", "dog_cat"];
                for (var i = 0; i < ts.length; i++)
                    Devices.fetchBcConfig(page.deviceRow, 342, page.aiBody(ts[i]));
            }
        }
        function onAlertsLoaded(row, values) {
            if (row === page.deviceRow)
                page.alerts = values;
        }
        function onRecScheduleLoaded(row, values) {
            if (row === page.deviceRow)
                page.recSched = values;
        }
        function onPortsLoaded(row, values) {
            if (row === page.deviceRow) {
                page.ports = values;
                page.portsReady = true;
            }
        }
        function onBcConfigLoaded(row, cmdId, values) {
            if (row !== page.deviceRow)
                return;
            if (cmdId === 26) {
                page.img = values;
                page.imgReady = true;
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
            } else if (cmdId === 289) {
                page.lightBc = values;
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
                            onCurrentIndexChanged: {
                                page.retries = 0;
                                page.deviceRow = currentIndex;
                                page.syncAdmin();
                                page.refreshCamera();
                                if (page.category === "light" && page.camera.capLight !== true)
                                    page.category = "image";
                                page.fetch();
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
                                visible: modelData.scope === "nvr"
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
        Flickable {
            id: contentFlick
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentHeight: content.implicitHeight + 72
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            ColumnLayout {
                id: content
                x: Math.max(24, Math.min(48, contentFlick.width * 0.04))
                y: 28
                width: Math.min(880, contentFlick.width - 2 * x)
                spacing: 20

                // ---- Scope header ----
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 24
                    ColumnLayout {
                        Layout.fillWidth: true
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
                    // Save state
                    Row {
                        Layout.alignment: Qt.AlignBottom
                        spacing: 6
                        visible: page.effectiveScope !== "app"
                        BusyIndicator {
                            visible: page.saveState === "saving"
                            running: visible
                            width: 16; height: 16
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        IconImage {
                            visible: page.saveState !== "saving"
                            source: page.saveState === "error" ? "qrc:/icons/ui/warning.png" : "qrc:/icons/ui/check.png"
                            sourceSize: Qt.size(16, 16)
                            color: page.saveState === "error" ? Theme.danger : Theme.online
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            text: page.saveState === "saving" ? qsTr("Saving…")
                                : page.saveState === "saved" ? qsTr("Saved")
                                : page.saveState === "error" ? qsTr("Couldn't save: %1").arg(page.saveError)
                                : qsTr("Changes save as you make them")
                            color: page.saveState === "error" ? Theme.dangerText : Theme.textMuted
                            font.pixelSize: 13
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }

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

                // ---- Section ----
                Loader {
                    Layout.fillWidth: true
                    sourceComponent: {
                        if (page.scopeOf(page.category) !== "app" && (page.deviceRow < 0 || page.isStream))
                            return noDevicePanel;
                        switch (page.category) {
                        case "image": return imagePanel;
                        case "light": return lightPanel;
                        case "encoding": return encodingPanel;
                        case "display": return displayPanel;
                        case "detection": return detectionPanel;
                        case "recording": return recordingPanel;
                        case "network": return networkPanel;
                        case "storage": return storagePanel;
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

    // Add-user / change-password dialog for the Users panel.
    UserEditDialog { id: userDialog; deviceRow: page.deviceRow }
    DetectionZoneDialog { id: zoneDialog }
    ScheduleDialog { id: schedDialog }

    // Confirmation sheet for destructive actions.
    ConfirmDialog {
        id: confirmDialog
        onConfirmed: (payload) => {
            if (!payload)
                return;
            if (payload.action === "format")
                Devices.applySetting(page.deviceRow, "Format", { "HddInfo": { "id": [payload.id] } });
            else if (payload.action === "reboot")
                Devices.reboot(page.deviceRow);
            else if (payload.action === "port")
                Devices.setPortEnabled(page.deviceRow, payload.service, payload.enable);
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
    function confirmReboot() {
        confirmDialog.title = page.isNvr ? qsTr("Restart the NVR?") : qsTr("Restart the camera?");
        confirmDialog.message = page.isNvr
            ? qsTr("Its cameras go offline until it's back, usually two or three minutes.")
            : qsTr("The camera goes offline until it's back, usually about a minute.");
        confirmDialog.detail = "";
        confirmDialog.confirmLabel = qsTr("Restart");
        confirmDialog.payload = { action: "reboot" };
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
        }
    }

    // A message card for a section that has nothing to show.
    component EmptyCard: Rectangle {
        property alias text: emptyText.text
        Layout.fillWidth: true
        implicitHeight: 96
        radius: Theme.cardRadius
        color: Theme.surface
        border.color: Theme.border
        Text { id: emptyText; anchors.centerIn: parent; width: parent.width - 48
               horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
               color: Theme.textMuted; font.pixelSize: 14 }
    }

    // A slider that saves once, on release, so dragging doesn't flood the device.
    component SliderRow: SettingsItem {
        id: sr
        property int from: 0
        property int to: 255
        property int value: 0
        property string unit: ""
        property bool enabledCtl: true
        signal commit(int v)
        controlWidth: 300
        Slider {
            id: sld
            Layout.fillWidth: true
            enabled: sr.enabledCtl
            from: sr.from; to: sr.to
            value: sr.value
            stepSize: 1
            onPressedChanged: if (!pressed) sr.commit(Math.round(value))
            Accessible.name: sr.label
            background: Rectangle {
                x: sld.leftPadding
                y: sld.topPadding + sld.availableHeight / 2 - height / 2
                width: sld.availableWidth
                height: 4
                radius: 2
                color: Theme.toggleOff
                Rectangle { width: sld.visualPosition * parent.width; height: parent.height; radius: 2
                            color: sld.enabled ? Theme.accent : Theme.textMuted }
            }
            handle: Rectangle {
                x: sld.leftPadding + sld.visualPosition * (sld.availableWidth - width)
                y: sld.topPadding + sld.availableHeight / 2 - height / 2
                width: 16; height: 16; radius: 8
                color: sld.enabled ? Theme.text : Theme.textMuted
                border.width: sld.activeFocus ? 2 : 0
                border.color: Theme.accent
            }
        }
        Text {
            Layout.preferredWidth: 48
            horizontalAlignment: Text.AlignRight
            text: Math.round(sld.value) + sr.unit
            color: Theme.textSoft
            font.pixelSize: 13
        }
    }

    // A dropdown. `options` are the values saved; `labels` what's shown.
    component EnumRow: SettingsItem {
        id: er
        property var options: []
        property var labels: []
        property string value: ""
        property bool enabledCtl: true
        signal commit(string v)
        controlWidth: 300
        ComboBox {
            id: cb
            Layout.fillWidth: true
            enabled: er.enabledCtl
            model: er.labels.length === er.options.length ? er.labels : er.options
            currentIndex: Math.max(0, er.options.indexOf(er.value))
            onActivated: (i) => er.commit(er.options[i])
            Accessible.name: er.label
            implicitHeight: 34
            contentItem: Text {
                leftPadding: 12
                rightPadding: 30
                text: cb.displayText
                color: cb.enabled ? Theme.text : Theme.textMuted
                font.pixelSize: 13
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
            indicator: Text {
                x: cb.width - width - 12
                y: (cb.height - height) / 2
                text: "▾"
                color: Theme.textMuted
                font.pixelSize: 12
            }
            background: Rectangle {
                radius: 8
                color: Theme.surfaceAlt
                border.color: cb.activeFocus || cb.hovered ? Theme.accent : Theme.border
                opacity: cb.enabled ? 1 : 0.6
            }
            delegate: ItemDelegate {
                required property int index
                required property var modelData
                width: ListView.view ? ListView.view.width : cb.width
                height: 34
                highlighted: cb.highlightedIndex === index
                contentItem: Text { text: modelData; color: Theme.text; font.pixelSize: 13
                                    verticalAlignment: Text.AlignVCenter; leftPadding: 4 }
                background: Rectangle { color: highlighted ? Theme.accentDim : Theme.surface }
            }
            popup: Popup {
                y: cb.height + 4
                width: cb.width
                implicitHeight: Math.min(list.contentHeight + 8, 320)
                padding: 4
                background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: 8 }
                contentItem: ListView {
                    id: list
                    clip: true
                    implicitHeight: contentHeight
                    model: cb.popup.visible ? cb.delegateModel : null
                    currentIndex: cb.highlightedIndex
                }
            }
        }
    }

    component SwitchRow: SettingsItem {
        id: sw
        property bool checked: false
        property bool enabledCtl: true
        signal commit(bool v)
        ToggleSwitch {
            enabled: sw.enabledCtl
            checked: sw.checked
            accessibleName: sw.label
            onToggled: (on) => sw.commit(on)
        }
    }

    component InfoRow: SettingsItem {
        id: ir
        property string value: ""
        Text {
            text: ir.value.length > 0 ? ir.value : "—"
            color: Theme.textSoft
            font.pixelSize: 14
            horizontalAlignment: Text.AlignRight
        }
    }

    component ActionButton: Rectangle {
        id: ab
        property string text: ""
        property bool danger: false
        property bool primary: false
        signal clicked()
        implicitWidth: abText.implicitWidth + 28
        implicitHeight: 34
        radius: 8
        opacity: enabled ? 1 : 0.45
        color: danger ? (abHover.hovered && enabled ? Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.15) : "transparent")
             : primary ? (abHover.hovered && enabled ? Theme.accent : Theme.accentDim)
             : (abHover.hovered && enabled ? Theme.navActive : Theme.surfaceAlt)
        border.color: danger ? Theme.dangerBorder : primary ? Theme.accentDim : Theme.border
        activeFocusOnTab: enabled
        Accessible.role: Accessible.Button
        Accessible.name: text
        Accessible.onPressAction: if (enabled) clicked()
        Text { id: abText; anchors.centerIn: parent; text: ab.text
               color: ab.danger ? Theme.dangerText : Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
        Rectangle { anchors.fill: parent; radius: parent.radius; color: "transparent"
                    border.width: ab.activeFocus ? 2 : 0; border.color: Theme.accent }
        HoverHandler { id: abHover; cursorShape: ab.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor }
        TapHandler { onTapped: if (ab.enabled) ab.clicked() }
        Keys.onReturnPressed: if (enabled) clicked()
        Keys.onSpacePressed: if (enabled) clicked()
    }

    component ActionRow: SettingsItem {
        id: ar
        property string button: ""
        property bool danger: false
        property bool enabledCtl: true
        signal clicked()
        ActionButton { text: ar.button; danger: ar.danger; enabled: ar.enabledCtl; onClicked: ar.clicked() }
    }

    component TextRow: SettingsItem {
        id: tr
        property string value: ""
        property bool enabledCtl: true
        signal commit(string v)
        controlWidth: 300
        TextField {
            Layout.fillWidth: true
            text: tr.value
            enabled: tr.enabledCtl
            color: Theme.text
            font.pixelSize: 13
            leftPadding: 12
            Accessible.name: tr.label
            background: Rectangle { radius: 8; color: Theme.surfaceAlt
                                    border.color: parent.activeFocus ? Theme.accent : Theme.border }
            onEditingFinished: if (text !== tr.value) tr.commit(text)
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

    // ---- Picture (Baichuan cmd 26/25) ----
    Component {
        id: imagePanel
        ColumnLayout {
            id: imgCol
            spacing: 16
            readonly property bool noData: page.imgReady && Object.keys(page.img).length === 0
            EmptyCard { visible: parent.noData; text: qsTr("The camera didn't send its picture settings. Try again in a moment.") }
            EmptyCard { visible: !page.imgReady; text: qsTr("Loading…") }
            SettingsCard {
                visible: page.imgReady && !parent.noData
                title: qsTr("Picture")
                description: qsTr("Applied on the camera, so recordings change too.")
                SliderRow { label: qsTr("Brightness"); enabledCtl: page.isAdmin
                    value: parseInt(page.img.bright || "128")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "bright": v }) }
                SliderRow { label: qsTr("Contrast"); enabledCtl: page.isAdmin
                    value: parseInt(page.img.contrast || "128")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "contrast": v }) }
                SliderRow { label: qsTr("Saturation"); enabledCtl: page.isAdmin
                    value: parseInt(page.img.saturation || "128")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "saturation": v }) }
                SliderRow { label: qsTr("Sharpness"); enabledCtl: page.isAdmin
                    value: parseInt(page.img.sharpen || "128")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "sharpen": v }) }
            }
            SettingsCard {
                title: qsTr("Orientation")
                // Reolink Client's own view rotation (also on the sidebar's
                // right-click menu). Stored on this computer, never on the camera.
                SettingsItem {
                    label: qsTr("Rotation")
                    tag: qsTr("This computer")
                    hint: qsTr("Turns the picture clockwise in Reolink Client only: live view, playback, recordings and exports. The camera isn't changed.")
                    Repeater {
                        model: [0, 90, 180, 270]
                        Rectangle {
                            required property int modelData
                            readonly property bool on: (page.camera.rotationOverride || 0) === modelData
                            implicitWidth: 52; implicitHeight: 32; radius: 8
                            color: on ? Theme.accentDim : rotHover.hovered ? Theme.navActive : Theme.surfaceAlt
                            border.color: on ? Theme.accent : Theme.border
                            activeFocusOnTab: true
                            Accessible.role: Accessible.RadioButton
                            Accessible.name: qsTr("Rotate %1 degrees").arg(modelData)
                            Accessible.checked: on
                            Text { anchors.centerIn: parent; text: modelData + "°"
                                   color: parent.on ? Theme.text : Theme.textSoft; font.pixelSize: 13 }
                            Rectangle { anchors.fill: parent; radius: parent.radius; color: "transparent"
                                        border.width: parent.activeFocus ? 2 : 0; border.color: Theme.accent }
                            HoverHandler { id: rotHover; cursorShape: Qt.PointingHandCursor }
                            TapHandler { onTapped: page.setRotation(modelData) }
                            Keys.onSpacePressed: page.setRotation(modelData)
                            Keys.onReturnPressed: page.setRotation(modelData)
                        }
                    }
                }
                SwitchRow {
                    visible: page.imgReady && parseInt(page.img.corridorAbility || "0") > 0
                    label: qsTr("Corridor mode")
                    hint: qsTr("The camera turns its own picture 90°, for tall spaces like hallways. Applies everywhere, including the NVR's recordings and the phone app.")
                    enabledCtl: page.isAdmin
                    checked: page.img.corridorMode === "open"
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "corridorMode": v ? "open" : "close" }) }
                SwitchRow { visible: page.imgReady && !imgCol.noData
                    label: qsTr("Mirror"); hint: qsTr("Flips the picture left to right.")
                    enabledCtl: page.isAdmin; checked: parseInt(page.img.mirror || "0") === 1
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "mirror": v ? 1 : 0 }) }
                SwitchRow { visible: page.imgReady && !imgCol.noData
                    label: qsTr("Upside down"); hint: qsTr("For a camera mounted on a ceiling.")
                    enabledCtl: page.isAdmin; checked: parseInt(page.img.flip || "0") === 1
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "flip": v ? 1 : 0 }) }
            }
            SettingsCard {
                visible: page.imgReady && !parent.noData
                title: qsTr("Day and night")
                EnumRow { label: qsTr("Mode"); enabledCtl: page.isAdmin
                    options: ["auto", "color", "blackAndWhite"]
                    labels: [qsTr("Automatic"), qsTr("Always colour"), qsTr("Always black and white")]
                    value: page.img["DayNight/mode"] || "auto"
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "DayNight/mode": v }) }
                EnumRow { label: qsTr("Switch to night"); hint: qsTr("How dark it must get before night mode starts.")
                    enabledCtl: page.isAdmin
                    options: ["low", "medium", "high"]
                    labels: [qsTr("Later (darker)"), qsTr("Normal"), qsTr("Sooner")]
                    value: page.img["DayNight/Threshold"] || "medium"
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "DayNight/Threshold": v }) }
            }
        }
    }

    // ---- Light (Spotlight / Floodlight) ----
    Component {
        id: lightPanel
        ColumnLayout {
            id: lightRoot
            spacing: 16
            readonly property var http: page.val("GetWhiteLed", "WhiteLed") || ({})
            readonly property var httpRange: page.val("GetWhiteLed", "_range", "WhiteLed", "bright") || ({})
            readonly property bool lightChecked: http.state !== undefined ? parseInt(http.state) !== 0
                                                                           : page.camera.lightOn === true
            readonly property bool brightnessAvailable: page.camera.capLightBrightness === true
                || page.lightBc.brightness_cur !== undefined || http.bright !== undefined
            readonly property int brightnessMin: httpRange.min !== undefined ? parseInt(httpRange.min)
                : page.lightBc.brightness_min !== undefined ? parseInt(page.lightBc.brightness_min)
                : page.lightBc.brightnessMin !== undefined ? parseInt(page.lightBc.brightnessMin) : 0
            readonly property int brightnessMax: httpRange.max !== undefined ? parseInt(httpRange.max)
                : page.lightBc.brightness_max !== undefined ? parseInt(page.lightBc.brightness_max)
                : page.lightBc.brightnessMax !== undefined ? parseInt(page.lightBc.brightnessMax) : 100
            readonly property int brightnessValue: page.lightBc.brightness_cur !== undefined ? parseInt(page.lightBc.brightness_cur)
                : http.bright !== undefined ? parseInt(http.bright) : brightnessMax
            SettingsCard {
                title: page.labelOf("light")
                SwitchRow { label: qsTr("Turn on now"); enabledCtl: page.isAdmin
                    checked: lightRoot.lightChecked
                    onCommit: (v) => Devices.toggleLight(page.deviceRow) }
                SliderRow { visible: lightRoot.brightnessAvailable
                    label: qsTr("Brightness"); unit: "%"
                    from: lightRoot.brightnessMin; to: lightRoot.brightnessMax
                    value: Math.max(lightRoot.brightnessMin, Math.min(lightRoot.brightnessMax, lightRoot.brightnessValue))
                    enabledCtl: page.isAdmin
                    onCommit: (v) => Devices.setLightBrightness(page.deviceRow, v) }
                InfoRow { visible: !lightRoot.brightnessAvailable
                    label: qsTr("Brightness"); hint: qsTr("This camera doesn't offer a brightness control.") }
            }
        }
    }

    // ---- On-screen text (HTTP GetOsd/SetOsd) ----
    Component {
        id: displayPanel
        ColumnLayout {
            spacing: 16
            SettingsCard {
                title: qsTr("On-screen text")
                description: qsTr("Drawn into the picture by the camera, so it shows in recordings and every app.")
                SwitchRow { label: qsTr("Show camera name"); enabledCtl: page.isAdmin
                    checked: page.val("GetOsd","Osd","osdChannel","enable") === 1
                    onCommit: (v) => Devices.applySetting(page.deviceRow, "SetOsd",
                        { "Osd": { "channel": Devices.channelOf(page.deviceRow), "osdChannel": { "enable": v ? 1 : 0 } } }) }
                SwitchRow { label: qsTr("Show date and time"); enabledCtl: page.isAdmin
                    checked: page.val("GetOsd","Osd","osdTime","enable") === 1
                    onCommit: (v) => Devices.applySetting(page.deviceRow, "SetOsd",
                        { "Osd": { "channel": Devices.channelOf(page.deviceRow), "osdTime": { "enable": v ? 1 : 0 } } }) }
                TextRow { label: qsTr("Name shown"); hint: qsTr("The text the camera draws. Saved when you press Enter or leave the field.")
                    enabledCtl: page.isAdmin
                    value: page.val("GetOsd","Osd","osdChannel","name") || ""
                    onCommit: (v) => Devices.applySetting(page.deviceRow, "SetOsd",
                        { "Osd": { "channel": Devices.channelOf(page.deviceRow), "osdChannel": { "name": v } } }) }
            }
        }
    }

    // ---- Video & audio (HTTP GetEnc/SetEnc) ----
    // GetEnc's range lists the resolutions the camera offers, each with its own
    // frame rates and bit rates (a Duo 3: 7680×2160 or 4096×1152), so a
    // resolution change also moves frame rate and bit rate to that profile's
    // defaults. Saving sends the whole Enc object with one change, as
    // reolink_aio does (issue #55).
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
    Component {
        id: encodingPanel
        ColumnLayout {
            id: enc
            spacing: 16
            readonly property var cur: page.val("GetEnc","Enc") || ({})
            readonly property var profiles: page.val("GetEnc","_range","Enc") || []
            readonly property bool editable: profiles.length > 0 && page.isAdmin
            // The profile matching the current HD resolution.
            readonly property var profile: {
                var main = cur.mainStream ? cur.mainStream.size : "";
                for (var i = 0; i < profiles.length; i++)
                    if (profiles[i].mainStream && profiles[i].mainStream.size === main)
                        return profiles[i];
                return profiles.length > 0 ? profiles[0] : ({});
            }
            function list(stream, key) {
                var p = enc.profile[stream];
                return p && p[key] ? p[key].map(function (v) { return String(v); }) : [];
            }
            function curOf(stream, key) {
                return cur[stream] && cur[stream][key] !== undefined ? String(cur[stream][key]) : "";
            }

            SettingsCard {
                title: qsTr("Clear (HD)")
                description: qsTr("Full quality: used when a camera is maximized, for recordings and HD playback. Changing these restarts the camera's video for a few seconds.")
                EnumRow {
                    visible: enc.profiles.length > 0
                    label: qsTr("Resolution"); enabledCtl: enc.editable
                    options: enc.profiles.map(function (p) { return p.mainStream ? p.mainStream.size : ""; })
                    labels: enc.profiles.map(function (p) { return page.sizeLabel(p.mainStream ? p.mainStream.size : ""); })
                    value: enc.curOf("mainStream", "size")
                    onCommit: (v) => {
                        for (var i = 0; i < enc.profiles.length; i++) {
                            var m = enc.profiles[i].mainStream;
                            if (m && m.size === v) {
                                var d = m["default"] || {};
                                page.saveEnc("mainStream", { size: v,
                                    frameRate: d.frameRate !== undefined ? d.frameRate : m.frameRate[0],
                                    bitRate: d.bitRate !== undefined ? d.bitRate : m.bitRate[m.bitRate.length - 1] });
                                return;
                            }
                        }
                    }
                }
                EnumRow {
                    visible: enc.profiles.length > 0
                    label: qsTr("Frame rate"); enabledCtl: enc.editable
                    options: enc.list("mainStream", "frameRate")
                    labels: options.map(function (v) { return qsTr("%1 fps").arg(v); })
                    value: enc.curOf("mainStream", "frameRate")
                    onCommit: (v) => page.saveEnc("mainStream", { frameRate: parseInt(v) })
                }
                EnumRow {
                    visible: enc.profiles.length > 0
                    label: qsTr("Bit rate"); hint: qsTr("Higher is sharper, and uses more storage and network.")
                    enabledCtl: enc.editable
                    options: enc.list("mainStream", "bitRate")
                    labels: options.map(function (v) { return page.rateLabel(v); })
                    value: enc.curOf("mainStream", "bitRate")
                    onCommit: (v) => page.saveEnc("mainStream", { bitRate: parseInt(v) })
                }
                InfoRow { visible: enc.profiles.length === 0; label: qsTr("Resolution"); value: page.sizeLabel(enc.curOf("mainStream", "size")) }
                InfoRow { visible: enc.profiles.length === 0; label: qsTr("Frame rate")
                          value: enc.curOf("mainStream", "frameRate") ? qsTr("%1 fps").arg(enc.curOf("mainStream", "frameRate")) : "" }
                InfoRow { visible: enc.profiles.length === 0; label: qsTr("Bit rate")
                          value: enc.curOf("mainStream", "bitRate") ? page.rateLabel(enc.curOf("mainStream", "bitRate")) : "" }
                InfoRow { label: qsTr("Codec"); value: enc.curOf("mainStream", "vType").toUpperCase() }
            }
            SettingsCard {
                title: qsTr("Fluent (SD)")
                description: qsTr("Light: used for the live grid.")
                InfoRow { label: qsTr("Resolution"); value: page.sizeLabel(enc.curOf("subStream", "size")) }
                EnumRow {
                    visible: enc.profiles.length > 0
                    label: qsTr("Frame rate"); enabledCtl: enc.editable
                    options: enc.list("subStream", "frameRate")
                    labels: options.map(function (v) { return qsTr("%1 fps").arg(v); })
                    value: enc.curOf("subStream", "frameRate")
                    onCommit: (v) => page.saveEnc("subStream", { frameRate: parseInt(v) })
                }
                EnumRow {
                    visible: enc.profiles.length > 0
                    label: qsTr("Bit rate"); enabledCtl: enc.editable
                    options: enc.list("subStream", "bitRate")
                    labels: options.map(function (v) { return page.rateLabel(v); })
                    value: enc.curOf("subStream", "bitRate")
                    onCommit: (v) => page.saveEnc("subStream", { bitRate: parseInt(v) })
                }
                InfoRow { visible: enc.profiles.length === 0; label: qsTr("Frame rate")
                          value: enc.curOf("subStream", "frameRate") ? qsTr("%1 fps").arg(enc.curOf("subStream", "frameRate")) : "" }
                InfoRow { visible: enc.profiles.length === 0; label: qsTr("Bit rate")
                          value: enc.curOf("subStream", "bitRate") ? page.rateLabel(enc.curOf("subStream", "bitRate")) : "" }
            }
            SettingsCard {
                title: qsTr("Audio")
                SwitchRow {
                    label: qsTr("Record sound")
                    readonly property bool on: page.val("GetEnc","Enc","audio") === 1
                    hint: page.fetched && !on ? qsTr("Off: live view and recordings from this camera are silent.")
                                              : qsTr("Sound for live view, recordings and playback.")
                    hintIsWarning: page.fetched && !on
                    enabledCtl: page.isAdmin && page.has("GetEnc")
                    checked: on
                    onCommit: (v) => Devices.applySetting(page.deviceRow, "SetEnc",
                        { "Enc": { "channel": Devices.channelOf(page.deviceRow), "audio": v ? 1 : 0 } })
                }
            }
        }
    }

    // ---- Recording (Baichuan cmd 54/55, schedule 81/82) ----
    Component {
        id: recordingPanel
        ColumnLayout {
            spacing: 16
            readonly property bool noData: page.recReady && Object.keys(page.rec).length === 0
            EmptyCard { visible: parent.noData; text: qsTr("The device didn't send its recording settings. Try again in a moment.") }
            EmptyCard { visible: !page.recReady; text: qsTr("Loading…") }
            SettingsCard {
                visible: page.recReady && !parent.noData
                title: qsTr("Recording")
                ActionRow { label: qsTr("Schedule"); hint: qsTr("When this camera records, hour by hour, for each kind of event.")
                    button: qsTr("Edit schedule…")
                    enabledCtl: page.isAdmin && Object.keys(page.recSched).length > 0
                    onClicked: schedDialog.openFor(page.deviceRow, page.recSched) }
                SwitchRow { label: qsTr("Overwrite oldest recordings when the drive is full")
                    enabledCtl: page.isAdmin; checked: parseInt(page.rec.cycle || "1") === 1
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 54, 55, { "cycle": v ? 1 : 0 }) }
            }
            SettingsCard {
                visible: page.recReady && !parent.noData
                title: qsTr("Around an event")
                description: qsTr("How much is kept either side of a detection.")
                SliderRow { label: qsTr("Before"); unit: qsTr(" s"); from: 0; to: 15; enabledCtl: page.isAdmin
                    value: parseInt(page.rec.preRecordTime || "0")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 54, 55, { "preRecordTime": v }) }
                SliderRow { label: qsTr("After"); unit: qsTr(" s"); from: 0; to: 300; enabledCtl: page.isAdmin
                    value: parseInt(page.rec.recordDelayTime || "0")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 54, 55, { "recordDelayTime": v }) }
                InfoRow { label: qsTr("Recording file length")
                    value: page.rec.packageTime !== undefined ? qsTr("%1 min").arg(page.rec.packageTime) : "" }
            }
        }
    }

    // ---- Detection & alerts ----
    Component {
        id: detectionPanel
        ColumnLayout {
            spacing: 16
            SettingsCard {
                title: qsTr("Motion")
                SliderRow { label: qsTr("Sensitivity"); hint: qsTr("Higher catches smaller movements, and more false alarms.")
                    from: 1; to: 50; enabledCtl: page.isAdmin
                    value: parseInt(page.md.sensitivity || "25")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 46, 47, { "sensitivityInfoList//sensitivity": v }) }
                ActionRow { label: qsTr("Detection area"); hint: qsTr("Paint the parts of the picture where motion counts.")
                    button: qsTr("Edit area…")
                    enabledCtl: page.isAdmin && page.md.valueTable !== undefined
                    onClicked: zoneDialog.openFor(page.deviceRow, page.md) }
            }
            SettingsCard {
                id: smartCard
                title: qsTr("Smart detection")
                // Turning a type on or off exists only in the web interface
                // (GetAiCfg/SetAiCfg); no native command is known. A native-only
                // device can't be read or changed there, so say so instead of
                // showing every type "off" and failing on a click (issue #58).
                readonly property bool aiWeb: Devices.transportAt(page.deviceRow) !== "baichuan"
                description: aiWeb
                    ? qsTr("Recognises what moved, for markers in Playback and filtered alerts.")
                    : qsTr("Turning detection types on or off needs Reolink Client to connect through the device's web interface (HTTPS). Make sure HTTPS is on in Network → Services, then remove the device and add it again. Sensitivity can be changed either way.")
                SwitchRow { label: qsTr("People"); enabledCtl: page.isAdmin; visible: smartCard.aiWeb
                    checked: page.val("GetAiCfg","AiDetectType","people") === 1
                    onCommit: (v) => Devices.applySetting(page.deviceRow, "SetAiCfg",
                        { "channel": Devices.channelOf(page.deviceRow), "AiDetectType": { "people": v ? 1 : 0 } }) }
                SliderRow { label: qsTr("People sensitivity"); from: 0; to: 100; enabledCtl: page.isAdmin
                    visible: page.aiSens["people"] !== undefined
                    value: parseInt((page.aiSens["people"] && page.aiSens["people"].sensitivity) || "50")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 342, 343, { "sensitivity": v }, page.aiBody("people")) }
                SwitchRow { label: qsTr("Vehicles"); enabledCtl: page.isAdmin; visible: smartCard.aiWeb
                    checked: page.val("GetAiCfg","AiDetectType","vehicle") === 1
                    onCommit: (v) => Devices.applySetting(page.deviceRow, "SetAiCfg",
                        { "channel": Devices.channelOf(page.deviceRow), "AiDetectType": { "vehicle": v ? 1 : 0 } }) }
                SliderRow { label: qsTr("Vehicle sensitivity"); from: 0; to: 100; enabledCtl: page.isAdmin
                    visible: page.aiSens["vehicle"] !== undefined
                    value: parseInt((page.aiSens["vehicle"] && page.aiSens["vehicle"].sensitivity) || "50")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 342, 343, { "sensitivity": v }, page.aiBody("vehicle")) }
                SwitchRow { label: qsTr("Animals"); enabledCtl: page.isAdmin; visible: smartCard.aiWeb
                    checked: page.val("GetAiCfg","AiDetectType","dog_cat") === 1
                    onCommit: (v) => Devices.applySetting(page.deviceRow, "SetAiCfg",
                        { "channel": Devices.channelOf(page.deviceRow), "AiDetectType": { "dog_cat": v ? 1 : 0 } }) }
                SliderRow { label: qsTr("Animal sensitivity"); from: 0; to: 100; enabledCtl: page.isAdmin
                    visible: page.aiSens["dog_cat"] !== undefined
                    value: parseInt((page.aiSens["dog_cat"] && page.aiSens["dog_cat"].sensitivity) || "50")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 342, 343, { "sensitivity": v }, page.aiBody("dog_cat")) }
            }
            SettingsCard {
                title: qsTr("Alerts")
                description: page.alerts.ok === false ? qsTr("The device didn't send its alert settings. Try again in a moment.") : ""
                SwitchRow { label: qsTr("Phone notifications"); hint: qsTr("Sent by the Reolink app on your phone.")
                    enabledCtl: page.isAdmin && page.alerts.ok === true; checked: page.alerts.push === 1
                    onCommit: (v) => Devices.setAlertEnable(page.deviceRow, "push", v) }
                SwitchRow { label: qsTr("Email"); hint: qsTr("Uses the email account set up on the device.")
                    enabledCtl: page.isAdmin && page.alerts.ok === true; checked: page.alerts.email === 1
                    onCommit: (v) => Devices.setAlertEnable(page.deviceRow, "email", v) }
                SwitchRow { label: qsTr("Upload to FTP"); hint: qsTr("Uses the FTP server set up on the device.")
                    enabledCtl: page.isAdmin && page.alerts.ok === true; checked: page.alerts.ftp === 1
                    onCommit: (v) => Devices.setAlertEnable(page.deviceRow, "ftp", v) }
            }
        }
    }

    // ---- Network (GetLocalLink; services over Baichuan cmd 37/36) ----
    Component {
        id: networkPanel
        ColumnLayout {
            id: net
            spacing: 16
            // The service this app connects through can't be switched off here.
            function inUse(svc) {
                if (page.host.transport !== "http")
                    return false;
                return page.host.https ? svc === "https" : svc === "http";
            }
            function portOf(svc) { return page.ports[svc] ? page.ports[svc].port : 0; }
            function onOf(svc) { return page.ports[svc] ? page.ports[svc].enable === true : false; }
            SettingsCard {
                title: qsTr("Connection")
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
                id: services
                title: qsTr("Services")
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
        }
    }

    // ---- Storage (GetHddInfo, Format) ----
    Component {
        id: storagePanel
        ColumnLayout {
            id: storage
            spacing: 16
            readonly property var disks: page.val("GetHddInfo","HddInfo") || []
            EmptyCard { visible: storage.disks.length === 0
                text: page.fetched ? qsTr("No drive reported.") : qsTr("Loading…") }
            Repeater {
                model: storage.disks
                SettingsCard {
                    required property var modelData
                    readonly property int num: (modelData.number !== undefined ? modelData.number : 0) + 1
                    readonly property real capGb: (modelData.capacity || 0) / 1024
                    readonly property real freeGb: (modelData.size || 0) / 1024
                    title: qsTr("Drive %1").arg(num)
                    SettingsItem {
                        label: qsTr("Used")
                        hint: !modelData.mount ? qsTr("Not mounted") : !modelData.format ? qsTr("Not formatted") : ""
                        hintIsWarning: !modelData.mount || !modelData.format
                        controlWidth: 300
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 8; radius: 4; color: Theme.surfaceAlt
                                Rectangle { height: parent.height; radius: 4; color: Theme.scopeNvr
                                            width: parent.width * (capGb > 0 ? Math.min(1, (capGb - freeGb) / capGb) : 0) }
                            }
                            Text { Layout.alignment: Qt.AlignRight
                                   text: qsTr("%1 of %2 used").arg(page.sizeText(capGb - freeGb)).arg(page.sizeText(capGb))
                                   color: Theme.textMuted; font.pixelSize: 12 }
                        }
                    }
                }
            }
            SettingsCard {
                visible: storage.disks.length > 0
                title: qsTr("Danger zone")
                danger: true
                Repeater {
                    model: storage.disks
                    ActionRow {
                        required property var modelData
                        readonly property int num: (modelData.number !== undefined ? modelData.number : 0) + 1
                        label: qsTr("Format drive %1").arg(num)
                        hint: qsTr("Erases every recording on the drive. Can't be undone.")
                        button: qsTr("Format…")
                        danger: true
                        enabledCtl: page.isAdmin
                        onClicked: page.confirmFormat(modelData.number || 0, qsTr("drive %1").arg(num))
                    }
                }
            }
        }
    }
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

    // ---- Users (GetUser, AddUser/DelUser/ModifyUser) ----
    Component {
        id: usersPanel
        ColumnLayout {
            id: usersCol
            spacing: 16
            readonly property var users: page.val("GetUser","User") || []
            SettingsCard {
                title: qsTr("Accounts")
                description: page.isNvr ? qsTr("Who can sign in to this NVR, from any app.")
                                        : qsTr("Who can sign in to this camera, from any app.")
                InfoRow { visible: usersCol.users.length === 0
                          label: page.fetched ? qsTr("No accounts reported.") : qsTr("Loading…") }
                Repeater {
                    model: usersCol.users
                    SettingsItem {
                        id: userRow
                        required property var modelData
                        property bool confirming: false
                        label: modelData.userName || "—"
                        hint: (modelData.level === "admin" ? qsTr("Administrator") : qsTr("Viewer"))
                              + (modelData.userName === page.camera.username ? qsTr(" · the account Reolink Client uses") : "")
                        ActionButton { text: qsTr("Change password…"); enabled: page.isAdmin
                                       onClicked: page.openUserDialog("password", userRow.modelData.userName) }
                        ActionButton {
                            visible: userRow.modelData.userName !== page.camera.username
                            text: userRow.confirming ? qsTr("Confirm remove") : qsTr("Remove")
                            danger: true
                            enabled: page.isAdmin
                            onClicked: {
                                if (userRow.confirming) {
                                    Devices.applySetting(page.deviceRow, "DelUser", { "User": { "userName": userRow.modelData.userName } });
                                    userRow.confirming = false;
                                } else {
                                    userRow.confirming = true;
                                }
                            }
                        }
                    }
                }
                ActionRow { label: qsTr("Add a user"); hint: qsTr("Viewers can watch and play back, but not change settings.")
                    button: qsTr("Add user…"); enabledCtl: page.isAdmin
                    onClicked: page.openUserDialog("add", "") }
            }
        }
    }

    // ---- Date & time (GetTime, GetNtp/SetNtp) ----
    Component {
        id: timePanel
        ColumnLayout {
            spacing: 16
            SettingsCard {
                title: qsTr("Clock")
                InfoRow { label: page.isNvr ? qsTr("NVR time") : qsTr("Camera time")
                    value: {
                        var t = page.val("GetTime","Time");
                        if (!t) return "";
                        var d = new Date(t.year, t.mon - 1, t.day, t.hour, t.min, t.sec);
                        return d.toLocaleString(Qt.locale(), Locale.ShortFormat);
                    } }
                InfoRow { label: qsTr("Time zone")
                    value: {
                        var tz = page.val("GetTime","Time","timeZone");
                        if (tz === undefined) return "";
                        var mins = -tz / 60; // Reolink stores seconds west of UTC
                        var sign = mins >= 0 ? "+" : "−";
                        var a = Math.abs(mins);
                        return "UTC" + sign + String(Math.floor(a / 60)).padStart(2, "0") + ":" + String(a % 60).padStart(2, "0");
                    } }
            }
            SettingsCard {
                title: qsTr("Set the time automatically")
                SwitchRow { label: qsTr("Use a time server"); hint: qsTr("Keeps recordings and events on the right time.")
                    enabledCtl: page.isAdmin
                    checked: page.val("GetNtp","Ntp","enable") === 1
                    onCommit: (v) => Devices.applySetting(page.deviceRow, "SetNtp",
                        { "Ntp": { "enable": v ? 1 : 0,
                                   "server": page.val("GetNtp","Ntp","server") || "pool.ntp.org",
                                   "port": page.val("GetNtp","Ntp","port") || 123,
                                   "interval": page.val("GetNtp","Ntp","interval") || 1440 } }) }
                TextRow { label: qsTr("Time server"); enabledCtl: page.isAdmin
                    value: page.val("GetNtp","Ntp","server") || ""
                    onCommit: (v) => { if (v.length > 0) Devices.applySetting(page.deviceRow, "SetNtp",
                        { "Ntp": { "enable": page.val("GetNtp","Ntp","enable") ?? 1, "server": v,
                                   "port": page.val("GetNtp","Ntp","port") || 123,
                                   "interval": page.val("GetNtp","Ntp","interval") || 1440 } }) } }
            }
        }
    }

    // ---- About & maintenance (GetDevInfo / Baichuan cmd 80, Reboot) ----
    Component {
        id: systemPanel
        ColumnLayout {
            spacing: 16
            SettingsCard {
                title: qsTr("About")
                InfoRow { label: qsTr("Name"); value: page.val("GetDevInfo","DevInfo","name") || page.hostName }
                InfoRow { label: qsTr("Model"); value: page.val("GetDevInfo","DevInfo","model") || page.host.model || "" }
                InfoRow { label: qsTr("Firmware"); value: page.val("GetDevInfo","DevInfo","firmVer") || "" }
                InfoRow { label: qsTr("Hardware"); value: page.val("GetDevInfo","DevInfo","hardVer") || "" }
                InfoRow { visible: page.isNvr; label: qsTr("Cameras")
                    value: page.val("GetDevInfo","DevInfo","channelNum") !== undefined
                           ? qsTr("%1 of %2 channels in use").arg(page.host.channelCount || 0).arg(page.val("GetDevInfo","DevInfo","channelNum"))
                           : page.cameraCount() }
                InfoRow { label: qsTr("Address"); value: page.host.addr || "" }
            }
            SettingsCard {
                title: qsTr("Maintenance")
                danger: true
                ActionRow { label: page.isNvr ? qsTr("Restart the NVR") : qsTr("Restart the camera")
                    hint: page.isNvr ? qsTr("All its cameras go offline for a few minutes.")
                                     : qsTr("The camera goes offline for about a minute.")
                    button: qsTr("Restart…"); danger: true; enabledCtl: page.isAdmin
                    onClicked: page.confirmReboot() }
            }
        }
    }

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

    Component {
        id: generalPanel
        ColumnLayout {
            spacing: 16
            SettingsCard {
                title: qsTr("Language")
                // Each language in its own words, so it can be found from any other.
                EnumRow { label: qsTr("Interface language")
                    hint: qsTr("Applies when Reolink Client restarts.")
                    options: ["", "en", "de", "es", "ru"]
                    labels: [qsTr("System default"), "English", "Deutsch", "Español", "Русский"]
                    value: App.language
                    onCommit: (v) => App.language = v }
                ActionRow { label: qsTr("Restart to use the new language")
                    visible: App.language !== App.startLanguage
                    button: qsTr("Restart now")
                    onClicked: { videoStore.sync(); App.restart(); } }
            }
            SettingsCard {
                title: qsTr("Events")
                SwitchRow { label: qsTr("Check cameras for events")
                    hint: qsTr("Off stops detection checks, the event list and notifications for every camera. Nothing changes on the cameras themselves.")
                    checked: Events.enabled
                    onCommit: (v) => Events.enabled = v }
            }
            SettingsCard {
                title: qsTr("Closing the window")
                // Also in the tray menu, which is easy to miss on GNOME (#59).
                visible: Tray.available
                SwitchRow { label: qsTr("Keep running when closed")
                    hint: qsTr("Reolink Client stays in the system tray and keeps showing event notifications. To quit, choose Quit in its tray menu.")
                    checked: Tray.closeToTray
                    onCommit: (v) => Tray.closeToTray = v }
            }
            SettingsCard {
                title: qsTr("Video")
                SwitchRow { label: qsTr("Hardware video decoding")
                    hint: qsTr("Decodes on the graphics card. Turn it off if games or other apps need the graphics card. Applies to video opened after the change.")
                    checked: videoStore.hardwareDecode
                    onCommit: (v) => videoStore.hardwareDecode = v }
                // Video already playing keeps its decoder until it reopens.
                ActionRow { label: qsTr("Restart to apply it to video that's already open")
                    visible: videoStore.hardwareDecode !== App.startHardwareDecode
                    button: qsTr("Restart now")
                    onClicked: { videoStore.sync(); App.restart(); } }
            }
            SettingsCard {
                title: qsTr("Troubleshooting")
                description: qsTr("What Reolink Client has been doing, for a bug report. Passwords are removed.")
                ActionRow { label: qsTr("Log")
                    hint: qsTr("The latest lines, updating as they come in.")
                    button: qsTr("Show log")
                    onClicked: page.showLog() }
                SwitchRow { label: qsTr("Detailed logging")
                    hint: qsTr("Also logs every command sent to your devices. Turn on while reproducing a problem; it makes the log much longer.")
                    checked: Logs.detailed
                    onCommit: (v) => Logs.detailed = v }
                ActionRow { label: qsTr("Log files")
                    hint: qsTr("This run and the one before, in %1").arg(Logs.logDir)
                    visible: Logs.logDir.length > 0
                    button: qsTr("Open folder")
                    onClicked: Logs.openFolder() }
            }
            SettingsCard {
                title: qsTr("About")
                InfoRow { label: qsTr("Version"); value: qsTr("Reolink Client %1").arg(Qt.application.version) }
            }
        }
    }
}
