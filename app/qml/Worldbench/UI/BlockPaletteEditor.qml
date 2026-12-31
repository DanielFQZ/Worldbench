import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "Theme.js" as Theme

ColumnLayout {
    id: root
    property bool resourceMatch: false
    property bool assetMode: false
    property bool gridMode: false
    property bool rowVisible: true
    property int resourceRevision: 0
    property var materialFor: null
    property var thumbnailFor: null
    property var blockFor: null
    readonly property bool showRow: !gridMode || (rowVisible && entries.length>0)
    readonly property var mappedMaterial: {
        resourceRevision
        return gridMode && entry.block && materialFor ? materialFor(entry) : ({})
    }
    signal stateRequested(int componentIndex)
    property string targetId: ""
    property string sampledColor: ""
    property var toneFor: null
    property bool expandedRules: !assetMode
    readonly property var members: entry.mixture || []
    readonly property string selectedKey: JSON.stringify([targetId,current,entry,resourceRevision])
    readonly property string targetColor: entry.color === undefined ? sampledColor :
        "#" + Number(entry.color).toString(16).padStart(6, "0").toUpperCase()
    signal pickRequested(int componentIndex)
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
        if (!id) return false
        const natural = groups[5] || []
        const key = id.split("[")[0].split(":").pop()
        if (!limitedList && effectiveRule >= 7 && effectiveRule <= 13 &&
                ["mossy_cobblestone","minecraft:mossy_cobblestone"].includes(id.split("[")[0])) return true
        return natural.some((e,i) => (!limitedList || i < 21) && e.block.split(":").pop() === key)
    }
    readonly property int excluded: (!groups[5] || (!naturalOnly && (!landformAware || !implicitRule))) ? 0 :
        entries.filter(e => e.block && !e.autoMapped && !isNatural(e.block)).length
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
            customize(custom.length ? custom : entries)
        } else {
            edited(value, custom, inheritedRule ? -1 : rule, false, legacyNatural)
        }
    }
    function moveRow(step) {
        const dest = current + step
        if (dest < 0 || dest >= entries.length) return
        const rows = entries.slice()
        rows.splice(dest, 0, rows.splice(current,1)[0])
        selected = dest
        customize(rows)
    }
    function replaceRow(row) {
        const rows = entries.slice()
        const editedRow = Object.assign({},row)
        delete editedRow.autoMapped
        rows[current] = editedRow
        customize(rows)
    }
    function setMember(index, block, weight) {
        if (!entry.block || index < 0 || index > members.length) return
        const row = Object.assign({},entry)
        let parts = members.slice()
        if (!block) parts.splice(index,1)
        else if (index === parts.length) {
            if (parts.length >= 32) return
            if (!parts.length) parts.push({block:entry.block,weight:1})
            parts.push({block:block,weight:1})
        } else {
            if (!(weight > 0)) return
            parts[index] = {block:block,weight:weight}
        }
        if (!parts.length) return
        row.block = parts[0].block
        if (parts.length === 1) {
            delete row.mixture
            delete row.mixtureSize
        }
        else row.mixture = parts
        replaceRow(row)
    }
    function replaceBlock(id) {
        if (!entries.length || !id || (entry.block === id && !entry.autoMapped)) return
        if (members.length) setMember(0,id,members[0].weight)
        else replaceRow(Object.assign({},entry,{block:id}))
    }
    function addColour(rgb) {
        if (!gridMode || entries.length >= 256 || !Number.isInteger(rgb) || rgb < 0 || rgb > 0xffffff) return
        const rows = entries.concat([{block:"",color:rgb}])
        selected = rows.length - 1
        customize(rows)
    }
    function add(id) {
        const found = entries.findIndex(e => e.block === id)
        if (found >= 0 && !assetMode) { selected = found; return }
        if (!id || entries.length >= 256) return
        const rows = entries.slice()
        const row = {block:id}
        if (found >= 0) {
            let rgb = rows[found].color ?? parseInt((toneFor ? toneFor(id) : "#808080").slice(1),16)
            while (rows.some(r => r.block === id && r.color === rgb)) rgb=(rgb+1)&0xffffff
            row.color = rgb
        }
        rows.push(row)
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
        replaceRow(Object.assign({}, entry, {weight:weight}))
    }
    function change(rgb, remove) {
        if (!entries.length) return
        if (remove) {
            if (!gridMode && entries.length < 2) return
            const rows = entries.slice()
            rows.splice(current,1)
            selected = Math.max(0,Math.min(current,rows.length-1))
            customize(rows)
            return
        }
        if (resourceMatch || (rgb < 0 && !entry.block)) return
        const row = Object.assign({},entry)
        if (rgb < 0) delete row.color
        else row.color = rgb
        replaceRow(row)
    }
    WorkbenchComboBox {
        objectName: "paletteGroupBox"
        visible: !root.assetMode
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
        visible: root.expandedRules && root.landformAware
        onChosen: ruleId => root.edited(root.group, root.custom, ruleId, false, root.legacyNatural)
    }
    WorkbenchCheckBox {
        objectName: "paletteLegacyList"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        visible: root.expandedRules && root.group === 6 && root.naturalOnly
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
        visible: !root.gridMode || (root.expandedRules && root.showRow)
        spacing: Theme.rowGap
        Layout.fillWidth: true
        WorkbenchComboBox {
            objectName: "paletteCandidateBox"
            visible: !root.assetMode
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            model: root.entries.map((e,i) => (i+1) + " · " + (e.block || qsTr("待映射")).replace("minecraft:", "") +
                    (e.color === undefined ? "" : " #" + Number(e.color).toString(16).padStart(6,"0").toUpperCase()))
            currentIndex: root.entries.length ? root.current : -1
            onActivated: i => root.selected = i
        }
        Label {
            visible: root.assetMode
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: qsTr("色样 %1 / %2").arg(root.current+1).arg(root.entries.length)
            color: Theme.secondary
            elide: Text.ElideRight
        }
        WorkbenchIconButton {
            objectName: "mappingMoveUp"
            visible: root.assetMode
            glyph: "up"
            hint: qsTr("上移色样")
            enabled: root.current > 0
            focusPolicy: Qt.StrongFocus
            onClicked: root.moveRow(-1)
        }
        WorkbenchIconButton {
            objectName: "mappingMoveDown"
            visible: root.assetMode
            glyph: "down"
            hint: qsTr("下移色样")
            enabled: root.current + 1 < root.entries.length
            focusPolicy: Qt.StrongFocus
            onClicked: root.moveRow(1)
        }
        WorkbenchIconButton {
            objectName: "addCandidate"
            visible: !root.gridMode
            glyph: "partitionAdd"
            hint: qsTr("添加候选方块")
            enabled: root.entries.length < 256 || (!!root.entries.length && !root.entry.block)
            focusPolicy: Qt.StrongFocus
            onClicked: root.addRequested()
        }
        WorkbenchIconButton {
            objectName: "removeCandidate"
            visible: !root.gridMode
            glyph: "trash"
            hint: qsTr("移除候选方块")
            enabled: root.entries.length > 1
            focusPolicy: Qt.StrongFocus
            onClicked: root.change(-1, true)
        }
    }
    Label {
        visible: root.resourceMatch && !root.assetMode
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        text: qsTr("按当前资源的顶面色和混合权重选块。手填色已保留，切回原方式即可使用。")
        color: Theme.secondary
    }
    RowLayout {
        visible: root.gridMode && root.showRow
        Layout.fillWidth: true
        Label { text: qsTr("选中颜色"); color: Theme.text; Layout.fillWidth: true }
        Label { text: qsTr("色样 %1 / %2").arg(root.current+1).arg(root.entries.length); color: Theme.muted }
    }
    RowLayout {
        visible: root.showRow
        enabled: !root.resourceMatch
        spacing: Theme.rowGap
        Layout.fillWidth: true
        WorkbenchButton {
            objectName: "pickCandidateColor"
            Layout.preferredWidth: 40
            enabled: root.entries.length>0
            Accessible.name: qsTr("选择目标颜色")
            padding: 4
            contentItem: Rectangle {
                color: root.targetColor || Theme.field
                border.color: Theme.border
                radius: Theme.radius
                WorkbenchGlyph { visible: !root.targetColor; anchors.centerIn: parent; kind: "edit" }
            }
            onClicked: {
                chooser.targetKey = root.selectedKey
                chooser.selectedColor = root.targetColor || "#808080"
                chooser.open()
            }
        }
        ColorDialog {
            id: chooser
            property string targetKey
            options: ColorDialog.DontUseNativeDialog
            title: qsTr("选择目标颜色")
            onAccepted: if (root.visible && root.enabled && root.showRow && targetKey === root.selectedKey) root.commitColor(selectedColor.toString())
        }
        WorkbenchTextField {
            id: colorField
            objectName: "candidateColor"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            enabled: root.entries.length > 0
            placeholderText: root.sampledColor || qsTr("自动取顶面色")
            property string editKey: ""
            onActiveFocusChanged: if (activeFocus) editKey = root.selectedKey
            maximumLength: 7
            readonly property string source: root.entry.color === undefined ? "" :
                "#" + Number(root.entry.color).toString(16).padStart(6, "0").toUpperCase()
            text: source
            onEditingFinished: {
                if ((!editKey || editKey === root.selectedKey) && text.trim() !== source) root.commitColor(text)
                editKey = ""
                text = Qt.binding(() => source)
            }
        }
        WorkbenchIconButton {
            glyph: "applySelection"
            hint: qsTr("恢复资源包顶面色")
            focusPolicy: Qt.StrongFocus
            enabled: !!root.entry.block && root.entry.color !== undefined
            onClicked: root.change(-1,false)
        }
    }
    RowLayout {
        visible: root.gridMode && root.showRow
        Layout.fillWidth: true
        Layout.topMargin: 4
        Label { text: qsTr("片区色"); color: Theme.secondary; Layout.fillWidth: true }
        Label { visible: !!root.mappedMaterial.fallback; text: qsTr("含备用颜色"); color: Theme.warning }
        Rectangle {
            visible: !!root.mappedMaterial.color
            color: root.mappedMaterial.color || Theme.field
            radius: Theme.radius
            implicitWidth: 32
            implicitHeight: 17
        }
        Label {
            objectName: "mappingMaterialTone"
            color: Theme.secondary
            text: root.mappedMaterial.color?.toUpperCase() || qsTr("待映射")
        }
    }
    Rectangle {
        visible: root.gridMode && root.showRow
        Layout.fillWidth: true
        Layout.topMargin: 8
        Layout.bottomMargin: 4
        implicitHeight: 1
        color: Theme.border
    }
    RowLayout {
        visible: root.assetMode && root.showRow
        Layout.fillWidth: true
        spacing: Theme.rowGap
        MappingBlendHeading {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            withinSwatch: true
        }
        WorkbenchIconButton {
            objectName: "mappingAddMember"
            visible: !root.gridMode
            glyph: "partitionAdd"
            hint: qsTr("为同一色样添加混合方块")
            enabled: !!root.entry.block && root.members.length < 32
            focusPolicy: Qt.StrongFocus
            onClicked: root.pickRequested(root.members.length)
        }
        WorkbenchButton {
            objectName: "mappingMix"
            visible: root.gridMode
            enabled: !!root.entry.block && root.members.length < 32
            text: qsTr("添加混合方块")
            onClicked: root.pickRequested(root.members.length)
        }
    }
    Repeater {
        model: root.assetMode && root.showRow ? Math.max(root.gridMode ? 1 : 0,root.members.length) : 0
        delegate: ColumnLayout {
            id: member
            required property int index
            readonly property int subIndex: root.members.length ? index : -1
            readonly property var part: subIndex < 0 ? root.entry : root.members[index] || {}
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: Theme.rowGap
            MappingBlockRow {
                objectName: member.subIndex<0 ? "mappingBlock" : "mappingMember_"+member.index
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                block: member.part.block || ""
                details: {
                    root.resourceRevision
                    return block && root.blockFor ? root.blockFor(block) : ({})
                }
                thumbnail: {
                    root.resourceRevision
                    return block && root.thumbnailFor ? root.thumbnailFor(block) : ""
                }
                removable: member.subIndex >= 0
                onPickRequested: root.pickRequested(member.subIndex)
                onStateRequested: root.stateRequested(member.subIndex)
                onRemoveRequested: root.setMember(member.index,"",0)
            }
            CandidateWeightEditor {
                visible: member.subIndex >= 0
                Layout.fillWidth: true
                weight: member.part.weight ?? 1
                minimum: 1
                onEdited: weight => root.setMember(member.index,member.part.block,weight)
            }
        }
    }
    MixtureSizeEditor {
        Layout.fillWidth: true
        visible: root.assetMode && root.showRow && root.members.length > 1
        sizeInBlocks: root.entry.mixtureSize ?? 0
        onEdited: n => {
            const row = Object.assign({}, root.entry)
            if (n) row.mixtureSize = n
            else delete row.mixtureSize
            root.replaceRow(row)
        }
    }
    CandidateWeightEditor {
        visible: root.expandedRules && root.showRow
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        enabled: root.entries.length > 0
        weight: root.entry.weight ?? 1
        onEdited: weight => root.changeWeight(weight)
    }
}
