import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A DeviceSettingsPage section: `page` and the page's dialogs resolve
// through the page that loads it.
CardMasonry {
    columns: page.sectionColumns
    ready: page.sectionLoaded
    settleKey: page.readScope
    id: usersRoot
    spacing: 16
    readonly property bool bc: page.host.transport === "baichuan"
                               || !page.featuresLoaded(["userCfg"]) || page.feat("userCfg") !== null
    readonly property var cfg: page.feat("userCfg")
    readonly property var rng: cfg && cfg.range ? cfg.range : ({})
    readonly property var list: cfg && cfg.user ? cfg.user : []
    readonly property var online: {
        var o = page.feat("onlineUsers");
        return o && o.onlineUser ? o.onlineUser : [];
    }
    readonly property var lock: page.feat("loginLock")
    readonly property string login: Devices.loginUserAt(page.deviceRow)
    // "super" is the account named admin, else the login user's level.
    readonly property string role: {
        for (var i = 0; i < list.length; i++)
            if (list[i].userName === login)
                return login === "admin" ? "super" : list[i].userLevel;
        return "normal";
    }
    readonly property bool isSuper: role === "super"
    // a Home Hub gives the group to psd-super alone.
    readonly property bool shown: bc && !(rng.homeHub === true && !isSuper)
    readonly property bool isAdminRole: role === "admin"
    // Multi = user.ver >= 1 && (!deviceShare || !onlyAdmin), onlyAdmin =
    // "admin" is the sole user.
    readonly property bool onlyAdmin: list.length === 1 && list[0].userName === "admin"
    readonly property bool multiUser: rng.multiUser === true
                                      && !(rng.deviceShare === true && isSuper && onlyAdmin)
    function usersOf(section) {
        var out = [];
        for (var i = 0; i < list.length; i++) {
            var u = list[i];
            if (u.userLevel !== section) continue;
            // A non-super admin sees only their own admin entry.
            if (section === "admin" && !isSuper && u.userName !== login) continue;
            out.push(u);
        }
        return out;
    }
    function ipsOf(name) {
        var out = [];
        for (var i = 0; i < online.length; i++)
            if (online[i].userName === name && online[i].ipAddress !== "" && online[i].ipAddress !== "unknow")
                out.push(online[i].ipAddress);
        return out;
    }
    function isOnline(name) {
        for (var i = 0; i < online.length; i++)
            if (online[i].userName === name && online[i].onlineState) return true;
        return false;
    }
    function openAdd(section) {
        if (list.length >= (rng.maxUsers || 20)) {
            page.saveState = "error";
            page.saveError = qsTr("There's no room for another account.");
            return;
        }
        bcUserDialog.mode = "add";
        bcUserDialog.userLevel = section;
        bcUserDialog.target = null;
        bcUserDialog.users = list;
        bcUserDialog.range = rng;
        bcUserDialog.open();
    }
    function openPassword(user) {
        var own = user.userName === login;
        bcUserDialog.mode = "password";
        bcUserDialog.target = user;
        bcUserDialog.verifyCurrent = own;
        bcUserDialog.updateLocal = own;
        bcUserDialog.users = list;
        bcUserDialog.range = rng;
        bcUserDialog.open();
    }
    function confirmDelete(name) {
        var l = [];
        for (var i = 0; i < list.length; i++) {
            var u = { userName: list[i].userName, userLevel: list[i].userLevel };
            if (u.userName === name) u.action = "delete";
            l.push(u);
        }
        page.confirmFeature("", qsTr("Nobody can log in with this account any more. Delete it?"),
                            "", qsTr("Yes"), "userCfg", { "user": l });
        confirmDialog.cancelLabel = qsTr("No");
    }

    SettingsCard {
        visible: usersRoot.shown && page.isAdmin && usersRoot.lock !== null && usersRoot.lock.loginLock !== -1
        title: qsTr("Illegal Login Lockout")
        SwitchRow {
            label: qsTr("Illegal Login Lockout")
            hint: qsTr("Too many wrong passwords within 3 minutes lock the camera for a few minutes.")
            checked: usersRoot.lock !== null && usersRoot.lock.loginLock === 1
            onCommit: (v) => Devices.writeFeature(page.deviceRow, "loginLock", { "loginLock": v ? 1 : 0 })
        }
    }

    // Single-account devices.
    SettingsCard {
        visible: usersRoot.shown && page.isAdmin && usersRoot.cfg !== null && !usersRoot.multiUser
        title: qsTr("User Management")
        ActionRow {
            label: qsTr("Change Password")
            hint: usersRoot.login
            button: qsTr("Change Password")
            // {userName: login, userLevel: login}.
            onClicked: usersRoot.openPassword({ userName: usersRoot.login, userLevel: usersRoot.login })
        }
    }

    Repeater {
        model: usersRoot.shown && usersRoot.cfg !== null && usersRoot.multiUser
               ? ["admin", "normal"] : []
        SettingsCard {
            id: sec
            required property string modelData
            readonly property var users: usersRoot.usersOf(modelData)
            visible: modelData === "normal" || usersRoot.isSuper || usersRoot.isAdminRole
            title: modelData === "admin" ? qsTr("Administrator") : qsTr("User")
            description: modelData === "admin"
                ? qsTr("An administrator can do everything, including changing settings and accounts.")
                : qsTr("A user can watch and change their own password, but not the settings.")
            Repeater {
                model: sec.users
                ColumnLayout {
                    id: urow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 0
                    SettingsItem {
                        label: urow.modelData.userName
                        tag: urow.modelData.userName === usersRoot.login ? qsTr("current") : ""
                        hint: usersRoot.isOnline(urow.modelData.userName) ? qsTr("Online") : ""
                        ActionButton {
                            // Super deletes anyone but admin; an admin
                            // deletes normal users.
                            visible: (usersRoot.isSuper && urow.modelData.userName !== "admin")
                                     || (usersRoot.isAdminRole && urow.modelData.userLevel === "normal")
                            text: qsTr("Delete")
                            danger: true
                            onClicked: usersRoot.confirmDelete(urow.modelData.userName)
                        }
                        ActionButton {
                            text: qsTr("Change Password")
                            onClicked: usersRoot.openPassword(urow.modelData)
                        }
                    }
                    Repeater {
                        model: usersRoot.ipsOf(urow.modelData.userName)
                        InfoRow {
                            required property string modelData
                            label: qsTr("IP Address")
                            value: modelData
                        }
                    }
                }
            }
            ActionRow {
                visible: usersRoot.isSuper || (usersRoot.isAdminRole && sec.modelData === "normal")
                label: sec.modelData === "normal" ? qsTr("Add User") : qsTr("Add Admin")
                button: sec.modelData === "normal" ? qsTr("Add User") : qsTr("Add Admin")
                onClicked: usersRoot.openAdd(sec.modelData)
            }
        }
    }

    Item {
        // Its cards go straight into the section's columns (CardMasonry).
        readonly property bool masonryGroup: true
        id: usersCol
        visible: !usersRoot.bc
        Layout.fillWidth: true
        readonly property var users: page.val("GetUser","User") || []
        SettingsCard {
            title: qsTr("Accounts")
            description: page.isNvr ? qsTr("Who can sign in to this NVR, from any app.")
                                    : qsTr("Who can sign in to this camera, from any app.")
            InfoRow { visible: usersCol.users.length === 0
                      label: page.fetched ? qsTr("No accounts reported.") : qsTr("Loading…") }
            Repeater {
                model: usersCol.users
                SettingsItem {
                    id: userRow
                    required property var modelData
                    property bool confirming: false
                    label: modelData.userName || "—"
                    hint: (modelData.level === "admin" ? qsTr("Administrator") : qsTr("Viewer"))
                          + (modelData.userName === page.camera.username ? qsTr(" · the account Reolink Client uses") : "")
                    ActionButton { text: qsTr("Change password…"); enabled: page.isAdmin
                                   onClicked: page.openUserDialog("password", userRow.modelData.userName) }
                    ActionButton {
                        visible: userRow.modelData.userName !== page.camera.username
                        text: userRow.confirming ? qsTr("Confirm remove") : qsTr("Remove")
                        danger: true
                        enabled: page.isAdmin
                        onClicked: {
                            if (userRow.confirming) {
                                Devices.applySetting(page.deviceRow, "DelUser", { "User": { "userName": userRow.modelData.userName } });
                                userRow.confirming = false;
                            } else {
                                userRow.confirming = true;
                            }
                        }
                    }
                }
            }
            ActionRow { label: qsTr("Add a user"); hint: qsTr("Viewers can watch and play back, but not change settings.")
                button: qsTr("Add user…"); enabledCtl: page.isAdmin
                onClicked: page.openUserDialog("add", "") }
        }
    }
}
