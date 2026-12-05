import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "Theme.js" as Theme

Rectangle {
    id:root
    property var viewport
    // Qt delivers editor notifications during a drag. Keep delegates alive for
    // focus, double-click recognition and pointer grabs until the catalog changes.
    property string inventorySignature:JSON.stringify(editor.libraryAssets)
    readonly property var entries:JSON.parse(inventorySignature)
    property string folderSignature:JSON.stringify(editor.libraryFolders)
    readonly property var folders:JSON.parse(folderSignature)
    property var folder:"" // null shows all assets; the empty string is the root.
    property var collapsed:[]
    property string scope:editor.libraryScope
    onScopeChanged:{folder="";collapsed=[]}
    onFoldersChanged:if(folder && !folders.includes(folder)) folder=""
    function visibleFolders(){return folders.filter(f=>!collapsed.some(c=>f.startsWith(c+"/")))}
    function folderUnderPoint(point) {
        for(let i=0;i<folderList.count;i++){let item=folderList.itemAtIndex(i);if(item&&item.modelData!==null){let p=mapToItem(item,point.x,point.y);if(p.x>=0&&p.x<item.width&&p.y>=0&&p.y<item.height)return item.modelData}}
        for(let i=0;i<grid.count;i++){let item=grid.itemAtIndex(i);if(item&&item.modelData.isFolder){let p=mapToItem(item,point.x,point.y);if(p.x>=0&&p.x<item.width&&p.y>=0&&p.y<item.height)return item.modelData.path}}
        return undefined
    }
    function items(){
        const term=search.text.toLowerCase()
        let assets=entries.filter(a=>(folder===null||a.folder===folder||!!term&&(!folder||a.folder.startsWith(folder+"/")))&&(!term||a.name.toLowerCase().includes(term)))
        let dirs=folders.filter(f=>(term?f.toLowerCase().includes(term):f.split("/").slice(0,-1).join("/")===(folder||""))).map(f=>({isFolder:true,id:"folder:"+f,path:f,name:f.split("/").pop()}))
        return folder===null&&!term?assets:dirs.concat(assets)
    }
    function askDelete(id,path){deleteDialog.assetId=id;deleteDialog.folderPath=path;deleteDialog.open()}
    Menu {id:folderMenu;property string path:""
        MenuItem{text:"新建子文件夹…";onTriggered:{root.folder=folderMenu.path;nameDialog.mode="create";nameField.text="";nameDialog.open()}}
        MenuItem{text:"重命名…";enabled:!!folderMenu.path;onTriggered:{nameDialog.mode="folder";nameField.text=folderMenu.path.split("/").pop();nameDialog.open()}}
        MenuItem{text:"移动至…";enabled:!!folderMenu.path;onTriggered:folderMove.open()}
        MenuItem{text:"在资源管理器中打开";onTriggered:editor.revealLibraryPath(folderMenu.path)}
        MenuItem{text:"删除…";enabled:!!folderMenu.path;onTriggered:root.askDelete("",folderMenu.path)}
    }
    Dialog {id:folderMove;width:360;title:"移动文件夹";parent:Overlay.overlay;anchors.centerIn:parent;modal:true;standardButtons:Dialog.Ok|Dialog.Cancel
        WorkbenchComboBox{id:folderDestination;model:["根目录"].concat(root.folders.filter(f=>f!==folderMenu.path&&!f.startsWith(folderMenu.path+"/")));width:320}
        onAccepted:{let parent=folderDestination.currentIndex===0?"":folderDestination.currentText;editor.renameAssetFolder(folderMenu.path,(parent?parent+"/":"")+folderMenu.path.split("/").pop())}
    }
    Dialog {id:deleteDialog;width:420;property string assetId:"";property string folderPath:"";title:"删除资产内容";parent:Overlay.overlay;anchors.centerIn:parent;modal:true;standardButtons:Dialog.Ok|Dialog.Cancel
        Label {width:380;wrapMode:Text.WordWrap;text:deleteDialog.assetId?"将此资产移入库内回收目录？":"将文件夹“"+deleteDialog.folderPath+"”及其中所有内容移入库内回收目录？"}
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
            text: root.tooltipCard ? root.tooltipCard.modelData.name + (root.tooltipCard.modelData.isFolder ? " · 双击打开，右键管理" : " · 双击编辑，拖入地表放置") : ""
        }
    }
    property bool expanded:false
    onExpandedChanged: tooltipCard = null
    signal editorRequested(string id)
    signal importRequested()
    signal graphRequested(bool material)
    function kindName(kind) {
        return ({graph:"PCG 图",range:"PCG 范围预设",materialRange:"地表材质范围预设",open:"开放结构",closed:"封闭结构",material:"地表材质",terrain:"地形实例"})[kind] || kind
    }
    color:Theme.window
    property string saveId:""
    property bool dragActive:false
    property bool dragCancelled:false
    property int shortcutRevision:0
    Connections {target:editor;function onShortcutsChanged(){root.shortcutRevision++}}
    Shortcut{sequence:{root.shortcutRevision;return editor.shortcut("cancelSelection")} enabled:root.dragActive;onActivated:{root.dragCancelled=true;root.dragActive=false;root.viewport.clearAssetPreview()}}
    DropArea {
        objectName:"assetLibraryDrop";anchors.fill:parent;z:10
        onEntered:(drag)=>{drag.accepted=drag.hasUrls && !editor.assetBusy && !editor.exportBusy && !editor.acceptsProjectDrop(drag.urls)}
        onDropped:(drop)=>{if(editor.importLibraryDrop(drop.urls,root.folder || "")){root.expanded=true;drop.acceptProposedAction()}}
        Rectangle{anchors.fill:parent;visible:parent.containsDrag;color:"#302080a0";border.color:Theme.accent;border.width:2}
    }
    Menu {id:assetMenu;property string assetId;property string collection
        MenuItem{text:"重命名…";onTriggered:{
            nameDialog.mode="asset"
            nameField.text=root.entries.find(a=>a.id===assetMenu.assetId).name
            nameDialog.open()
        }}
        Menu {
            id:moveMenu;title:"移至文件夹"
            MenuItem{text:"根目录";onTriggered:editor.moveLibraryAsset(assetMenu.assetId,"")}
            Instantiator {
                model:root.folders
                delegate:MenuItem {required property string modelData;text:modelData;onTriggered:editor.moveLibraryAsset(assetMenu.assetId,modelData)}
                onObjectAdded:(index,object)=>moveMenu.insertItem(index+1,object)
                onObjectRemoved:(index,object)=>moveMenu.removeItem(object)
            }
        }
        MenuItem{text:"编辑资产";onTriggered:root.editorRequested(assetMenu.assetId)}
        MenuItem{text:"导出资产…";onTriggered:{root.saveId=assetMenu.assetId;saveAsset.currentFolder=editor.dialogFolder("assetPresetSave");saveAsset.open()}}
        MenuItem{text:editor.libraryScope==="shared"?"复制到项目资产":"复制到共享素材库";enabled:editor.libraryScope!=="shared"||!!editor.projectContentPath;onTriggered:editor.copyLibraryAsset(assetMenu.assetId,editor.libraryScope==="shared"?"project":"shared")}
        MenuItem{text:"在资源管理器中打开";onTriggered:editor.revealLibraryPath("",assetMenu.assetId)}
        MenuItem{text:"删除…";onTriggered:root.askDelete(assetMenu.assetId,"")}
    }
    Dialog {
        id:nameDialog;property string mode:"asset"
        title:mode==="create"?"新建文件夹":mode==="folder"?"重命名文件夹":"重命名资产"
        parent:Overlay.overlay;anchors.centerIn:parent;modal:true
        standardButtons:Dialog.Ok|Dialog.Cancel
        onOpened:{nameField.forceActiveFocus();nameField.selectAll()}
        onAccepted:{
            let value=nameField.text.trim()
            if(mode==="create"){let path=(root.folder?root.folder+"/":"")+value;if(value && !value.includes("/") && editor.createAssetFolder(path))root.folder=path}
            else if(mode==="folder"){let parts=folderMenu.path.split("/");parts.pop();editor.renameAssetFolder(folderMenu.path,(parts.length?parts.join("/")+"/":"")+value)}
            else editor.renameLibraryAsset(assetMenu.assetId,value)
        }
        WorkbenchTextField{id:nameField;width:260;maximumLength:128;onAccepted:nameDialog.accept()}
    }
    FileDialog{id:saveAsset;fileMode:FileDialog.SaveFile;defaultSuffix:"wbasset";nameFilters:["Worldbench 资产 (*.wbasset)"];onAccepted:{editor.rememberDialogFolder("assetPresetSave",selectedFile);editor.creationFile("save_asset",root.saveId,selectedFile)}
        onRejected:editor.rememberDialogFolder("assetPresetSave",currentFolder,true)}
    ColumnLayout {
        anchors.fill:parent;spacing:0
        Rectangle {
            Layout.fillWidth:true;Layout.preferredHeight:30;color:Theme.panel
            RowLayout {
                anchors.fill:parent;anchors.leftMargin:6;anchors.rightMargin:8;spacing:8
                WorkbenchButton {objectName:"assetShelfToggle";text:(root.expanded?"▾  ":"▸  ")+(editor.libraryScope==="project"?"项目资产":"共享素材库");flat:true;implicitHeight:28;checkable:true;checked:root.expanded;onClicked:root.expanded=!root.expanded}
                WorkbenchComboBox {objectName:"libraryScope";visible:root.expanded;implicitWidth:125;model:editor.projectContentPath?["项目资产","共享素材库"]:["共享素材库"];currentIndex:editor.projectContentPath?(editor.libraryScope==="project"?0:1):0;onActivated:editor.libraryScope=editor.projectContentPath&&currentIndex===0?"project":"shared"}
                WorkbenchButton {visible:root.expanded;text:"刷新";flat:true;implicitHeight:26;onClicked:editor.refreshLibrary()}
                Label{text:root.entries.length+" 项";color:Theme.muted;font.pixelSize:11}
                Item{Layout.fillWidth:true}
                WorkbenchTextField {id:search;visible:root.expanded;Layout.preferredWidth:180;implicitHeight:24;placeholderText:"搜索资产…"}
                WorkbenchButton {visible:root.expanded;text:"+ 新建";flat:true;implicitHeight:26;onClicked:createMenu.popup()
                    Menu{id:createMenu
                        MenuItem{text:"文件夹";onTriggered:{nameDialog.mode="create";nameField.text="";nameDialog.open()}}
                        MenuItem{text:"开放结构";onTriggered:{let id=editor.structureEditor.create("新建开放结构","open");if(id)root.editorRequested(id)}}
                        MenuItem{text:"封闭结构";onTriggered:{let id=editor.structureEditor.create("新建封闭结构","closed");if(id)root.editorRequested(id)}}
                        MenuItem{text:"PCG 图";onTriggered:root.graphRequested(false)}
                        MenuItem{text:"地表材质";onTriggered:root.graphRequested(true)}
                    }
                }
                WorkbenchButton {visible:root.expanded;text:"导入…";flat:true;implicitHeight:26;onClicked:root.importRequested()}
            }
        }
        RowLayout {
            spacing:0
            visible:root.expanded;Layout.fillWidth:true;Layout.fillHeight:true
            Rectangle {
                Layout.preferredWidth:168;Layout.fillHeight:true;color:Theme.panel
                ColumnLayout {
                    anchors.fill:parent;anchors.margins:4;spacing:1
                    RowLayout {
                        Layout.fillWidth:true
                        Label{text:"文件夹";color:Theme.secondary;Layout.fillWidth:true;leftPadding:5}
                        WorkbenchButton{text:"+";flat:true;implicitWidth:26;implicitHeight:24;Accessible.name:"新建子文件夹"
                            onClicked:{nameDialog.mode="create";nameField.text="";nameDialog.open()}}
                        WorkbenchButton{text:"−";flat:true;implicitWidth:26;implicitHeight:24;enabled:!!root.folder;Accessible.name:"删除文件夹"
                            onClicked:root.askDelete("",root.folder)}
                    }
                    ListView {
                        id:folderList
                        Layout.fillWidth:true;Layout.fillHeight:true;clip:true
                        model:[null,""].concat(root.visibleFolders())
                        ScrollBar.vertical:ScrollBar{}
                        delegate:ItemDelegate {
                            id:folderRow;required property var modelData;width:ListView.view.width;height:26
                            leftPadding:8+(modelData?modelData.split("/").length*10:0)
                            contentItem:Text{text:folderRow.modelData===null?"全部资产":folderRow.modelData===""?"根目录":(root.folders.some(f=>f.startsWith(folderRow.modelData+"/"))?(root.collapsed.includes(folderRow.modelData)?"▸ ":"▾ "):"   ")+folderRow.modelData.split("/").pop()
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
                WorkbenchButton{text:"根目录";flat:true;onClicked:root.folder=""}
                WorkbenchButton{text:"↑";flat:true;enabled:!!root.folder;onClicked:{let p=root.folder.split("/");p.pop();root.folder=p.join("/")}}
                Label{text:root.folder===null?"全部资产":root.folder||"Content";elide:Text.ElideMiddle;Layout.fillWidth:true;color:Theme.secondary}
                WorkbenchButton{text:"打开目录";flat:true;onClicked:editor.revealLibraryPath(root.folder||"")}
                WorkbenchButton{text:"回收目录";flat:true;onClicked:editor.revealLibraryPath("@trash")}
            }
            GridView {
                boundsBehavior:Flickable.StopAtBounds
                id:grid;objectName:"assetShelfGrid";anchors.top:crumbs.bottom;anchors.bottom:parent.bottom;anchors.left:parent.left;anchors.right:parent.right;anchors.margins:8
                clip:true;cellWidth:150;cellHeight:142
                onContentYChanged: root.tooltipCard = null
                model:root.expanded?root.items():[]
                ScrollBar.vertical:ScrollBar{}
                delegate:Rectangle {
                    id:card;required property var modelData;objectName:"libraryCard-"+modelData.id
                    width:140;height:132;radius:3;color:drag.hovered?Theme.hover:Theme.panel;border.color:drag.dragging?Theme.accent:Theme.border
                    Column {
                        anchors.fill:parent;anchors.margins:9;spacing:5
                        Rectangle {
                            width:parent.width;height:70;color:Theme.field;radius:2
                            Item {anchors.centerIn:parent;visible:!!card.modelData.isFolder;width:58;height:44
                                Rectangle{x:2;y:2;width:24;height:12;radius:3;color:Theme.accent}
                                Rectangle{x:2;y:10;width:54;height:32;radius:3;color:Theme.accent}
                            }
                            Image {
                                anchors.fill:parent;fillMode:Image.PreserveAspectFit
                                visible:!card.modelData.isFolder;source:card.modelData.isFolder?"":editor.assetThumbnail(card.modelData.id,card.modelData.previewKey)
                            }
                        }
                        Text {text:card.modelData.name;width:parent.width;elide:Text.ElideRight;color:Theme.text;font.pixelSize:12}
                        Text {text:card.modelData.isFolder?"文件夹":root.kindName(card.modelData.kind)+(card.modelData.collection==="graphs"?"":" · "+card.modelData.width+" × "+card.modelData.height+" × "+card.modelData.depth);width:parent.width;elide:Text.ElideRight;color:Theme.muted;font.pixelSize:10}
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
                        onPressed:function(mouse){root.tooltipCard=null;if(mouse.button===Qt.RightButton){if(card.modelData.isFolder){folderMenu.path=card.modelData.path;folderMenu.popup()}else{assetMenu.assetId=card.modelData.id;assetMenu.collection=card.modelData.collection;assetMenu.popup()}return;}root.dragCancelled=false;startPoint=Qt.point(mouse.x,mouse.y);dragging=false}
                        onPositionChanged:function(mouse){
                            if(!pressedButtons) root.tooltipCard=card
                            if((pressedButtons&Qt.LeftButton)&&Math.hypot(mouse.x-startPoint.x,mouse.y-startPoint.y)>8){dragging=true;root.dragActive=true}
                            if(dragging&&!root.dragCancelled&&root.viewport&&!card.modelData.isFolder){let p=mapToItem(root.viewport,mouse.x,mouse.y);root.viewport.previewAsset(card.modelData.id,p.x,p.y)}
                        }
                        onReleased:function(mouse){
                            const shouldDrop=dragging&&!root.dragCancelled&&root.viewport
                            const p=root.viewport?mapToItem(root.viewport,mouse.x,mouse.y):Qt.point(-1,-1)
                            const assetId=card.modelData.id
                            const dropFolder=root.folderUnderPoint(mapToItem(root,mouse.x,mouse.y))
                            const sourceFolder=card.modelData.isFolder?card.modelData.path:undefined
                            // Committing can replace this delegate. Release the
                            // library's Escape shortcut before changing models.
                            dragging=false;root.dragActive=false
                            if(shouldDrop&&dropFolder!==undefined){root.viewport.clearAssetPreview();if(sourceFolder!==undefined){editor.renameAssetFolder(sourceFolder,(dropFolder?dropFolder+"/":"")+sourceFolder.split("/").pop())}else editor.moveLibraryAsset(assetId,dropFolder);return}
                            if(shouldDrop&&sourceFolder===undefined){if(p.x>=0&&p.x<root.viewport.width&&p.y>=0&&p.y<root.viewport.height){root.viewport.forceActiveFocus();root.viewport.dropAsset(assetId,p.x,p.y)}else root.viewport.clearAssetPreview()}
                        }
                        onCanceled:{dragging=false;root.dragActive=false;if(root.viewport)root.viewport.clearAssetPreview()}
                        onDoubleClicked:{if(card.modelData.isFolder)root.folder=card.modelData.path;else root.editorRequested(card.modelData.id)}
                    }

                }
            }
            Column {
                anchors.centerIn:parent;spacing:10;visible:grid.count===0
                Label {anchors.horizontalCenter:parent.horizontalCenter;text:search.text?"没有匹配的资产":root.folder!==null?"文件夹为空":"从资源管理器拖入资产";color:Theme.secondary}
                WorkbenchButton {anchors.horizontalCenter:parent.horizontalCenter;visible:!search.text && root.folder===null;text:"导入第一个资产";onClicked:root.importRequested()}
            }
        }
    }
    }
}
