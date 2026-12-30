import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: page
    objectName: "colorMappingEditor"
    property string assetId: ""
    signal assetRequested(string id)
    property var asset: ({})
    readonly property var params: asset.parameters || {}
    property int resourceRevision: 0
    readonly property var groups: editor.pcgNodeTypes.find(s=>s.type==="color_blocks")?.palettes || []
    readonly property bool narrow: width < 680
    function refresh() {
        const a=editor.colorMappings(assetId).find(m=>m.id===assetId) || {}
        if (JSON.stringify(a)!==JSON.stringify(asset)) asset=a
    }
    function change(fields) {
        if (!assetId || assetId!==asset.id || editor.commandBusy) return
        editor.creationEdit("editMapping",{id:assetId,parameters:Object.assign({},params,fields)})
        refresh()
    }
    function openPicker(mode) {
        picker.mode=mode
        picker.editKey=palette.selectedKey
        picker.selected=mode < 0 ? "" : palette.members[mode]?.block || ""
        picker.open()
    }
    onAssetIdChanged: {
        refresh()
        if (palette) palette.selected=0
    }
    Component.onCompleted: refresh()
    Connections {
        target: editor
        function onChanged() { page.refresh() }
        function onCatalogChanged() { page.resourceRevision++ }
    }
    spacing: Theme.rowGap
    MappingCreateDialog { id: copyDialog; onCreated: id=>page.assetRequested(id) }
    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.panelInset
        Layout.rightMargin: Theme.panelInset
        PanelHeading {
            glyph: "mapping"
            title: qsTr("颜色映射")
            Layout.minimumWidth: 0
            Layout.fillWidth: true
        }
        WorkbenchButton {
            objectName: "mappingCopy"
            text: qsTr("另存副本")
            enabled: !!page.asset.id && !editor.commandBusy
            onClicked: copyDialog.start({parameters:page.params,folder:editor.libraryAssets.find(a=>a.id===page.assetId)?.folder||""},
                                        page.asset.name+" · "+qsTr("副本"))
        }
    }
    Label {
        Layout.leftMargin: Theme.panelInset
        Layout.rightMargin: Theme.panelInset
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: page.asset.uses ? Theme.warning : Theme.secondary
        text: qsTr("修改会更新项目内的引用。当前场景有 %1 个节点使用这份映射。").arg(page.asset.uses||0)
    }
    SplitView {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.margins: Theme.panelInset
        enabled: !!page.asset.id && !editor.commandBusy
        orientation: page.narrow ? Qt.Vertical : Qt.Horizontal
        MappingSamples {
            id: samples
            SplitView.fillWidth: !page.narrow
            SplitView.fillHeight: page.narrow
            SplitView.minimumWidth: page.narrow ? 0 : 295
            SplitView.minimumHeight: 92
            rows: palette.entries
            materialFor: row=>editor.mappingMaterial(row)
            resourceMatch: page.params.metric === 2
            current: palette.current
            toneFor: block=>editor.mappingTone(block)
            thumbnailFor: block=>editor.materialReference(block).thumbnail || ""
            resourceRevision: page.resourceRevision
            onPicked: index=>palette.selected=index
        }
        WorkbenchScrollView {
            id: inspector
            SplitView.minimumWidth: page.narrow ? 0 : 265
            SplitView.preferredWidth: 340
            SplitView.preferredHeight: Math.max(156,page.height*.49)
            SplitView.minimumHeight: 130
            clip: true
            contentWidth: availableWidth
            ColumnLayout {
                width: Math.max(0,inspector.availableWidth-Theme.panelInset)
                x: Theme.panelInset
                spacing: Theme.rowGap
                MappingMetric {
                    Layout.fillWidth: true
                    metric: page.params.metric ?? 0
                    onEdited: value=>page.change({metric:value})
                }
                ReferencePicker {
                    id: replacement
                    objectName: "mappingBlock"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    selected: palette.entry.block || ""
                    kind: "block"
                    fullBlocksOnly: true
                    property string editKey: ""
                    onChosen: value=>{ if (editKey===palette.selectedKey) palette.replaceBlock(value) }
                    onOpening: editKey=palette.selectedKey
                }
                BlockPaletteEditor {
                    id: palette
                    objectName: "assetPalette"
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    assetMode: true
                    resourceMatch: page.params.metric === 2
                    targetId: page.assetId
                    group: page.params.paletteGroup ?? 6
                    rule: page.params.habitatRule ?? -1
                    groups: page.groups
                    inheritedRule: page.params.inheritedRule ?? false
                    legacyNatural: page.params.legacyNatural ?? false
                    naturalOnly: page.params.naturalOnly ?? true
                    landformAware: page.params.landformAware ?? false
                    custom: page.params.candidates || []
                    toneFor: block=>editor.mappingTone(block)
                    sampledColor: {
                        page.resourceRevision
                        return entry.block ? editor.mappingTone(entry.block) : ""
                    }
                    expandedRules: advanced.checked
                    onAddRequested: page.openPicker(-1)
                    onPickRequested: index=>page.openPicker(index)
                    onEdited: function(groupId,candidates,ruleId,inherited,legacy) {
                        const fields={paletteGroup:groupId,candidates:candidates,habitatRule:ruleId,
                                      inheritedRule:inherited,legacyNatural:legacy}
                        if(groupId>=7 && groupId!==group) fields.landformAware=true
                        page.change(fields)
                    }
                }
                ReferencePicker {
                    id: picker
                    objectName: "mappingAddPicker"
                    visible: false
                    property int mode: -1
                    property string editKey: ""
                    fullBlocksOnly: true
                    kind: "block"
                    onChosen: value=>{
                        if (picker.editKey!==palette.selectedKey) return
                        if (picker.mode<0) palette.add(value)
                        else palette.setMember(picker.mode,value,palette.members[picker.mode]?.weight ?? 1)
                    }
                }
                WorkbenchButton {
                    id: advanced
                    objectName: "mappingAdvanced"
                    Layout.fillWidth: true
                    checkable: true
                    text: qsTr("高级选项")
                }
                MappingOptions {
                    showMetric: false
                    visible: advanced.checked
                    Layout.fillWidth: true
                    parameters: page.params
                    onEdited: (key,value)=>{
                        const changed={}
                        changed[key]=value
                        page.change(changed)
                    }
                }
            }
        }
    }
}
