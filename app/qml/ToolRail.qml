import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
Rectangle {
 signal mapRequested(string mode)
 color: Theme.window
 Column {
  anchors.top: parent.top; anchors.topMargin:8; anchors.horizontalCenter:parent.horizontalCenter; spacing:4
  Repeater {
   model:[{name:qsTr("选择 / 导航"),tool:-1},{name:qsTr("抬升 / 降低"),tool:0},{name:qsTr("整平地表"),tool:1},{name:qsTr("材质涂绘"),tool:4},{name:qsTr("平滑地形"),tool:5},{name:qsTr("矩形选区"),tool:6}]
   delegate:WorkbenchButton {
    required property var modelData
    width:36; height:36;leftPadding:4;rightPadding:4;topPadding:4;bottomPadding:4;checkable:true; checked:!editor.placementAsset && editor.tool===modelData.tool
    readonly property string toolKey: ["toolNavigate","toolCycle","toolFlatten","toolCarve","toolFill","toolPaint","toolSmooth","toolSelect"][modelData.tool+1]
    property int shortcutRevision: 0
    Connections {target:editor;function onShortcutsChanged(){shortcutRevision++}}
    ToolTip.visible:hovered; ToolTip.delay:500; ToolTip.text:modelData.name+" · "+(shortcutRevision>=0?editor.shortcut(toolKey):"")+(modelData.tool===0?qsTr("（连续按循环工具）"):""); Accessible.name:modelData.name
    onClicked:{if(editor.placementAsset)editor.beginPlacement("");editor.tool=modelData.tool}
    background:Rectangle {color:parent.checked?Theme.selection:parent.hovered?Theme.hover:"transparent"; radius:3; border.width:parent.checked?1:0; border.color:Theme.muted}
    contentItem:Item {
     WorkbenchGlyph {
      anchors.centerIn:parent;width:24;height:24
      kind:modelData.tool===-1?"cursor":"tool"+modelData.tool
     }
    }
   }
  }
  Rectangle{width:28;height:1;color:Theme.border;anchors.horizontalCenter:parent.horizontalCenter}
  WorkbenchButton {
   objectName:"tool_water"
   width:36;height:36;flat:true;checked:editor.placementAsset==="@water"
   ToolTip.visible:hovered;ToolTip.delay:350;ToolTip.text:qsTr("水体 · 河道、湖泊与排除海水");Accessible.name:ToolTip.text
   contentItem:Item {WorkbenchGlyph {anchors.centerIn:parent;width:22;height:22;kind:"water";ink:"#8acde5"}}
   onClicked:editor.beginPlacement(checked?"":"@water")
  }
  WorkbenchButton {
   objectName:"tool_road"
   width:36;height:36;flat:true;checked:editor.placementAsset==="@road"
   ToolTip.visible:hovered;ToolTip.delay:350;ToolTip.text:qsTr("路网 · 沿线放置结构");Accessible.name:ToolTip.text
   contentItem:Item {WorkbenchGlyph {anchors.centerIn:parent;width:22;height:22;kind:"road";ink:"#ebc598"}}
   onClicked:editor.beginPlacement(checked?"":"@road")
  }
  Repeater {
   model:[["partitions",qsTr("分区 · 场景中扩图")],["markers",qsTr("标记 · 区域、群系与出生点")]]
   delegate:WorkbenchButton{
    required property var modelData
    checked:editor.tool===(modelData[0]==="partitions"?7:8)
    objectName:"tool_"+modelData[0];width:36;height:36;flat:true;enabled:!editor.commandBusy
    ToolTip.visible:hovered;ToolTip.text:modelData[1];Accessible.name:ToolTip.text
    contentItem:Canvas {
     property bool pin:parent.modelData[0]==="markers"
     onPaint:{
      const c=getContext("2d");c.reset();c.translate(width/2,height/2);c.strokeStyle=pin?"#efbb80":"#83cebe";c.lineWidth=1.6
      if(pin){
       c.beginPath();c.arc(0,-3,7,Math.PI*.2,Math.PI*.8,true);c.lineTo(0,10);c.closePath();c.stroke()
       c.beginPath();c.arc(0,-3,2.5,0,Math.PI*2);c.stroke()
      }else for(let x of [-9,1])for(let y of [-9,1])c.strokeRect(x,y,8,8)
     }
    }
    onClicked:mapRequested(modelData[0])
   }
  }
  WorkbenchButton{width:36;height:30;text:"F";ToolTip.visible:hovered;ToolTip.text:qsTr("聚焦选中实例或地形落点");onClicked:if(editor.cameraController)editor.cameraController.focusTarget()}
 }
}
