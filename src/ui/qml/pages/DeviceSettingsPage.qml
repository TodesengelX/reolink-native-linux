import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Device Settings: device selector + category sidebar + panel. Panels fetch their
// Get* commands on show and render editable forms; writes are gated on the
// device's admin flag (disabled with a tooltip otherwise). Mirrors the official
// client's settings structure (DESIGN §6.7).
Item {
    id: page

    property int deviceRow: -1
    property string category: "system"
    property var settings: ({})      // cmd -> value map from the last fetch
    property bool isAdmin: false
    property string status: ""
    property var camera: ({})        // typed camera capability summary
    property var lightBc: ({})       // native cmd-289 FloodlightTask (flat)

    function syncAdmin() {
        page.isAdmin = page.deviceRow >= 0 ? Devices.isAdminAt(page.deviceRow) : false;
    }

    // Called from the sidebar's Settings action: focus this device row.
    function showDevice(row) {
        if (row >= 0 && row < Devices.count) {
            deviceCombo.currentIndex = row;
            page.syncAdmin();
            // If the requested row is already selected, ComboBox emits no
            // change signal; explicitly load the initial category.
            if (page.deviceRow === row)
                page.fetch();
        }
    }

    function refreshCamera() {
        page.camera = page.deviceRow >= 0 ? Devices.cameraInfo(page.deviceRow) : ({});
    }

    readonly property var categories: [
        { key: "image",     label: qsTr("Image"),           cmds: [] },
        { key: "light",     label: qsTr("Light"),           cmds: ["GetWhiteLed"] },
        { key: "display",   label: qsTr("Display / OSD"),    cmds: ["GetOsd"] },
        { key: "encoding",  label: qsTr("Encoding"),        cmds: ["GetEnc"] },
        { key: "recording", label: qsTr("Recording"),       cmds: [] },
        { key: "detection", label: qsTr("Detection / Alerts"), cmds: ["GetAiCfg"] },
        { key: "network",   label: qsTr("Network"),         cmds: ["GetLocalLink", "GetNetPort"] },
        { key: "storage",   label: qsTr("Storage"),         cmds: ["GetHddInfo"] },
        { key: "users",     label: qsTr("Users"),           cmds: ["GetUser"] },
        { key: "time",      label: qsTr("Time"),            cmds: ["GetTime", "GetNtp"] },
        { key: "system",    label: qsTr("System"),          cmds: ["GetDevInfo", "GetTime"] }
    ]

    function cmdsFor(key) {
        for (var i = 0; i < categories.length; i++)
            if (categories[i].key === key) return categories[i].cmds;
        return [];
    }
    property bool fetched: false     // a fetch has completed (values may be partial)
    function has(cmd) { return page.settings.hasOwnProperty(cmd); }

    // Alert enables (push/email/ftp) come over native Baichuan, not the flaky
    // HTTP-CGI — keys ok/push/email/ftp, each 0/1 or -1. Empty until loaded.
    property var alerts: ({})

    // Image config over native Baichuan (cmd 26 flat { tag: value } map, values as
    // strings). imgReady flips true once the first fetch returns.
    property var img: ({})
    property bool imgReady: false

    // Per-AI-type detection config over Baichuan (cmd 342), keyed by type
    // (people/vehicle/dog_cat) -> flat map incl. sensitivity/stayTime.
    property var aiSens: ({})
    // Recording config over Baichuan (cmd 54 flat map).
    property var rec: ({})
    property var recSched: ({})   // type -> 168-char weekly table (cmd 81)
    property bool recReady: false
    // Motion detection config over Baichuan (cmd 46 flat map).
    property var md: ({})
    function aiBody(type) {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<body>\n<AiDetectCfg version=\"1.1\">\n<chn>"
             + Devices.channelOf(page.deviceRow) + "</chn>\n<type>" + type + "</type>\n</AiDetectCfg>\n</body>\n";
    }

    function fetch() {
        page.settings = ({});
        page.fetched = false;
        page.refreshCamera();
        if (page.deviceRow >= 0) {
            // Baichuan-only categories (Image, Recording) have no HTTP Get*
            // commands — don't fire an empty fetchSettings (it reports "device not
            // ready"); their BC fetches below drive their own loading state.
            var httpCmds = cmdsFor(page.category);
            var isBaichuan = Devices.transportAt(page.deviceRow) === "baichuan";
            page.status = httpCmds.length > 0 && !isBaichuan ? qsTr("Loading…") : "";
            if (httpCmds.length > 0 && !isBaichuan)
                Devices.fetchSettings(page.deviceRow, httpCmds);
            if (isBaichuan && page.category === "system")
                Devices.fetchBcConfig(page.deviceRow, 80);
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
                // Mirror Reolink Client's native task path as well as the HTTP
                // WhiteLed representation. Different generations expose one or
                // both; cmd 289 is the classic BCSDK FloodlightTask getter.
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
        } else {
            page.status = qsTr("Select a device");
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
            if (row === page.deviceRow) {
                page.settings = values;
                page.refreshCamera();
                page.fetched = true;
                var f = values["_failed"] || [];
                page.status = f.length > 0 ? qsTr("%1 unavailable on this device").arg(f.join(", ")) : "";
            }
        }
        function onSettingsFailed(row, error) {
            if (row === page.deviceRow) { page.fetched = true; page.status = error; }
        }
        function onSettingStarted(row, command) {
            if (row === page.deviceRow)
                page.status = qsTr("Saving %1…").arg(command);
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow)
                return;
            page.status = ok ? qsTr("%1 saved").arg(command) : (command + ": " + error);
            if (command === "SetWhiteLed" || command === "SetLightBrightness") {
                page.refreshCamera();
                if (page.category === "light")
                    page.fetch();
            }
            // Reflect user add/remove/password changes immediately.
            if (ok && (command === "AddUser" || command === "DelUser" || command === "ModifyUser"))
                page.fetch();
            // Re-read alert enables after a Baichuan toggle so the switch reflects
            // the device's confirmed state.
            if (command === "push" || command === "email" || command === "ftp")
                Devices.fetchAlerts(page.deviceRow);
            if (command === "Set25")   // image write over Baichuan
                Devices.fetchBcConfig(page.deviceRow, 26);
            if (command === "Set55")   // recording write over Baichuan
                Devices.fetchBcConfig(page.deviceRow, 54);
            if (command === "Set47")   // motion write over Baichuan
                Devices.fetchBcConfig(page.deviceRow, 46);
            if (command === "Set343") {   // AI sensitivity write over Baichuan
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
                if (info.firmVer === undefined && info.firmware !== undefined)
                    info.firmVer = info.firmware;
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

    RowLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacing
        spacing: Theme.spacing

        // ---- Category sidebar ----
        Rectangle {
            Layout.preferredWidth: 200
            Layout.fillHeight: true
            color: Theme.surface
            border.color: Theme.border
            radius: Theme.radius

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spacing
                spacing: 6

                Text { text: qsTr("Camera:"); color: Theme.textMuted; font.pixelSize: 11 }
                CameraComboBox {
                    id: deviceCombo
                    Layout.fillWidth: true
                    onCurrentIndexChanged: {
                        page.deviceRow = currentIndex;
                        page.isAdmin = currentIndex >= 0 ? Devices.isAdminAt(currentIndex) : false;
                        page.refreshCamera();
                        if (page.category === "light" && page.camera.capLight !== true)
                            page.category = "system";
                        page.fetch();
                    }
                }

                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }

                Repeater {
                    model: page.categories
                    Rectangle {
                        required property var modelData
                        Layout.fillWidth: true
                        visible: modelData.key !== "light" || page.camera.capLight === true
                        // A layout hint, not `height`: the ColumnLayout sizes from
                        // hints, and Light (hidden until capabilities load) kept
                        // the 0 it was first laid out at, so it drew over its
                        // neighbours and couldn't be clicked. Hidden items are
                        // already left out of the layout.
                        Layout.preferredHeight: 34
                        radius: 4
                        color: page.category === modelData.key ? Theme.accentDim
                             : catHover.hovered ? Theme.surfaceAlt : "transparent"
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.leftMargin: 10
                            text: modelData.label
                            color: page.category === modelData.key ? Theme.text : Theme.textMuted
                            font.pixelSize: 13
                        }
                        HoverHandler { id: catHover }
                        TapHandler { onTapped: { page.category = modelData.key; page.fetch(); } }
                    }
                }
                Item { Layout.fillHeight: true }
                Text {
                    visible: !page.isAdmin && page.deviceRow >= 0
                    Layout.fillWidth: true
                    text: qsTr("Read-only (not an admin account)")
                    color: Theme.textMuted
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                }
            }
        }

        // ---- Panel ----
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.surface
            border.color: Theme.border
            radius: Theme.radius

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spacing * 2
                spacing: Theme.spacing

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: {
                            for (var i = 0; i < page.categories.length; i++)
                                if (page.categories[i].key === page.category)
                                    return page.categories[i].label;
                            return "";
                        }
                        color: Theme.text
                        font.pixelSize: 18
                        font.bold: true
                    }
                    Item { Layout.fillWidth: true }
                    Text { text: page.status; color: Theme.textMuted; font.pixelSize: 12 }
                }
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }

                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    sourceComponent: {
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
                        default: return genericPanel;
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

    // Confirmation sheet for destructive actions (e.g. disk format).
    ConfirmDialog {
        id: confirmDialog
        onConfirmed: (payload) => {
            if (payload && payload.action === "format")
                Devices.applySetting(page.deviceRow, "Format", { "HddInfo": { "id": [payload.id] } });
        }
    }
    function confirmFormat(diskId, label) {
        confirmDialog.message = qsTr("Format %1?").arg(label);
        confirmDialog.detail = qsTr("This permanently erases ALL recordings on the disk and cannot be undone.");
        confirmDialog.confirmLabel = qsTr("Format disk");
        confirmDialog.payload = { action: "format", id: diskId };
        confirmDialog.open();
    }
    function openUserDialog(mode, name) {
        userDialog.mode = mode;
        userDialog.userName = name || "";
        userDialog.open();
    }

    // ---- Reusable form controls -------------------------------------------
    // A labeled slider that writes once, on release (so dragging doesn't spam the
    // NVR). `commit` receives the integer value.
    component SliderRow: RowLayout {
        property string label: ""
        property int from: 0
        property int to: 255
        property int value: 0
        property bool enabledCtl: true
        signal commit(int v)
        Layout.fillWidth: true
        spacing: Theme.spacing
        Text { text: parent.label; color: Theme.textMuted; font.pixelSize: 12; Layout.preferredWidth: 150 }
        Slider {
            id: sld
            Layout.fillWidth: true
            enabled: parent.enabledCtl
            from: parent.from; to: parent.to
            value: parent.value
            stepSize: 1
            onPressedChanged: if (!pressed) parent.commit(Math.round(value))
        }
        Text { text: Math.round(sld.value); color: Theme.text; font.pixelSize: 12; Layout.preferredWidth: 32 }
    }

    // A labeled dropdown of string options; writes the chosen option on change.
    component EnumRow: RowLayout {
        property string label: ""
        property var options: []
        property string value: ""
        property bool enabledCtl: true
        signal commit(string v)
        Layout.fillWidth: true
        spacing: Theme.spacing
        Text { text: parent.label; color: Theme.textMuted; font.pixelSize: 12; Layout.preferredWidth: 150 }
        ComboBox {
            id: cb
            Layout.preferredWidth: 200
            enabled: parent.enabledCtl
            model: parent.options
            currentIndex: Math.max(0, parent.options.indexOf(parent.value))
            onActivated: parent.commit(currentText)
        }
        Item { Layout.fillWidth: true }
    }

    component SwitchRow: RowLayout {
        property string label: ""
        property bool checked: false
        property bool enabledCtl: true
        signal commit(bool v)
        Layout.fillWidth: true
        spacing: Theme.spacing
        Text { text: parent.label; color: Theme.textMuted; font.pixelSize: 12; Layout.preferredWidth: 150 }
        // Device refreshes rebind `checked`; only a user click should write back.
        Switch { checked: parent.checked; enabled: parent.enabledCtl; onClicked: parent.commit(checked) }
        Item { Layout.fillWidth: true }
    }

    // ---- Controllable illumination (Spotlight / Floodlight) ----------------
    // Reolink's own clients expose this under the neutral "Light" section. The
    // transport and many capability names say "floodlight" even for spotlights;
    // `camera.lightType` is the separately resolved semantic/UI type.
    Component {
        id: lightPanel
        Item {
            id: lightRoot
            readonly property var http: page.val("GetWhiteLed", "WhiteLed") || ({})
            readonly property var httpRange: page.val("GetWhiteLed", "_range", "WhiteLed", "bright") || ({})
            readonly property string lightName: page.camera.lightType === "floodlight"
                                                    ? qsTr("Floodlight")
                                                  : page.camera.lightType === "spotlight"
                                                    ? qsTr("Spotlight") : qsTr("Light")
            readonly property bool lightChecked: http.state !== undefined
                                                       ? parseInt(http.state) !== 0
                                                       : page.camera.lightOn === true
            readonly property bool brightnessAvailable:
                page.camera.capLightBrightness === true
                || page.lightBc.brightness_cur !== undefined
                || http.bright !== undefined
            readonly property int brightnessMin:
                httpRange.min !== undefined ? parseInt(httpRange.min)
                : page.lightBc.brightness_min !== undefined ? parseInt(page.lightBc.brightness_min)
                : page.lightBc.brightnessMin !== undefined ? parseInt(page.lightBc.brightnessMin)
                : 0
            readonly property int brightnessMax:
                httpRange.max !== undefined ? parseInt(httpRange.max)
                : page.lightBc.brightness_max !== undefined ? parseInt(page.lightBc.brightness_max)
                : page.lightBc.brightnessMax !== undefined ? parseInt(page.lightBc.brightnessMax)
                : 100
            readonly property int brightnessValue:
                page.lightBc.brightness_cur !== undefined ? parseInt(page.lightBc.brightness_cur)
                : http.bright !== undefined ? parseInt(http.bright)
                : brightnessMax

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.spacing

                Text {
                    text: lightRoot.lightName
                    color: Theme.text
                    font.pixelSize: 13
                    font.bold: true
                }
                SwitchRow {
                    label: qsTr("Manual light")
                    enabledCtl: page.isAdmin
                    checked: lightRoot.lightChecked
                    onCommit: (v) => Devices.toggleLight(page.deviceRow)
                }
                SliderRow {
                    visible: lightRoot.brightnessAvailable
                    label: qsTr("Brightness")
                    from: lightRoot.brightnessMin
                    to: lightRoot.brightnessMax
                    value: Math.max(lightRoot.brightnessMin,
                                    Math.min(lightRoot.brightnessMax, lightRoot.brightnessValue))
                    enabledCtl: page.isAdmin
                    onCommit: (v) => Devices.setLightBrightness(page.deviceRow, v)
                }
                Text {
                    visible: !lightRoot.brightnessAvailable
                    text: qsTr("Brightness adjustment is not reported by this camera.")
                    color: Theme.textMuted
                    font.pixelSize: 11
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                }
                Item { Layout.fillHeight: true }
                Text {
                    text: qsTr("Light type and optional controls are capability-driven. Brightness uses the native Reolink light task when available, with WhiteLed compatibility fallback.")
                    color: Theme.textMuted
                    font.pixelSize: 11
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    // ---- Image panel (over native Baichuan — no HTTP 502) ----------------
    Component {
        id: imagePanel
        Item {
            property bool noData: page.imgReady && Object.keys(page.img).length === 0
            ColumnLayout {
                anchors.fill: parent
                visible: parent.noData
                spacing: Theme.spacing
                Text { text: qsTr("Image settings couldn't be read from the camera.")
                       color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.WordWrap }
                Item { Layout.fillHeight: true }
            }
            ColumnLayout {
                anchors.fill: parent
                visible: !parent.noData
                spacing: Theme.spacing
                SliderRow {
                    label: qsTr("Brightness"); enabledCtl: page.isAdmin
                    value: parseInt(page.img.bright || "128")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "bright": v })
                }
                SliderRow {
                    label: qsTr("Contrast"); enabledCtl: page.isAdmin
                    value: parseInt(page.img.contrast || "128")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "contrast": v })
                }
                SliderRow {
                    label: qsTr("Saturation"); enabledCtl: page.isAdmin
                    value: parseInt(page.img.saturation || "128")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "saturation": v })
                }
                SliderRow {
                    label: qsTr("Sharpness"); enabledCtl: page.isAdmin
                    value: parseInt(page.img.sharpen || "128")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "sharpen": v })
                }
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                SwitchRow {
                    label: qsTr("Mirror (horizontal)"); enabledCtl: page.isAdmin
                    checked: parseInt(page.img.mirror || "0") === 1
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "mirror": v ? 1 : 0 })
                }
                SwitchRow {
                    label: qsTr("Flip (vertical)"); enabledCtl: page.isAdmin
                    checked: parseInt(page.img.flip || "0") === 1
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "flip": v ? 1 : 0 })
                }
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                EnumRow {
                    label: qsTr("Day / Night"); enabledCtl: page.isAdmin
                    options: ["auto", "color", "blackAndWhite"]
                    value: page.img["DayNight/mode"] || "auto"
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "DayNight/mode": v })
                }
                EnumRow {
                    label: qsTr("Day/Night threshold"); enabledCtl: page.isAdmin
                    options: ["low", "medium", "high"]
                    value: page.img["DayNight/Threshold"] || "medium"
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 26, 25, { "DayNight/Threshold": v })
                }
                Item { Layout.fillHeight: true }
                Text {
                    text: qsTr("Over the native Baichuan protocol — no web-server timeouts.")
                    color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap
                }
            }
        }
    }

    // ---- Detection / Alerts panel (motion + AI types + push) --------------
    Component {
        id: detectionPanel
        ColumnLayout {
            spacing: Theme.spacing
            Text { text: qsTr("Motion detection"); color: Theme.text; font.pixelSize: 13; font.bold: true }
            SliderRow {
                label: qsTr("Sensitivity"); from: 1; to: 50; enabledCtl: page.isAdmin
                value: parseInt(page.md.sensitivity || "25")
                onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 46, 47,
                    { "sensitivityInfoList//sensitivity": v })
            }
            // Detection-zone (grid mask) editor — disable detection over parts of
            // the frame, like the Windows app. Enabled once MdAlarm has loaded.
            Rectangle {
                Layout.fillWidth: true; implicitHeight: 36; radius: Theme.radius
                readonly property bool ready: page.isAdmin && page.md.valueTable !== undefined
                color: dzHover.hovered && ready ? Theme.surfaceAlt : Theme.surface
                border.color: Theme.border
                opacity: ready ? 1 : 0.5
                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 12
                    Text { text: qsTr("Detection zone"); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
                    Text { text: qsTr("Edit\u2026"); color: Theme.accent; font.pixelSize: 12 }
                }
                HoverHandler { id: dzHover }
                TapHandler { onTapped: if (parent.ready) zoneDialog.openFor(page.deviceRow, page.md) }
            }
            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
            Text { text: qsTr("Smart (AI) detection"); color: Theme.text; font.pixelSize: 13; font.bold: true }
            SwitchRow {
                label: qsTr("People"); enabledCtl: page.isAdmin
                checked: page.val("GetAiCfg","AiDetectType","people") === 1
                onCommit: (v) => Devices.applySetting(page.deviceRow, "SetAiCfg",
                    { "channel": Devices.channelOf(page.deviceRow), "AiDetectType": { "people": v ? 1 : 0 } })
            }
            SliderRow {
                label: qsTr("  People sensitivity"); from: 0; to: 100; enabledCtl: page.isAdmin
                visible: page.aiSens["people"] !== undefined
                value: parseInt((page.aiSens["people"] && page.aiSens["people"].sensitivity) || "50")
                onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 342, 343, { "sensitivity": v }, page.aiBody("people"))
            }

            SwitchRow {
                label: qsTr("Vehicles"); enabledCtl: page.isAdmin
                checked: page.val("GetAiCfg","AiDetectType","vehicle") === 1
                onCommit: (v) => Devices.applySetting(page.deviceRow, "SetAiCfg",
                    { "channel": Devices.channelOf(page.deviceRow), "AiDetectType": { "vehicle": v ? 1 : 0 } })
            }
            SliderRow {
                label: qsTr("  Vehicle sensitivity"); from: 0; to: 100; enabledCtl: page.isAdmin
                visible: page.aiSens["vehicle"] !== undefined
                value: parseInt((page.aiSens["vehicle"] && page.aiSens["vehicle"].sensitivity) || "50")
                onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 342, 343, { "sensitivity": v }, page.aiBody("vehicle"))
            }

            SwitchRow {
                label: qsTr("Animals (pets)"); enabledCtl: page.isAdmin
                checked: page.val("GetAiCfg","AiDetectType","dog_cat") === 1
                onCommit: (v) => Devices.applySetting(page.deviceRow, "SetAiCfg",
                    { "channel": Devices.channelOf(page.deviceRow), "AiDetectType": { "dog_cat": v ? 1 : 0 } })
            }
            SliderRow {
                label: qsTr("  Animal sensitivity"); from: 0; to: 100; enabledCtl: page.isAdmin
                visible: page.aiSens["dog_cat"] !== undefined
                value: parseInt((page.aiSens["dog_cat"] && page.aiSens["dog_cat"].sensitivity) || "50")
                onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 342, 343, { "sensitivity": v }, page.aiBody("dog_cat"))
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
            Text { text: qsTr("Alerts"); color: Theme.text; font.pixelSize: 13; font.bold: true }
            SwitchRow {
                label: qsTr("Push notifications")
                enabledCtl: page.isAdmin && page.alerts.ok === true
                checked: page.alerts.push === 1
                onCommit: (v) => Devices.setAlertEnable(page.deviceRow, "push", v)
            }
            SwitchRow {
                label: qsTr("Email on alarm")
                enabledCtl: page.isAdmin && page.alerts.ok === true
                checked: page.alerts.email === 1
                onCommit: (v) => Devices.setAlertEnable(page.deviceRow, "email", v)
            }
            SwitchRow {
                label: qsTr("FTP upload on alarm")
                enabledCtl: page.isAdmin && page.alerts.ok === true
                checked: page.alerts.ftp === 1
                onCommit: (v) => Devices.setAlertEnable(page.deviceRow, "ftp", v)
            }
            Text {
                visible: page.alerts.ok === false
                text: qsTr("Alert settings couldn't be read from the device.")
                color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap
            }
            Item { Layout.fillHeight: true }
            Text {
                text: qsTr("Detection zones and per-type sensitivity/schedules are on the roadmap.")
                color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap
            }
        }
    }

    // ---- Encoding panel ----
    Component {
        id: encodingPanel
        ColumnLayout {
            spacing: Theme.spacing
            SettingRow {
                label: qsTr("Main stream (Clear)")
                Text {
                    text: (page.val("GetEnc","Enc","mainStream","size") || "—") + "  ·  "
                        + (page.val("GetEnc","Enc","mainStream","bitRate") || "—") + " kbps  ·  "
                        + (page.val("GetEnc","Enc","mainStream","frameRate") || "—") + " fps  ·  "
                        + String(page.val("GetEnc","Enc","mainStream","vType") || "—").toUpperCase()
                    color: Theme.textMuted; font.pixelSize: 12
                }
            }
            SettingRow {
                label: qsTr("Sub stream (Fluent)")
                Text {
                    text: (page.val("GetEnc","Enc","subStream","size") || "—") + "  ·  "
                        + (page.val("GetEnc","Enc","subStream","bitRate") || "—") + " kbps  ·  "
                        + (page.val("GetEnc","Enc","subStream","frameRate") || "—") + " fps"
                    color: Theme.textMuted; font.pixelSize: 12
                }
            }
            SettingRow {
                label: qsTr("Audio")
                Switch {
                    checked: page.val("GetEnc","Enc","audio") === 1
                    enabled: page.isAdmin
                    onToggled: Devices.applySetting(page.deviceRow, "SetEnc",
                        { "Enc": { "channel": Devices.channelOf(page.deviceRow), "audio": checked ? 1 : 0 } })
                }
            }
            Item { Layout.fillHeight: true }
            Text {
                text: qsTr("Resolution/bitrate/framerate options populate from the device's GetEnc ranges.")
                color: Theme.textMuted; font.pixelSize: 11
            }
        }
    }

    // ---- Display / Image panel (OSD) ----
    Component {
        id: displayPanel
        ColumnLayout {
            spacing: Theme.spacing
            SettingRow {
                label: qsTr("Show camera name (OSD)")
                Switch {
                    checked: page.val("GetOsd","Osd","osdChannel","enable") === 1
                    enabled: page.isAdmin
                    onToggled: Devices.applySetting(page.deviceRow, "SetOsd",
                        { "Osd": { "channel": Devices.channelOf(page.deviceRow), "osdChannel": { "enable": checked ? 1 : 0 } } })
                }
            }
            SettingRow {
                label: qsTr("Show date/time (OSD)")
                Switch {
                    checked: page.val("GetOsd","Osd","osdTime","enable") === 1
                    enabled: page.isAdmin
                    onToggled: Devices.applySetting(page.deviceRow, "SetOsd",
                        { "Osd": { "channel": Devices.channelOf(page.deviceRow), "osdTime": { "enable": checked ? 1 : 0 } } })
                }
            }
            SettingRow {
                label: qsTr("Camera name")
                TextField {
                    Layout.preferredWidth: 200
                    text: page.val("GetOsd","Osd","osdChannel","name") || ""
                    enabled: page.isAdmin
                    color: Theme.text
                    background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                    onEditingFinished: Devices.applySetting(page.deviceRow, "SetOsd",
                        { "Osd": { "channel": Devices.channelOf(page.deviceRow), "osdChannel": { "name": text } } })
                }
            }
            Item { Layout.fillHeight: true }
            Text {
                text: qsTr("Brightness, contrast, day/night and IR settings load from GetImage/GetIsp.")
                color: Theme.textMuted; font.pixelSize: 11
            }
        }
    }

    // ---- System panel ----
    Component {
        id: systemPanel
        ColumnLayout {
            spacing: Theme.spacing
            SettingRow { label: qsTr("Name")
                Text { text: page.val("GetDevInfo","DevInfo","name") || "—"; color: Theme.textMuted; font.pixelSize: 12 } }
            SettingRow { label: qsTr("Model")
                Text { text: page.val("GetDevInfo","DevInfo","model") || "—"; color: Theme.textMuted; font.pixelSize: 12 } }
            SettingRow { label: qsTr("Firmware")
                Text { text: page.val("GetDevInfo","DevInfo","firmVer") || "—"; color: Theme.textMuted; font.pixelSize: 12 } }
            SettingRow { label: qsTr("Hardware")
                Text { text: page.val("GetDevInfo","DevInfo","hardVer") || "—"; color: Theme.textMuted; font.pixelSize: 12 } }
            SettingRow { label: qsTr("Channels")
                Text { text: String(page.val("GetDevInfo","DevInfo","channelNum") || "—"); color: Theme.textMuted; font.pixelSize: 12 } }

            // App setting, not the device's: applies to every camera.
            Settings {
                id: videoStore
                category: "video"
                property bool hardwareDecode: true
            }
            Text {
                Layout.topMargin: Theme.spacing
                text: qsTr("This computer")
                color: Theme.text; font.pixelSize: 13; font.bold: true
            }
            SwitchRow {
                label: qsTr("Hardware video decoding")
                checked: videoStore.hardwareDecode
                onCommit: (v) => videoStore.hardwareDecode = v
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.textMuted; font.pixelSize: 11
                text: qsTr("Decodes camera video on the graphics card. Turn it off to use the processor instead, for example if games or other apps need the graphics card. Applies to video opened after the change.")
            }
            Item { Layout.fillHeight: true }
            Rectangle {
                implicitWidth: rebootText.implicitWidth + 24
                height: 32
                radius: Theme.radius
                color: page.isAdmin ? (rebootHover.hovered ? Theme.danger : Theme.surfaceAlt) : Theme.surface
                border.color: page.isAdmin ? Theme.danger : Theme.border
                opacity: page.isAdmin ? 1 : 0.5
                Text {
                    id: rebootText
                    anchors.centerIn: parent
                    text: qsTr("Reboot device")
                    color: page.isAdmin ? Theme.text : Theme.textMuted
                    font.pixelSize: 12
                }
                HoverHandler { id: rebootHover; enabled: page.isAdmin }
                TapHandler { enabled: page.isAdmin; onTapped: Devices.reboot(page.deviceRow) }
            }
        }
    }

    // A read-only label:value row.
    component InfoRow: RowLayout {
        property string label: ""
        property string value: ""
        Layout.fillWidth: true
        spacing: Theme.spacing
        Text { text: parent.label; color: Theme.textMuted; font.pixelSize: 12; Layout.preferredWidth: 160 }
        Text { text: parent.value.length ? parent.value : "—"; color: Theme.text; font.pixelSize: 12
               Layout.fillWidth: true; wrapMode: Text.WrapAnywhere }
    }

    // ---- Recording panel (camera-level) ----
    Component {
        id: recordingPanel
        Item {
            property bool noData: page.recReady && Object.keys(page.rec).length === 0
            ColumnLayout {
                anchors.fill: parent
                visible: parent.noData
                spacing: Theme.spacing
                Text { text: qsTr("Recording settings couldn't be read from the device.")
                       color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.WordWrap }
                Item { Layout.fillHeight: true }
            }
            ColumnLayout {
                anchors.fill: parent
                visible: !parent.noData
                spacing: Theme.spacing
                SwitchRow {
                    label: qsTr("Overwrite when full"); enabledCtl: page.isAdmin
                    checked: parseInt(page.rec.cycle || "1") === 1
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 54, 55, { "cycle": v ? 1 : 0 })
                }
                // Weekly per-type recording schedule (7x24 grid, cmd 81/82).
                Rectangle {
                    Layout.fillWidth: true; implicitHeight: 36; radius: Theme.radius
                    readonly property bool ready: page.isAdmin && Object.keys(page.recSched).length > 0
                    color: schedHover.hovered && ready ? Theme.surfaceAlt : Theme.surface
                    border.color: Theme.border
                    opacity: ready ? 1 : 0.5
                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 12
                        Text { text: qsTr("Recording schedule"); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
                        Text { text: qsTr("Edit\u2026"); color: Theme.accent; font.pixelSize: 12 }
                    }
                    HoverHandler { id: schedHover }
                    TapHandler { onTapped: if (parent.ready) schedDialog.openFor(page.deviceRow, page.recSched) }
                }
                SliderRow {
                    label: qsTr("Pre-record (s)"); from: 0; to: 15; enabledCtl: page.isAdmin
                    value: parseInt(page.rec.preRecordTime || "0")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 54, 55, { "preRecordTime": v })
                }
                SliderRow {
                    label: qsTr("Post-record (s)"); from: 0; to: 300; enabledCtl: page.isAdmin
                    value: parseInt(page.rec.recordDelayTime || "0")
                    onCommit: (v) => Devices.writeBcConfig(page.deviceRow, 54, 55, { "recordDelayTime": v })
                }
                InfoRow { label: qsTr("File split")
                    value: (page.rec.packageTime !== undefined ? page.rec.packageTime + qsTr(" min") : "") }
                Item { Layout.fillHeight: true }
                Text { text: qsTr("Over native Baichuan. The weekly schedule grid is on the roadmap.")
                       color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap }
            }
        }
    }

    // ---- Network panel (host-level, read-only) ----
    Component {
        id: networkPanel
        ColumnLayout {
            spacing: Theme.spacing
            InfoRow { label: qsTr("Connection"); value: page.val("GetLocalLink","LocalLink","activeLink") || "" }
            InfoRow { label: qsTr("Addressing")
                value: page.val("GetLocalLink","LocalLink","type") === "DHCP" ? qsTr("DHCP") : qsTr("Static") }
            InfoRow { label: qsTr("IP address"); value: page.val("GetLocalLink","LocalLink","static","ip") || "" }
            InfoRow { label: qsTr("Gateway"); value: page.val("GetLocalLink","LocalLink","static","gateway") || "" }
            InfoRow { label: qsTr("Subnet mask"); value: page.val("GetLocalLink","LocalLink","static","mask") || "" }
            InfoRow { label: qsTr("MAC address"); value: page.val("GetLocalLink","LocalLink","mac") || "" }
            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
            Text { text: qsTr("Ports"); color: Theme.text; font.pixelSize: 13; font.bold: true }
            InfoRow { label: qsTr("RTSP")
                value: (page.val("GetNetPort","NetPort","rtspPort") || "—")
                     + (page.val("GetNetPort","NetPort","rtspEnable") === 1 ? "" : qsTr("  (disabled)")) }
            InfoRow { label: qsTr("ONVIF")
                value: (page.val("GetNetPort","NetPort","onvifPort") || "—")
                     + (page.val("GetNetPort","NetPort","onvifEnable") === 1 ? "" : qsTr("  (disabled)")) }
            InfoRow { label: qsTr("HTTPS")
                value: (page.val("GetNetPort","NetPort","httpsPort") || "—")
                     + (page.val("GetNetPort","NetPort","httpsEnable") === 1 ? "" : qsTr("  (disabled)")) }
            Item { Layout.fillHeight: true }
            Text { text: qsTr("Port and IP changes are read-only here — editing them from the app could lock out access.")
                   color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap }
        }
    }

    // ---- Storage panel (host-level, read-only) ----
    Component {
        id: storagePanel
        ColumnLayout {
            spacing: Theme.spacing
            Repeater {
                model: page.val("GetHddInfo","HddInfo") || []
                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Theme.spacing
                    InfoRow {
                        Layout.fillWidth: true
                        label: qsTr("Disk %1").arg((modelData.number !== undefined ? modelData.number : 0) + 1)
                        value: (modelData.storageType || qsTr("Disk"))
                             + "  ·  " + Math.round((modelData.capacity || 0) / 1024) + qsTr(" GB")
                             + "  ·  " + Math.round((modelData.size || 0) / 1024) + qsTr(" GB free")
                             + (modelData.mount ? "" : qsTr("  ·  not mounted"))
                             + (modelData.format ? "" : qsTr("  ·  unformatted"))
                    }
                    Rectangle {
                        visible: page.isAdmin
                        implicitWidth: fmtTxt.implicitWidth + 16; implicitHeight: 24; radius: 4
                        color: fmtHover.hovered ? Theme.danger : Theme.surfaceAlt
                        border.color: Theme.danger
                        Text { id: fmtTxt; anchors.centerIn: parent; text: qsTr("Format"); color: Theme.text; font.pixelSize: 11 }
                        HoverHandler { id: fmtHover }
                        TapHandler { onTapped: page.confirmFormat(modelData.number || 0,
                            qsTr("Disk %1").arg((modelData.number !== undefined ? modelData.number : 0) + 1)) }
                    }
                }
            }
            Text { visible: (page.val("GetHddInfo","HddInfo") || []).length === 0
                   text: page.status === "" ? qsTr("No storage reported.") : qsTr("Loading…")
                   color: Theme.textMuted; font.pixelSize: 12 }
            Item { Layout.fillHeight: true }
            Text { visible: !page.isAdmin
                   text: qsTr("Formatting a disk requires an administrator account.")
                   color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap }
        }
    }

    // ---- Users panel (host-level) ----
    Component {
        id: usersPanel
        ColumnLayout {
            spacing: Theme.spacing

            component MiniBtn: Rectangle {
                property string label: ""
                property bool danger: false
                signal clicked()
                implicitWidth: mbTxt.implicitWidth + 16; implicitHeight: 24; radius: 4
                color: mbHover.hovered ? (danger ? Theme.danger : Theme.accentDim) : Theme.surfaceAlt
                border.color: danger ? Theme.danger : Theme.border
                Text { id: mbTxt; anchors.centerIn: parent; text: parent.label; color: Theme.text; font.pixelSize: 11 }
                HoverHandler { id: mbHover }
                TapHandler { onTapped: parent.clicked() }
            }

            Repeater {
                model: page.val("GetUser","User") || []
                delegate: RowLayout {
                    required property var modelData
                    property bool confirming: false
                    Layout.fillWidth: true
                    spacing: Theme.spacing
                    Text { text: "👤"; font.pixelSize: 12 }
                    Text { text: modelData.userName || "—"; color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
                    Rectangle {
                        radius: 3; color: Theme.surfaceAlt; border.color: Theme.border
                        implicitWidth: lvl.implicitWidth + 12; implicitHeight: lvl.implicitHeight + 4
                        Text { id: lvl; anchors.centerIn: parent
                               text: modelData.level || ""; color: Theme.textMuted; font.pixelSize: 11 }
                    }
                    MiniBtn {
                        visible: page.isAdmin
                        label: qsTr("Password")
                        onClicked: page.openUserDialog("password", modelData.userName)
                    }
                    MiniBtn {
                        visible: page.isAdmin
                        label: parent.confirming ? qsTr("Confirm remove") : qsTr("Remove")
                        danger: parent.confirming
                        onClicked: {
                            if (parent.confirming) {
                                Devices.applySetting(page.deviceRow, "DelUser",
                                    { "User": { "userName": modelData.userName } });
                                parent.confirming = false;
                            } else {
                                parent.confirming = true;
                            }
                        }
                    }
                }
            }
            Text { visible: (page.val("GetUser","User") || []).length === 0
                   text: page.status === "" ? qsTr("No users reported.") : qsTr("Loading…")
                   color: Theme.textMuted; font.pixelSize: 12 }
            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border; visible: page.isAdmin }
            MiniBtn {
                visible: page.isAdmin
                label: qsTr("+ Add user")
                onClicked: page.openUserDialog("add", "")
            }
            Item { Layout.fillHeight: true }
            Text { visible: !page.isAdmin
                   text: qsTr("Managing users requires an administrator account.")
                   color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap }
        }
    }

    // ---- Time panel (host-level) ----
    Component {
        id: timePanel
        ColumnLayout {
            spacing: Theme.spacing
            InfoRow { label: qsTr("Device time")
                value: {
                    var t = page.val("GetTime","Time");
                    if (!t) return "";
                    function pad(n) { return String(n).padStart(2, "0"); }
                    return t.year + "-" + pad(t.mon) + "-" + pad(t.day) + "  "
                         + pad(t.hour) + ":" + pad(t.min) + ":" + pad(t.sec);
                } }
            InfoRow { label: qsTr("Time zone")
                value: {
                    var tz = page.val("GetTime","Time","timeZone");
                    if (tz === undefined) return "";
                    var h = -tz / 3600; // Reolink stores seconds west of UTC
                    return "UTC" + (h >= 0 ? "+" : "") + h;
                } }
            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
            Text { text: qsTr("Network time (NTP)"); color: Theme.text; font.pixelSize: 13; font.bold: true }
            SwitchRow {
                label: qsTr("Sync from NTP"); enabledCtl: page.isAdmin
                checked: page.val("GetNtp","Ntp","enable") === 1
                onCommit: (v) => Devices.applySetting(page.deviceRow, "SetNtp",
                    { "Ntp": { "enable": v ? 1 : 0,
                               "server": page.val("GetNtp","Ntp","server") || "pool.ntp.org",
                               "port": page.val("GetNtp","Ntp","port") || 123,
                               "interval": page.val("GetNtp","Ntp","interval") || 1440 } })
            }
            RowLayout {
                Layout.fillWidth: true; spacing: Theme.spacing
                Text { text: qsTr("NTP server"); color: Theme.textMuted; font.pixelSize: 12; Layout.preferredWidth: 160 }
                TextField {
                    id: ntpServer
                    Layout.fillWidth: true
                    enabled: page.isAdmin
                    text: page.val("GetNtp","Ntp","server") || ""
                    color: Theme.text
                    background: Rectangle { color: Theme.surfaceAlt; border.color: Theme.border; radius: 4 }
                    onEditingFinished: if (text.length > 0) Devices.applySetting(page.deviceRow, "SetNtp",
                        { "Ntp": { "enable": page.val("GetNtp","Ntp","enable") || 1, "server": text,
                                   "port": page.val("GetNtp","Ntp","port") || 123,
                                   "interval": page.val("GetNtp","Ntp","interval") || 1440 } })
                }
            }
            Item { Layout.fillHeight: true }
            Text { text: qsTr("Time zone / manual-clock editing is on the roadmap.")
                   color: Theme.textMuted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.WordWrap }
        }
    }

    // ---- Generic panel (fetched raw values) ----
    Component {
        id: genericPanel
        ColumnLayout {
            spacing: Theme.spacing
            Text {
                text: page.deviceRow < 0 ? qsTr("Select a camera to load settings.")
                    : Object.keys(page.settings).length === 0
                        ? qsTr("Loading settings from the device…")
                        : qsTr("This category's controls populate from the device response.")
                color: Theme.textMuted
                font.pixelSize: 13
            }
            // Raw fetched values (useful until each category has a bespoke form).
            Text {
                Layout.fillWidth: true
                visible: Object.keys(page.settings).length > 0
                text: JSON.stringify(page.settings, null, 2)
                color: Theme.textMuted
                font.pixelSize: 10
                font.family: "monospace"
                wrapMode: Text.WrapAnywhere
            }
            Item { Layout.fillHeight: true }
        }
    }
}
