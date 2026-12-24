import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Channel -1 = the host (an NVR / hub, or a lone camera), >= 0 = a camera
// behind the NVR (its own versions, cmd 318). Name, Model, Item No. (when
// itemNum is set), Channel (CHxx on an NVR), UID (UIDModule), Device Version;
// then Network Information and System Info; then Diagnostics. psd-normal gets
// the first group without Item No. / Device Version, and Diagnostics. The
// navigation rows (Storage, Network, Upgrade) are this page's own sections
// here.
SettingsCard {
    id: card
    property int channel: -1
    readonly property bool host: channel < 0
    readonly property string role: page.userRole
    readonly property bool normal: role === "psd-normal"
    readonly property var ver: page.feat(host ? "firmware" : "chVersion")
    readonly property var logCfg: page.feat(host ? "logFileCfg" : "chLogFileCfg")
    readonly property var p2p: host ? page.feat("p2p") : null
    readonly property var link: host ? page.feat("localLink") : null
    readonly property var wifi: host ? page.feat("wifiInfo") : null
    readonly property var wifiSig: host ? page.feat("wifiSignal") : null
    readonly property var sim: host ? page.feat("simInfo") : null
    property var info: ({})          // Devices.firmware("info"): uid
    function v(key) { return ver && ver[key] !== undefined ? String(ver[key]) : ""; }

    title: host ? qsTr("Device Info") : qsTr("Camera Info") + " — " + page.cameraName

    function loadInfo() {
        info = ({});
        Devices.firmware(page.deviceRow, "info", { channel: host ? -1 : page.camera.channel, tag: "devinfo" + channel });
    }
    // Loads only while the Settings page is shown; a camera picked while
    // it's hidden loads when it's shown again.
    property bool loadPending: false
    function loadWhenShown() {
        if (page.visible) { loadPending = false; loadInfo(); } else loadPending = true;
    }
    Connections {
        target: page
        function onVisibleChanged() { if (page.visible && card.loadPending) card.loadWhenShown(); }
    }
    Component.onCompleted: loadWhenShown()
    Connections { target: page; function onDeviceRowChanged() { card.mediumAsked = false; card.loadWhenShown(); } }
    Connections {
        target: Devices
        function onFirmwareDone(row, action, r) {
            if (row === page.deviceRow && action === "info" && r.tag === "devinfo" + card.channel)
                card.info = r;
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== page.deviceRow || command !== "feature:" + (card.host ? "logFileCfg" : "chLogFileCfg"))
                return;
            if (card.enabling && ok)
                gotIt.open();
            else if (!ok)
                card.diagError = card.enabling ? qsTr("Failed to enable") : qsTr("It wouldn't turn off. Try once more.");
            card.enabling = false;
        }
    }

    // ---- the first group ----
    InfoRow {
        label: qsTr("Name")
        value: card.host ? (page.val("GetDevInfo", "DevInfo", "name") || page.hostName) : page.cameraName
    }
    InfoRow {
        label: qsTr("Model")
        value: card.host ? (page.val("GetDevInfo", "DevInfo", "model") || page.host.model || card.v("model"))
                         : (card.v("model") || page.camera.model || "")
    }
    InfoRow { visible: !card.normal && card.v("itemNum").length > 0; label: qsTr("Item No."); value: card.v("itemNum") }
    // CH plus the 1-based channel, two digits, on an NVR.
    InfoRow {
        visible: !card.host
        label: qsTr("Channel")
        value: "CH" + String((page.camera.channel || 0) + 1).padStart(2, "0")
    }
    // A UID, or the NVR's UID switch.
    readonly property bool uidSwitch: host && page.isNvr && p2p !== null && p2p.range && p2p.range.supportEnable === true
    readonly property bool uidVisible: !uidSwitch || (p2p !== null && p2p.enable === true)
    readonly property string uid: info.uid || ""
    ActionRow {
        visible: card.uid.length > 0 || card.uidSwitch
        label: qsTr("UID")
        hint: card.uidVisible ? card.uid : qsTr("Not enabled.")
        button: qsTr("Show")
        onClicked: {
            uidDialog.deviceRow = page.deviceRow;
            uidDialog.uid = card.uid;
            uidDialog.deviceName = card.host ? page.hostName : page.cameraName;
            uidDialog.switchSupported = card.uidSwitch;
            uidDialog.canManage = page.isAdmin;
            uidDialog.p2pEnabled = card.p2p !== null && card.p2p.enable === true;
            uidDialog.open();
        }
    }
    InfoRow { visible: !card.normal; label: qsTr("Device Version"); value: card.v("firmwareVer") }
    InfoRow {
        visible: card.host && page.isNvr
        label: qsTr("Cameras")
        value: page.val("GetDevInfo", "DevInfo", "channelNum") !== undefined
               ? qsTr("%1 of %2 channels in use").arg(page.host.channelCount || 0).arg(page.val("GetDevInfo", "DevInfo", "channelNum"))
               : page.cameraCount()
    }
    InfoRow { visible: card.host; label: qsTr("Address"); value: page.host.addr || "" }

    // ---- Network Information ----------------------------------------------
    readonly property bool simOn: sim !== null
    readonly property string ssid: wifi !== null ? (wifi.ssid || "") : ""
    SettingsSubHeader {
        visible: card.host && !card.normal && (card.ssid.length > 0 || card.link !== null || card.simOn)
        text: qsTr("Network Information")
    }
    // Hidden without an SSID; the signal level from cmd 115.
    InfoRow {
        visible: card.host && !card.normal && card.ssid.length > 0
        label: qsTr("Wi-Fi")
        value: card.ssid + (card.wifiSig !== null && card.wifiSig.isWiredConnect !== true
                            ? "  " + "▂▄▆█".slice(0, card.wifiSig.level || 0) : "")
    }
    InfoRow {
        visible: card.host && !card.normal && card.link !== null
        label: qsTr("IP Address"); value: card.link !== null ? (card.link.ip || "") : ""
    }
    InfoRow {
        visible: card.host && !card.normal && card.link !== null
        label: qsTr("MAC Address"); value: card.link !== null ? (card.link.mac || "") : ""
    }
    InfoRow { visible: card.host && !card.normal && card.simOn; label: qsTr("ICCID"); value: card.simOn ? (card.sim.ICCID || "/") : "" }
    InfoRow { visible: card.host && !card.normal && card.simOn; label: qsTr("IMEI"); value: card.simOn ? (card.sim.IMEI || "/") : "" }

    // ---- System Info ------------------------------------------------------
    SettingsSubHeader { visible: !card.normal && card.ver !== null; text: qsTr("System Info") }
    InfoRow { visible: !card.normal && card.ver !== null; label: qsTr("Build No."); value: card.v("buildDay") }
    InfoRow { visible: !card.normal && card.ver !== null; label: qsTr("Hardware Ver."); value: card.v("hardwareVer") }
    InfoRow { visible: !card.normal && card.ver !== null; label: qsTr("Config Ver."); value: card.v("cfgVer") }
    InfoRow { visible: !card.normal && card.ver !== null; label: qsTr("Firmware Ver."); value: card.v("firmwareVer") }
    InfoRow {
        visible: !card.normal && card.ver !== null && card.ver.range && card.ver.range.aiUpdate === true && card.v("aiVersion").length > 0
        label: qsTr("AI version"); value: card.v("aiVersion")
    }
    InfoRow { visible: !card.normal && card.v("cc3200Ver").length > 0; label: qsTr("Module Ver."); value: card.v("cc3200Ver") }
    InfoRow { visible: !card.normal && card.v("spVer").length > 0; label: qsTr("Module Sp Ver."); value: card.v("spVer") }
    InfoRow { visible: !card.normal && card.ver !== null; label: qsTr("Detail"); value: card.v("detail") }

    // ---- Diagnostics ------------------------------------------------------
    readonly property bool diagShown: logCfg !== null && role === "psd-super"
    readonly property bool diagOn: logCfg !== null && logCfg.enable === true
    readonly property bool noMedium: logCfg !== null && (logCfg.moduleExceptionList || []).indexOf("storageMediaAbnormal") >= 0
    property bool enabling: false
    property string diagError: ""
    property bool mediumAsked: false
    SettingsSubHeader { visible: card.diagShown; text: qsTr("Diagnostics") }
    SwitchRow {
        visible: card.diagShown
        label: qsTr("Diagnostics")
        hint: card.diagError.length > 0 ? card.diagError : qsTr("Keeps a log that helps find out why the device misbehaves.")
        hintIsWarning: card.diagError.length > 0
        checked: card.diagOn
        enabledCtl: !card.enabling
        onCommit: (on) => {
            card.diagError = "";
            if (on) {
                enableTip.open();
            } else {
                card.enabling = false;
                Devices.writeFeature(page.deviceRow, card.host ? "logFileCfg" : "chLogFileCfg", { "enable": false });
            }
        }
    }
    ActionRow {
        visible: card.diagShown && card.diagOn
        label: qsTr("Device Diagnostics")
        hint: card.noMedium ? qsTr("The log wasn't kept because the storage can't be used.")
                            : qsTr("Contains a log of what the device did. No pictures and no sound.")
        hintIsWarning: card.noMedium
        button: qsTr("View")
        onClicked: logsDialog.openFor(page.deviceRow, card.host ? -1 : page.camera.channel,
                                      card.logCfg.fileTypeRange || [])
    }
    // Asked with the switch on and the storage module reporting
    // storageMediaAbnormal, once per visit.
    onNoMediumChanged: if (noMedium && diagOn && diagShown && !mediumAsked) { mediumAsked = true; noMediumDlg.open(); }

    UidDialog { id: uidDialog; onP2pChanged: { page.readFeature(page.deviceRow, "p2p");
            card.loadInfo(); } }
    DeviceLogsDialog { id: logsDialog }
    ConfirmDialog {
        id: enableTip
        title: qsTr("Tip")
        calm: true
        message: qsTr("When on, the device keeps a log for fault finding, which Reolink can receive. The details are in its %1 and %2.")
              .arg("<a href=\"https://reolink.com/us/terms-conditions/?site=brandsite&from=footer\">" + qsTr("Terms & Conditions") + "</a>")
              .arg("<a href=\"https://reolink.com/us/privacy-policy/?site=brandsite&from=footer\">" + qsTr("Privacy Policy") + "</a>")
        confirmLabel: qsTr("Confirm")
        onConfirmed: {
            card.enabling = true;
            Devices.writeFeature(page.deviceRow, card.host ? "logFileCfg" : "chLogFileCfg", { "enable": true });
        }
    }
    ConfirmDialog {
        id: gotIt
        title: qsTr("Tip")
        message: qsTr("Make the problem happen again in the app first, then send the log from here.")
        confirmLabel: qsTr("Got It")
        notice: true
    }
    ConfirmDialog {
        id: noMediumDlg
        title: qsTr("The log wasn't kept because the storage can't be used.")
        calm: true
        confirmLabel: qsTr("Storage Settings")
        onConfirmed: page.go("storage")
    }
}
