import QtQuick
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// IO alarms: the host's alarm input and output ports (features ioIn / ioOut,
// cmds 401-404). Two sub-headers; each port has Alarm Status (Normally Open /
// Normally Closed) and Alarm Name (1-31 characters) rows. The number row is a
// read-only "A<n" / "A>n".
SettingsCard {
    id: io
    readonly property var inF: page.feat("ioIn")
    readonly property var outF: page.feat("ioOut")
    readonly property var rng: (inF && inF.range) || (outF && outF.range) || ({})
    readonly property var inItems: inF && inF.items ? inF.items : []
    readonly property var outItems: outF && outF.items ? outF.items : []
    visible: inItems.length > 0 || outItems.length > 0
    title: rng.nvr === true ? qsTr("NVR Alarm IO") : qsTr("Alarm IO")
    description: qsTr("Lets a sensor or alarm wired to the IO port trigger this device.")

    function write(feature, items, index, key, v) {
        const copy = items.map(function(it) { return { status: it.status === true, name: it.name || "" }; });
        copy[index][key] = v;
        Devices.writeFeature(page.deviceRow, feature, { items: copy });
    }

    component PortRows: ColumnLayout {
        id: pr
        property string feature: ""
        property var items: []
        property int port: 0
        property string number: ""
        property string numberLabel: ""
        readonly property var item: items[port] || ({})
        Layout.fillWidth: true
        spacing: 0
        InfoRow { label: pr.numberLabel; value: pr.number }
        EnumRow {
            label: qsTr("Alarm Status")
            hint: qsTr("Normally open: the contact closes when something triggers it. Normally closed: the contact opens when something triggers it.")
            options: ["open", "closed"]
            labels: [qsTr("Normally Open"), qsTr("Normally Closed")]
            value: pr.item.status === true ? "open" : "closed"
            enabledCtl: page.isAdmin
            onCommit: (v) => io.write(pr.feature, pr.items, pr.port, "status", v === "open")
        }
        TextRow {
            label: qsTr("Alarm Name")
            value: pr.item.name || ""
            placeholder: qsTr("Please enter")
            maxLength: io.rng.nameMax || 31
            enabledCtl: page.isAdmin
            onCommit: (v) => {
                if (v.length < 1) return;
                io.write(pr.feature, pr.items, pr.port, "name", v);
            }
        }
    }

    SettingsSubHeader { visible: io.inItems.length > 0; text: qsTr("IO Input") }
    Repeater {
        model: io.inItems.length
        PortRows {
            required property int index
            port: index
            feature: "ioIn"
            items: io.inItems
            number: "A<" + (index + 1)
            numberLabel: qsTr("Alarm Input Channel")
        }
    }
    SettingsSubHeader { visible: io.outItems.length > 0; text: qsTr("IO Output") }
    Repeater {
        model: io.outItems.length
        PortRows {
            required property int index
            port: index
            feature: "ioOut"
            items: io.outItems
            number: "A>" + (index + 1)
            numberLabel: qsTr("Alarm Output Channel")
        }
    }
}
