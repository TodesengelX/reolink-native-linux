import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Window
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

Rectangle {
    id: root
    // Main's SplitView sets the width; its handle is the divider.
    implicitWidth: Theme.sidebarWidth
    color: Theme.rail

    signal addRequested()
    signal deviceClicked(int row)      // open this camera in Live View
    signal openSettings(int row)       // open Device Settings for this row
    signal cameraProperties(int row)   // show the camera properties dialog
    signal nvrProperties(var host)     // show the NVR properties dialog (hostInfo map)
    signal toastRequested(string message)

    // Privacy Mode in the device list: an online camera in privacy mode reads
    // "Privacy Mode" (State.Sleep, in the disabled colour) in place of its
    // status; an admin gets the privacy button when the camera has the mode.
    // A tap asks first, the button shows the new state at once (applyState)
    // and goes back with a toast if the switch fails. On a camera without
    // privacy mode the button may be the PIR switch (privacyAction "pir"): no
    // question, the state changes when the device took it, "Operation
    // failed." when not. Either switch shows the page's loading overlay while
    // it runs: `switching`.
    property var privacyPending: ({}) // row -> wanted state while a switch runs
    property var pirPending: ({})     // row -> true while a PIR switch runs
    readonly property bool switching: Object.keys(privacyPending).length > 0
                                      || Object.keys(pirPending).length > 0
    function setPirPending(row, v) {
        var p = Object.assign({}, pirPending);
        if (!v) delete p[row]; else p[row] = true;
        pirPending = p;
    }
    function setPrivacyPending(row, v) {
        var p = Object.assign({}, privacyPending);
        if (v === undefined) delete p[row]; else p[row] = v;
        privacyPending = p;
    }
    ConfirmDialog {
        id: privacyAsk
        calm: true
        confirmLabel: qsTr("Confirm")
        onConfirmed: (payload) => {
            root.setPrivacyPending(payload.row, payload.on);
            Devices.switchPrivacyMode(payload.row, payload.on);
        }
    }
    Connections {
        target: Devices
        function onPrivacyModeSwitched(row, on, ok) {
            root.setPrivacyPending(row, undefined);
            if (!ok)
                root.toastRequested(on ? qsTr("Failed to set Privacy Mode")
                                       : qsTr("Privacy Mode couldn't be turned off. Try again in a while."));
        }
        function onPirSwitched(row, on, ok) {
            root.setPirPending(row, false);
            if (!ok)
                root.toastRequested(qsTr("Operation failed."));
        }
    }

    // Collapsed NVR hosts (hostId key -> true). Reassigned wholesale so the
    // bindings that read it re-evaluate (QML doesn't observe deep mutation).
    // Kept between runs as a JSON list of host ids; ids of removed hosts
    // left in it do no harm.
    Settings {
        id: sidebarStore
        category: "layout"
        property string collapsedHosts: "[]"
    }
    property var collapsed: {
        var c = {};
        try {
            var ids = JSON.parse(sidebarStore.collapsedHosts);
            if (ids && ids.length !== undefined)
                for (var i = 0; i < ids.length; ++i)
                    c[String(ids[i])] = true;
        } catch (e) {
            // A hand-edited or damaged value: start with every group open.
        }
        return c;
    }
    function toggleCollapse(key) {
        var c = Object.assign({}, collapsed);
        if (c[key])
            delete c[key];
        else
            c[key] = true;
        collapsed = c;
        sidebarStore.collapsedHosts = JSON.stringify(Object.keys(c));
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 18
            Layout.rightMargin: 12
            Layout.topMargin: 16
            Layout.bottomMargin: 10
            Text {
                text: qsTr("DEVICES")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                font.weight: Font.DemiBold
                font.letterSpacing: 0.9
            }
            Item { Layout.fillWidth: true }
            Rectangle {
                width: 28
                height: 28
                radius: 8
                color: addArea.containsMouse ? Theme.accentDim : Theme.surfaceAlt
                border.color: addArea.containsMouse ? Theme.accent : Theme.border
                Text {
                    anchors.centerIn: parent
                    text: "+"
                    color: Theme.text
                    font.pixelSize: 17
                }
                MouseArea {
                    id: addArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.addRequested()
                }
            }
        }

        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            model: Devices
            clip: true
            spacing: 2

            // Group channels under their host. The header renders only for NVRs
            // (a standalone camera is its own host — no redundant parent row).
            section.property: "hostId"
            section.criteria: ViewSection.FullString
            section.delegate: Rectangle {
                id: nvrHeader
                required property string section
                // hostInfo() is a plain call, not a notifyable property, so a
                // bare `host: Devices.hostInfo(...)` binding would go stale on
                // model changes. Drive it off BOTH `section` (so a reused section
                // delegate re-reads for its new host — the stuck-"connecting"
                // header after a remove+re-add) AND `_rev`, bumped on every model
                // change (so counts/status track a live host). An EMPTY map is
                // returned for a section whose rows are momentarily absent
                // mid-swap; it is truthy, so every `host ? host.x : …` guard
                // slipped through and read undefined fields ("undefined ·
                // undefined/undefined cameras"). Normalise empty to null so the
                // guards hide the header cleanly instead.
                property int _rev: 0
                readonly property var host: {
                    _rev; // re-evaluate on any model change
                    var h = Devices.hostInfo(parseInt(section));
                    return (h && h.channelCount !== undefined) ? h : null;
                }
                property bool isNvr: host && host.kind === "nvr"
                readonly property bool inTrouble:
                    host && (host.problem === "unreachable" || host.problem === "auth"
                             || host.problem === "locked" || host.problem === "denied"
                             || host.problem === "refused")
                Connections {
                    target: Devices
                    function onDataChanged() { nvrHeader._rev++; }
                    function onCountChanged() { nvrHeader._rev++; }
                    function onRowsInserted() { nvrHeader._rev++; }
                    function onRowsRemoved() { nvrHeader._rev++; }
                    function onModelReset() { nvrHeader._rev++; }
                }
                width: ListView.view.width
                // Grow with the host row rather than assuming a fixed height;
                // the list has to reserve that height before the first channel
                // is laid out or the header paints over it at large font sizes.
                height: isNvr ? Math.max(62, headerColumn.implicitHeight + 24) + 10 : 0
                // ListView drives section-item visibility itself and forces it
                // back on, so `visible: isNvr` alone doesn't hide a standalone
                // camera's header — it stayed shown at height 0 and its content
                // overflowed onto the camera row below. Clip, and gate the
                // content and input on isNvr directly.
                visible: isNvr
                clip: true
                color: "transparent"
                onIsNvrChanged: if (ListView.view) ListView.view.forceLayout()

                // The NVR as a card, like the Settings page's NVR card.
                Rectangle {
                    visible: nvrHeader.isNvr
                    anchors.fill: parent
                    anchors.bottomMargin: 6
                    anchors.topMargin: 4
                    radius: 10
                    color: nvrHover.hovered ? Theme.surfaceAlt : Theme.surface
                    border.color: nvrHeader.inTrouble ? Theme.dangerBorder : Theme.border
                }
                RowLayout {
                    visible: nvrHeader.isNvr
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    anchors.topMargin: 4
                    anchors.bottomMargin: 6
                    spacing: 10
                    Rectangle {
                        implicitWidth: 38; implicitHeight: 38; radius: 8
                        color: Theme.nvrTile
                        Layout.alignment: Qt.AlignVCenter
                        IconImage {
                            anchors.centerIn: parent
                            source: "qrc:/icons/ui/nav-storage.png"
                            sourceSize: Qt.size(20, 20)
                            color: nvrHeader.host && nvrHeader.host.online ? Theme.scopeNvr : Theme.textMuted
                        }
                    }
                    ColumnLayout {
                        id: headerColumn
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 1
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Text {
                                Layout.maximumWidth: Math.ceil(implicitWidth) // layouts round down; a fraction short elides
                                Layout.fillWidth: true
                                text: nvrHeader.host ? nvrHeader.host.name : ""
                                color: Theme.text; font.pixelSize: Theme.fontTitle; font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                text: nvrHeader.host ? nvrHeader.host.addr : ""
                                color: Theme.textMuted; font.pixelSize: Theme.fontCaption
                                Layout.alignment: Qt.AlignBaseline
                            }
                            Item { Layout.fillWidth: true }
                        }
                        Row {
                            spacing: 5
                            Rectangle {
                                width: 7; height: 7; radius: 3.5
                                anchors.verticalCenter: parent.verticalCenter
                                color: nvrHeader.host && nvrHeader.host.online ? Theme.online
                                     : nvrHeader.inTrouble ? Theme.danger : Theme.textMuted
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: nvrHeader.width - 92
                                text: {
                                    var h = nvrHeader.host;
                                    // Never string-concat a not-yet-populated host
                                    // into "undefined · undefined/undefined": show
                                    // its status (or connecting) until counts exist.
                                    if (!h || h.channelCount === undefined)
                                        return h && h.status ? h.status : qsTr("connecting…");
                                    // Lead with the problem when there is one —
                                    // "0/1 cameras" alone explains nothing.
                                    if (nvrHeader.inTrouble)
                                        return h.status;
                                    return h.model + " · " + h.onlineCount
                                           + "/" + h.channelCount + qsTr(" online");
                                }
                                color: nvrHeader.inTrouble ? Theme.dangerText : Theme.textMuted
                                font.pixelSize: Theme.fontSmall
                                elide: Text.ElideRight
                            }
                        }
                    }
                    Text {
                        text: "▾"
                        rotation: root.collapsed[nvrHeader.section] ? -90 : 0
                        Behavior on rotation { NumberAnimation { duration: 120 } }
                        color: Theme.textMuted; font.pixelSize: 12
                        Layout.alignment: Qt.AlignVCenter
                    }
                }
                HoverHandler { id: nvrHover; enabled: nvrHeader.isNvr }
                MouseArea {
                    enabled: nvrHeader.isNvr
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    // Left-click expands/collapses the camera list; only
                    // right-click brings up the management menu.
                    onClicked: (m) => {
                        if (m.button === Qt.RightButton)
                            nvrMenu.popup();
                        else
                            root.toggleCollapse(nvrHeader.section);
                    }
                }
                ThemedMenu {
                    id: nvrMenu
                    ThemedMenuItem { text: qsTr("Properties")
                               onTriggered: root.nvrProperties(nvrHeader.host) }
                    ThemedMenuItem { text: qsTr("Settings")
                               onTriggered: root.openSettings(nvrHeader.host.firstRow) }
                    ThemedMenuSeparator {}
                    ThemedMenuItem { text: qsTr("Reconnect")
                               onTriggered: Devices.reconnect(nvrHeader.host.firstRow) }
                    ThemedMenuItem { text: qsTr("Update credentials…")
                               onTriggered: credsDialog.openFor(nvrHeader.host.firstRow) }
                    ThemedMenuSeparator {}
                    ThemedMenuItem { text: qsTr("Reboot NVR")
                               enabled: !!(nvrHeader.host && nvrHeader.host.isAdmin)
                               onTriggered: Devices.reboot(nvrHeader.host.firstRow) }
                    ThemedMenuItem { text: qsTr("Remove NVR")
                               onTriggered: Devices.removeDevice(nvrHeader.host.firstRow) }
                }
            }

            delegate: Rectangle {
                id: camRow
                required property int index
                required property string name
                required property string addr
                required property string status
                required property string model
                required property string kind
                required property int hostId
                required property bool online
                required property int batteryPercent
                required property bool batteryCharging
                required property string problem
                required property int rotationOverride
                required property string privacyButton
                required property string privacyAction
                required property bool privacyOn
                // The model shows a switch's target at once and keeps it for
                // up to 10 s against stale reports (applyState), so does the
                // status.
                readonly property bool privacyShownOn: privacyButton === "on"
                readonly property bool privacyListOn: online && (privacyAction === "privacy"
                                                                 && privacyButton !== "hide"
                                                                 ? privacyButton === "on" : privacyOn)

                // A problem that needs the user's eyes (or just their patience):
                // red dot + red status, unlike plain "offline" grey.
                readonly property bool inTrouble:
                    problem === "unreachable" || problem === "auth" || problem === "locked"
                    || problem === "denied" || problem === "refused"

                readonly property bool underNvr: kind === "nvr"
                readonly property bool hidden: underNvr && root.collapsed[hostId] === true

                width: ListView.view.width
                // Let the row grow with the system font instead of clipping the
                // name and status into each other at high font scales.
                height: hidden ? 0 : Math.max(50, rowColumn.implicitHeight + 14)
                visible: !hidden
                clip: true
                color: "transparent"

                // Cameras under an NVR hang off a thin guide line, indented.
                Rectangle {
                    visible: camRow.underNvr && !camRow.hidden
                    x: 18; y: -2; width: 1; height: parent.height + 4
                    color: Theme.border
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.leftMargin: camRow.underNvr ? 26 : 0
                    radius: 8
                    color: delegateArea.containsMouse ? Theme.navActive : "transparent"
                }

                RowLayout {
                    // Above the row's MouseArea, so the privacy button gets
                    // its taps; the texts don't take the mouse.
                    z: 1
                    anchors.fill: parent
                    anchors.leftMargin: camRow.underNvr ? 38 : 12
                    anchors.rightMargin: 10
                    anchors.topMargin: 7
                    anchors.bottomMargin: 7
                    spacing: 10

                    IconImage {
                        source: "qrc:/icons/ui/nav-video.png"
                        sourceSize: Qt.size(18, 18)
                        color: camRow.online ? Theme.scopeCamera : Theme.textMuted
                        Layout.alignment: Qt.AlignVCenter
                    }
                    ColumnLayout {
                        id: rowColumn
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Text {
                                Layout.maximumWidth: Math.ceil(implicitWidth) // layouts round down; a fraction short elides
                                Layout.fillWidth: true
                                text: name
                                color: Theme.text
                                font.pixelSize: Theme.fontTitle
                                elide: Text.ElideRight
                            }
                            // The device's address, so cameras with similar names
                            // can be told apart. Not for stream rows (a full URL
                            // may embed credentials) or NVR channels (the header
                            // shows the NVR's address).
                            Text {
                                visible: camRow.kind === "camera"
                                text: camRow.addr
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                                Layout.alignment: Qt.AlignBaseline
                            }
                            Item { Layout.fillWidth: true }
                        }
                        Row {
                            spacing: 5
                            Rectangle {
                                width: 7; height: 7; radius: 3.5
                                anchors.verticalCenter: parent.verticalCenter
                                color: online ? Theme.online
                                     : camRow.inTrouble ? Theme.danger : Theme.textMuted
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.min(implicitWidth, camRow.width - 80)
                                readonly property string shownStatus: camRow.privacyListOn ? qsTr("Privacy Mode") : status
                                text: camRow.underNvr ? shownStatus
                                    : (model.length > 0 ? model + " · " + shownStatus : shownStatus)
                                color: camRow.inTrouble ? Theme.dangerText : Theme.textMuted
                                font.pixelSize: Theme.fontSmall
                                elide: Text.ElideRight
                            }
                        }
                    }

                    // Privacy button: selected = on; the PIR switch has its
                    // own picture (ours is the detection icon).
                    Rectangle {
                        visible: camRow.privacyButton !== "hide"
                        Layout.alignment: Qt.AlignVCenter
                        width: 24; height: 24; radius: 12
                        color: camRow.privacyShownOn ? Theme.accent
                             : privacyHover.hovered ? Theme.surfaceAlt : Theme.surface
                        border.color: Theme.border
                        opacity: root.switching ? 0.6 : 1.0
                        IconImage {
                            anchors.centerIn: parent
                            source: camRow.privacyAction === "pir" ? "qrc:/icons/ui/nav-detection.png"
                                                                   : "qrc:/icons/ui/lock.png"
                            sourceSize: Qt.size(14, 14)
                            color: camRow.privacyShownOn ? "white" : Theme.textMuted
                        }
                        ToolTip.visible: privacyHover.hovered
                        ToolTip.text: camRow.privacyAction === "pir" ? qsTr("PIR Motion Sensor") : qsTr("Privacy Mode")
                        HoverHandler { id: privacyHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler {
                            onTapped: {
                                if (root.switching)
                                    return;
                                var on = !camRow.privacyShownOn;
                                if (camRow.privacyAction === "pir") {
                                    root.setPirPending(camRow.index, true);
                                    Devices.switchPir(camRow.index, on);
                                    return;
                                }
                                privacyAsk.payload = { row: camRow.index, on: on };
                                privacyAsk.title = on ? qsTr("Enable Privacy Mode?") : qsTr("Turn Off Privacy Mode?");
                                privacyAsk.message = on
                                    ? qsTr("The camera stops watching, alerting and recording, and there's no live picture. Old recordings and device details stay available, and the doorbell still tells you when it rings.")
                                    : qsTr("The camera watches, alerts and records again, and the live picture is back.");
                                privacyAsk.open();
                            }
                        }
                    }

                    // Battery badge (battery/solar cameras only).
                    Row {
                        visible: batteryPercent >= 0
                        spacing: 3
                        Text {
                            text: batteryCharging ? "⚡" : ""
                            color: Theme.online
                            font.pixelSize: Theme.fontCaption
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Rectangle {
                            width: 22; height: 11; radius: 2
                            border.color: Theme.textMuted
                            color: "transparent"
                            anchors.verticalCenter: parent.verticalCenter
                            Rectangle {
                                anchors.left: parent.left
                                anchors.leftMargin: 1
                                anchors.verticalCenter: parent.verticalCenter
                                height: 7
                                width: Math.max(1, (parent.width - 2) * batteryPercent / 100)
                                radius: 1
                                color: batteryPercent > 20 ? Theme.online : Theme.danger
                            }
                            Rectangle { // terminal
                                anchors.left: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 2; height: 5; color: Theme.textMuted
                            }
                        }
                        Text {
                            text: batteryPercent + "%"
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontCaption
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }
                // Dragged into a Live View cell to put this camera there. Lives in
                // the window overlay so the list delegate's clip doesn't cut it off.
                Item {
                    id: camDrag
                    parent: Window.contentItem
                    width: 190
                    height: 56
                    visible: Drag.active
                    z: 100
                    Drag.active: false
                    Drag.keys: ["reolink/camera"]
                    Drag.hotSpot: Qt.point(width / 2, height / 2)
                    property int deviceRow: camRow.index
                    property int sourcePane: -1   // not from the grid

                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.radius
                        color: Theme.surface
                        border.color: Theme.accent
                        border.width: 2
                        opacity: 0.95
                        Text {
                            anchors.centerIn: parent
                            width: parent.width - 16
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            text: camRow.name
                            color: Theme.text
                            font.pixelSize: Theme.fontSmall
                        }
                    }
                }

                MouseArea {
                    id: delegateArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    // Only claim the gesture once it's clearly a sideways drag,
                    // so flicking the list vertically still scrolls it.
                    preventStealing: dragging

                    property real pressX: 0
                    property real pressY: 0
                    property bool dragging: false

                    // Left-click opens the camera full-size in Live View;
                    // right-click opens its management menu.
                    onClicked: (m) => {
                        if (dragging)   // the release that ended a drag isn't a click
                            return;
                        if (m.button === Qt.RightButton)
                            camMenu.popup();
                        else
                            root.deviceClicked(camRow.index);
                    }
                    onPressed: (m) => { pressX = m.x; pressY = m.y; dragging = false; }
                    onPositionChanged: (m) => {
                        if (!(m.buttons & Qt.LeftButton))
                            return;
                        var dx = m.x - pressX;
                        var dy = m.y - pressY;
                        // Horizontal intent starts a drag; vertical belongs to the list.
                        if (!dragging && Math.abs(dx) > Theme.dragThreshold
                            && Math.abs(dx) > Math.abs(dy)) {
                            dragging = true;
                            camDrag.Drag.active = true;
                        }
                        if (dragging) {
                            var p = mapToItem(camDrag.parent, m.x, m.y);
                            camDrag.x = p.x - camDrag.width / 2;
                            camDrag.y = p.y - camDrag.height / 2;
                        }
                    }
                    onReleased: {
                        if (!dragging)
                            return;
                        camDrag.Drag.drop();
                        camDrag.Drag.active = false;
                    }
                    onCanceled: {
                        if (!dragging)
                            return;
                        camDrag.Drag.active = false;
                        dragging = false;
                    }
                }

                ThemedMenu {
                    id: camMenu
                    ThemedMenuItem { text: qsTr("Properties")
                               onTriggered: root.cameraProperties(camRow.index) }
                    ThemedMenuItem { text: qsTr("Settings")
                               onTriggered: root.openSettings(camRow.index) }
                    ThemedMenuSeparator {}
                    ThemedMenuItem { text: qsTr("Reconnect")
                               onTriggered: Devices.reconnect(camRow.index) }
                    ThemedMenuItem { text: qsTr("Update credentials…")
                               onTriggered: credsDialog.openFor(camRow.index) }
                    ThemedMenuSeparator {}
                    // For cameras our rotation heuristics can't know (issue #3):
                    // each click turns the view another 90° — cycle until right.
                    ThemedMenuItem {
                        text: camRow.rotationOverride !== 0
                              ? qsTr("Rotate view 90° (now %1°)").arg(camRow.rotationOverride)
                              : qsTr("Rotate view 90°")
                        onTriggered: Devices.setRotationOverride(camRow.index,
                                                                 camRow.rotationOverride + 90)
                    }
                    ThemedMenuItem {
                        visible: camRow.rotationOverride !== 0
                        height: visible ? implicitHeight : 0
                        text: qsTr("Reset rotation")
                        onTriggered: Devices.setRotationOverride(camRow.index, 0)
                    }
                    ThemedMenuSeparator {}
                    // Standalone cameras are their own host and can be removed here;
                    // an NVR's channels are managed on the NVR (remove it whole).
                    ThemedMenuItem {
                        text: camRow.underNvr ? qsTr("Remove NVR…") : qsTr("Remove device")
                        onTriggered: Devices.removeDevice(camRow.index)
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                visible: Devices.count === 0
                text: qsTr("No devices yet.\nClick + to add one.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontSmall
                horizontalAlignment: Text.AlignHCenter
            }
        }
    }

    // Fix a host's sign-in without removing and re-adding it — the recovery
    // path for the auth/locked states (which are never auto-retried, since
    // every rejected login burns the firmware's lockout counter).
    AppDialog {
        id: credsDialog
        form: true
        initialFocus: credsUser
        width: 360
        property int targetRow: -1

        function openFor(row) {
            targetRow = row;
            var info = Devices.cameraInfo(row);
            credsUser.text = info && info.username !== undefined ? info.username : "";
            credsPassword.text = "";
            credsTitle.text = qsTr("Update credentials — %1")
                .arg(info && info.hostName ? info.hostName : (info && info.addr ? info.addr : ""));
            open();
        }

        header: Item {
            implicitHeight: 44
            Text {
                id: credsTitle
                anchors.left: parent.left
                anchors.leftMargin: Theme.spacing * 2
                anchors.verticalCenter: parent.verticalCenter
                anchors.right: parent.right
                anchors.rightMargin: Theme.spacing
                elide: Text.ElideRight
                color: Theme.text
                font.pixelSize: Theme.fontTitle
                font.bold: true
            }
        }

        contentItem: ColumnLayout {
            spacing: Theme.spacing
            AppTextField {
                id: credsUser
                Layout.fillWidth: true
                placeholderText: qsTr("Username")
            }
            AppTextField {
                id: credsPassword
                Layout.fillWidth: true
                placeholderText: qsTr("New password (blank keeps the current one)")
                echoMode: TextInput.Password
            }
        }

        footer: Item {
            implicitHeight: 52
            RowLayout {
                anchors.right: parent.right
                anchors.rightMargin: Theme.spacing * 2
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing
                Rectangle {
                    implicitWidth: ccLbl.implicitWidth + 26; implicitHeight: 32; radius: Theme.radius
                    color: ccHov.hovered ? Theme.surfaceAlt : "transparent"
                    border.color: Theme.border
                    Text { id: ccLbl; anchors.centerIn: parent; text: qsTr("Cancel")
                           color: Theme.text; font.pixelSize: Theme.fontBody }
                    HoverHandler { id: ccHov }
                    TapHandler { onTapped: credsDialog.close() }
                }
                Rectangle {
                    implicitWidth: csLbl.implicitWidth + 26; implicitHeight: 32; radius: Theme.radius
                    color: csHov.hovered ? Theme.accent : Theme.accentDim
                    border.color: Theme.accent
                    Text { id: csLbl; anchors.centerIn: parent; text: qsTr("Save & reconnect")
                           color: Theme.text; font.pixelSize: Theme.fontBody }
                    HoverHandler { id: csHov }
                    TapHandler {
                        onTapped: {
                            Devices.updateCredentials(credsDialog.targetRow,
                                                      credsUser.text, credsPassword.text);
                            credsDialog.close();
                        }
                    }
                }
            }
        }
    }
}
