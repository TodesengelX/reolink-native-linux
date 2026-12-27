import QtCore
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl // IconImage: tinted Material Symbols
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import ReolinkApp
import ReolinkApp.Core

// A dropdown. `options` are the values saved; `labels` what's shown.
SettingsItem {
    id: er
    property var options: []
    property var labels: []
    property string value: ""
    // Options listed but not pickable.
    property var disabledOptions: []
    property bool enabledCtl: true
    // Show nothing selected while value is "" (instead of the first option).
    property bool blankWhenEmpty: false
    // Text shown while nothing is selected (blankWhenEmpty), e.g. "Unknown".
    property string emptyText: ""
    signal commit(string v)
    // A function, not a property: the dropdown moves its index by itself (on
    // a pick, or to 0 for a new model), so its binding has to run again for
    // every new list, also when the result is the same number.
    function valueIndex() {
        return er.blankWhenEmpty && er.value === "" ? -1 : Math.max(0, er.options.indexOf(er.value));
    }
    // Back to `value` after a pick that wasn't saved.
    function revert() { cb.currentIndex = Qt.binding(er.valueIndex); }
    controlWidth: 300
    AppComboBox {
        id: cb
        Layout.fillWidth: true
        enabled: er.enabledCtl
        model: er.labels.length === er.options.length ? er.labels : er.options
        currentIndex: er.valueIndex()
        onModelChanged: er.revert()
        displayText: currentIndex < 0 && er.emptyText !== "" ? er.emptyText : currentText
        onActivated: (i) => er.commit(er.options[i])
        Accessible.name: er.label
        function itemEnabled(index) { return er.disabledOptions.indexOf(er.options[index]) < 0; }
    }
}
