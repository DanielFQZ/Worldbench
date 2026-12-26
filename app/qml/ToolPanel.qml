import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
ColumnLayout {
 id:panel;objectName:"brushToolControls";spacing:8
 property bool usesMaterial:editor.tool===4
 property bool surfaceTool:editor.tool===0||editor.tool===1||editor.tool===5
 property var options:editor.brushOptions
 component ChoiceRow: RowLayout {
  id:choices
  required property string title
  required property string option
  required property var items
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  Label {text:choices.title;color:Theme.secondary;Layout.preferredWidth:42}
  Repeater {
   model:choices.items
   delegate:WorkbenchButton {
    required property var modelData
    required property int index
    objectName:"brush_"+choices.option+"_"+index
    Layout.fillWidth:true;Layout.preferredWidth:1
    checked:panel.options[choices.option]===index
    contentItem:Item {WorkbenchGlyph {anchors.centerIn:parent;kind:modelData[0];ink:parent.parent.checked?Theme.accent:Theme.text}}
    Accessible.name:modelData[1]
    ToolTip.visible:hovered;ToolTip.delay:350;ToolTip.text:modelData[1]
    onClicked:editor.setBrushOption(choices.option,index)
   }
  }
 }
 RowLayout {
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  WorkbenchGlyph {kind:"material";ink:Theme.secondary}
  Label {
   text:editor.layerDetails.activeName||qsTr("绘制目标");Layout.fillWidth:true;elide:Text.ElideMiddle;color:Theme.accent
   HoverHandler {id:targetHover}
   ToolTip.visible:targetHover.hovered;ToolTip.delay:350;ToolTip.text:qsTr("绘制目标 · ")+text
  }
  WorkbenchButton {
   objectName:"terrainSoloBrush";checked:editor.terrainSolo
   contentItem:WorkbenchGlyph {kind:"solo";ink:editor.terrainSolo?Theme.accent:Theme.text}
   ToolTip.visible:hovered;ToolTip.delay:350;ToolTip.text:qsTr("独显绘制目标，仅影响预览")
   Accessible.name:ToolTip.text
   onClicked:editor.terrainSolo=!editor.terrainSolo
  }
 }
 RowLayout{
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  Label{Layout.preferredWidth:42;text:qsTr("半径");color:Theme.secondary}
  WorkbenchSlider {Layout.fillWidth:true;from:1;to:16;stepSize:1;value:editor.radius;onMoved:editor.radius=value}
  Label{text:editor.radius;Layout.preferredWidth:40;horizontalAlignment:Text.AlignRight}
 }
 RowLayout{
  visible:editor.tool>=0&&editor.tool<=5
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  Label{Layout.preferredWidth:42;text:qsTr("强度");color:Theme.secondary}
  WorkbenchSlider {objectName:"brushStrength";Layout.fillWidth:true;from:1;to:4;stepSize:1;value:editor.strength;onMoved:editor.strength=Math.round(value)}
  Label{text:editor.strength+" / 4";Layout.preferredWidth:40;horizontalAlignment:Text.AlignRight}
 }
 RowLayout{
  visible:panel.surfaceTool
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  Label{Layout.preferredWidth:42;text:qsTr("衰减");color:Theme.secondary}
  WorkbenchSlider {Layout.fillWidth:true;objectName:"brushDecay";hoverEnabled:true;enabled:panel.options.falloff!==1;ToolTip.visible:hovered;ToolTip.delay:350;ToolTip.text:qsTr("内圈为完整力度，向外圈逐渐减弱");from:0;to:1;stepSize:.05;value:panel.options.decay;onMoved:editor.setBrushOption("decay",value)}
  Label{text:Math.round(panel.options.decay*100)+"%";Layout.preferredWidth:40;horizontalAlignment:Text.AlignRight}
 }
 ChoiceRow {
  title:qsTr("笔头");option:"shape"
  items:panel.surfaceTool?[["circle",qsTr("圆形")],["square",qsTr("方形")]]:[["sphere",qsTr("球形")],["open",qsTr("立方体")]]
 }
 ChoiceRow {
  visible:panel.surfaceTool;title:qsTr("曲线");option:"falloff"
  items:[["linear",qsTr("线性衰减")],["constant",qsTr("恒定力度，无边缘衰减")],["soft",qsTr("柔和衰减")]]
 }
 ChoiceRow {
  visible:editor.tool===1;title:qsTr("方向");option:"flattenMode"
  items:[["both",qsTr("抬高和降低")],["up",qsTr("仅抬高")],["down",qsTr("仅降低")]]
 }
 WorkbenchCheckBox {objectName:"fillHolesOption";visible:editor.tool===1;Layout.leftMargin:8;text:qsTr("填充空洞");hoverEnabled:true;ToolTip.visible:hovered;ToolTip.delay:350;ToolTip.text:qsTr("仅填充整平面下指定深度内的空腔");checked:panel.options.fillHoles;onToggled:editor.setBrushOption("fillHoles",checked)}
 RowLayout{
  objectName:"fillDepthControls";visible:editor.tool===1&&panel.options.fillHoles;Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  Label{text:qsTr("填充深度");color:Theme.secondary}
  WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:1;to:383;value:panel.options.fillDepth;editable:true;onValueModified:editor.setBrushOption("fillDepth",value)}
 }
 WorkbenchButton {
  Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset;Layout.fillWidth:true
  checked:panel.options.filterEnabled;Accessible.name:qsTr("笔刷过滤")
  ToolTip.visible:hovered;ToolTip.delay:350
  ToolTip.text:qsTr("仅在高度、坡度和材质条件同时满足时绘制")
  contentItem:RowLayout {
   WorkbenchGlyph {kind:"filter";ink:Theme.secondary}
   Label {text:qsTr("笔刷过滤");Layout.fillWidth:true}
   Label {text:panel.options.filterEnabled?"−":"+";color:Theme.secondary}
  }
  onClicked:editor.setBrushOption("filterEnabled",!panel.options.filterEnabled)
 }
 ColumnLayout {
  visible:panel.options.filterEnabled;Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset;spacing:8
  Label{text:qsTr("高度范围 Y");color:Theme.secondary}
  RowLayout{
   WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:-63;to:318;value:panel.options.minHeight;editable:true;onValueModified:editor.setBrushOption("minHeight",value)}
   Label{text:qsTr("至")}
   WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:-63;to:318;value:panel.options.maxHeight;editable:true;onValueModified:editor.setBrushOption("maxHeight",value)}
  }
  Label{text:qsTr("地表坡度（度）");color:Theme.secondary}
  RowLayout{
   WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:0;to:90;value:panel.options.minSlope;editable:true;onValueModified:editor.setBrushOption("minSlope",value)}
   Label{text:qsTr("至")}
   WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:0;to:90;value:panel.options.maxSlope;editable:true;onValueModified:editor.setBrushOption("maxSlope",value)}
  }
  WorkbenchComboBox{Layout.fillWidth:true;model:[qsTr("不限材质"),qsTr("仅以下材质"),qsTr("排除以下材质")];currentIndex:panel.options.materialFilter;onActivated:editor.setBrushOption("materialFilter",currentIndex)}
  ReferencePicker {
   objectName:"brushFilter";visible:panel.options.materialFilter!==0;Layout.fillWidth:true
   selected:panel.options.filterBlock||"";allowManual:false
   onChosen:v=>editor.setBrushOption("filterBlock",v)
  }
  WorkbenchButton {visible:panel.options.materialFilter!==0;text:qsTr("使用当前材质");Layout.fillWidth:true;onClicked:editor.setBrushOption("filterBlock",editor.materialLabel.split("[")[0])}
 }
 Label{visible:panel.usesMaterial;text:qsTr("涂绘材质");font.bold:true;Layout.leftMargin:12;Layout.topMargin:8}
 MaterialPicker {visible:panel.usesMaterial;Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset}

}
