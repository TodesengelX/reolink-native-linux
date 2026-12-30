import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

SettingsItem {
    id: tr
    property string value: ""
    property alias text: field.text // as typed, before commit
    property bool enabledCtl: true
    property bool secret: false
    property string placeholder: ""
    property int maxLength: 32767
    // The device masks an email address in its replies (t**t@example.com).
    // The first edit of a masked value keeps only what was typed, so a masked
    // fragment is never sent back; left alone, the masked value is sent as
    // read and the device keeps the real one.
    property bool maskedReplace: false
    // The row edits a draft that a separate Apply / Save button sends, so
    // leaving the field doesn't save it: no "how to save" hint then.
    property bool applyLater: false
    signal commit(string v)
    controlWidth: 300
    onValueChanged: { field.text = tr.value; field.replaced = false; }
    function replaceStr(e, t) {
        if (t.indexOf("*") < 0)
            return t;
        if (t.length <= e.length)
            return "";
        var i = "", l = 0, r = 0;
        while (l < e.length && r < t.length) {
            if (e[l] === t[r]) { l++; r++; } else { i += t[r]; r++; }
        }
        while (r < t.length) { i += t[r]; r++; }
        return i;
    }
    TextField {
        id: field
        property bool replaced: false
        onTextEdited: {
            if (tr.maskedReplace && !replaced && tr.value.indexOf("*") >= 0) {
                replaced = true;
                text = tr.replaceStr(tr.value, text);
                cursorPosition = text.length;
            }
        }
        Layout.fillWidth: true
        text: tr.value
        enabled: tr.enabledCtl
        opacity: enabled ? 1 : 0.6
        echoMode: tr.secret ? TextInput.Password : TextInput.Normal
        placeholderText: tr.placeholder
        placeholderTextColor: Theme.textMuted
        maximumLength: tr.maxLength
        color: Theme.text
        font.pixelSize: 13
        leftPadding: 12
        Accessible.name: tr.label
        // Typed but not taken yet: an amber border, and (for rows that save
        // on their own) a hint how to save.
        readonly property bool unsaved: enabled && text !== tr.value
        background: Rectangle { radius: 8; color: Theme.surfaceAlt
                                border.color: field.unsaved ? Theme.unsavedEdit
                                            : field.activeFocus ? Theme.accent : Theme.border }
        onEditingFinished: if (text !== tr.value) tr.commit(text)
        ToolTip.visible: field.unsaved && field.hovered && !tr.applyLater
        ToolTip.delay: 500
        ToolTip.text: qsTr("Press Enter or leave the field to save")
    }
}
