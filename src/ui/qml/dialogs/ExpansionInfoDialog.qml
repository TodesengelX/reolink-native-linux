import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// An expansion device's details: the DK1 dongle or a battery pack. Both: the
// info cells (Device Name with rename, Model, Firmware Ver., Hardware Ver.),
// loaded when the page has none. The dongle adds humidity / temperature and
// Operating Frequency; a pack adds the temperature banner (from
// status.temperature), battery level and temperature (cts1), the indicator
// light switch when range.supportBpLightStat, and Delete while a dongle is
// connected.
AppDialog {
    id: dlg
    form: true
    initialFocus: nameField
    width: 480

    property int row: -1
    property bool dongleConnected: false
    property var tempText: function (c) { return c + "°C"; }
    signal changed()

    property string kind: "dongle"
    property var deviceId: 0
    property var info: null
    property var status: null
    property var sensor: null
    property bool busy: false
    property bool loadFailed: false
    property string note: ""
    property bool lightBusy: false

    readonly property int nameMin: 1
    readonly property int nameMax: 31
    readonly property string whiteList: "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ[]{}-=+ ()"
    function nameError(v) {
        if (!v.trim()) return qsTr("Can't be blank");
        if (!/^(?!\s)(?!.*\s$)(?!.*\s{2,}).*$/.test(v)) return qsTr("Please enter valid characters.");
        if (v.length < nameMin) return qsTr("At least %1 characters").arg(nameMin);
        if (v.length > nameMax) return qsTr("At most %1 characters").arg(nameMax);
        for (var i = 0; i < v.length; i++)
            if (whiteList.indexOf(v[i]) < 0) return qsTr("Please enter valid characters.");
        return "";
    }

    function openFor(k, id, inf, st, sens) {
        kind = k; deviceId = id; info = inf || null; status = st || null; sensor = sens || null;
        busy = false; loadFailed = false; note = ""; lightBusy = false;
        nameField.text = info ? info.deviceName : "";
        nameErr.text = "";
        if (!info)
            reload();
        open();
    }
    function reload() {
        loadFailed = false;
        Devices.expansionDevice(row, "info", { deviceId: deviceId, deviceType: kind });
    }

    readonly property var st: status || ({})
    // C: the battery icon state.
    readonly property bool lowPower: (st.lowPowerState || 0) >= 1 && st.chargingStatus !== "charging"
    readonly property var banners: ({
        "highDischargeForbid": [qsTr("Stop Powering"), qsTr("Power comes back once the temperature is back to normal.")],
        "highChargeForbid": [qsTr("Stop Charging"), qsTr("Charging goes on once the temperature is back to normal.")],
        "lowDischargeForbid": [qsTr("Stop Powering"), qsTr("Power comes back once the temperature is back to normal.")],
        "lowChargeForbid": [qsTr("Stop Charging"), qsTr("Charging goes on once the temperature is back to normal.")],
        "sensorAbnormal": [qsTr("Stop Charging"), qsTr("The battery pack's temperature sensor isn't working.")]
    })
    readonly property var banner: kind === "batteryPack" && status && banners[st.temperature] ? banners[st.temperature] : null
    readonly property bool hot: st.temperature === "highDischargeForbid" || st.temperature === "highChargeForbid"

    title: kind === "dongle" ? qsTr("Expansion Devices") : qsTr("Battery Pack")

    Connections {
        target: Devices
        enabled: dlg.visible
        function onExpansionDeviceDone(r, action, res) {
            if (r !== dlg.row || res.deviceId !== dlg.deviceId) return;
            if (action === "info") {
                if (res.error) { dlg.loadFailed = true; return; }
                dlg.info = res;
                nameField.text = res.deviceName;
            } else if (action === "rename") {
                dlg.busy = false;
                if (res.ok) {
                    var i = Object.assign({}, dlg.info); i.deviceName = nameField.text; dlg.info = i;
                    dlg.note = qsTr("Setting succeeded.");
                    dlg.changed();
                } else {
                    dlg.note = qsTr("Operation failed. Please try again later.");
                }
            } else if (action === "bpLight") {
                dlg.lightBusy = false;
                if (res.ok) {
                    var s = Object.assign({}, dlg.status); s.bpLightStat = !s.bpLightStat; dlg.status = s;
                    dlg.changed();
                } else {
                    dlg.note = qsTr("Operation failed. Please try again later.");
                }
            } else if (action === "unpair") {
                dlg.busy = false;
                dlg.changed();
                if (res.ok) dlg.close();
                else dlg.note = qsTr("Operation failed. Please try again later.");
            }
        }
    }

    component Note: Text {
        Layout.fillWidth: true
        color: Theme.textMuted; font.pixelSize: 12; wrapMode: Text.WordWrap
    }

    contentItem: ColumnLayout {
        spacing: 6
        Text {
            Layout.fillWidth: true
            text: dlg.info ? dlg.info.modelName : ""
            visible: text.length > 0
            color: Theme.textMuted; font.pixelSize: 12
        }
        // the temperature banner.
        Rectangle {
            Layout.fillWidth: true
            visible: dlg.banner !== null
            color: dlg.hot ? Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.12) : Theme.surfaceAlt
            radius: 6
            implicitHeight: bannerCol.implicitHeight + 16
            ColumnLayout {
                id: bannerCol
                anchors.fill: parent; anchors.margins: 8
                spacing: 2
                Text { text: dlg.banner ? dlg.banner[0] : ""; color: dlg.hot ? Theme.danger : Theme.text; font.bold: true; font.pixelSize: 13 }
                Note { text: dlg.banner ? dlg.banner[1] : ""; color: dlg.hot ? Theme.danger : Theme.textMuted }
            }
        }
        InfoRow {
            visible: dlg.kind === "dongle"
            label: qsTr("Ambient Hum.")
            value: dlg.sensor ? Math.round(dlg.sensor.humidity || 0) + "%" : "--"
        }
        InfoRow {
            visible: dlg.kind === "dongle"
            label: qsTr("Ambient Temp.")
            value: dlg.sensor && dlg.sensor.temperature !== undefined ? dlg.tempText(dlg.sensor.temperature) : "--"
        }
        InfoRow {
            visible: dlg.kind === "batteryPack"
            label: qsTr("Battery level")
            value: dlg.st.soc !== undefined ? dlg.st.soc + "%" : "--"
        }
        InfoRow {
            visible: dlg.kind === "batteryPack"
            label: qsTr("Battery temp.")
            value: dlg.st.cts1 !== undefined ? dlg.tempText(dlg.st.cts1) : "--"
        }

        Note {
            visible: dlg.loadFailed
            text: qsTr("Failed to load. Click to try again.")
            color: Theme.danger
        }
        ActionButton { visible: dlg.loadFailed; text: qsTr("Retry"); onClicked: dlg.reload() }

        ColumnLayout {
            visible: dlg.info !== null
            Layout.fillWidth: true
            spacing: 6
            Text { text: qsTr("Device Name"); color: Theme.text; font.pixelSize: 13 }
            RowLayout {
                Layout.fillWidth: true
                AppTextField {
                    id: nameField
                    Layout.fillWidth: true
                    placeholderText: qsTr("Please input")
                    maximumLength: dlg.nameMax
                    enabled: !dlg.busy
                    onTextEdited: nameErr.text = ""
                }
                ActionButton {
                    text: qsTr("Save")
                    enabled: !dlg.busy && dlg.info !== null && nameField.text !== dlg.info.deviceName
                    onClicked: {
                        var e = dlg.nameError(nameField.text);
                        nameErr.text = e;
                        if (e) return;
                        dlg.busy = true; dlg.note = "";
                        Devices.expansionDevice(dlg.row, "rename",
                                                { deviceId: dlg.deviceId, deviceType: dlg.kind, name: nameField.text });
                    }
                }
            }
            Note { id: nameErr; visible: text.length > 0; color: Theme.danger }
            Note { text: qsTr("1 to 31 characters: English letters, digits, spaces and [] {} - = + only.") }
            InfoRow { label: qsTr("Model"); value: dlg.info ? dlg.info.modelName : "" }
            InfoRow { label: qsTr("Firmware Ver."); value: dlg.info ? dlg.info.version : "" }
            InfoRow { label: qsTr("Hardware Ver."); value: dlg.info ? dlg.info.boardType : "" }
            InfoRow {
                visible: dlg.kind === "dongle"
                label: qsTr("Operating Frequency")
                value: dlg.sensor ? String(dlg.sensor.sub1gFreq) : ""
            }
            SwitchRow {
                visible: dlg.kind === "batteryPack" && dlg.st.supportBpLightStat === true
                label: qsTr("Indicator light")
                hint: qsTr("When off, the light stays dark at all times: while charging, when full, and with the camera connected.")
                checked: dlg.st.bpLightStat === true
                enabledCtl: !dlg.lightBusy
                onCommit: (v) => {
                    dlg.lightBusy = true; dlg.note = "";
                    Devices.expansionDevice(dlg.row, "bpLight", { deviceId: dlg.deviceId, on: v });
                }
            }
        }
        Note { visible: dlg.note.length > 0; text: dlg.note }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            ActionButton {
                visible: dlg.kind === "batteryPack" && dlg.dongleConnected
                danger: true
                enabled: !dlg.busy
                text: qsTr("Delete")
                onClicked: delConfirm.open()
            }
            Item { Layout.fillWidth: true }
            ActionButton { text: qsTr("Close"); onClicked: dlg.close() }
        }
    }

    ConfirmDialog {
        id: delConfirm
        title: qsTr("Confirm Deletion?")
        message: qsTr("The camera and the battery pack will no longer be paired.")
        confirmLabel: qsTr("OK")
        onConfirmed: {
            dlg.busy = true; dlg.note = "";
            Devices.expansionDevice(dlg.row, "unpair", { deviceId: dlg.deviceId });
        }
    }
}
