import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

RowLayout {
    id: root
    property int sizeInBlocks: 0
    signal edited(int blocks)
    spacing: Theme.rowGap
    Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        color: root.enabled ? Theme.secondary : Theme.disabled
        text: qsTr("成片大小（格）")
    }
    WorkbenchSpinBox {
        objectName: "mappingMixtureSize"
        Layout.preferredWidth: 125
        Layout.minimumWidth: 84
        Layout.maximumWidth: 125
        Layout.fillWidth: true
        compact: width < 100
        variableDrag: true
        from: 0
        to: 65536
        value: root.sizeInBlocks
        stepSize: 1
        dragStep: 1
        ToolTip.delay: 450
        ToolTip.visible: hovered && !activeFocus
        ToolTip.text: qsTr("只影响当前色样的混合方块。0 或 1 逐格混合，更大的值形成连续斑块。")
        function commit(n) { if (n !== root.sizeInBlocks) root.edited(n) }
        onValueEdited: (n,preview) => { if (!preview) commit(n) }
        onScrubFinished: cancelled => { if (!cancelled) commit(value) }
    }
}
