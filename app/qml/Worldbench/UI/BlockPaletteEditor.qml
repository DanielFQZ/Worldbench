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
    property bool inheritedRule: false
    property bool legacyNatural: false
    readonly property bool limitedList: group === 0 || (group === 6 && legacyNatural)
    readonly property bool implicitRule: rule < 0 || inheritedRule
    property bool naturalOnly: true
    property bool landformAware: false
    readonly property int effectiveRule: rules.effectiveRule
    function isNatural(id) {
        const natural = groups[5] || []
        const key = id.split("[")[0].split(":").pop()
        if (!limitedList && effectiveRule >= 7 && effectiveRule <= 13 &&
                ["mossy_cobblestone","minecraft:mossy_cobblestone"].includes(id.split("[")[0])) return true
        return natural.some((e,i) => (!limitedList || i < 21) && e.block.split(":").pop() === key)
    }
    readonly property int excluded: (!groups[5] || (!naturalOnly && (!landformAware || !implicitRule))) ? 0 :
        entries.filter(e => !isNatural(e.block)).length
    signal edited(int groupId, var candidates, int ruleId, bool inherited, bool legacy)
    signal addRequested()
    spacing: Theme.rowGap
    function customize(rows) {
        // Preserve the distinction between an automatic rule and user consent
        // to include artificial blocks, even for wetland and desert costs.
        const pin = implicitRule && effectiveRule !== 0
        edited(6, rows, pin ? effectiveRule : rule, pin, limitedList)
    }
    function choose(value) {
        if (value === group) return
        selected = 0
        if (value === 6) {
            customize(custom.length ? custom : entries.length ? entries : [{block:"minecraft:stone"}])
        } else {
            edited(value, custom, inheritedRule ? -1 : rule, false, legacyNatural)
        }
    }
    function add(id) {
        const found = entries.findIndex(e => e.block === id)
        if (found >= 0) { selected = found; return }
        if (!id || entries.length >= 256) return
        const rows = entries.slice()
        rows.push({block:id})
        selected = rows.length - 1
        customize(rows)
    }
    function commitColor(value) {
        const s = value.trim().replace(/^#/, "")
        if (!value.trim()) change(-1, false)
        else if (/^[a-fA-F0-9]{6}$/.test(s)) change(parseInt(s, 16), false)
    }
    function changeWeight(weight) {
        if (!entries.length || weight === (entry.weight ?? 1)) return
        const rows = entries.slice()
        rows[current] = Object.assign({}, entry, {weight:weight})
        customize(rows)
    }
    function change(rgb, remove) {
        if (!entries.length || (remove && entries.length < 2)) return
        const rows = entries.slice()
        if (remove) rows.splice(current, 1)
        else {
            const row = Object.assign({}, entry)
            if (rgb < 0) delete row.color
            else row.color = rgb
            rows[current] = row
        }
        selected = Math.min(current, rows.length - 1)
        customize(rows)
    }
    WorkbenchComboBox {
        objectName: "paletteGroupBox"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        model: [qsTr("沿用地表输出"), qsTr("高山岩石"), qsTr("湿地草甸"), qsTr("火山岩土"),
                qsTr("沙土与砂岩"), qsTr("综合自然地貌"), qsTr("自定义候选组"),
                qsTr("自动自然地貌"), qsTr("草甸"), qsTr("草岩交界"), qsTr("山岩"),
                qsTr("碎石坡"), qsTr("裸土沉积"), qsTr("湿岸")]
        currentIndex: root.group
        onActivated: i => root.choose(i)
    }
    PaletteRulePicker {
        id: rules
        Layout.fillWidth: true
        group: root.group
        rule: root.rule
        visible: root.landformAware
        onChosen: ruleId => root.edited(root.group, root.custom, ruleId, false, root.legacyNatural)
    }
    WorkbenchCheckBox {
        objectName: "paletteLegacyList"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        visible: root.group === 6 && root.naturalOnly
        checked: root.legacyNatural
        text: qsTr("沿用旧版自然方块范围")
        onClicked: root.edited(root.group, root.custom, root.rule, root.inheritedRule, checked)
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
            model: root.entries.map((e,i) => (i+1) + " · " + e.block.replace("minecraft:", "") +
                    (e.color === undefined ? "" : " #" + Number(e.color).toString(16).padStart(6,"0").toUpperCase()))
            currentIndex: root.entries.length ? root.current : -1
            onActivated: i => root.selected = i
        }
        WorkbenchIconButton {
            objectName: "addCandidate"
            glyph: "partitionAdd"
            hint: qsTr("添加候选方块")
            enabled: root.entries.length < 256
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
    CandidateWeightEditor {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        enabled: root.entries.length > 0
        weight: root.entry.weight ?? 1
        onEdited: weight => root.changeWeight(weight)
    }
}
