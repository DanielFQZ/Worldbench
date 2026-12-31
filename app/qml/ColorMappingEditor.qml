import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Files
import "Theme.js" as Theme

SplitView {
    id: page
    objectName: "colorMappingEditor"
    property string assetId: ""
    property string previousId: ""
    signal assetRequested(string id)
    property var asset: ({})
    readonly property var params: asset.parameters || {}
    property int resourceRevision: 0
    property var sources: []
    property bool showResult: false
    readonly property var groups: editor.pcgNodeTypes.find(s=>s.type==="color_blocks")?.palettes || []
    readonly property bool narrow: width<680
    readonly property bool available: !!asset.id && assetId===asset.id && !editor.commandBusy &&
                                      !editor.exportBusy && !editor.mappingBusy
    readonly property bool ownsJob: !!assetId && editor.mappingTarget===assetId
    readonly property string editKey: JSON.stringify([assetId,palette.selectedKey,resourceRevision])
    orientation: narrow ? Qt.Vertical : Qt.Horizontal
    function refresh() {
        if (!assetId) { asset={}; return }
        const a=editor.colorMappings(assetId).find(m=>m.id===assetId) || {}
        if (JSON.stringify(a)!==JSON.stringify(asset)) asset=a
    }
    function change(fields) {
        if (!available) return false
        const result=editor.creationEdit("editMapping",{id:assetId,parameters:Object.assign({},params,fields)})
        if (result) showResult=false
        refresh()
        return result
    }
    function cancelFor(id) {
        if (id && editor && editor.mappingBusy && editor.mappingTarget===id) editor.cancelMappingJob()
    }
    function cancelPage() {
        cancelFor(previousId)
        showResult=false
        if (toolbar) toolbar.closeMenus()
        if (picker) picker.editKey=""
        if (colourDialog?.visible) colourDialog.reject()
    }
    function chooseRow(index) {
        if (index<0 || index>=palette.entries.length) return
        palette.selected=index
        if (inspector.contentItem) inspector.contentItem.contentY=0
    }
    function syncFilter() {
        if (samples.order.length && samples.displayIndex<0) chooseRow(samples.order[0])
    }
    function newColour() {
        if (!available || palette.entries.length>=256) return
        colourDialog.target=assetId
        colourDialog.selectedColor=palette.targetColor || "#808080"
        colourDialog.open()
    }
    function openPicker(mode,configure=false) {
        if (!available || samples.displayIndex<0) return
        picker.mode=mode
        picker.editKey=editKey
        picker.selected=mode < 0 ? palette.entry.block||"" : palette.members[mode]?.block || ""
        picker.open()
        if (configure) picker.configure(picker.selected)
    }
    onAssetIdChanged: {
        if (previousId!==assetId) cancelPage()
        previousId=assetId
        refresh()
        if (palette) palette.selected=0
        if (toolbar) toolbar.filterMode=0
    }
    onVisibleChanged: if (!visible) cancelPage()
    Component.onDestruction: cancelFor(previousId)
    Component.onCompleted: {previousId=assetId;refresh()}
    Connections {
        target: editor
        function onChanged() {page.refresh()}
        function onCatalogChanged() {page.resourceRevision++}
        function onMappingSourcesChanged() {
            if (page.visible && toolbar.collectOpen) page.sources=editor.mappingSources()
        }
    }
    MappingCreateDialog { id:copyDialog;onCreated:id=>page.assetRequested(id) }
    Files.ColorDialog {
        id:colourDialog
        objectName:"mappingAddColorDialog"
        property string target
        title:qsTr("添加颜色…")
        options:Files.ColorDialog.DontUseNativeDialog
        onAccepted: {
            if (!page.available || target!==page.assetId || !page.visible || palette.entries.length>=256) return
            toolbar.filterMode=0
            palette.addColour(parseInt(selectedColor.toString().slice(-6),16))
        }
    }
    ReferencePicker {
        id: picker
        objectName: "mappingAddPicker"
        visible: false
        x: inspector.x + Theme.panelInset
        y: inspector.y + Math.min(190,inspector.height/3)
        property int mode: -1
        property string editKey: ""
        fullBlocksOnly: true
        kind: "block"
        onChosen: value=>{
            if (!page.visible || !page.available || picker.editKey!==page.editKey || !value) return
            if (picker.mode<0) palette.replaceBlock(value)
            else palette.setMember(picker.mode,value,palette.members[picker.mode]?.weight ?? 1)
        }
    }
    ColumnLayout {
        SplitView.fillWidth: !page.narrow
        SplitView.fillHeight: page.narrow
        SplitView.minimumWidth: page.narrow ? 0 : 300
        SplitView.minimumHeight: page.narrow ? 176 : 0
        spacing: 0
        MappingToolbar {
            id: toolbar
            Layout.fillWidth: true
            Layout.margins: 8
            Layout.leftMargin: Theme.panelInset
            Layout.minimumWidth: 0
            count: palette.entries.length
            mapped: samples.mappedCount
            available: page.available
            busy: page.ownsJob && editor.mappingBusy
            message: page.ownsJob && page.showResult ? editor.mappingMessage : ""
            sources: page.sources
            loading: editor.mappingSourcesLoading
            onRefreshSources: page.sources=editor.mappingSources()
            onRequested: (action,sourceId)=>{
                if (page.available && page.visible) {
                    page.showResult=true
                    editor.startMappingJob(page.assetId,action,sourceId)
                }
            }
            onCancelRequested: page.cancelFor(page.assetId)
        }
        Rectangle {Layout.fillWidth:true;implicitHeight:1;color:Theme.divider}
        MappingSamples {
            id: samples
            Layout.fillWidth:true;Layout.fillHeight:true
            Layout.leftMargin:8;Layout.topMargin:8;Layout.bottomMargin:8
            targetId:page.assetId
            editable:page.available
            rows:palette.entries
            current:palette.entries.length ? palette.current : -1
            arrangement:toolbar.arrangement
            filterMode:toolbar.filterMode
            materialFor:row=>editor.mappingMaterial(row)
            resourceMatch:page.params.metric===2
            toneFor:block=>editor.mappingTone(block)
            thumbnailFor:block=>editor.mappingThumbnail(block)
            resourceRevision:page.resourceRevision
            onPicked:index=>page.chooseRow(index)
            onOrderChanged:Qt.callLater(page.syncFilter)
            onAssignRequested:index=>{page.chooseRow(index);page.openPicker(-1)}
            onAddRequested:page.newColour()
            onDeleteRequested:index=>{if (index===palette.current && page.available) palette.change(-1,true)}
        }
    }
    WorkbenchScrollView {
        id: inspector
        objectName: "mappingInspector"
        SplitView.minimumWidth:page.narrow ? 0 : 265
        SplitView.preferredWidth:340
        SplitView.preferredHeight:Math.max(145,page.height*.5)
        SplitView.minimumHeight:120
        enabled:page.available
        clip:true
        contentWidth:availableWidth
        ColumnLayout {
            x:Theme.panelInset
            width:Math.max(0,inspector.availableWidth-Theme.panelInset-5)
            spacing:Theme.rowGap
            RowLayout {
                Layout.fillWidth:true
                PanelHeading {glyph:"mapping";title:qsTr("颜色映射");Layout.minimumWidth:0}
                WorkbenchButton {
                    objectName:"mappingCopy"
                    text:qsTr("另存副本")
                    onClicked:copyDialog.start({parameters:page.params,folder:editor.libraryAssets.find(a=>a.id===page.assetId)?.folder||""},
                                               page.asset.name+" · "+qsTr("副本"))
                }
            }
            Rectangle {Layout.fillWidth:true;implicitHeight:1;color:Theme.divider}
            Label {
                Layout.fillWidth:true
                Layout.minimumWidth:0
                wrapMode:Text.Wrap
                color:page.asset.uses ? Theme.warning : Theme.secondary
                text:qsTr("当前场景有 %1 个节点引用此映射。修改将同步生效。").arg(page.asset.uses||0)
            }
            WorkbenchButton {
                objectName:"mappingAddFirst"
                Layout.fillWidth:true
                visible:samples.displayIndex<0
                text:qsTr("添加颜色…")
                enabled:palette.entries.length<256
                onClicked:page.newColour()
            }
            BlockPaletteEditor {
                id:palette
                objectName:"assetPalette"
                Layout.fillWidth:true
                Layout.minimumWidth:0
                assetMode:true
                gridMode:true
                rowVisible:samples.displayIndex>=0
                resourceMatch:page.params.metric===2
                targetId:page.assetId
                resourceRevision:page.resourceRevision
                group:page.params.paletteGroup ?? 6
                rule:page.params.habitatRule ?? -1
                groups:page.groups
                inheritedRule:page.params.inheritedRule ?? false
                legacyNatural:page.params.legacyNatural ?? false
                naturalOnly:page.params.naturalOnly ?? true
                landformAware:page.params.landformAware ?? false
                custom:page.params.candidates || []
                toneFor:block=>editor.mappingTone(block)
                materialFor:row=>editor.mappingMaterial(row)
                thumbnailFor:block=>editor.mappingThumbnail(block)
                blockFor:block=>editor.materialReference(block)
                sampledColor:{page.resourceRevision;return entry.block ? editor.mappingTone(entry.block) : ""}
                expandedRules:advanced.checked
                onAddRequested:page.newColour()
                onPickRequested:index=>page.openPicker(index)
                onStateRequested:index=>page.openPicker(index,true)
                onEdited:function(groupId,candidates,ruleId,inherited,legacy) {
                    const fields={paletteGroup:groupId,candidates:candidates,habitatRule:ruleId,
                                  inheritedRule:inherited,legacyNatural:legacy}
                    if (groupId>=7 && groupId!==group) fields.landformAware=true
                    page.change(fields)
                }
            }
            Rectangle {Layout.fillWidth:true;Layout.topMargin:8;implicitHeight:1;color:Theme.border}
            RowLayout {
                Layout.fillWidth:true
                Layout.topMargin:4
                Label {text:qsTr("映射设置");font.bold:true;color:Theme.text;Layout.fillWidth:true}
                Label {text:qsTr("整份资产");color:Theme.muted;font.pixelSize:Theme.smallFontSize}
            }
            MappingMetric {
                Layout.fillWidth:true
                metric:page.params.metric ?? 0
                compact:true
                onEdited:value=>page.change({metric:value})
            }
            WorkbenchCheckBox {
                objectName:"mappingPreserveManual"
                Layout.fillWidth:true;Layout.minimumWidth:0
                text:qsTr("自动映射时保留手动配置")
                checked:page.params.preserveManual ?? true
                onClicked:page.change({preserveManual:checked})
            }
            WorkbenchButton {
                id:advanced
                objectName:"mappingAdvanced"
                Layout.fillWidth:true
                checkable:true
                text:qsTr("高级选项")+(checked ? "  ▾" : "  ▸")
            }
            MappingOptions {
                showMetric:false
                visible:advanced.checked
                Layout.fillWidth:true
                parameters:page.params
                onEdited:(key,value)=>{
                    const changed={}
                    changed[key]=value
                    page.change(changed)
                }
            }
        }
    }
}
