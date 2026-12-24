import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

// - Opening reads the overview (854); until the intro was seen once it shows
//   first (with Got It, which returns here); the help button shows it again
//   without the button.
// - Home: today's filtered count ("<n> Alerts" or "No Potential Alerts found
//   yet") under "Potential Alerts" with its reset tip; when off with samples
//   stored, the disabled warning; the Alert Training switch (855 {enable},
//   kept without a read-back); the Sample Events summary ("<cur>/<max> Sample
//   Events", red when full; empty text, or a bar and Marked / Unmarked
//   counts) opening the library; "Hub-Supported Devices" ("<n> device(s)")
//   with the relearn hint, opening the device list.
// - Devices: re-reads the overview; per device its name (the channel's, else
//   "Channel 0n"), Today's Potential Alerts, Sample Events Stored (red when
//   full); "No Devices Found" when none. Not ported: the banner / hub
//   artwork, the midnight refresh by the hub's clock (we re-read on open),
//   the Beta tag styling.
AppDialog {
    id: at
    defaultButton: defaultBtn
    width: Math.min(640, (Overlay.overlay ? Overlay.overlay.width : 640) - 80)
    height: Math.min(780, (Overlay.overlay ? Overlay.overlay.height : 780) - 80)
    closePolicy: Popup.CloseOnEscape
    title: at.view === "devices" ? qsTr("Hub-Supported Devices") : qsTr("Alert Training")

    property int row: -1
    property bool isAdmin: false
    property var hostRows: []
    property string view: "home"      // home, intro, devices
    property bool introFirst: false
    property string loadState: "loading"   // loading, ready, error
    property var overview: null
    property bool switching: false
    signal toast(string message)

    Settings {
        id: prefs
        category: "alertTraining"
        property bool introductionShown: false
    }

    function nameOf(chn) {
        for (var i = 0; i < at.hostRows.length; ++i)
            if (Devices.channelOf(at.hostRows[i]) === chn) {
                var n = Devices.nameAt(at.hostRows[i]);
                if (n) return n;
            }
        return qsTr("Channel %1").arg(String(chn + 1).padStart(2, "0"));
    }
    // The wire's type names (nonmotorveh, MD...) become our names
    // (nonMotorVehicle, md...); labels people / vehicle / dogCat, else the
    // name.
    function sdkType(t) {
        var m = { "dog_cat": "dogCat", "nonmotorveh": "nonMotorVehicle", "MD": "md" };
        return m[t] !== undefined ? m[t] : t;
    }
    function typeLabel(t) {
        var s = at.sdkType(t);
        return s === "people" ? qsTr("Person") : s === "vehicle" ? qsTr("Vehicle")
             : s === "dogCat" ? qsTr("Animal") : s;
    }
    function openHome() {
        at.view = "home";
        at.loadState = "loading";
        at.open();
        Devices.fetchFeature(at.row, "aiAlarmSample");
    }
    function refresh() { Devices.fetchFeature(at.row, "aiAlarmSample"); }

    Connections {
        target: Devices
        function onFeatureLoaded(row, name, value, supported) {
            if (row !== at.row || name !== "aiAlarmSample") return;
            if (supported && value) {
                at.overview = value;
                library.overviewFailed = false;
                if (at.loadState !== "ready") {
                    at.loadState = "ready";
                    if (at.view === "home" && !prefs.introductionShown) { at.introFirst = true; at.view = "intro"; }
                    // Records the intro as seen once it shows.
                    if (at.view === "intro") prefs.introductionShown = true;
                }
            } else {
                if (at.loadState !== "ready") at.loadState = "error";
                if (library.visible) library.overviewFailed = true;
            }
        }
        function onSettingApplied(row, command, ok, error) {
            if (row !== at.row || command !== "feature:aiAlarmSampleSet" || !at.switching) return;
            at.switching = false;
            if (!ok) { at.toast(qsTr("Operation failed. Please try again.")); return; }
            if (at.overview) {
                var o = Object.assign({}, at.overview);
                o.enable = at.pendingEnable;
                at.overview = o;
            }
        }
    }
    property bool pendingEnable: false

    header: RowLayout {
        spacing: Theme.spacing
        Item { Layout.preferredWidth: Theme.spacing }
        ActionButton {
            Layout.topMargin: Theme.spacing
            visible: at.view === "devices" || (at.view === "intro" && !at.introFirst)
            flat: true
            text: "‹"
            onClicked: at.view = "home"
        }
        Label {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing
            text: at.title
            font.pixelSize: 18
            font.bold: true
            color: Theme.text
        }
        ActionButton {
            Layout.topMargin: Theme.spacing
            visible: at.view === "home" && at.loadState === "ready"
            flat: true
            text: "?"
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Alert Training")
            onClicked: { at.introFirst = false; at.view = "intro"; }
        }
        ActionButton {
            Layout.topMargin: Theme.spacing
            Layout.rightMargin: Theme.spacing
            flat: true
            text: qsTr("Close")
            onClicked: at.close()
        }
    }

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: parent.width
            spacing: Theme.spacing

            // Loading / error.
            BusyIndicator {
                Layout.alignment: Qt.AlignHCenter
                visible: at.loadState === "loading"
                running: visible
            }
            ColumnLayout {
                Layout.alignment: Qt.AlignHCenter
                visible: at.loadState === "error"
                Text { text: qsTr("Failed to load."); color: Theme.textMuted }
                ActionButton { text: qsTr("Retry"); onClicked: { at.loadState = "loading"; at.refresh(); } }
            }

            // ---- Intro ----------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                visible: at.view === "intro" && at.loadState === "ready"
                spacing: Theme.spacing
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: Theme.text
                    font.pixelSize: 14
                    text: qsTr("When on, it learns from what you mark and warns you less often for no reason.")
                }
                Repeater {
                    model: [
                        qsTr("Mark wrong alerts so that ones like them are left out."),
                        qsTr("The pictures come from this camera's alert recordings. Look through them and mark them under %1 and %2 on the Hub.").arg(qsTr("Event History")).arg(qsTr("Sample Events")),
                        qsTr("There's room for 300 false-alarm pictures per camera. After that, no new ones are kept."),
                        qsTr("What a camera learns only fits the place where it hangs. Clear it and train again after moving the camera. Taking the camera off the Hub deletes all of it.")
                    ]
                    delegate: Rectangle {
                        required property string modelData
                        Layout.fillWidth: true
                        color: Theme.surfaceAlt
                        radius: Theme.radius
                        implicitHeight: introText.implicitHeight + Theme.spacing * 2
                        Text {
                            id: introText
                            anchors.fill: parent
                            anchors.margins: Theme.spacing
                            wrapMode: Text.WordWrap
                            color: Theme.text
                            text: parent.modelData
                        }
                    }
                }
                ActionButton {
                    id: defaultBtn
                    Layout.alignment: Qt.AlignHCenter
                    visible: at.introFirst
                    primary: true
                    text: qsTr("Got It")
                    onClicked: { at.introFirst = false; at.view = "home"; }
                }
            }

            // ---- Home -----------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                visible: at.view === "home" && at.loadState === "ready" && at.overview !== null
                spacing: Theme.spacing

                SettingsCard {
                    Layout.fillWidth: true
                    title: qsTr("Potential Alerts")
                    Text {
                        readonly property int n: at.overview ? at.overview.todayFilterCount : 0
                        text: n > 0 ? qsTr("%1 Alerts").arg(n) : qsTr("No Potential Alerts found yet")
                        color: Theme.text
                        font.pixelSize: n > 0 ? 26 : 15
                        font.bold: true
                    }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: qsTr("Counts the alerts left out today. Starts from zero every day.")
                        color: Theme.textMuted
                        font.pixelSize: 12
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    visible: at.overview !== null && at.overview.enable !== true && at.overview.storeCurrent > 0
                    color: Theme.surfaceAlt
                    radius: Theme.radius
                    implicitHeight: warnText.implicitHeight + Theme.spacing * 2
                    Text {
                        id: warnText
                        anchors.fill: parent
                        anchors.margins: Theme.spacing
                        wrapMode: Text.WordWrap
                        color: Theme.text
                        text: "⚠ " + qsTr("%1 is off, so today's filtered count stands still. You can edit the Sample Events you have, but not add any.").arg(qsTr("Alert Training"))
                    }
                }
                SettingsCard {
                    Layout.fillWidth: true
                    title: qsTr("Alert Training")
                    SwitchRow {
                        label: qsTr("Alert Training")
                        hint: qsTr("Tell the Hub which alerts were wrong, and it gets better at leaving them out.")
                        enabledCtl: at.isAdmin && !at.switching
                        checked: at.overview !== null && at.overview.enable === true
                        onCommit: (v) => {
                            at.switching = true;
                            at.pendingEnable = v;
                            Devices.writeFeature(at.row, "aiAlarmSampleSet", { "enable": v });
                        }
                    }
                }
                SettingsCard {
                    id: sumCard
                    Layout.fillWidth: true
                    title: qsTr("Sample Events")
                    readonly property int cur: at.overview ? at.overview.storeCurrent : 0
                    readonly property int mk: at.overview ? at.overview.storeMarked : 0
                    readonly property int mx: at.overview ? at.overview.storeMax : 0
                    readonly property bool full: sumCard.mx > 0 && sumCard.cur >= sumCard.mx
                    Text {
                        visible: sumCard.cur > 0
                        text: qsTr("%1/%2 Sample Events").arg(sumCard.cur).arg(sumCard.mx)
                        color: sumCard.full ? Theme.dangerText : Theme.textMuted
                    }
                    Text {
                        visible: sumCard.cur === 0
                        text: qsTr("No Sample Events added")
                        color: Theme.textMuted
                    }
                    Rectangle {
                        visible: sumCard.cur > 0
                        Layout.fillWidth: true
                        implicitHeight: 8
                        radius: 4
                        color: Theme.toggleOff
                        Row {
                            anchors.fill: parent
                            Rectangle { height: parent.height; radius: 4; color: Theme.accent; width: sumCard.mx > 0 ? parent.width * sumCard.mk / sumCard.mx : 0 }
                            Rectangle { height: parent.height; radius: 4; color: "#ff8a00"; width: sumCard.mx > 0 ? parent.width * (sumCard.cur - sumCard.mk) / sumCard.mx : 0 }
                        }
                    }
                    RowLayout {
                        visible: sumCard.cur > 0
                        spacing: Theme.spacing * 2
                        Text { text: qsTr("Marked") + "  " + sumCard.mk; color: Theme.accent; font.bold: true }
                        Text { text: qsTr("Unmarked") + "  " + (sumCard.cur - sumCard.mk); color: "#ff8a00"; font.bold: true }
                    }
                    ActionRow {
                        label: qsTr("Sample Events")
                        button: qsTr("Open")
                        onClicked: library.openLibrary()
                    }
                }
                SettingsCard {
                    Layout.fillWidth: true
                    title: qsTr("Hub-Supported Devices")
                    ActionRow {
                        label: qsTr("Hub-Supported Devices")
                        hint: qsTr("Moved the camera? Clear what it learned and train it again.")
                        button: qsTr("%1 device(s)").arg(at.overview && at.overview.devices ? at.overview.devices.length : 0)
                        onClicked: { at.view = "devices"; at.loadState = "loading"; at.refresh(); }
                    }
                }
            }

            // ---- Supported devices ----------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                visible: at.view === "devices" && at.loadState === "ready" && at.overview !== null
                spacing: Theme.spacing
                readonly property var devs: at.overview && at.overview.devices ? at.overview.devices : []
                Text {
                    visible: parent.devs.length === 0
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("No Devices Found")
                    color: Theme.textMuted
                }
                Repeater {
                    model: parent.devs
                    delegate: SettingsCard {
                        required property var modelData
                        Layout.fillWidth: true
                        title: at.nameOf(modelData.chn)
                        InfoRow { label: qsTr("Today's Potential Alerts"); value: String(modelData.todayFilterCount) }
                        InfoRow {
                            label: qsTr("Sample Events Stored")
                            value: qsTr("%1/%2 Sample Events").arg(modelData.current).arg(modelData.max)
                                   + (modelData.max > 0 && modelData.current >= modelData.max ? "  ⚠" : "")
                        }
                    }
                }
            }
        }
    }

    AlertSampleLibraryDialog {
        id: library
        row: at.row
        overview: at.overview
        nameOf: at.nameOf
        typeLabel: at.typeLabel
        onRefreshOverview: at.refresh()
        onToast: (m) => at.toast(m)
    }
}
