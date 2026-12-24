import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "AiSummary.js" as AS

// ("Weekly Insights": the entry when the summary isn't structured): wire 519
// eventLogBrief {logTypeBits 1, the week 00:00:00.. 23:59:59}. The total =
// every *Count of the reply; 0 -> "No data". A donut of the type counts
// ("Alarm" + the total) with the per-type icon + count (md, people, vehicle,
// pet always; the rest only when not 0), "Daily Alarms" bars, then "Device
// Alerts": Hub = deviceStatistics by uid named from the channel list (unnamed
// ones skipped), NVR = "Channel N" rows only when the NVR has
// eventBriefChannelAlarmCount (<logVersion> bit 3).
Item {
    id: page
    required property var dlg
    readonly property string pageTitle: qsTr("Weekly Insights")

    property date weekStart: AS.weekStart(new Date(), dlg.firstDay)
    property string status: "loading"
    property var brief: ({})
    readonly property date current: AS.weekStart(new Date(), dlg.firstDay)

    readonly property var kinds: [
        { tag: "visitorcount", type: "visitor", always: false },
        { tag: "mdcount", type: "md", always: true },
        { tag: "peoplecount", type: "people", always: true },
        { tag: "vehiclecount", type: "vehicle", always: true },
        { tag: "nonmotorvehiclecount", type: "nonMotorVehicle", always: false },
        { tag: "petcount", type: "dogCat", always: true },
        { tag: "packagecount", type: "package", always: false },
        { tag: "crycount", type: "cry", always: false },
        { tag: "intrusioncount", type: "intrusion", always: false },
        { tag: "loiteringcount", type: "loitering", always: false },
        { tag: "legacycount", type: "legacy", always: false },
        { tag: "losscount", type: "loss", always: false },
        { tag: "crosscount", type: "crossline", always: false },
        { tag: "tampercount", type: "tamper", always: false }
    ]
    readonly property var counts: {
        var c = brief.counts || {}, out = {};
        for (var k in c) out[k.toLowerCase()] = Number(c[k]) || 0;
        return out;
    }
    readonly property int total: {
        var n = 0;
        for (var k in counts) n += counts[k];
        return n;
    }
    readonly property var typeList: {
        var out = [];
        for (var i = 0; i < kinds.length; i++) {
            var v = counts[kinds[i].tag] || 0;
            if (kinds[i].always || v !== 0)
                out.push({ value: v, icon: AS.typeIcon(kinds[i].type), name: AS.typeName(kinds[i].type),
                           color: page.typeColors[kinds[i].type] || AS.PIE_COLORS[i % AS.PIE_COLORS.length] });
        }
        return out;
    }
    readonly property var typeColors: AS.TYPE_COLORS
    readonly property int busiestDay: {
        var best = -1, m = 0;
        for (var i = 0; i < dayBars.length; i++)
            if (dayBars[i].y > m) { m = dayBars[i].y; best = i; }
        return best;
    }
    readonly property int todayIndex: {
        var d = Math.round((AS.startOfDay(new Date()) - weekStart) / AS.DAY_MS);
        return d >= 0 && d < 7 ? d : -1;
    }
    readonly property int maxDevice: {
        var m = 0;
        for (var i = 0; i < deviceRows.length; i++) m = Math.max(m, deviceRows[i].count);
        return m;
    }
    readonly property var dayBars: {
        var names = [qsTr("Sun."), qsTr("Mon."), qsTr("Tue."), qsTr("Wed."), qsTr("Thu."), qsTr("Fri."), qsTr("Sat.")];
        var daily = brief.daily || [], out = [];
        for (var n = 0; n < 7; n++)
            out.push({ x: names[(weekStart.getDay() + n) % 7], y: Number(daily[n]) || 0 });
        return out;
    }
    readonly property var deviceRows: {
        var stats = brief.devices || [], out = [];
        if (dlg.host.nvr) {
            if (!dlg.host.eventBriefChannelAlarmCount) return [];
            // The channel's camera name from our device list; "Channel N"
            // when the NVR has no camera there.
            var chNames = {}, chRows = Devices.rowsOfHost(dlg.host.hostId);
            for (var c = 0; c < chRows.length; c++) {
                var info = Devices.cameraInfo(chRows[c]);
                if (info.name) chNames[info.channel] = info.name;
            }
            for (var i = 0; i < stats.length; i++)
                if (stats[i].channel !== 0 || i === 0)
                    out.push({ name: chNames[stats[i].channel] || (qsTr("Channel") + " " + (stats[i].channel + 1)),
                               count: Number(stats[i].eventCount) || 0 });
            // Busiest first.
            out.sort(function (a, b) { return b.count - a.count; });
            for (var j = 0; j < out.length; j++) out[j].rank = out[j].count > 0 ? j : -1;
            return out;
        }
        var names = {}, rows = Devices.rowsOfHost(dlg.host.hostId);
        for (var r = 0; r < rows.length; r++) {
            var ci = Devices.cameraInfo(rows[r]);
            if (ci.uid) names[ci.uid] = ci.name;
        }
        for (var k = 0; k < stats.length; k++) {
            var uid = stats[k].uid || "";
            if (uid !== "" && names[uid])
                out.push({ rank: k, name: names[uid], count: Number(stats[k].eventCount) || 0 });
        }
        // Reply order, ranked by the reply index (skipped uids still count; a
        // medal for the first three).
        return out;
    }
    // Our own "Most active" stat: the named row with the most alarms (the
    // Hub list above is in reply order, not sorted).
    readonly property var mostActive: {
        var best = null;
        for (var i = 0; i < deviceRows.length; i++)
            if (!best || deviceRows[i].count > best.count) best = deviceRows[i];
        return best;
    }

    // One brief request at a time: the reply carries no week, so a week
    // picked while one is loading is asked for when that reply lands (and
    // the reply dropped). The request in flight is kept on the dialog
    // (dlg.briefPending {row, weekStartMs, at}), which outlives this page,
    // so a reply to a page closed meanwhile isn't taken for this one's.
    readonly property int briefTimeoutMs: 20000
    function load() {
        status = "loading";
        var p = dlg.briefPending;
        if (p && p.row === dlg.row && Date.now() - p.at < briefTimeoutMs) return; // asked when it lands
        dlg.briefPending = { row: dlg.row, weekStartMs: weekStart.getTime(), at: Date.now() };
        briefTimer.restart();
        Devices.fetchFeature(dlg.row, "eventLogBrief", {
            logTypeBits: 1,
            start: AS.isoDay(weekStart) + " 00:00:00",
            end: AS.isoDay(AS.addDays(weekStart, 6)) + " 23:59:59"
        });
    }
    Component.onCompleted: load()
    // No reply in time: forget the request so the page can ask again.
    Timer {
        id: briefTimer
        interval: page.briefTimeoutMs
        onTriggered: {
            var p = page.dlg.briefPending;
            if (p && p.row === page.dlg.row && Date.now() - p.at >= page.briefTimeoutMs) page.dlg.briefPending = null;
            if (page.status === "loading") page.status = "failed";
        }
    }
    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== page.dlg.row || name !== "eventLogBrief") return;
            var p = page.dlg.briefPending;
            if (!p || p.row !== row) return;
            page.dlg.briefPending = null;
            briefTimer.stop();
            if (p.weekStartMs !== page.weekStart.getTime()) { // another week since
                if (page.status === "loading") page.load();
                return;
            }
            if (!supported) { page.status = "failed"; return; }
            page.brief = value;
            page.status = page.total === 0 ? "empty" : "success";
        }
    }

    // A rounded panel for each section (our own layout).
    component Card: Rectangle {
        default property alias content: inner.data
        property alias title: heading.text
        Layout.fillWidth: true
        implicitHeight: inner.implicitHeight + (heading.text ? heading.height + 14 : 0) + 32
        radius: Theme.cardRadius
        color: Theme.surface
        border.color: Theme.border
        Text {
            id: heading
            visible: text !== ""
            x: 16; y: 14
            color: Theme.text; font.pixelSize: 14; font.bold: true
        }
        ColumnLayout {
            id: inner
            anchors.left: parent.left; anchors.right: parent.right
            anchors.top: heading.text ? heading.bottom : parent.top
            anchors.margins: 16
            anchors.topMargin: heading.text ? 14 : 16
            spacing: 10
        }
    }
    component Stat: Rectangle {
        property string label
        property string value
        property string hint
        property color tint: Theme.accent
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        implicitHeight: 84
        radius: Theme.cardRadius
        color: Theme.surface
        border.color: Theme.border
        Rectangle { width: 4; radius: 2; color: parent.tint
                    anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                    anchors.margins: 12 }
        Column {
            anchors.left: parent.left; anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: 26; anchors.rightMargin: 12
            spacing: 2
            Text { text: label; color: Theme.textMuted; font.pixelSize: 11; font.capitalization: Font.AllUppercase
                   font.letterSpacing: 0.6 }
            Text { width: parent.width; text: value; color: Theme.text; font.pixelSize: 22; font.bold: true
                   elide: Text.ElideRight }
            Text { width: parent.width; text: hint; visible: hint !== ""; color: Theme.textSoft; font.pixelSize: 11
                   elide: Text.ElideRight }
        }
    }

    // Week picker: a pill with the range and round arrow buttons.
    Rectangle {
        id: strip
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: Math.min(parent.width, 380); height: 40
        radius: 20
        color: Theme.surface
        border.color: Theme.border
        RowLayout {
            anchors.fill: parent
            anchors.margins: 4
            Rectangle {
                implicitWidth: 32; implicitHeight: 32; radius: 16
                color: prevHover.hovered ? Theme.surfaceAlt : "transparent"
                Text { anchors.centerIn: parent; text: "‹"; color: Theme.text; font.pixelSize: 20 }
                HoverHandler { id: prevHover; cursorShape: Qt.PointingHandCursor }
                TapHandler { onTapped: { page.weekStart = AS.addDays(page.weekStart, -7); page.load(); } }
            }
            Column {
                Layout.fillWidth: true
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: AS.dateText(page.weekStart, page.dlg.dateFormat) + "  –  " + AS.dateText(AS.addDays(page.weekStart, 6), page.dlg.dateFormat)
                    color: Theme.text; font.pixelSize: 14; font.bold: true
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: page.weekStart.getTime() === page.current.getTime()
                    text: qsTr("This week"); color: Theme.accent; font.pixelSize: 10
                }
            }
            Rectangle {
                readonly property bool can: page.weekStart < page.current
                implicitWidth: 32; implicitHeight: 32; radius: 16
                opacity: can ? 1 : 0.35
                color: nextHover.hovered && can ? Theme.surfaceAlt : "transparent"
                Text { anchors.centerIn: parent; text: "›"; color: Theme.text; font.pixelSize: 20 }
                HoverHandler { id: nextHover; cursorShape: parent.can ? Qt.PointingHandCursor : Qt.ArrowCursor }
                TapHandler { enabled: parent.can; onTapped: { page.weekStart = AS.addDays(page.weekStart, 7); page.load(); } }
            }
        }
    }

    Column {
        anchors.centerIn: parent
        spacing: 10
        visible: page.status !== "success"
        BusyIndicatorRing { anchors.horizontalCenter: parent.horizontalCenter; visible: page.status === "loading" }
        Text { anchors.horizontalCenter: parent.horizontalCenter; visible: page.status === "empty"
               text: qsTr("No data"); color: Theme.textMuted; font.pixelSize: 13 }
        Text { anchors.horizontalCenter: parent.horizontalCenter; visible: page.status === "failed"
               text: qsTr("Failed to load. Click to try again."); color: Theme.textMuted; font.pixelSize: 13 }
        ActionButton { anchors.horizontalCenter: parent.horizontalCenter; visible: page.status === "failed"
                 text: qsTr("Retry"); onClicked: page.load() }
    }

    Flickable {
        id: flick
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: strip.bottom
        anchors.bottom: parent.bottom
        anchors.topMargin: 14
        visible: page.status === "success"
        contentHeight: body.implicitHeight + 8
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { id: vbar }
        ColumnLayout {
            id: body
            width: flick.width - (vbar.visible ? 14 : 0)
            spacing: 14

            // Headline numbers.
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Stat {
                    label: qsTr("Total alarms")
                    value: page.total
                    hint: qsTr("%1 a day on average").arg(Math.round(page.total / Math.max(1, page.todayIndex >= 0 ? page.todayIndex + 1 : 7)))
                    tint: Theme.accent
                }
                Stat {
                    label: qsTr("Busiest day")
                    value: page.busiestDay >= 0 ? page.dayBars[page.busiestDay].x.replace(".", "") + " " + AS.dayMonthText(AS.addDays(page.weekStart, page.busiestDay), page.dlg.dateFormat) : "–"
                    hint: page.busiestDay >= 0 ? qsTr("%1 alarms").arg(page.dayBars[page.busiestDay].y) : ""
                    tint: AS.TYPE_COLORS.md
                }
                Stat {
                    visible: page.deviceRows.length > 0 && page.maxDevice > 0
                    label: qsTr("Most active")
                    value: visible ? page.mostActive.name : ""
                    hint: visible ? qsTr("%1 alarms").arg(page.mostActive.count) : ""
                    tint: AS.TYPE_COLORS.people
                }
            }

            // Type breakdown: donut + named legend with share bars.
            Card {
                title: qsTr("Alarm types")
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 24
                    SummaryPieChart {
                        implicitWidth: 200; implicitHeight: 200
                        slices: page.typeList.filter(function (s) { return s.value > 0; })
                        centerTitle: qsTr("Alarms")
                        centerValue: page.total
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        spacing: 12
                        Repeater {
                            model: page.typeList
                            ColumnLayout {
                                id: typeRow
                                required property var modelData
                                readonly property real share: page.total > 0 ? modelData.value / page.total : 0
                                Layout.fillWidth: true
                                spacing: 5
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Rectangle {
                                        implicitWidth: 26; implicitHeight: 26; radius: 13
                                        color: Qt.alpha(typeRow.modelData.color, 0.18)
                                        border.color: Qt.alpha(typeRow.modelData.color, 0.6)
                                        Text { anchors.centerIn: parent; text: typeRow.modelData.icon; font.pixelSize: 12 }
                                    }
                                    Text { Layout.fillWidth: true; text: typeRow.modelData.name; elide: Text.ElideRight
                                           color: Theme.text; font.pixelSize: 13 }
                                    Text { text: typeRow.modelData.value; color: Theme.text; font.pixelSize: 13; font.bold: true }
                                    Text { Layout.preferredWidth: 40; horizontalAlignment: Text.AlignRight
                                           text: Math.round(typeRow.share * 100) + "%"
                                           color: Theme.textMuted; font.pixelSize: 12 }
                                }
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 34
                                    implicitHeight: 4; radius: 2
                                    color: Theme.surfaceAlt
                                    Rectangle {
                                        height: parent.height; radius: 2
                                        color: typeRow.modelData.color
                                        width: parent.width * typeRow.share
                                        Behavior on width { NumberAnimation { duration: 500; easing.type: Easing.OutCubic } }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Daily bars: rounded, value on top, busiest day lit up.
            Card {
                title: qsTr("Daily Alarms")
                RowLayout {
                    id: bars
                    Layout.fillWidth: true
                    Layout.preferredHeight: 200
                    spacing: 8
                    readonly property int maxY: page.busiestDay >= 0 ? page.dayBars[page.busiestDay].y : 0
                    Repeater {
                        model: page.dayBars
                        Item {
                            id: dayCol
                            required property var modelData
                            required property int index
                            readonly property bool busiest: index === page.busiestDay
                            readonly property bool today: index === page.todayIndex
                            readonly property bool future: page.todayIndex >= 0 && index > page.todayIndex
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Text {
                                id: dayLabel
                                anchors.bottom: parent.bottom
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: dayCol.modelData.x
                                color: dayCol.today ? Theme.accent : Theme.textMuted
                                font.pixelSize: 11; font.bold: dayCol.today
                            }
                            Rectangle {
                                id: track
                                anchors.bottom: dayLabel.top; anchors.bottomMargin: 8
                                anchors.top: parent.top; anchors.topMargin: 18
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: Math.min(44, parent.width * 0.62)
                                radius: 8
                                color: Qt.alpha(Theme.surfaceAlt, dayCol.future ? 0.4 : 1)
                                Rectangle {
                                    anchors.bottom: parent.bottom
                                    width: parent.width
                                    radius: 8
                                    height: bars.maxY > 0 && dayCol.modelData.y > 0
                                            ? Math.max(8, parent.height * dayCol.modelData.y / bars.maxY) : 0
                                    Behavior on height { NumberAnimation { duration: 600; easing.type: Easing.OutCubic } }
                                    gradient: Gradient {
                                        GradientStop { position: 0; color: dayCol.busiest ? AS.BAR_HIGHLIGHT : Theme.accent }
                                        GradientStop { position: 1; color: dayCol.busiest ? Theme.accent : Theme.accentDim }
                                    }
                                }
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: Math.max(0, track.y + track.height
                                               - (bars.maxY > 0 ? Math.max(8, track.height * dayCol.modelData.y / bars.maxY) : 0) - height - 3)
                                visible: dayCol.modelData.y > 0
                                text: dayCol.modelData.y
                                color: dayCol.busiest ? Theme.text : Theme.textSoft
                                font.pixelSize: 11; font.bold: dayCol.busiest
                            }
                        }
                    }
                }
            }

            // Cameras ranked by alarms, with a share bar each.
            Card {
                visible: page.deviceRows.length > 0
                title: qsTr("Device Alerts")
                Repeater {
                    model: page.deviceRows
                    RowLayout {
                        id: devRow
                        required property var modelData
                        readonly property var medal: AS.MEDAL_COLORS
                        Layout.fillWidth: true
                        spacing: 10
                        opacity: modelData.count > 0 ? 1 : 0.5
                        Rectangle {
                            implicitWidth: 24; implicitHeight: 24; radius: 12
                            readonly property bool medalled: devRow.modelData.rank >= 0 && devRow.modelData.rank < 3
                            color: medalled ? Qt.alpha(devRow.medal[devRow.modelData.rank], 0.2) : Theme.surfaceAlt
                            border.color: medalled ? devRow.medal[devRow.modelData.rank] : "transparent"
                            Text { anchors.centerIn: parent
                                   text: devRow.modelData.rank >= 0 ? devRow.modelData.rank + 1 : "–"
                                   color: parent.medalled ? devRow.medal[devRow.modelData.rank] : Theme.textMuted
                                   font.pixelSize: 11; font.bold: true }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4
                            RowLayout {
                                Layout.fillWidth: true
                                Text { Layout.fillWidth: true; text: devRow.modelData.name; elide: Text.ElideRight
                                       color: Theme.text; font.pixelSize: 13 }
                                Text { text: devRow.modelData.count; color: Theme.text; font.pixelSize: 13; font.bold: true }
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 6; radius: 3
                                color: Theme.surfaceAlt
                                Rectangle {
                                    height: parent.height; radius: 3
                                    width: page.maxDevice > 0 ? parent.width * devRow.modelData.count / page.maxDevice : 0
                                    Behavior on width { NumberAnimation { duration: 600; easing.type: Easing.OutCubic } }
                                    gradient: Gradient {
                                        orientation: Gradient.Horizontal
                                        GradientStop { position: 0; color: Theme.accentDim }
                                        GradientStop { position: 1; color: Theme.accent }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
