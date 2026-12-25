pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

Item {
    id: root
    objectName: "partitionMap"
    required property var view
    required property Item panel
    property var regions: editor.mapLayout.regions || []
    property var selected: []
    readonly property var first: regions.find(r=>r.id===selected[0])
    readonly property real plane: Math.max(editor.crustThickness-64,editor.seaLevel)+1
    property bool drawing: false
    property bool snap: true
    property var camera: null
    property var drafts: []
    property var pending: null
    property string message: ""
    property int gridStep: 16
    property bool ready: false
    property var handles: []
    property var neighbors: []
    clip: true
    function invalidate() { if(ready && visible) lines.requestPaint() }
    function sync() {
        if(!ready || !visible || !view)return
        camera=view.partitionCamera()
        invalidate()
    }
    function fit() {if(visible && view){view.framePartitions();sync()}}
    Component.onCompleted: { ready=true;Qt.callLater(fit) }
    onVisibleChanged:if(visible && ready)Qt.callLater(fit)
    onWidthChanged:sync()
    onHeightChanged:sync()
    onPlaneChanged:invalidate()
    onDraftsChanged:invalidate()
    onDrawingChanged:invalidate()
    onSelectedChanged:invalidate()
    onRegionsChanged:if(ready){
        // An undo, reload or second input cannot commit an outdated drag.
        if(drafts.length || mouse.gesture)clearDrag()
        if(confirm.visible)confirm.close()
        const ids=new Set(regions.map(p=>p.id))
        selected=selected.filter(id=>ids.has(id))
        invalidate()
    }
    Connections {
        target:root.view
        function onCameraChanged(){root.sync()}
    }
    Connections {
        target:editor
        function onMapChangeFinished(ok){
            root.message=ok?"":qsTr("修改未应用")
            if(ok && root.pendingSelection.length)root.selected=root.pendingSelection
            root.pendingSelection=[]
            root.invalidate()
        }
        function onWorldReset(){
            confirm.close()
            root.selected=[];root.pendingSelection=[];root.clearDrag();root.message=""
            Qt.callLater(root.fit)
        }
    }
    // Project into the same camera as the terrain. Keep coordinates in
    // double precision until the last step for sites far from world zero.
    function project(x,z,y) {
        const c=camera
        const dx=x-c.eye.x,dy=(y===undefined?plane:y)-c.eye.y,dz=z-c.eye.z
        const dot=v=>v.x*dx+v.y*dy+v.z*dz
        const w=dot(c.front)
        if(w<.1)return null
        return {x:width/2+dot(c.right)*c.focal/w,y:height/2-dot(c.up)*c.focal/w}
    }
    function unproject(x,y) {
        const c=camera
        if(!c || c.focal<=0)return null
        const a=(x-width/2)/c.focal,b=(height/2-y)/c.focal
        const dy=c.front.y+a*c.right.y+b*c.up.y
        if(Math.abs(dy)<.0001)return null
        const t=(plane-c.eye.y)/dy
        if(t<0 || t>300000)return null
        return {x:c.eye.x+(c.front.x+a*c.right.x+b*c.up.x)*t,
                z:c.eye.z+(c.front.z+a*c.right.z+b*c.up.z)*t}
    }
    function overlap(a,b){
        return a.x<b.x+b.width && b.x<a.x+a.width && a.z<b.z+b.depth && b.z<a.z+a.depth
    }
    property var pendingSelection:[]
    function commit(list,extra,ids) {
        if(editor.commandBusy || editor.exportBusy)return
        message=""
        pendingSelection=ids||[]
        if(!editor.updateMapLayout(Object.assign({},editor.mapLayout,extra||{},{regions:list}))){
            pendingSelection=[]
            message=qsTr("请检查分区大小、重叠和编辑状态")
        }
    }
    function add(x,z,w,d) {
        const p={id:"r-"+Date.now()+"-"+Math.floor(Math.random()*1000000),name:qsTr("分区 ")+(regions.length+1),
                 x:x,z:z,width:w,depth:d,extend:true,unloaded:false}
        if(regions.some(q=>overlap(q,p))){message=qsTr("分区范围重叠，请改选空白区域");return}
        commit(regions.concat([p]),{},[p.id])
    }
    function change(v) {
        const ids=new Set(selected)
        commit(regions.map(p=>ids.has(p.id)?Object.assign({},p,v):p))
    }
    function confirmCrop(list){pending=list;confirm.open()}
    function clearDrag(){mouse.gesture="";drafts=[]}
    Dialog {
        id:confirm
        parent:Overlay.overlay
        width:Math.min(root.width-20,440);anchors.centerIn:parent;modal:true
        title:qsTr("确认修改分区")
        standardButtons:Dialog.Ok|Dialog.Cancel
        Label{width:confirm.availableWidth;wrapMode:Text.Wrap;text:qsTr("超出新边界的绘制内容将被裁剪。继续吗？")}
        onAccepted:root.commit(root.pending)
        onClosed:root.pending=null
    }
    component ActionIcon: WorkbenchButton {
        required property string glyph
        required property string hint
        implicitWidth:34;implicitHeight:32
        flat:true;hoverEnabled:true;focusPolicy:Qt.NoFocus
        ToolTip.visible:hovered;ToolTip.delay:350;ToolTip.text:hint;Accessible.name:hint
        contentItem:Item{WorkbenchGlyph{anchors.centerIn:parent;width:20;height:20;kind:parent.parent.glyph;ink:parent.parent.checked?Theme.accent:Theme.text}}
        background:Rectangle{radius:4;color:parent.checked?Theme.selection:parent.hovered?Theme.hover:"transparent";border.color:parent.checked?Theme.accent:"transparent"}
    }
    WorkbenchScrollView {
        id:scroll
        parent:root.panel;anchors.fill:parent;anchors.margins:10
        visible:root.visible;clip:true;contentWidth:availableWidth
        ColumnLayout {
            width:scroll.availableWidth-5;spacing:10
            enabled:!editor.commandBusy && !editor.exportBusy
            RowLayout {
                Layout.fillWidth:true
                WorkbenchGlyph{kind:"all";ink:"#86cebd";Layout.preferredWidth:20;Layout.preferredHeight:20}
                Label{text:qsTr("分区");color:Theme.text;font.bold:true;font.pixelSize:17;Layout.fillWidth:true}
                HelpIcon{hint:qsTr("拖动分区内部移动，拖动边或角调整大小。Shift 多选，Alt 暂停邻区吸附。右键或中键平移，滚轮缩放。")}
                ActionIcon{objectName:"returnFromPartitions";glyph:"applySelection";hint:qsTr("返回场景");onClicked:editor.tool=-1}
            }
            Rectangle{Layout.fillWidth:true;height:1;color:Theme.border}
            RowLayout {
                spacing:4
                ActionIcon{objectName:"partitionSelect";glyph:"cursor";hint:qsTr("选择");checked:!root.drawing;onClicked:root.drawing=false}
                ActionIcon{glyph:"tool6";hint:qsTr("拖框新建");objectName:"partitionDraw";checked:root.drawing;onClicked:root.drawing=true}
                ActionIcon{glyph:"expand";hint:qsTr("显示全部分区");onClicked:root.fit()}
                ActionIcon{glyph:"partitionMagnet";hint:qsTr("邻区吸附");checked:root.snap;onClicked:root.snap=!root.snap}
            }
            Label{text:qsTr("外围生成");color:Theme.secondary}
            WorkbenchComboBox{
                model:[qsTr("海洋"),qsTr("虚空"),qsTr("原版种子")];Layout.fillWidth:true
                currentIndex:["ocean","void","vanilla"].indexOf(editor.mapLayout.outside)
                onActivated:root.commit(root.regions,{outside:["ocean","void","vanilla"][currentIndex]})
            }
            Label{text:qsTr("世界种子");color:Theme.secondary}
            WorkbenchTextField{Layout.fillWidth:true;text:editor.mapLayout.seed64;maximumLength:20
                onEditingFinished:if(root.visible && text!==editor.mapLayout.seed64)root.commit(root.regions,{seed64:text})}
            Rectangle{Layout.fillWidth:true;height:1;color:Theme.border}
            Label{color:Theme.secondary;text:root.selected.length+qsTr(" 已选 / ")+root.regions.length+qsTr(" 个分区")}
            ColumnLayout{
                visible:!!root.first;Layout.fillWidth:true;spacing:8
                WorkbenchTextField{
                    Layout.fillWidth:true;maximumLength:128;visible:root.selected.length===1
                    text:root.first?.name||""
                    onEditingFinished:if(root.first && text.trim() && text.trim()!==root.first.name)root.change({name:text.trim()})
                }
                WorkbenchCheckBox{text:qsTr("接收邻区地形延伸");checked:root.first?.extend!==false;onToggled:root.change({extend:checked})}
                RowLayout {
                    ActionIcon{glyph:root.first?.unloaded?"partitionLoad":"partitionHide";hint:root.first?.unloaded?qsTr("加载分区"):qsTr("卸载分区")
                        onClicked:root.change({unloaded:!root.first.unloaded})}
                    ActionIcon{glyph:"trash";hint:qsTr("移除所选分区");enabled:root.selected.length<root.regions.length
                        onClicked:{const ids=new Set(root.selected);root.confirmCrop(root.regions.filter(p=>!ids.has(p.id)))}}
                }
            }
        }
    }
    Canvas {
        id:lines;anchors.fill:parent
        onPaint:{
            const c=getContext("2d");c.reset()
            if(!root.camera || width<2 || height<2)return
            const project=(x,z,y)=>root.project(x,z,y)
            const eye=root.camera.eye
            const center=root.unproject(width/2,height/2)
            const distance=center?Math.hypot(center.x-eye.x,center.z-eye.z,eye.y-root.plane):Math.abs(eye.y-root.plane)
            const pixel=Math.max(.001,root.camera.focal/Math.max(1,distance))
            const step=16*Math.pow(2,Math.max(0,Math.ceil(Math.log2(30/(16*pixel)))))
            root.gridStep=step
            // Bound the number of lines independently of map area.
            const mid=center||{x:eye.x,z:eye.z}
            const reach=Math.min(110,Math.ceil(Math.max(width,height)/(step*pixel)*1.25)+3)
            const x0=Math.floor(mid.x/step)-reach,z0=Math.floor(mid.z/step)-reach
            function segment(p,q){
                if(!p || !q)return
                c.moveTo(p.x,p.y);c.lineTo(q.x,q.y)
            }
            for(let major=0;major<2;major++){
                c.beginPath()
                for(let i=0;i<=2*reach;i++){
                    const x=(x0+i)*step,z=(z0+i)*step
                    if(Number((x0+i)%4===0)===major)segment(project(x,z0*step),project(x,(z0+2*reach)*step))
                    if(Number((z0+i)%4===0)===major)segment(project(x0*step,z),project((x0+2*reach)*step,z))
                }
                c.strokeStyle=major?"rgba(177,217,235,.34)":"rgba(176,209,226,.17)";c.lineWidth=1;c.stroke()
            }
            const ids=new Set(root.selected), drafts=new Set(root.drafts.map(p=>p.id))
            const show=[],knobs=[],plus=[]
            function rect(p,live){
                const x=p.x,z=p.z,w=p.width,d=p.depth
                const corners=[project(x,z),project(x+w,z),project(x+w,z+d),project(x,z+d)]
                if(corners.some(q=>!q))return
                const xs=corners.map(q=>q.x),ys=corners.map(q=>q.y)
                if(Math.max(...xs)<-40 || Math.min(...xs)>width+40 || Math.max(...ys)<-40 || Math.min(...ys)>height+40)return
                const current=ids.has(p.id),accent=live?"#ffce7c":current?"#79ccff":p.unloaded?"#b1bbc1":"#9fe5d8"
                c.beginPath();c.moveTo(corners[0].x,corners[0].y)
                for(let i=1;i<4;i++)c.lineTo(corners[i].x,corners[i].y)
                c.closePath();c.fillStyle=live?"rgba(254,188,77,.17)":current?"rgba(47,144,253,.20)":p.unloaded?"rgba(55,60,64,.49)":"rgba(53,129,122,.04)"
                c.fill();c.lineWidth=current||live?4:2.3;c.strokeStyle="rgba(14,31,37,.64)";c.stroke()
                c.strokeStyle=accent;c.lineWidth=current||live?2:1;c.stroke()
                const m=project(x+w/2,z+d/2)
                if(m && (live || (w*pixel>76 && d*pixel>37)) && show.length<220){
                    show.push({x:m.x,y:m.y,name:p.name||"",label:w+" × "+d,accent:accent,live:live,max:Math.max(72,Math.min(162,w*pixel-18))})
                }
                if(!current || root.drawing || root.drafts.length || root.selected.length!==1)return
                for(let i=-1;i<=1;i++)for(let j=-1;j<=1;j++){
                    if(!i && !j)continue
                    const a=project(x+w*(1+i)/2,z+d*(1+j)/2)
                    if(!a)continue
                    if(i*j || (i?d:w)*pixel>44)knobs.push({x:a.x,y:a.y,i:i,j:j})
                    if(i*j || (i?d:w)*pixel<24)continue
                    const b=project(x+w*(1+i)/2+i*16,z+d*(1+j)/2+j*16)
                    if(!b)continue
                    const k=29/(Math.hypot(b.x-a.x,b.y-a.y)||1)
                    const target=Object.assign({},p,{x:x+i*w,z:z+j*d})
                    if(!root.regions.some(q=>root.overlap(target,q)))
                        plus.push({x:a.x+(b.x-a.x)*k,y:a.y+(b.y-a.y)*k,i:i,j:j,area:target})
                }
            }
            for(const p of root.regions)if(!drafts.has(p.id))rect(p,false)
            for(const p of root.drafts)rect(p,true)
            c.textAlign="center";c.textBaseline="middle";c.font="12px sans-serif"
            for(const l of show){
                const w=Math.min(l.max,Math.max(c.measureText(l.label).width,c.measureText(l.name).width)+16)
                const h=l.name?37:22
                c.fillStyle="rgba(14,24,31,.78)";c.fillRect(l.x-w/2,l.y-h/2,w,h)
                c.fillStyle="#ecf5f8"
                if(l.name)c.fillText(l.name,l.x,l.y-8,w-9)
                c.fillStyle=l.accent;c.fillText(l.label,l.x,l.y+(l.name?8:0),w-6)
            }
            // Preserve the delegate under a pressed pointer on identical frames.
            if(knobs.length!==root.handles.length || knobs.some((p,n)=>
                p.i!==root.handles[n].i || p.j!==root.handles[n].j ||
                p.x!==root.handles[n].x || p.y!==root.handles[n].y))root.handles=knobs
            if(plus.length!==root.neighbors.length || plus.some((p,n)=>{
                const old=root.neighbors[n]
                return p.x!==old.x || p.y!==old.y || p.i!==old.i || p.j!==old.j ||
                       p.area.x!==old.area.x || p.area.z!==old.area.z ||
                       p.area.width!==old.area.width || p.area.depth!==old.area.depth
            }))root.neighbors=plus
        }
    }
    MouseArea {
        id:mouse
        objectName:"partitionMouse"
        anchors.fill:parent;acceptedButtons:Qt.LeftButton|Qt.RightButton|Qt.MiddleButton
        preventStealing:true;hoverEnabled:true
        property string gesture:""
        property point last
        property var origin
        property var source
        property var knob
        property var hover:null
        property var movingIds:[]
        property var movingSet:null
        cursorShape:gesture==="pan" || gesture==="move"?Qt.ClosedHandCursor:
                    root.drawing?Qt.CrossCursor:!hover?Qt.ArrowCursor:
                    !hover.i?Qt.SizeVerCursor:!hover.j?Qt.SizeHorCursor:
                    hover.i===hover.j?Qt.SizeFDiagCursor:Qt.SizeBDiagCursor
        function handle(x,y){
            let near=null,limit=10
            for(const k of root.handles){
                const d=Math.hypot(x-k.x,y-k.y)
                if(d<limit){near=k;limit=d}
            }
            return near
        }
        function point(raw,mods,offset) {
            const x=raw.x,z=raw.z
            let bx=Math.round(x/16)*16,bz=Math.round(z/16)*16
            if(root.snap && !(mods&Qt.AltModifier)){
                const threshold=Math.min(48,10*Math.max(1,Math.abs(root.camera.eye.y-root.plane))/root.camera.focal)
                let dx=threshold,dz=threshold
                for(const p of root.regions){
                    if(movingSet && movingSet.has(p.id))continue
                    for(const edge of [p.x,p.x+p.width]){
                        for(const t of offset?[edge,edge-offset.width]:[edge])
                            if(Math.abs(t-x)<dx){bx=t;dx=Math.abs(t-x)}
                    }
                    for(const edge of [p.z,p.z+p.depth]){
                        for(const t of offset?[edge,edge-offset.depth]:[edge])
                            if(Math.abs(t-z)<dz){bz=t;dz=Math.abs(t-z)}
                    }
                }
            }
            return {x:bx,z:bz}
        }
        onPressed:m=>{
            if(gesture)return
            root.view.forceActiveFocus()
            last=Qt.point(m.x,m.y)
            root.message="";gesture="";movingSet=null
            if(m.button!==Qt.LeftButton){gesture="pan";return}
            if(editor.commandBusy || editor.exportBusy || editor.mapBusy)return
            origin=root.unproject(m.x,m.y)
            if(!origin)return
            if(root.drawing){gesture="draw";origin=point(origin,m.modifiers,null);return}
            knob=handle(m.x,m.y)
            if(knob && root.first){
                source=root.first;gesture="size";movingSet=new Set([source.id]);return
            }
            source=root.regions.find(p=>origin.x>=p.x && origin.x<p.x+p.width && origin.z>=p.z && origin.z<p.z+p.depth)
            if(!source){root.selected=[];return}
            if(m.modifiers & Qt.ShiftModifier){
                root.selected=root.selected.includes(source.id)?root.selected.filter(k=>k!==source.id):root.selected.concat([source.id])
                return
            }
            if(!root.selected.includes(source.id))root.selected=[source.id]
            movingSet=new Set(root.selected)
            movingIds=root.regions.filter(p=>movingSet.has(p.id))
            gesture="move"
        }
        onPositionChanged:m=>{
            if(!pressed){hover=handle(m.x,m.y);return}
            if(gesture==="pan"){
                const next=Qt.point(m.x,m.y)
                root.view.movePartitionCamera(last,next,1)
                last=next;return
            }
            if(!gesture || Math.hypot(m.x-last.x,m.y-last.y)<3 && !root.drafts.length)return
            const raw=root.unproject(m.x,m.y)
            if(!raw)return
            if(gesture==="move"){
                const p=point({x:source.x+raw.x-origin.x,z:source.z+raw.z-origin.z},m.modifiers,source)
                root.drafts=movingIds.map(q=>Object.assign({},q,{x:q.x+p.x-source.x,z:q.z+p.z-source.z}))
            }else if(gesture==="size"){
                const p=point(raw,m.modifiers,null)
                const right=source.x+source.width,bottom=source.z+source.depth
                const x=knob.i<0?Math.min(right-16,p.x):source.x
                const z=knob.j<0?Math.min(bottom-16,p.z):source.z
                const w=knob.i>0?Math.max(16,p.x-x):right-x
                const d=knob.j>0?Math.max(16,p.z-z):bottom-z
                root.drafts=[Object.assign({},source,{x:x,z:z,width:w,depth:d})]
            }else if(gesture==="draw"){
                const p=point(raw,m.modifiers,null)
                root.drafts=[{x:Math.min(p.x,origin.x),z:Math.min(p.z,origin.z),width:Math.abs(p.x-origin.x),depth:Math.abs(p.z-origin.z)}]
            }
        }
        onCanceled:root.clearDrag()
        onReleased:m=>{
            if((gesture==="pan") === (m.button===Qt.LeftButton))return
            const a=root.drafts,kind=gesture
            root.clearDrag()
            if(!a.length || !a[0].width || !a[0].depth)return
            if(kind==="draw"){root.add(a[0].x,a[0].z,a[0].width,a[0].depth);return}
            if(a.length===1 && a[0].x===source.x && a[0].z===source.z &&
               a[0].width===source.width && a[0].depth===source.depth)return
            const replaced=new Map(a.map(p=>[p.id,p]))
            const list=root.regions.map(p=>replaced.get(p.id)||p)
            if(kind==="size" && (a[0].width<source.width || a[0].depth<source.depth))root.confirmCrop(list)
            else root.commit(list)
        }
        onWheel:w=>{
            if(gesture)return
            const at=Qt.point(w.x,w.y)
            root.view.movePartitionCamera(at,at,Math.pow(1.18,w.angleDelta.y/120))
        }
    }
    Repeater {
        model:root.handles
        delegate:Rectangle {
            required property var modelData
            objectName:"partitionHandle_"+modelData.i+"_"+modelData.j
            x:Math.round(modelData.x-width/2);y:Math.round(modelData.y-height/2)
            width:10;height:10;radius:2
            color:mouse.hover===modelData?"#ffcf80":"#d6f1ff"
            border.color:"#265884";border.width:2
        }
    }
    Repeater {
        model:root.neighbors
        delegate:ActionIcon {
            required property var modelData
            objectName:"partitionAdd_"+modelData.i+"_"+modelData.j
            glyph:"partitionAdd";hint:qsTr("添加相邻分区")
            width:28;height:28
            x:Math.round(modelData.x-width/2);y:Math.round(modelData.y-height/2)
            enabled:!editor.commandBusy && !editor.exportBusy
            background:Rectangle{radius:5;color:parent.hovered?Theme.selection:"#e527363f";border.color:parent.hovered?Theme.accent:"#709baf"}
            onClicked:{const p=modelData.area;root.add(p.x,p.z,p.width,p.depth)}
        }
    }
    Label{
        anchors.bottom:parent.bottom;anchors.left:parent.left;anchors.margins:12;padding:7
        background:Rectangle{color:"#dc14181d";radius:4}
        text:editor.mapBusy?qsTr("正在更新分区…"):root.message || qsTr("网格 · %1 格").arg(root.gridStep)
        color:root.message?Theme.warning:Theme.text
    }
}
