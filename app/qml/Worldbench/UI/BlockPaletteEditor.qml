import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: root
    property int group: 0
    property var groups: []
    property var custom: []
    property var outputBlocks: []
    property int selected: 0
    readonly property var entries: group === 6 ? custom : group === 0 ? outputBlocks : groups[group] || []
    readonly property int current: Math.max(0, Math.min(selected, entries.length - 1))
    readonly property var entry: entries[current] || {}
    property int rule: -1
    property bool naturalOnly: true
    property bool landformAware: false
    readonly property int effectiveRule: rules.effectiveRule
    function isNatural(id) {
        const natural = groups[5] || []
        const key = id.split("[")[0].split(":").pop()
        return natural.some((e,i) => (group !== 0 || i < 21) && e.block.split(":").pop() === key)
    }
    readonly property int excluded: (!groups[5] || (!naturalOnly && (!landformAware || rule >= 0))) ? 0 :
        entries.filter(e => !isNatural(e.block)).length
    signal edited(int groupId, var candidates, int ruleId)
    signal addRequested()
    spacing: Theme.rowGap
    function choose(value) {
        if (value === group) return
        selected = 0
        const rows = custom.length ? custom : entries.length ? entries : [{block:"minecraft:stone"}]
        // Manual rules stay pinned. Entering the custom list freezes
        // the source rule, even when the first edit only adds a swatch.
        edited(value, value === 6 ? rows : custom, value === 6 ? effectiveRule : rule)
    }
    function add(id) {
        const found = entries.findIndex(e => e.block === id)
        if (found >= 0) { selected = found; return }
        if (!id || entries.length >= 64) return
        const rows = entries.slice()
        rows.push({block:id})
        selected = rows.length - 1
        edited(6, rows, effectiveRule)
    }
    function commitColor(value) {
        const s = value.trim().replace(/^#/, "")
        if (!value.trim()) change(-1, false)
        else if (/^[a-fA-F0-9]{6}$/.test(s)) change(parseInt(s, 16), false)
    }
    function change(rgb, remove) {
        if (!entries.length || (remove && entries.length < 2)) return
        const rows = entries.slice()
        if (remove) rows.splice(current, 1)
        else rows[current] = rgb < 0 ? {block:entry.block} : {block:entry.block, color:rgb}
        selected = Math.min(current, rows.length - 1)
        edited(6, rows, effectiveRule)
    }
    WorkbenchComboBox {
        objectName: "paletteGroupBox"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        model: [qsTr("沿用地表输出"), qsTr("高山岩石"), qsTr("湿地草甸"), qsTr("火山岩土"),
                qsTr("沙土与砂岩"), qsTr("综合自然地貌"), qsTr("自定义候选组")]
        currentIndex: root.group
        onActivated: i => root.choose(i)
    }
    PaletteRulePicker {
        id: rules
        Layout.fillWidth: true
        group: root.group
        rule: root.rule
        visible: root.landformAware
        onChosen: ruleId => root.edited(root.group, root.custom, ruleId)
    }
    Text {
        objectName: "paletteFilterNotice"
        visible: root.excluded > 0
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        color: Theme.secondary
        text: root.naturalOnly ? qsTr("仅自然方块已排除 %1 项").arg(root.excluded) :
              qsTr("旧规则排除 %1 项，选择地貌规则可启用").arg(root.excluded)
    }
    RowLayout {
        spacing: Theme.rowGap
        Layout.fillWidth: true
        WorkbenchComboBox {
            objectName: "paletteCandidateBox"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            model: root.entries.map(e => e.block.replace("minecraft:", ""))
            currentIndex: root.entries.length ? root.current : -1
            onActivated: i => root.selected = i
        }
        WorkbenchIconButton {
            objectName: "addCandidate"
            glyph: "partitionAdd"
            hint: qsTr("添加候选方块")
            enabled: root.entries.length < 64
            focusPolicy: Qt.StrongFocus
            onClicked: root.addRequested()
        }
        WorkbenchIconButton {
            objectName: "removeCandidate"
            glyph: "trash"
            hint: qsTr("移除候选方块")
            enabled: root.entries.length > 1
            focusPolicy: Qt.StrongFocus
            onClicked: root.change(-1, true)
        }
    }
    RowLayout {
        spacing: Theme.rowGap
        Layout.fillWidth: true
        WorkbenchTextField {
            id: colorField
            objectName: "candidateColor"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            enabled: root.entries.length > 0
            placeholderText: qsTr("自动取顶面色")
            maximumLength: 7
            readonly property string source: root.entry.color === undefined ? "" :
                "#" + Number(root.entry.color).toString(16).padStart(6, "0").toUpperCase()
            text: source
            onEditingFinished: {
                if (text.trim() !== source) root.commitColor(text)
                text = Qt.binding(() => source)
            }
        }
        WorkbenchIconButton {
            glyph: "applySelection"
            hint: qsTr("恢复资源包顶面色")
            focusPolicy: Qt.StrongFocus
            enabled: root.entry.color !== undefined
            onClicked: root.change(-1,false)
        }
    }
}
