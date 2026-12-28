import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
Pane {
 readonly property alias outliner:sceneList
 padding:0
 background:Rectangle { color:Theme.panel }
 palette.window:Theme.panel; palette.windowText:Theme.text
 palette.base:Theme.field; palette.text:Theme.text
 palette.button:Theme.raised; palette.buttonText:Theme.text
 palette.highlight:Theme.selection; palette.highlightedText:Theme.text
 palette.placeholderText:Theme.muted
 property size kddockwidgets_min_size:Qt.size(280,400)
 SplitView {
  anchors.fill:parent;orientation:Qt.Vertical
  ColumnLayout {
   objectName:"sceneOutliner"
   SplitView.preferredHeight:250;SplitView.minimumHeight:120;spacing:2
   RowLayout{Layout.fillWidth:true;Layout.margins:8
    Label{text:qsTr("场景大纲");font.bold:true;color:Theme.text;Layout.fillWidth:true}
    WorkbenchIconButton {
     objectName:"sceneMaterial"
     glyph:"material";hint:qsTr("场景地表材质")
     focusPolicy:Qt.StrongFocus
     checkable:true;checked:sceneLayers.visible
     onClicked:sceneLayers.visible=!sceneLayers.visible
    }
    WorkbenchButton {text:qsTr("+ 全局雕刻层");onClicked:editor.addSculptLayer();enabled:!editor.assetBusy}
   }
   ColumnLayout {
    id:sceneLayers
    visible:false
    Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
    spacing:Theme.rowGap
    enabled:!editor.assetBusy
    SurfaceLayerBar {
     objectName:"sceneMaterialBar"
     Layout.fillWidth:true;creating:true;quickOnly:true
     layerData:({scope:"scene"})
     onApply:function(preset,scope){editor.creationEdit("surfacePreset",{preset:preset,scope:scope})}
    }
    WorkbenchComboBox {
     objectName:"surfaceOrder"
     Layout.fillWidth:true;Layout.minimumWidth:0
     readonly property var layers:visible ? editor.pcgVolumes.slice().sort((a,b)=>(b.priority||0)-(a.priority||0)) : []
     model:layers.map(v=>(v.enabled?"":"○ ")+(v.priority||0)+"  "+v.name)
     currentIndex:layers.findIndex(v=>v.id===editor.selectedNode)
     displayText:currentIndex<0?qsTr("选择图层 · 优先级从高到低"):currentText
     onActivated:function(i){editor.selectedNode=layers[i].id}
    }
   }
   SceneOutliner { id:sceneList; Layout.fillWidth:true; Layout.fillHeight:true }
  }
  WorkbenchScrollView {
   id:details;objectName:"sceneDetailsScroll"
   SplitView.fillHeight:true;SplitView.minimumHeight:200;clip:true;contentWidth:availableWidth
   ColumnLayout {
    width:details.availableWidth;spacing:12
    property var selectedLayer:editor.layerDetails
    ColumnLayout {
     Layout.fillWidth:true;Layout.margins:10;spacing:8
     readonly property bool sea:editor.selectedNode==="scene-sea"
     visible:sea || editor.selectedNode==="terrain-foundation"
     Label{text:parent.sea?qsTr("海面高度 · Y"):qsTr("地壳厚度 · 格");font.bold:true;color:Theme.text}
     WorkbenchSpinBox {
      objectName:"sceneVerticalValue";Layout.fillWidth:true
      from:parent.sea?-64:1;to:parent.sea?319:382;editable:true
      enabled:!editor.commandBusy && !editor.exportBusy
      value:parent.sea?editor.seaLevel:editor.crustThickness
      function commitValue(cancelled){
       if(!cancelled){
        if(parent.sea)editor.setSeaLevel(value)
        else editor.setCrustThickness(value,moveContents.checked)
       }
       value=Qt.binding(()=>parent.sea?editor.seaLevel:editor.crustThickness)
      }
      onValueModified:if(!scrubbing)commitValue(false)
      onScrubFinished:cancelled=>commitValue(cancelled)
     }
     WorkbenchCheckBox{id:moveContents;visible:!parent.sea;checked:true;text:qsTr("数值调整时同步移动地形和实例")}
     Label{Layout.fillWidth:true;wrapMode:Text.WordWrap;color:Theme.secondary;text:parent.sea?qsTr("海平面独立于河道和湖泊。"):qsTr("地表 Y = ")+(editor.crustThickness-64)+qsTr(" · 选择工具拖动绿色轴整体抬升。")}
    }
    EnvironmentPanel{Layout.fillWidth:true;visible:editor.selectedNode.indexOf("environment")===0}
    CreationDetails{Layout.fillWidth:true;visible:editor.creationDetails.valid}
    TerrainPanel{Layout.fillWidth:true;visible:editor.terrainDetails.valid}
    ColumnLayout {
    Layout.fillWidth:true;visible:editor.selectedNode!=="scene-sea" && !editor.creationDetails.valid && !editor.terrainDetails.valid && editor.selectedNode.indexOf("environment")!==0;spacing:12
    property var selectedLayer:editor.layerDetails
    readonly property bool legacyLayer:selectedLayer.id==="terrain-base-1"
    PanelHeading {
     Layout.leftMargin:12;Layout.rightMargin:8
     title:qsTr("详细信息");glyph:"terrain";helpName:"layerDetailsHelp"
     hint:parent.selectedLayer.foundation?qsTr("基础实例固定工程范围。选中后笔刷只修改基础地形，被上层遮挡时可独显检查。"):
         (parent.legacyLayer?qsTr("兼容层保留原有全局高度修改。"):qsTr("全局雕刻层的修改保存在场景坐标中。"))+qsTr("要让修改随实例变换，请在大纲选择该地形实例。")
    }
    WorkbenchTextField {readOnly:parent.selectedLayer.foundation; text:parent.selectedLayer.name;Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;onEditingFinished:editor.renameSculptLayer(text)}
    Label{text:parent.selectedLayer.foundation?qsTr("类型   基础地形实例（固定工程范围）"):parent.legacyLayer?qsTr("类型   兼容全局雕刻层"):qsTr("类型   全局雕刻层");color:Theme.secondary;Layout.leftMargin:12}
    Label{text:qsTr("尺寸   ")+parent.selectedLayer.width+" × "+parent.selectedLayer.depth+qsTr(" 方块");color:Theme.secondary;Layout.leftMargin:12}
    Label{text:qsTr("原点   X ")+parent.selectedLayer.originX+" / Z "+parent.selectedLayer.originZ;color:Theme.secondary;Layout.leftMargin:12}
    Label{text:qsTr("高度   Y ")+parent.selectedLayer.minY+" … "+parent.selectedLayer.maxY;color:Theme.secondary;Layout.leftMargin:12}
    Label{text:qsTr("海平面   ")+parent.selectedLayer.seaLevel; color:Theme.secondary;Layout.leftMargin:12}
    Label{text:qsTr("种子   ")+parent.selectedLayer.seed; color:Theme.secondary;Layout.leftMargin:12}
    Label{text:qsTr("雕刻列   ")+parent.selectedLayer.editedColumns;color:Theme.secondary;Layout.leftMargin:12}
    WorkbenchButton {text:qsTr("移除此雕刻层");visible:parent.selectedLayer.removable;Layout.fillWidth:true;Layout.margins:12;onClicked:editor.removeSculptLayer()}
    Label{text:qsTr("体素修改   ")+parent.selectedLayer.overrideCells+qsTr(" 格");color:Theme.secondary;Layout.leftMargin:12}
    }
   }
  }
 }
}
