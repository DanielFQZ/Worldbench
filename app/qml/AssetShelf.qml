import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "Theme.js" as Theme

Rectangle {
    id:root
    property var viewport
    property var docking
    property var mappingTarget:null
    function viewPoint(item,mouse) {
        // Stay in logical coordinates while the drawer moves. Floating
        // windows still need the cross-screen conversion.
        if (home) return item.mapToItem(viewport,mouse.x,mouse.y)
        const global=item.mapToGlobal(mouse.x,mouse.y)
        return viewport.mapFromGlobal(global.x,global.y)
    }
    // Qt delivers editor notifications during a drag. Keep delegates alive for
    // focus, double-click recognition and pointer grabs until the catalog changes.
    property string inventorySignature:JSON.stringify(editor.libraryAssets)
    property string selectedScene:""
    readonly property string sceneSignature:scope==="project"?JSON.stringify(editor.projectScenes):"[]"
    readonly property var sceneCards:JSON.parse(sceneSignature)
    readonly property var entries:JSON.parse(inventorySignature).concat(sceneCards)
    function openScene(id) {
        if(id===editor.activeSceneId)return
        if(editor.modified || editor.structureEditor.anyModified) {
            saveSwitch.sceneId=id
            saveSwitch.open()
        } else editor.openProjectScene(id)
    }
    function changeScene(mode) {
        sceneNameDialog.mode=mode
        sceneNameDialog.sceneId=sceneMenu.sceneId
        sceneField.text=mode==="copy"?sceneMenu.sceneLabel+qsTr(" 副本"):mode==="detach"?"":sceneMenu.sceneLabel
        sceneNameDialog.open()
    }
    Dialog {
        id:saveSwitch;property string sceneId:"";title:qsTr("保存并切换场景")
        parent:Overlay.overlay;anchors.centerIn:parent;modal:true;width:390;standardButtons:Dialog.Save|Dialog.Cancel
        Label {width:350;wrapMode:Text.WordWrap;text:qsTr("切换前保存当前场景和资产草稿？未保存成功时会保留当前场景。")}
        onAccepted:editor.openProjectScene(sceneId,true)
    }
    Dialog {
        id:sceneNameDialog;objectName:"sceneNameDialog";property string mode:"";property string sceneId:""
        title:mode==="copy"?qsTr("复制场景"):mode==="detach"?qsTr("复制资产并替换选中实例"):qsTr("重命名场景")
        parent:Overlay.overlay;anchors.centerIn:parent;modal:true;width:360;standardButtons:Dialog.Ok|Dialog.Cancel
        WorkbenchTextField{id:sceneField;objectName:"sceneNameInput";width:320;maximumLength:128;onAccepted:sceneNameDialog.accept()}
        onOpened:{sceneField.forceActiveFocus();sceneField.selectAll()}
        onAccepted:{
            if(mode==="detach")editor.duplicateForSelection(assetMenu.assetId,sceneField.text.trim())
            else editor.editProjectScene(sceneId,mode,sceneField.text.trim())
        }
    }
    Dialog {
        id:deleteScene;property string sceneId:"";title:qsTr("移至场景回收目录")
        parent:Overlay.overlay;anchors.centerIn:parent;modal:true;width:390;standardButtons:Dialog.Ok|Dialog.Cancel
        Label {width:350;wrapMode:Text.WordWrap;text:qsTr("把此场景移至项目的 Saved/Trash 文件夹？其他场景和项目资产会保留。")}
        onAccepted:editor.editProjectScene(sceneId,"delete","")
    }
    Dialog {
        id:referenceDialog;title:qsTr("项目内引用");parent:Overlay.overlay;anchors.centerIn:parent;modal:true
        width:400;standardButtons:Dialog.Close
        property var users:[]
        ListView {
            width:360;height:Math.min(330,Math.max(1,count)*28);clip:true
            model:referenceDialog.users.length?referenceDialog.users:[qsTr("暂无引用")]
            delegate:Label{required property string modelData;width:360;height:28;text:modelData;elide:Text.ElideRight;color:Theme.text}
            ScrollBar.vertical:WorkbenchScrollBar{}
        }
    }
    Dialog {
        id:chooseScenes;objectName:"chooseProjectScenes";title:qsTr("导出场景为独立 Minecraft 存档")
        parent:Overlay.overlay;anchors.centerIn:parent;modal:true;width:430
        property var ids:[]
        onOpened:ids=root.sceneCards.map(a=>a.id)
        contentItem:ColumnLayout {
            Label{Layout.fillWidth:true;wrapMode:Text.WordWrap;text:qsTr("先保存当前修改。每个勾选的场景会生成一个独立存档。")}
            ListView {
                Layout.fillWidth:true;Layout.preferredHeight:Math.min(320,count*32);clip:true
                model:root.sceneCards
                delegate:WorkbenchCheckBox {
                    required property var modelData
                    text:modelData.name;width:ListView.view.width;height:32
                    checked:chooseScenes.ids.includes(modelData.id)
                    onToggled:chooseScenes.ids=checked?chooseScenes.ids.concat([modelData.id]):chooseScenes.ids.filter(id=>id!==modelData.id)
                }
                ScrollBar.vertical:WorkbenchScrollBar{}
            }
            RowLayout{
                WorkbenchButton{text:qsTr("全选");onClicked:chooseScenes.ids=root.sceneCards.map(a=>a.id)}
                WorkbenchButton{text:qsTr("清空");onClicked:chooseScenes.ids=[]}
                Item{Layout.fillWidth:true}
                WorkbenchButton{text:qsTr("取消");onClicked:chooseScenes.close()}
                WorkbenchButton{text:qsTr("选择位置…");enabled:chooseScenes.ids.length>0 && !editor.exportBusy && !editor.commandBusy
                    onClicked:{exportScenesFolder.currentFolder=editor.dialogFolder("exportParent");exportScenesFolder.open()}}
            }
        }
    }
    FolderDialog {
        id:exportScenesFolder;title:qsTr("导出多个世界")
        onAccepted:{
            editor.rememberDialogFolder("exportParent",selectedFolder,true)
            if(editor.exportProjectScenes(selectedFolder,chooseScenes.ids))chooseScenes.close()
        }
    }
    WorkbenchMenu {
        id:sceneMenu;objectName:"projectSceneMenu"
        property string sceneId:""
        property string sceneLabel:""
        property bool startup:false
        ContextAction{glyph:"scene";text:qsTr("打开场景");enabled:sceneMenu.sceneId!==editor.activeSceneId;onTriggered:root.openScene(sceneMenu.sceneId)}
        ContextAction{glyph:"home";text:qsTr("设为默认启动场景");enabled:!sceneMenu.startup;onTriggered:editor.editProjectScene(sceneMenu.sceneId,"default","")}
        ContextAction{glyph:"edit";text:qsTr("重命名…");onTriggered:root.changeScene("rename")}
        ContextAction{glyph:"copy";text:qsTr("复制场景…");onTriggered:root.changeScene("copy")}
        WorkbenchMenu {
            id:sceneFolderMenu;title:qsTr("移至文件夹")
            ContextAction{glyph:"folder";text:qsTr("根目录");onTriggered:editor.editProjectScene(sceneMenu.sceneId,"move","")}
            Instantiator {
                model:root.folders
                delegate:ContextAction {required property string modelData;text:modelData;onTriggered:editor.editProjectScene(sceneMenu.sceneId,"move",modelData)}
                onObjectAdded:(index,object)=>sceneFolderMenu.insertItem(index+1,object)
                onObjectRemoved:(index,object)=>sceneFolderMenu.removeItem(object)
            }
        }
        ContextAction{glyph:qsTr("输出");text:qsTr("批量导出场景…");onTriggered:chooseScenes.open()}
        ContextAction{glyph:"trash";text:qsTr("删除场景…");enabled:sceneMenu.sceneId!=="main" && !sceneMenu.startup && sceneMenu.sceneId!==editor.activeSceneId
            onTriggered:{deleteScene.sceneId=sceneMenu.sceneId;deleteScene.open()}}
    }
    property string folderSignature:JSON.stringify(editor.libraryFolders)
    readonly property var folders:JSON.parse(folderSignature)
    property var folder:"" // null shows all assets; the empty string is the root.
    property var collapsed:[]
    property string scope:editor.libraryScope
    readonly property string selectedId:editor.selectedLibraryAsset
    property string pendingLocation:""
    onScopeChanged:{
        selectedScene=""
        editor.selectedLibraryAsset=""
        pendingLocation=""
        folder=""
        collapsed=[]
        filters=[]
    }
    onEntriesChanged:if(selectedId && !entries.some(a=>a.id===selectedId))editor.selectedLibraryAsset=""
    function locate(id) {
        const asset=entries.find(a=>a.id===id)
        if(!asset)return
        selectedScene=""
        search.clear()
        filters=[]
        folder=asset.folder||""
        collapsed=collapsed.filter(path=>!folder.startsWith(path+"/") && path!==folder)
        expanded=true
        editor.selectedLibraryAsset=id
        pendingLocation=id
        Qt.callLater(scrollToReference)
        if(!home && root.Window.window)root.Window.window.raise()
    }
    function scrollToReference() {
        if(!expanded || !pendingLocation || !grid.visible || grid.height<1)return
        const index=grid.model.findIndex(a=>!a.isFolder && a.id===pendingLocation)
        if(index<0)return
        grid.forceLayout()
        grid.currentIndex=index
        grid.positionViewAtIndex(index,GridView.Contain)
        const dir=folderList.model.indexOf(folder)
        if(dir>=0)folderList.positionViewAtIndex(dir,ListView.Contain)
    }
    Timer {
        id:finishLocation;interval:300
        onTriggered:{root.scrollToReference();root.pendingLocation=""}
    }
    onFoldersChanged:if(folder && !folders.includes(folder)) folder=""
    function visibleFolders(){return folders.filter(f=>!collapsed.some(c=>f.startsWith(c+"/")))}
    function folderUnderPoint(point) {
        // Only the two visible delegates under the pointer can be drop targets.
        // A grid with thousands of virtualized entries must not scan every row.
        for(const view of [folderList,grid]) {
            const local=mapToItem(view,point.x,point.y)
            if(!view.visible || !view.contains(local))continue
            const pos=mapToItem(view.contentItem,point.x,point.y)
            const item=view.itemAt(pos.x,pos.y)
            if(!item)continue
            const p=mapToItem(item,point.x,point.y)
            if(!item.contains(p))continue
            if(view===folderList && item.modelData!==null)return item.modelData
            if(view===grid && item.modelData.isFolder)return item.modelData.path
        }
        return undefined
    }
    readonly property var kinds:["open","closed","terrain","riverProfile","graph","material","range","materialRange"].concat(scope==="project"?["scene","mapping"]:[])
    property var filters:[]
    function toggleFilter(kind){
        filters=filters.includes(kind)?filters.filter(k=>k!==kind):filters.concat([kind])
    }
    function items(){
        const term=search.text.trim().toLowerCase()
        let assets=entries.filter(a=>(!filters.length||filters.includes(a.kind)) &&
            (folder===null||a.folder===folder||(!!term||filters.length>0)&&(!folder||(a.folder||"").startsWith(folder+"/"))) &&
            (!term||(a.name+" "+a.id+" "+kindName(a.kind)).toLowerCase().includes(term)))
        if(filters.length)return assets
        let dirs=folders.filter(f=>(term?(!folder||f.startsWith(folder+"/")) && f.toLowerCase().includes(term):f.split("/").slice(0,-1).join("/")===(folder||""))).map(f=>({isFolder:true,id:"folder:"+f,path:f,name:f.split("/").pop()}))
        return folder===null&&!term?assets:dirs.concat(assets)
    }
    function askDelete(id,path){deleteDialog.assetId=id;deleteDialog.folderPath=path;deleteDialog.open()}
    WorkbenchMenu {id:folderMenu;objectName:"folderContext";property string path:""
        ContextAction{glyph:"folder";text:qsTr("新建子文件夹…");onTriggered:{root.folder=folderMenu.path;nameDialog.mode="create";nameField.text="";nameDialog.open()}}
        ContextAction{glyph:"edit";text:qsTr("重命名…");enabled:!!folderMenu.path;onTriggered:{nameDialog.mode="folder";nameField.text=folderMenu.path.split("/").pop();nameDialog.open()}}
        ContextAction{glyph:"folder";text:qsTr("移动至…");enabled:!!folderMenu.path;onTriggered:folderMove.open()}
        ContextAction{glyph:"folder";text:qsTr("在资源管理器中打开");onTriggered:editor.revealLibraryPath(folderMenu.path)}
        MenuSeparator {}
        ContextAction{glyph:"trash";text:qsTr("删除…");enabled:!!folderMenu.path;onTriggered:root.askDelete("",folderMenu.path)}
    }
    function created(id) {
        if(!id)return
        if(root.folder)editor.moveLibraryAsset(id,root.folder)
        root.editorRequested(id)
    }
    property string terrainFolder:""
    function newTerrain(style) {
        if(editor.generatingTerrain || editor.commandBusy)return
        terrainFolder=folder||""
        editor.generateTerrain("",{},style,512)
    }
    Connections {
        target:editor
        function onWorldReset(){editor.selectedLibraryAsset="";root.selectedScene="";root.pendingLocation=""}
        function onAssetLocationRequested(id){root.locate(id);finishLocation.restart()}
        function onTerrainBuildFinished(success,message){if(!success)root.terrainFolder=""}
        function onTerrainCreated(id){
            if(root.terrainFolder)editor.moveLibraryAsset(id,root.terrainFolder)
            root.terrainFolder=""
        }
    }
    MappingCreateDialog {
        id:mappingDialog
        onCreated:id=>{root.locate(id);root.editorRequested(id)}
    }
    WorkbenchMenu {
        id:createMenu;objectName:"assetCreateMenu"
        ContextAction {glyph:"scene";enabled:included;included:root.scope==="project";objectName:"createSceneAction";text:qsTr("新建场景…");onTriggered:editor.requestNewScene(root.folder||"")}
        ContextAction {glyph:qsTr("输出");enabled:included;included:root.scope==="project";text:qsTr("批量导出场景…");onTriggered:chooseScenes.open()}
        ContextAction {glyph:"folder";objectName:"createFolderAction";text:qsTr("新建文件夹…");onTriggered:{nameDialog.mode="create";nameField.text="";nameDialog.open()}}
        MenuSeparator {}
        WorkbenchMenu {
            icon.name:"terrain";title:qsTr("新建节点地形")
            ContextAction {glyph:"terrain";text:qsTr("起伏丘陵");onTriggered:root.newTerrain(4)}
            ContextAction {glyph:"terrain";text:qsTr("独立山体");onTriggered:root.newTerrain(5)}
            ContextAction {glyph:"river";text:qsTr("河谷下切");onTriggered:root.newTerrain(6)}
        }
        ContextAction {glyph:"open";text:qsTr("新建开放结构");onTriggered:root.created(editor.structureEditor.create(qsTr("新建开放结构"),"open"))}
        ContextAction {glyph:"closed";text:qsTr("新建封闭结构");onTriggered:root.created(editor.structureEditor.create(qsTr("新建封闭结构"),"closed"))}
        ContextAction {glyph:"graph";text:qsTr("新建 PCG 图");onTriggered:root.graphRequested(false)}
        ContextAction {glyph:"material";text:qsTr("新建地表材质");onTriggered:root.graphRequested(true)}
        ContextAction {glyph:"mapping";objectName:"createMappingAction";included:root.scope==="project";enabled:included&&!editor.commandBusy
            text:qsTr("新建颜色映射…");onTriggered:mappingDialog.start({folder:root.folder||""})}
        ContextAction {glyph:"river";objectName:"createRiverProfileAction";text:qsTr("新建河道截面");onTriggered:{const id=editor.createRiverProfile(root.folder||"",{});if(id)root.editorRequested(id)}}
        MenuSeparator {}
        ContextAction {glyph:"mapping";objectName:"importMappingAction";included:root.scope==="project";enabled:included&&!editor.commandBusy
            text:qsTr("从 WP 色表创建映射…");onTriggered:mappingDialog.convert(root.folder||"")}
        ContextAction {glyph:qsTr("输入");objectName:"importAssetAction";text:qsTr("导入资产…");onTriggered:root.importRequested()}
    }
    Dialog {id:folderMove;width:360;title:qsTr("移动文件夹");parent:Overlay.overlay;anchors.centerIn:parent;modal:true;standardButtons:Dialog.Ok|Dialog.Cancel
        WorkbenchComboBox{id:folderDestination;model:[qsTr("根目录")].concat(root.folders.filter(f=>f!==folderMenu.path&&!f.startsWith(folderMenu.path+"/")));width:320}
        onAccepted:{let parent=folderDestination.currentIndex===0?"":folderDestination.currentText;editor.renameAssetFolder(folderMenu.path,(parent?parent+"/":"")+folderMenu.path.split("/").pop())}
    }
    Dialog {id:deleteDialog;width:420;property string assetId:"";property string folderPath:"";title:qsTr("删除资产内容");parent:Overlay.overlay;anchors.centerIn:parent;modal:true;standardButtons:Dialog.Ok|Dialog.Cancel
        Label {width:380;wrapMode:Text.WordWrap;text:deleteDialog.assetId?qsTr("将此资产移入库内回收目录？"):qsTr("将文件夹“")+deleteDialog.folderPath+qsTr("”及其中所有内容移入库内回收目录？")}
        onAccepted:{if(assetId)editor.removeLibraryAsset(assetId);else editor.removeAssetFolder(folderPath)}
    }
    // Keep hover hints out of Popup/Overlay: an input-free visual must never
    // become the recipient of a card press after window/layout changes.
    property Item tooltipCard: null
    property bool tooltipReady: false
    onTooltipCardChanged: {
        tooltipReady = false;
        if (tooltipCard) tooltipDelay.restart(); else tooltipDelay.stop();
    }
    onWidthChanged: tooltipCard = null
    Timer { id: tooltipDelay; interval: 700; onTriggered: root.tooltipReady = true }
    Rectangle {
        id: cardTip; objectName: "assetShelfTooltip"; z: 50
        visible: root.expanded && root.tooltipReady && root.tooltipCard !== null && !root.dragActive
        readonly property point anchorPoint: root.tooltipCard ? root.tooltipCard.mapToItem(root, root.tooltipCard.width / 2, 0) : Qt.point(0, 0)
        x: Math.max(4, Math.min(root.width - width - 4, anchorPoint.x - width / 2))
        y: Math.max(4, anchorPoint.y - height - 6)
        width: Math.min(Math.max(80, root.width - 8), 420, tipText.implicitWidth + 16)
        height: tipText.implicitHeight + 12
        color: Theme.panel; border.color: Theme.border; radius: 3
        Text {
            id: tipText; x: 8; y: 6; width: parent.width - 16; wrapMode: Text.Wrap; color: Theme.text
            text: root.tooltipCard ? root.tooltipCard.modelData.name + (root.tooltipCard.isMapping ? qsTr(" · 双击编辑，拖到颜色转方块节点引用") : root.tooltipCard.isScene || root.tooltipCard.modelData.isFolder ? qsTr(" · 双击打开，右键管理") : root.viewport ? qsTr(" · 双击编辑，拖入地表放置") : qsTr(" · 双击编辑")) : ""
        }
    }
    property bool expanded:false
    property bool temporarilyHidden:false
    readonly property bool home:!!docking && docking.mode==="home"
    // Keep the grid at its expanded size while the enclosing frame slides.
    // Otherwise a reset of the grid can destroy the active pointer grab.
    readonly property bool showingBody:expanded || (home && docking.homeHeight>30)
    Timer {
        id:foldDelay;interval:360
        onTriggered:if(root.home && root.dragActive && root.viewport && root.expanded)
                        root.temporarilyHidden=true
    }
    function endFold(){
        foldDelay.stop()
        temporarilyHidden=false
    }
    onDragActiveChanged:if(!dragActive)endFold()
    onHomeChanged:endFold()
    onViewportChanged:if(!viewport)endFold()
    function inView(p) {
        if(!viewport || !viewport.visible || p.x<0 || p.x>=viewport.width || p.y<0 || p.y>=viewport.height)return false
        if(!home)return true
        const q=viewport.mapToItem(docking,p.x,p.y)
        return q.y < docking.height-docking.homeHeight
    }
    function dragTo(id,p){
        if(!inView(p)){
            endFold()
            viewport.clearAssetPreview()
            return
        }
        if(home && !temporarilyHidden && !foldDelay.running)foldDelay.start()
        viewport.previewAsset(id,p.x,p.y)
    }
    onExpandedChanged: {
        tooltipCard = null
        if (!expanded && docking) {endFold();docking.place("home")}
    }
    signal editorRequested(string id)
    signal importRequested()
    signal graphRequested(bool material)
    function kindName(kind) {
        return ({mapping:qsTr("颜色映射"),scene:qsTr("场景"),graph:qsTr("PCG 范围"),range:qsTr("PCG 范围预设"),materialRange:qsTr("地表材质范围预设"),open:qsTr("开放结构"),closed:qsTr("封闭结构"),material:qsTr("地表材质"),terrain:qsTr("地形实例"),riverProfile:qsTr("河道截面")})[kind] || kind
    }
    color:Theme.window
    property string saveId:""
    property bool dragActive:false
    property bool dragCancelled:false
    property int shortcutRevision:0
    Connections {target:editor;function onShortcutsChanged(){root.shortcutRevision++}}
    Shortcut{sequence:{root.shortcutRevision;return editor.shortcut("cancelSelection")} enabled:root.dragActive;onActivated:{root.dragCancelled=true;root.dragActive=false;if(root.viewport)root.viewport.clearAssetPreview()}}
    DropArea {
        objectName:"assetLibraryDrop";anchors.fill:parent;z:10
        onEntered:(drag)=>{drag.accepted=drag.hasUrls && !editor.assetBusy && !editor.exportBusy && !editor.acceptsProjectDrop(drag.urls)}
        onDropped:(drop)=>{if(editor.importLibraryDrop(drop.urls,root.folder || "")){root.expanded=true;drop.acceptProposedAction()}}
        Rectangle{anchors.fill:parent;visible:parent.containsDrag;color:"#302080a0";border.color:Theme.accent;border.width:2}
    }
    function renameAsset(id) {
        const asset=entries.find(a=>a.id===id)
        if (!asset) return
        assetMenu.assetId=id
        nameDialog.mode="asset"
        nameField.text=asset.name
        nameDialog.open()
    }
    WorkbenchMenu {id:assetMenu;objectName:"assetContext";property string assetId;property string collection
        ContextAction{glyph:"edit";text:qsTr("重命名…");onTriggered:root.renameAsset(assetMenu.assetId)}
        WorkbenchMenu {
            id:moveMenu;title:qsTr("移至文件夹")
            ContextAction{glyph:"folder";text:qsTr("根目录");onTriggered:editor.moveLibraryAsset(assetMenu.assetId,"")}
            Instantiator {
                model:root.folders
                delegate:ContextAction {required property string modelData;text:modelData;onTriggered:editor.moveLibraryAsset(assetMenu.assetId,modelData)}
                onObjectAdded:(index,object)=>moveMenu.insertItem(index+1,object)
                onObjectRemoved:(index,object)=>moveMenu.removeItem(object)
            }
        }
        MenuSeparator {}
        ContextAction{glyph:"search";text:qsTr("查看项目内引用");enabled:included;included:root.scope==="project";onTriggered:{referenceDialog.users=editor.projectAssetReferences(assetMenu.assetId);referenceDialog.open()}}
        ContextAction{glyph:"copy";text:qsTr("复制并替换选中实例…");enabled:included;included:root.scope==="project" && ["assets","terrains","graphs"].includes(assetMenu.collection);onTriggered:root.changeScene("detach")}
        ContextAction{glyph:"copy";text:qsTr("另存副本…");included:assetMenu.collection==="mappings";enabled:included&&!editor.commandBusy
            onTriggered:{
                const a=editor.colorMappings(assetMenu.assetId).find(m=>m.id===assetMenu.assetId)
                if(a)mappingDialog.start({parameters:a.parameters,folder:root.entries.find(row=>row.id===a.id)?.folder||""},a.name+" · "+qsTr("副本"))
            }}
        ContextAction{glyph:"edit";text:assetMenu.collection==="terrains"?qsTr("编辑源资产"):qsTr("编辑资产");onTriggered:root.editorRequested(assetMenu.assetId)}
        ContextAction{glyph:"terrain";text:qsTr("编辑当前实例");included:assetMenu.collection==="terrains" && !!editor.terrainDetails.link && editor.terrainDetails.link.id===assetMenu.assetId && !editor.terrainDetails.libraryOnly
            enabled:included;onTriggered:editor.terrainWorkspaceRequested(editor.terrainDetails.tileGroup || editor.terrainDetails.id,false)}
        ContextAction{glyph:qsTr("输出");text:qsTr("导出资产…");onTriggered:{root.saveId=assetMenu.assetId;saveAsset.currentFolder=editor.dialogFolder("assetPresetSave");saveAsset.open()}}
        ContextAction{included:assetMenu.collection!=="mappings";text:editor.libraryScope==="shared"?qsTr("复制到项目资产"):qsTr("复制到共享素材库");enabled:included&&(editor.libraryScope!=="shared"||!!editor.projectContentPath);onTriggered:editor.copyLibraryAsset(assetMenu.assetId,editor.libraryScope==="shared"?"project":"shared")}
        ContextAction{glyph:"folder";text:qsTr("在资源管理器中打开");onTriggered:editor.revealLibraryPath("",assetMenu.assetId)}
        MenuSeparator {}
        ContextAction{glyph:"trash";text:qsTr("删除…");onTriggered:root.askDelete(assetMenu.assetId,"")}
    }
    Dialog {
        id:nameDialog;objectName:"assetNameDialog";property string mode:"asset"
        title:mode==="create"?qsTr("新建文件夹"):mode==="folder"?qsTr("重命名文件夹"):qsTr("重命名资产")
        parent:Overlay.overlay;anchors.centerIn:parent;modal:true
        width:Math.min(400, parent.width-32)
        standardButtons:Dialog.NoButton
        readonly property bool validName:nameField.text.trim().length>0 &&
                                         (mode==="asset" || !/[\\/]/.test(nameField.text))
        onOpened:{nameField.forceActiveFocus();nameField.selectAll()}
        onAccepted:{
            let value=nameField.text.trim()
            if(mode==="create"){let path=(root.folder?root.folder+"/":"")+value;if(value && !value.includes("/") && editor.createAssetFolder(path))root.folder=path}
            else if(mode==="folder"){let parts=folderMenu.path.split("/");parts.pop();editor.renameAssetFolder(folderMenu.path,(parts.length?parts.join("/")+"/":"")+value)}
            else editor.renameLibraryAsset(assetMenu.assetId,value)
        }
        contentItem:ColumnLayout {
            spacing:16
            WorkbenchTextField {
                id:nameField;objectName:"assetNameField"
                Layout.fillWidth:true;Layout.minimumWidth:0
                clip:true;maximumLength:128
                onAccepted:if(nameDialog.validName && !inputMethodComposing)nameDialog.accept()
            }
            RowLayout {
                Layout.alignment:Qt.AlignRight
                spacing:8
                WorkbenchButton {text:qsTr("取消");implicitWidth:76;onClicked:nameDialog.reject()}
                WorkbenchButton {
                    objectName:"assetNameConfirm";text:nameDialog.mode==="create"?qsTr("新建"):qsTr("确定")
                    implicitWidth:76;primary:true;enabled:nameDialog.validName
                    onClicked:nameDialog.accept()
                }
            }
        }
    }
    FileDialog{id:saveAsset;fileMode:FileDialog.SaveFile;defaultSuffix:"wbasset";nameFilters:[qsTr("Worldbench 资产 (*.wbasset)")];onAccepted:{editor.rememberDialogFolder("assetPresetSave",selectedFile);editor.creationFile("save_asset",root.saveId,selectedFile)}
        onRejected:editor.rememberDialogFolder("assetPresetSave",currentFolder,true)}
    ColumnLayout {
        width:parent.width
        height:root.home && root.showingBody ? root.docking.expandedHeight : parent.height
        spacing:0
        Rectangle {
            Layout.fillWidth:true;Layout.preferredHeight:30;color:Theme.panel
            RowLayout {
                anchors.fill:parent;anchors.leftMargin:6;anchors.rightMargin:8;spacing:root.width<620?3:8
                WorkbenchButton {
                    id:toggle;objectName:"assetShelfToggle"
                    text:(root.expanded?"▾  ":"▸  ")+qsTr("资产浏览器")
                    flat:true;implicitHeight:28;focusPolicy:Qt.NoFocus;Layout.maximumWidth:root.expanded&&root.width<500?84:130
                    background:Rectangle {radius:Theme.radius;color:toggle.hovered?Theme.hover:"transparent"}
                    onClicked:root.expanded=!root.expanded
                    DragHandler {
                        id:shelfDrag;target:null
                        onActiveTranslationChanged:if(active && root.docking)root.docking.drag(toggle,centroid.position)
                        onActiveChanged:if(!active && root.docking)root.docking.drop()
                        onCanceled:if(root.docking)root.docking.cancelDrag()
                    }
                }
                WorkbenchComboBox {
                    objectName:"libraryScope";visible:root.expanded;implicitWidth:root.width<620?105:125
                    model:editor.projectContentPath?[qsTr("项目资产"),qsTr("共享素材库")]:[qsTr("共享素材库")]
                    readonly property int scopeIndex:editor.projectContentPath && editor.libraryScope==="shared" ? 1 : 0
                    currentIndex:scopeIndex
                    onActivated:{
                        editor.libraryScope=editor.projectContentPath&&currentIndex===0?"project":"shared"
                        if (currentIndex!==scopeIndex) currentIndex=Qt.binding(()=>scopeIndex)
                    }
                }
                ViewportIconButton {
                    objectName:"assetShelfRefresh";visible:root.expanded;glyph:"refresh"
                    hint:qsTr("刷新资产列表");onClicked:editor.refreshLibrary()
                }
                Label{visible:!root.expanded || root.width>=700;text:root.entries.length+qsTr(" 项");color:Theme.muted;font.pixelSize:11}
                Item{Layout.fillWidth:true}
                WorkbenchButton {
                    id:filterButton;objectName:"assetFilter";visible:root.expanded
                    flat:true;implicitHeight:26;implicitWidth:root.width<580?32:84
                    Accessible.name:qsTr("按资产类型筛选")
                    contentItem:RowLayout {
                        spacing:5
                        WorkbenchGlyph {kind:"filter";ink:root.filters.length?Theme.accent:Theme.text}
                        Label {visible:root.width>=580;text:root.filters.length?qsTr("筛选 ")+root.filters.length:qsTr("筛选");color:Theme.text}
                    }
                    onClicked:filterMenu.popup(filterButton,0,filterButton.height)
                    WorkbenchMenu {
                        id:filterMenu;objectName:"assetFilterMenu";implicitWidth:222
                        ContextAction {glyph:"all";text:qsTr("显示全部");enabled:root.filters.length>0;onTriggered:root.filters=[]}
                        MenuSeparator {}
                        Repeater {
                            model:root.kinds
                            delegate:ItemDelegate {
                                required property string modelData
                                objectName:"assetFilter_"+modelData
                                width:filterMenu.availableWidth;height:30;hoverEnabled:true
                                contentItem:RowLayout {
                                    spacing:9
                                    WorkbenchGlyph {kind:modelData;Layout.leftMargin:8}
                                    Label {text:root.kindName(modelData);Layout.fillWidth:true;color:Theme.text}
                                    Label {text:root.filters.includes(modelData)?"✓":"";color:Theme.accent;Layout.rightMargin:8}
                                }
                                background:MenuHighlight {active:parent.hovered}
                                onClicked:root.toggleFilter(modelData)
                            }
                        }
                    }
                }
                WorkbenchTextField {
                    id:search;objectName:"assetShelfSearch";visible:root.expanded
                    Layout.preferredWidth:Math.min(325,root.width*.28);Layout.minimumWidth:0;implicitHeight:25
                    clip:true;placeholderText:qsTr("搜索资产…");leftPadding:28;rightPadding:24
                    WorkbenchGlyph {x:6;anchors.verticalCenter:parent.verticalCenter;kind:"search";ink:Theme.muted;width:16;height:16}
                    WorkbenchButton {anchors.right:parent.right;width:23;height:parent.height;flat:true;text:"×";visible:search.text.length>0;onClicked:search.clear()}
                }
            }
        }
        RowLayout {
            spacing:0
            visible:root.showingBody;Layout.fillWidth:true;Layout.fillHeight:true
            Rectangle {
                Layout.preferredWidth:root.width<530?120:168;Layout.fillHeight:true;color:Theme.panel
                ColumnLayout {
                    anchors.fill:parent;anchors.margins:4;spacing:1
                    RowLayout {
                        Layout.fillWidth:true
                        Label{text:qsTr("文件夹");color:Theme.secondary;Layout.fillWidth:true;leftPadding:5}
                        WorkbenchButton{text:"+";flat:true;implicitWidth:26;implicitHeight:24;Accessible.name:qsTr("新建子文件夹")
                            onClicked:{nameDialog.mode="create";nameField.text="";nameDialog.open()}}
                        WorkbenchButton{text:"−";flat:true;implicitWidth:26;implicitHeight:24;enabled:!!root.folder;Accessible.name:qsTr("删除文件夹")
                            onClicked:root.askDelete("",root.folder)}
                    }
                    ListView {
                        id:folderList
                        Layout.fillWidth:true;Layout.fillHeight:true;clip:true
                        model:[null,""].concat(root.visibleFolders())
                        ScrollBar.vertical: WorkbenchScrollBar {}
                        delegate:ItemDelegate {
                            id:folderRow;required property var modelData;width:ListView.view.width;height:26
                            leftPadding:8+(modelData?modelData.split("/").length*10:0)
                            contentItem:Text{text:folderRow.modelData===null?qsTr("全部资产"):folderRow.modelData===""?qsTr("根目录"):(root.folders.some(f=>f.startsWith(folderRow.modelData+"/"))?(root.collapsed.includes(folderRow.modelData)?"▸ ":"▾ "):"   ")+folderRow.modelData.split("/").pop()
                                color:Theme.text;elide:Text.ElideRight;verticalAlignment:Text.AlignVCenter;font.pixelSize:12}
                            background:Rectangle{color:folderRow.modelData===root.folder?Theme.selectionHover:folderRow.hovered?Theme.hover:"transparent"}
                            onClicked:root.folder=modelData
                            onDoubleClicked:if(modelData){let c=root.collapsed.slice();let at=c.indexOf(modelData);if(at<0)c.push(modelData);else c.splice(at,1);root.collapsed=c}
                            MouseArea {anchors.fill:parent;acceptedButtons:Qt.RightButton;onClicked:{if(folderRow.modelData!==null){folderMenu.path=folderRow.modelData;folderMenu.popup()}}}
                            ToolTip.visible:hovered && !!modelData;ToolTip.text:modelData||""
                        }
                    }
                }
            }
            Item {
                Layout.fillHeight:true;Layout.fillWidth:true
            RowLayout {id:crumbs;anchors.top:parent.top;anchors.left:parent.left;anchors.right:parent.right;height:32
                WorkbenchButton{text:qsTr("根目录");flat:true;onClicked:root.folder=""}
                WorkbenchButton{text:"↑";flat:true;enabled:!!root.folder;onClicked:{let p=root.folder.split("/");p.pop();root.folder=p.join("/")}}
                Label{text:root.folder===null?qsTr("全部资产"):root.folder||"Content";elide:Text.ElideMiddle;Layout.fillWidth:true;color:Theme.secondary}
                WorkbenchButton{text:qsTr("打开目录");flat:true;onClicked:editor.revealLibraryPath(root.folder||"")}
                WorkbenchButton{text:qsTr("回收目录");flat:true;onClicked:editor.revealLibraryPath("@trash")}
            }
            MouseArea {
                anchors.fill:parent;anchors.topMargin:crumbs.height;acceptedButtons:Qt.LeftButton|Qt.RightButton
                id:emptySpace
                onClicked:mouse=>{
                    if(mouse.button===Qt.RightButton)createMenu.popup(emptySpace,mouse.x,mouse.y)
                    else {root.selectedScene="";editor.selectedLibraryAsset=""}
                }
            }
            GridView {
                boundsBehavior:Flickable.StopAtBounds
                id:grid;objectName:"assetShelfGrid";anchors.top:crumbs.bottom;anchors.bottom:parent.bottom;anchors.left:parent.left;anchors.right:parent.right;anchors.margins:8
                clip:true;cellWidth:150;cellHeight:142
                onContentYChanged: root.tooltipCard = null
                // Defer catalog refreshes until the pressed delegate has
                // finished dropping, even when the preview updates its entry.
                property var pendingItems:root.showingBody?root.items():[]
                property var displayedItems:[]
                function refreshItems(){if(!root.dragActive)displayedItems=pendingItems}
                onPendingItemsChanged:refreshItems()
                Connections{target:root;function onDragActiveChanged(){if(!root.dragActive)Qt.callLater(grid.refreshItems)}}
                model:displayedItems
                onHeightChanged:if(root.pendingLocation)Qt.callLater(root.scrollToReference)
                onModelChanged:if(root.pendingLocation)Qt.callLater(root.scrollToReference)
                ScrollBar.vertical: WorkbenchScrollBar {}
                delegate:Rectangle {
                    id:card;required property var modelData;objectName:"libraryCard-"+modelData.id
                    readonly property bool isScene:modelData.kind==="scene"
                    readonly property bool isMapping:modelData.kind==="mapping"
                    readonly property bool selected:!modelData.isFolder && (isScene ? modelData.id===root.selectedScene : modelData.id===root.selectedId)
                    width:140;height:132;radius:3
                    color:selected?(drag.hovered?Theme.selectionHover:Theme.selection):(drag.hovered?Theme.hover:Theme.panel)
                    border.width:selected?2:1
                    border.color:selected||drag.dragging?Theme.accent:Theme.border
                    Column {
                        anchors.fill:parent;anchors.margins:9;spacing:5
                        Rectangle {
                            width:parent.width;height:70;color:Theme.field;radius:2
                            Item {anchors.centerIn:parent;visible:!!card.modelData.isFolder;width:58;height:44
                                Rectangle{x:2;y:2;width:24;height:12;radius:3;color:Theme.accent}
                                Rectangle{x:2;y:10;width:54;height:32;radius:3;color:Theme.accent}
                            }
                            WorkbenchGlyph {
                                anchors.centerIn: parent; width: 24; height: 24
                                visible: !card.modelData.isFolder && thumbnail.status !== Image.Ready
                                kind: card.modelData.kind || "open"; ink: Theme.muted
                            }
                            Image {
                                anchors.fill:parent
                                fillMode:card.isScene ? Image.PreserveAspectCrop : Image.PreserveAspectFit
                                clip:card.isScene
                                cache:!card.isScene
                                objectName:card.isScene ? "sceneThumbnail-"+card.modelData.id : ""
                                id: thumbnail
                                visible: !card.modelData.isFolder
                                smooth: true
                                mipmap: true
                                asynchronous: true
                                readonly property string assetId: card.modelData.id || ""
                                readonly property string version: card.modelData.previewKey || ""
                                property string completed: ""
                                onAssetIdChanged: completed = ""
                                onVersionChanged: completed = ""
                                source: card.isScene ? card.modelData.thumbnail : !visible || !assetId || !version ? "" : completed || editor.requestAssetThumbnail(assetId, version)
                                Connections {
                                    target: editor
                                    function onAssetThumbnailReady(id, key, url) {
                                        if (thumbnail.assetId === id && thumbnail.version === key)
                                            thumbnail.completed = url
                                    }
                                }
                            }
                        }
                        Text {text:card.modelData.name;width:parent.width;elide:Text.ElideRight;color:Theme.text;font.pixelSize:12}
                        Item {
                            width:parent.width;height:16
                            WorkbenchGlyph {anchors.verticalCenter:parent.verticalCenter;width:14;height:14;kind:card.modelData.isFolder?"folder":card.modelData.kind;ink:Theme.accent}
                            Text {leftPadding:19;anchors.verticalCenter:parent.verticalCenter;text:card.isScene ? (card.modelData.active?qsTr("当前 · "):"")+(card.modelData.startup?qsTr("默认 · "):"")+qsTr("场景") :card.modelData.isFolder?qsTr("文件夹"):root.kindName(card.modelData.kind)+(card.modelData.kind==="riverProfile"?" · "+card.modelData.width+qsTr(" 格"):(card.isMapping||card.modelData.collection==="graphs")?"":" · "+card.modelData.width+" × "+card.modelData.height+" × "+card.modelData.depth);width:parent.width;elide:Text.ElideRight;color:Theme.muted;font.pixelSize:10}
                        }
                    }
                    MouseArea {
                        id:drag;objectName:"libraryPointer-"+card.modelData.id;anchors.fill:parent;hoverEnabled:true;preventStealing:true
                        property point startPoint
                        property bool dragging:false
                        readonly property bool hovered:containsMouse
                        acceptedButtons:Qt.LeftButton|Qt.RightButton
                        cursorShape:dragging?Qt.DragCopyCursor:Qt.OpenHandCursor
                        onEntered: root.tooltipCard = card
                        onExited: if(root.tooltipCard === card) root.tooltipCard = null
                        onPressed:function(mouse){
                            root.tooltipCard=null
                            root.pendingLocation=""
                            root.selectedScene=card.isScene?card.modelData.id:""
                            editor.selectedLibraryAsset=card.isScene||card.modelData.isFolder?"":card.modelData.id
                            if(card.isScene && mouse.button===Qt.RightButton){
                                sceneMenu.sceneId=card.modelData.id
                                sceneMenu.sceneLabel=card.modelData.name
                                sceneMenu.startup=card.modelData.startup
                                sceneMenu.popup()
                                return
                            }
                            if(mouse.button===Qt.RightButton){if(card.modelData.isFolder){folderMenu.path=card.modelData.path;folderMenu.popup()}else{assetMenu.assetId=card.modelData.id;assetMenu.collection=card.modelData.collection;assetMenu.popup()}return;}root.dragCancelled=false;startPoint=Qt.point(mouse.x,mouse.y);dragging=false}
                        onPositionChanged:function(mouse){
                            if(!pressedButtons) root.tooltipCard=card
                            if(!root.dragCancelled&&(pressedButtons&Qt.LeftButton)&&Math.hypot(mouse.x-startPoint.x,mouse.y-startPoint.y)>8){dragging=true;root.dragActive=true}
                            if(dragging&&!root.dragCancelled&&root.viewport&&!card.isScene&&!card.isMapping&&!card.modelData.isFolder){let p=root.viewPoint(drag,mouse);root.dragTo(card.modelData.id,p)}
                        }
                        onReleased:function(mouse){
                            const shouldDrop=dragging&&!root.dragCancelled
                            const p=root.viewport?root.viewPoint(drag,mouse):Qt.point(-1,-1)
                            const assetId=card.modelData.id
                            const inside=root.inView(p)
                            const local=mapToItem(root,mouse.x,mouse.y)
                            const dropFolder=!inside && root.contains(local)?root.folderUnderPoint(local):undefined
                            const sourceFolder=card.modelData.isFolder?card.modelData.path:undefined
                            // Committing can replace this delegate. Release the
                            // library's Escape shortcut before changing models.
                            dragging=false;root.dragActive=false
                            if(card.isScene){if(shouldDrop&&dropFolder!==undefined)editor.editProjectScene(assetId,"move",dropFolder);return}
                            if(shouldDrop&&dropFolder!==undefined){if(root.viewport)root.viewport.clearAssetPreview();if(sourceFolder!==undefined){editor.renameAssetFolder(sourceFolder,(dropFolder?dropFolder+"/":"")+sourceFolder.split("/").pop())}else editor.moveLibraryAsset(assetId,dropFolder);return}
                            if(card.isMapping){
                                if(shouldDrop && root.mappingTarget) root.mappingTarget.dropMapping(assetId,mapToGlobal(mouse.x,mouse.y))
                                return
                            }
                            if(shouldDrop&&root.viewport&&sourceFolder===undefined){if(inside){root.viewport.forceActiveFocus();root.viewport.dropAsset(assetId,p.x,p.y)}else root.viewport.clearAssetPreview()}
                        }
                        onCanceled:{dragging=false;root.dragActive=false;if(root.viewport)root.viewport.clearAssetPreview()}
                        onDoubleClicked:{if(card.isScene)root.openScene(card.modelData.id);else if(card.modelData.isFolder)root.folder=card.modelData.path;else root.editorRequested(card.modelData.id)}
                    }

                }
            }
            Column {
                anchors.centerIn:parent;spacing:10;visible:grid.count===0
                Label {anchors.horizontalCenter:parent.horizontalCenter;text:search.text||root.filters.length?qsTr("没有匹配的资产"):qsTr("右键新建或导入资产");color:Theme.secondary}
                WorkbenchButton {anchors.horizontalCenter:parent.horizontalCenter;visible:root.filters.length>0;text:qsTr("清除筛选");onClicked:root.filters=[]}
            }
        }
    }
    }
}
