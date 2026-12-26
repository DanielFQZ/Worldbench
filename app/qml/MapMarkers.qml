pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

Item {
    id: root
    objectName: "mapMarkers"
    property var controller: editor
    readonly property var scene: controller.mapLayout
    readonly property var regions: scene.regions || []
    readonly property var markers: scene.markers || []
    readonly property var kinds: ["spawn", "place", "region", "biome", "note", "fill"]
    readonly property var names: [qsTr("出生点"), qsTr("地名区域"), qsTr("WorldGuard 圈地"), qsTr("生物群系"), qsTr("普通标记"), qsTr("生成区域")]
    readonly property var inks: ["#ffcc75", "#86c8fa", "#cc9cf4", "#87d897", "#ff9b85", "#75ddce"]
    readonly property var biomes: [
        "minecraft:plains",
        "minecraft:forest",
        "minecraft:taiga",
        "minecraft:birch_forest",
        "minecraft:meadow",
        "minecraft:swamp",
        "minecraft:ocean",
        "minecraft:desert",
        "minecraft:windswept_hills",
        "minecraft:river",
        "minecraft:frozen_ocean",
        "minecraft:frozen_river",
        "minecraft:snowy_plains",
        "minecraft:snowy_slopes",
        "minecraft:mushroom_fields",
        "minecraft:beach",
        "minecraft:jungle",
        "minecraft:deep_ocean",
        "minecraft:stony_shore",
        "minecraft:snowy_beach",
        "minecraft:dark_forest",
        "minecraft:snowy_taiga",
        "minecraft:old_growth_pine_taiga",
        "minecraft:savanna",
        "minecraft:badlands",
        "minecraft:sunflower_plains",
        "minecraft:windswept_gravelly_hills",
        "minecraft:old_growth_birch_forest",
        "minecraft:ice_spikes",
        "minecraft:stony_peaks",
        "minecraft:jagged_peaks",
        "minecraft:frozen_peaks",
        "minecraft:grove",
        "minecraft:mangrove_swamp",
        "minecraft:cherry_grove",
        "minecraft:sparse_jungle",
        "minecraft:wooded_badlands",
        "minecraft:eroded_badlands",
        "minecraft:flower_forest",
        "minecraft:bamboo_jungle",
        "minecraft:old_growth_spruce_taiga",
        "minecraft:windswept_forest",
        "minecraft:windswept_savanna",
        "minecraft:savanna_plateau",
        "minecraft:deep_frozen_ocean",
        "minecraft:cold_ocean",
        "minecraft:deep_cold_ocean",
        "minecraft:lukewarm_ocean",
        "minecraft:deep_lukewarm_ocean",
        "minecraft:warm_ocean",
        "minecraft:the_end",
        "minecraft:nether_wastes",
        "minecraft:deep_dark",
        "minecraft:dripstone_caves",
        "minecraft:lush_caves"
    ]
    readonly property var biomeNames: [
        qsTr("平原"),
        qsTr("森林"),
        qsTr("针叶林"),
        qsTr("桦木森林"),
        qsTr("草甸"),
        qsTr("沼泽"),
        qsTr("海洋"),
        qsTr("沙漠"),
        qsTr("风袭丘陵"),
        qsTr("河流"),
        qsTr("冻洋"),
        qsTr("冻河"),
        qsTr("雪原"),
        qsTr("积雪山坡"),
        qsTr("蘑菇岛"),
        qsTr("沙滩"),
        qsTr("丛林"),
        qsTr("深海"),
        qsTr("石岸"),
        qsTr("积雪沙滩"),
        qsTr("黑森林"),
        qsTr("积雪针叶林"),
        qsTr("原始松木林"),
        qsTr("热带草原"),
        qsTr("恶地"),
        qsTr("向日葵平原"),
        qsTr("风袭沙砾丘陵"),
        qsTr("原始桦木森林"),
        qsTr("冰刺平原"),
        qsTr("裸岩山峰"),
        qsTr("尖峭山峰"),
        qsTr("冰封山峰"),
        qsTr("雪林"),
        qsTr("红树林沼泽"),
        qsTr("樱花树林"),
        qsTr("稀疏丛林"),
        qsTr("疏林恶地"),
        qsTr("风蚀恶地"),
        qsTr("繁花森林"),
        qsTr("竹林"),
        qsTr("原始云杉林"),
        qsTr("风袭森林"),
        qsTr("风袭热带草原"),
        qsTr("热带高原"),
        qsTr("冰冻深海"),
        qsTr("冷水海洋"),
        qsTr("冷水深海"),
        qsTr("温水海洋"),
        qsTr("温水深海"),
        qsTr("暖水海洋"),
        qsTr("末地"),
        qsTr("下界荒地"),
        qsTr("深暗之域"),
        qsTr("溶洞"),
        qsTr("繁茂洞穴")
    ]
    required property var view
    required property Item panel
    readonly property bool editing: !!draft.id
    readonly property bool guard: draft.kind === "region" || draft.kind === "place"
    readonly property var points: draft.points || []
    readonly property var activePoint: points[vertex] || [0,0]
    readonly property bool polygon: guard || draft.kind==="biome"
    readonly property bool hasSpawn: markers.some(m=>m.kind==="spawn")
    readonly property bool busy: controller.commandBusy || controller.exportBusy || controller.mapBusy
    property var draft: ({})
    property bool modified: false
    property int vertex: 0
    property bool drawing: false
    property string message: ""
    property bool sending: false
    property bool ready: false
    property var camera: null
    property var heights: new Map()
    property var handles: []
    property var inserts: []
    property var labels: []
    readonly property bool canClose: drawing && polygon && points.length>=3
    readonly property var firstHandle: canClose && handles.length && handles[0].index===0 ? handles[0] : null
    readonly property bool closeHovered: firstHandle!==null && mouse.containsMouse &&
        Math.hypot(mouse.mouseX-firstHandle.x,mouse.mouseY-firstHandle.y)<=13
    clip:true

    function ix(kind) { return Math.max(0,kinds.indexOf(kind)) }
    function paint() { if(ready && visible) Qt.callLater(root.updateOverlay) }
    function refresh() {
        if(!ready || !visible || !view)return
        const c=view.partitionCamera()
        if(camera && camera.focal===c.focal && camera.eye.x===c.eye.x && camera.eye.y===c.eye.y &&
           camera.eye.z===c.eye.z && camera.front.x===c.front.x && camera.front.y===c.front.y &&
           camera.front.z===c.front.z)return
        camera=c
        paint()
    }
    function clear() {
        if(ready)mouse.dragIndex=-1
        draft={};vertex=0;modified=false;drawing=false;message=""
        handles=[];inserts=[]
        paint()
    }
    function choose(m) {
        if(modified || drawing){message=qsTr("请先应用或取消正在编辑的标记");return}
        clear()
        draft=JSON.parse(JSON.stringify(m))
        paint()
    }
    function change(field,value) {
        if(!editing || draft[field]===value)return
        const copy=Object.assign({},draft)
        copy[field]=value
        draft=copy;modified=true;message=""
    }
    function setPoint(axis,v) {
        if(!editing || activePoint[axis]===v)return
        const p=activePoint.slice()
        p[axis]=v
        movePoint(vertex,p)
    }
    function movePoint(index,p) {
        if(!p || index<0 || index>=points.length)return
        const old=points[index]
        if(old[0]===p[0] && old[1]===p[1])return
        const list=points.slice()
        list[index]=p
        change("points",list)
    }
    function readPoint(x,y,allowGap) {
        if(!view || x<0 || x>=width || y<0 || y>=height)return null
        const p=view.mapMarkerPoint(Qt.point(x,y),allowGap)
        return p.x===undefined?null:[p.x,p.z]
    }
    function drop(kind,x,y) {
        if(!visible || busy || modified || drawing)return
        view.forceActiveFocus()
        const p=readPoint(x,y,kind!=="spawn")
        if(!p){message=qsTr("请拖到可用地面");return}
        clear()
        const id="m"+Date.now().toString(36)+Math.random().toString(36).slice(2,7)
        let item={id:id,kind:kind,name:names[ix(kind)],points:[p],priority:0}
        if(kind==="spawn" && hasSpawn){
            item=Object.assign({},markers.find(m=>m.kind==="spawn"),{points:[p]})
            delete item.y
        }
        if(kind==="region" || kind==="place"){
            item.regionId="wb_"+id;item.minY=-64;item.maxY=319;item.protect=kind==="region"
        }
        if(kind==="biome")item.biome=biomes[0]
        if(kind==="fill")item.mode=scene.outside==="ocean"?"void":"ocean"
        draft=item;modified=true
        drawing=kind!=="spawn" && kind!=="note"
        if(!drawing)commit(false)
    }
    function addPoint(p) {
        if(!p || !drawing)return
        if(points.length>=256){message=qsTr("最多 256 个顶点");return}
        if(points.some(q=>q[0]===p[0] && q[1]===p[1]))return
        change("points",points.concat([p]))
        vertex=points.length-1
        if(draft.kind==="fill")commit(false)
    }
    function rectangleCorners(p) {
        const a=p[0],b=p[1]
        return [a,[b[0],a[1]],b,[a[0],b[1]]]
    }
    function insertPoint(edge,p) {
        if(!polygon || !p || drawing || points.length>=256)return
        const list=points.length===2?rectangleCorners(points):points.slice()
        list.splice(edge+1,0,p)
        change("points",list)
        vertex=edge+1
    }
    function removePoint() {
        if(!drawing && (!polygon || points.length<=3))return
        if(points.length===1){clear();return}
        const list=points.slice()
        list.splice(drawing?list.length-1:vertex,1)
        vertex=Math.min(list.length-1,vertex)
        change("points",list)
    }
    function commit(remove) {
        if(!editing || sending || busy || (!remove && drawing && points.length<2))return
        view.forceActiveFocus()
        const id=draft.id
        const list=markers.slice()
        const index=list.findIndex(m=>m.id===id)
        if(remove && index<0){clear();return}
        if(remove)list.splice(index,1)
        else if(index>=0)list[index]=draft
        else list.push(draft)
        const payload=Object.assign({},scene,{markers:list})
        sending=true
        const ok=controller.updateMapLayout(payload)
        sending=false
        if(!ok){message=qsTr("标记未保存，请检查名称、顶点或出生点");return}
        if(remove)clear()
        else {modified=false;drawing=false;message="";paint()}
    }
    function project(m,p) {
        const c=camera
        const spawn=m.kind==="spawn"
        const key=p[0]+","+p[1]+(spawn?"s":"")
        let y=spawn?m.y:undefined
        if(y===undefined) {
            y=heights.get(key)
            if(y===undefined){
                y=view.mapMarkerHeight(p[0],p[1],spawn)
                if(heights.size>=40000)heights.clear()
                heights.set(key,y)
            }
        }
        const a=p[0]+.5-c.eye.x,b=y-c.eye.y,d=p[1]+.5-c.eye.z
        const depth=c.front.x*a+c.front.y*b+c.front.z*d
        if(depth<.15)return null
        const scale=c.focal/depth
        const x=width*.5+(c.right.x*a+c.right.y*b+c.right.z*d)*scale
        const sy=height*.5-(c.up.x*a+c.up.y*b+c.up.z*d)*scale
        if(x < -12 || x>width+12 || sy < -12 || sy>height+12 ||
           !view.mapOverlayVisible(Qt.vector3d(p[0]+.5,y,p[1]+.5)))return null
        return {x:x,y:sy}
    }
    function hitMarker(x,y) {
        for(const label of labels) {
            if((label.kind==="spawn" || label.kind==="note") &&
               Math.hypot(label.x-x,label.y-y)<(label.kind==="spawn"?18:12))
                return markers.find(m=>m.id===label.id)
        }
        const id=view.mapOverlayAt(Qt.point(x,y))
        return id?markers.find(m=>m.id===id):null
    }
    function updateOverlay() {
        if(!ready || !visible || !view || !camera || width<1 || height<1)return
        const knobs=[],plus=[]
        let next={}
        let loop=!drawing
        if(editing) {
            const rectangle=!drawing && points.length===2
            const corners=rectangle ? rectangleCorners(points) : points
            const poly=corners.map(p=>project(draft,p))
            for(let i=0;i<points.length;i++) {
                const p=poly[rectangle?i*2:i]
                if(p)knobs.push({x:p.x,y:p.y,index:i})
            }
            if(!drawing && polygon && points.length<256) {
                for(let i=0;i<poly.length;i++) {
                    const j=(i+1)%poly.length,p=poly[i],q=poly[j]
                    if(p && q && Math.hypot(q.x-p.x,q.y-p.y)<36)continue
                    const mid=[Math.round((corners[i][0]+corners[j][0])/2),Math.round((corners[i][1]+corners[j][1])/2)]
                    if(corners.some(c=>c[0]===mid[0] && c[1]===mid[1]))continue
                    const location=project(draft,mid)
                    if(location)plus.push({x:location.x,y:location.y,index:i,point:mid})
                }
            }
            handles=knobs;inserts=plus
            let outline=points
            if(drawing && mouse.containsMouse) {
                if(closeHovered)loop=true
                else {
                    const target=readPoint(mouse.mouseX,mouse.mouseY,true)
                    if(target) {
                        if(points.length===1 && (mouse.tracking || draft.kind==="fill")) {
                            outline=[points[0],target]
                            loop=true
                        } else outline=points.concat([target])
                    }
                }
            }
            next={id:draft.id,name:draft.name,kind:draft.kind,points:outline,yaw:draft.yaw||0}
            if(draft.y!==undefined)next.y=draft.y
        }
        view.setMapOverlayDraft(next,loop)
        labels=view.mapOverlayLabels()
    }
    onSceneChanged:{
        if(ready && !sending)clear()
        if(ready)heights.clear()
        paint()
    }
    Connections{
        target:root.controller
        function onWorldReset(){root.clear();root.heights.clear();root.refresh()}
        function onSceneChanged(){root.heights.clear();root.paint()}
    }
    Connections{
        target:root.view
        function onCameraChanged(){root.refresh()}
    }
    Component.onCompleted:{ready=true;refresh()}
    onVisibleChanged:{camera=null;refresh()}
    onWidthChanged:paint()
    onHeightChanged:refresh()
    onDraftChanged:paint()
    onVertexChanged:paint()
    onDrawingChanged:paint()
    Shortcut{
        sequence:"Escape";context:Qt.WindowShortcut
        enabled:root.visible && (root.editing || mouse.dragIndex>=0)
        onActivated:{root.clear();root.view.forceActiveFocus()}
    }
    component IconAction: WorkbenchButton {
        id:button
        required property string glyph
        required property string hint
        flat:true;implicitWidth:30;implicitHeight:28;focusPolicy:Qt.NoFocus
        ToolTip.visible:hovered;ToolTip.text:hint;ToolTip.delay:350;Accessible.name:hint
        contentItem:Item{
            WorkbenchGlyph{anchors.centerIn:parent;width:18;height:18;kind:button.glyph;ink:button.hovered?Theme.accent:Theme.text}
        }
    }
    ColumnLayout{
        parent:root.panel
        visible:root.visible
        anchors.fill:parent;anchors.margins:10;spacing:6
        RowLayout{
            Layout.fillWidth:true
            WorkbenchGlyph{kind:"marker_spawn";ink:root.inks[0];Layout.preferredWidth:20;Layout.preferredHeight:20}
            Label{text:qsTr("标记");font.pixelSize:17;font.bold:true;color:Theme.text;Layout.fillWidth:true}
            HelpIcon{hint:qsTr("从左侧拖入场景。区域可拖出矩形，或逐点单击并点回起点闭合。选中后拖动顶点，拖动边上的加号插入顶点。")}
            IconAction{glyph:"expand";hint:qsTr("全图");onClicked:root.view.framePartitions()}
            IconAction{objectName:"returnFromMarkers";glyph:"applySelection";hint:qsTr("返回场景")
                enabled:!root.modified
                onClicked:root.controller.tool=-1}
        }
        Rectangle{Layout.fillWidth:true;height:1;color:Theme.border}
        GridLayout{
            columns:2;columnSpacing:5;rowSpacing:5;Layout.fillWidth:true
            visible:!root.editing || root.panel.height>520
            enabled:!root.modified && !root.busy
            Repeater{
                model:root.kinds
                delegate:Rectangle{
                    id:card
                    required property int index
                    required property string modelData
                    objectName:"markerPlacement_"+modelData
                    Layout.preferredWidth:108;Layout.fillWidth:true;implicitHeight:46;radius:Theme.radius
                    readonly property string title:modelData==="region" ? qsTr("圈地") : root.names[index]
                    color:grab.containsMouse?Theme.hover:Theme.field
                    border.color:grab.dragging || modelData===root.draft.kind ? root.inks[index] : Theme.border
                    Accessible.name:root.names[index]
                    ToolTip.visible:grab.containsMouse && !grab.pressed;ToolTip.delay:350
                    ToolTip.text:modelData==="spawn" && root.hasSpawn ? qsTr("拖入场景移动已有出生点") :
                                  root.names[index]+" · "+qsTr("拖到场景中放置")
                    RowLayout{
                        anchors.fill:parent;anchors.margins:6;spacing:4
                        WorkbenchGlyph{kind:"marker_"+card.modelData;ink:root.inks[card.index];Layout.preferredWidth:18;Layout.preferredHeight:18}
                        Label{text:card.title;Layout.fillWidth:true;elide:Text.ElideRight;font.pixelSize:12}
                        WorkbenchGlyph{kind:"grip";ink:Theme.muted;Layout.preferredWidth:12;Layout.preferredHeight:16}
                    }
                    MouseArea{
                        id:grab
                        anchors.fill:parent;hoverEnabled:true;preventStealing:true
                        property bool dragging:false
                        property point start
                        cursorShape:dragging?Qt.ClosedHandCursor:Qt.OpenHandCursor
                        onPressed:e=>{start=Qt.point(e.x,e.y);dragging=false}
                        onPositionChanged:e=>{
                            if(!pressed)return
                            if(Math.hypot(e.x-start.x,e.y-start.y)>5)dragging=true
                            const p=mapToItem(ghost.parent,e.x,e.y)
                            ghost.x=p.x-16;ghost.y=p.y-16
                        }
                        onCanceled:dragging=false
                        onReleased:e=>{
                            const drop=dragging && root.visible && root.view.visible
                            dragging=false
                            if(!drop)return
                            const p=mapToItem(root,e.x,e.y)
                            if(p.x>=0 && p.y>=0 && p.x<root.width && p.y<root.height)root.drop(card.modelData,p.x,p.y)
                        }
                    }
                    Rectangle{
                        id:ghost;parent:Overlay.overlay;visible:grab.dragging && root.visible
                        width:32;height:32;radius:16;color:"#d5202c3b";border.color:root.inks[card.index];z:9999
                        WorkbenchGlyph{anchors.centerIn:parent;kind:"marker_"+card.modelData;ink:root.inks[card.index]}
                    }
                }
            }
        }
        Rectangle{Layout.fillWidth:true;height:1;color:Theme.border}
        RowLayout{
            Layout.fillWidth:true
            Label{
                text:root.editing ? root.names[root.ix(root.draft.kind)] : qsTr("场景标记")+"  ·  "+root.markers.length
                font.bold:true;color:root.editing?root.inks[root.ix(root.draft.kind)]:Theme.text
                Layout.fillWidth:true;elide:Text.ElideRight
            }
            IconAction{
                visible:root.drawing || (root.polygon && root.points.length>3)
                objectName:"markerRemoveVertex"
                glyph:root.drawing?"undo":"cut";hint:root.drawing?qsTr("撤点"):qsTr("删除当前顶点")
                onClicked:root.removePoint()
            }
            IconAction{
                visible:root.editing && !root.drawing
                glyph:"expand";hint:qsTr("跳转至此位置")
                onClicked:root.view.jumpTo(root.activePoint[0],root.activePoint[1])
            }
        }
        WorkbenchTextField {
            id: search
            visible: !root.editing
            placeholderText: qsTr("查找名称或区域 ID")
            Layout.fillWidth:true
        }
        ListView {
            visible: !root.editing
            Layout.fillWidth:true; Layout.fillHeight:true; clip:true
            ScrollBar.vertical: WorkbenchScrollBar {}
            model: search.text ? root.markers.filter(m=>(m.name+" "+(m.regionId || "")).toLowerCase().indexOf(search.text.trim().toLowerCase())>=0) : root.markers
            delegate: ItemDelegate {
                id: entry
                required property var modelData
                width:ListView.view.width-10
                height:44
                hoverEnabled: true
                background: Rectangle { color: entry.hovered?Theme.hover:"transparent";radius:3 }
                contentItem:Column {
                    Label {text:entry.modelData.name;textFormat:Text.PlainText;color:Theme.text;elide:Text.ElideRight;width:parent.width}
                    Label {
                        text:root.names[root.ix(entry.modelData.kind)]+"   ·   "+entry.modelData.points[0].join(", ")
                        color:root.inks[root.ix(entry.modelData.kind)];font.pixelSize:11
                    }
                }
                onClicked:root.choose(modelData)
                onDoubleClicked:root.view.jumpTo(modelData.points[0][0],modelData.points[0][1])
            }
            Label {
                anchors.centerIn:parent
                visible:!parent.count
                color:Theme.secondary
                text:search.text ? qsTr("无匹配标记") : qsTr("从左侧拖入标记")
            }
        }
        Flickable {
            id:scroll
            visible:root.editing
            Layout.fillWidth:true; Layout.fillHeight:true
            clip:true;contentWidth:width;contentHeight:fields.implicitHeight
            boundsBehavior:Flickable.StopAtBounds
            ScrollBar.vertical:WorkbenchScrollBar {}
            onVisibleChanged:if(visible)contentY=0
            ColumnLayout {
                id:fields
                width:scroll.width-13
                spacing:6
                WorkbenchTextField {
                    objectName:"markerName"
                    maximumLength:128
                    text:root.draft.name || ""
                    placeholderText:qsTr("名称")
                    Layout.fillWidth:true
                    onTextEdited:root.change("name",text)
                }
                RowLayout {
                    visible:root.points.length>1
                    Label{text:qsTr("顶点");color:Theme.secondary}
                    WorkbenchSpinBox {
                        from:1;to:Math.max(1,root.points.length)
                        value:root.vertex+1
                        Layout.fillWidth:true
                        onValueModified:{root.vertex=value-1;root.paint()}
                    }
                    Label {text:"/ "+root.points.length;color:Theme.secondary}
                }
                Repeater {
                    model: ["X","Z"]
                    delegate: RowLayout {
                        required property int index
                        required property string modelData
                        Label {text:modelData;color:Theme.secondary}
                        WorkbenchSpinBox {
                            from:-29999984;to:29999984;value:root.activePoint[index]
                            Layout.fillWidth:true
                            onValueModified:root.setPoint(index,value)
                        }
                    }
                }
                RowLayout {
                    visible: root.draft.kind==="spawn"
                    WorkbenchCheckBox {
                        text: qsTr("贴地")
                        checked: root.draft.y===undefined
                        onToggled: {
                            if(checked) {
                                let m=Object.assign({},root.draft)
                                delete m.y;root.draft=m;root.modified=true
                            } else root.change("y",64)
                        }
                    }
                    Label {text:"Y";color:Theme.secondary}
                    WorkbenchSpinBox {
                        enabled: root.draft.y!==undefined
                        Layout.fillWidth:true
                        from:-63;to:318
                        value:root.draft.y===undefined?64:root.draft.y
                        onValueModified:root.change("y",value)
                    }
                }
                RowLayout {
                    visible:root.draft.kind==="spawn"
                    Label {text:qsTr("朝向 °");color:Theme.secondary}
                    WorkbenchSpinBox {
                        from:-180;to:180;value:root.draft.yaw || 0
                        Layout.fillWidth:true
                        onValueModified:root.change("yaw",value)
                    }
                }
                Label {
                    visible:root.draft.kind==="spawn";wrapMode:Text.WordWrap;Layout.fillWidth:true
                    text:qsTr("全场景仅一个出生点。脚下需有实心方块，上方需两格净空。朝南为 0°。")
                    color:Theme.muted
                }
                WorkbenchTextField {
                    visible:root.draft.kind==="note";text:root.draft.note || ""
                    maximumLength:512;placeholderText:qsTr("备注，仅工程保存")
                    Layout.fillWidth:true
                    onTextEdited:root.change("note",text)
                }
                RowLayout {
                    visible:root.editing && root.points.length>1
                    Label {text:qsTr("优先级");color:Theme.secondary}
                    WorkbenchSpinBox {
                        from:-1000000;to:1000000;value:root.draft.priority || 0
                        Layout.fillWidth:true
                        onValueModified:root.change("priority",value)
                    }
                }
                WorkbenchComboBox {
                    Layout.fillWidth:true
                    model:root.biomeNames
                    visible:root.draft.kind==="biome"
                    currentIndex:Math.max(0,root.biomes.indexOf(root.draft.biome))
                    onActivated:root.change("biome",root.biomes[currentIndex])
                }
                Label {
                    visible:root.draft.kind==="biome";Layout.fillWidth:true;wrapMode:Text.Wrap
                    text:(root.draft.biome || "")+"\n"+qsTr("导出按 4 × 4 格中心采样，覆盖整列。优先级相同时后添加的标记生效。")
                    color:Theme.muted
                }
                WorkbenchComboBox {
                    Layout.fillWidth:true
                    visible:root.draft.kind==="fill"
                    model:root.scene.outside==="vanilla" ? [qsTr("虚空"),qsTr("海洋"),qsTr("原版种子")] : [qsTr("虚空"),qsTr("海洋")]
                    currentIndex:Math.max(0,["void","ocean","vanilla"].indexOf(root.draft.mode))
                    onActivated:root.change("mode",["void","ocean","vanilla"][currentIndex])
                }
                Label {
                    visible:root.draft.kind==="fill";Layout.fillWidth:true;wrapMode:Text.WordWrap
                    color:Theme.muted
                    text:qsTr("仅填充地图边界内的空白区，向外对齐 16 格。已编辑分区始终优先。")
                }
                Label {visible:root.guard;text:qsTr("区域 ID");color:Theme.secondary}
                WorkbenchTextField {
                    visible:root.guard;maximumLength:64;text:root.draft.regionId || ""
                    placeholderText:qsTr("英文字母、数字、_ 和 -")
                    Layout.fillWidth:true
                    onTextEdited:root.change("regionId",text)
                }
                Repeater {
                    model:["minY","maxY"]
                    delegate: RowLayout {
                        required property int index
                        required property string modelData
                        visible:root.guard
                        Label {text:index===0?qsTr("最低 Y"):qsTr("最高 Y");color:Theme.secondary}
                        WorkbenchSpinBox {
                            Layout.fillWidth:true
                            from:-64;to:319
                            value:root.draft[modelData]===undefined?(index===0?-64:319):root.draft[modelData]
                            onValueModified:root.change(modelData,value)
                        }
                    }
                }
                WorkbenchCheckBox {
                    visible:root.guard;text:qsTr("启用本区域建筑保护")
                    checked:root.draft.protect===undefined ? root.draft.kind==="region" : root.draft.protect
                    onToggled:root.change("protect",checked)
                }
                Repeater {
                    model:["greeting","subtitle","farewell"]
                    delegate: WorkbenchTextField {
                        required property int index
                        required property string modelData
                        visible:root.guard;Layout.fillWidth:true
                        maximumLength:512
                        placeholderText:[root.draft.kind==="place"?qsTr("进入标题，默认使用名称"):qsTr("进入标题"),
                                         qsTr("进入副标题"),qsTr("离开标题")][index]
                        text:root.draft[modelData] || ""
                        onTextEdited:root.change(modelData,text)
                    }
                }
                Label {
                    visible:root.guard;Layout.fillWidth:true;wrapMode:Text.WordWrap
                    color:Theme.muted
                    text:qsTr("导出到存档内 WorldGuard/regions.yml。选区导出仅包含完整落入导出区块的区域。")
                }
            }
        }
        RowLayout{
            visible:root.editing
            Layout.fillWidth:true;spacing:4
            IconAction{
                objectName:"markerDelete";glyph:"trash";hint:qsTr("删除")
                visible:root.markers.some(m=>m.id===root.draft.id)
                onClicked:root.commit(true)
            }
            WorkbenchButton{
                objectName:"markerCancel";Layout.fillWidth:true
                text:root.modified?qsTr("取消"):qsTr("返回")
                onClicked:root.clear()
            }
            WorkbenchButton{
                objectName:"markerApply";Layout.fillWidth:true;primary:true
                text:root.drawing?(root.points.length<3?qsTr("矩形"):qsTr("闭合")):qsTr("应用")
                enabled:!root.busy && root.modified && (!root.drawing || root.points.length>=2) && !!String(root.draft.name||"").trim()
                onClicked:root.commit(false)
            }
        }
    }
    // Pool the small, collision-filtered label set. The region fill and
    // outline run in the same depth-tested pass as native scene bounds.
    property int labelCapacity: 0
    onLabelsChanged: {
        if (labels.length>labelCapacity)
            labelCapacity=Math.ceil(labels.length/8)*8
    }
    Repeater {
        model:root.labelCapacity
        delegate:Item {
            id:badge
            required property int index
            readonly property var item:root.labels[index] || ({})
            readonly property bool spawn:item.kind==="spawn"
            readonly property color ink:root.inks[root.ix(item.kind)]
            visible:index<root.labels.length
            x:item.x || 0
            y:item.y || 0
            Rectangle {
                visible:badge.spawn
                width:2;height:18;x:-1;y:0
                color:badge.ink
            }
            Rectangle {
                visible:badge.spawn || badge.item.kind==="note"
                width:badge.spawn?27:15;height:width;radius:width/2
                x:-width/2;y:-width/2
                color:"#183040";border.width:2;border.color:badge.ink
                Text {
                    visible:badge.spawn
                    anchors.centerIn:parent
                    text:"▲";font.pixelSize:16
                    color:badge.ink
                    rotation:badge.spawn && root.camera ?
                        badge.item.yaw+Math.atan2(root.camera.front.x,-root.camera.front.z)*180/Math.PI+180 : 0
                }
            }
            Rectangle {
                visible:!!badge.item.name
                x:badge.item.left?-14-width:14
                y:badge.item.tagY || 0
                width:Math.min(152,caption.implicitWidth)+12;height:22
                color:"#d70c161e";radius:2
                Text {
                    id:caption
                    x:6;width:parent.width-12;anchors.verticalCenter:parent.verticalCenter
                    text:badge.item.name || ""
                    textFormat:Text.PlainText
                    font.pixelSize:12;color:badge.ink
                    elide:Text.ElideRight
                }
            }
        }
    }
    Repeater{
        model:root.handles.length
        delegate:Rectangle{
            required property int index
            readonly property var modelData:root.handles[index] || ({index:-1,x:0,y:0})
            objectName:"markerVertex_"+modelData.index
            x:modelData.x-width/2;y:modelData.y-height/2
            readonly property bool finish:modelData.index===0 && root.canClose
            width:finish?24:12;height:width;radius:width/2
            z:finish?1:0
            color:finish?(root.closeHovered?border.color:"#183040"):(root.vertex===modelData.index?"#ffffff":"#273b47")
            border.color:root.inks[root.ix(root.draft.kind)];border.width:2
            WorkbenchGlyph{
                objectName:parent.finish?"markerCloseIcon":""
                visible:parent.finish;anchors.centerIn:parent
                kind:"check";ink:root.closeHovered?"#183040":parent.border.color
                Accessible.name:qsTr("闭合")
                ToolTip.visible:visible && root.closeHovered
                ToolTip.text:qsTr("闭合")
                ToolTip.delay:300
            }
        }
    }
    Repeater{
        model:root.inserts.length
        delegate:Rectangle{
            required property int index
            readonly property var modelData:root.inserts[index] || ({index:-1,x:0,y:0})
            objectName:"markerInsert_"+modelData.index
            x:modelData.x-width/2;y:modelData.y-height/2
            width:16;height:16;radius:4;color:"#273b47"
            border.color:root.inks[root.ix(root.draft.kind)]
            WorkbenchGlyph{kind:"partitionAdd";anchors.centerIn:parent;width:16;height:16}
        }
    }
    MouseArea{
        id:mouse
        objectName:"markerMouse"
        anchors.fill:parent;preventStealing:true;hoverEnabled:true
        acceptedButtons:Qt.LeftButton
        property int dragIndex:-1
        property bool tracking:false
        property point start
        property var original:null
        property bool wasModified:false
        cursorShape:root.closeHovered?Qt.PointingHandCursor:root.drawing?Qt.CrossCursor:
                    dragIndex>=0?Qt.ClosedHandCursor:Qt.ArrowCursor
        function near(list,e){
            let hit=null,limit=10
            for(const p of list){
                const d=Math.hypot(p.x-e.x,p.y-e.y)
                if(d<limit){hit=p;limit=d}
            }
            return hit
        }
        onPressed:e=>{
            if(root.view.handlesNavigation(e.buttons,e.modifiers)){e.accepted=false;return}
            if(root.busy)return
            root.view.forceActiveFocus()
            root.message=""
            start=Qt.point(e.x,e.y);tracking=false
            const h=near(root.handles,e)
            if(root.drawing){
                const first=root.firstHandle
                if(first && Math.hypot(first.x-e.x,first.y-e.y)<=13){root.commit(false);return}
                tracking=true
                return
            }
            original=root.draft;wasModified=root.modified
            if(h){
                dragIndex=h.index;root.vertex=h.index;return
            }
            const add=near(root.inserts,e)
            if(add){
                root.insertPoint(add.index,add.point)
                dragIndex=root.vertex
                return
            }
            const m=root.hitMarker(e.x,e.y)
            if(m && !root.modified){
                root.choose(m)
                if(m.points.length===1){
                    dragIndex=0
                    original=root.draft
                }
            }else if(!root.modified)root.clear()
            else root.message=qsTr("请先应用或取消正在编辑的标记")
        }
        onPositionChanged:e=>{
            if(root.drawing){root.paint();return}
            if(!pressed || dragIndex<0)return
            if(Math.hypot(e.x-start.x,e.y-start.y)<3 && !tracking)return
            tracking=true
            root.movePoint(dragIndex,root.readPoint(e.x,e.y,root.draft.kind!=="spawn"))
        }
        onReleased:e=>{
            if(root.drawing && tracking){
                tracking=false
                const p=root.readPoint(e.x,e.y,true)
                const rect=root.points.length===1 && Math.hypot(e.x-start.x,e.y-start.y)>5
                root.addPoint(p)
                if(rect && root.drawing && root.points.length===2)root.commit(false)
            }else if(dragIndex>=0 && root.editing){
                dragIndex=-1
                if(root.modified && !wasModified)root.commit(false)
            }
            tracking=false;root.paint()
        }
        onCanceled:{
            if(dragIndex>=0 && original){root.draft=original;root.modified=wasModified;root.vertex=0}
            dragIndex=-1;tracking=false;root.paint()
        }
        onExited:if(root.drawing)root.paint()
        onWheel:e=>e.accepted=false
    }
    Label{
        anchors.bottom:parent.bottom;anchors.left:parent.left;anchors.margins:12;padding:7
        width:Math.min(implicitWidth,Math.max(1,root.width-24));wrapMode:Text.Wrap
        background:Rectangle{color:"#dc14181d";radius:4}
        color:root.message?Theme.warning:Theme.text
        text:root.message || (root.drawing ? root.draft.kind==="fill"?qsTr("单击矩形对角点"):
                    root.points.length===1?qsTr("单击添加顶点，或按住左键拖出矩形"):qsTr("单击添加顶点，点击起点闭合"):
                    root.editing?qsTr("单击选中标记，拖动顶点调整范围"):qsTr("从左侧拖入标记"))
    }
}
