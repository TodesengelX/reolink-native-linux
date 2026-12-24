import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "AiSummary.js" as AS

// AiSummary (the structured summary): Week / Day tabs, the period strip, then
// - week: AlarmTypeSummaryCard + AlarmTrendCard (this week against the
//   previous one).
// - day: AlarmTypeSummaryCard + "People Detected (Grouped by Appearance)"
//   (only with the cross-camera cfg on and a day before today): the first 8
//   clusters, "View All" past that, "No data" when none. States: loading
//   spinner, "Failed to load" + Retry, "No Events" when the period has no
//   types. On the first load of a tab, an empty period whose previous one has
//   types steps back once. A type opens its detail only when it is people
//   (pie of its feature tags) or in week mode (bars over the 7 days).
Item {
    id: main
    required property var dlg
    readonly property string pageTitle: qsTr("Smart Security Summary")

    property bool weekly: true
    property date weekStart: AS.weekStart(new Date(), dlg.firstDay)
    property date day: AS.startOfDay(new Date())
    property var weekData: ({ status: "loading", current: [], previous: [] })
    property var dayData: ({ status: "loading", current: [], previous: [] })
    property bool weekFallbackDone: false
    property bool dayFallbackDone: false
    property int weekSeq: 0
    property int daySeq: 0
    property var people: []
    // The day load: Promise.all of the report and, when says so, the people
    // search; both must succeed.
    property var dayPending: ({})

    readonly property var shown: weekly ? weekData : dayData
    readonly property var rows: AS.summarize(shown.current, function (c) { return Devices.summaryClipLabels(c); })
    readonly property bool peopleWanted: dlg.host.crossEnable === true && day < AS.startOfDay(new Date())

    function report(period, start, seq) {
        Devices.fetchAiSummaryReport(dlg.row, { seq: seq, period: period, start: AS.isoDay(start) + " 00:00:00",
                                                ability: dlg.ability, nvr: dlg.host.nvr === true });
    }
    function loadWeek() {
        weekSeq += 1;
        weekData = { status: "loading", current: [], previous: [] };
        report("week", weekStart, weekSeq);
    }
    function loadDay() {
        daySeq += 1;
        dayData = { status: "loading", current: [], previous: [] };
        people = [];
        var withPeople = peopleWanted;
        dayPending = { seq: daySeq, report: null, people: withPeople ? null : [], failed: false };
        report("day", day, daySeq);
        if (withPeople)
            Devices.fetchAiSummaryPeople(dlg.row, { seq: daySeq, day: AS.isoDay(day), nvr: dlg.host.nvr === true });
    }
    function settleDay() {
        var p = dayPending;
        if (p.failed) {
            dayData = { status: "failed", current: [], previous: [] };
            return;
        }
        if (p.report === null || p.people === null) return;
        people = p.people;
        dlg.fetchPictures(p.people);
        dayData = { status: "success", current: p.report.current, previous: p.report.previous };
        // once, when the first day load succeeds on the day the page opened
        // with.
        if (!dayFallbackDone) {
            dayFallbackDone = true;
            if (dayData.current.length === 0 && dayData.previous.length > 0) pick(AS.addDays(day, -1), false);
        }
    }
    // a pick reloads that tab only (the week and day effects run on their own
    // selections; switching tabs fetches nothing). A pick before the first
    // success ends the fallback for that tab.
    function pick(d, wk) {
        if (wk === undefined) wk = weekly;
        if (wk) { weekFallbackDone = true; weekStart = d; loadWeek(); }
        else { dayFallbackDone = true; day = d; loadDay(); }
    }
    function retry() { if (weekly) loadWeek(); else loadDay(); }
    Component.onCompleted: { loadWeek(); loadDay(); }

    Connections {
        target: Devices
        function onAiSummaryReportLoaded(hostId, r) {
            if (hostId !== main.dlg.host.hostId) return;
            if (r.period === "week") {
                if (r.seq !== main.weekSeq) return;
                main.weekData = { status: r.ok ? "success" : "failed",
                                  current: r.ok ? r.current : [], previous: r.ok ? r.previous : [] };
                if (r.ok && !main.weekFallbackDone) {
                    main.weekFallbackDone = true;
                    if (r.current.length === 0 && r.previous.length > 0) main.pick(AS.addDays(main.weekStart, -7), true);
                }
                return;
            }
            if (r.seq !== main.daySeq) return;
            var p = Object.assign({}, main.dayPending);
            if (r.ok) p.report = r; else p.failed = true;
            main.dayPending = p;
            main.settleDay();
        }
        function onAiSummaryPeopleLoaded(hostId, r) {
            if (hostId !== main.dlg.host.hostId || r.seq !== main.daySeq) return;
            var p = Object.assign({}, main.dayPending);
            if (r.ok) p.people = r.summary; else p.failed = true;
            main.dayPending = p;
            main.settleDay();
        }
    }

    function openType(row) {
        var t = null;
        for (var i = 0; i < shown.current.length; i++) if (shown.current[i].type === row.type) { t = shown.current[i]; break; }
        if (!t) return;
        var pie = row.type === "people", bar = weekly;
        if (!pie && !bar) return;
        dlg.pushPage(typeDetail, {
            barType: bar ? row.type : "",
            bars: bar ? AS.weekBars(t, weekStart, dlg.dateFormat) : [],
            slices: pie ? AS.pieData(row.labels) : [],
            showPie: pie
        });
    }
    Component { id: typeDetail; AiSummaryTypeDetail {} }
    Component { id: peopleAll; PeopleStatisticsAll {} }

    ColumnLayout {
        id: header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: 10
        // Week / Day.
        Row {
            Layout.alignment: Qt.AlignHCenter
            spacing: 4
            Repeater {
                model: [{ w: true, t: qsTr("Week") }, { w: false, t: qsTr("Day") }]
                Rectangle {
                    required property var modelData
                    readonly property bool sel: main.weekly === modelData.w
                    implicitWidth: 96; implicitHeight: 30; radius: 15
                    color: sel ? Theme.accentDim : Theme.surface
                    border.color: sel ? Theme.accent : Theme.border
                    Text { anchors.centerIn: parent; text: parent.modelData.t
                           color: parent.sel ? Theme.text : Theme.textMuted; font.pixelSize: 13 }
                    TapHandler {
                        onTapped: {
                            main.weekly = parent.modelData.w;
                        }
                    }
                }
            }
        }
        PeriodStrip {
            Layout.fillWidth: true
            weekly: main.weekly
            value: main.weekly ? main.weekStart : main.day
            dateFormat: main.dlg.dateFormat
            firstDay: main.dlg.firstDay
            onPicked: (d) => main.pick(d, main.weekly)
        }
    }

    // Overlay states.
    Column {
        anchors.centerIn: parent
        spacing: 10
        visible: main.shown.status !== "success" || main.shown.current.length === 0
        BusyIndicatorRing { anchors.horizontalCenter: parent.horizontalCenter; visible: main.shown.status === "loading" }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: main.shown.status === "success"
            text: qsTr("No Events"); color: Theme.textMuted; font.pixelSize: 13
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: main.shown.status === "failed"
            text: qsTr("Failed to load. Click to try again."); color: Theme.textMuted; font.pixelSize: 13
        }
        ActionButton {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: main.shown.status === "failed"
            text: qsTr("Retry")
            onClicked: main.retry()
        }
    }

    Flickable {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        anchors.topMargin: 12
        visible: main.shown.status === "success" && main.shown.current.length > 0
        contentHeight: body.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        ColumnLayout {
            id: body
            width: parent.width
            spacing: 12
            AlarmTypeSummaryCard {
                Layout.fillWidth: true
                rows: main.rows
                chevronFor: function (r) { return r.type === "people" || main.weekly; }
                onItemPressed: (r) => main.openType(r)
            }
            AlarmTrendCard {
                Layout.fillWidth: true
                visible: main.weekly
                currentWeek: main.weekData.current
                previousWeek: main.weekData.previous
                start: main.weekStart
                dateFormat: main.dlg.dateFormat
            }
            ColumnLayout {
                Layout.fillWidth: true
                visible: !main.weekly && main.peopleWanted
                spacing: 12
                Text { text: qsTr("People Detected (Grouped by Appearance)"); color: Theme.text
                       font.pixelSize: 14; font.bold: true }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: peopleCol.implicitHeight + 24
                    radius: Theme.cardRadius
                    color: Theme.surface
                    border.color: Theme.border
                    ColumnLayout {
                        id: peopleCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 12
                        PeopleGrid {
                            Layout.fillWidth: true
                            visible: main.people.length > 0
                            people: main.people.slice(0, AS.PEOPLE_DASHBOARD_ITEMS) // Slices, sorts
                            images: main.dlg.images
                            failed: main.dlg.imageFailed
                            onPersonPressed: (e) => main.dlg.openPerson(e, AS.isoDay(main.day))
                        }
                        Text {
                            visible: main.people.length > AS.PEOPLE_DASHBOARD_ITEMS
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("View All"); color: Theme.accent; font.pixelSize: 12
                            TapHandler { onTapped: main.dlg.pushPage(peopleAll, { people: main.people, date: AS.isoDay(main.day) }) }
                        }
                        Text {
                            visible: main.people.length === 0
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("No data"); color: Theme.textMuted; font.pixelSize: 12
                        }
                    }
                }
            }
        }
    }
}
