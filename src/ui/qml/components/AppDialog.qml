import QtQuick
import QtQuick.Controls
import ReolinkApp

// Modal, centred, Theme colours, one padding for the title and the body, and
// keyboard handling.
//  - form: true Escape closes it but a click outside doesn't, so a stray
//    click can't throw away what was typed.
//  - locked: true nothing closes it (while a request is running).
//  - initialFocus the item that gets keyboard focus when it opens.
//  - defaultButton Return / Enter presses it (default: the standard OK or
//    Save button), unless a multi-line text area or another button has focus
//    (a focused button takes its own Return), or an open combo box list is
//    choosing.
//  - Ctrl+W closes it wherever Escape does. A dialog that ignores Escape, or
//    uses it for something else, sets keyCloses (when Ctrl+W may close it)
//    and closeAction (what its own Cancel button does).
// Content goes in as with a plain Dialog; a dialog can still set its own
// header, footer, padding or closePolicy.
Dialog {
    id: dlg
    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    padding: Theme.dialogPadding
    // A little less above the body when a title sits there; a dialog that
    // sets its own padding gets it on every side.
    topPadding: padding === Theme.dialogPadding && title.length > 0 ? 12 : padding

    property bool form: false
    property bool locked: false
    property Item initialFocus: null
    property Item defaultButton: null
    property bool keyCloses: (closePolicy & Popup.CloseOnEscape) !== 0
    property var closeAction: null

    closePolicy: locked ? Popup.NoAutoClose
               : form ? Popup.CloseOnEscape
               : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        color: Theme.surface
        border.color: Theme.border
        radius: Theme.radius
    }
    header: Text {
        text: dlg.title
        visible: text.length > 0
        color: Theme.text
        font.pixelSize: 14
        font.bold: true
        wrapMode: Text.WordWrap
        topPadding: Theme.dialogPadding
        leftPadding: Theme.dialogPadding
        rightPadding: Theme.dialogPadding
    }

    footer: DialogButtonBox {
        visible: count > 0
        alignment: Qt.AlignRight
        // Cancel on the left, the accepting button on the right, as in the
        // dialogs that lay out their own buttons.
        buttonLayout: DialogButtonBox.MacLayout
        spacing: Theme.spacing
        padding: Theme.dialogPadding
        topPadding: 0
        background: null
        delegate: ActionButton {
            primary: DialogButtonBox.buttonRole === DialogButtonBox.AcceptRole
                     || DialogButtonBox.buttonRole === DialogButtonBox.YesRole
        }
    }

    // Return presses defaultButton, or else the standard OK / Save button.
    function _pickDefault() {
        if (defaultButton)
            return defaultButton;
        if (standardButtons & Dialog.Ok)
            return standardButton(Dialog.Ok);
        if (standardButtons & Dialog.Save)
            return standardButton(Dialog.Save);
        return null;
    }

    // A hidden initialFocus (a page of the dialog not shown) is skipped.
    onOpened: if (initialFocus && initialFocus.visible) initialFocus.forceActiveFocus(Qt.TabFocusReason)

    // A window's own Ctrl+W is held back while a modal dialog is open in it.
    Shortcut {
        sequences: [StandardKey.Close]
        autoRepeat: false
        enabled: dlg.opened && dlg.keyCloses && !dlg.locked
        onActivated: {
            if (dlg.closeAction)
                dlg.closeAction();
            else
                dlg.reject();
        }
    }

    // A Shortcut rather than Keys: a text field or spin box takes Return
    // before Keys would see it. While another modal popup is on top, Qt
    // keeps this one's shortcut from firing.
    readonly property Item _focusItem: contentItem ? contentItem.Window.activeFocusItem : null
    Shortcut {
        sequences: ["Return", "Enter"]
        autoRepeat: false
        enabled: dlg.opened && !dlg.locked && dlg._pickDefault() !== null
                 && dlg._pickDefault().enabled && dlg._pickDefault().visible
                 && !(dlg._focusItem instanceof TextEdit)
                 && !(dlg._focusItem && dlg._focusItem.Accessible.role === Accessible.Button)
                 && !(dlg._focusItem instanceof ComboBox && (dlg._focusItem as ComboBox).popup.visible)
        onActivated: {
            // Focus moves to the button first so a field being edited commits
            // its value (spin boxes) before the button acts on it. If the
            // dialog is still open afterwards (a validation message, a
            // request running), focus goes back so typing can go on.
            var b = dlg._pickDefault();
            var back = dlg._focusItem;
            b.forceActiveFocus();
            b.clicked();
            if (dlg.opened && back && back !== b && back.visible)
                back.forceActiveFocus();
        }
    }
}
