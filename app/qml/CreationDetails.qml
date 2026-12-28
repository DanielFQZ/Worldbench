import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

ColumnLayout {
 id:root;objectName:"creationDetailsPanel"
 property var detailsData:editor.creationDetails
 property string objectKind:detailsData.kind||""
 property string objectId:detailsData.id||""
 property bool parameterGesture:false
 property var gestureStart:{}
 property int valueEpoch:0
 property var parameterSpecs:[]
 property string parameterSignature:""
 function refreshParameters(){let g=editor.graphData(detailsData.graphId||""),specs=(g.nodes||[]).filter(n=>n.type==="parameter"),sig=JSON.stringify(specs);if(sig!==parameterSignature){parameterSignature=sig;parameterSpecs=specs}}
 function beginParameter(pose){gestureStart=detailsData;parameterGesture=editor.beginCreationParameterEdit(!!pose)}
 function finishParameter(cancel){if(parameterGesture){parameterGesture=false;editor.endCreationParameterEdit(cancel);valueEpoch++}}
 onObjectIdChanged:finishParameter(true)
 onVisibleChanged:if(!visible)finishParameter(true)
 onDetailsDataChanged:refreshParameters()
 Component.onDestruction:finishParameter(true)
 spacing:9
 function patch(key,value,preview){
  if(JSON.stringify(detailsData[key])===JSON.stringify(value))return
  let changes={};changes[key]=value;let data={kind:objectKind,id:objectId,changes:changes}
  if(preview){if(parameterGesture)editor.previewCreationParameter("patch",data)}
  else if(["presets","volumes"].includes(objectKind) && ["position","min","max","rotation","scale"].includes(key)){
   if(editor.beginCreationParameterEdit(true)){
    const ok=editor.previewCreationParameter("patch",data)
    editor.endCreationParameterEdit(!ok)
   }
   valueEpoch++
  }
  else editor.creationEdit("patch",data)
 }
 PanelHeading {
  Layout.leftMargin:12;Layout.rightMargin:8
  title:root.objectKind==="roadNetworks"?qsTr("路网 · ")+root.detailsData.count+qsTr(" 个节点"):root.objectKind==="roadNodes"?qsTr("道路节点"):root.objectKind==="waterSystems"?qsTr("水系 · ")+root.detailsData.count+qsTr(" 个节点"):root.objectKind==="volumes"?(root.detailsData.surfaceMaterial?qsTr("地表材质范围"):qsTr("PCG 范围")):root.objectKind==="presets"?qsTr("结构实例"):root.objectKind==="waterNodes"?(root.detailsData.excludeSea?qsTr("排除海水"):root.detailsData.basin?qsTr("湖泊"):qsTr("河道节点")):""
  glyph:["roadNetworks","roadNodes"].includes(root.objectKind)?"road":root.objectKind==="waterSystems"?"water":root.objectKind==="waterNodes"?(root.detailsData.excludeSea?"excludeSea":root.detailsData.basin?"lake":"river"):root.objectKind==="presets"?"open":root.objectKind==="volumes"?(root.detailsData.surfaceMaterial?"material":"graph"):""
  hint:root.objectKind==="volumes"?qsTr("在移动模式下拖动顶点，拖动加号插点，Shift + 单击删除顶点。拖动顶边或高度箭头调整上下界。保存为资产后保留轮廓和参数，跨工程使用时可重新绑定地貌。"):
       ""
 }
 WorkbenchTextField {visible:!["roadNetworks","waterSystems"].includes(root.objectKind);Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;text:root.detailsData.name||"";onEditingFinished:root.patch("name",text)}
 Loader {
  Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
  active:["waterNodes","waterSystems"].includes(root.objectKind);visible:active
  sourceComponent:Component{WaterDetails {source:root.detailsData}}
 }
 Loader {
  Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
  active:["roadNodes","roadNetworks"].includes(root.objectKind);visible:active
  sourceComponent:Component{RoadDetails {source:root.detailsData}}
 }
 ColumnLayout {
  id:reference
  SurfaceLayerBar {
   visible:reference.range
   objectName:"sceneSurfaceLayer"
   Layout.fillWidth:true
   layerData:root.detailsData
   allowTerrain:!!layerData.sourceId
   allowScene:!layerData.sourceId
   onApply:function(preset,scope){editor.creationEdit("surfacePreset",{id:root.objectId,preset:preset})}
   onEdit:function(key,next,preview){root.patch(key,next,preview)}
   showPreview:reference.range && !!layerData.surfaceMaterial
   onLayerDataChanged:previewSource=""
   onPreviewRequested:function(mode){
      const g=editor.graphData(layerData.graphId)
      const map=(g.nodes||[]).find(n=>n.type==="color_blocks")
      const input=(g.nodes||[]).find(n=>n.type==="scene_color" || n.type==="scene_quick")
      const key=mode===3?"@actual":mode===2?"@blocks":map?.id||input?.id
      previewSource=mode && key?editor.pcgPreview(layerData.graphId,key,root.objectId):""
   }
   onScrubStarted:root.beginParameter()
   onScrubFinished:function(cancelled){root.finishParameter(cancelled)}
  }
  objectName:"creationAssetReference"
  readonly property bool range:root.objectKind==="volumes"
  visible:range||root.objectKind==="presets"
  Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;spacing:5
  Label {text:reference.range?(root.detailsData.surfaceMaterial?qsTr("地表材质"):qsTr("散布图")):qsTr("结构资产");color:Theme.secondary}
  ReferencePicker {
   objectName:"instanceAsset"
   Layout.fillWidth:true;Layout.minimumWidth:0
   version:root.detailsData.referenceKey||""
   label:root.detailsData.referenceName||""
   kind:reference.range?"graph":"structure"
   filterKind:reference.range?(root.detailsData.surfaceMaterial?"material":"graph"):""
   selected:reference.range?(root.detailsData.graphId||""):(root.detailsData.assetId||"")
   onChosen:id=>root.patch(reference.range?"graphId":"assetId",id)
  }
 }
 RowLayout {
  visible:reference.range
  Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
  Label {text:qsTr("轮廓 · %1 个顶点").arg(root.detailsData.polygon?.length||4);color:Theme.secondary;Layout.fillWidth:true;elide:Text.ElideRight}
  WorkbenchButton {
   objectName:"resetVolumePolygon"
   visible:!!root.detailsData.polygon?.length;enabled:!editor.commandBusy && !editor.exportBusy
   text:qsTr("恢复矩形");onClicked:root.patch("polygon",[])
  }
 }
  MappingPresetBar {
   Layout.leftMargin:12;Layout.rightMargin:12
   visible:reference.range && !!root.detailsData.surfaceMaterial
   objectName:"surfaceMappingBar"
   Layout.fillWidth:true
   currentId:root.detailsData.graphId||""
   entries:visible ? (editor.pcgGraphs,editor.mappingGraphs()) : []
   viewMode:editor.surfaceView
   onViewRequested: mode => editor.surfaceView=mode
   onSaveRequested: name => editor.creationEdit("saveMapping",{id:root.objectId,name:name})
   onApplyRequested: graph => editor.creationEdit("applyMapping",{id:root.objectId,graphId:graph})
  }

 Repeater {
  model:root.objectKind==="volumes"?[{key:"min",name:qsTr("范围下界")},{key:"max",name:qsTr("范围上界")},{key:"rotation",name:qsTr("旋转（度）")}]:root.objectKind==="presets"?[{key:"position",name:qsTr("位移")},{key:"rotation",name:qsTr("旋转（Y 轴90°步进）")},{key:"scale",name:qsTr("整数缩放 / 负值镜像")}]:[]
  delegate:ColumnLayout {
   required property var modelData
   id:triplet;Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
   Label{text:triplet.modelData.name;color:Theme.secondary}
   RowLayout {
    Layout.fillWidth:true
    Repeater {model:3
     delegate:ColumnLayout {required property int index;Layout.fillWidth:true;Layout.minimumWidth:0;Layout.preferredWidth:1
      Label{text:["X","Y","Z"][index];color:["#e88b8b","#9bd497","#70a9ff"][index]}
      WorkbenchSpinBox {objectName:"creation_"+triplet.modelData.key+"_"+index;Layout.fillWidth:true;Layout.minimumWidth:0;Layout.preferredWidth:1;compact:true;
       property bool scaleField:root.objectKind==="presets"&&triplet.modelData.key==="scale"
       enabled:!(root.objectKind==="presets"&&triplet.modelData.key==="rotation"&&index!==1)
       from:scaleField?-8:root.objectKind==="volumes"&&triplet.modelData.key==="max"?Math.floor(root.detailsData.min[index])+1:-100000
       to:scaleField?8:root.objectKind==="volumes"&&triplet.modelData.key==="min"?Math.ceil(root.detailsData.max[index])-1:100000
       value:{root.valueEpoch;return (root.detailsData[triplet.modelData.key]||[0,0,0])[index]}
       stepSize:triplet.modelData.key==="rotation" && root.objectKind==="presets"?90:1;dragStep:stepSize
       onScrubStarted:root.beginParameter(true);onScrubFinished:function(cancelled){root.finishParameter(cancelled)}
       onValueEdited:function(nextValue,preview){
        let v=(root.detailsData[triplet.modelData.key]||[0,0,0]).slice()
        v[index]=scaleField&&preview&&nextValue===0?((root.gestureStart.scale||[1,1,1])[index]>0?-1:1):nextValue
        root.patch(triplet.modelData.key,v,preview)
       }
      }
     }
    }
   }
  }
 }
 ColumnLayout {
  visible:root.objectKind==="volumes";Layout.fillWidth:true;Layout.margins:12
  Label{text:qsTr("过渡宽度（格）")}
  WorkbenchSpinBox {objectName:"creation_transition";from:0;to:4096;value:{root.valueEpoch;return root.detailsData.transition||0}
   onScrubStarted:root.beginParameter();onScrubFinished:function(cancelled){root.finishParameter(cancelled)};onValueModified:root.patch("transition",value,scrubbing)}
  Label{text:qsTr("实例参数覆盖");font.bold:true}
  Repeater {model:root.parameterSpecs
   delegate:RowLayout {required property var modelData;Layout.fillWidth:true;Label{text:modelData.parameters.name||qsTr("参数");Layout.fillWidth:true}
    WorkbenchSpinBox{objectName:"creation_override_"+modelData.parameters.name;onScrubStarted:root.beginParameter();onScrubFinished:function(cancelled){root.finishParameter(cancelled)};from:-100000000;to:100000000;value:Math.round(((root.detailsData.overrides||{})[modelData.parameters.name]===undefined?modelData.parameters.default:(root.detailsData.overrides||{})[modelData.parameters.name])*1000);textFromValue:function(v){return String(v/1000)};valueFromText:function(t){return Math.round(Number(t)*1000)};stepSize:100;onValueModified:{let p=Object.assign({},root.detailsData.overrides||{});p[modelData.parameters.name]=value/1000;root.patch("overrides",p,scrubbing)}}
   }
  }
  Label{text:qsTr("随机种子")}
  WorkbenchSpinBox {objectName:"creation_seed";from:0;to:1000000;value:{root.valueEpoch;return root.detailsData.seed===undefined?1:root.detailsData.seed}
   onScrubStarted:root.beginParameter();onScrubFinished:function(cancelled){root.finishParameter(cancelled)};onValueModified:root.patch("seed",value,scrubbing)}
  Label{text:qsTr("绑定地貌实例（空为独立范围）");color:Theme.secondary}
  RowLayout {
   Layout.fillWidth:true;spacing:9
   ReferencePicker {
    Layout.fillWidth:true;Layout.minimumWidth:0
    version:root.detailsData.terrainKey||""
    objectName:"boundTerrain"
    kind:"terrain";options:visible&&root.detailsData.valid?editor.sceneNodesSnapshot().filter(n=>n.kind==="heightmap"):[]
    selected:root.detailsData.sourceId||""
    label:selected?"":qsTr("独立范围");allowClear:true
    onChosen:function(id){
     if((!id && root.detailsData.scope==="terrain") || (id && root.detailsData.scope==="scene"))
      editor.creationEdit("patch",{kind:"volumes",id:root.objectId,changes:{sourceId:id,scope:"polygon"}})
     else root.patch("sourceId",id)
    }
   }
  }
  WorkbenchCheckBox {text:qsTr("仅实际贡献区域");checked:root.detailsData.contributionOnly!==false;onToggled:root.patch("contributionOnly",checked)}
 }
 WorkbenchButton {objectName:"storePcgAsset";Layout.margins:12;text:qsTr("将范围加入资产库");visible:root.objectKind==="volumes";onClicked:editor.storePcgAsset(root.detailsData.id)}
 WorkbenchButton {Layout.margins:12;text:qsTr("保存为资产预设…");visible:root.objectKind==="presets";onClicked:{presetFile.currentFolder=editor.dialogFolder("assetPresetSave");presetFile.open()}}
 FileDialog{id:presetFile;fileMode:FileDialog.SaveFile;nameFilters:[qsTr("Worldbench资产 (*.wbasset)")];onRejected:editor.rememberDialogFolder("assetPresetSave",currentFolder,true);onAccepted:{editor.rememberDialogFolder("assetPresetSave",selectedFile);editor.saveAssetPreset(root.detailsData.id,selectedFile)}}
 WorkbenchButton {Layout.margins:12;text:root.objectKind==="roadNetworks"?qsTr("删除整个路网"):qsTr("删除此对象");visible:root.objectKind!=="waterSystems";onClicked:editor.creationEdit("remove",{kind:root.detailsData.kind,id:root.detailsData.id})}
}
