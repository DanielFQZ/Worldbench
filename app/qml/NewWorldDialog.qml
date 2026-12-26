import "Theme.js" as Theme
import QtQuick
import "Arithmetic.js" as Arithmetic
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
Dialog {
 id:dialog;objectName:"newWorldDialog"
 property bool projectCopy:false
 property bool sceneOnly:false
 property string sceneFolder:""
 readonly property int sx:mapWidth.value*nx.value
 readonly property int sz:mapDepth.value*nz.value
 readonly property bool valid:sx<=16384 && sz<=16384 && mapWidth.value%16===0 && mapDepth.value%16===0
 title:projectCopy?qsTr("另存为目录项目"):sceneOnly?qsTr("新建场景"):qsTr("新建项目")
 modal:true
 width:Math.min(parent.width-24,projectCopy?520:1020)
 height:Math.min(parent.height-24,projectCopy?340:604)
 component RatioLock: WorkbenchButton {
  id:lock
  checkable:true
  Layout.preferredWidth:28
  Layout.maximumWidth:28
  padding:0
  Accessible.name:checked?qsTr("解除比例锁定"):qsTr("锁定比例")
  ToolTip.visible:hovered
  ToolTip.text:Accessible.name
  contentItem:Item{
   WorkbenchGlyph{
    anchors.centerIn:parent;width:20;height:20
    kind:"link";ink:lock.checked?Theme.accent:Theme.secondary
   }
   // The diagonal slash distinguishes unlocked even without color cues.
   Rectangle{
    visible:!lock.checked;anchors.centerIn:parent
    width:20;height:2;rotation:45;color:Theme.secondary
   }
  }
  property int xUnit:1
  property int zUnit:1
  function remember(x,z){
   let a=x,b=z
   while(b>0){const r=a%b;a=b;b=r}
   xUnit=checked?x/a:1
   zUnit=checked?z/a:1
  }
 }
 component GridInput:WorkbenchSpinBox {
  id:field
  property int quantum:16
  Layout.minimumWidth:92
  Layout.preferredWidth:115
  Layout.fillWidth:true
  dragStep:quantum
  dragQuantum:quantum
  stepSize:quantum
  onQuantumChanged:stepSize=quantum
  valueFromText:function(s,locale){
   const u=Arithmetic.calculate(s)
   return isFinite(u)?Math.max(from,Math.min(to,Math.round(u/quantum)*quantum)):value
  }
 }
 function limits(x,z,link,grid,minimum,maxX,maxZ) {
  const a=link.xUnit*grid,b=link.zUnit*grid
  const low=Math.max(Math.ceil(minimum/a),Math.ceil(minimum/b))
  const high=Math.min(Math.floor(maxX/a),Math.floor(maxZ/b))
  x.quantum=a;z.quantum=b
  x.from=link.checked?low*a:minimum
  z.from=link.checked?low*b:minimum
  x.to=link.checked?high*a:Math.floor(maxX/a)*a
  z.to=link.checked?high*b:Math.floor(maxZ/b)*b
 }
 function refreshLimits(){
  limits(mapWidth,mapDepth,sizeLink,16,32,16384/nx.value,16384/nz.value)
  limits(nx,nz,countLink,1,1,Math.min(128,16384/mapWidth.value),Math.min(128,16384/mapDepth.value))
 }
 function adjust(source,mate,link) {
  if(link.checked)mate.value=(source.value/source.quantum)*mate.quantum
  if(link===sizeLink)sizePreset.currentIndex=sizePreset.count-1
  refreshLimits()
 }
 function setPreset(index) {
  if(index<0||index>=sizePreset.count-1)return
  const size=128<<index, maxCount=16384/size
  if(countLink.checked) {
   const scale=Math.floor(maxCount/Math.max(countLink.xUnit,countLink.zUnit))
   if(!scale)return
   nx.value=Math.min(nx.value,scale*countLink.xUnit)
   nz.value=Math.min(nz.value,scale*countLink.zUnit)
  } else {
   nx.value=Math.min(nx.value,maxCount)
   nz.value=Math.min(nz.value,maxCount)
  }
  sizeLink.remember(size,size)
  refreshLimits()
  mapWidth.value=size;mapDepth.value=size
  refreshLimits()
 }
 signal projectCreated()
 function urlForPath(path){return "file:///"+encodeURI(path.replace(/\\/g,"/")).replace(/#/g,"%23").replace(/\?/g,"%3F")}
 FolderDialog {id:parentPicker;title:qsTr("选择项目父目录");onAccepted:projectParent.text=decodeURIComponent(String(selectedFolder).replace(/^file:\/\/\//,""))}
 onOpened:{
  projectParent.text=editor.defaultProjectsPath
  projectName.text=sceneOnly?qsTr("新场景"):qsTr("新项目")
  seed.text=String(Math.floor(Math.random()*2000001)-1000000)
  projectName.forceActiveFocus()
  projectName.selectAll()
  refreshLimits()
  preview.requestPaint()
 }
 function submit(){
  const name=projectName.text.trim(), folder=dialog.urlForPath(projectParent.text)
  const options={nx:nx.value,nz:nz.value,outside:["ocean","void","vanilla"][outside.currentIndex],seed64:seed.text.trim()}
  const terrainSeed=Number(seed.text)%1000001
  let ok=false
  if(projectCopy)ok=editor.copyProject(folder,name)
  else if(sceneOnly)ok=editor.createProjectScene(name,sceneFolder,sx,sz,terrainSeed,baseHeight.value-64,seaLevel.value,options)
  else ok=editor.createPartitionProject(folder,name,sx,sz,terrainSeed,baseHeight.value-64,seaLevel.value,options)
  if(ok){dialog.close();if(!sceneOnly)dialog.projectCreated()}
 }
 footer:DialogButtonBox {
  WorkbenchButton{text:qsTr("取消");DialogButtonBox.buttonRole:DialogButtonBox.RejectRole;onClicked:dialog.reject()}
  WorkbenchButton{objectName:"createDirectoryProject";text:dialog.projectCopy?qsTr("保存项目副本"):dialog.sceneOnly?qsTr("创建场景"):qsTr("创建项目");enabled:!editor.commandBusy && projectName.text.trim().length>0 && (dialog.projectCopy || (dialog.valid && seed.acceptableInput));DialogButtonBox.buttonRole:DialogButtonBox.ActionRole;onClicked:dialog.submit()}
 }
 contentItem:RowLayout{
  spacing:18
  WorkbenchScrollView{
   id:form;Layout.fillHeight:true;Layout.fillWidth:true;Layout.preferredWidth:402;Layout.maximumWidth:dialog.projectCopy?520:440;contentWidth:availableWidth;clip:true
   ColumnLayout{
    width:form.availableWidth-8;spacing:10
    Label{text:dialog.sceneOnly?qsTr("场景名称"):qsTr("项目名称");color:Theme.secondary}
    WorkbenchTextField{id:projectName;objectName:"newProjectName";Layout.fillWidth:true;maximumLength:128}
    Label{text:qsTr("保存位置");visible:!dialog.sceneOnly;color:Theme.secondary}
    RowLayout{
     Layout.fillWidth:true;visible:!dialog.sceneOnly
     WorkbenchTextField{id:projectParent;objectName:"newProjectParent";Layout.fillWidth:true}
     WorkbenchButton{text:qsTr("浏览…");onClicked:parentPicker.open()}
    }
    Label{text:dialog.sceneOnly?qsTr("场景文件夹  /")+dialog.sceneFolder:projectParent.text+"/"+projectName.text;elide:Text.ElideMiddle;Layout.fillWidth:true;color:Theme.muted}
    Rectangle{Layout.fillWidth:true;implicitHeight:1;color:Theme.border;visible:!dialog.projectCopy}
    GridLayout{
     visible:!dialog.projectCopy;Layout.fillWidth:true;columns:4;rowSpacing:9;columnSpacing:6
     Label{text:qsTr("分区尺寸")}
     WorkbenchComboBox{
      id:sizePreset;objectName:"partitionSizePreset";Layout.columnSpan:3;Layout.fillWidth:true
      model:{
       // Each axis must fit at least one complete unit of the locked count ratio.
       const bound=16384/Math.max(countLink.xUnit,countLink.zUnit)
       const options=[]
       for(let size=128;size<=1024 && size<=bound;size*=2) options.push(size+" × "+size)
       options.push(qsTr("自定义"))
       return options
      }
      currentIndex:2
      onActivated:dialog.setPreset(currentIndex)
     }
     Label{text:qsTr("宽 X / 长 Z")}
     GridInput{id:mapWidth;objectName:"newMapWidth";from:32;to:8192;value:512;onValueModified:dialog.adjust(mapWidth,mapDepth,sizeLink)}
     RatioLock{id:sizeLink;objectName:"partitionSizeLock";onCheckedChanged:{remember(mapWidth.value,mapDepth.value);dialog.refreshLimits()}}
     GridInput{id:mapDepth;objectName:"newMapDepth";from:32;to:8192;value:512;onValueModified:dialog.adjust(mapDepth,mapWidth,sizeLink)}
     Label{text:qsTr("列数 / 行数")}
     GridInput{id:nx;objectName:"partitionColumns";from:1;to:32;value:2;quantum:1;onValueModified:dialog.adjust(nx,nz,countLink)}
     RatioLock{id:countLink;objectName:"partitionCountLock";onCheckedChanged:{
      const previous=sizePreset.currentIndex===sizePreset.count-1?-1:sizePreset.currentIndex
      remember(nx.value,nz.value)
      sizePreset.currentIndex=previous>=0?previous:sizePreset.count-1
      dialog.refreshLimits()
     }}
     GridInput{id:nz;objectName:"partitionRows";from:1;to:32;value:2;quantum:1;onValueModified:dialog.adjust(nz,nx,countLink)}
     Label{text:qsTr("地壳厚度")}
     WorkbenchSpinBox{id:baseHeight;objectName:"crustThickness";Layout.columnSpan:3;Layout.fillWidth:true;from:1;to:382;value:88}
     Label{text:qsTr("海面高度")}
     WorkbenchSpinBox{id:seaLevel;objectName:"newSeaLevel";Layout.columnSpan:3;Layout.fillWidth:true;from:-64;to:319;value:12}
     Label{text:qsTr("外围生成")}
     WorkbenchComboBox{id:outside;objectName:"outsideGenerator";Layout.columnSpan:3;Layout.fillWidth:true;model:[qsTr("海洋 · 含海床"),qsTr("虚空"),qsTr("原版种子")]}
     Label{text:qsTr("世界种子")}
     WorkbenchTextField{id:seed;Layout.columnSpan:3;Layout.fillWidth:true;text:"2026";validator:RegularExpressionValidator{regularExpression:/-?[0-9]{1,19}/}}
    }
   }
  }
  Rectangle{
   color:"#171d24";radius:5;border.color:Theme.border;clip:true
   Layout.fillWidth:true;Layout.preferredWidth:510;Layout.fillHeight:true;visible:!dialog.projectCopy
   Column{
    anchors.left:parent.left;anchors.top:parent.top;anchors.margins:18;spacing:5
    Label{text:dialog.sx+" × "+dialog.sz+qsTr(" 格");font.pixelSize:21;font.bold:true;color:dialog.valid?Theme.text:Theme.warning}
    Label{color:Theme.secondary;text:nx.value*nz.value+qsTr(" 个分区  ·  ")+Math.ceil(dialog.sx/16)*Math.ceil(dialog.sz/16)+qsTr(" 个区块")}
   }
   Canvas {
    id:preview;objectName:"partitionPreview"
    anchors.fill:parent;anchors.topMargin:64;anchors.bottomMargin:14
    readonly property var parameters:[dialog.sx,dialog.sz,nx.value,nz.value,baseHeight.value,seaLevel.value,width,height]
    onParametersChanged:requestPaint()
    onPaint:{
     if(width<140||height<145)return
     const c=getContext("2d");c.reset()
     const w=dialog.sx,d=dialog.sz
     const span=Math.min(width-104,(height-100)/.8)
     const scale=span/(w+d)
     const air=Math.max(baseHeight.value,seaLevel.value+64)
     const vertical=Math.min(scale, .3*span/air)
     const h=Math.max(4,baseHeight.value*vertical)
     const depth=seaLevel.value+64-baseHeight.value
     const level=h+(depth>0?Math.max(2,depth*vertical):0)
     // Keep both axes legible for very long, thin maps.
     const wx=span*Math.max(.21,Math.min(.79,w/(w+d))),wz=span-wx
     function point(x,z,y){
      return [width/2+(x-.5)*wx-(z-.5)*wz,
              height/2+((x-.5)*wx+(z-.5)*wz)*.5+level/2-y]
     }
     function path(points,color,fill){
      c.beginPath();c.moveTo(...points[0])
      for(let i=1;i<points.length;i++)c.lineTo(...points[i])
      if(fill){c.closePath();c.fillStyle=fill;c.fill()}
      c.strokeStyle=color;c.stroke()
     }
     function wall(a,b,shade){
      function side(lo,hi,fill,line){
       path([point(...a,lo),point(...b,lo),point(...b,hi),point(...a,hi)],line,fill)
      }
      side(0,h,shade,"#867759")
      if(depth>0)side(h,level,"#315573","#5988ac")
     }
     wall([0,1],[1,1],"#73624a")
     wall([1,1],[1,0],"#594c3b")
     path([point(0,0,level),point(1,0,level),point(1,1,level),point(0,1,level)],
          "#99bfc2",depth>0?"#386e92":"#416e5c")
     for(let i=0;i<=nx.value;i++)path([point(i/nx.value,0,level),point(i/nx.value,1,level)],"rgba(182,221,219,0.52)")
     for(let j=0;j<=nz.value;j++)path([point(0,j/nz.value,level),point(1,j/nz.value,level)],"rgba(182,221,219,0.52)")
     const u=1-1/nx.value,v=1-1/nz.value
     const accent="#ffcf80",ink="#dbeaf5"
     c.lineWidth=1.6
     path([point(u,v,level),point(1,v,level),point(1,1,level),point(u,1,level)],accent,"rgba(243,179,88,0.35)")
     c.lineWidth=1
     c.font="bold 12px sans-serif";c.textAlign="center";c.textBaseline="middle"
     function ruler(start,end,side,label,color,front){
      const dx=end[0]-start[0],dy=end[1]-start[1],len=Math.hypot(dx,dy)
      c.save()
      c.translate(start[0],start[1]);c.rotate(Math.atan2(dy,dx))
      const y=side*22
      for(const x of [0,len])path([[x,side*4],[x,y+side*5]],color)
      const shortEdge=len<23
      path([[shortEdge&&front!=="right"?-8:0,y],[shortEdge&&front!=="left"?len+8:len,y]],color)
      for(const x of [0,len]){
       const d=(x===0?1:-1)*(shortEdge?-1:1)
       path([[x+6*d,y-2.5],[x,y],[x+6*d,y+2.5]],color)
      }
      const half=c.measureText(label).width/2
      let tx=len/2
      if(front==="left")tx=Math.min(tx,len-half-6)
      if(front==="right")tx=Math.max(tx,half+6)
      c.fillStyle=color
      c.fillText(label,tx,y+side*14)
      c.restore()
     }
     // Full lengths on the rear edges, the closest tile on the two front edges.
     ruler(point(0,0,level),point(1,0,level),-1,"X  "+w,ink)
     ruler(point(0,1,level),point(0,0,level),-1,"Z  "+d,ink)
     ruler(point(u,1,0),point(1,1,0),1,"X  "+mapWidth.value,accent,"left")
     ruler(point(1,1,0),point(1,v,0),1,"Z  "+mapDepth.value,accent,"right")
    }
   }
  }
 }
}
