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
    id: timeRoot
    spacing: 16
    // Used whenever the device answers SystemGeneral over Baichuan; the
    // web-interface one only if it doesn't.
    readonly property bool bc: page.host.transport === "baichuan"
                               || !page.featuresLoaded(["systemTime"]) || page.feat("systemTime") !== null
    Item {
        // Its cards go straight into the section's columns (CardMasonry).
        readonly property bool masonryGroup: true
        visible: !timeRoot.bc
        Layout.fillWidth: true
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

    Item {
        // Its cards go straight into the section's columns (CardMasonry).
        readonly property bool masonryGroup: true
        id: bct
        visible: timeRoot.bc
        Layout.fillWidth: true
        readonly property var sg: page.feat("systemTime")
        readonly property var dst: page.feat("dst")
        readonly property var ntp: page.feat("ntp")
        readonly property var nrng: ntp && ntp.range ? ntp.range : ({})
        readonly property bool ntpOn: ntp !== null && ntp.enable === true
        property real readAt: 0
        property real tick: Date.now()
        property string syncState: "" // busy, ok, failed
        property bool synced: false
        onSgChanged: { bct.readAt = Date.now(); bct.checkSynced(); }
        onDstChanged: bct.checkSynced()
        Timer { interval: 1000; repeat: true; running: bct.visible && bct.sg !== null
                onTriggered: bct.tick = Date.now() }

        // What the device can be set to: seconds west of UTC, and places
        // to find it by.
        readonly property var zones: [
            [43200, "(UTC-12:00) Baker Island"],
            [39600, "(UTC-11:00) Pago Pago"],
            [36000, "(UTC-10:00) Honolulu"],
            [32400, "(UTC-09:00) Anchorage"],
            [28800, "(UTC-08:00) Los Angeles, Vancouver"],
            [25200, "(UTC-07:00) Denver, Phoenix"],
            [21600, "(UTC-06:00) Chicago, Mexico City"],
            [18000, "(UTC-05:00) New York, Toronto, Bogotá"],
            [14400, "(UTC-04:00) Halifax, Caracas, La Paz"],
            [12600, "(UTC-03:30) St. John's"],
            [10800, "(UTC-03:00) São Paulo, Buenos Aires"],
            [7200, "(UTC-02:00) South Georgia"],
            [3600, "(UTC-01:00) Azores, Cape Verde"],
            [0, "(UTC+00:00) London, Lisbon, Accra"],
            [-3600, "(UTC+01:00) Berlin, Madrid, Paris, Lagos"],
            [-7200, "(UTC+02:00) Cairo, Helsinki, Kyiv, Johannesburg"],
            [-10800, "(UTC+03:00) Istanbul, Moscow, Riyadh, Nairobi"],
            [-12600, "(UTC+03:30) Tehran"],
            [-14400, "(UTC+04:00) Dubai, Baku, Tbilisi"],
            [-16200, "(UTC+04:30) Kabul"],
            [-18000, "(UTC+05:00) Karachi, Tashkent, Almaty"],
            [-19800, "(UTC+05:30) Delhi, Mumbai, Colombo"],
            [-20700, "(UTC+05:45) Kathmandu"],
            [-21600, "(UTC+06:00) Dhaka, Bishkek"],
            [-23400, "(UTC+06:30) Yangon"],
            [-25200, "(UTC+07:00) Bangkok, Jakarta, Novosibirsk"],
            [-28800, "(UTC+08:00) Shanghai, Singapore, Manila, Perth"],
            [-32400, "(UTC+09:00) Tokyo, Seoul"],
            [-34200, "(UTC+09:30) Adelaide, Darwin"],
            [-36000, "(UTC+10:00) Sydney, Brisbane, Vladivostok"],
            [-39600, "(UTC+11:00) Nouméa, Magadan"],
            [-43200, "(UTC+12:00) Auckland, Suva"],
            [-46800, "(UTC+13:00) Apia, Nukuʻalofa"]]
        function zoneText(v) {
            for (var i = 0; i < zones.length; i++) if (zones[i][0] === v) return zones[i][1];
            for (var j = 0; j < zones.length; j++) if (zones[j][0] === 0) return zones[j][1];
            return zones[0][1];
        }
        function wallMs(t) { return Date.UTC(t.year, t.month - 1, t.day, t.hour, t.minute, t.second); }
        function pad(n) { return String(n).padStart(2, "0"); }
        readonly property string clockText: {
            if (!sg) return "";
            var d = new Date(wallMs(sg) + (tick - readAt));
            var h = d.getUTCHours(), ap = "";
            if (sg.timeFormat === 1) { ap = h < 12 ? " AM" : " PM"; h = h % 12; if (h === 0) h = 12; }
            return (sg.timeFormat === 1 ? String(h) : pad(h)) + ":" + pad(d.getUTCMinutes()) + ":"
                   + pad(d.getUTCSeconds()) + ap;
        }
        readonly property string dateText: {
            if (!sg) return "";
            var d = new Date(wallMs(sg) + (tick - readAt));
            var D = pad(d.getUTCDate()), M = pad(d.getUTCMonth() + 1), Y = String(d.getUTCFullYear());
            var f = String(sg.osdFormat || "DMY");
            return f.indexOf("MDY") === 0 ? M + "/" + D + "/" + Y
                 : f.indexOf("YMD") === 0 ? Y + "/" + M + "/" + D : D + "/" + M + "/" + Y;
        }
        // Two rules are the same if neither is in use or all their parts match.
        function sameDst(a, b) {
            var parts = ["month", "index", "weekday", "hour", "min", "second"];
            function text(rule) {
                if (!rule || !rule.enable) return "";
                return [rule.offset].concat([rule.start, rule.end].map(function(day) {
                    return parts.map(function(p) { return day ? day[p] : ""; });
                })).join();
            }
            return text(a) === text(b);
        }
        // Zone equal, the date / time format equal when the range lists it,
        // and the clocks within 20 s.
        function checkSynced() {
            if (!sg) { synced = false; return; }
            var c = Devices.computerTimeSync(dst || ({}));
            var t = c.time;
            var r = sg.range || ({});
            synced = t.timeZone === sg.timeZone
                     && (r.dateFormat !== true || t.osdFormat === sg.osdFormat)
                     && (r.timeFormat !== true || t.timeFormat === sg.timeFormat)
                     && Math.abs(wallMs(t) - wallMs(sg)) <= 20000
                     && (dst === null || sameDst(dst, c.dst));
        }
        function startSync() {
            syncState = "busy";
            if (dst !== null)
                Devices.writeFeature(page.deviceRow, "dst", Devices.computerTimeSync(dst).dst);
            else
                writeClock();
        }
        function writeClock() {
            var t = Devices.computerTimeSync(dst || ({})).time;
            Devices.writeFeature(page.deviceRow, "systemTime", {
                "timeZone": t.timeZone, "osdFormat": t.osdFormat, "timeFormat": t.timeFormat,
                "year": t.year, "month": t.month, "day": t.day,
                "hour": t.hour, "minute": t.minute, "second": t.second });
        }
        Connections {
            target: Devices
            function onSettingApplied(row, command, ok, error) {
                if (row !== page.deviceRow || bct.syncState !== "busy") return;
                if (command === "feature:dst") {
                    if (ok) bct.writeClock(); else bct.syncState = "failed";
                } else if (command === "feature:systemTime") {
                    bct.syncState = ok ? "ok" : "failed";
                }
            }
        }

        EmptyCard { visible: page.featuresLoaded(["systemTime", "dst", "ntp"]) && bct.sg === null
                    text: qsTr("This device doesn't report its clock.") }
        SettingsCard {
            title: qsTr("Current Time")
            visible: bct.sg !== null
            InfoRow { label: qsTr("Time"); value: bct.clockText }
            InfoRow { label: qsTr("Date"); value: bct.dateText }
            InfoRow { label: qsTr("Time zone"); value: bct.sg ? bct.zoneText(bct.sg.timeZone) : "" }
            ActionRow {
                label: bct.ntpOn ? qsTr("Auto-syncing")
                     : bct.syncState === "failed" ? qsTr("The clock wasn't set. Click to try again.")
                     : bct.syncState === "ok" ? qsTr("Manual sync successful")
                     : bct.synced ? qsTr("Sync with computer Time")
                     : qsTr("Click to sync")
                hint: qsTr("Sets the device's clock, time zone, date and time format and daylight saving rule from this computer.")
                button: bct.syncState === "busy" ? qsTr("Syncing…") : qsTr("Sync")
                enabledCtl: page.isAdmin && !bct.ntpOn && !bct.synced && bct.syncState !== "ok"
                            && bct.syncState !== "busy"
                onClicked: bct.startSync()
            }
        }
        SettingsCard {
            id: dstCard
            title: qsTr("Daylight Saving Time")
            visible: bct.dst !== null
            readonly property var wk: [qsTr("Sunday"), qsTr("Monday"), qsTr("Tuesday"), qsTr("Wednesday"),
                                       qsTr("Thursday"), qsTr("Friday"), qsTr("Saturday")]
            readonly property var nth: ["", qsTr("First"), qsTr("Second"), qsTr("Third"), qsTr("Fourth"), qsTr("Last")]
            function ruleText(e) {
                if (!e) return "";
                return qsTr("%1 %2 of %3, %4:%5").arg(nth[e.index] || "").arg(wk[e.weekday] || "")
                    .arg(Qt.locale().standaloneMonthName(e.month - 1, Locale.LongFormat))
                    .arg(bct.pad(e.hour)).arg(bct.pad(e.min));
            }
            InfoRow { label: qsTr("Daylight saving time"); value: bct.dst && bct.dst.enable ? qsTr("On") : qsTr("Off") }
            InfoRow { visible: bct.dst !== null && bct.dst.enable === true; label: qsTr("Offset")
                      value: !bct.dst ? "" : bct.dst.offset === 1 ? qsTr("1 hour") : qsTr("%1 hours").arg(bct.dst.offset) }
            InfoRow { visible: bct.dst !== null && bct.dst.enable === true; label: qsTr("Starts")
                      value: bct.dst ? dstCard.ruleText(bct.dst.start) : "" }
            InfoRow { visible: bct.dst !== null && bct.dst.enable === true; label: qsTr("Ends")
                      value: bct.dst ? dstCard.ruleText(bct.dst.end) : "" }
        }
        SettingsCard {
            id: ntpCard
            title: qsTr("NTP")
            visible: bct.ntp !== null
            readonly property var servers: bct.nrng.servers || []
            readonly property bool custom: bct.ntp !== null && servers.indexOf(bct.ntp.server) < 0
            function save(change) { Devices.writeFeature(page.deviceRow, "ntp", change); }
            function bad(msg) { page.saveState = "error"; page.saveError = msg; }
            SwitchRow { label: qsTr("Sync with an NTP server")
                hint: qsTr("The device sets its own clock from a time server.")
                enabledCtl: page.isAdmin
                checked: bct.ntpOn
                onCommit: (v) => ntpCard.save({ "enable": v }) }
            EnumRow { label: qsTr("Server Address")
                enabledCtl: page.isAdmin
                options: ntpCard.servers.concat(["Custom"])
                labels: ntpCard.servers.concat([qsTr("Others")])
                value: ntpCard.custom ? "Custom" : (bct.ntp ? bct.ntp.server : "")
                onCommit: (v) => { if (v !== "Custom") ntpCard.save({ "server": v }); } }
            TextRow { label: qsTr("NTP Server")
                visible: ntpCard.custom
                enabledCtl: page.isAdmin
                maxLength: 127
                value: bct.ntp ? bct.ntp.server : ""
                onCommit: (v) => {
                    if (!new RegExp(bct.nrng.serverPattern || ".+").test(v))
                        ntpCard.bad(qsTr("Only Numbers, English letter and %-+@.:/_ are allowed in the input field."));
                    else ntpCard.save({ "server": v });
                } }
            TextRow { label: qsTr("NTP Port")
                enabledCtl: page.isAdmin
                placeholder: "1-65535"
                value: bct.ntp ? String(bct.ntp.port) : ""
                onCommit: (v) => {
                    var n = parseInt(v);
                    if (isNaN(n) || n < bct.nrng.portMin || n > bct.nrng.portMax)
                        ntpCard.bad(qsTr("Number range: %1").arg(bct.nrng.portMin + "-" + bct.nrng.portMax));
                    else ntpCard.save({ "port": n });
                } }
            TextRow { label: qsTr("Sync Interval (min)")
                enabledCtl: page.isAdmin
                placeholder: bct.nrng.intervalMin + "-" + bct.nrng.intervalMax
                value: bct.ntp ? String(bct.ntp.interval) : ""
                onCommit: (v) => {
                    var n = parseInt(v);
                    if (isNaN(n) || n < bct.nrng.intervalMin || n > bct.nrng.intervalMax)
                        ntpCard.bad(qsTr("Number range: %1").arg(bct.nrng.intervalMin + "-" + bct.nrng.intervalMax));
                    else ntpCard.save({ "interval": n });
                } }
        }
    }
}
