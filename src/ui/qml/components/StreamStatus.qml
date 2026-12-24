import QtQuick
import QtQuick.Controls
import ReolinkApp

// The status block over a camera picture that isn't playing, shared by live
// panes and pop-out windows: the camera's name, a spinner while connecting,
// a headline (red for an error), the player's own reason underneath, a hint
// and a Retry button. The owner works out the texts, except for a refused
// login (authKind), whose headline and hint are the same everywhere.
Column {
    id: status
    property string title: ""
    property bool busy: false
    property string headline: ""
    property bool isError: false
    property string detail: ""   // dropped when compact or when it repeats the headline
    property string hint: ""
    property bool retryVisible: false
    property bool compact: false // a small pane: no detail line, short hints
    // A refused login (streamretry::AuthKind, StreamPlayer.authKind /
    // Devices.streamAuthState): 1 password, 2 locked, 3 denied (406),
    // 4 refused too often, 5 this stream refused (RTSP/HTTP 403). It replaces
    // the headline and hint; locked offers no Retry (it only extends the
    // lockout).
    property int authKind: 0
    signal retryClicked()

    readonly property string shownHeadline: {
        switch (authKind) {
        case 1: return qsTr("Login rejected");
        case 2: return qsTr("Account locked");
        case 3: return qsTr("Login denied");
        case 4: return qsTr("Login refused");
        case 5: return qsTr("Access denied");
        default: return headline;
        }
    }
    readonly property string shownHint: {
        switch (authKind) {
        case 1: return compact ? qsTr("Check the password.") : qsTr("Check the password saved for this device.");
        case 2: return compact ? qsTr("Try again later.") : qsTr("Too many failed logins. Try again later.");
        case 3: return compact ? "" : qsTr("The device denied this login.");
        case 4: return compact ? qsTr("Try again later.") : qsTr("The device keeps refusing the login. Try again later.");
        case 5: return compact ? "" : qsTr("The device refused this stream.");
        default: return hint;
        }
    }

    spacing: Theme.spacing / 2

    Text {   // which camera this is, in every state
        visible: status.title !== ""
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        text: status.title
        color: Theme.text
        font.pixelSize: Theme.paneTitleSize
        font.bold: true
    }
    BusyIndicator {
        anchors.horizontalCenter: parent.horizontalCenter
        running: status.busy
        visible: running
        width: 28
        height: 28
    }
    Text {
        visible: text !== ""
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        color: status.isError ? Theme.dangerText : Theme.textMuted
        font.pixelSize: Theme.paneTextSize
        text: status.shownHeadline
    }
    Text {   // the player's own reason, small, for a bug report
        visible: !status.compact && status.detail !== ""
                 && status.detail.toLowerCase() !== status.shownHeadline.toLowerCase()
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        text: status.detail
        color: Theme.textMuted
        font.pixelSize: Theme.paneDetailSize
    }
    Text {
        visible: status.shownHint !== ""
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        text: status.shownHint
        color: Theme.textMuted
        font.pixelSize: Theme.paneDetailSize
    }
    ActionButton {
        visible: status.retryVisible && status.authKind !== 2
        enabled: !cooldown.running
        anchors.horizontalCenter: parent.horizontalCenter
        text: qsTr("Retry")
        onClicked: {
            cooldown.restart();
            status.retryClicked();
        }
    }
    Timer { id: cooldown; interval: Theme.paneRetryCooldownMs }
}
