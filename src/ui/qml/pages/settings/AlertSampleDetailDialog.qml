import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// One sample's image with its target outlined, "n/total", the device and
// time.
// - Unmarked: "Is the highlighted object <type>?" with False Alarm (sent at
//   once) and Real Alert (confirm "Confirm as Real Alert?" with "Do not show
//   again", checked by default, unless that was ticked before). Marked: "This
//   is not <type>" with Edit Feedback (confirm "Mark as Real Alert?", then
//   trueAlarm). Delete confirms "Delete this Sample Event?".
// - After a success the next sample opens: the following one, else (a false
//   alarm outside the Unmarked filter) the same one, else the previous; Real
//   Alert / Delete toast while there are more. With none left it closes; Real
//   Alert / Delete with nothing more to load = "All sample events reviewed"
//   (the library toasts). A failure toasts "Operation failed. Please try
//   again.".
// - Previous / Next (and the arrow keys); Next past the loaded ones loads the
//   library's next page.
// - First sample ever: the tutorial (the three guide texts, Got It).
AppDialog {
    id: dt
    width: Math.min(1000, (Overlay.overlay ? Overlay.overlay.width : 1000) - 60)
    height: Math.min(820, (Overlay.overlay ? Overlay.overlay.height : 820) - 60)
    padding: Theme.spacing
    closePolicy: dt.submitting ? Popup.NoAutoClose : Popup.CloseOnEscape

    property var library: null
    property var ids: []
    property string currentId: ""
    property bool pendingOnly: false
    property int entryCount: 0
    property bool submitting: false
    property string pendingOp: ""
    property string pendingNext: ""
    property string confirmKind: ""      // trueAlarm, modify, delete
    property string pageStatus: "idle"   // idle, loading, error
    property bool closeAllDone: false
    signal closedWith(bool allDone, bool removed)

    Settings {
        id: prefs
        category: "alertTraining"
        property bool sampleTutorialShown: false
        property bool skipTrueAlarmConfirmation: false
    }

    readonly property var samples: dt.library ? dt.library.samples : []
    readonly property var liveIds: {
        var have = {};
        dt.samples.forEach(function (s) { have[s.id] = true; });
        return dt.ids.filter(function (id) { return have[id] === true || id === dt.currentId; });
    }
    readonly property var current: {
        for (var i = 0; i < dt.samples.length; ++i) if (dt.samples[i].id === dt.currentId) return dt.samples[i];
        return null;
    }
    readonly property int idx: dt.liveIds.indexOf(dt.currentId)
    readonly property string prevId: dt.idx > 0 ? dt.liveIds[dt.idx - 1] : ""
    readonly property string nextId: dt.idx >= 0 && dt.idx + 1 < dt.liveIds.length ? dt.liveIds[dt.idx + 1] : ""
    readonly property bool hasMore: dt.library !== null && !dt.library.finished
    readonly property bool marked: dt.current !== null && dt.current.status !== "unmarked"
    readonly property string typeText: dt.current ? dt.library.typeLabel(dt.current.type) : ""
    readonly property string imageUrl: dt.current && dt.library.images[dt.current.path] !== undefined ? dt.library.images[dt.current.path] : ""

    function openAt(id, idList, pendingOnly) {
        dt.ids = idList.slice();
        dt.entryCount = idList.length;
        dt.currentId = id;
        dt.pendingOnly = pendingOnly;
        dt.submitting = false;
        dt.pageStatus = "idle";
        dt.closeAllDone = false;
        dt.open();
        if (!prefs.sampleTutorialShown) {
            prefs.sampleTutorialShown = true;
            tutorial.open();
        }
    }
    function finish(allDone) {
        dt.closeAllDone = allDone;
        dt.close();
    }
    function goNext() {
        if (dt.submitting || dt.pageStatus === "loading") return;
        if (dt.nextId !== "") { dt.currentId = dt.nextId; return; }
        if (dt.hasMore) { dt.pageStatus = "loading"; dt.library.loadMore(); }
    }
    function goPrev() {
        if (!dt.submitting && dt.pageStatus !== "loading" && dt.prevId !== "") dt.currentId = dt.prevId;
    }
    // From the library's page loads.
    function pageLoaded(newIds, more) {
        if (!dt.visible) return;
        var have = {};
        dt.ids.forEach(function (id) { have[id] = true; });
        var add = newIds.filter(function (id) { return !have[id]; });
        dt.ids = dt.ids.concat(add);
        if (dt.pageStatus !== "loading") return;
        if (add.length) { dt.pageStatus = "idle"; dt.currentId = add[0]; }
        else if (more) dt.library.loadMore();
        else dt.pageStatus = "idle";
    }
    function pageFailed() {
        if (dt.visible && dt.pageStatus === "loading") dt.pageStatus = "error";
    }
    function act(op) {
        if (!dt.current || dt.submitting || dt.pageStatus === "loading") return;
        dt.pendingOp = op;
        var keepSame = op === "falseAlarm" && !dt.pendingOnly;
        dt.pendingNext = dt.nextId !== "" ? dt.nextId : (keepSame ? dt.currentId : dt.prevId);
        dt.submitting = true;
        dt.library.submit([dt.currentId], op, "detail");
    }
    // From the library once the batch answered.
    function submitted(op, succeeded, failedCount) {
        dt.submitting = false;
        if (succeeded.indexOf(dt.currentId) < 0) {
            dt.library.toast(qsTr("Operation failed. Please try again."));
            return;
        }
        var more = dt.pendingNext !== "" || dt.hasMore;
        if ((op === "delete" || op === "trueAlarm") && more)
            dt.library.toast(op === "delete" ? qsTr("Deleted.")
                                             : qsTr("Marked as a real alert. It's no longer among the Sample Events."));
        if (dt.pendingNext !== "") dt.currentId = dt.pendingNext;
        else dt.finish((op === "delete" || op === "trueAlarm") && !dt.hasMore);
    }

    // the ids grow with pages loaded here; reload only when the library holds
    // fewer than that.
    onClosed: dt.closedWith(dt.closeAllDone, dt.samples.length !== dt.ids.length)
    onCurrentIdChanged: if (dt.current) dt.library.wantImages([dt.current])

    header: RowLayout {
        spacing: Theme.spacing
        Item { Layout.preferredWidth: Theme.spacing }
        Label {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            text: dt.idx >= 0 ? "%1 / %2".arg(dt.idx + 1).arg(dt.library && dt.library.totalCount !== undefined ? dt.library.totalCount : dt.liveIds.length) : ""
            font.pixelSize: 16
            font.bold: true
            color: Theme.text
        }
        ActionButton {
            Layout.topMargin: Theme.spacing
            flat: true
            enabled: dt.current !== null && !dt.submitting
            text: qsTr("Delete")
            onClicked: { dt.confirmKind = "delete"; confirm.open(); }
        }
        ActionButton {
            Layout.topMargin: Theme.spacing
            Layout.rightMargin: Theme.spacing
            flat: true
            enabled: !dt.submitting
            text: qsTr("Close")
            onClicked: dt.finish(false)
        }
    }

    contentItem: FocusScope {
        focus: true
        Keys.onLeftPressed: dt.goPrev()
        Keys.onRightPressed: dt.goNext()
        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacing
            Text {
                Layout.fillWidth: true
                visible: dt.current !== null
                text: dt.current ? "%1 · %2 · %3".arg(dt.current.deviceName)
                      .arg(String(dt.current.time).slice(0, 19).replace("T", " ").replace(/-/g, "/")).arg(dt.typeText) : ""
                color: Theme.textMuted
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "black"
                radius: 4
                clip: true
                Image {
                    id: big
                    anchors.fill: parent
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    cache: false
                    source: dt.imageUrl !== "" && dt.imageUrl !== "error" ? dt.imageUrl : ""
                }
                Rectangle {
                    readonly property var s: dt.current || {}
                    readonly property real pw: big.paintedWidth
                    readonly property real ph: big.paintedHeight
                    readonly property real ox: (big.width - pw) / 2
                    readonly property real oy: (big.height - ph) / 2
                    readonly property real x0: Math.max(0, Math.min(1, s.x || 0))
                    readonly property real y0: Math.max(0, Math.min(1, s.y || 0))
                    readonly property real x1: Math.max(0, Math.min(1, (s.x || 0) + (s.w || 0)))
                    readonly property real y1: Math.max(0, Math.min(1, (s.y || 0) + (s.h || 0)))
                    visible: big.status === Image.Ready && x1 > x0 && y1 > y0
                    x: ox + x0 * pw
                    y: oy + y0 * ph
                    width: (x1 - x0) * pw
                    height: (y1 - y0) * ph
                    color: "transparent"
                    border.color: "#ffb020"
                    border.width: 2
                }
                BusyIndicator {
                    anchors.centerIn: parent
                    running: dt.current !== null && dt.imageUrl === "" || dt.pageStatus === "loading"
                    visible: running
                }
                Column {
                    anchors.centerIn: parent
                    spacing: Theme.spacing
                    visible: dt.imageUrl === "error" || big.status === Image.Error
                    Text { text: qsTr("Failed to load image."); color: "white" }
                    ActionButton { text: qsTr("Retry"); onClicked: dt.library.retryImage(dt.current) }
                }
                Column {
                    anchors.centerIn: parent
                    spacing: Theme.spacing
                    visible: dt.pageStatus === "error"
                    Text { text: qsTr("Failed to load."); color: "white" }
                    ActionButton { text: qsTr("Retry"); onClicked: { dt.pageStatus = "loading"; dt.library.retry(); } }
                }
            }
            Text {
                Layout.alignment: Qt.AlignHCenter
                visible: dt.current !== null
                text: dt.marked ? qsTr("This is not %1").arg(dt.typeText) : qsTr("Is the highlighted object %1?").arg(dt.typeText)
                color: Theme.text
                font.pixelSize: 15
            }
            RowLayout {
                Layout.alignment: Qt.AlignHCenter
                spacing: Theme.spacing * 2
                readonly property bool off: dt.submitting || dt.current === null || dt.pageStatus === "loading"
                ActionButton {
                    text: qsTr("Previous")
                    visible: dt.prevId !== ""
                    enabled: !parent.off
                    onClicked: dt.goPrev()
                }
                ActionButton {
                    visible: !dt.marked
                    text: qsTr("False Alarm")
                    enabled: !parent.off
                    onClicked: dt.act("falseAlarm")
                }
                ActionButton {
                    visible: !dt.marked
                    text: qsTr("Real Alert")
                    primary: true
                    enabled: !parent.off
                    onClicked: {
                        if (prefs.skipTrueAlarmConfirmation) dt.act("trueAlarm");
                        else { dt.confirmKind = "trueAlarm"; confirm.open(); }
                    }
                }
                ActionButton {
                    visible: dt.marked
                    text: qsTr("Edit Feedback")
                    enabled: !parent.off
                    onClicked: { dt.confirmKind = "modify"; confirm.open(); }
                }
                ActionButton {
                    text: qsTr("Next")
                    visible: dt.nextId !== "" || dt.hasMore
                    enabled: !parent.off
                    onClicked: dt.goNext()
                }
            }
        }
    }

    AppDialog {
        id: confirm
        width: 440
        readonly property bool del: dt.confirmKind === "delete"
        title: confirm.del ? qsTr("Delete this Sample Event?")
             : dt.confirmKind === "modify" ? qsTr("Mark as %1?").arg(qsTr("Real Alert"))
             : qsTr("Confirm as %1?").arg(qsTr("Real Alert"))
        onAboutToShow: skipBox.checked = true
        ColumnLayout {
            width: parent.width
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.text
                text: confirm.del ? qsTr("These events will be gone from %1 for good.").arg(qsTr("Sample Events"))
                                  : qsTr("This takes the event out of %1 for good. Is the alert type right?").arg(qsTr("Sample Events"))
            }
            AppCheckBox {
                id: skipBox
                visible: dt.confirmKind === "trueAlarm"
                text: qsTr("Do not show again")
            }
        }
        footer: DialogButtonBox {
            buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
            ActionButton { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
            ActionButton { text: confirm.del ? qsTr("Delete") : qsTr("Confirm"); DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole }
        }
        onAccepted: {
            if (dt.confirmKind === "trueAlarm") prefs.skipTrueAlarmConfirmation = skipBox.checked;
            dt.act(confirm.del ? "delete" : "trueAlarm");
        }
    }

    // Three steps (switch, false alarm, real alert), Next / Next / Got It.
    // Its videos (Reolink web media) left out.
    AppDialog {
        id: tutorial
        width: 460
        title: qsTr("Alert Training")
        property int step: 0
        readonly property var steps: [
            qsTr("Swipe sideways or use %1/%2 to see the next or previous one.").arg(qsTr("Previous")).arg(qsTr("Next")),
            qsTr("Is the marked object something else? Choose %1. It is kept under %2 so you can look at it again.").arg(qsTr("False Alarm")).arg(qsTr("Sample Events")),
            qsTr("Is the marked object what the alert says? Choose %1. The event then leaves %2.").arg(qsTr("Real Alert")).arg(qsTr("Sample Events"))
        ]
        onAboutToShow: tutorial.step = 0
        closePolicy: Popup.NoAutoClose
        keyCloses: true
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            color: Theme.text
            text: tutorial.steps[tutorial.step]
        }
        footer: DialogButtonBox {
            buttonLayout: DialogButtonBox.MacLayout // Cancel left, accept right
            ActionButton {
                text: tutorial.step < 2 ? qsTr("Next") : qsTr("Got It")
                onClicked: { if (tutorial.step < 2) tutorial.step++; else tutorial.close(); }
            }
        }
    }
}
