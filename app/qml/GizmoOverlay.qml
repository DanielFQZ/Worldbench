import QtQuick
Item {
 id:root
 property var viewport
 property int viewRevision:0
 Connections {
  target:root.viewport
  function onCameraChanged(){root.viewRevision=(root.viewRevision+1)&0x7fffffff}
 }
 property var overlay:{const tick=viewRevision;return viewport?.gizmoSnapshot()||{}}
 readonly property var badges:{const revision=viewport?.iconRevision;return viewport?.markerSnapshot()||[]}
 clip:true
 // Grow only as needed. A marker crossing the frustum must not recreate
 // every other delegate while turning.
 property int markerCapacity:0
 readonly property int markerCount:badges.length
 onMarkerCountChanged: {
  if (markerCount>markerCapacity)
   markerCapacity=Math.ceil(markerCount/32)*32
  else if (!markerCount && !root.viewport?.showInstanceIcons)
   markerCapacity=0
 }
 // Reuse the marker items while navigating. Only the small axis widget
 // needs rasterization, not an entire high-DPI framebuffer per mouse move.
 Repeater {
  model:root.markerCapacity
  delegate:Rectangle {
   required property int index
   objectName:"instanceBadge"+index
   visible:index<root.markerCount
   readonly property var badge:root.badges[index]||({x:-60,y:-60})
   scale:badge.scale||1;z:badge.selected?1:0
   x:badge.x-12;y:badge.y-12;width:24;height:24;radius:12
   color:badge.selected?"#27586c":"#202c3b"
   border.color:badge.enabled?"#82cfdd":"#74818d";border.width:badge.selected?2:1
   WorkbenchGlyph {
    anchors.centerIn:parent;implicitWidth:16;implicitHeight:16
    kind:parent.badge.glyph||"terrain"
    ink:"#82cfdd"
   }
   Text {visible:!!parent.badge.selected;x:29;y:5;text:parent.badge.name||"";font.pixelSize:12;color:"#e0f5ff"}
  }
 }
 onOverlayChanged:if(drawing.visible)drawing.requestPaint()
 Canvas {
  id:drawing;objectName:"sceneTransformOverlay"
  // Keep the transform canvas local to the handle, including during flight.
  x:Math.round((root.overlay.cx||0)-width/2)
  y:Math.round((root.overlay.cy||0)-height/2)
  width:288;height:288
  visible:!!root.overlay.active
  onVisibleChanged:if(visible)requestPaint()
  onWidthChanged:requestPaint();onHeightChanged:requestPaint()
  onPaint:{
   var c=getContext("2d");c.reset();c.clearRect(0,0,width,height);c.translate(-drawing.x,-drawing.y)
   var o=root.overlay,axes=o.axes||[],planes=o.planes||[]
   function path(p){c.beginPath();for(var n=0;n<p.length;n++){if(n===0)c.moveTo(p[n].x,p[n].y);else c.lineTo(p[n].x,p[n].y)}}
   if(o.vertical && o.foot?.length){
    const rim=o.foot
    c.save()
    c.lineJoin="round";c.translate(0,3);path(rim);c.closePath()
    c.strokeStyle="#142536";c.lineWidth=3;c.stroke();c.fillStyle="#273949";c.fill()
    c.translate(0,-3);path(rim);c.closePath()
    c.fillStyle="#b6334b59";c.fill();c.lineWidth=1.5;c.strokeStyle="#c6dde5";c.stroke()
    c.lineWidth=2
    for(let k=0;k<2;k++){
     const end=rim[k*8],opposite=rim[k*8+16]
     c.beginPath();c.moveTo(opposite.x,opposite.y);c.lineTo(end.x,end.y)
     c.strokeStyle=k?"#72aaff":"#ee7979";c.stroke()
    }
    c.restore()
   }
   var sector=o.sector||[],ticks=o.ticks||[]
   if(sector.length){path(sector);c.closePath();c.fillStyle="#ffd469";c.globalAlpha=.22;c.fill();c.globalAlpha=1;c.strokeStyle="#ebca76";c.lineWidth=1.2;c.stroke()}
   c.strokeStyle="#b9a77e";c.lineWidth=1
   for(var t=0;t<ticks.length;t++){var tick=ticks[t];c.beginPath();c.moveTo(tick.x,tick.y);c.lineTo(tick.x2,tick.y2);c.stroke()}
   for(var j=0;j<planes.length;j++) {
    var plane=planes[j],active=o.dragging?o.axis===plane.axis:o.hover===plane.axis
    path(plane.points);c.closePath();c.fillStyle=active?"#b39e58":["#78733b","#665788","#397d77"][plane.axis-4];c.globalAlpha=active?.8:.45;c.fill();c.globalAlpha=1;c.strokeStyle=active?"#ffdf77":"#adc2ce";c.lineWidth=1;c.stroke()
   }
   for(var i=0;i<axes.length;i++) {
    var a=axes[i],p=a.points,chosen=a.selected
    c.strokeStyle=chosen?"#ffe283":a.color;c.fillStyle=c.strokeStyle;c.lineWidth=chosen?4:2.5
    path(p);c.stroke()
    if(o.mode===1) {
     c.font="bold 12px sans-serif";c.fillText(["X","Y","Z"][a.axis],p[12].x+6,p[12].y-6)
    } else if(p.length>1) {
     var end=p[p.length-1],start=p[0],dx=end.x-start.x,dy=end.y-start.y,len=Math.sqrt(dx*dx+dy*dy)||1,ux=dx/len,uy=dy/len
     if(o.mode===2){c.fillRect(end.x-5,end.y-5,10,10);c.strokeStyle="#152432";c.lineWidth=1;c.strokeRect(end.x-5,end.y-5,10,10)}
     else {c.beginPath();c.moveTo(end.x+ux*5,end.y+uy*5);c.lineTo(end.x-ux*10-uy*5,end.y-uy*10+ux*5);c.lineTo(end.x-ux*10+uy*5,end.y-uy*10-ux*5);c.closePath();c.fill()}
     c.font="bold 13px sans-serif";c.fillText(["X","Y","Z"][a.axis],end.x+(ux<-.3?-17:9),end.y+(uy>.4?16:-7))
    }
   }
   // Paint the center last so the instance badge cannot cover the draggable handle.
   if(o.active&&o.mode!==1){c.fillStyle=(o.dragging?o.axis===3:o.hover===3)?"#ffe283":"#dbe9f1";c.fillRect(o.cx-5,o.cy-5,10,10);c.strokeStyle="#172635";c.lineWidth=1;c.strokeRect(o.cx-5,o.cy-5,10,10)}
  }
 }
 Rectangle {
  objectName:"transformReadout";visible:(root.overlay.dragging||false)&&(root.overlay.readout||"").length>0
  x:Math.max(5,Math.min(parent.width-width-5,(root.overlay.dragX||0)+22));y:Math.max(48,Math.min(parent.height-height-65,(root.overlay.dragY||0)+25))
  width:readout.implicitWidth+14;height:readout.implicitHeight+10;radius:3;color:"#ee152332";border.color:"#bda967"
  Text{id:readout;anchors.centerIn:parent;text:root.overlay.readout||"";color:"#fff1c7";font.pixelSize:11}
 }
}
