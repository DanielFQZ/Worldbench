import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
ColumnLayout {
 id:panel;objectName:"terrainInstanceControls";spacing:10
 property var instance:editor.terrainDetails
 enabled:!editor.assetBusy
 Label{text:panel.instance.libraryOnly?"高度图地貌资产":"高度图地貌实例";font.pixelSize:16;Layout.margins:12}
 WorkbenchTextField {objectName:"terrainName";text:panel.instance.name||"";Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;maximumLength:128;selectByMouse:true;onEditingFinished:if(panel.instance.valid && !editor.renameLibraryAsset(panel.instance.id,text))text=panel.instance.name}
 Label{text:(panel.instance.source||"")+"\n"+(panel.instance.pixelsX||0)+" × "+(panel.instance.pixelsZ||0)+" 像素 · 已嵌入工程";wrapMode:Text.WrapAnywhere;Layout.fillWidth:true;Layout.margins:12;color:Theme.secondary}
 WorkbenchCheckBox {text:panel.instance.libraryOnly?"放置后默认启用":"启用此实例";checked:panel.instance.enabled||false;Layout.leftMargin:8;onToggled:editor.setTerrainOption("enabled",checked)}
 AxisTriplet{Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;caption:"位置 · 中心 X/Z，竖直偏移 Y";keys:["centerX","y","centerZ"];values:[panel.instance.centerX,panel.instance.y,panel.instance.centerZ];minimums:[-2000000,-10000,-2000000];maximums:[2000000,10000,2000000]}
 AxisTriplet{Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;caption:"旋转 · 度（Y为竖直轴）";keys:["rotationX","rotationY","rotationZ"];values:[panel.instance.rotationX,panel.instance.rotationY,panel.instance.rotationZ];minimum:-180;maximum:180}
 AxisTriplet{Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;caption:"缩放 · %";keys:["scaleX","scaleY","scaleZ"];values:[panel.instance.scaleX,panel.instance.scaleY,panel.instance.scaleZ];minimum:1;maximum:1600}
 GridLayout {
  columns:2;Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
  Label{text:"宽度 X"} WorkbenchSpinBox{returnFocusToViewport:true;Layout.fillWidth:true;from:1;to:16384;value:panel.instance.width||1;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("width",value)}
  Label{text:"长度 Z"} WorkbenchSpinBox{returnFocusToViewport:true;Layout.fillWidth:true;from:1;to:16384;value:panel.instance.depth||1;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("depth",value)}
  Label{text:"黑色映射 Y"} WorkbenchSpinBox{returnFocusToViewport:true;Layout.fillWidth:true;from:-63;to:panel.instance.valid?panel.instance.high:318;value:panel.instance.low||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("low",value)}
  Label{text:"白色映射 Y"} WorkbenchSpinBox{returnFocusToViewport:true;Layout.fillWidth:true;from:panel.instance.valid?panel.instance.low:-63;to:318;value:panel.instance.high||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("high",value)}
  Label{text:"混合方式"} WorkbenchComboBox{objectName:"terrainBlend";Layout.fillWidth:true;model:["覆盖","叠加高度","取较高","取较低","智能混合"];currentIndex:panel.instance.blend||0;onActivated:editor.setTerrainOption("blend",currentIndex)}
  Label{text:"接合平滑（格）";visible:panel.instance.blend===4} WorkbenchSpinBox{returnFocusToViewport:true;objectName:"terrainBlendSmoothness";visible:panel.instance.blend===4;Layout.fillWidth:true;from:0;to:128;value:panel.instance.blendSmoothness||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("blendSmoothness",value)}
  Label{text:"边缘过渡（格）";visible:panel.instance.blend===4} WorkbenchSpinBox{returnFocusToViewport:true;objectName:"terrainBlendEdge";visible:panel.instance.blend===4;Layout.fillWidth:true;from:0;to:1024;value:panel.instance.blendEdge||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("blendEdge",value)}
  Label{text:"影响强度 %"} WorkbenchSpinBox{returnFocusToViewport:true;Layout.fillWidth:true;from:0;to:100;value:panel.instance.opacity||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("opacity",value)}
  Label{text:"边缘羽化 %";visible:panel.instance.blend!==4} WorkbenchSpinBox{returnFocusToViewport:true;visible:panel.instance.blend!==4;Layout.fillWidth:true;from:0;to:50;value:panel.instance.feather||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("feather",value)}
 }
 Label{objectName:"smartBlendHint";visible:panel.instance.blend===4;text:"按目标高度平滑取较高。接合平滑越大，接壤越柔和；交界最多额外抬高平滑值的¼。边缘过渡在实例范围内收回到地面，小实例自动限制到半宽。两项设0恢复硬取较高；蒙版和影响强度仍生效。";Layout.fillWidth:true;Layout.margins:12;wrapMode:Text.WordWrap;color:Theme.secondary}
 Label{text:"上方实例后计算；叠加模式把映射值作为高度增量。蒙版黑色不影响、白色完全影响。";Layout.fillWidth:true;Layout.margins:12;wrapMode:Text.WordWrap;color:Theme.secondary}
 RowLayout{visible:!panel.instance.libraryOnly;Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
  WorkbenchButton {text:"上移";enabled:panel.instance.canUp||false;Layout.fillWidth:true;onClicked:editor.moveTerrain(1)}
  WorkbenchButton {text:"下移";enabled:panel.instance.canDown||false;Layout.fillWidth:true;onClicked:editor.moveTerrain(-1)}
 }
 WorkbenchCheckBox {visible:!panel.instance.libraryOnly;text:"独显此绘制目标";checked:editor.terrainSolo;Layout.leftMargin:12;onToggled:editor.terrainSolo=checked}
 WorkbenchButton {visible:!panel.instance.libraryOnly;text:"定位到实例中心";Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;onClicked:editor.focusTerrain()}
 WorkbenchButton {text:"导入 / 替换蒙版 PNG…";Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;onClicked:{maskDialog.currentFolder=editor.dialogFolder("terrainMask");maskDialog.open()}}
 Label{text:panel.instance.mask?"蒙版："+panel.instance.mask:"未设置蒙版";Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;wrapMode:Text.WrapAnywhere;color:Theme.secondary}
 WorkbenchButton {text:"移除蒙版";enabled:!!panel.instance.mask;Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;onClicked:editor.clearTerrainMask()}
 WorkbenchButton {objectName:"removeTerrainButton";text:panel.instance.libraryOnly?"移除库资产":"移除实例";Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;onClicked:editor.removeTerrain()}
 Label{text:"选中此场景实例后，笔刷修改保存在实例本地并随变换移动；源 PNG 和库资产不改变。笔刷半径按实例局部格计。被其他地形覆盖时，可独显绘制目标检查。旧全局修改仍保留为兼容层。";Layout.fillWidth:true;Layout.margins:12;wrapMode:Text.WordWrap;color:Theme.secondary}
 FileDialog{id:maskDialog;title:"选择灰度蒙版（白色影响、黑色保留）";fileMode:FileDialog.OpenFile;nameFilters:["灰度 PNG (*.png)"];onAccepted:{editor.rememberDialogFolder("terrainMask",selectedFile);editor.importHeightmap(selectedFile,true)}onRejected:editor.rememberDialogFolder("terrainMask",currentFolder,true)}
}
