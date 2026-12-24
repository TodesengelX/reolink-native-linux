import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// Privacy mask editor (Baichuan cmd 52/53, the "privacyMask" feature). Masks
// are rectangles in fractions of the frame; the camera blacks them out in the
// live view and in recordings. Drag on the picture to draw one, click a mask
// to select it.
AppDialog {
    id: dlg
    width: Math.min(900, (Overlay.overlay ? Overlay.overlay.width : 900) - 80)

    property int deviceRow: -1
    property var masks: []          // [{x, y, w, h}] in 0..1
    property int maxNum: 0
    property int selected: -1
    // A camera whose reply says <separateCfg><shelter>1, and every two-lens
    // camera, has one list per lens: lens tabs, each with its own read; Save
    // writes every lens that changed.
    property bool perLens: false
    property int lens: -1
    property string note: ""
    property var store: ({})        // lens -> {masks, maxNum, orig}

    title: qsTr("Privacy masks")

    function openFor(row, cfg) {
        deviceRow = row;
        perLens = (Devices.cameraInfo(row).lensCount || 1) > 1;
        store = ({});
        lens = perLens ? 0 : -1;
        if (!perLens)
            keep(-1, cfg);
        open();
        show(lens);
    }
    function keep(l, cfg) {
        const list = (cfg && cfg.masks ? cfg.masks : []).map((m) => ({ x: m.x, y: m.y, w: m.w, h: m.h }));
        const st = Object.assign({}, store);
        st[l] = { "masks": list, "maxNum": cfg && cfg.maxNum > 0 ? cfg.maxNum : 0, "orig": JSON.stringify(list) };
        store = st;
    }
    function show(l) {
        if (l !== lens && store[lens])
            store[lens].masks = masks;
        lens = l;
        selected = -1;
        note = "";
        masks = store[l] ? store[l].masks : [];
        maxNum = store[l] ? store[l].maxNum : 0;
        if (!store[l])
            Devices.fetchFeature(deviceRow, "privacyMask", { "lens": l });
        Qt.callLater(picture.start);
    }
    onClosed: picture.stop()
    // Masks on means "normal" mode; removing every area turns the feature
    // off. The editor's size goes out as the reference.
    function save() {
        store[lens].masks = masks;
        for (const l in store) {
            if (perLens && JSON.stringify(store[l].masks) === store[l].orig)
                continue;
            const v = { "mode": store[l].masks.length > 0 ? "normal" : "disable", "masks": store[l].masks,
                        "refW": Math.round(stage.width), "refH": Math.round(stage.height) };
            if (perLens)
                v.lens = Number(l);
            Devices.writeFeature(deviceRow, "privacyMask", v);
        }
        close();
    }
    function removeSelected() {
        if (selected < 0) return;
        var m = masks.slice(); m.splice(selected, 1); masks = m; selected = -1;
    }

    Connections {
        target: Devices
        enabled: dlg.visible && dlg.perLens
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== dlg.deviceRow || name !== "privacyMask")
                return;
            if (!supported) {
                if (!dlg.store[dlg.lens])
                    dlg.note = qsTr("Couldn't read the camera's masks.");
                return;
            }
            const l = value["@lens"];
            if (l === undefined || dlg.store[l])
                return;
            dlg.keep(l, value);
            if (l === dlg.lens) {
                dlg.note = "";
                dlg.masks = dlg.store[l].masks;
                dlg.maxNum = dlg.store[l].maxNum;
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        RowLayout {
            visible: dlg.perLens
            spacing: 6
            Repeater {
                model: dlg.perLens ? [0, 1] : []
                ActionButton {
                    required property int modelData
                    text: Devices.lensName(dlg.deviceRow, modelData)
                    checkable: true
                    autoExclusive: true
                    checked: dlg.lens === modelData
                    onClicked: if (dlg.lens !== modelData) dlg.show(modelData)
                }
            }
        }
        Text {
            Layout.fillWidth: true; wrapMode: Text.WordWrap
            text: qsTr("Drag over the picture to cover an area. Covered areas are blacked out on the camera, in live view and in recordings.")
                  + (dlg.maxNum > 0 ? " " + qsTr("Up to %n areas.", "", dlg.maxNum) : "")
            color: Theme.textMuted; font.pixelSize: 12
        }

        Rectangle {
            id: stage
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(width / picture.aspect)
            color: Theme.paneBackground
            border.color: Theme.border
            clip: true

            LensPicture {
                id: picture
                anchors.fill: parent
                deviceRow: dlg.deviceRow
                lens: dlg.lens
                busy: !dlg.store[dlg.lens] && dlg.note === ""
            }

            Repeater {
                model: dlg.masks
                Rectangle {
                    required property var modelData
                    required property int index
                    x: modelData.x * stage.width; y: modelData.y * stage.height
                    width: modelData.w * stage.width; height: modelData.h * stage.height
                    color: "#d9000000"
                    border.width: 2
                    border.color: index === dlg.selected ? Theme.accent : "#80ffffff"
                    Text {
                        anchors.centerIn: parent
                        text: index + 1
                        color: "white"; font.pixelSize: 13
                    }
                }
            }
            Rectangle {
                id: rubber
                visible: false
                color: "#66000000"
                border.color: Theme.accent; border.width: 1
            }

            MouseArea {
                anchors.fill: parent
                enabled: !!dlg.store[dlg.lens]
                property point start
                property bool drawing: false
                function hit(px, py) {
                    for (var i = dlg.masks.length - 1; i >= 0; --i) {
                        var m = dlg.masks[i];
                        if (px >= m.x * width && px <= (m.x + m.w) * width
                                && py >= m.y * height && py <= (m.y + m.h) * height)
                            return i;
                    }
                    return -1;
                }
                onPressed: (e) => {
                    var i = hit(e.x, e.y);
                    if (i >= 0) { dlg.selected = i; drawing = false; return; }
                    dlg.selected = -1;
                    drawing = dlg.maxNum <= 0 || dlg.masks.length < dlg.maxNum;
                    start = Qt.point(e.x, e.y);
                    rubber.x = e.x; rubber.y = e.y; rubber.width = 0; rubber.height = 0;
                    rubber.visible = drawing;
                }
                onPositionChanged: (e) => {
                    if (!drawing) return;
                    var cx = Math.max(0, Math.min(width, e.x)), cy = Math.max(0, Math.min(height, e.y));
                    rubber.x = Math.min(start.x, cx); rubber.y = Math.min(start.y, cy);
                    rubber.width = Math.abs(cx - start.x); rubber.height = Math.abs(cy - start.y);
                }
                onReleased: {
                    if (!drawing) return;
                    drawing = false; rubber.visible = false;
                    if (rubber.width < 6 || rubber.height < 6) return;
                    var m = dlg.masks.slice();
                    m.push({ x: rubber.x / width, y: rubber.y / height,
                             w: rubber.width / width, h: rubber.height / height });
                    dlg.masks = m;
                    dlg.selected = m.length - 1;
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing

            component TxtBtn: Rectangle {
                property string text: ""
                property color edge: Theme.border
                property bool active: true
                signal clicked()
                opacity: active ? 1 : 0.4
                implicitWidth: lbl.implicitWidth + 24; implicitHeight: 32; radius: Theme.radius
                color: h.hovered && active ? Theme.surfaceAlt : "transparent"
                border.color: edge
                Text { id: lbl; anchors.centerIn: parent; text: parent.text; color: Theme.text; font.pixelSize: 12 }
                HoverHandler { id: h }
                TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: if (parent.active) parent.clicked() }
            }

            TxtBtn { text: qsTr("Delete area"); active: dlg.selected >= 0; onClicked: dlg.removeSelected() }
            TxtBtn { text: qsTr("Clear all"); active: dlg.masks.length > 0
                onClicked: { dlg.masks = []; dlg.selected = -1; } }
            Text {
                visible: dlg.maxNum > 0
                text: qsTr("%1 of %2").arg(dlg.masks.length).arg(dlg.maxNum)
                color: Theme.textMuted; font.pixelSize: 12
            }
            Text {
                Layout.fillWidth: true
                text: dlg.note
                color: Theme.dangerText; font.pixelSize: 12; wrapMode: Text.WordWrap
            }
            TxtBtn { text: qsTr("Cancel"); onClicked: dlg.close() }
            TxtBtn {
                text: qsTr("Save"); edge: Theme.accent
                active: !!dlg.store[dlg.lens]
                onClicked: dlg.save()
            }
        }
    }
}
