import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
ColumnLayout {
 id:panel
 objectName:"selectionSettings"
 spacing:8
 property var area:editor.selection
 property var bounds:editor.layerDetails
 property string selectionKey:[area.valid,area.minX,area.minZ,area.maxX,area.maxZ,bounds.originX,bounds.originZ,bounds.width,bounds.depth].join(":")
 property var coordinates:[0,0,0,0]
 onSelectionKeyChanged:coordinates=area.valid?[area.minX,area.minZ,area.maxX,area.maxZ]:[bounds.originX,bounds.originZ,bounds.originX+bounds.width-1,bounds.originZ+bounds.depth-1]
 component PanelAction: WorkbenchButton {
  id:btn
  required property string glyph
  required property string hint
  Layout.fillWidth:true;Layout.preferredWidth:1
  ToolTip.visible:hovered;ToolTip.delay:350;ToolTip.text:hint
  Accessible.name:hint
  contentItem:RowLayout {
   spacing:5
   Item {Layout.fillWidth:true}
   WorkbenchGlyph {kind:btn.glyph;ink:btn.enabled?Theme.text:Theme.disabled}
   Label {visible:btn.text!=="";text:btn.text;color:btn.enabled?Theme.text:Theme.disabled}
   Item {Layout.fillWidth:true}
  }
 }
 Label {
  text:area.valid?area.width+" × "+area.depth+qsTr(" 格"):qsTr("未选择区域")
  Layout.leftMargin:12;color:area.valid?Theme.accent:Theme.secondary
 }
 RowLayout {
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  PanelAction {glyph:"all";hint:qsTr("选择世界中心 64 × 64 格");onClicked:{
   const x=bounds.originX+Math.floor(bounds.width/2),z=bounds.originZ+Math.floor(bounds.depth/2)
   editor.setSelection(x-32,z-32,x+31,z+31)
  }}
  PanelAction {objectName:"selectWholeMap";glyph:"expand";hint:qsTr("选择全图");onClicked:editor.setSelection(bounds.originX,bounds.originZ,bounds.originX+bounds.width-1,bounds.originZ+bounds.depth-1)}
  PanelAction {objectName:"focusSelection";glyph:qsTr("选区");hint:qsTr("聚焦选区中心");enabled:area.valid;onClicked:if(editor.cameraController)editor.cameraController.jumpTo(Math.floor((area.minX+area.maxX)/2),Math.floor((area.minZ+area.maxZ)/2))}
  PanelAction {glyph:"trash";hint:qsTr("清除选区");enabled:area.valid;onClicked:editor.clearSelection()}
 }
 WorkbenchCheckBox {text:qsTr("仅在选区内绘制");checked:editor.selectionOnly;enabled:area.valid;onToggled:editor.selectionOnly=checked;Layout.leftMargin:8}
 Rectangle {Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset;implicitHeight:1;color:Theme.border}
 GridLayout {
  columns:3;Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  Label{text:qsTr("轴")} Label{text:qsTr("起点")} Label{text:qsTr("终点")}
  Label{text:"X";color:"#ed7c7c"}
  WorkbenchSpinBox{returnFocusTarget:editor.cameraController;id:minX;objectName:"selectionMinX";compact:true;Layout.fillWidth:true;from:panel.bounds.originX;to:from+panel.bounds.width-1;value:panel.coordinates[0]}
  WorkbenchSpinBox{returnFocusTarget:editor.cameraController;id:maxX;objectName:"selectionMaxX";compact:true;Layout.fillWidth:true;from:minX.from;to:minX.to;value:panel.coordinates[2]}
  Label{text:"Z";color:Theme.accent}
  WorkbenchSpinBox{returnFocusTarget:editor.cameraController;id:minZ;objectName:"selectionMinZ";compact:true;Layout.fillWidth:true;from:panel.bounds.originZ;to:from+panel.bounds.depth-1;value:panel.coordinates[1]}
  WorkbenchSpinBox{returnFocusTarget:editor.cameraController;id:maxZ;objectName:"selectionMaxZ";compact:true;Layout.fillWidth:true;from:minZ.from;to:minZ.to;value:panel.coordinates[3]}
 }
 PanelAction {
  objectName:"applySelectionBounds";glyph:"check";hint:qsTr("按 X 和 Z 坐标选择，包含起点和终点");text:qsTr("应用范围")
  Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  onClicked:editor.setSelection(minX.value,minZ.value,maxX.value,maxZ.value)
 }
 Rectangle {Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset;implicitHeight:1;color:Theme.border}
 RowLayout {
  Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset;Layout.fillWidth:true
  Label {text:qsTr("高度偏移");color:Theme.secondary}
  WorkbenchSpinBox {
   returnFocusTarget:editor.cameraController;id:heightOffset;objectName:"selectionHeightOffset"
   from:-381;to:381;value:4;Layout.fillWidth:true
  }
 }
 PanelAction {
  objectName:"applySelectionHeight";glyph:"both";text:qsTr("批量升降")
  hint:qsTr("正数抬升，负数降低。只修改当前雕刻层，可从底栏取消。大选区会占用更多撤销空间。")
  enabled:area.valid&&area.width*area.depth<=editor.regionColumnLimit&&!editor.assetBusy&&!editor.exportBusy&&heightOffset.value!==0
  Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset;onClicked:editor.adjustSelectedHeight(heightOffset.value)
 }
 Label {
  visible:area.valid&&area.width*area.depth>editor.regionColumnLimit
  text:qsTr("超出批量升降上限，请缩小选区");color:Theme.warning
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset;wrapMode:Text.Wrap
 }
}
