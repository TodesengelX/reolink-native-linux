import QtQuick
import QtQuick.Controls
import QtQuick.Window
import ReolinkApp
import ReolinkApp.Core

// The playback list mode: the showing files as a 2-wide grid. A cell: the
// file's cover GIF, start time, duration as total minutes:ss, the event icons
// (selected types first, at most 6 with the 6th as "more"), the encrypted
// mark, and the selected background. Covers queue on attach and for the next
// 6 on bind, not while scrolling.
GridView {
    id: grid

    property int row: -1
    property var files: []            // timelineFiles.files: {start, end, src, kinds}
    property var kindColors: Theme.kindColors
    property var kindOrder: []
    property var selectedKinds: null  // null = every type (Long.MAX_VALUE)
    property int currentIndex2: -1 // The playing file
    signal fileClicked(int index)

    clip: true
    // Two covers a row, more as the column widens (none under
    // Theme.playbackGridCellMin wide).
    readonly property int coverColumns: Math.max(2, Math.floor(width / Theme.playbackGridCellMin))
    cellWidth: Math.floor(width / coverColumns)
    cellHeight: Math.round((cellWidth - 5) * 9 / 16) + 22
    // Only a real change of the day's files resets the cells: the page
    // rebuilds its list on unrelated updates, and a model reset would
    // recreate every cell and reload its cover (flashing).
    model: shownFiles
    property var shownFiles: []
    property string _sig: ""
    onFilesChanged: {
        var sig = "";
        for (var i = 0; i < files.length; i++) {
            var f = files[i];
            sig += f.start + "-" + f.end + ":" + (f.kinds || []).join(",") + (f.src.encrypted ? "e" : "") + ";";
        }
        if (sig === _sig) return;
        _sig = sig;
        shownFiles = files;
    }
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: ScrollBar {}

    // The locale's medium time, with seconds.
    readonly property string timeFmt: Qt.locale().timeFormat(Locale.LongFormat).replace(/\s*t+\s*/g, "")

    function enqueue(i) {
        if (grid.row < 0 || i < 0 || i >= grid.shownFiles.length) return;
        var f = grid.shownFiles[i].src;
        if (f && f.fileStart) Devices.enqueuePlaybackCover(grid.row, f);
    }
    // The selected types first, then the rest, in type order; only the file's
    // own.
    function iconsFor(kinds) {
        var sel = [], rest = [];
        for (var i = 0; i < kindOrder.length; i++) {
            var k = kindOrder[i];
            if ((kinds || []).indexOf(k) < 0) continue;
            if (!selectedKinds || selectedKinds[k]) sel.push(k); else rest.push(k);
        }
        var all = sel.concat(rest);
        if (all.length > 6) { all = all.slice(0, 5); all.push("more"); }
        return all;
    }
    // On showing, and as the playing file changes.
    function showCurrent() { if (currentIndex2 >= 0) positionViewAtIndex(currentIndex2, GridView.Contain); }
    onCurrentIndex2Changed: if (visible) showCurrent()
    onVisibleChanged: if (visible) Qt.callLater(showCurrent)

    delegate: Item {
        id: cell
        required property var modelData
        required property int index
        width: grid.cellWidth
        height: grid.cellHeight

        property string key: grid.row >= 0 && modelData.src.fileStart ? Devices.playbackCoverKey(grid.row, modelData.src) : ""
        property var frames: []
        property bool locked: false
        property int frameIndex: 0
        function load() {
            var st = key !== "" ? Devices.playbackCoverState(key) : ({});
            locked = !!st.locked;
            var nf = st.frames || [];
            if (nf.join("|") !== frames.join("|"))   // same frames: keep the loaded images
                frames = nf;
            return st;
        }
        function attach() {
            var st = load();
            if (grid.moving) return;
            if (!st.locked && !(st.frames && st.frames.length > 0)) grid.enqueue(index);
            for (var i = 1; i <= 6; i++) grid.enqueue(index + i);
        }
        Component.onCompleted: attach()
        onKeyChanged: load()
        Connections {
            target: Devices
            function onPlaybackCoverDone(k, ok, isLocked) { if (k === cell.key) cell.load(); }
        }
        Connections {
            target: grid
            function onMovingChanged() { if (!grid.moving && cell.frames.length === 0 && !cell.locked) cell.attach(); }
        }
        Timer {
            interval: 1000; repeat: true
            running: cell.frames.length > 1 && grid.visible
            onTriggered: cell.frameIndex = (cell.frameIndex + 1) % cell.frames.length
        }

        Rectangle {
            id: bg
            // Covers 5 px narrower than their cells, offset from flush left
            // (first column) to flush right (last) in whole pixels, so the
            // gaps between them come out even.
            readonly property int col: cell.index % grid.coverColumns
            x: Math.round(5 * col / Math.max(1, grid.coverColumns - 1))
            width: parent.width - 5
            height: parent.height - 4
            radius: Theme.radius
            color: cell.index === grid.currentIndex2 ? Theme.navActive : (hov.hovered ? Theme.surfaceAlt : "transparent")
            border.color: cell.index === grid.currentIndex2 ? Theme.accent : "transparent"
            HoverHandler { id: hov; cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: grid.fileClicked(cell.index) }

            Rectangle {
                id: cover
                x: 2; y: 2
                width: parent.width - 4
                height: Math.round(width * 9 / 16)
                radius: 4
                color: "black"
                clip: true
                // Every frame loaded once, scaled to the cell, and only the
                // current one shown: no reload on each frame step.
                Repeater {
                    model: cell.locked ? [] : cell.frames
                    Image {
                        required property string modelData
                        required property int index
                        anchors.fill: parent
                        visible: index === cell.frameIndex % Math.max(1, cell.frames.length)
                        source: modelData
                        sourceSize.width: Math.max(1, Math.round(cover.width * Screen.devicePixelRatio))
                        sourceSize.height: Math.max(1, Math.round(cover.height * Screen.devicePixelRatio))
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                        cache: false
                    }
                }
                Image {
                    anchors.centerIn: parent
                    width: 24; height: 24
                    visible: cell.locked
                    source: "qrc:/icons/ui/lock.png"
                    fillMode: Image.PreserveAspectFit
                }
                Row {
                    anchors.top: parent.top; anchors.left: parent.left
                    anchors.margins: 4
                    spacing: 2
                    Repeater {
                        model: grid.iconsFor(cell.modelData.kinds)
                        Rectangle {
                            required property var modelData
                            width: 12; height: 12; radius: 6
                            color: modelData === "more" ? Theme.surfaceAlt : (grid.kindColors[modelData] || Theme.textMuted)
                            border.color: Qt.rgba(0, 0, 0, 0.5)
                            Text { visible: parent.modelData === "more"; anchors.centerIn: parent; text: "+"; color: "white"; font.pixelSize: 10 }
                        }
                    }
                }
                Rectangle {
                    visible: !!cell.modelData.src.encrypted && !cell.locked
                    anchors.right: parent.right; anchors.bottom: parent.bottom
                    anchors.margins: 4
                    width: 15; height: 15; radius: 3
                    color: Qt.rgba(0, 0, 0, 0.5)
                    Image { anchors.fill: parent; anchors.margins: 2; source: "qrc:/icons/ui/lock.png"; fillMode: Image.PreserveAspectFit }
                }
            }
            Text {
                anchors.left: parent.left; anchors.leftMargin: 4
                anchors.top: cover.bottom; anchors.topMargin: 2
                text: Qt.formatTime(new Date(2000, 0, 1, 0, 0, 0, cell.modelData.start), grid.timeFmt)
                color: Theme.text
                font.pixelSize: 11
            }
            Text { // Total minutes, then zero-padded seconds
                anchors.right: parent.right; anchors.rightMargin: 4
                anchors.top: cover.bottom; anchors.topMargin: 2
                text: {
                    var ms = Math.max(0, cell.modelData.end - cell.modelData.start);
                    var s = Math.floor((ms % 60000) / 1000);
                    return Math.floor(ms / 60000) + ":" + (s < 10 ? "0" : "") + s;
                }
                color: Theme.textMuted
                font.pixelSize: 11
            }
        }
    }
}
