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
    id: notif
    // Super/admin, a Home Hub's super only. The desktop Event Notifications
    // card is this computer's.
    readonly property bool devAllowed: !page.isIotLight && notif.roleAllowed
    readonly property bool roleAllowed: page.userRole === "" || page.userRole === "psd-super"
                                        || (page.userRole === "psd-admin" && !page.hostIsHub)
    readonly property bool emailAllowed: page.isIotLight || notif.roleAllowed
    spacing: 16
    readonly property var em: page.feat("email")
    readonly property var ftp: page.feat("ftp")
    readonly property var snap: page.feat("aiSnapTlps")
    // Behind a Home Hub the Motion Track switch is its own setting.
    readonly property var hubSnap: page.hostIsHub ? page.feat("snapTlpsEnable") : null
    readonly property bool snapOn: page.hostIsHub ? hubSnap !== null && hubSnap.enable === true
                                                  : snap !== null && snap.enable === true
    readonly property var frng: ftp && ftp.range ? ftp.range : ({})
    function saveFtp(change) { Devices.writeFeature(page.deviceRow, "ftp", change); }
    function seconds(s) {
        return s < 60 ? qsTr("%1 seconds").arg(s)
             : s === 60 ? qsTr("1 minute") : qsTr("%1 minutes").arg(s / 60);
    }
    readonly property var ftpLabels: ({
        "auto": qsTr("Auto"), "port": qsTr("Active (PORT)"), "pasv": qsTr("Passive (PASV)"),
        "close": qsTr("Off"), "YYYY-MM-DD": qsTr("By day (YYYY-MM-DD)"), "YYYY-MM": qsTr("By month (YYYY-MM)"),
        "video": qsTr("Video"), "image": qsTr("Image"), "video&image": qsTr("Video & Image"),
        "clear": qsTr("Clear"), "fluent": qsTr("Fluent"), "balanced": qsTr("Balanced"),
        "single": qsTr("Overwrite Single File"), "swap": qsTr("Alternately Overwrite Two Files") })
    function ftpLabelList(list) {
        return (list || []).map(function(k) { return notif.ftpLabels[k] || k; });
    }
    readonly property var rng: em && em.range ? em.range : ({})
    readonly property bool anon: em !== null && em.anonymous === true
    readonly property var contentLabels: ({
        "textOnly": qsTr("Text"), "picOnly": qsTr("Picture"), "videoOnly": qsTr("Video"),
        "picAndText": qsTr("Text with Picture"), "videoAndText": qsTr("Text & Video") })
    function save(change) { Devices.writeFeature(page.deviceRow, "email", change); }
    function intervalLabel(s) { return TimeText.words(s); }

    // ---- Email main switch and cameras. The settings then follow it.
    // Without one, a lone camera's settings follow its own email switch. ----
    readonly property var emEn: page.feat("emailEnable")
    readonly property var camEmail: page.camFeat // re-evaluate on change
    function camRows(names) {
        var rows = [], seen = ({});
        for (var n = 0; n < names.length; n++) {
            var map = page.camMap(names[n]);
            for (var r in map) {
                var t = map[r];
                if (!t.supported || seen[r] || !Devices.cameraInfo(parseInt(r)).online)
                    continue;
                seen[r] = true;
                rows.push({ "row": parseInt(r), "value": t.value, "route": names[n] });
            }
        }
        rows.sort(function(a, b) { return Devices.channelOf(a.row) - Devices.channelOf(b.row); });
        return rows;
    }
    readonly property var emRows: { notif.camEmail; return notif.camRows(["emailTask", "mdAlarmEmail", "rfAlarmEmail"]); }
    readonly property var ftpRows: { notif.camEmail; return notif.camRows(["ftpTask"]); }
    function camEmailOn(r) {
        return r.route === "emailTask" ? r.value.enable === true : r.value.email === true;
    }
    readonly property bool emOn: notif.emEn !== null ? notif.emEn.mainSwitch === true
        : page.isNvr || notif.emRows.length === 0 || notif.rowEmailOn(notif.emRows[0])
    // ---- Scene mode on the email / FTP pages. The alarm type selector only,
    // no type radio. A camera whose scene controls the task: its switch shows
    // the scene's value and only explains on change (as Record), the settings
    // follow that value and the schedules give way to the scene rows over
    // sceneAlarmCfg. ----
    function sceneOf(task, row) {
        return page.isNvr && !page.hostIsHub ? undefined : page.sceneTaskOf(task, Devices.channelOf(row));
    }
    function sceneSa(row) {
        var m = page.camMap("sceneAlarm")[row];
        return m && m.supported ? m.value : null;
    }
    // A read sceneAlarm task list arrives here as a QVariantList, which QML
    // hands over as a sequence object, not a JS Array, so Array.isArray says
    // false.
    function isList(x) {
        return x !== undefined && x !== null && typeof x === "object" && typeof x.length === "number";
    }
    function sceneTimer(row, key) {
        var sa = notif.sceneSa(row);
        return sa !== null && notif.isList(sa[key]) && Array.prototype.indexOf.call(sa[key], "timer") >= 0;
    }
    // Timer adds 'timer' to sceneAlarm[task], Alarm removes it; the other
    // tasks go out as read.
    function writeSceneType(row, key, v) {
        var sa = notif.sceneSa(row);
        // Starts from a zeroed struct, so cmd 734 goes out with every task
        // <type>none</type>, wiping all scene alarm types. We deliberately
        // skip that write: no read, no change.
        if (sa === null || !notif.isList(sa[key]))
            return false;
        var l = Array.prototype.slice.call(sa[key]).filter(function(t) { return t !== "timer"; });
        if (v === "timer")
            l.push("timer");
        var w = Object.assign({}, sa);
        w[key] = l;
        Devices.writeFeature(row, "sceneAlarm", w);
        return true;
    }
    function rowEmailOn(r) {
        var sc = notif.sceneOf("email", r.row);
        return sc !== undefined ? sc === true : notif.camEmailOn(r);
    }
    function rowFtpOn(r) {
        var sc = notif.sceneOf("ftp", r.row);
        return sc !== undefined ? sc === true : r.value.enable === true;
    }
    // The interval hides while the scene's email type is Timer (a lone
    // camera's page).
    readonly property bool emSceneTimer: !page.isNvr && notif.emRows.length > 0
        && notif.sceneOf("email", notif.emRows[0].row) !== undefined && notif.sceneTimer(notif.emRows[0].row, "email")
    readonly property string homeKitTip: qsTr("HomeKit doesn't allow this. Take the camera out of Apple's Home app to use it.")
    readonly property bool senderSet: notif.em !== null && (notif.em.userName || "") !== ""
    // Legacy schedule types: timer, pir (the device's pir.ver), md
    // (any channel's md.ver).
    function legacyTypes(feature) {
        var md = false, pir = false, map = page.camMap(feature);
        for (var r in map) {
            var rg = map[r].value && map[r].value.range ? map[r].value.range : ({});
            md = md || rg.md === true;
            pir = pir || rg.pir === true;
        }
        var out = ["timer"];
        if (pir) out.push("pir");
        if (md) out.push("md");
        return out;
    }
    function syncOthers(feature, row, pick) {
        var others = [], map = page.camMap(feature);
        for (var r in map) {
            var t = map[r], rr = parseInt(r);
            if (rr === row || !t.supported)
                continue;
            var ci = Devices.cameraInfo(rr);
            if (ci.capBattery)
                continue;
            others.push({ "row": rr, "channel": ci.channel, "name": ci.name, "online": ci.online,
                          "timeTable": pick(t.value.timeTable || []) });
        }
        others.sort(function(a, b) { return a.channel - b.channel; });
        return others;
    }
    function emailInterval() {
        var s = notif.em ? notif.em.interval : 0;
        return s < 60 ? qsTr("%1 seconds").arg(s) : qsTr("%1 minutes").arg(Math.round(s / 60));
    }
    // Alarm Schedule, and Timer Schedule when the task has a timer entry.
    function openEmailSchedule(row, timer) {
        var v = page.camMap("emailTask")[row].value;
        var legacy = v.scheduleVersion === 1;
        var all = v.timeTable || [];
        var lt = notif.legacyTypes("emailTask");
        var pick = function(tt) {
            if (timer) return tt.filter(function(e) { return e.type === "timer"; });
            if (legacy) return lt.map(function(k) {
                for (var i = 0; i < tt.length; i++) if (tt[i].type === k) return tt[i];
                return { "type": k, "valueTable": "0".repeat(168) };
            });
            return tt.filter(function(e) { return e.type !== "timer"; });
        };
        var nonTimer = all.filter(function(e) { return e.type !== "timer"; });
        var desc = timer ? qsTr("Choose when to get an email at fixed intervals.")
            : (nonTimer.length === 1 && nonTimer[0].type === "pir")
              ? qsTr("Send emails differently at different times.")
              : qsTr("Choose what sends an email, and when.");
        taskSchedule.feature = "emailTask";
        taskSchedule.legacySave = legacy;
        taskSchedule.openFor(row, pick(all), notif.syncOthers("emailTask", row, pick), desc, {
            "legacy": legacy, "legacyTypes": lt,
            "legacyDescriptions": {
                "alarm": qsTr("During the hours you choose, motion sends you an email right away."),
                "timer": qsTr("One email every %1.").arg(notif.emailInterval()) } });
    }
    // It takes "legacy" from the channel's email schedule version.
    function openFtpSchedule(row, timer) {
        var v = page.camMap("ftpTask")[row].value;
        var em = page.camMap("emailTask")[row];
        var legacy = em !== undefined && em.value && em.value.scheduleVersion === 1;
        var lt = notif.legacyTypes("ftpTask");
        var md = lt.indexOf("md") >= 0, pir = lt.indexOf("pir") >= 0;
        var pick = function(tt) {
            var n = tt;
            if (legacy || timer) {
                if (timer) n = n.filter(function(e) { return e.type === "timer"; });
            } else {
                n = n.filter(function(e) { return e.type !== "timer"; });
            }
            if (!timer && n.length === 0)
                n = [{ "type": md ? "md" : pir ? "pir" : "md", "valueTable": "0".repeat(168) }];
            return n;
        };
        taskSchedule.feature = "ftpTask";
        taskSchedule.legacySave = legacy;
        taskSchedule.openFor(row, pick(v.timeTable || []), notif.syncOthers("ftpTask", row, pick),
            timer ? qsTr("Choose when files go to the FTP server. They're sent in packages of the size you set.")
                  : qsTr("During the hours you set, events are sent as clips, pictures or both."), {
            "legacy": legacy, "legacyTypes": lt,
            "legacyDescriptions": qsTr("Choose the days and hours for FTP uploads."),
            "syncDescription": timer ? qsTr("Copy the nonstop recording hours to other cameras.")
                                     : qsTr("Copy this schedule and its detection types to other cameras.") });
    }

    EmptyCard {
        visible: notif.devAllowed && page.features.email !== undefined && notif.em === null
                 && page.features.ftp !== undefined && notif.ftp === null
                 && page.features.buzzerEnable !== undefined && notif.bz === null
                 && notif.bzRows.length === 0
        text: qsTr("This device doesn't offer email alerts, FTP upload or a buzzer.")
    }

    // ---- Event Notifications: the desktop pop-ups for this device's
    // events (the Events page and the tray). Saved on this computer
    // only; the device's phone push settings are left alone.
    property var evn: Events.notifySettings(page.camera.hostId)
    Connections {
        target: Events
        function onNotifySettingsChanged(hostId) {
            if (hostId === page.camera.hostId)
                notif.evn = Events.notifySettings(page.camera.hostId);
        }
    }
    readonly property var evnRows: {
        var rows = Devices.rowsOfHost(page.camera.hostId), out = [];
        for (var i = 0; i < rows.length; i++) {
            var ci = Devices.cameraInfo(rows[i]);
            if (ci.kind !== "stream")
                out.push({ "row": rows[i], "channel": ci.channel, "name": ci.name, "online": ci.online });
        }
        out.sort(function(a, b) { return a.channel - b.channel; });
        return out;
    }
    function evnCam(ch) { return (notif.evn.cameras || {})[String(ch)] || {}; }
    function evnTable(ch) { return notif.evnCam(ch).timeTable || Events.defaultNotifyTable(); }
    function saveEvn(change, ch) {
        var cfg = Events.notifySettings(page.camera.hostId);
        if (ch === undefined) {
            for (var k in change) cfg[k] = change[k];
        } else {
            var cams = cfg.cameras || {};
            var c = cams[String(ch)] || {};
            for (var j in change) c[j] = change[j];
            cams[String(ch)] = c;
            cfg.cameras = cams;
        }
        Events.setNotifySettings(page.camera.hostId, cfg);
    }
    function openEvnSchedule(r) {
        var others = notif.evnRows.filter(function(o) { return o.row !== r.row; }).map(function(o) {
            // Saved locally, so offline cameras can be synced too.
            return { "row": o.row, "channel": o.channel, "name": o.name, "online": true,
                     "timeTable": notif.evnTable(o.channel) };
        });
        notifySchedule.openFor(r.row, notif.evnTable(r.channel), others,
            qsTr("Choose the detection types and hours that show a desktop notification."),
            { "syncDescription": qsTr("Sync this notification schedule to other cameras.") });
    }
    SettingsCard {
        title: qsTr("Event Notifications")
        description: qsTr("Desktop notifications for this device's events. Saved on this computer only; notifications on your phone aren't changed.")
        collapsible: true
        stateKey: "notifications/desktop"
        summary: notif.evn.enabled === true ? qsTr("On") : qsTr("Off")
        SwitchRow { label: qsTr("Event Notifications")
            hint: qsTr("Show a desktop notification when one of this device's cameras detects an event. Events are always listed on the Events page.")
            checked: notif.evn.enabled === true
            onCommit: (v) => notif.saveEvn({ "enabled": v }) }
        EnumRow { label: qsTr("Notification Interval")
            visible: notif.evn.enabled === true
            hint: qsTr("The shortest time between two notifications from the same camera.")
            options: Events.notifyIntervals().map(function(s) { return String(s); })
            labels: Events.notifyIntervals().map(function(s) { return s === 0 ? qsTr("No limit") : notif.seconds(s); })
            value: String(notif.evn.interval || 0)
            onCommit: (v) => notif.saveEvn({ "interval": parseInt(v) }) }
        ActionRow { label: qsTr("Test Event Notifications"); button: qsTr("Test")
            visible: notif.evn.enabled === true
            hint: qsTr("Shows a sample desktop notification so you can check that notifications appear.")
            onClicked: Events.testNotification(page.camera.hostName || page.camera.name) }
        InfoRow { visible: notif.evn.enabled === true && !Events.popupsEnabled
            label: qsTr("Pop-ups are off")
            value: qsTr("Turn on pop-ups on the Events page to see these notifications.") }
        ColumnLayout {
            visible: notif.evn.enabled === true && notif.evnRows.length > 0
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("Channel") }
            Repeater {
                model: notif.evnRows
                ColumnLayout {
                    id: evnRow
                    required property var modelData
                    readonly property bool on: notif.evnCam(modelData.channel).enabled !== false
                    Layout.fillWidth: true
                    spacing: 0
                    SwitchRow { label: evnRow.modelData.name
                        checked: evnRow.on
                        onCommit: (v) => notif.saveEvn({ "enabled": v }, evnRow.modelData.channel) }
                    ActionRow { visible: evnRow.on
                        label: qsTr("Schedule"); button: qsTr("Edit")
                        onClicked: notif.openEvnSchedule(evnRow.modelData) }
                }
            }
        }
    }
    SettingsCard {
        visible: notif.emailAllowed && (notif.emEn !== null || (notif.em !== null && notif.emOn))
        title: qsTr("Email Alerts")
        collapsible: true
        stateKey: "notifications/email"
        summary: notif.emEn === null ? "" : notif.emEn.mainSwitch === true ? qsTr("On") : qsTr("Off")
        ColumnLayout {
            visible: notif.emEn !== null
            Layout.fillWidth: true
            spacing: 0
            SwitchRow { label: qsTr("Email Alerts"); enabledCtl: page.isAdmin
                checked: notif.emEn !== null && notif.emEn.mainSwitch === true
                onCommit: (v) => Devices.writeFeature(page.deviceRow, "emailEnable", { "mainSwitch": v }) }
            InfoRow { visible: notif.emOn && notif.em !== null && !notif.senderSet
                label: qsTr("Sender")
                value: qsTr("Not set yet. Fill in the sender below to receive email alerts.") }
        }
        ColumnLayout {
            visible: notif.em !== null && notif.emOn
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("Sender Server Settings")
                hint: qsTr("The account the device sends its email alerts from.") }
            TextRow { label: qsTr("Sender address"); enabledCtl: page.isAdmin; maskedReplace: true
                value: notif.em ? notif.em.userName : ""
                maxLength: notif.em ? notif.em.senderMaxLen : 127
                onCommit: (v) => notif.save({ "userName": v }) }
            SwitchRow { label: qsTr("Anonymous"); visible: notif.rng.anonymous === true
                enabledCtl: page.isAdmin; checked: notif.anon
                onCommit: (v) => notif.save(v ? { "anonymous": true, "password": "", "loginUser": "" }
                                              : { "anonymous": false }) }
            TextRow { label: qsTr("Login name"); visible: notif.rng.userName === true && !notif.anon
                hint: qsTr("Only when the server's login differs from the sender address.")
                placeholder: qsTr("Optional"); enabledCtl: page.isAdmin
                value: notif.em ? notif.em.loginUser : ""
                maxLength: notif.em ? notif.em.loginUserMaxLen : 127
                onCommit: (v) => notif.save({ "loginUser": v }) }
            TextRow { label: qsTr("Password"); visible: !notif.anon; secret: true
                enabledCtl: page.isAdmin
                value: notif.em ? notif.em.password : ""
                maxLength: notif.em ? notif.em.pwdMaxLen : 127
                onCommit: (v) => notif.save({ "password": v }) }
            TextRow { label: qsTr("Sender name"); visible: notif.rng.nickName === true
                enabledCtl: page.isAdmin; maxLength: 127
                value: notif.em ? notif.em.sendNickname : ""
                onCommit: (v) => notif.save({ "sendNickname": v }) }
            TextRow { label: qsTr("SMTP server"); placeholder: "smtp.example.com"
                enabledCtl: page.isAdmin; maxLength: 255
                value: notif.em ? notif.em.smtpServer : ""
                onCommit: (v) => { if (v.length > 0) notif.save({ "smtpServer": v }) } }
            TextRow { label: qsTr("Server Port"); enabledCtl: page.isAdmin
                value: notif.em ? String(notif.em.smtpPort) : ""
                onCommit: (v) => { var n = parseInt(v); if (n >= 1 && n <= 65535) notif.save({ "smtpPort": n }) } }
            SwitchRow { label: qsTr("SSL or TLS"); enabledCtl: page.isAdmin
                checked: notif.em !== null && notif.em.ssl === true
                onCommit: (v) => notif.save({ "ssl": v }) }
        }
        ColumnLayout {
            visible: notif.em !== null && notif.emOn
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("Recipient(s)") }
            Repeater {
                model: 3
                TextRow { required property int index
                    label: qsTr("Recipient %1").arg(index + 1); enabledCtl: page.isAdmin; maxLength: 127
                    maskedReplace: true
                    value: notif.em ? notif.em["address" + (index + 1)] : ""
                    onCommit: (v) => { var c = {}; c["address" + (index + 1)] = v; notif.save(c); } }
            }
        }
        ColumnLayout {
            visible: notif.em !== null && notif.emOn
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("Email Settings") }
            EnumRow { label: qsTr("Email Content"); visible: notif.em !== null && notif.em.contents.length > 1
                enabledCtl: page.isAdmin
                options: notif.em ? notif.em.contents : []
                labels: notif.em ? notif.em.contents.map(function(c) { return notif.contentLabels[c] || c; }) : []
                value: notif.em ? notif.em.content : ""
                onCommit: (v) => notif.save({ "content": v }) }
            // A camera's Motion Track, offered when the content carries a
            // picture and a sender is set; Motion Timestamp only while it is
            // on.
            SwitchRow { label: qsTr("Motion Track")
                visible: notif.snap !== null && notif.senderSet && notif.em !== null
                         && (notif.em.content || "").indexOf("pic") >= 0
                hint: qsTr("The email also shows the path the target took.")
                      + (page.hostIsHub ? " " + qsTr("For %1.").arg(page.cameraName) : "")
                enabledCtl: page.isAdmin
                checked: notif.snapOn
                onCommit: (v) => Devices.writeFeature(page.deviceRow, page.hostIsHub ? "snapTlpsEnable" : "aiSnapTlps",
                                                      { "enable": v }) }
            SwitchRow { label: qsTr("Motion Timestamp")
                visible: notif.snap !== null && notif.snapOn && notif.senderSet && notif.em !== null
                         && (notif.em.content || "").indexOf("pic") >= 0
                hint: qsTr("Show when the target was at each spot.")
                enabledCtl: page.isAdmin
                checked: notif.snap !== null && notif.snap.osdEnable === true
                onCommit: (v) => Devices.writeFeature(page.deviceRow, "aiSnapTlps", { "osdEnable": v }) }
            EnumRow { label: qsTr("Email Interval"); visible: notif.rng.interval === true && !notif.emSceneTimer
                hint: qsTr("After an email, how long to wait before the next one.")
                enabledCtl: page.isAdmin
                options: (notif.rng.intervals || []).map(function(s) { return String(s); })
                labels: (notif.rng.intervals || []).map(function(s) { return notif.intervalLabel(s); })
                value: notif.em ? String(notif.em.interval) : ""
                onCommit: (v) => notif.save({ "interval": parseInt(v) }) }
            // An NVR that takes battery cameras notes they keep a fixed
            // interval.
            ActionRow { visible: page.isNvr && notif.rng.batteryDevice === true
                label: qsTr("Battery cameras"); button: qsTr("Learn more...")
                hint: qsTr("For plug-in cameras. Battery cameras send pictures at intervals of their own.")
                onClicked: Qt.openUrlExternally("https://support.reolink.com/hc/en-us/articles/32448262227481-Push-Email-and-FTP-Fixed-Interval-with-Reolink-Battery-powered-Camera-and-Reolink-NVR-Home-Hub/") }
            // The Test action (always offered); it sends the saved settings.
            ActionRow { label: qsTr("Test"); button: qsTr("Test")
                hint: qsTr("Send a test email with the saved settings.")
                enabledCtl: page.isAdmin && notif.senderSet && !page.homeKitPaired
                onClicked: page.runTest("email") }
        }
        ColumnLayout {
            // A camera's row is its own enable switch, always shown.
            visible: notif.em !== null && notif.emOn && (notif.senderSet || !page.isNvr) && notif.emRows.length > 0
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("Channel") }
            Repeater {
                model: notif.emRows
                ColumnLayout {
                    id: emRow
                    required property var modelData
                    readonly property bool sceneCtl: notif.sceneOf("email", modelData.row) !== undefined
                    readonly property bool on: notif.rowEmailOn(modelData)
                    readonly property bool sched: modelData.route === "emailTask" && !sceneCtl
                        && modelData.value.range && modelData.value.range.supportEmailSchedule === true
                        && modelData.value.enable === true
                    readonly property var sa: notif.sceneSa(modelData.row)
                    readonly property bool sceneTimer: notif.sceneTimer(modelData.row, "email")
                    // null-guard sceneAlarmCfg (radio = Alarm, selector value
                    // []), so they show before or without a sceneAlarm read.
                    // (see ftRow.sceneRows.)
                    readonly property bool sceneRows: sceneCtl && on && notif.senderSet
                    // Type radio: hub cameras only.
                    readonly property bool typeRadio: sceneRows && page.hostIsHub && modelData.route === "emailTask"
                        && modelData.value.range && modelData.value.range.supportEmailSchedule === true
                        && modelData.value.scheduleVersion !== 1
                        && (modelData.value.timeTable || []).some(function(e) { return e.type === "timer"; })
                    // the email schedule's types other than timer.
                    readonly property var sceneTypes: (modelData.route === "emailTask" ? (modelData.value.timeTable || []) : [])
                        .map(function(e) { return e.type; }).filter(function(t) { return t !== "timer"; })
                    Layout.fillWidth: true
                    spacing: 0
                    SwitchRow {
                        label: Devices.nameAt(emRow.modelData.row)
                        enabledCtl: page.isAdmin
                        checked: emRow.on
                        onCommit: (v) => {
                            if (emRow.sceneCtl) {
                                page.sceneAlert();
                                return;
                            }
                            Devices.writeFeature(emRow.modelData.row, emRow.modelData.route,
                                                 emRow.modelData.route === "emailTask" ? { "enable": v } : { "email": v });
                        }
                    }
                    // No title row, each option a title and a subtitle.
                    SceneTypeRadioRows {
                        id: emRadio
                        visible: emRow.typeRadio
                        deviceRow: emRow.modelData.row
                        enabledCtl: page.isAdmin
                        options: ["timer", "alarm"]
                        titles: [qsTr("Scheduled Email"), qsTr("Motion Email")]
                        subtitles: [qsTr("You get an email at fixed intervals."),
                                    qsTr("You get an email when something moves.")]
                        value: emRow.sceneTimer ? "timer" : "alarm"
                        onCommit: (v) => emRadio.busy = notif.writeSceneType(emRow.modelData.row, "email", v) }
                    ActionRow {
                        visible: emRow.sceneRows && emRow.sceneTypes.length > 0
                        label: emRow.sceneTimer ? qsTr("Event Types to Record") : qsTr("Detection Type")
                        button: qsTr("Edit…"); enabledCtl: page.isAdmin
                        onClicked: sceneAlarmTypeDialog.openFor(emRow.modelData.row, emRow.sa, emRow.sceneTypes, emRow.sceneTimer, label,
                                                                "email", page.pirOutOfViewOn(emRow.modelData.row)) }
                    ActionRow { visible: emRow.sched
                        label: qsTr("Alarm Schedule"); button: qsTr("Edit"); enabledCtl: page.isAdmin
                        onClicked: notif.openEmailSchedule(emRow.modelData.row, false) }
                    ActionRow {
                        visible: emRow.sched && (emRow.modelData.value.timeTable || []).some(function(e) { return e.type === "timer"; })
                        label: qsTr("Timer Schedule"); button: qsTr("Edit"); enabledCtl: page.isAdmin
                        hint: qsTr("Choose when to get an email at fixed intervals.")
                        onClicked: notif.openEmailSchedule(emRow.modelData.row, true) }
                    // A lone camera only, so always the page.
                    InfoRow { visible: page.homeKitPaired && emRow.on
                        label: qsTr("HomeKit")
                        value: notif.homeKitTip }
                }
            }
        }
    }

    // ---- FTP (cmd 68/69, the "ftp" feature) -------------------------------
    // With the NVR's main switch, the settings follow it; lists each camera's
    // upload switch (FtpTask.enable) with its schedules when on.
    readonly property var ftpEn: page.feat("ftpEnable")
    readonly property bool ftpOn: notif.ftpEn === null || notif.ftpEn.mainSwitch === true
    readonly property bool ftpAddr: notif.ftp !== null && (notif.ftp.server || "") !== ""
    SettingsCard {
        visible: notif.devAllowed && (notif.ftpEn !== null || (notif.ftp !== null && notif.ftpOn))
        title: qsTr("FTP")
        collapsible: true
        stateKey: "notifications/ftp"
        summary: notif.ftpEn !== null && notif.ftpEn.mainSwitch !== true ? qsTr("Off") : notif.ftpAddr ? qsTr("On · %1").arg(notif.ftp.server) : notif.ftpEn !== null ? qsTr("On") : ""
        ColumnLayout {
            visible: notif.ftpEn !== null
            Layout.fillWidth: true
            spacing: 0
            SwitchRow { label: qsTr("FTP Upload"); enabledCtl: page.isAdmin
                checked: notif.ftpEn !== null && notif.ftpEn.mainSwitch === true
                onCommit: (v) => Devices.writeFeature(page.deviceRow, "ftpEnable", { "mainSwitch": v }) }
            InfoRow { visible: notif.ftpOn && notif.ftp !== null && !notif.ftpAddr && !page.homeKitPaired
                label: qsTr("Server")
                value: qsTr("Not set yet. Fill in the FTP server below to upload files.") }
        }
        // The FTP settings and upload options hide on a lone camera paired
        // with HomeKit.
        ColumnLayout {
            visible: notif.ftp !== null && notif.ftpOn && !page.homeKitPaired
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("FTP Settings")
                hint: qsTr("Upload recordings and snapshots to an FTP server.") }
            TextRow { label: qsTr("Server address"); enabledCtl: page.isAdmin; maxLength: 255
                value: notif.ftp ? notif.ftp.server : ""
                onCommit: (v) => notif.saveFtp({ "server": v }) }
            TextRow { label: qsTr("Server Port"); enabledCtl: page.isAdmin
                value: notif.ftp ? String(notif.ftp.port) : ""
                onCommit: (v) => { var n = parseInt(v); if (n >= 1 && n <= 65535) notif.saveFtp({ "port": n }) } }
            SwitchRow { label: qsTr("Anonymous FTP"); enabledCtl: page.isAdmin
                checked: notif.ftp !== null && notif.ftp.anonymous === true
                onCommit: (v) => notif.saveFtp({ "anonymous": v }) }
            TextRow { label: qsTr("User name"); visible: notif.ftp !== null && !notif.ftp.anonymous
                enabledCtl: page.isAdmin; maxLength: notif.ftp ? notif.ftp.userMaxLen : 31
                value: notif.ftp ? notif.ftp.userName : ""
                onCommit: (v) => notif.saveFtp({ "userName": v }) }
            TextRow { label: qsTr("Password"); visible: notif.ftp !== null && !notif.ftp.anonymous; secret: true
                enabledCtl: page.isAdmin; maxLength: notif.ftp ? notif.ftp.pwdMaxLen : 31
                value: notif.ftp ? notif.ftp.password : ""
                onCommit: (v) => notif.saveFtp({ "password": v }) }
            EnumRow { label: qsTr("Transport mode"); visible: notif.ftp !== null && notif.ftp.hasMode === true
                enabledCtl: page.isAdmin
                options: ["auto", "port", "pasv"]; labels: notif.ftpLabelList(options)
                value: notif.ftp ? notif.ftp.transportMode : ""
                onCommit: (v) => notif.saveFtp({ "transportMode": v }) }
            SwitchRow { label: qsTr("FTPS only"); visible: notif.frng.supportFtps === true
                hint: qsTr("Upload only over an encrypted (FTPS) connection.")
                enabledCtl: page.isAdmin; checked: notif.ftp !== null && notif.ftp.onlyFtps === true
                onCommit: (v) => notif.saveFtp({ "onlyFtps": v }) }
            TextRow { label: qsTr("Remote Directory"); enabledCtl: page.isAdmin; maxLength: 255
                value: notif.ftp ? notif.ftp.remoteDir : ""
                onCommit: (v) => notif.saveFtp({ "remoteDir": v }) }
            EnumRow { label: qsTr("Subfolder Generation Rule"); visible: (notif.frng.subDirFormat || []).length > 0
                enabledCtl: page.isAdmin
                options: notif.frng.subDirFormat || []; labels: notif.ftpLabelList(options)
                value: notif.ftp ? notif.ftp.subDirFormat : ""
                onCommit: (v) => notif.saveFtp({ "subDirFormat": v }) }
        }
        ColumnLayout {
            visible: notif.ftp !== null && notif.ftpOn && notif.ftp.upload !== "" && !page.homeKitPaired
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("Upload options") }
            EnumRow { label: qsTr("File Type"); enabledCtl: page.isAdmin
                options: notif.frng.upload || []; labels: notif.ftpLabelList(options)
                value: notif.ftp ? notif.ftp.upload : ""
                onCommit: (v) => notif.saveFtp({ "upload": v }) }
            EnumRow { label: qsTr("Video resolution")
                visible: notif.ftp !== null && notif.ftp.upload !== "image" && (notif.frng.resolution || []).length > 1
                enabledCtl: page.isAdmin
                options: notif.frng.resolution || []; labels: notif.ftpLabelList(options)
                value: notif.ftp ? notif.ftp.resolution : ""
                onCommit: (v) => notif.saveFtp({ "resolution": v }) }
            EnumRow { label: qsTr("Video interval")
                hint: qsTr("After an upload, how long to wait before the next one.")
                visible: notif.ftp !== null && notif.ftp.upload !== "image" && notif.ftp.intervals !== -1
                enabledCtl: page.isAdmin
                options: notif.ftp ? notif.ftp.videoIntervals.map(function(s) { return String(s); }) : []
                labels: notif.ftp ? notif.ftp.videoIntervals.map(function(s) { return notif.seconds(s); }) : []
                value: notif.ftp ? String(notif.ftp.intervals) : ""
                onCommit: (v) => notif.saveFtp({ "intervals": parseInt(v) }) }
            TextRow { label: qsTr("Max File Size (MB)")
                visible: notif.ftp !== null && notif.ftp.upload !== "image" && notif.ftp.fileLen !== -1
                enabledCtl: page.isAdmin
                value: notif.ftp ? String(notif.ftp.fileLen) : ""
                onCommit: (v) => { var n = parseInt(v); if (n > 0) notif.saveFtp({ "fileLen": n }) } }
            EnumRow { label: qsTr("Video File Overwrite")
                visible: notif.ftp !== null && notif.ftp.upload !== "image" && (notif.frng.overWrite || []).length > 1
                enabledCtl: page.isAdmin
                options: notif.frng.overWrite || []; labels: notif.ftpLabelList(options)
                value: notif.ftp ? notif.ftp.overWrite : ""
                onCommit: (v) => notif.saveFtp({ "overWrite": v }) }
            EnumRow { label: qsTr("Image interval")
                visible: notif.ftp !== null && notif.ftp.upload !== "video" && notif.ftp.picIntervals !== -1
                enabledCtl: page.isAdmin
                options: notif.ftp ? notif.ftp.picIntervalList.map(function(s) { return String(s); }) : []
                labels: notif.ftp ? notif.ftp.picIntervalList.map(function(s) { return notif.seconds(s); }) : []
                value: notif.ftp ? String(notif.ftp.picIntervals) : ""
                onCommit: (v) => notif.saveFtp({ "picIntervals": parseInt(v) }) }
            EnumRow { label: qsTr("Image File Overwrite")
                visible: notif.ftp !== null && notif.ftp.upload !== "video" && (notif.frng.picOverWrite || []).length > 1
                enabledCtl: page.isAdmin
                options: notif.frng.picOverWrite || []; labels: notif.ftpLabelList(options)
                value: notif.ftp ? notif.ftp.picOverWrite : ""
                onCommit: (v) => notif.saveFtp({ "picOverWrite": v }) }
        }
        // An NVR offers Test once a server is set (and its main switch is
        // on); a camera also needs the ability's supportTest and its upload
        // switch on.
        ActionRow { label: qsTr("Test"); button: qsTr("Test")
            visible: notif.ftp !== null && notif.ftpOn && notif.ftp.upload !== ""
                     && notif.ftpAddr && (page.isNvr ? notif.ftpOn
                     : notif.frng.supportTest === true && notif.ftpRows.length > 0 && notif.ftpRows[0].value.enable === true)
            hint: qsTr("Upload a test file with the saved settings.")
            enabledCtl: page.isAdmin
            onClicked: page.runTest("ftp") }
        ColumnLayout {
            // A camera's row is its own enable switch, always shown.
            visible: notif.ftp !== null && notif.ftpOn && (notif.ftpAddr || !page.isNvr) && notif.ftpRows.length > 0
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("Channel") }
            Repeater {
                model: notif.ftpRows
                ColumnLayout {
                    id: ftRow
                    required property var modelData
                    readonly property bool sceneCtl: notif.sceneOf("ftp", modelData.row) !== undefined
                    readonly property bool on: notif.rowFtpOn(modelData)
                    // Schedules need !h && !V (HomeKit).
                    readonly property bool sched: on && !sceneCtl && !page.homeKitPaired
                    readonly property var sa: notif.sceneSa(modelData.row)
                    readonly property var tt: modelData.value.timeTable || []
                    // M = a timer table, P = an alarm table (not
                    // periodicClip).
                    readonly property var alarmTypes: tt.map(function(e) { return e.type; })
                        .filter(function(t) { return t !== "timer" && t !== "periodicClip"; })
                    readonly property bool hasTimer: tt.some(function(e) { return e.type === "timer"; })
                    // K = Array.isArray(sceneAlarm.ftp), V = HomeKit paired
                    // (page.homeKitPaired).
                    readonly property bool sceneRows: sceneCtl && on && sa !== null && notif.isList(sa.ftp) && !page.homeKitPaired
                    // options filtered by M / P; the value falls back to the
                    // first option.
                    readonly property var typeOpts: (hasTimer ? ["timer"] : []).concat(alarmTypes.length > 0 ? ["alarm"] : [])
                    readonly property string sceneType: {
                        var v = notif.sceneTimer(modelData.row, "ftp") ? "timer" : "alarm";
                        return typeOpts.indexOf(v) >= 0 ? v : typeOpts.length > 0 ? typeOpts[0] : "alarm";
                    }
                    Layout.fillWidth: true
                    spacing: 0
                    // No switch while paired with HomeKit.
                    SwitchRow {
                        visible: !page.homeKitPaired
                        label: Devices.nameAt(ftRow.modelData.row)
                        enabledCtl: page.isAdmin
                        checked: ftRow.on
                        onCommit: (v) => {
                            if (ftRow.sceneCtl) {
                                page.sceneAlert();
                                return;
                            }
                            Devices.writeFeature(ftRow.modelData.row, "ftpTask", { "enable": v });
                        }
                    }
                    SceneTypeRadioRows {
                        id: ftRadio
                        deviceRow: ftRow.modelData.row
                        visible: ftRow.sceneRows && ftRow.typeOpts.length > 0
                        enabledCtl: page.isAdmin
                        options: ftRow.typeOpts
                        titles: ftRow.typeOpts.map(function(o) { return o === "timer" ? qsTr("Scheduled FTP Upload") : qsTr("Motion FTP Upload"); })
                        subtitles: ftRow.typeOpts.map(function(o) {
                            return o === "timer" ? qsTr("Files go to the FTP server at the hours you set.")
                                                 : qsTr("Files go to the FTP server when something moves."); })
                        value: ftRow.sceneType
                        onCommit: (v) => ftRadio.busy = notif.writeSceneType(ftRow.modelData.row, "ftp", v) }
                    ActionRow {
                        visible: ftRow.sceneRows && ftRow.alarmTypes.length > 0
                        label: ftRow.sceneType === "timer" ? qsTr("Event Types to Record") : qsTr("Detection Type")
                        button: qsTr("Edit…"); enabledCtl: page.isAdmin
                        onClicked: sceneAlarmTypeDialog.openFor(ftRow.modelData.row, ftRow.sa, ftRow.alarmTypes, ftRow.sceneType === "timer", label,
                                                                "ftp", page.pirOutOfViewOn(ftRow.modelData.row)) }
                    ActionRow { visible: ftRow.sched
                        label: qsTr("Alarm Schedule"); button: qsTr("Edit"); enabledCtl: page.isAdmin
                        hint: qsTr("During the hours you set, events are sent as clips, pictures or both.")
                        onClicked: notif.openFtpSchedule(ftRow.modelData.row, false) }
                    ActionRow {
                        visible: ftRow.sched
                                 && (ftRow.modelData.value.timeTable || []).some(function(e) { return e.type === "timer"; })
                        label: qsTr("Timer Schedule"); button: qsTr("Edit"); enabledCtl: page.isAdmin
                        hint: qsTr("Choose when files go to the FTP server. They're sent in packages of the size you set.")
                        onClicked: notif.openFtpSchedule(ftRow.modelData.row, true) }
                    InfoRow { visible: page.homeKitPaired && ftRow.on
                        label: qsTr("HomeKit")
                        value: notif.homeKitTip }
                }
            }
        }
    }

    // The NVR's main switch when its <switchCtrl> allows one, then a switch
    // per connected camera. The BuzzerTask enable when the device has a
    // buzzer version, else the motion alarm's buzzer action when the channel
    // supports it. With a main switch, the cameras show only while it is on.
    // An enabled BuzzerTask also has a Schedule.
    readonly property var bz: page.feat("buzzerEnable")
    function openBuzzerSchedule(row) {
        // A hub camera's page has no sync, refuses an empty table with
        // the failed toast and describes the schedule its way.
        if (page.hostIsHub) {
            var tt = page.buzzerTasks[row] && page.buzzerTasks[row].value ? page.buzzerTasks[row].value.timeTable || [] : [];
            if (tt.length === 0) {
                page.toastRequested(qsTr("Operation failed. Please try again."));
                return;
            }
            buzzerSchedule.openFor(row, tt, [], qsTr("Customize detection types & schedule."));
            return;
        }
        var others = [];
        for (var r in page.buzzerTasks) {
            var t = page.buzzerTasks[r], rr = parseInt(r);
            if (rr === row || !t.supported)
                continue;
            var ci = Devices.cameraInfo(rr);
            // Battery channels are never offered for sync.
            if (ci.capBattery)
                continue;
            others.push({ "row": rr, "channel": ci.channel, "name": ci.name, "online": ci.online,
                          "timeTable": t.value.timeTable || [] });
        }
        others.sort(function(a, b) { return a.channel - b.channel; });
        buzzerSchedule.openFor(row, page.buzzerTasks[row].value.timeTable || [], others,
                               qsTr("Choose what sets off the buzzer, and when."));
    }
    readonly property var bzRows: {
        var rows = [], seen = ({});
        var add = function(map, route) {
            for (var r in map) {
                var t = map[r];
                if (!t.supported || seen[r] || !Devices.cameraInfo(parseInt(r)).online)
                    continue;
                seen[r] = true;
                rows.push({ "row": parseInt(r), "value": t.value, "route": route });
            }
        };
        add(page.buzzerTasks, "task");
        add(page.buzzerMd, "md");
        rows.sort(function(a, b) { return Devices.channelOf(a.row) - Devices.channelOf(b.row); });
        return rows;
    }
    // ---- Home Hub Siren / Ring via Home Hub. On a hub the Buzzer card is
    // this page per camera: the camera's buzzer task switch, then while it is
    // on (or the scene's audio task) the hub's ringtones for the channel from
    // deviceAudioCfg music[] (a doorbell's Visitor Ringtone = id, Alarm
    // Ringtone = alarmMusicId) and, with the scene config, the detection-type
    // selector (types = the buzzer schedule's other than timer), else the
    // schedule. Picker: default sounds 0-9, the alarm also "Siren" (-1);
    // custom sounds = the hub's file list with range. supportAudioFileList,
    // empty -> the tip and Go to Settings (the hub's Audio page here). A pick
    // writes deviceAudioCfg with the channel's entry changed and says
    // "Edited." (no entry: the list goes out unchanged, F). A value the list
    // lacks is added as is. Not ported. ----
    readonly property var hubAudio: page.hostIsHub ? page.feat("deviceAudioCfg") : null
    readonly property var hubFiles: page.hostIsHub ? page.feat("hubAudioFileList") : null
    readonly property bool hubLib: notif.hubAudio !== null && notif.hubAudio.range !== undefined
                                   && notif.hubAudio.range.supportAudioFileList === true
    readonly property var toneNames: [qsTr("City Bird"), qsTr("Original Tune"), qsTr("Piano Key"), qsTr("Loop"),
        qsTr("Attraction"), qsTr("Hop Hop"), qsTr("Good Day"), qsTr("Operetta"), qsTr("Moonlight"), qsTr("Way Back Home")]
    function hubMusic(row) {
        var ch = Devices.channelOf(row), list = notif.hubAudio && notif.hubAudio.music ? notif.hubAudio.music : [];
        for (var i = 0; i < list.length; i++)
            if (list[i].channel === ch)
                return list[i];
        return null;
    }
    // -1 = Siren, above 9 the custom file's name, else a tone.
    function hubToneLabel(id) {
        if (id === -1)
            return qsTr("Siren");
        if (id > 9) {
            var f = notif.hubFiles && notif.hubFiles.files ? notif.hubFiles.files : [];
            for (var i = 0; i < f.length; i++)
                if (f[i].id === id)
                    return f[i].fileName;
            return "";
        }
        return notif.toneNames[id] || "";
    }
    function hubToneOptions(alarm, cur) {
        var o = [], l = [];
        if (alarm) { o.push("-1"); l.push(qsTr("Siren")); }
        for (var i = 0; i < 10; i++) { o.push(String(i)); l.push(notif.toneNames[i]); }
        if (notif.hubLib) {
            var f = notif.hubFiles && notif.hubFiles.files ? notif.hubFiles.files : [];
            for (var j = 0; j < f.length; j++) { o.push(String(f[j].id)); l.push(f[j].fileName); }
        }
        // The device's own value even when the list lacks it (-1 = Siren
        // on either row, a gone custom id = "").
        if (o.indexOf(String(cur)) < 0) { o.push(String(cur)); l.push(notif.hubToneLabel(cur)); }
        return { "options": o, "labels": l };
    }
    function writeHubTone(row, alarm, id) {
        var ch = Devices.channelOf(row), list = [];
        var src = notif.hubAudio.music || [];
        for (var i = 0; i < src.length; i++) {
            var m = Object.assign({}, src[i]);
            if (m.channel === ch) {
                if (alarm) m.alarmMusicId = id; else m.id = id;
            }
            list.push(m);
        }
        Devices.writeFeature(page.deviceRow, "deviceAudioCfg", { "music": list });
    }
    Connections {
        target: Devices
        function onSettingApplied(row, command, ok, error) {
            if (command === "feature:deviceAudioCfg" && row === page.deviceRow && notif.hubToneAsked) {
                notif.hubToneAsked = false;
                page.toastRequested(ok ? qsTr("Edited.") : qsTr("Operation failed. Please try again."));
            }
        }
    }
    property bool hubToneAsked: false
    SettingsCard {
        visible: notif.devAllowed && ((notif.bz !== null) || (notif.bzRows.length > 0 && (notif.bz === null || !page.isAdmin || notif.bz.mainSwitch === true)))
        title: page.hostIsHub ? qsTr("%1 Siren").arg(qsTr("Home Hub")) : qsTr("Buzzer")
        description: page.hostIsHub ? qsTr("%1 rings when this camera sees motion.").arg(qsTr("Home Hub"))
                                    : qsTr("Motion on a camera makes the %1 buzz.").arg(qsTr("NVR"))
        collapsible: true
        stateKey: "notifications/buzzer"
        summary: notif.bz === null ? "" : notif.bz.mainSwitch === true ? qsTr("On") : qsTr("Off")
        ColumnLayout {
            visible: notif.bz !== null
            Layout.fillWidth: true
            spacing: 0
            SwitchRow { label: qsTr("Buzzer"); enabledCtl: page.isAdmin
                checked: notif.bz !== null && notif.bz.mainSwitch === true
                onCommit: (v) => Devices.writeFeature(page.deviceRow, "buzzerEnable", { "mainSwitch": v }) }
        }
        ColumnLayout {
            visible: notif.bzRows.length > 0
                     && (notif.bz === null || !page.isAdmin || notif.bz.mainSwitch === true)
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("Channel") }
            Repeater {
                model: notif.bzRows
                ColumnLayout {
                    id: bzRow
                    required property var modelData
                    readonly property bool hub: page.hostIsHub && modelData.route === "task"
                    readonly property var sceneVal: hub ? notif.sceneOf("audio", modelData.row) : undefined
                    // The lock and the selector, even before a task word
                    // reads.
                    readonly property bool sceneCtl: hub && page.sceneConfigActive("audio")
                    readonly property bool taskOn: modelData.route === "task" ? modelData.value.enable === true
                                                                             : modelData.value.audio === true
                    // The scene's value, else the switch's.
                    readonly property bool on: sceneVal !== undefined ? sceneVal === true : taskOn
                    readonly property bool doorbell: Devices.cameraInfo(modelData.row).capDoorbell === true
                    readonly property var music: hub ? notif.hubMusic(modelData.row) : null
                    readonly property var sa: hub ? notif.sceneSa(modelData.row) : null
                    readonly property bool sceneTimer: hub && notif.sceneTimer(modelData.row, "audio")
                    readonly property var sceneTypes: (modelData.value.timeTable || [])
                        .map(function(e) { return e.type; }).filter(function(t) { return t !== "timer"; })
                    Layout.fillWidth: true
                    spacing: 0
                    SwitchRow {
                        label: Devices.nameAt(modelData.row)
                        hint: bzRow.hub ? (bzRow.doorbell ? qsTr("Ring via %1").arg(qsTr("Home Hub"))
                                                          : qsTr("%1 Siren").arg(qsTr("Home Hub"))) : ""
                        enabledCtl: page.isAdmin
                        checked: bzRow.on
                        onCommit: (v) => {
                            if (bzRow.sceneCtl) {
                                page.sceneAlert();
                                return;
                            }
                            if (modelData.route === "task")
                                Devices.writeFeature(modelData.row, "buzzerTask", { "enable": v });
                            else
                                Devices.writeFeature(modelData.row, "mdAlarmAudio", { "audio": v });
                        }
                    }
                    EnumRow {
                        readonly property int cur: bzRow.music && bzRow.music.id !== undefined ? bzRow.music.id : -1
                        readonly property var opts: notif.hubToneOptions(false, cur)
                        visible: bzRow.hub && bzRow.on && bzRow.doorbell && notif.hubAudio !== null
                        label: qsTr("Visitor Ringtone")
                        hint: qsTr("%1 rings when someone presses the doorbell.").arg(qsTr("Home Hub"))
                        enabledCtl: page.isAdmin && notif.hubAudio !== null && notif.hubAudio.music !== undefined
                        options: opts.options
                        labels: opts.labels
                        value: String(cur)
                        onCommit: (v) => { notif.hubToneAsked = true; notif.writeHubTone(bzRow.modelData.row, false, parseInt(v)); }
                    }
                    EnumRow {
                        readonly property int cur: bzRow.music && bzRow.music.alarmMusicId !== undefined ? bzRow.music.alarmMusicId : -1
                        readonly property var opts: notif.hubToneOptions(true, cur)
                        visible: bzRow.hub && bzRow.on && notif.hubAudio !== null
                        label: qsTr("Alarm Ringtone")
                        hint: qsTr("%1 rings when something moves.").arg(qsTr("Home Hub"))
                        enabledCtl: page.isAdmin && notif.hubAudio !== null && notif.hubAudio.music !== undefined
                        options: opts.options
                        labels: opts.labels
                        value: String(cur)
                        onCommit: (v) => { notif.hubToneAsked = true; notif.writeHubTone(bzRow.modelData.row, true, parseInt(v)); }
                    }
                    ActionRow {
                        visible: bzRow.hub && bzRow.on && notif.hubLib && notif.hubFiles !== null
                                 && (notif.hubFiles.files || []).length === 0 && page.shown("hubAudio")
                        label: qsTr("Custom sounds")
                        hint: qsTr("To use your own ringtone, add it under %1 first.").arg(qsTr("Home Hub"))
                        button: qsTr("Go to Settings")
                        onClicked: page.category = "hubAudio"
                    }
                    ActionRow {
                        visible: bzRow.hub && bzRow.on && bzRow.sceneCtl
                        label: bzRow.sceneTimer ? qsTr("Event Types to Record") : qsTr("Detection Type")
                        readonly property int count: bzRow.sa ? (bzRow.sa.audio || []).filter(function(t) { return t !== "timer"; }).length : 0
                        tag: count > 0 ? String(count) : ""
                        button: qsTr("Edit…"); enabledCtl: page.isAdmin
                        onClicked: sceneAlarmTypeDialog.openFor(bzRow.modelData.row, bzRow.sa || ({}), bzRow.sceneTypes, bzRow.sceneTimer, label, "audio")
                    }
                    ActionRow {
                        visible: modelData.route === "task" && bzRow.on && !bzRow.sceneCtl
                        label: qsTr("Schedule")
                        hint: bzRow.hub ? qsTr("Customize detection types & schedule.") : ""
                        button: qsTr("Edit")
                        enabledCtl: page.isAdmin
                        onClicked: notif.openBuzzerSchedule(modelData.row)
                    }
                }
            }
        }
    }

    // ---- Webhook (the General page next to Email / FTP) -------------------
    WebhookCard {
        Layout.fillWidth: true
        visible: notif.devAllowed && (cmdOn || notifyOn)
        cfgF: page.feat("webhook")
        notifyF: page.feat("webhookNotify")
    }
    // A camera behind the NVR / hub with its own webhook settings.
    Repeater {
        model: (page.camera.kind === "nvr" || page.hostIsHub) && notif.devAllowed
               ? (notif.camEmail, notif.camRows(["webhookCh", "webhookNotifyCh"])) : []
        WebhookCard {
            required property var modelData
            Layout.fillWidth: true
            row: modelData.row
            suffix: "Ch"
            cameraName: Devices.nameAt(modelData.row)
            cfgF: { notif.camEmail; var m = page.camMap("webhookCh")[modelData.row]; return m && m.supported ? m.value : null; }
            notifyF: { notif.camEmail; var m = page.camMap("webhookNotifyCh")[modelData.row]; return m && m.supported ? m.value : null; }
        }
    }

    // ---- Tamper Alert (the camera General page,
    // BaichuanFeaturesTamper.cpp). A lone camera's own switch, or one per
    // camera behind the NVR / hub that supports it. ----
    readonly property var tamper: page.camera.kind === "nvr" || page.hostIsHub ? null : page.feat("tamperAlarm")
    readonly property var tamperRows: page.camera.kind === "nvr" || page.hostIsHub
                                      ? (notif.camEmail, notif.camRows(["tamperAlarm"])) : []
    SettingsCard {
        visible: notif.devAllowed && (notif.tamper !== null || notif.tamperRows.length > 0)
        title: qsTr("Tamper Alert")
        description: qsTr("If someone tampers with the doorbell, it records, sounds its siren and notifies you.")
        collapsible: true
        stateKey: "notifications/tamper"
        summary: notif.tamper === null ? "" : notif.tamper.enable === true ? qsTr("On") : qsTr("Off")
        SwitchRow {
            visible: notif.tamper !== null
            label: qsTr("Tamper Alert")
            enabledCtl: page.isAdmin
            checked: notif.tamper !== null && notif.tamper.enable === true
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "tamperAlarm", { "enable": v })
        }
        ColumnLayout {
            visible: notif.tamperRows.length > 0
            Layout.fillWidth: true
            spacing: 0
            SettingsSubHeader { text: qsTr("Channel") }
            Repeater {
                model: notif.tamperRows
                SwitchRow {
                    required property var modelData
                    label: Devices.nameAt(modelData.row)
                    enabledCtl: page.isAdmin
                    checked: modelData.value.enable === true
                    onCommit: (v) => Devices.writeFeature(modelData.row, "tamperAlarm", { "enable": v })
                }
            }
        }
    }
}
