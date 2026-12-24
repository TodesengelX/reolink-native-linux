import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core
import "../../components/TimeText.js" as TimeText

// A DeviceSettingsPage section: `page` and the page's dialogs resolve
// through the page that loads it.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: nvrRecPage
    spacing: 16
    // The page's children, above its modules. Same state as the Storage
    // page's banner: supported (host <storagemode> bit 4) and read, status 0
    // and the id not ignored; Learn more opens the shared dialog (Apply = cmd
    // 828 status 1).
    readonly property var rts: page.feat("recTaskStatus")
    readonly property bool rtsVisible: {
        page.recommendIgnoreRev;
        return page.isAdmin && rts !== null && rts.status !== undefined && !rts.status
            && page.recommendIgnored().indexOf(rts.id) < 0;
    }
    Rectangle {
        readonly property bool fullSpan: true
        visible: page.sectionLoaded && nvrRecPage.rtsVisible
        Layout.fillWidth: true
        implicitHeight: recBannerRow.implicitHeight + 24
        radius: 8
        color: Theme.accentDim
        RowLayout {
            id: recBannerRow
            anchors.fill: parent; anchors.margins: 12
            spacing: 12
            Text { text: "\u24D8"; color: Theme.accent; font.pixelSize: 18 }
            Text { Layout.fillWidth: true; text: qsTr("Optimize Storage"); color: Theme.accent; font.pixelSize: 13; wrapMode: Text.WordWrap }
            Text {
                text: qsTr("Learn more"); color: Theme.accent; font.pixelSize: 13; font.bold: true
                HoverHandler { cursorShape: Qt.PointingHandCursor }
                TapHandler { onTapped: recommendDialog.openFor(nvrRecPage.rts.id) }
            }
        }
    }
    EmptyCard { visible: !page.sectionLoaded; text: qsTr("Loading…") }
    EmptyCard {
        visible: page.sectionLoaded && !nvrRec.visible
        text: qsTr("The NVR didn't send its recording settings. Try again in a moment.")
    }
    // Settings and the channel's own recording follow the switch.
    SettingsCard {
        id: nvrRec
        readonly property var en: page.feat("recordEnable")
        readonly property var cfg: page.feat("nvrRecordCfg")
        readonly property var rg: cfg && cfg.range ? cfg.range : ({})
        readonly property bool on: en === null || en.mainSwitch === true
        readonly property var postTimes: rg.supportPostRecordTime === true
                                         ? (cfg.timeList && cfg.timeList.length > 0 ? cfg.timeList : rg.fallback || []) : []
        readonly property var packTimes: rg.supportPackageTime === true ? rg.packageTimes || [] : []
        readonly property var batTimes: rg.batteryPostRecordTimes || []
        readonly property bool settingsShown: cfg !== null && on
                                              && (postTimes.length > 0 || packTimes.length > 0 || batTimes.length > 0)
        function human(s) { return TimeText.words(s); }
        // value: blank while the stored value is 0/unset, else the value if
        // listed or the first option.
        function pick(v, list) { return !v || list.length === 0 ? "" : String(list.indexOf(v) >= 0 ? v : list[0]); }
        function save(changes) { Devices.writeFeature(page.deviceRow, "nvrRecordCfg", changes); }
        visible: en !== null || settingsShown
        title: qsTr("Record")
        description: qsTr("Records this camera to the hard drive, so you can look back later.")
        SwitchRow { label: qsTr("Record")
            visible: nvrRec.en !== null
            enabledCtl: page.isAdmin; checked: nvrRec.en !== null && nvrRec.en.mainSwitch === true
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "recordEnable", { "mainSwitch": v }) }
        SettingsSubHeader {
            visible: nvrRec.settingsShown && (nvrRec.postTimes.length > 0 || nvrRec.packTimes.length > 0)
            text: nvrRec.batTimes.length > 0 ? qsTr("For Plug-in Cameras") : qsTr("All-CH Quick Settings") }
        EnumRow {
            visible: nvrRec.settingsShown && nvrRec.postTimes.length > 0
            label: qsTr("Post-recording Duration")
            hint: qsTr("How long to keep recording once the movement has stopped.")
            enabledCtl: page.isAdmin
            options: nvrRec.postTimes.map(String)
            labels: nvrRec.postTimes.map(nvrRec.human)
            blankWhenEmpty: true
            value: nvrRec.pick(nvrRec.cfg ? nvrRec.cfg.recordDelayTime : 0, nvrRec.postTimes)
            onCommit: (v) => nvrRec.save({ "recordDelayTime": parseInt(v) }) }
        EnumRow {
            visible: nvrRec.settingsShown && nvrRec.packTimes.length > 0
            label: qsTr("Pack Duration")
            hint: qsTr("A new file starts after this much time.")
            enabledCtl: page.isAdmin
            options: nvrRec.packTimes.map(String)
            labels: nvrRec.packTimes.map(function(t) { return nvrRec.human(60 * t); })
            blankWhenEmpty: true
            value: nvrRec.pick(nvrRec.cfg ? nvrRec.cfg.packageTime : 0, nvrRec.packTimes)
            onCommit: (v) => nvrRec.save({ "packageTime": parseInt(v) }) }
        SettingsSubHeader {
            visible: nvrRec.settingsShown && nvrRec.batTimes.length > 0
            text: qsTr("For Battery Cameras") }
        EnumRow {
            visible: nvrRec.settingsShown && nvrRec.batTimes.length > 0
            label: qsTr("Post-recording Duration")
            hint: qsTr("How long to keep recording once the movement has stopped. A longer time uses more battery.")
            enabledCtl: page.isAdmin
            options: nvrRec.batTimes.map(String)
            labels: nvrRec.batTimes.map(function(t) { return qsTr("%1 Sec").arg(t); })
            blankWhenEmpty: true
            value: nvrRec.pick(nvrRec.cfg ? nvrRec.cfg.batteryRecordTime : 0, nvrRec.batTimes)
            onCommit: (v) => nvrRec.save({ "batteryRecordTime": parseInt(v) }) }
    }
}
