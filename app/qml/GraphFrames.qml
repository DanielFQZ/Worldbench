import QtQuick
import "Theme.js" as Theme

Item {
    id: frameModel
    required property var board
    readonly property var host: board.host
    property var frames: []
    property string selected: ""
    readonly property var active: frames.find(f=>f.id===selected) || null
    readonly property var activeMembers: new Set(active?.members || [])
    readonly property var palette: ["#64b794","#7ba8e7","#df887c","#c899e4","#dfb461","#66bdc7"]
    property point shift: Qt.point(0,0)
    readonly property bool moving: board.mode==="frameMove"
    readonly property bool sizing: board.mode==="frameSize"
    readonly property string receiving: {
        if(board.mode!=="move" || !board.picked.length)return ""
        const target=at(board.world(board.cursor))
        return target ? target.id : ""
    }
    function reload(reset) {
        if(reset)selected=""
        frames=host.graphId ? editor.graphFrames(host.graphId,host.terrainMode) : []
        if(!frames.some(f=>f.id===selected))selected=""
    }
    function at(q) {
        let best=null
        for(const f of frames) {
            if(q.x<f.x || q.x>f.x+f.width || q.y<f.y || q.y>f.y+f.height)continue
            if(f.id===selected)return f
            if(!best || f.width*f.height<=best.width*best.height)best=f
        }
        return best
    }
    function write(next,positions) {
        if(!editor.setGraphFrames(host.graphId,host.terrainMode,next,positions||[])){
            host.message=qsTr("无法保存节点组，请检查大小和数量")
            return false
        }
        reload(false)
        host.message=qsTr("已调整布局 · Ctrl+Z 撤销")
        return true
    }
    function bounds(ids) {
        let x=Infinity, y=Infinity, right=-Infinity, bottom=-Infinity
        for(const id of ids){
            const n=board.table[id]
            if(!n)continue
            x=Math.min(x,n.x)
            y=Math.min(y,n.y)
            right=Math.max(right,n.x+Math.max(232,n.width))
            bottom=Math.max(bottom,n.y+Math.max(116,72+26*(n.inputs.length-1),n.portHeight))
        }
        return isFinite(x)?{x:x-32,y:y-152,width:right-x+64,height:bottom-y+184}:null
    }
    function create(point) {
        if(board.mode || !host.graph.id || !board.enabled)return
        const ids=point ? [] : board.picked.slice()
        const area=bounds(ids)
        const q=board.world(point||Qt.point(board.width/2,board.height/2))
        const rect=area||{x:Math.round(q.x-232),y:Math.round(q.y-38),width:464,height:300}
        const id="frame-"+board.newId()
        const entry=Object.assign(rect,{id:id,title:qsTr("节点组 %1").arg(frames.length+1),
            text:"",color:frames.length%palette.length,members:ids})
        const members=new Set(ids)
        const next=ids.length ? frames.map(f=>Object.assign({},f,{members:f.members.filter(n=>!members.has(n))})) : frames.slice()
        next.push(entry)
        if(write(next)){
            board.choose([])
            selected=id
            board.forceActiveFocus()
            if(area)board.frame(true)
        }
    }
    function patch(id,change) {
        if(!frames.some(f=>f.id===id))return
        const next=frames.map(f=>f.id===id ? Object.assign({},f,change) : f)
        if(JSON.stringify(next)!==JSON.stringify(frames))write(next)
    }
    function remove() {
        if(active && write(frames.filter(f=>f.id!==selected)))selected=""
    }
    function moveNodes(positions,ids) {
        // Move the entire selection to the drop target as one layout edit.
        const target=receiving, movingIds=new Set(ids)
        const next=frames.map(f=>{
            const keep=f.members.filter(n=>!movingIds.has(n))
            if(f.id!==target)return Object.assign({},f,{members:keep})
            const added=positions.map(p=>{
                const r=board.table[p.id]
                return {x:p.x,y:p.y,right:p.x+Math.max(r.width,232),bottom:p.y+Math.max(116,72+26*(r.inputs.length-1),r.portHeight)}
            })
            const x=Math.min(f.x,...added.map(p=>p.x-22))
            const y=Math.min(f.y,...added.map(p=>p.y-152))
            const right=Math.max(f.x+f.width,...added.map(p=>p.right+22))
            const bottom=Math.max(f.y+f.height,...added.map(p=>p.bottom+28))
            return Object.assign({},f,{x:x,y:y,width:right-x,height:bottom-y,members:keep.concat(ids)})
        })
        return write(next,positions)
    }
    function takeSelection(f) {
        const ids=board.picked.slice()
        if(!ids.length)return
        const chosen=new Set(ids)
        const members=f.members.filter(n=>!chosen.has(n)).concat(ids)
        const area=bounds(members)
        if(!area)return
        const next=frames.map(other=>other.id===f.id ? Object.assign({},f,area,{members:members}) :
            Object.assign({},other,{members:other.members.filter(n=>!chosen.has(n))}))
        if(write(next)){board.choose([]);selected=f.id}
    }
    function press(m) {
        const q=board.world(board.start), f=at(q)
        if(!f)return false
        const size=Math.max(14,14/board.zoom)
        const corner=f.id===selected && q.x>=f.x+f.width-size && q.y>=f.y+f.height-size
        if(!corner && q.y>f.y+Theme.graphHeaderHeight(board.zoom))return false
        if((m.modifiers & Qt.ControlModifier) && board.picked.length){takeSelection(f);return true}
        board.choose([])
        selected=f.id
        shift=Qt.point(0,0)
        board.mode=corner?"frameSize":"frameMove"
        return true
    }
    function move(dx,dy,grid) {
        if(!active)return
        let x=Math.round(dx/board.zoom/grid)*grid, y=Math.round(dy/board.zoom/grid)*grid
        if(sizing) {
            let w=240,h=160
            for(const id of active.members){
                const r=board.table[id]
                if(!r)continue
                w=Math.max(w,r.x+Math.max(232,r.width)+20-active.x)
                h=Math.max(h,r.y+Math.max(116,72+26*(r.inputs.length-1),r.portHeight)+24-active.y)
            }
            x=Math.max(x,w-active.width)
            y=Math.max(y,h-active.height)
        }
        shift=Qt.point(x,y)
    }
    function release() {
        if(!active || (!shift.x && !shift.y))return
        const f=active
        if(sizing){
            patch(f.id,{width:f.width+shift.x,height:f.height+shift.y})
            return
        }
        const positions=[]
        for(const id of f.members){
            const r=board.table[id]
            if(r)positions.push({id:id,x:r.x+shift.x,y:r.y+shift.y})
        }
        const next=frames.map(o=>o.id===f.id ? Object.assign({},f,{x:f.x+shift.x,y:f.y+shift.y}) : o)
        board.mode=""
        if(write(next,positions))host.refresh()
    }
    Repeater {
        model: frameModel.frames
        GraphGroupFrame {
            required property var modelData
            objectName: "groupFrame_"+modelData.id
            selected: frameModel.selected===modelData.id
            receiving: frameModel.receiving===modelData.id
            z: selected ? 1 : 0
            zoom: frameModel.board.zoom
            accent: frameModel.palette[modelData.color]
            title: modelData.title
            description: modelData.text
            x: modelData.x+(selected && frameModel.moving ? frameModel.shift.x : 0)
            y: modelData.y+(selected && frameModel.moving ? frameModel.shift.y : 0)
            width: modelData.width+(selected && frameModel.sizing ? frameModel.shift.x : 0)
            height: modelData.height+(selected && frameModel.sizing ? frameModel.shift.y : 0)
        }
    }
}
