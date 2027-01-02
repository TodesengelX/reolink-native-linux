import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ReolinkApp
import ReolinkApp.Core

AppDialog {
    id: dialog
    title: qsTr("Add Device")
    width: 460
    // Typing shouldn't be lost to a stray click outside; Escape or Cancel
    // still close it, also while a device is being checked (closing drops
    // the queue and a late result is ignored). Return adds.
    form: true
    initialFocus: tabs.currentIndex === 1 ? streamUrlField : addrField
    defaultButton: addBtn

    // The device is probed BEFORE anything is persisted, so a typo'd address
    // or rejected password is an inline message here — not a phantom row stuck
    // on "connecting…" in the sidebar.
    property bool testing: false
    property bool scanFinished: false // a scan has run to the end since the dialog opened
    property string errorText: ""

    // ---- Add all discovered devices with one set of credentials ----
    // Typical home setups use the same account on every camera, so typing it
    // once and adding the whole scan result saves a round per device. Devices
    // are probed one at a time (testDeviceResult carries no address, and
    // parallel sign-ins would count against every device's lockout at once);
    // the ones that pass are added, the rest are listed with the reason.
    property var bulkQueue: []      // { ip, info } from the scan
    property string bulkCurrent: ""
    // How to connect to the device being added, from its own scan result:
    // one that only answered on the native port gets port 9000, the rest
    // HTTPS. The form's HTTPS/port fields describe the address typed by hand,
    // not every scanned device (issue #56: Add all tried HTTPS on cameras
    // whose web ports were off, while adding them one by one worked).
    property bool bulkHttps: true
    property int bulkPort: 0
    property int bulkTotal: 0
    property int bulkAdded: 0
    property var bulkFailed: []
    readonly property bool bulkRunning: bulkCurrent !== ""

    function isKnownAddr(ip) {
        for (var r = 0; r < Devices.count; ++r) {
            var c = Devices.cameraInfo(r);
            if (c && c.addr === ip)
                return true;
        }
        return false;
    }
    function newDiscovered() {
        var out = [];
        Devices.count; // re-evaluate bindings when devices are added
        for (var i = 0; i < discoveredModel.count; ++i) {
            var d = discoveredModel.get(i);
            if (!isKnownAddr(d.ip))
                out.push({ ip: d.ip, info: d.info });
        }
        return out;
    }
    function addAllFound() {
        if (testing)
            return;
        errorText = "";
        if (userField.text.trim().length === 0) {
            errorText = qsTr("Enter the username.");
            return;
        }
        bulkQueue = newDiscovered();
        bulkTotal = bulkQueue.length;
        bulkAdded = 0;
        bulkFailed = [];
        bulkNext();
    }
    function bulkNext() {
        if (bulkQueue.length === 0) {
            bulkCurrent = "";
            testing = false;
            if (bulkFailed.length === 0) {
                dialog.close();
            } else {
                errorText = qsTr("%1 of %2 devices added. Not added:").arg(bulkAdded).arg(bulkTotal)
                          + "\n" + bulkFailed.join("\n");
            }
            return;
        }
        var q = bulkQueue.slice();
        var next = q.shift();
        bulkQueue = q;
        bulkHttps = next.info !== "baichuan";
        bulkPort = next.info === "baichuan" ? 9000 : 0;
        bulkCurrent = next.ip;
        testing = true;
        Devices.testDevice(bulkCurrent, userField.text, passwordField.text, bulkHttps, bulkPort);
    }
    function problemText(problem, message) {
        if (problem === "transport") return qsTr("not reachable");
        if (problem === "auth") return qsTr("sign-in rejected");
        if (problem === "locked") return qsTr("account locked");
        if (problem === "denied") return qsTr("sign-in denied");
        if (problem === "refused") return qsTr("sign-in refused");
        return message;
    }

    function tryAdd() {
        if (testing)
            return;
        errorText = "";
        if (tabs.currentIndex === 1) {
            if (streamUrlField.text.trim().length === 0) {
                errorText = qsTr("Enter a stream URL or file path.");
                return;
            }
            Devices.addStreamUrl(streamNameField.text, streamUrlField.text);
            dialog.close();
            return;
        }
        if (addrField.text.trim().length === 0) {
            errorText = qsTr("Enter the device's IP address or hostname.");
            return;
        }
        if (userField.text.trim().length === 0) {
            errorText = qsTr("Enter the username.");
            return;
        }
        testing = true;
        Devices.testDevice(addrField.text.trim(), userField.text, passwordField.text,
                           httpsCheck.checked,
                           portField.text.length > 0 ? parseInt(portField.text) : 0);
    }

    Connections {
        target: Devices
        // Save the connection that worked, not the plain HTTP one typed.
        function onTestDeviceUsesHttps(port) {
            if (!dialog.visible || !dialog.testing || dialog.bulkRunning)
                return;
            httpsCheck.checked = true;
            portField.text = port === 443 ? "" : String(port);
        }
        function onTestDeviceResult(ok, message, name, model, problem) {
            if (!dialog.visible || !dialog.testing)
                return;
            if (dialog.bulkRunning) {
                if (ok) {
                    Devices.addDevice(dialog.bulkCurrent, userField.text, passwordField.text,
                                      dialog.bulkHttps, dialog.bulkPort);
                    dialog.bulkAdded++;
                } else {
                    var f = dialog.bulkFailed.slice();
                    f.push(dialog.bulkCurrent + " — " + dialog.problemText(problem, message));
                    dialog.bulkFailed = f;
                }
                dialog.bulkNext();
                return;
            }
            dialog.testing = false;
            if (ok) {
                Devices.addDevice(addrField.text.trim(), userField.text,
                                  passwordField.text, httpsCheck.checked,
                                  portField.text.length > 0 ? parseInt(portField.text) : 0);
                dialog.close();
                return;
            }
            if (problem === "transport") {
                dialog.errorText = qsTr("Can't reach %1 — check the address and port, and that the device is powered on and on your network.")
                    .arg(addrField.text.trim()) + "\n" + message;
            } else if (problem === "auth") {
                dialog.errorText = qsTr("The device rejected the sign-in: %1").arg(message);
            } else if (problem === "locked") {
                dialog.errorText = qsTr("The account is locked after too many failed sign-ins. Wait a few minutes (or reboot the device) before trying again. %1").arg(message);
            } else if (problem === "denied" || problem === "refused") {
                dialog.errorText = qsTr("The device refused the sign-in: %1").arg(message);
            } else {
                dialog.errorText = qsTr("Unexpected reply from %1 — is this a Reolink device? %2")
                    .arg(addrField.text.trim()).arg(message);
            }
        }
    }

    // Saves the other networks when they're filled in, then scans.
    function scanNetworks() {
        if (networksRow.visible) {
            if (!networksRow.valid)
                return;
            Discovery.extraSubnets = networksField.text;
        }
        Discovery.scan();
    }

    // Opens the dialog and immediately scans the network (first-run flow).
    function openAndScan() {
        tabs.currentIndex = 0;
        open();
        Discovery.scan();
    }

    header: Item {
        implicitHeight: 46
        Text {
            anchors.left: parent.left
            anchors.leftMargin: Theme.spacing * 2
            anchors.verticalCenter: parent.verticalCenter
            text: dialog.title
            color: Theme.text
            font.pixelSize: 15
            font.bold: true
        }
        Rectangle {
            anchors { bottom: parent.bottom; left: parent.left; right: parent.right
                      leftMargin: Theme.spacing; rightMargin: Theme.spacing }
            height: 1; color: Theme.border
        }
    }

    footer: Item {
        implicitHeight: 56
        Rectangle {
            anchors { top: parent.top; left: parent.left; right: parent.right
                      leftMargin: Theme.spacing; rightMargin: Theme.spacing }
            height: 1; color: Theme.border
        }
        RowLayout {
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing * 2
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.spacing
            ActionButton {
                text: qsTr("Cancel")
                onClicked: dialog.reject()
            }
            ActionButton {
                id: addBtn
                primary: !dialog.testing
                spinning: dialog.testing
                text: dialog.bulkRunning
                      ? qsTr("Adding %1 (%2/%3)…").arg(dialog.bulkCurrent)
                            .arg(dialog.bulkTotal - dialog.bulkQueue.length).arg(dialog.bulkTotal)
                      : dialog.testing ? qsTr("Checking…") : qsTr("Add")
                onClicked: dialog.tryAdd()
            }
        }
    }

    ListModel { id: discoveredModel }
    Connections {
        target: Discovery
        function onScanningChanged() {
            if (Discovery.scanning)
                discoveredModel.clear();
            else
                dialog.scanFinished = true;
        }
        function onDeviceFound(ip, info) {
            for (var i = 0; i < discoveredModel.count; i++)
                if (discoveredModel.get(i).ip === ip) return;
            discoveredModel.append({ ip: ip, info: info });
        }
    }

    component ThemedField: AppTextField {
        Layout.fillWidth: true
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        TabBar {
            id: tabs
            Layout.fillWidth: true
            background: Rectangle { color: "transparent" }

            component ThemedTab: TabButton {
                contentItem: Text {
                    text: parent.text
                    color: parent.checked ? Theme.text : Theme.textMuted
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: 13
                }
                background: Rectangle {
                    color: parent.checked ? Theme.surfaceAlt : "transparent"
                    radius: Theme.radius
                }
            }
            ThemedTab { text: qsTr("Camera / NVR") }
            ThemedTab { text: qsTr("Stream URL") }
        }

        StackLayout {
            Layout.fillWidth: true
            currentIndex: tabs.currentIndex

            ColumnLayout {
                spacing: Theme.spacing

                // ---- Auto-discovery ----
                RowLayout {
                    Layout.fillWidth: true
                    ActionButton {
                        enabled: !Discovery.scanning
                        spinning: Discovery.scanning
                        text: Discovery.scanning ? qsTr("Scanning…") : qsTr("Scan network")
                        onClicked: dialog.scanNetworks()
                    }
                    Text {
                        Layout.fillWidth: true
                        text: discoveredModel.count > 0
                            ? qsTr("%1 found — click to select").arg(discoveredModel.count)
                            : Discovery.scanning ? qsTr("Looking for Reolink devices…")
                            : dialog.scanFinished ? qsTr("No Reolink device answered — enter an address below")
                            : qsTr("or enter an address below")
                        color: Theme.textMuted
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }

                // ---- Discovered devices ----
                Rectangle {
                    Layout.fillWidth: true
                    // Grow with the results (up to 5 rows) instead of a fixed
                    // 3-row box that silently hid the 4th+ device; past that,
                    // scroll with a visible bar.
                    Layout.preferredHeight: discoveredModel.count > 0
                                            ? Math.min(discoveredModel.count, 5) * 28 + 4 : 0
                    visible: discoveredModel.count > 0
                    color: Theme.paneBackground
                    border.color: Theme.border
                    radius: 4
                    ListView {
                        anchors.fill: parent
                        anchors.margins: 2
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {
                            policy: discoveredModel.count > 5 ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                        }
                        model: discoveredModel
                        delegate: Rectangle {
                            required property string ip
                                            required property string info
                            required property int index
                            width: ListView.view.width
                            height: 28
                            color: addrField.text === ip ? Theme.accentDim
                                 : dHover.hovered ? Theme.surfaceAlt : "transparent"
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                Rectangle { width: 7; height: 7; radius: 3.5
                                            color: Theme.accent; Layout.alignment: Qt.AlignVCenter }
                                Text {
                                    text: parent.parent.ip
                                    color: Theme.text
                                    font.pixelSize: 12
                                }
                                Item { Layout.fillWidth: true }
                                Text {
                                    text: (Devices.count, dialog.isKnownAddr(parent.parent.ip))
                                          ? qsTr("already added") : qsTr("Reolink")
                                    color: Theme.textMuted
                                    font.pixelSize: 10
                                    rightPadding: 8
                                }
                            }
                            HoverHandler { id: dHover }
                            TapHandler {
                                gesturePolicy: TapHandler.ReleaseWithinBounds
                                onTapped: {
                                    addrField.text = parent.ip;
                                    if (parent.info === "baichuan") {
                                        portField.text = "9000";
                                        httpsCheck.checked = false;
                                    } else {
                                        portField.text = "";
                                        httpsCheck.checked = true;
                                    }
                                }
                            }
                        }
                    }
                }

                // ---- Add all with the credentials below ----
                RowLayout {
                    Layout.fillWidth: true
                    readonly property int newCount: (discoveredModel.count, Devices.count,
                                                     dialog.newDiscovered().length)
                    visible: newCount > 1 && !Discovery.scanning
                    ActionButton {
                        primary: true
                        enabled: !dialog.testing
                        text: qsTr("Add all %1").arg(parent.newCount)
                        onClicked: dialog.addAllFound()
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("with the username and password below")
                        color: Theme.textMuted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                }

                // Nothing found: the cameras may be on another subnet. The same
                // setting as Settings → General → Other networks to scan.
                ColumnLayout {
                    id: networksRow
                    readonly property bool valid: Discovery.subnetsValid(networksField.text)
                    Layout.fillWidth: true
                    visible: dialog.scanFinished && !Discovery.scanning && discoveredModel.count === 0
                    onVisibleChanged: if (visible) networksField.text = Discovery.extraSubnets
                    spacing: 4
                    Text {
                        text: qsTr("Other networks to scan")
                        color: Theme.text
                        font.pixelSize: 12
                    }
                    ThemedField {
                        id: networksField
                        placeholderText: "192.168.20"
                        Accessible.name: qsTr("Other networks to scan")
                        onAccepted: dialog.scanNetworks()
                    }
                    Text {
                        Layout.fillWidth: true
                        text: networksRow.valid
                            ? qsTr("For cameras on a different subnet from this computer. Separate several with commas, then scan again.")
                            : qsTr("Enter private subnets such as 192.168.20, separated by commas.")
                        color: networksRow.valid ? Theme.textMuted : Theme.scopeNvr
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                }

                // Battery cameras are the usual "why isn't it listed" (#9):
                // they sleep, and on their own speak only Baichuan over UDP,
                // which the app doesn't do yet. Through a Home Hub they work.
                Text {
                    Layout.fillWidth: true
                    visible: dialog.scanFinished && !Discovery.scanning
                    text: qsTr("Not listed? Battery cameras (the Argus series) can't be added on their own yet. Pair them with a Reolink Home Hub and add the hub instead.")
                    color: Theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }

                ThemedField {
                    id: addrField
                    placeholderText: qsTr("IP address or hostname")
                }
                ThemedField {
                    id: userField
                    placeholderText: qsTr("Username")
                    text: "admin"
                }
                ThemedField {
                    id: passwordField
                    placeholderText: qsTr("Password")
                    echoMode: TextInput.Password
                }
                RowLayout {
                    AppCheckBox {
                        id: httpsCheck
                        checked: true
                        text: qsTr("Use HTTPS")
                        Layout.alignment: Qt.AlignVCenter
                    }
                    ThemedField {
                        id: portField
                        placeholderText: qsTr("Port (default)")
                        validator: IntValidator { bottom: 1; top: 65535 }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("An NVR adds all its cameras automatically.")
                    color: Theme.textMuted
                    font.pixelSize: 11
                }
            }

            ColumnLayout {
                spacing: Theme.spacing
                ThemedField {
                    id: streamNameField
                    placeholderText: qsTr("Display name")
                }
                ThemedField {
                    id: streamUrlField
                    placeholderText: qsTr("rtsp:// or file path")
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("For testing and generic RTSP sources.")
                    color: Theme.textMuted
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                }
            }
        }

        // Why the device couldn't be added, in place — the dialog stays open
        // so the field at fault can be corrected and retried.
        Text {
            Layout.fillWidth: true
            visible: dialog.errorText.length > 0
            text: dialog.errorText
            color: Theme.danger
            font.pixelSize: 12
            wrapMode: Text.WordWrap
        }
    }

    onClosed: {
        addrField.text = "";
        passwordField.text = "";
        portField.text = "";
        streamNameField.text = "";
        streamUrlField.text = "";
        discoveredModel.clear();
        scanFinished = false;
        testing = false;
        errorText = "";
        bulkQueue = [];
        bulkCurrent = "";
    }
}
