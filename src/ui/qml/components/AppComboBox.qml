import QtQuick
import QtQuick.Controls
import ReolinkApp

// A dropdown drawn from Theme: rounded field, ▾ marker, a themed list.
// `itemEnabled(index)` can be overridden to list an option that can't be
// picked.
ComboBox {
    id: cb
    implicitHeight: Theme.controlHeight
    font.pixelSize: 13
    // As wide as the longest option (not the one shown), never narrower than
    // comboMinWidth. (so the widest label is measured here.)
    readonly property real widestText: {
        var w = 0;
        for (var i = 0; i < count; ++i)
            w = Math.max(w, widthProbe.advanceWidth(textAt(i)));
        return Math.ceil(w);
    }
    FontMetrics { id: widthProbe; font: cb.font }
    implicitWidth: Math.max(Theme.comboMinWidth, widestText + 42 + leftPadding + rightPadding)
    function itemEnabled(index) { return true; }

    contentItem: Text {
        leftPadding: 12
        rightPadding: 30
        text: cb.displayText
        font: cb.font
        color: cb.enabled ? Theme.text : Theme.textMuted
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    indicator: Text {
        x: cb.width - width - 12
        y: (cb.height - height) / 2
        text: "▾"
        color: Theme.textMuted
        font.pixelSize: 12
    }
    background: Rectangle {
        radius: Theme.controlRadius
        color: Theme.surfaceAlt
        border.color: cb.activeFocus || cb.hovered ? Theme.accent : Theme.border
        border.width: cb.visualFocus ? 2 : 1
        opacity: cb.enabled ? 1 : 0.6
    }
    delegate: ItemDelegate {
        required property int index
        width: ListView.view ? ListView.view.width : cb.width
        height: Theme.controlHeight
        highlighted: cb.highlightedIndex === index
        enabled: cb.itemEnabled(index)
        contentItem: Text {
            text: cb.textAt(index)
            color: enabled ? Theme.text : Theme.textMuted
            font.pixelSize: 13
            verticalAlignment: Text.AlignVCenter
            leftPadding: 4
            elide: Text.ElideRight
        }
        background: Rectangle { color: highlighted ? Theme.accentDim : Theme.surface }
    }
    popup: Popup {
        y: cb.height + 4
        // At least the field's width, wider when an option needs it.
        width: Math.max(cb.width, cb.widestText + 40)
        implicitHeight: Math.min(list.contentHeight + 8, 320)
        padding: 4
        background: Rectangle { color: Theme.surface; border.color: Theme.border; radius: Theme.controlRadius }
        contentItem: ListView {
            id: list
            clip: true
            implicitHeight: contentHeight
            model: cb.popup.visible ? cb.delegateModel : null
            currentIndex: cb.highlightedIndex
            ScrollIndicator.vertical: ScrollIndicator {}
        }
    }
}
