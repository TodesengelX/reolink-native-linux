import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import "AiSummary.js" as AS

// ‹ the week ("start – end") or the day ›; › is off at the current week /
// today. The text opens a month calendar to pick a day; in week mode the week
// holding it.
RowLayout {
    id: strip
    property bool weekly: true
    property date value: new Date()   // the week's first day, or the day
    property int dateFormat: 0
    property int firstDay: 0
    signal picked(date d)

    readonly property date current: weekly ? AS.weekStart(new Date(), firstDay) : AS.startOfDay(new Date())
    readonly property bool canNext: value < current

    spacing: 8
    function step(n) { strip.picked(AS.addDays(value, weekly ? 7 * n : n)); }

    Rectangle {
        implicitWidth: 28; implicitHeight: 28; radius: 14
        color: prevHover.hovered ? Theme.surfaceAlt : "transparent"
        Text { anchors.centerIn: parent; text: "‹"; color: Theme.text; font.pixelSize: 18 }
        HoverHandler { id: prevHover }
        TapHandler { onTapped: strip.step(-1) }
    }
    Text {
        Layout.fillWidth: true
        horizontalAlignment: Text.AlignHCenter
        text: strip.weekly ? AS.dateText(strip.value, strip.dateFormat) + "  \u2013  "
                             + AS.dateText(AS.addDays(strip.value, 6), strip.dateFormat)
                           : AS.dateText(strip.value, strip.dateFormat)
        color: Theme.text
        font.pixelSize: 15
        TapHandler { onTapped: calPopup.open() }
        Popup {
            id: calPopup
            y: parent.height + 6
            x: (parent.width - width) / 2
            padding: 12
            background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.radius }
            property int calYear: 2026
            property int calMonth: 1
            onAboutToShow: { calYear = strip.value.getFullYear(); calMonth = strip.value.getMonth() + 1; }
            contentItem: MonthCalendar {
                year: calPopup.calYear
                month: calPopup.calMonth
                selDay: strip.value.getFullYear() === calPopup.calYear && strip.value.getMonth() + 1 === calPopup.calMonth
                        ? strip.value.getDate() : -1
                onMonthStepped: (y, m) => { calPopup.calYear = y; calPopup.calMonth = m; }
                onDateSelected: (y, m, d) => {
                    var day = new Date(y, m - 1, d);
                    if (day > new Date()) return;
                    strip.picked(strip.weekly ? AS.weekStart(day, strip.firstDay) : day);
                    calPopup.close();
                }
            }
        }
    }
    Rectangle {
        implicitWidth: 28; implicitHeight: 28; radius: 14
        opacity: strip.canNext ? 1 : 0.4
        color: nextHover.hovered && strip.canNext ? Theme.surfaceAlt : "transparent"
        Text { anchors.centerIn: parent; text: "›"; color: Theme.text; font.pixelSize: 18 }
        HoverHandler { id: nextHover }
        TapHandler { enabled: strip.canNext; onTapped: strip.step(1) }
    }
}
