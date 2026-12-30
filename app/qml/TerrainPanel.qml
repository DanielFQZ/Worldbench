import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
ColumnLayout {
 id:panel;objectName:"terrainInstanceControls";spacing:10
 property var instance:editor.terrainDetails
 property bool showScale:true
 readonly property bool linkedTiles:!!instance.tileGroup
 enabled:!editor.assetBusy || (!panel.instance.libraryOnly && editor.canResumeTerrainTransform)
 PanelHeading {
  Layout.leftMargin:12;Layout.rightMargin:8
  glyph:"terrain";title:panel.instance.libraryOnly?qsTr("地形资产"):qsTr("地形实例")
  helpName:"terrainDetailsHelp"
  hint:(panel.instance.libraryOnly?"":qsTr("笔刷修改保存在实例本地并随变换移动，源 PNG 和库资产不改变。半径按实例局部格计。被遮挡时可独显检查，旧全局修改仍保留为兼容层。\n"))
       +(panel.instance.inverted?qsTr("沿黑色映射高度向下延伸。调整竖直偏移 Y 可让坑口与地面对齐。\n"):"")
       +(panel.instance.coverage?qsTr("实例蒙版已连接。黑色保留下层，白色使用当前实例。PNG 和边缘羽化会进一步限制范围。"):qsTr("连接「实例蒙版输出」控制与下层的衔接。上方实例后计算，叠加模式把高度作为增量。"))
 }
 TerrainTileBar {
  objectName:"terrainTiles"
  visible:panel.showScale && !!panel.instance.valid && !panel.instance.libraryOnly
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  terrain:panel.instance
  onLayoutRequested:function(columns,rows) {editor.tileTerrain(panel.instance.id,columns,rows)}
  onEditRequested:editor.terrainWorkspaceRequested(panel.instance.tileGroup,false)
 }
 SurfaceLayerBar {
  objectName:"assignTerrainMaterial"
  visible:!!panel.instance.valid && !panel.instance.libraryOnly
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  creating:true;quickOnly:true
  layerData:({scope:"terrain"})
  onApply:function(preset,scope){editor.creationEdit("surfacePreset",{preset:preset,scope:scope,sourceId:panel.instance.tileGroup || panel.instance.id})}
 }
 AssetLinkBar {
  objectName:"terrainAssetLink"
  visible:!panel.linkedTiles
  Layout.leftMargin:12;Layout.rightMargin:12;Layout.fillWidth:true
  property var link:panel.instance.link || ({})
  status:link.status || "missing"
  sourceName:link.name || ""
  canPublish:!panel.instance.pending
  canEditSource:!!link.linked
  inEditor:!panel.showScale
  onRequested:function(operation) {
   if(operation==="edit_source" || operation==="edit_instance") {
    editor.terrainWorkspaceRequested(operation==="edit_source"?link.id:panel.instance.id,operation==="edit_source")
    return
   }
   publish.targetId=panel.instance.id
   publish.action=operation
   assetName.text=panel.instance.name+qsTr(" 副本")
   includeSculpt.checked=true
   pack.checked=true
   publish.open()
  }
 }
 Dialog {
  id:publish;objectName:"terrainAssetDialog"
  parent:Overlay.overlay;anchors.centerIn:parent;width:410;modal:true
  property string targetId
  property string action
  readonly property var info:panel.instance.link||({})
  readonly property bool restoring:action==="restore"
  title:restoring?qsTr("还原为源资产"):action==="apply"?qsTr("应用到源资产"):qsTr("另存为新资产")
  standardButtons:Dialog.Ok|Dialog.Cancel
  ColumnLayout {
   width:parent.width;spacing:10
   WorkbenchTextField {id:assetName;objectName:"terrainAssetName";Layout.fillWidth:true;visible:publish.action==="save_as";maximumLength:128;selectByMouse:true}
   Label {
    Layout.fillWidth:true;wrapMode:Text.Wrap
    text:publish.restoring?qsTr("替换当前实例的节点、草稿与成组范围，保留摆放位置、旋转和缩放。可撤销。"):
         publish.action==="apply"?qsTr("更新库中的源资产。其他实例保留各自的版本，可手动还原。"):
         qsTr("将当前实例关联到新资产，原资产保持不变。")
   }
   WorkbenchCheckBox {id:includeSculpt;objectName:"includeTerrainSculpt";text:publish.restoring?qsTr("使用源资产雕刻，替换本地笔刷记录"):qsTr("带上当前实例的局部雕刻和方块")}
   WorkbenchCheckBox {id:pack;objectName:"includeTerrainRanges";visible:!publish.restoring;text:qsTr("带上地表材质和植被范围")}
   Label {
    visible:pack.visible && pack.checked
    Layout.fillWidth:true;wrapMode:Text.Wrap;color:Theme.secondary
    text:(publish.info.ranges||[]).length?qsTr("将包含：")+(publish.info.ranges||[]).join("、"):qsTr("当前没有匹配的范围")
   }
  }
  onAccepted:if(targetId===panel.instance.id)editor.terrainAsset(targetId,action,assetName.text.trim(),includeSculpt.checked,pack.checked,true)
 }
 Label {
  visible:panel.linkedTiles
  Layout.fillWidth:true;Layout.leftMargin:Theme.panelInset;Layout.rightMargin:Theme.panelInset
  wrapMode:Text.Wrap
  color:Theme.secondary
  text:panel.showScale ? qsTr("本片 %1 × %2 格 · 可在场景图层上绘制").arg(panel.instance.width ?? 0).arg(panel.instance.depth ?? 0)
                       : qsTr("正在编辑共用地形图。构建会更新全部分片，合并请返回场景。")
 }
 ColumnLayout {
 Layout.fillWidth:true;spacing:panel.spacing
 visible:!panel.linkedTiles
 WorkbenchTextField {enabled:!editor.assetBusy;objectName:"terrainName";text:panel.instance.name||"";Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;maximumLength:128;selectByMouse:true;onEditingFinished:if(panel.instance.valid && !editor.renameLibraryAsset(panel.instance.id,text))text=panel.instance.name}
 Label{text:(panel.instance.source||"")+"\n"+(panel.instance.pixelsX||0)+" × "+(panel.instance.pixelsZ||0)+qsTr(" 像素 · 已嵌入工程");wrapMode:Text.WrapAnywhere;Layout.fillWidth:true;Layout.margins:12;color:Theme.secondary}
 WorkbenchCheckBox {enabled:!editor.assetBusy;text:panel.instance.libraryOnly?qsTr("放置后默认启用"):qsTr("启用此实例");checked:panel.instance.enabled||false;Layout.leftMargin:8;onToggled:editor.setTerrainOption("enabled",checked)}
 WorkbenchCheckBox {enabled:!editor.assetBusy;
  objectName: "terrainInvert"
  text: qsTr("反相 · 山峰变凹地")
  checked: !!panel.instance.inverted
  Layout.leftMargin: 8
  onToggled: editor.setTerrainOption("inverted", checked)
 }
 AxisTriplet{Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;caption:qsTr("位置 · 中心 X/Z，竖直偏移 Y");keys:["centerX","y","centerZ"];values:[panel.instance.centerX,panel.instance.y,panel.instance.centerZ];minimums:[-2000000,-10000,-2000000];maximums:[2000000,10000,2000000]}
 AxisTriplet{Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;caption:qsTr("旋转 · 度（Y为竖直轴）");keys:["rotationX","rotationY","rotationZ"];values:[panel.instance.rotationX,panel.instance.rotationY,panel.instance.rotationZ];minimum:-180;maximum:180}
 AxisTriplet{Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;caption:qsTr("缩放 · %");keys:["scaleX","scaleY","scaleZ"];values:[panel.instance.scaleX,panel.instance.scaleY,panel.instance.scaleZ];minimum:1;maximum:1600}
 GridLayout {enabled:!editor.assetBusy;visible:panel.showScale
  columns:2;Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
  Label{text:qsTr("宽度 X")} WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:1;to:16384;value:panel.instance.width||1;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("width",value)}
  Label{text:qsTr("长度 Z")} WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:1;to:16384;value:panel.instance.depth||1;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("depth",value)}
  Label{text:qsTr("黑色映射 Y")} WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:-63;to:panel.instance.valid?panel.instance.high:318;value:panel.instance.low||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("low",value)}
  Label{text:qsTr("白色映射 Y")} WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:panel.instance.valid?panel.instance.low:-63;to:318;value:panel.instance.high||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("high",value)}
 }
 GridLayout {enabled:!editor.assetBusy;
  columns:2;Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
  RowLayout {
   Label{text:qsTr("混合方式")}
   HelpIcon {
    objectName:"smartBlendHint"
    hint:panel.instance.blend!==4?"":(panel.instance.inverted?qsTr("按较低的高度下挖。接合平滑越大，坑边越柔和，交界最多额外降低平滑值的四分之一。"):
                                      qsTr("按目标高度平滑取较高。接合平滑越大，接壤越柔和，交界最多额外抬高平滑值的四分之一。"))
        +qsTr("边缘过渡控制与原地面的衔接，小实例自动限制到半宽。两项设为 0 恢复硬边，蒙版和影响强度仍生效。")
   }
  } WorkbenchComboBox{objectName:"terrainBlend";Layout.fillWidth:true;model:panel.instance.inverted?[qsTr("覆盖"),qsTr("叠加高度"),qsTr("取较低"),qsTr("取较高"),qsTr("智能混合 · 下挖")]:[qsTr("覆盖"),qsTr("叠加高度"),qsTr("取较高"),qsTr("取较低"),qsTr("智能混合")];currentIndex:panel.instance.blend||0;onActivated:editor.setTerrainOption("blend",currentIndex)}
  Label{text:qsTr("接合平滑（格）");visible:panel.instance.blend===4} WorkbenchSpinBox{returnFocusTarget:editor.cameraController;objectName:"terrainBlendSmoothness";visible:panel.instance.blend===4;Layout.fillWidth:true;from:0;to:128;value:panel.instance.blendSmoothness||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("blendSmoothness",value)}
  Label{text:qsTr("边缘过渡（格）");visible:panel.instance.blend===4} WorkbenchSpinBox{returnFocusTarget:editor.cameraController;objectName:"terrainBlendEdge";visible:panel.instance.blend===4;Layout.fillWidth:true;from:0;to:1024;value:panel.instance.blendEdge||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("blendEdge",value)}
  Label{text:qsTr("影响强度 %")} WorkbenchSpinBox{returnFocusTarget:editor.cameraController;Layout.fillWidth:true;from:0;to:100;value:panel.instance.opacity||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("opacity",value)}
  Label{text:qsTr("边缘羽化 %");visible:panel.instance.blend!==4} WorkbenchSpinBox{returnFocusTarget:editor.cameraController;visible:panel.instance.blend!==4;Layout.fillWidth:true;from:0;to:50;value:panel.instance.feather||0;onScrubStarted:editor.beginTerrainEdit();onScrubFinished:function(cancelled){editor.endTerrainEdit(cancelled)};onValueModified:editor.setTerrainOption("feather",value)}
 }
 RowLayout{enabled:!editor.assetBusy;visible:!panel.instance.libraryOnly;Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
  WorkbenchButton {text:qsTr("上移");enabled:panel.instance.canUp||false;Layout.fillWidth:true;onClicked:editor.moveTerrain(1)}
  WorkbenchButton {text:qsTr("下移");enabled:panel.instance.canDown||false;Layout.fillWidth:true;onClicked:editor.moveTerrain(-1)}
 }
 WorkbenchCheckBox {enabled:!editor.assetBusy;visible:!panel.instance.libraryOnly;text:qsTr("独显此绘制目标");checked:editor.terrainSolo;Layout.leftMargin:12;onToggled:editor.terrainSolo=checked}
 WorkbenchButton {enabled:!editor.assetBusy;visible:!panel.instance.libraryOnly;text:qsTr("定位到实例中心");Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;onClicked:editor.focusTerrain()}
 WorkbenchButton {enabled:!editor.assetBusy;text:qsTr("导入 / 替换蒙版 PNG…");Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;onClicked:{maskDialog.currentFolder=editor.dialogFolder("terrainMask");maskDialog.open()}}
 Label{text:panel.instance.mask?qsTr("蒙版：")+panel.instance.mask:qsTr("未设置蒙版");Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;wrapMode:Text.WrapAnywhere;color:Theme.secondary}
 WorkbenchButton {text:qsTr("移除蒙版");enabled:!editor.assetBusy&&!!panel.instance.mask;Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;onClicked:editor.clearTerrainMask()}
 WorkbenchButton {enabled:!editor.assetBusy;objectName:"removeTerrainButton";text:panel.instance.libraryOnly?qsTr("移除库资产"):qsTr("移除实例");Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12;onClicked:editor.removeTerrain()}
 Label{text:qsTr("选中此场景实例后，笔刷修改保存在实例本地并随变换移动；源 PNG 和库资产不改变。笔刷半径按实例局部格计。被其他地形覆盖时，可独显绘制目标检查。旧全局修改仍保留为兼容层。");Layout.fillWidth:true;Layout.margins:12;wrapMode:Text.WordWrap;color:Theme.secondary}
 }
 FileDialog{id:maskDialog;title:qsTr("选择灰度蒙版（白色影响、黑色保留）");fileMode:FileDialog.OpenFile;nameFilters:[qsTr("灰度 PNG (*.png)")];onAccepted:{editor.rememberDialogFolder("terrainMask",selectedFile);editor.importHeightmap(selectedFile,true)}onRejected:editor.rememberDialogFolder("terrainMask",currentFolder,true)}
}
