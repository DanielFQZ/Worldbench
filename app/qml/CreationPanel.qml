import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore
import Worldbench 1.0

Pane {
 id:panel;objectName:"creationPanel";padding:0
 property var controller:editor
 property var asset:({})
 readonly property string kind:asset.kind || ""
 readonly property bool rangePreset:kind==="range" || kind==="materialRange"
 readonly property bool graph:rangePreset || ["graph","material"].includes(kind)
 property Item assetViewport
 readonly property var mappingTarget: graph ? workspaceLoader.item?.mappingTarget : null
 signal placeRequested()
 signal assetRequested(string id)
 background:Rectangle{color:Theme.panel}
 Loader {
  id:workspaceLoader
  objectName:"assetWorkspaceLoader"
  anchors.fill:parent
  sourceComponent:panel.kind==="mapping"?mappingPage:panel.kind==="riverProfile"?riverPage:panel.graph?graphPage:panel.kind==="terrain"?terrainPage:
                  ["open","closed"].includes(panel.kind)?structurePage:null
 }
 Component {id:mappingPage;ColorMappingEditor {assetId:panel.asset.id||"";onAssetRequested:id=>panel.assetRequested(id)}}
 Component {id:riverPage;RiverEditor {assetId:panel.asset.id||""}}
 Component {
  id:graphPage
  ColumnLayout {
   readonly property alias mappingTarget: pcgEditor
   RowLayout {Layout.fillWidth:true;Layout.margins:8
    Label{text:panel.kind==="materialRange"?qsTr("地表材质范围预设"):panel.kind==="material"?qsTr("地表材质"):panel.kind==="range"?qsTr("PCG 范围预设"):qsTr("PCG 节点图");color:Theme.secondary}
    WorkbenchTextField {Layout.fillWidth:true;text:panel.asset.name||"";maximumLength:128
     onEditingFinished:if(text!==panel.asset.name && !editor.renameLibraryAsset(panel.asset.id,text))text=panel.asset.name
    }
    WorkbenchButton {text:qsTr("在地表放置范围");onClicked:{editor.beginPlacement(panel.asset.id);panel.placeRequested()}}
   }
   PcgGraphEditor {id:pcgEditor;Layout.fillWidth:true;Layout.fillHeight:true;graphId:panel.asset.id||"";rangePreset:panel.rangePreset;onGraphImported:id=>panel.assetRequested(id)}
  }
 }
 Component {
  id:structurePage
  AssetEditor {
   id:structurePageEditor
   assetId:panel.asset.id||"";kind:panel.kind;onPlaceRequested:panel.placeRequested()
   Binding {target:panel;property:"assetViewport";value:structurePageEditor.buildingViewport}
  }
 }
 Component {
  id:terrainPage
  ColumnLayout {
   id:workspace
   Binding {target:panel;property:"assetViewport";value:terrainView}
   spacing:0
   Settings {id:prefs;category:"TerrainWorkspace";property int splitMode:0;property bool showInstance:true}
   readonly property real workWidth: width-(terrainControls.visible?terrainControls.width:0)
   readonly property bool horizontal:workWidth>=865 && (prefs.splitMode===1 || (prefs.splitMode===0 && workWidth>height*1.45))
   readonly property var details:editor.terrainDetails
   readonly property bool activeTerrain:!!details.valid && details.id===panel.asset.id
   readonly property int previewEdge:activeTerrain ? (details.previewEdge ?? 192) : 192
   property string scaleEditingId:""
   readonly property bool moving:graphView.terrainScrubbing || divider.pressed || !!scaleEditingId
   readonly property string scaleSignature:activeTerrain ? JSON.stringify([details.id,details.width,details.depth,
       details.low,details.high,details.sampleX,details.sampleZ,details.buildEdge,previewEdge,
       details.y,details.rotationY,details.scaleX,details.scaleY,details.scaleZ,editor.seaLevel]) : ""
   property string observedTerrain:""
   property int observedEdge:0
   property bool customPreview:false
   onScaleSignatureChanged:{
       if(!activeTerrain || !graphView || !preview)return
       // Changing the preview size alone does not invalidate a completed build.
       if(observedTerrain!==details.id)customPreview=false
       else if(observedEdge!==previewEdge)customPreview=true
       observedTerrain=details.id
       observedEdge=previewEdge
       graphView.unbuilt=editor.terrainPending(details.id)
       graphView.updateStates()
       graphView.queueField(false)
       queuePreview()
   }
   function finishScaleEdit(cancelled){
       if(!scaleEditingId)return
       editor.endTerrainEdit(cancelled || scaleEditingId!==panel.asset.id)
       scaleEditingId=""
   }
   Component.onDestruction:finishScaleEdit(true)
   readonly property string target:lockResult.checked?"":graphView.detailId
   readonly property bool comparable:!!target && (graphView.graph.connections||[]).some(c=>c.toNode===target && c.toPort==="value")
   function updatePreview() {
       if(!visible || !panel.asset.id || editor.generatingTerrain)return
       const draft=graphView.pendingTerrain
       const selected=graphView.node(target)
       const compare=comparable && compareInput.checked
       const useNode=selected && (selected.type!=="output_height" || compare)
       const evaluate=useNode || graphView.unbuilt || customPreview || !!scaleEditingId || overlay.currentIndex
       editor.previewGraphTerrain(panel.asset.id,draft || (evaluate ? graphView.graph:{}),useNode?target:"",compare?divider.value:-1,moving?Math.min(72,previewEdge):previewEdge,overlay.currentIndex,Math.round(opacitySlider.value*100))
   }
   Timer {id:preview;interval:workspace.moving?34:130;onTriggered:workspace.updatePreview()}
   function queuePreview(){if(!moving || !preview.running)preview.restart()}
   onMovingChanged:preview.restart()
   onTargetChanged:preview.restart()
   onVisibleChanged:if(visible)preview.restart();else finishScaleEdit(true)
   Connections {
    target:editor
    function onGenerationChanged(){if(!editor.generatingTerrain)preview.restart()}
    function onTerrainBuildFinished(success){if(success)workspace.customPreview=false;preview.restart()}
   }
   TerrainScaleBar {
    objectName:"terrainScaleBar"
    Layout.fillWidth:true
    Layout.minimumWidth:0
    terrain:workspace.activeTerrain ? (workspace.details.tileGroup ?
            Object.assign({},workspace.details,{width:workspace.details.domainWidth,depth:workspace.details.domainDepth}) :
            workspace.details) : ({})
    enabled:workspace.activeTerrain && (!editor.assetBusy || !!workspace.scaleEditingId || editor.generatingTerrain)
    building:editor.generatingTerrain
    pending:graphView.unbuilt
    returnFocusTarget:editor.cameraController
    canBuild:!!graphView.graph.id && !editor.commandBusy && !workspace.scaleEditingId
    onScrubStarted:{
        if(!workspace.activeTerrain)return
        workspace.scaleEditingId=panel.asset.id
        editor.beginTerrainEdit()
    }
    onScrubFinished:cancelled=>workspace.finishScaleEdit(cancelled)
    onEditRequested:function(key,nextValue){
        if(!workspace.activeTerrain || (workspace.scaleEditingId && workspace.scaleEditingId!==panel.asset.id))return
        const options={}
        options[key]=nextValue
        editor.setTerrainOptions(options)
    }
    onBuildRequested:if(workspace.activeTerrain)editor.generateTerrain(graphView.graphId,graphView.graph,0,0)
   }
   RowLayout {
    Layout.fillWidth:true;Layout.margins:6
    WorkbenchButton {
     objectName:"toggleTerrainControls";visible:workspace.width>=820;text:prefs.showInstance?qsTr("收起实例"):qsTr("实例信息")
     onClicked:prefs.showInstance=!prefs.showInstance
    }
    WorkbenchComboBox {objectName:"terrainLayout";model:[qsTr("自动分屏"),qsTr("左右分屏"),qsTr("上下分屏")];currentIndex:prefs.splitMode
     onActivated:prefs.splitMode=currentIndex
     Layout.preferredWidth:112
    }
    WorkbenchCheckBox {id:lockResult;text:qsTr("锁定最终输出");onToggled:preview.restart()}
    WorkbenchCheckBox {id:compareInput;visible:workspace.width>=720;enabled:workspace.comparable;text:qsTr("对比输入");onToggled:preview.restart()}
    WorkbenchSlider {id:divider;visible:workspace.comparable&&compareInput.checked;Layout.preferredWidth:100;value:.5;onMoved:workspace.queuePreview()}
    Label {text:editor.generatingTerrain?qsTr("正在构建…"):graphView.node(workspace.target)?graphView.nodeSpec(graphView.node(workspace.target)).name:qsTr("最终高度");color:Theme.secondary;Layout.fillWidth:true;elide:Text.ElideRight}
    Label {visible:workspace.width>=820 && (workspace.moving || !!workspace.target);text:workspace.moving?qsTr("快速预览"):qsTr("节点预览");color:Theme.secondary}
    WorkbenchComboBox {id:style;visible:workspace.width>1220;model:[qsTr("高山雪线"),qsTr("峡谷岩层"),qsTr("峡谷至雪岭")]}
    WorkbenchButton {text:qsTr("创建配套材质");visible:style.visible;enabled:!editor.generatingTerrain;onClicked:if(editor.createLandscapeMaterial(style.currentIndex+1))panel.assetRequested(editor.pcgGraphs[editor.pcgGraphs.length-1].id)}
   }
   SplitView {
    Layout.fillWidth:true;Layout.fillHeight:true
    WorkbenchScrollView {
     id:terrainControls;objectName:"terrainInstanceSidebar";visible:prefs.showInstance && workspace.width>=820
     SplitView.preferredWidth:278;SplitView.minimumWidth:244
     SplitView.maximumWidth:Math.max(244,Math.min(420,workspace.width-560))
     clip:true;contentWidth:availableWidth
     TerrainPanel {width:terrainControls.availableWidth;showScale:false;enabled:editor.selectedNode===panel.asset.id&&!editor.assetBusy&&!editor.generatingTerrain}
    }
    SplitView {
     SplitView.fillWidth:true
     orientation:workspace.horizontal?Qt.Horizontal:Qt.Vertical
     Item {
      SplitView.preferredHeight:Math.round(workspace.height*.46)
      SplitView.preferredWidth:Math.round(workspace.workWidth*.41)
      SplitView.minimumWidth:workspace.horizontal?285:0
      SplitView.minimumHeight:125
      VoxelViewport {
       id:terrainView;objectName:"terrainAssetViewport";anchors.fill:parent
       editor:panel.controller.assetInspector
       navigationSource:panel.controller.cameraController
       textureAnisotropy:panel.controller.cameraController?.textureAnisotropy ?? 8
      }
      ViewportIconButton {
       x:12;y:12;glyph:"sun";hint:qsTr("地貌光照预览");checkable:true;checked:panel.controller.assetInspector.environmentDetails.enabled
       onClicked:panel.controller.assetInspector.setEnvironment({enabled:!panel.controller.assetInspector.environmentDetails.enabled})
      }
      RowLayout {
       anchors {top:parent.top;right:parent.right;margins:10}
       WorkbenchSlider {
        id:opacitySlider;visible:overlay.currentIndex>0 && terrainView.width>275
        value:.75;Layout.preferredWidth:82;onMoved:workspace.queuePreview()
        ToolTip.visible:pressed;ToolTip.text:qsTr("叠加强度 ")+Math.round(value*100)+"%"
       }
       WorkbenchComboBox {
        id:overlay;objectName:"terrainOverlay";Layout.preferredWidth:130
        model:[qsTr("节点高度"),qsTr("叠加灰度"),qsTr("叠加伪彩色"),qsTr("表面法线"),qsTr("地形遮蔽"),qsTr("湿度与水系"),qsTr("侵蚀量"),qsTr("沉积量"),qsTr("裸岩权重"),qsTr("河岸权重")]
        onActivated:preview.restart()
       }
      }
      Rectangle {
       visible:!overlay.currentIndex && parent.height>150
       anchors {bottom:parent.bottom;left:parent.left;margins:12}
       color:"#cc17191b";radius:4;width:226;height:38
       Label {x:10;y:3;text:qsTr("低地");color:Theme.text;font.pixelSize:11}
       Label {x:95;y:3;text:qsTr("山岩");color:Theme.text;font.pixelSize:11}
       Label {x:187;y:3;text:qsTr("高峰");color:Theme.text;font.pixelSize:11}
       Rectangle {x:10;y:23;width:206;height:6;gradient:Gradient {
        orientation:Gradient.Horizontal
        GradientStop{position:0;color:"#1f5254"}
        GradientStop{position:.25;color:"#628f50"}
        GradientStop{position:.5;color:"#b09c66"}
        GradientStop{position:.7;color:"#807670"}
        GradientStop{position:1;color:"#f5faff"}
       }}
      }
      property var terrain:panel.asset
      property string boundTerrain:""
      function refresh(){
          if(!terrain || !terrain.id || !visible)return
          // A pending graph also needs its inspector bound before the
          // asynchronous node preview arrives. Keep the last valid mesh
          // when editing this same graph.
          if(boundTerrain!==terrain.id) {
              if(panel.controller.showAssetPreview(terrain.id))boundTerrain=terrain.id
          }
          workspace.queuePreview()
      }
      onTerrainChanged:refresh()
      onVisibleChanged:refresh()
      Component.onCompleted:refresh()
     }
    PcgGraphEditor {
     id:graphView;SplitView.minimumWidth:workspace.horizontal?530:0;SplitView.fillWidth:workspace.horizontal;SplitView.minimumHeight:190;SplitView.fillHeight:!workspace.horizontal;terrainMode:true;graphId:panel.asset.id||""
     onPendingTerrainChanged:workspace.queuePreview()
     onFieldSignatureChanged:preview.restart()
    }
    }
   }
  }
 }
}
