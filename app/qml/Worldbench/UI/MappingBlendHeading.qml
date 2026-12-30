import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import "Theme.js" as Theme

RowLayout {
    id: root
    required property bool withinSwatch
    readonly property string caption: withinSwatch ? qsTr("色样内的方块") : qsTr("色样之间")
    readonly property string explanation: withinSwatch
        ? qsTr("选中这个色样后，按权重铺设下方的方块。成片大小只影响这个色样。")
        : qsTr("在颜色相近的色样之间过渡。混合比例为 0 时只选最接近的色样，色样内的方块仍按权重铺设。")
    spacing: Theme.rowGap
    Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        color: root.enabled ? Theme.secondary : Theme.disabled
        text: root.caption
    }
    HelpIcon {
        objectName: root.withinSwatch ? "mappingMemberHelp" : "mappingChoiceHelp"
        hint: root.explanation
    }
}
