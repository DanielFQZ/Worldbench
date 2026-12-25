import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

Canvas {
    id: pad
    required property var host
    required property var item
    readonly property string kind: item?.type||""
    readonly property bool shapes: kind==="shapes"
    readonly property bool remap: kind==="point_curve"
    visible: host.terrainMode && (shapes || remap || kind==="linear_gradient")
    clip:true
    property int selected: 0
    readonly property var defaults: host.spec(kind).parameters
    readonly property var figures: !visible?[]:shapes?(item.parameters.shapes||defaults.shapes):
        [{kind:2,points:item.parameters.points||defaults.points}]
    property var draft: null
    readonly property var list: draft||figures
    readonly property int current: Math.min(selected,list.length-1)
    readonly property var figure: list[current]||{}
    readonly property var names:[qsTr("多边形"),qsTr("闭合样条"),qsTr("开放路径"),qsTr("圆"),qsTr("矩形")]
    property string identity: item?.id||""
    onIdentityChanged:{selected=0;draft=null}
    onListChanged:requestPaint()
    onCurrentChanged:requestPaint()
    onVisibleChanged:if(visible)requestPaint()
    function copy(){return JSON.parse(JSON.stringify(list))}
    function save(a) {
        if(!visible)return
        if(shapes && (a.length>32 || a.reduce((n,s)=>n+s.points.length,0)>256)) {
            host.message=qsTr("每个节点最多 32 个形状，共 256 个控制点")
            return
        }
        host.patchParam(item.id,shapes?"shapes":"points",shapes?a:a[0].points)
    }
    function set(key,value) {
        if(current<0)return
        const a=copy()
        a[current][key]=value
        save(a)
    }
    function add(t) {
        const a=copy()
        a.push({kind:t,points:t>=3?[[.29,.29],[.71,.71]]:t===2?[[.15,.4],[.5,.65],[.85,.45]]:
                [[.22,.35],[.44,.2],[.78,.41],[.58,.75],[.23,.66]],
                height:.85,inside:.025,outside:.015,opacity:1,operation:0,group:0,width:.04})
        save(a)
        selected=Math.min(a.length-1,figures.length-1)
    }
    function duplicate() {
        const a=copy()
        const s=JSON.parse(JSON.stringify(a[current]))
        s.group=0
        s.points=s.points.map(p=>[unit(p[0]+.045),unit(p[1]+.045)])
        a.push(s)
        save(a)
        selected=Math.min(a.length-1,figures.length-1)
    }
    function remove() {
        if(list.length<=1)return
        const a=copy()
        a.splice(current,1)
        selected=0
        save(a)
    }
    function unit(v){return Math.max(0,Math.min(1,v))}
    function transformGroup(a,dx,dz,scale,angle) {
        const g=a[current].group||0
        const members=a.filter((s,i)=>i===current || (g>0&&s.group===g))
        const pts=members.reduce((v,s)=>v.concat(s.points),[])
        const mean=(arr,axis)=>arr.reduce((v,p)=>v+p[axis],0)/arr.length
        const cx=mean(pts,0),cz=mean(pts,1),theta=angle*Math.PI/180
        const c=Math.cos(theta),s=Math.sin(theta)
        function map(x,z) {
            x-=cx;z-=cz
            return [cx+dx+scale*(x*c-z*s),cz+dz+scale*(z*c+x*s)]
        }
        for(let f of members) {
            if(f.kind>=3) {
                const x=mean(f.points,0),z=mean(f.points,1),m=map(x,z)
                f.points=f.points.map(p=>[unit(m[0]+scale*(p[0]-x)),unit(m[1]+scale*(p[1]-z))])
                if(f.kind===4)f.angle=(f.angle||0)+angle
            } else f.points=f.points.map(p=>map(p[0],p[1]).map(unit))
        }
        return a
    }
    function adjust(scale,degrees){save(transformGroup(copy(),0,0,scale,degrees))}
    onPaint:{
        const ctx=getContext("2d")
        ctx.reset()
        if(!visible)return
        if(remap) {
            ctx.fillStyle="#ae12202a";ctx.fillRect(0,0,width,height)
            ctx.strokeStyle="#46545e";ctx.lineWidth=1
            ctx.beginPath()
            for(let i=1;i<4;i++){
                ctx.moveTo(i*width/4,0);ctx.lineTo(i*width/4,height)
                ctx.moveTo(0,i*height/4);ctx.lineTo(width,i*height/4)
            }
            ctx.stroke()
        }
        for(let i=0;i<list.length;++i) {
            const f=list[i],p=f.points.map(q=>[q[0]*width,(remap?1-q[1]:q[1])*height])
            const n=p.length
            if(n<2)continue
            ctx.strokeStyle=i===current?"#55d2ff":"#a8b8bf"
            ctx.lineWidth=i===current?1.8:1
            ctx.beginPath()
            if(f.kind===3)ctx.arc((p[0][0]+p[1][0])/2,(p[0][1]+p[1][1])/2,
                Math.max(Math.abs(p[0][0]-p[1][0]),Math.abs(p[0][1]-p[1][1]))/2,0,2*Math.PI)
            else if(f.kind===4) {
                ctx.save()
                ctx.translate((p[0][0]+p[1][0])/2,(p[0][1]+p[1][1])/2)
                ctx.rotate((f.angle||0)*Math.PI/180)
                const w=p[1][0]-p[0][0],h=p[1][1]-p[0][1]
                ctx.rect(-w/2,-h/2,w,h)
                ctx.restore()
            } else {
                ctx.moveTo(p[0][0],p[0][1])
                for(let j=0;j<n-(f.kind===1?0:1);++j) {
                    const a=p[(j+n-1)%n],b=p[j],c=p[(j+1)%n],d=p[(j+2)%n]
                    if(f.kind===1)ctx.bezierCurveTo(b[0]+(c[0]-a[0])/6,b[1]+(c[1]-a[1])/6,
                        c[0]-(d[0]-b[0])/6,c[1]-(d[1]-b[1])/6,c[0],c[1])
                    else if(remap&&(item.parameters.interpolation??1))
                        ctx.bezierCurveTo((2*b[0]+c[0])/3,b[1],(2*c[0]+b[0])/3,c[1],c[0],c[1])
                    else ctx.lineTo(c[0],c[1])
                }
                if(f.kind===0)ctx.closePath()
            }
            ctx.stroke()
            if(i===current)for(let q of p){
                ctx.beginPath();ctx.arc(q[0],q[1],3.7,0,2*Math.PI)
                ctx.fillStyle="white";ctx.fill();ctx.stroke()
            }
        }
    }
    MouseArea {
        anchors.fill:parent
        objectName:"terrainHandlePad"
        preventStealing:true
        acceptedButtons:Qt.LeftButton|Qt.RightButton|Qt.MiddleButton
        property int handle:-1
        property var origin:null
        function point(m){return [pad.unit(m.x/width),pad.unit(pad.remap?1-m.y/height:m.y/height)]}
        onPressed:m=>{
            handle=-1
            if(pad.current<0)return
            const a=pad.copy(),f=a[pad.current],pts=f.points,p=point(m)
            const i=pts.findIndex(q=>Math.hypot(q[0]-p[0],q[1]-p[1])*width<9)
            if(m.button===Qt.RightButton) {
                if(i>=0 && f.kind<3 && pts.length>(f.kind<2?3:2)) {pts.splice(i,1);pad.save(a)}
                return
            }
            if(pad.shapes && (m.button===Qt.MiddleButton || m.modifiers&Qt.ShiftModifier)) {
                origin=p;handle=-2
            } else if(i>=0)handle=i
            else if(f.kind<3&&pad.kind!=="linear_gradient"&&pts.length<64) {
                if(pad.remap) {
                    if(pts.some(q=>Math.abs(q[0]-p[0])<.003))return
                    pts.push(p);pts.sort((a,b)=>a[0]-b[0]);handle=pts.indexOf(p)
                } else {
                    let best=Infinity,at=pts.length
                    for(let j=0;j<pts.length-(f.kind===2?1:0);++j){
                        const b=pts[j],c=pts[(j+1)%pts.length],dx=c[0]-b[0],dz=c[1]-b[1]
                        const t=pad.unit(((p[0]-b[0])*dx+(p[1]-b[1])*dz)/Math.max(1e-10,dx*dx+dz*dz))
                        const d=Math.hypot(p[0]-b[0]-dx*t,p[1]-b[1]-dz*t)
                        if(d<best){best=d;at=j+1}
                    }
                    pts.splice(at,0,p);handle=at
                }
            }
            if(handle!==-1)pad.draft=a
        }
        onPositionChanged:m=>{
            if(!pad.draft||handle===-1)return
            const p=point(m)
            if(handle===-2) {
                pad.draft=pad.transformGroup(JSON.parse(JSON.stringify(pad.figures)),p[0]-origin[0],p[1]-origin[1],1,0)
                return
            }
            const a=pad.copy(),pts=a[pad.current].points
            if(pad.remap)p[0]=Math.max(handle?pts[handle-1][0]+.001:0,
                Math.min(handle+1<pts.length?pts[handle+1][0]-.001:1,p[0]))
            pts[handle]=p;pad.draft=a
        }
        onReleased:{
            const next=pad.draft
            pad.draft=null;handle=-1
            if(next)pad.save(next)
        }
        onCanceled:{pad.draft=null;handle=-1}
    }
}
