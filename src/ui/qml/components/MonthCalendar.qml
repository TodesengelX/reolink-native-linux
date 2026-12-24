import QtQuick
import QtQuick.Layouts
import ReolinkApp

// Compact month calendar. Emits dateSelected(year, month, day) — month is
// 1-based. Days that have recordings can be marked via markedDays.
// It keeps no state of its own: ‹ › only ask for another month
// (monthStepped), so the owner can fetch that month's markers (issue #60).
// selDay is the highlighted day of the month shown; -1 highlights none.
Column {
    id: root
    spacing: 6

    property int year: 2026
    property int month: 7           // 1-based
    property int selDay: 9
    property var markedDays: []      // days (1..31) with recordings → blue dot

    signal dateSelected(int year, int month, int day)
    signal monthStepped(int year, int month)

    // The first day of the week follows the system locale (Monday-first in most
    // of Europe; issue #46), even when another interface language is chosen;
    // the weekday letters follow the language. 0 = Sunday, as getDay().
    readonly property int weekStart: (typeof systemFirstDayOfWeek !== "undefined"
                                      ? systemFirstDayOfWeek : Qt.locale().firstDayOfWeek) % 7
    function daysInMonth(y, m) { return new Date(y, m, 0).getDate(); }
    // Column of the 1st in the grid, counted from weekStart.
    function firstWeekday(y, m) { return (new Date(y, m - 1, 1).getDay() - weekStart + 7) % 7; }

    RowLayout {
        width: parent.width
        Rectangle {
            width: 24; height: 24; radius: 4
            color: prevHover.hovered ? Theme.surfaceAlt : "transparent"
            Text { anchors.centerIn: parent; text: "‹"; color: Theme.text; font.pixelSize: 16 }
            HoverHandler { id: prevHover }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: root.month === 1 ? root.monthStepped(root.year - 1, 12)
                                                    : root.monthStepped(root.year, root.month - 1) }
        }
        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: Qt.locale().standaloneMonthName(root.month - 1) + " " + root.year
            color: Theme.text
            font.pixelSize: 13
            font.bold: true
        }
        Rectangle {
            width: 24; height: 24; radius: 4
            color: nextHover.hovered ? Theme.surfaceAlt : "transparent"
            Text { anchors.centerIn: parent; text: "›"; color: Theme.text; font.pixelSize: 16 }
            HoverHandler { id: nextHover }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: root.month === 12 ? root.monthStepped(root.year + 1, 1)
                                                     : root.monthStepped(root.year, root.month + 1) }
        }
    }

    Grid {
        columns: 7
        spacing: 2
        Repeater {
            model: 7
            Text {
                required property int index
                width: 30; height: 18
                horizontalAlignment: Text.AlignHCenter
                text: Qt.locale().dayName((root.weekStart + index) % 7, Locale.NarrowFormat)
                color: Theme.textMuted
                font.pixelSize: 10
            }
        }
    }

    Grid {
        columns: 7
        spacing: 2
        Repeater {
            model: 42
            Item {
                required property int index
                property int dayNum: index - root.firstWeekday(root.year, root.month) + 1
                property bool valid: dayNum >= 1 && dayNum <= root.daysInMonth(root.year, root.month)
                property bool selected: valid && dayNum === root.selDay
                width: 30; height: 28
                Rectangle {
                    anchors.fill: parent
                    radius: 4
                    visible: parent.valid
                    color: parent.selected ? Theme.accentDim
                         : dayHover.hovered ? Theme.surfaceAlt : "transparent"
                    Text {
                        anchors.centerIn: parent
                        text: parent.parent.valid ? parent.parent.dayNum : ""
                        color: parent.parent.selected ? Theme.text : Theme.textMuted
                        font.pixelSize: 11
                    }
                    Rectangle { // recording marker
                        visible: root.markedDays.indexOf(parent.parent.dayNum) >= 0
                        width: 5; height: 5; radius: 2.5
                        // On the selected (accent) cell an accent dot vanished.
                        color: parent.parent.selected ? Theme.text : Theme.accent
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 2
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    HoverHandler { id: dayHover; enabled: parent.parent.valid }
                    TapHandler {
                        gesturePolicy: TapHandler.ReleaseWithinBounds
                        enabled: parent.parent.valid
                        onTapped: root.dateSelected(root.year, root.month, parent.parent.dayNum)
                    }
                }
            }
        }
    }
}
