import QtQuick
import QtQuick.Layouts
import "Theme.js" as Theme

RowLayout {
    id: root
    property int rule: -1
    property int group: 0
    readonly property int effectiveRule: rule >= 0 ? rule : group === 2 || group === 4 ? group : 0
    readonly property var rules: [0, 2, 4]
    signal chosen(int ruleId)
    spacing: Theme.rowGap
    WorkbenchComboBox {
        objectName: "habitatRuleBox"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        model: [qsTr("地貌 · 通用"), qsTr("地貌 · 湿地"), qsTr("地貌 · 内陆沙地")]
        currentIndex: Math.max(0, root.rules.indexOf(root.effectiveRule))
        onActivated: index => root.chosen(root.rules[index])
    }
    WorkbenchIconButton {
        objectName: "resetHabitatRule"
        glyph: "applySelection"
        hint: qsTr("恢复候选组的默认地貌规则")
        enabled: root.rule >= 0
        focusPolicy: Qt.StrongFocus
        onClicked: root.chosen(-1)
    }
}
