import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core
import "../components/TimeText.js" as TimeText

// Events: one list, newest first, grouped by day (EventManager). Hosts with
// an event log (NVR / Home Hub) list the device's own log, loaded page by
// page as the list scrolls; every other device lists the detections this app
// recorded. Event type (the devices' own type lists), camera, date. A
// device-log event with a recording plays in the event clip player; an
// app-recorded one opens Playback at its time. Wide windows
// (Theme.eventsSplitMinWidth and up) show the list and an inline player side
// by side: a click selects an event and plays it there, Up / Down step
// through the list, Enter opens Playback, Pop out moves the clip into the
// dialog. Narrower windows keep one column and the dialog.
Item {
    id: page
    signal jumpToPlayback(var hostId, var channel, var timestamp)
    // The page is on screen (its tab shown, the window not hidden to the
    // tray); the inline player only runs while it is.
    property bool active: true

    readonly property bool wide: width >= Theme.eventsSplitMinWidth
    readonly property int columnWidth: wide
        ? Math.max(Theme.eventsListMinWidth, Math.min(Theme.eventsListMaxWidth, Math.round(width * Theme.eventsListShare)))
        : Math.min(width - Theme.spacing * 4, Theme.eventsNarrowMaxWidth)
    // The pane: the rest of the width, but no wider than a 16:9 picture
    // that fits the height, so the list + pane block stays centred.
    readonly property real paneHeight: height - Theme.spacing * 3
    readonly property real paneWidth: wide
        ? Math.min(width - columnWidth - Theme.eventsPaneGap - Theme.spacing * 4,
                   (paneHeight - Theme.eventsPaneChrome) * 16 / 9 + 2 * Theme.dialogPadding)
        : 0
    readonly property real blockX: Math.round((width - columnWidth - (wide ? Theme.eventsPaneGap + paneWidth : 0)) / 2)

    // The selected row (wide layout): its key, its last known view row,
    // and the host of the clip in the pane.
    property string selKey: ""
    property int selIndex: -1
    property var paneHost: null
    property string paneType: ""
    // A selected row that can't play inline: why (shown in the pane).
    property string paneNote: ""
    property var paneJump: null   // {hostId, channel, timestamp} for Open in Playback
    function rowKey(hostId, channel, timestamp, source) {
        return hostId + "|" + channel + "|" + timestamp + "|" + source;
    }

    function iconFor(type) {
        switch (type) {
        case "person": return "🚶";
        case "face": return "🙂";
        case "vehicle": return "🚗";
        case "nonMotorVehicle": return "🚲";
        case "pet": return "🐾";
        case "visitor": return "🔔";
        case "package": return "📦";
        case "cry": return "👶";
        case "crossline": return "↔";
        case "intrusion": return "⛔";
        case "loitering": return "⏳";
        case "legacy": return "🎒";
        case "loss": return "❔";
        case "tamper": return "✋";
        case "lmsg": return "💬";
        case "unlock": return "🔓";
        case "offline": return "⚠";
        case "online": return "✔";
        default: return "👁";
        }
    }
    function labelFor(type) {
        switch (type) {
        case "person": return qsTr("Person");
        case "face": return qsTr("Face");
        case "vehicle": return qsTr("Vehicle");
        case "nonMotorVehicle": return qsTr("Non-motorized Vehicles");
        case "pet": return qsTr("Animal");
        case "visitor": return qsTr("Ring");
        case "package": return qsTr("Package");
        case "cry": return qsTr("Crying Sound");
        case "sound": return qsTr("Sound");
        case "crossline": return qsTr("Line Crossing Alert");
        case "intrusion": return qsTr("Zone Intrusion Alert");
        case "loitering": return qsTr("Zone Loitering Alert");
        case "legacy": return qsTr("Forgotten Object");
        case "loss": return qsTr("Object Removal");
        case "tamper": return qsTr("Tamper Alert");
        case "lmsg": return qsTr("Visitor Message");
        case "unlock": return qsTr("Unlock");
        case "motion": return qsTr("Any Motion");
        case "offline": return qsTr("Went offline");
        case "online": return qsTr("Back online");
        default: return qsTr("Others"); // other, io, rf, pir, videoloss
        }
    }
    // The shared kind colours, so an event is the same colour here as on
    // the playback timeline.
    function colorFor(type) {
        return Theme.kindColors[type] || Theme.kindMotion;
    }
    function durationText(s) { return TimeText.clock(s); }
    function dayLabel(iso) {
        if (iso === "") return qsTr("Any date");
        var p = iso.split("-").map(Number);
        var d = new Date(p[0], p[1] - 1, p[2]);
        var t = new Date();
        if (d.toDateString() === t.toDateString()) return qsTr("Today");
        return d.toLocaleDateString(Qt.locale(), Locale.ShortFormat);
    }
    function pad(n) { return n < 10 ? "0" + n : "" + n; }

    // A device-log event: the clip (mode 0: the one event, offset -1); no
    // clip length -> Playback. In the wide layout it plays in the inline
    // pane, else in the dialog.
    function openEvent(hostId, channel, ev, t0, t1, camera) {
        var row = Devices.rowOfHostChannel(hostId, channel);
        if (row < 0)
            return;
        if (t1 <= t0) {
            page.jumpToPlayback(hostId, channel, t0);
            return;
        }
        var e = Object.assign({}, ev, { offset: -1 });
        if (page.wide) {
            page.paneNote = "";
            page.paneHost = hostId;
            panePlayer.show(row, e, t0, t1, camera);
        } else {
            dialogShow(hostId, row, e, t0, t1, camera);
        }
    }
    // A row of a cross-camera track: the cluster's events in the player, one
    // after another.
    function openCluster(viewRow) {
        var p = Events.clusterPlayback(viewRow);
        if (!p.items || p.items.length === 0)
            return;
        if (page.wide) {
            page.paneNote = "";
            page.paneHost = p.hostId;
            panePlayer.showList(p.items, p.following, p.trackId);
        } else {
            page.dialogShowList(p.hostId, p.items, p.following, p.trackId);
        }
    }
    // The dialog takes the clip: the pane lets go of its own first, so
    // only one of them holds a device's event clip.
    function dialogShow(hostId, row, ev, t0, t1, camera, at) {
        panePlayer.release();
        clipPlayer.clipHost = hostId;
        clipPlayer.show(row, ev, t0, t1, camera, at);
    }
    function dialogShowList(hostId, items, following, trackId, from) {
        panePlayer.release();
        clipPlayer.clipHost = hostId;
        clipPlayer.showList(items, following, trackId, from);
    }
    // Pop out: the pane's clip moves to the dialog, where it was.
    function popOut() {
        var p = panePlayer;
        if (!p.loaded)
            return;
        page.poppedOut = true;
        if (p.playlist.length > 0) {
            var items = p.playlist, following = p.following, track = p.trackId, at = p.playIndex;
            dialogShowList(page.paneHost, items, following, track, at);
        } else {
            dialogShow(page.paneHost, p.deviceRow, p.event, p.t0, p.t1, p.cameraName, Math.floor(p.cur));
        }
    }
    // Open in Playback from the pane: the clip's progress, or the selected
    // row's time when it has no inline clip.
    function paneToPlayback() {
        if (panePlayer.loaded) {
            var host = page.paneHost, ch = panePlayer.event.channel, at = Math.floor(panePlayer.cur);
            panePlayer.release();
            page.jumpToPlayback(host, ch, at);
        } else if (page.paneJump) {
            page.jumpToPlayback(page.paneJump.hostId, page.paneJump.channel, page.paneJump.timestamp);
        }
    }
    // Up / Down, Newer / Older: the next row of the list, selected and
    // played (or explained) in the pane.
    function stepSelection(delta) {
        if (list.count === 0)
            return;
        var i = page.selIndex < 0 ? 0 : Math.max(0, Math.min(list.count - 1, page.selIndex + delta));
        if (i === page.selIndex && page.selKey !== "")
            return;
        list.positionViewAtIndex(i, ListView.Contain);
        var item = list.itemAtIndex(i);
        if (item)
            item.select(false);
    }
    // Up / Down settled on a row: play it.
    Timer {
        id: playTimer
        interval: Theme.eventsStepPlayDelay
        onTriggered: {
            var item = list.itemAtIndex(page.selIndex);
            if (item && item.key === page.selKey && page.wide && page.active)
                item.activate();
        }
    }
    // The pane stops when it goes away (window narrowed, page or window
    // hidden).
    function stopPane() {
        playTimer.stop();
        panePlayer.release();
        if (page.paneNote === qsTr("Loading…"))
            page.paneNote = "";
    }
    onWideChanged: if (!wide) stopPane()
    onActiveChanged: if (!active) stopPane()
    // After Pop out, the dialog closed: the clip back in the pane where the
    // dialog left it (paused), or no selection when the pane is gone.
    property bool poppedOut: false
    function dialogFinished() {
        if (!page.poppedOut)
            return;
        page.poppedOut = false;
        var st = clipPlayer.lastState;
        if (page.wide && page.active && page.selKey !== "" && st && st.row >= 0) {
            page.paneNote = "";
            panePlayer.cue(st);
        } else {
            page.selKey = "";
            page.selIndex = -1;
            page.paneNote = "";
            page.paneJump = null;
        }
    }
    EventClipPlayerDialog {
        id: clipPlayer
        property var clipHost: null
        onFinished: page.dialogFinished()
        onOpenInPlayback: (row, epoch) => page.jumpToPlayback(clipHost, clipPlayer.event.channel, epoch)
    }
    // Smart Security Summary: its person events play here.
    AiSummaryDialog {
        id: summaryDialog
        onPlayRequested: (item) => {
            if (item.end <= item.start) {
                page.jumpToPlayback(summaryDialog.host.hostId, item.channel, item.start);
                return;
            }
            page.dialogShow(summaryDialog.host.hostId, item.row, item.event, item.start, item.end, item.camera);
        }
    }
    Connections {
        target: Events
        function onClusterUpdated(hostId, trackId, items) {
            if (clipPlayer.visible && clipPlayer.clipHost === hostId && clipPlayer.trackId === trackId)
                clipPlayer.updatePlaylist(items);
            if (panePlayer.loaded && page.paneHost === hostId && panePlayer.trackId === trackId)
                panePlayer.updatePlaylist(items);
        }
    }

    Settings {
        id: eventsPrefs
        category: "eventsPage"
        property bool crossEventDescriptionVisible: true
    }
    property bool crossBannerShown: false
    function hideCrossBanner() {
        crossBannerShown = false;
        eventsPrefs.crossEventDescriptionVisible = false;
    }
    onVisibleChanged: {
        if (!visible)
            stopPane();
        if (visible)
            crossBannerShown = eventsPrefs.crossEventDescriptionVisible;
        else if (crossBannerShown && Events.crossCameraAvailable)
            hideCrossBanner(); // Unmount while still visible
        Events.setActive(visible);
        if (visible) Events.markAllRead();
    }
    Component.onCompleted: {
        if (!visible)
            return;
        crossBannerShown = eventsPrefs.crossEventDescriptionVisible;
        Events.setActive(true);
    }

    ColumnLayout {
        id: listCol
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        x: page.blockX
        anchors.topMargin: Theme.spacing * 2
        anchors.bottomMargin: Theme.spacing
        width: page.columnWidth
        spacing: Theme.spacing

        // ---- Header ----
        RowLayout {
            Layout.fillWidth: true
            Text {
                text: qsTr("Events")
                color: Theme.text
                font.pixelSize: 20
                font.bold: true
            }
            Item { Layout.fillWidth: true }
            // AiSummary entry ("Smart Security Summary"): one per Hub / NVR
            // that supports it and lets this login play back.
            Rectangle {
                id: summaryButton
                visible: Events.summaryHosts.length > 0
                implicitWidth: summaryText.implicitWidth + 20
                height: 30
                radius: Theme.radius
                color: summaryHover.hovered ? Theme.surfaceAlt : "transparent"
                border.color: Theme.border
                Text {
                    id: summaryText
                    anchors.centerIn: parent
                    text: qsTr("Smart Security Summary")
                    color: Theme.textMuted
                    font.pixelSize: 12
                }
                HoverHandler { id: summaryHover }
                TapHandler {
                    onTapped: {
                        var hosts = Events.summaryHosts;
                        if (hosts.length === 1) summaryDialog.openFor(hosts[0]);
                        else summaryMenu.popup();
                    }
                }
                ThemedMenu {
                    id: summaryMenu
                    Instantiator {
                        model: Events.summaryHosts
                        delegate: ThemedMenuItem {
                            required property var modelData
                            text: modelData.name
                            onTriggered: summaryDialog.openFor(modelData)
                        }
                        onObjectAdded: (i, o) => summaryMenu.insertItem(i, o)
                        onObjectRemoved: (i, o) => summaryMenu.removeItem(o)
                    }
                }
            }
            Rectangle {
                visible: Events.hasLogHosts
                implicitWidth: refreshText.implicitWidth + 20
                height: 30
                radius: Theme.radius
                color: refreshHover.hovered ? Theme.surfaceAlt : "transparent"
                border.color: Theme.border
                opacity: Events.loading ? 0.5 : 1
                Text {
                    id: refreshText
                    anchors.centerIn: parent
                    text: qsTr("⟳ Refresh")
                    color: Theme.textMuted
                    font.pixelSize: 12
                }
                HoverHandler { id: refreshHover }
                TapHandler { enabled: !Events.loading; onTapped: Events.refresh() }
                ToolTip.visible: refreshHover.hovered
                ToolTip.delay: 500
                ToolTip.text: qsTr("Load the newest events from your devices")
            }
            // Desktop pop-ups on/off.
            Rectangle {
                implicitWidth: popupsText.implicitWidth + 20
                height: 30
                radius: Theme.radius
                color: Events.popupsEnabled ? Theme.accentDim
                     : popupsHover.hovered ? Theme.surfaceAlt : "transparent"
                border.color: Events.popupsEnabled ? Theme.accent : Theme.border
                Text {
                    id: popupsText
                    anchors.centerIn: parent
                    text: Events.popupsEnabled ? qsTr("✓ Pop-ups on") : qsTr("Pop-ups off")
                    color: Events.popupsEnabled ? Theme.text : Theme.textMuted
                    font.pixelSize: 12
                }
                HoverHandler { id: popupsHover }
                TapHandler { onTapped: Events.popupsEnabled = !Events.popupsEnabled }
                ToolTip.visible: popupsHover.hovered
                ToolTip.delay: 500
                ToolTip.text: qsTr("Show a desktop notification for each new event")
            }
        }

        // ---- Filter chips: one row. The type chips scroll sideways (wheel
        // or drag, faded at a cut edge); camera and date stay at the right.
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 30
                clip: true
                Flickable {
                    id: chipScroll
                    anchors.fill: parent
                    contentWidth: chipRow.implicitWidth
                    contentHeight: height
                    flickableDirection: Flickable.HorizontalFlick
                    boundsBehavior: Flickable.StopAtBounds
                    interactive: contentWidth > width
                    Row {
                        id: chipRow
                        spacing: 6
                        // ("Cross-Camera Events", shown when the device's
                        // cross-camera cfg is on): only the clusters
                        // (onlySearchCluster). First in the filter row (then
                        // time range, alarm types, channels, rec file); taps
                        // throttled to one per 500 ms (leading).
                        Rectangle {
                            id: crossChip
                            visible: Events.crossCameraAvailable
                            implicitWidth: crossChipText.implicitWidth + 24
                            height: 30
                            radius: 15
                            color: Events.crossCameraOnly ? Theme.accentDim : (crossChipHover.hovered ? Theme.surfaceAlt : Theme.surface)
                            border.color: Events.crossCameraOnly ? Theme.accent : Theme.border
                            Text {
                                id: crossChipText
                                anchors.centerIn: parent
                                text: qsTr("Cross-Camera Events")
                                color: Events.crossCameraOnly ? Theme.text : Theme.textMuted
                                font.pixelSize: 12
                            }
                            HoverHandler { id: crossChipHover; cursorShape: Qt.PointingHandCursor }
                            property real lastToggle: 0
                            TapHandler {
                                onTapped: {
                                    var now = Date.now();
                                    if (now - crossChip.lastToggle < 500)
                                        return;
                                    crossChip.lastToggle = now;
                                    Events.crossCameraOnly = !Events.crossCameraOnly;
                                }
                            }
                        }

                        Repeater {
                            model: [""].concat(Events.typeChoices)
                            Rectangle {
                                required property var modelData
                                property bool sel: Events.filter === modelData
                                implicitWidth: chipText.implicitWidth + 24
                                height: 30
                                radius: 15
                                color: sel ? Theme.accentDim : (chipHover.hovered ? Theme.surfaceAlt : Theme.surface)
                                border.color: sel ? Theme.accent : Theme.border
                                Text {
                                    id: chipText
                                    anchors.centerIn: parent
                                    text: parent.modelData === "" ? qsTr("All") : page.labelFor(parent.modelData)
                                    color: parent.sel ? Theme.text : Theme.textMuted
                                    font.pixelSize: 12
                                }
                                HoverHandler { id: chipHover }
                                TapHandler { onTapped: Events.filter = parent.modelData }
                            }
                        }
                    }
                }
                // A vertical wheel scrolls the chips sideways.
                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    enabled: chipScroll.interactive
                    onWheel: (ev) => {
                        var d = ev.angleDelta.x !== 0 ? ev.angleDelta.x : ev.angleDelta.y;
                        chipScroll.contentX = Math.max(0, Math.min(chipScroll.contentWidth - chipScroll.width,
                                                                   chipScroll.contentX - d));
                    }
                }
                Rectangle {
                    anchors.left: parent.left
                    width: Theme.eventsChipFade
                    height: parent.height
                    visible: chipScroll.contentX > 1
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0; color: Theme.window }
                        GradientStop { position: 1; color: "transparent" }
                    }
                }
                Rectangle {
                    anchors.right: parent.right
                    width: Theme.eventsChipFade
                    height: parent.height
                    visible: chipScroll.contentX < chipScroll.contentWidth - chipScroll.width - 1
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0; color: "transparent" }
                        GradientStop { position: 1; color: Theme.window }
                    }
                }
            }

            // Camera filter: a chip-styled dropdown listing the cameras.
            Rectangle {
                id: camChip
                property bool active: Events.cameraFilter !== ""
                implicitWidth: camChipText.implicitWidth + 34
                height: 30
                radius: 15
                color: active ? Theme.accentDim : (camChipHover.hovered ? Theme.surfaceAlt : Theme.surface)
                border.color: active ? Theme.accent : Theme.border
                Row {
                    anchors.centerIn: parent
                    spacing: 5
                    Text {
                        id: camChipText
                        text: camChip.active ? Events.cameraFilterLabel : qsTr("All cameras")
                        color: camChip.active ? Theme.text : Theme.textMuted
                        font.pixelSize: 12
                    }
                    Text { text: "▾"; color: Theme.textMuted; font.pixelSize: 10
                           anchors.verticalCenter: parent.verticalCenter }
                }
                HoverHandler { id: camChipHover }
                TapHandler { onTapped: camMenu.popup() }
                ThemedMenu {
                    id: camMenu
                    ThemedMenuItem { text: qsTr("All cameras")
                                     onTriggered: Events.cameraFilter = "" }
                    ThemedMenuSeparator {}
                    Instantiator {
                        model: Devices
                        // An authCode login lists only the channels it may
                        // see. The filter is the camera's host + channel; the
                        // name is just the label.
                        delegate: ThemedMenuItem {
                            required property string name
                            required property var hostId
                            required property int channel
                            visible: Events.summaryHosts !== undefined && Events.cameraListed(hostId, channel)
                            height: visible ? implicitHeight : 0
                            text: name
                            onTriggered: Events.cameraFilter = Events.cameraKey(hostId, channel)
                        }
                        onObjectAdded: (i, o) => camMenu.insertItem(i + 2, o)
                        onObjectRemoved: (i, o) => camMenu.removeItem(o)
                    }
                }
            }

            // Date filter: any date (newest first, down from now) or one day.
            Rectangle {
                id: dayChip
                property bool active: Events.dayFilter !== ""
                implicitWidth: dayChipText.implicitWidth + 34
                height: 30
                radius: 15
                color: active ? Theme.accentDim : (dayChipHover.hovered ? Theme.surfaceAlt : Theme.surface)
                border.color: active ? Theme.accent : Theme.border
                Row {
                    anchors.centerIn: parent
                    spacing: 5
                    Text {
                        id: dayChipText
                        text: page.dayLabel(Events.dayFilter)
                        color: dayChip.active ? Theme.text : Theme.textMuted
                        font.pixelSize: 12
                    }
                    Text { text: "▾"; color: Theme.textMuted; font.pixelSize: 10
                           anchors.verticalCenter: parent.verticalCenter }
                }
                HoverHandler { id: dayChipHover }
                TapHandler { onTapped: dayPopup.opened ? dayPopup.close() : dayPopup.open() }

                Popup {
                    id: dayPopup
                    y: parent.height + 6
                    padding: 12
                    background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.radius }
                    property int calYear: new Date().getFullYear()
                    property int calMonth: new Date().getMonth() + 1
                    onAboutToShow: {
                        var d = Events.dayFilter !== "" ? Events.dayFilter.split("-").map(Number) : null;
                        var t = new Date();
                        calYear = d ? d[0] : t.getFullYear();
                        calMonth = d ? d[1] : t.getMonth() + 1;
                    }
                    contentItem: ColumnLayout {
                        spacing: 8
                        MonthCalendar {
                            id: dayCal
                            year: dayPopup.calYear
                            month: dayPopup.calMonth
                            selDay: {
                                if (Events.dayFilter === "") return -1;
                                var p = Events.dayFilter.split("-").map(Number);
                                return p[0] === dayPopup.calYear && p[1] === dayPopup.calMonth ? p[2] : -1;
                            }
                            markedDays: []
                            onMonthStepped: (y, m) => { dayPopup.calYear = y; dayPopup.calMonth = m; }
                            onDateSelected: (y, m, d) => {
                                var t = new Date();
                                if (new Date(y, m - 1, d) > t)
                                    return; // nothing logged yet
                                Events.dayFilter = y + "-" + page.pad(m) + "-" + page.pad(d);
                                dayPopup.close();
                            }
                        }
                        ActionButton {
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("Any date")
                            flat: true
                            enabled: Events.dayFilter !== ""
                            onClicked: { Events.dayFilter = ""; dayPopup.close(); }
                        }
                    }
                }
            }
        }

        // Shown until closed (a tap anywhere on it), and stored as seen when
        // the page goes while it still shows: first visit only.
        Rectangle {
            visible: page.crossBannerShown && Events.crossCameraAvailable
            Layout.fillWidth: true
            Layout.topMargin: 6
            implicitHeight: crossBannerText.implicitHeight + 20
            radius: Theme.radius
            color: Theme.accentDim
            border.color: Theme.accent
            Text {
                id: crossBannerText
                anchors.left: parent.left
                anchors.right: crossBannerClose.left
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 12
                anchors.rightMargin: 8
                text: qsTr("%1 puts events that happen within 5 minutes of each other together, so you see the whole story.")
                          .arg(qsTr("Cross-Camera Events"))
                color: Theme.text
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }
            Text {
                id: crossBannerClose
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                text: "✕"
                color: Theme.textMuted
                font.pixelSize: 12
            }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: page.hideCrossBanner() }
        }

        // The device's disk isn't usable.
        Rectangle {
            visible: Events.storageError !== ""
            Layout.fillWidth: true
            implicitHeight: storageText.implicitHeight + 24
            radius: Theme.radius
            color: Theme.surface
            border.color: Theme.danger
            Text {
                id: storageText
                anchors.fill: parent
                anchors.margins: 12
                text: Events.storageError
                color: Theme.text
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }
        }

        // ---- Event list ----
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            ListView {
                id: list
                anchors.fill: parent
                model: Events
                clip: true
                // At the top, new detections load straight into the list;
                // scrolled down, the pill over the list offers them instead.
                onAtYBeginningChanged: Events.setFollowing(atYBeginning)
                Component.onCompleted: Events.setFollowing(atYBeginning)
                spacing: 6
                cacheBuffer: 400
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                // The next page when the end comes into view.
                function maybeLoadMore() {
                    if (Events.canLoadMore && !Events.loading && contentHeight - (contentY + height) < 600)
                        Events.loadMore();
                }
                // A row near the end was created (ListView's height is only an
                // estimate with sections, so the distance test alone can miss).
                Timer {
                    id: nearEndTimer
                    interval: 0
                    onTriggered: if (Events.canLoadMore && !Events.loading) Events.loadMore()
                }
                onContentYChanged: maybeLoadMore()
                onCountChanged: {
                    Qt.callLater(maybeLoadMore);
                    // Test hook (RL_EVENTS_SCROLL_END): follow the end to check paging.
                    if (typeof eventsScrollEnd !== "undefined" && eventsScrollEnd && count > 0)
                        Qt.callLater(positionViewAtEnd);
                }
                Connections {
                    target: Events
                    function onSearchStateChanged() { Qt.callLater(list.maybeLoadMore); }
                }

                section.property: "day"
                section.criteria: ViewSection.FullString
                section.delegate: Item {
                    required property string section
                    width: ListView.view.width
                    height: 30
                    Text {
                        anchors.left: parent.left
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: 6
                        anchors.leftMargin: 2
                        text: parent.section
                        color: Theme.textMuted
                        font.pixelSize: 12
                        font.bold: true
                    }
                }

                delegate: Rectangle {
                    id: evRow
                    required property int index
                    required property string type
                    required property string camera
                    required property string timeText
                    required property string thumbnail
                    required property var hostId
                    required property var channel
                    required property var timestamp
                    required property var endTime
                    required property string source
                    required property bool hasRecFile
                    required property bool encrypted
                    required property string coverState
                    required property var event
                    required property var frames
                    required property string linkage
                    required property bool crossTrack
                    required property string detailImage
                    required property var detailTags
                    required property bool detailLoaded
                    readonly property bool fromLog: source === "log"
                    readonly property bool playable: !fromLog || (hasRecFile && coverState !== "deleted")
                    // Wide layout: the row whose clip is in the pane.
                    readonly property string key: page.rowKey(hostId, channel, timestamp, source)
                    readonly property bool selected: page.wide && key === page.selKey
                    onSelectedChanged: if (selected) page.selIndex = index
                    onIndexChanged: if (selected) page.selIndex = index

                    // A click on the row: play it (pane or dialog), or open
                    // Playback for an app-recorded event.
                    function activate() {
                        if (evRow.fromLog && evRow.event.trackInfo)
                            page.openCluster(evRow.index);
                        else if (evRow.fromLog)
                            page.openEvent(evRow.hostId, evRow.channel, evRow.event, evRow.timestamp,
                                           evRow.endTime, evRow.camera);
                        else
                            page.jumpToPlayback(evRow.hostId, evRow.channel, evRow.timestamp);
                    }
                    // Wide layout: select it and play it in the pane (a click
                    // at once; Up / Down after a short pause, so holding a key
                    // doesn't open a replay per row). One with no clip there
                    // is only explained, so the keys never leave the page.
                    function select(playNow) {
                        page.selKey = evRow.key;
                        page.paneType = evRow.type;
                        page.selIndex = evRow.index;
                        page.paneJump = { hostId: evRow.hostId, channel: evRow.channel, timestamp: evRow.timestamp };
                        playTimer.stop();
                        var clipRow = evRow.fromLog && evRow.playable && (evRow.event.trackInfo || evRow.endTime > evRow.timestamp);
                        if (clipRow && playNow) {
                            activate();
                            return;
                        }
                        panePlayer.release();
                        page.paneHost = null;
                        if (clipRow) {
                            page.paneNote = qsTr("Loading…");
                            playTimer.restart();
                            return;
                        }
                        page.paneNote = !evRow.playable ? qsTr("This event has no recording.")
                                                        : qsTr("This event opens in Playback.");
                    }

                    width: ListView.view.width
                    height: crossTrack ? 100 : 72
                    radius: Theme.radius
                    color: selected ? Theme.navActive
                         : rowHover.hovered && playable ? Theme.surfaceAlt : Theme.surface
                    border.color: selected ? Theme.accent
                                : rowHover.hovered && playable ? Theme.border : Qt.rgba(1, 1, 1, 0.04)
                    Component.onCompleted: {
                        if (fromLog) Events.requestThumbnail(index);
                        if (crossTrack) Events.requestDetail(index);
                        if (index >= list.count - 8)
                            nearEndTimer.restart();
                    }

                    // Left accent bar in the event's type color.
                    Rectangle {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 3
                        radius: Theme.radius
                        color: page.colorFor(evRow.type)
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 14
                        anchors.topMargin: 8
                        anchors.bottomMargin: evRow.crossTrack ? 20 : 8
                        spacing: 12

                        // Cover / snapshot (16:9) or type icon
                        Rectangle {
                            Layout.preferredWidth: 96
                            Layout.fillHeight: true
                            radius: 4
                            color: Theme.paneBackground
                            clip: true
                            // A still cover: the first of the cover frames.
                            Image {
                                anchors.fill: parent
                                source: evRow.thumbnail.length === 0 ? ""
                                      : "file://" + (evRow.frames.length > 0 ? evRow.frames[0] : evRow.thumbnail)
                                cache: true
                                sourceSize.width: 192
                                asynchronous: true
                                fillMode: Image.PreserveAspectCrop
                                visible: evRow.thumbnail.length > 0
                            }
                            Text {
                                anchors.centerIn: parent
                                visible: evRow.thumbnail.length === 0
                                text: evRow.coverState === "locked" || (evRow.encrypted && evRow.fromLog) ? "🔒"
                                                                                                        : page.iconFor(evRow.type)
                                color: Theme.text
                                font.pixelSize: 24
                                opacity: 0.85
                            }
                        }

                        // Type + camera
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 3
                            Text {
                                text: page.labelFor(evRow.type)
                                color: page.colorFor(evRow.type)
                                font.pixelSize: 14
                                font.bold: true
                            }
                            Text {
                                text: evRow.camera
                                      + (evRow.linkage !== "" ? "  ·  " + qsTr("From %1").arg(evRow.linkage) : "")
                                      + (evRow.fromLog && evRow.coverState === "deleted" ? "  ·  " + qsTr("Recording deleted")
                                         : evRow.fromLog && !evRow.hasRecFile ? "  ·  " + qsTr("No recording") : "")
                                color: Theme.text
                                font.pixelSize: 13
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            // Description: the target's picture and its
                            // feature tags (loading until the detail came).
                            RowLayout {
                                visible: evRow.crossTrack
                                spacing: 6
                                Layout.fillWidth: true
                                Rectangle {
                                    Layout.preferredWidth: 22
                                    Layout.preferredHeight: 22
                                    radius: 11
                                    color: Theme.paneBackground
                                    clip: true
                                    Image {
                                        anchors.fill: parent
                                        source: evRow.detailImage.length > 0 ? "file://" + evRow.detailImage : ""
                                        sourceSize.width: 44
                                        asynchronous: true
                                        fillMode: Image.PreserveAspectCrop
                                    }
                                }
                                BusyIndicator {
                                    visible: !evRow.detailLoaded
                                    running: visible && page.visible
                                    Layout.preferredWidth: 18
                                    Layout.preferredHeight: 18
                                }
                                Repeater {
                                    model: evRow.detailLoaded ? evRow.detailTags : []
                                    Rectangle {
                                        required property string modelData
                                        implicitWidth: tagText.implicitWidth + 12
                                        implicitHeight: 18
                                        radius: 9
                                        color: Theme.surfaceAlt
                                        border.color: Theme.border
                                        Text {
                                            id: tagText
                                            anchors.centerIn: parent
                                            text: parent.modelData
                                            color: Theme.textMuted
                                            font.pixelSize: 11
                                        }
                                    }
                                }
                                Item { Layout.fillWidth: true }
                            }
                        }

                        // Time (+ length) + affordance
                        ColumnLayout {
                            Layout.alignment: Qt.AlignRight
                            spacing: 3
                            Text {
                                text: evRow.timeText
                                color: Theme.textMuted
                                font.pixelSize: 12
                                Layout.alignment: Qt.AlignRight
                            }
                            Text {
                                text: evRow.fromLog
                                      ? page.durationText(evRow.endTime - evRow.timestamp)
                                        + (evRow.playable ? "  " + qsTr("Play ›") : "")
                                      : evRow.playable ? qsTr("View ›") : ""
                                color: rowHover.hovered ? Theme.accent : Theme.textMuted
                                font.pixelSize: 11
                                Layout.alignment: Qt.AlignRight
                            }
                        }
                    }

                    // A cross-camera cluster (12 / 24 px in, under the card).
                    Repeater {
                        model: evRow.crossTrack ? 2 : 0
                        Rectangle {
                            required property int index
                            x: 12 * (index + 1)
                            width: evRow.width - 24 * (index + 1)
                            y: evRow.height - 10 + index * 5
                            height: 4
                            radius: 2
                            color: Theme.border
                            opacity: 0.8 - index * 0.3
                        }
                    }

                    HoverHandler { id: rowHover; cursorShape: evRow.playable ? Qt.PointingHandCursor : Qt.ArrowCursor }
                    TapHandler {
                        enabled: evRow.playable
                        onTapped: {
                            if (page.wide && evRow.fromLog) {
                                evRow.select(true);
                                return;
                            }
                            evRow.activate();
                        }
                    }
                }

                footer: Item {
                    width: list.width
                    readonly property bool noMore: Events.hasLogHosts && !Events.canLoadMore && !Events.loading
                                                   && !Events.loadFailed && list.count > 0
                    height: (Events.loading || Events.loadFailed || noMore) ? 44 : 8
                    Text {
                        anchors.centerIn: parent
                        visible: parent.noMore
                        text: qsTr("No more files available")
                        color: Theme.textMuted
                        font.pixelSize: 12
                    }
                    BusyIndicator {
                        anchors.centerIn: parent
                        running: Events.loading
                        visible: Events.loading
                        height: 28
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: Events.loadFailed && !Events.loading
                        text: qsTr("Failed to load. Click to try again.")
                        color: Theme.danger
                        font.pixelSize: 12
                        TapHandler { onTapped: Events.refresh() }
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                    }
                }

                // Empty state (Event Not Found + Reset Filters / No Events)
                Column {
                    anchors.centerIn: parent
                    visible: Events.count === 0 && !Events.loading && !Events.loadFailed && Events.storageError === ""
                    spacing: 8
                    readonly property bool filtered: Events.filter.length > 0 || Events.cameraFilter.length > 0
                                                     || Events.dayFilter.length > 0
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: "🔔"; color: Theme.text; font.pixelSize: 40; opacity: 0.7
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: parent.filtered ? qsTr("Event Not Found") : qsTr("No Events")
                        color: Theme.text
                        font.pixelSize: 14
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: parent.filtered
                        text: qsTr("Nothing matches these filters")
                        color: Theme.textMuted
                        font.pixelSize: 12
                    }
                    ActionButton {
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: parent.filtered
                        text: qsTr("Reset Filters")
                        onClicked: {
                            Events.filter = "";
                            Events.cameraFilter = "";
                            Events.dayFilter = "";
                        }
                    }
                }
            }

            // A device logged new detections since the list loaded: a pill
            // floating over the top of the list (it takes no row of its own).
            Rectangle {
                visible: Events.newEvents
                z: 2
                anchors.top: parent.top
                anchors.topMargin: 4
                anchors.horizontalCenter: parent.horizontalCenter
                implicitWidth: newText.implicitWidth + 28
                height: 30
                radius: 15
                color: newHover.hovered ? Theme.accent : Theme.accentDim
                border.color: Theme.accent
                Text {
                    id: newText
                    anchors.centerIn: parent
                    text: qsTr("New events · click to load")
                    color: Theme.text
                    font.pixelSize: 12
                }
                HoverHandler { id: newHover; cursorShape: Qt.PointingHandCursor }
                // What's new since the list was read, not the whole log again.
                TapHandler { onTapped: { Events.loadNew(); list.positionViewAtBeginning(); } }
            }
        }
    }

    // ---- Wide layout: the inline player beside the list ----
    // Off while any popup (a menu, the date picker, a dialog) holds focus.
    function _inPopup(f) {
        var ov = page.Overlay.overlay;
        for (var a = f; a; a = a.parent)
            if (a === ov)
                return true;
        return false;
    }
    readonly property bool _paneKeys: {
        var f = page.Window.activeFocusItem;
        return page.active && page.visible && page.wide && !clipPlayer.visible && !summaryDialog.visible
               && !camMenu.visible && !dayPopup.visible && !summaryMenu.visible && !_inPopup(f)
               && !(f instanceof TextInput) && !(f instanceof TextEdit)
               && !(f instanceof Slider) && !(f instanceof ComboBox)
               && !(f && f.Accessible.role === Accessible.Button);
    }
    Shortcut { sequence: "Up"; enabled: page._paneKeys; onActivated: page.stepSelection(-1) }
    Shortcut { sequence: "Down"; enabled: page._paneKeys; onActivated: page.stepSelection(1) }
    Shortcut {
        sequences: ["Return", "Enter"]
        autoRepeat: false
        enabled: page._paneKeys && (panePlayer.loaded || page.paneJump !== null)
        onActivated: page.paneToPlayback()
    }

    Rectangle {
        id: pane
        visible: page.wide
        x: page.blockX + page.columnWidth + Theme.eventsPaneGap
        y: Theme.spacing * 2
        width: page.paneWidth
        height: page.paneHeight - Theme.spacing
        radius: Theme.cardRadius
        color: Theme.surface
        border.color: Theme.border

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Theme.dialogPadding
            spacing: Theme.spacing

            // The event: type, camera, time; then the pane's buttons.
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Row {
                        spacing: Theme.spacing
                        Text {
                            readonly property string type: panePlayer.loaded ? page.paneType : ""
                            visible: type !== ""
                            text: page.labelFor(type)
                            color: page.colorFor(type)
                            font.pixelSize: 14
                            font.bold: true
                        }
                        Text {
                            text: panePlayer.loaded ? panePlayer.cameraName : qsTr("Event player")
                            color: Theme.text
                            font.pixelSize: 14
                            font.bold: true
                        }
                    }
                    Text {
                        text: panePlayer.loaded && panePlayer.t0 > 0
                              ? Qt.formatDateTime(new Date(panePlayer.t0 * 1000), "yyyy-MM-dd HH:mm:ss")
                                + "  ·  " + panePlayer.mmss(panePlayer.t1 - panePlayer.t0)
                              : ""
                        color: Theme.textMuted
                        font.pixelSize: 12
                    }
                }
                // The cluster's search still going.
                BusyIndicator {
                    Layout.preferredWidth: 24
                    Layout.preferredHeight: 24
                    visible: panePlayer.following
                    running: visible
                }
                ActionButton {
                    text: qsTr("‹ Newer")
                    flat: true
                    enabled: page.selIndex > 0
                    onClicked: page.stepSelection(-1)
                }
                ActionButton {
                    text: qsTr("Older ›")
                    flat: true
                    enabled: page.selIndex < list.count - 1
                    onClicked: page.stepSelection(1)
                }
                ActionButton {
                    text: qsTr("Open in Playback")
                    flat: true
                    visible: panePlayer.loaded ? panePlayer.barEnabled : page.paneJump !== null && page.paneNote !== ""
                    onClicked: page.paneToPlayback()
                }
                ActionButton {
                    text: qsTr("Pop out")
                    flat: true
                    visible: panePlayer.loaded
                    onClicked: page.popOut()
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                EventClipPlayer {
                    id: panePlayer
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    // The whole picture shows, under the header, above the
                    // bar and the cluster strip.
                    maxVideoHeight: parent.height - chromeHeight
                    keysEnabled: page._paneKeys
                }
                // Nothing in the pane yet, or a row it can't play: on the
                // (empty) picture.
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: (panePlayer.height - height) / 2
                    visible: !panePlayer.loaded
                    width: parent.width - 2 * Theme.dialogPadding
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: page.paneNote !== "" ? page.paneNote
                                               : qsTr("Select an event to play it here.")
                    color: Theme.textMuted
                    font.pixelSize: 13
                }
            }

            Text {
                text: qsTr("↑ / ↓ next event  ·  Space play / stop  ·  ← / → 5 s  ·  Enter open in Playback")
                color: Theme.textMuted
                font.pixelSize: 11
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
    }
}
