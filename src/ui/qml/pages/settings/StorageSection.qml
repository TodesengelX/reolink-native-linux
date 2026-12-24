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
    id: storage
    spacing: 16
    readonly property bool bc: page.host.transport === "baichuan"
                               || !page.featuresLoaded(["storage"]) || page.feat("storage") !== null
    readonly property var cfg: page.feat("storage")
    readonly property var rng: cfg && cfg.range ? cfg.range : ({})
    // Nothing is read unless ability.storage.ver > 0 and the login is an
    // administrator.
    readonly property var list: page.isAdmin && rng.supported && cfg && cfg.hardDisk ? cfg.hardDisk : []
    readonly property int dtype: rng.deviceType || 0
    readonly property bool isNvrType: dtype === 3 || dtype === 5
    readonly property bool isHub: dtype === 13
    readonly property bool isBase: dtype === 8
    readonly property bool isIpc: [3, 5, 13].indexOf(dtype) < 0
    readonly property bool isBell: dtype === 10
    readonly property var types: rng.storageType || []
    readonly property bool hasSd: types.indexOf("sdCard") >= 0      // E
    readonly property bool hasHdd: types.indexOf("hardDisk") >= 0   // F
    readonly property bool sdAndHddNvr: isNvrType && hasSd && hasHdd
    readonly property bool isHubPro: isHub && rng.supportHomehub === true
    readonly property bool isHub3: isHub && String(page.host.model || "").trim().toLowerCase() === "reolink home hub mini"
    // le / ce: both kinds present, and on a Home Hub Pro or an
    // SD-and-HDD NVR the SD card is shown greyed out.
    readonly property bool bothKinds: list.some(function(d) { return d.storageType === "sdCard"; })
                                      && list.some(function(d) { return d.storageType === "hardDisk"; })
    readonly property bool sdGreyed: bothKinds && (isHubPro || sdAndHddNvr)
    // A Home Hub (not Pro, not Mini) names its two card slots.
    function slotName(disk) {
        if (!isHub || isHubPro || isHub3) return "";
        return disk.index === 0 ? qsTr("Upper Card Slot") : qsTr("Lower Card Slot");
    }
    // {support, status, id, ignored, visible}.
    readonly property var rts: page.feat("recTaskStatus")
    readonly property bool rtsSupport: page.isAdmin && rts !== null && rts.status !== undefined
    readonly property bool rtsIgnored: { page.recommendIgnoreRev; return rtsSupport && page.recommendIgnored().indexOf(rts.id) >= 0; }
    readonly property bool rtsVisible: rtsSupport && !rts.status && !rtsIgnored
    // de: the Home Hub's eject, for the super admin with disks.
    readonly property bool canEject: isHub && role === "psd-super" && list.length > 0
    // V: ability channelAbility[0].timelapse.ver > 0, or a Home Hub. The
    // login's userLevel admin -> psd-super when it's the "admin" account,
    // else psd-admin; psd-super when the user list can't be read.
    readonly property string role: page.userRole
    // On an NVR the super admin only.
    readonly property bool canFormat: isNvrType ? role === "psd-super" : (role === "psd-super" || role === "psd-admin")
    function bytesToGB(b) { return b === 0 ? "0" : (b / 1073741824).toFixed(2); }
    // The type the page shows and formats as.
    function shownType(t) {
        if (hasSd && !hasHdd) return "sdCard";
        if (t === "unknown") return (isIpc || isBell) ? "sdCard" : "hardDisk";
        return t === "sdCard" ? "sdCard" : "hardDisk";
    }
    function typeName(t) { return shownType(t) === "sdCard" ? qsTr("microSD Card") : qsTr("HDD"); }
    function notFormattedText(t) {
        if (!canFormat)
            return qsTr("The SD card must be formatted first. Only the device's owner can do that.");
        return t === "sdCard" ? qsTr("Format your microSD card first, then you can use it.")
                              : qsTr("Format your %1 first, then you can use it.").arg(qsTr("HDD"));
    }
    function formatText(t, hasAi) {
        if (isHub || isBase)
            return qsTr("%1 erases every recording. Go ahead?").arg(qsTr("Home Hub"));
        if (isNvrType)
            return hasAi ? (t === "sdCard"
                            ? qsTr("This erases all recordings and AI search data on the microSD card.")
                            : qsTr("This erases all recordings and AI search data on the hard drive."))
                         : qsTr("%1 erases every recording. Go ahead?").arg(qsTr("NVR"));
        if (isIpc)
            return (rng.supportSdCardFormatWithoutReboot || !rng.reboot)
                ? qsTr("%1 erases every recording. Go ahead?").arg(qsTr("Camera"))
                : qsTr("%1 erases every recording, then restarts. Go ahead?").arg(qsTr("Camera"));
        return "";
    }
    function confirmInit(disk) {
        var t = shownType(disk.storageType);
        confirmDialog.notice = false;
        confirmDialog.title = qsTr("Confirm Format");
        confirmDialog.message = formatText(t, disk.hasAIModel === true);
        confirmDialog.detail = "";
        confirmDialog.confirmLabel = qsTr("Confirm");
        confirmDialog.payload = { action: "storageInit", number: disk.number, storageType: t,
                                  key: disk.number + "-" + t };
        confirmDialog.open();
    }

    Rectangle {
        readonly property bool fullSpan: true
        visible: storage.bc && page.sectionLoaded && storage.rtsVisible
        Layout.fillWidth: true
        implicitHeight: bannerRow.implicitHeight + 24
        radius: 8
        color: Theme.accentDim
        RowLayout {
            id: bannerRow
            anchors.fill: parent; anchors.margins: 12
            spacing: 12
            Text { text: "\u24D8"; color: Theme.accent; font.pixelSize: 18 }
            Text { Layout.fillWidth: true; text: qsTr("Optimize Storage"); color: Theme.accent; font.pixelSize: 13; wrapMode: Text.WordWrap }
            Text {
                text: qsTr("Learn more"); color: Theme.accent; font.pixelSize: 13; font.bold: true
                HoverHandler { cursorShape: Qt.PointingHandCursor }
                TapHandler { onTapped: recommendDialog.openFor(storage.rts.id) }
            }
        }
    }
    EmptyCard { visible: storage.bc && !page.sectionLoaded; text: qsTr("Loading…") }
    SettingsCard {
        visible: storage.bc && page.sectionLoaded && storage.list.length === 0
        title: storage.isHub || storage.sdAndHddNvr ? qsTr("Storage medium is abnormal.")
             : storage.hasSd ? qsTr("There is no microSD card in it.") : qsTr("There is no hard disk in it.")
        description: {
            var name = storage.isIpc ? qsTr("Camera") : storage.isHub ? qsTr("Home Hub") : qsTr("NVR");
            if ((storage.isHub && storage.hasHdd) || storage.sdAndHddNvr)
                return qsTr("Turn %1 off, then:\n1. See if the hard drive or microSD card sits properly in its slot.\n2. See if it still works, for example in a computer.").arg(name);
            if (storage.isHub)
                return qsTr("Turn %1 off, then:\n1. See if the microSD card sits properly in its slot.\n2. See if the card still works, for example in a computer.").arg(name);
            if (storage.hasSd)
                return qsTr("This camera has no SD card, so there's nothing to play back. Turn it off and put a card in as shown.");
            return qsTr("%1 has no hard drive, so there's nothing to play back. Turn it off and put one in.").arg(name);
        }
    }
    Repeater {
        model: storage.bc && page.sectionLoaded ? storage.list : []
        SettingsCard {
            id: diskCard
            required property var modelData
            readonly property string shown: storage.shownType(modelData.storageType)
            readonly property bool busy: page.storageBusy[modelData.number + "-" + shown] === true
            readonly property bool greyed: shown === "sdCard" && storage.sdGreyed
            // Without a slot name the card shows the type.
            readonly property string slot: storage.slotName(modelData)
            readonly property bool infoIcon: storage.rtsSupport && !storage.rts.status && storage.rtsIgnored
            title: slot.length > 0 ? slot : storage.typeName(modelData.storageType)
            SettingsItem {
                visible: diskCard.slot.length > 0 || diskCard.infoIcon
                label: diskCard.slot.length > 0 ? storage.typeName(modelData.storageType) : ""
                controlWidth: 300
                // Reopens the dialog once the user ignored the
                // recommendation.
                Text {
                    visible: diskCard.infoIcon
                    text: "\u24D8"; color: Theme.textMuted; font.pixelSize: 16
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    TapHandler { onTapped: recommendDialog.openFor(storage.rts.id) }
                }
            }
            SettingsItem {
                label: modelData.format ? "" : storage.notFormattedText(diskCard.shown)
                hintIsWarning: !modelData.format
                controlWidth: 300
                visible: !modelData.format
            }
            SettingsItem {
                visible: modelData.format === true
                opacity: diskCard.greyed ? 0.5 : 1
                label: qsTr("Storage Space: %1 / %2")
                    .arg(storage.bytesToGB(modelData.capacity - modelData.remainSize) + "GB")
                    .arg(storage.bytesToGB(modelData.capacity) + "GB")
                controlWidth: 300
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 5; radius: 3; color: Theme.surfaceAlt
                    Rectangle {
                        height: parent.height; radius: 3
                        color: diskCard.greyed ? Theme.textMuted : Theme.accent
                        width: parent.width * (modelData.capacity > 0
                            ? Math.max(0, Math.min(1, Number(((modelData.capacity - modelData.remainSize) / modelData.capacity).toFixed(2)))) : 0)
                    }
                }
            }
            ActionRow {
                visible: storage.canFormat
                label: ""
                button: diskCard.busy ? qsTr("Formatting...") : qsTr("Format")
                danger: !diskCard.busy
                enabledCtl: !diskCard.busy
                onClicked: storage.confirmInit(modelData)
            }
        }
    }
    Text {
        readonly property bool fullSpan: true
        visible: storage.bc && page.storageNote.length > 0
        Layout.fillWidth: true
        text: page.storageNote
        color: page.storageNoteError ? Theme.danger : Theme.textMuted
        font.pixelSize: 13
        wrapMode: Text.WordWrap
    }
    // Overwrite Recordings: a switch, and with more than two options the
    // "Keep Recordings For" picker (options other than 0/1 in the device's
    // order, then No Limit).
    SettingsCard {
        id: owCard
        readonly property var rec: page.storageRec
        readonly property int value: rec && rec.overwrite !== undefined ? rec.overwrite : 0
        readonly property var opts: rec && rec.options ? rec.options : []
        readonly property bool withDays: opts.length > 2
        readonly property var keepOpts: {
            var days = [], none = [];
            for (var i = 0; i < opts.length; i++) {
                if (opts[i] === 1) none.push(1);
                else if (opts[i] !== 0) days.push(opts[i]);
            }
            return days.concat(none);
        }
        function label(v) {
            if (v === 0) return qsTr("No overwrite");
            if (v === 1) return qsTr("No Limit");
            var n = Math.abs(v);
            return n === 1 ? qsTr("%1 day").arg(n) : qsTr("%1 days").arg(n);
        }
        function write(v) { Devices.writeBcConfig(page.storageRecRow, 54, 55, { "cycle": v }); }
        visible: storage.bc && page.isAdmin && rec !== null && rec.overwrite !== undefined
        title: qsTr("Overwrite Recordings")
        SwitchRow {
            label: qsTr("Overwrite Recordings")
            hint: owCard.withDays
                ? qsTr("Recordings stay for this long. If the storage fills up earlier, the oldest ones go first.")
                : qsTr("When the storage is full, new recordings replace the oldest.")
            checked: owCard.withDays ? owCard.value !== 0 : owCard.value === 1
            onCommit: (v) => owCard.write(v ? 1 : 0)
        }
        EnumRow {
            visible: owCard.withDays && owCard.value !== 0
            label: qsTr("Keep Recordings For")
            hint: qsTr("Recordings older than this are deleted by themselves.")
            options: owCard.keepOpts.map(function(v) { return String(v); })
            labels: owCard.keepOpts.map(function(v) { return owCard.label(v); })
            value: String(owCard.value)
            onCommit: (v) => owCard.write(parseInt(v))
        }
        // The overwrite help link sits in this card, so it doesn't split
        // the columns with a full-width row.
        OverwriteHelpLink { Layout.leftMargin: 15; Layout.bottomMargin: 4 }
    }
    // Overwrite Time Lapse Files: channelAbility[0] timelapse.ver > 0 or a
    // Home Hub; writes the whole cfg.
    SettingsCard {
        id: tlOwCard
        readonly property var t: page.storageTl
        visible: storage.bc && page.isAdmin && t !== null && t.range !== undefined && t.range.overwriteVisible === true
        title: qsTr("Overwrite Time Lapse Files")
        SwitchRow {
            label: qsTr("Overwrite Time Lapse Files")
            hint: qsTr("When the storage is full, new time lapses replace the oldest.")
            checked: tlOwCard.t !== null && tlOwCard.t.overwrite === true
            onCommit: (v) => Devices.writeFeature(page.storageRecRow, "timeLapse", { "overwrite": v })
        }
    }
    // The overwrite help link: always on the page; inside the Overwrite card
    // when that shows, else on its own row.
    component OverwriteHelpLink: Text {
        Layout.fillWidth: true
        text: qsTr("How overwriting and time lapse work together...")
        color: Theme.accent
        font.pixelSize: 13
        wrapMode: Text.WordWrap
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: Qt.openUrlExternally("https://support.reolink.com/hc/en-us/articles/36452367882905-Introduction-to-Reolink-Overwrite/") }
    }
    OverwriteHelpLink {
        readonly property bool fullSpan: true
        visible: storage.bc && page.sectionLoaded && !owCard.visible
        Layout.leftMargin: 15
    }
    // Export Recordings: ability.recordBackUp with disks.
    SettingsCard {
        visible: storage.bc && page.sectionLoaded && storage.rng.recordBackUp === true && storage.list.length > 0
        title: qsTr("Export Recordings")
        ActionRow {
            label: qsTr("Copy recordings to a USB device plugged into the device.")
            button: qsTr("Export Recordings")
            onClicked: videoExportDialog.openFor(page.deviceRow, String(page.camera.hostId))
        }
    }
    // File Encryption.
    FileEncryptionCard { Layout.fillWidth: true }
    // The Home Hub's eject, cmd 24. The dialog's picture of the hub's button
    // is Reolink art, left out.
    ActionButton {
        readonly property bool fullSpan: true
        visible: storage.bc && page.sectionLoaded && storage.canEject
        Layout.alignment: Qt.AlignHCenter
        text: qsTr("Eject storage medium")
        danger: true
        enabled: !page.storageEjecting
        onClicked: {
            confirmDialog.notice = false;
            confirmDialog.title = qsTr("Eject storage medium");
            confirmDialog.message = qsTr("Eject all cards and drives?\nTo change an SD card, put in the new one and press the button shown.\nTo change a hard drive, turn the device off first.");
            confirmDialog.detail = "";
            confirmDialog.confirmLabel = qsTr("Confirm");
            confirmDialog.payload = { action: "shutdown" };
            confirmDialog.open();
        }
    }

    // ---- Web interface ----
    Item {
        // Its cards go straight into the section's columns (CardMasonry).
        readonly property bool masonryGroup: true
        id: httpStorage
        visible: !storage.bc
        Layout.fillWidth: true
        readonly property var disks: page.val("GetHddInfo","HddInfo") || []
        EmptyCard { visible: httpStorage.disks.length === 0
            text: page.fetched ? qsTr("No drive reported.") : qsTr("Loading…") }
        Repeater {
            model: httpStorage.disks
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
            visible: httpStorage.disks.length > 0
            title: qsTr("Danger zone")
            danger: true
            Repeater {
                model: httpStorage.disks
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
