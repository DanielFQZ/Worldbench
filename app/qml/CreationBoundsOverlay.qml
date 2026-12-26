import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme
Item {
 id:root
 required property var viewport
 DropArea {anchors.fill:parent;keys:["worldbench-asset","application/x-worldbench-asset"];onDropped:function(drop){let id=drop.source&&drop.source.assetId?drop.source.assetId:drop.getDataAsString("application/x-worldbench-asset");if(id){viewport.dropAsset(id,drop.x,drop.y);drop.acceptProposedAction()}}}
 readonly property bool placingWater:editor.placementAsset==="@water"
 readonly property bool placingRoad:editor.placementAsset==="@road"
 onPlacingRoadChanged:{
  origin=""
  if(placingRoad){reachMenu.close();viewport.gizmoMode=0;viewport.forceActiveFocus()}
  else roadMenu.close()
 }
 onPlacingWaterChanged:{
  origin="";draggingFall=null
  if(placingWater){roadMenu.close();viewport.gizmoMode=0;viewport.forceActiveFocus()}
  else reachMenu.close()
 }
 Label {anchors.top:parent.top;anchors.topMargin:16;anchors.left:parent.left;anchors.leftMargin:12;visible:!!editor.placementAsset && !root.placingWater && !root.placingRoad;text:qsTr("点击地表放置资产 · Esc 取消");color:"#ddf2e9";padding:8;background:Rectangle{color:"#d0344b4b";radius:4}}
 // Ports sit clear of the transform origin. A single grab owner survives
 // projection changes and fresh model lists while dragging.
 readonly property var network:{
  if(!visible)return {}
  const revision=viewport.iconRevision
  return viewport.networkSnapshot()
 }
 readonly property var nodes:network.nodes||[]
 readonly property var links:network.links||[]
 readonly property var falls:network.falls||[]
 Connections {
  target:root.viewport
  function onInstanceIconOptionsChanged(){
   root.origin="";root.draggingFall=null;reachMenu.close();roadMenu.close()
  }
 }
 readonly property var segments:{
  const pieces=[]
  for(const link of links){
   let a=link.a
   for(let i=0;i<=link.points.length;++i){
    const b=i<link.points.length?link.points[i]:link.b
    if(Math.hypot(b.x-a.x,b.y-a.y)>.25)pieces.push({a:a,b:b,link:link})
    a=b
   }
  }
  return pieces
 }
 function linkAt(p) {
  let closest=null,dist=7
  for(const part of segments){
   const link=part.link,a=part.a,b=part.b,dx=b.x-a.x,dy=b.y-a.y
   if(Math.hypot(p.x-link.a.x,p.y-link.a.y)<13||Math.hypot(p.x-link.b.x,p.y-link.b.y)<13)continue
   const t=Math.max(0,Math.min(1,((p.x-a.x)*dx+(p.y-a.y)*dy)/(dx*dx+dy*dy)))
   const d=Math.hypot(p.x-a.x-t*dx,p.y-a.y-t*dy)
   if(d<dist){
    // Recover the distance along the sampled road, correcting for perspective.
    const u=link.a.kind==="road"?t*a.w/((1-t)*b.w+t*a.w):0
    const ratio=(1-u)*(a.ratio??0)+u*(b.ratio??1)
    closest={edge:link.edge,a:link.a,b:link.b,ratio:ratio}
    dist=d
   }
  }
  return closest
 }
 Item {
  id:wires;anchors.fill:parent;objectName:"waterLinks";clip:true
  readonly property int linkCount:root.links.length
  Repeater {
   model:root.segments.length
   delegate:Rectangle {
    required property int index
    readonly property var part:root.segments[index]||null
    readonly property var link:part?.link||null
    readonly property real dx:part?part.b.x-part.a.x:0
    readonly property real dy:part?part.b.y-part.a.y:0
    readonly property bool hot:!!link && (link.a.selected||link.b.selected||roadMenu.visible && link.edge.id===roadMenu.edge.id||
        reachMenu.visible && link.edge.id===reachMenu.edge.id)
    x:part?part.a.x:0;y:(part?part.a.y:0)-height/2
    width:Math.hypot(dx,dy)+1;height:hot?4.5:3.5
    transformOrigin:Item.Left;rotation:Math.atan2(dy,dx)*180/Math.PI
    antialiasing:true;color:"#a0142833"
    Rectangle {anchors.fill:parent;anchors.topMargin:1;anchors.bottomMargin:1;color:parent.link?.edge.unresolved?"#e77e6f":parent.hot?"#ffd472":parent.link?.a.kind==="road"?"#ebc598":"#8deaff";antialiasing:true}
   }
  }
 }
 Popup {
  id:reachMenu;objectName:"waterLinkMenu"
  property var edge:({})
  property string endpoints:""
  width:Math.min(268,root.width)
  padding:10
  background:MenuSurface {}
  function patch(changes){close();editor.creationEdit("patch",{kind:"waterEdges",id:edge.id,changes:changes})}
  contentItem:ColumnLayout {
   spacing:7
   Label {text:reachMenu.endpoints;Layout.fillWidth:true;elide:Text.ElideMiddle;font.bold:true}
   RowLayout {
    Layout.fillWidth:true
    Repeater {
     model:[["auto",qsTr("自动"),"water"],["river",qsTr("河流"),"river"],["falls",qsTr("瀑布"),"falls"]]
     delegate:WorkbenchButton {
      required property var modelData
      objectName:"waterMode_"+modelData[0]
      checked:reachMenu.edge.mode===modelData[0];Layout.fillWidth:true;Layout.preferredWidth:1
      Accessible.name:modelData[1]
      contentItem:RowLayout {
       WorkbenchGlyph{kind:modelData[2];ink:"#8acde5"}
       Label{text:modelData[1]}
      }
      onClicked:reachMenu.patch({mode:modelData[0]})
     }
    }
   }
   WorkbenchButton {
    objectName:"waterMode_natural";text:qsTr("沿谷寻路并限制下切");checked:reachMenu.edge.mode==="natural"
    Layout.fillWidth:true;onClicked:reachMenu.patch({mode:"natural"})
   }
   RowLayout {
     visible:reachMenu.edge.mode==="auto"||reachMenu.edge.mode==="natural"
    Label {text:reachMenu.edge.mode==="auto"?qsTr("沿谷下切 ")+(reachMenu.edge.cut??0)+qsTr(" 格"):(qsTr("下切 ")+(reachMenu.edge.cut??0)+qsTr(" 格 · 上限"));Layout.fillWidth:true}
    WorkbenchSpinBox {visible:reachMenu.edge.mode==="natural";from:0;to:384;value:reachMenu.edge.maxCut??32;Layout.preferredWidth:102
     onValueModified:if(!scrubbing)reachMenu.patch({maxCut:value})
     onScrubFinished:cancelled=>{if(!cancelled)reachMenu.patch({maxCut:value})}
    }
   }
   RowLayout {
    Label {text:qsTr("顺应地形 %");Layout.fillWidth:true}
    WorkbenchSpinBox {from:0;to:100;value:reachMenu.edge.meander??55;Layout.preferredWidth:110
     onValueModified:if(!scrubbing)reachMenu.patch({meander:value})
     onScrubFinished:cancelled=>{if(!cancelled)reachMenu.patch({meander:value})}
    }
   }
   RowLayout {
    visible:reachMenu.edge.mode==="falls"
    Label {text:qsTr("落差位置 %");Layout.fillWidth:true}
    WorkbenchSpinBox {from:5;to:95;value:reachMenu.edge.fallAt??50;Layout.preferredWidth:110
     onValueModified:if(!scrubbing)reachMenu.patch({fallAt:value})
     onScrubFinished:cancelled=>{if(!cancelled)reachMenu.patch({fallAt:value})}
    }
   }
   RowLayout {
    Layout.fillWidth:true
    WorkbenchButton {objectName:"splitWater";text:qsTr("＋ 插入节点");Layout.fillWidth:true
     onClicked:{reachMenu.close();editor.creationEdit("splitWater",{id:reachMenu.edge.id})}}
    WorkbenchButton {objectName:"disconnectWater";text:qsTr("断开");Layout.fillWidth:true
     onClicked:{reachMenu.close();editor.creationEdit("remove",{kind:"waterEdges",id:reachMenu.edge.id})}}
   }
  }
 }
 Popup {
  id:roadMenu;objectName:"roadLinkMenu"
  property var edge:({})
  property real ratio:.5
  property string endpoints:""
  width:Math.min(282,root.width)
  padding:10
  background:MenuSurface {}
  contentItem:ColumnLayout {
   spacing:8
   Label {text:roadMenu.endpoints;Layout.fillWidth:true;elide:Text.ElideMiddle;font.bold:true}
   Label {
    visible:!!roadMenu.edge.unresolved
    Layout.fillWidth:true;wrapMode:Text.Wrap;color:Theme.warning
    text:qsTr("未能铺设这段道路。请降低落差或调整节点。")
   }
   RowLayout {
    Layout.fillWidth:true
    WorkbenchButton {
     objectName:"splitRoad";text:qsTr("＋ 插入节点");Layout.fillWidth:true
     enabled:!!roadMenu.edge.splittable
     onClicked:{roadMenu.close();editor.creationEdit("splitRoad",{id:roadMenu.edge.id,ratio:roadMenu.ratio})}
    }
    WorkbenchButton {
     objectName:"disconnectRoad";text:qsTr("断开");Layout.fillWidth:true
     onClicked:{roadMenu.close();editor.creationEdit("remove",{kind:"roadEdges",id:roadMenu.edge.id})}
    }
   }
  }
 }
 property var draggingFall:null
 property int fallAt:50
 function findFall(point){
  return falls.find(f=>{
   const p=f.points[f.percent-5]
   return p && Math.hypot(point.x-p.x,point.y-p.y)<=14
  })
 }
 function slideFall(point){
  let nearest=Infinity, next=fallAt
  for(let i=0;i<draggingFall.points.length;i++){
   const p=draggingFall.points[i]
   if(!p)continue
   const distance=Math.hypot(point.x-p.x,point.y-p.y)
   if(distance<nearest){nearest=distance;next=5+i}
  }
  fallAt=next
 }
 Repeater {
  model:root.falls.length
  delegate:Rectangle {
   id:handle
   required property int index
   readonly property var modelData:root.falls[index]||({points:[],percent:50})
   objectName:"waterfallHandle_"+modelData.id
   readonly property bool moving:root.draggingFall?.id===modelData.id
   readonly property int at:moving?root.fallAt:modelData.percent
   readonly property point center:modelData.points[at-5]||Qt.point(-50,-50)
   x:center.x-13;y:center.y-13;width:26;height:26;radius:13
   color:moving?Theme.accent:"#153849";border.color:moving?"#ffdf77":"#ace0f4"
   WorkbenchGlyph {anchors.centerIn:parent;kind:"falls";ink:"#d7f4ff"}
   Accessible.name:qsTr("拖动瀑布位置")
   Label {
    visible:handle.moving||hover.hovered
    anchors.horizontalCenter:parent.horizontalCenter;anchors.bottom:parent.top;anchors.bottomMargin:5
    text:handle.moving?qsTr("落差位置 ")+handle.at+"%":qsTr("沿河拖动瀑布 · ")+handle.at+"%"
    color:Theme.text;padding:5;background:Rectangle{radius:3;color:Theme.field}
   }
   HoverHandler{id:hover;cursorShape:Qt.OpenHandCursor}
  }
 }
 property string origin:""
 property point tip:Qt.point(0,0)
 readonly property var first:origin?nodes.find(n=>n.id===origin):null
 readonly property var hoverTarget:first?target(tip):null
 function socket(p) {
  return nodes.find(n=>Math.hypot(n.x+24*n.scale-p.x,n.y-24*n.scale-p.y)<=10*n.scale)
 }
 function target(p) {
  return nodes.find(n=>n.id!==origin && (n.kind==="road")===(first?.kind==="road") && (Math.hypot(n.x-p.x,n.y-p.y)<=17*n.scale || Math.hypot(n.x+24*n.scale-p.x,n.y-24*n.scale-p.y)<=12*n.scale))
 }
 onFirstChanged:if(!first)origin=""
 onVisibleChanged:if(!visible){origin="";draggingFall=null}
 Shortcut {sequence:"Escape";enabled:!!root.origin||!!root.draggingFall;onActivated:{root.origin="";root.draggingFall=null}}
 Repeater {
  id:socketPool
  property int capacity:0
  readonly property int countNeeded:root.nodes.length
  onCountNeededChanged:if(countNeeded>capacity)capacity=Math.ceil(countNeeded/32)*32
  model:capacity
  delegate:Rectangle {
   visible:index<socketPool.countNeeded
   required property int index
   readonly property var modelData:root.nodes[index]||({x:-50,y:-50})
   objectName:index<socketPool.countNeeded?(modelData.kind==="road"?"road":"water")+"Socket_"+modelData.id:""
   scale:modelData.scale||1
   x:modelData.x+24*scale-10;y:modelData.y-24*scale-10;width:20;height:20;radius:10
   border.width:1;border.color:"#96d7df"
   color:root.origin===modelData.id||root.hoverTarget?.id===modelData.id?Theme.accent:modelData.kind!=="road"?"#146885":"#213b46"
   HoverHandler {cursorShape:Qt.PointingHandCursor}
   Text {anchors.centerIn:parent;text:"+";font.pixelSize:15;color:"white"}
  }
 }
 Rectangle {
  visible:!!root.first
  readonly property var end:root.hoverTarget
  x:root.first?root.first.x+24*root.first.scale:0;y:root.first?root.first.y-24*root.first.scale:0
  readonly property real dx:(end?end.x:root.tip.x)-x
  readonly property real dy:(end?end.y:root.tip.y)-y
  transformOrigin:Item.Left;rotation:Math.atan2(dy,dx)*180/Math.PI
  width:Math.hypot(dx,dy);height:2;color:end?"#86e3b0":"#62bbec"
 }
 MouseArea {
  anchors.fill:parent;acceptedButtons:Qt.LeftButton;enabled:root.nodes.length>0||root.links.length>0||root.falls.length>0
  preventStealing:true
  cursorShape:root.draggingFall?Qt.ClosedHandCursor:root.findFall(Qt.point(mouseX,mouseY))?Qt.OpenHandCursor:root.origin?Qt.CrossCursor:root.socket(Qt.point(mouseX,mouseY))?Qt.PointingHandCursor:Qt.ArrowCursor
  onPressed:function(mouse){
   if(viewport.handlesNavigation(mouse.buttons,mouse.modifiers)){mouse.accepted=false;return}
   const handle=root.findFall(mouse)
   if(handle && !editor.commandBusy && !(mouse.modifiers&Qt.AltModifier)){
    root.fallAt=handle.percent;root.draggingFall=handle;return
   }
   const port=root.socket(mouse)
   if(!port && !editor.commandBusy && !(mouse.modifiers&Qt.AltModifier)){
    const link=root.linkAt(mouse)
    if(link && !viewport.overGizmo(Qt.point(mouse.x,mouse.y))){
     const menu=link.a.kind==="road"?roadMenu:reachMenu
     menu.edge=link.edge
     if(menu===roadMenu)roadMenu.ratio=link.ratio
     menu.endpoints=link.a.name+"  —  "+link.b.name
     menu.x=Math.max(0,Math.min(mouse.x,root.width-menu.width))
     menu.y=Math.max(0,Math.min(mouse.y,root.height-menu.implicitHeight))
     menu.open();return
    }
   }
   if(!port || editor.commandBusy || (mouse.modifiers&Qt.AltModifier)){mouse.accepted=false;return}
   root.tip=Qt.point(mouse.x,mouse.y);root.origin=port.id
  }
  onPositionChanged:function(mouse){
   if(root.draggingFall)root.slideFall(mouse)
   else if(root.origin)root.tip=Qt.point(mouse.x,mouse.y)
  }
  onCanceled:{root.origin="";root.draggingFall=null}
  onReleased:function(mouse){
   if(root.draggingFall){
    const handle=root.draggingFall
    root.draggingFall=null
    if(root.fallAt!==handle.percent)
     editor.creationEdit("patch",{kind:"waterEdges",id:handle.id,changes:{mode:"falls",fallAt:root.fallAt}})
    return
   }
   const from=root.origin,to=root.target(mouse),start=root.first
   root.origin=""
   if(from && to){
    if(to.kind!=="road")editor.connectWater(from,to.id,mouse.modifiers&Qt.ShiftModifier?"falls":"auto")
    else editor.connectRoadNodes(from,to.id)
   } else if(from && start?.kind==="road" && Math.hypot(mouse.x-start.x-24*start.scale,mouse.y-start.y+24*start.scale)>12
             && Math.hypot(mouse.x-start.x,mouse.y-start.y)>17){
    viewport.dropRoad(from,Qt.point(mouse.x,mouse.y))
   }
  }
 }
}
