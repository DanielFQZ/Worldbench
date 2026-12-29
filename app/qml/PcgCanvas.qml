import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import "Theme.js" as Theme
import "GraphPorts.js" as GraphPorts

Rectangle {
    id: board
    readonly property alias frameLayer: frameLayerItem
    objectName: "pcgCanvas"
    required property var host
    readonly property var graph: host.graph
    readonly property var nodes: graph.nodes || []
    readonly property var links: graph.connections || []
    readonly property int minCardWidth: 202
    readonly property int cardPadding: 12
    readonly property int snapRadius: 32
    // The saved footprint never changes. Pins, rendering and hit testing use
    // the same inset within it, including when dragging from the add menu.
    readonly property bool compact: zoom < Theme.graphCardZoom
    readonly property bool overview: zoom < Theme.graphLabelZoom
    readonly property real captionHeight: Theme.graphCaptionHeight * Theme.graphCaptionScale(zoom) / zoom
    function blockInset(row) { return compact ? row.compactInset : 0 }
    readonly property int pinY: compact ? 18 : 53
    function blockHeight(r) { return compact ? r.portHeight - 36 : r.portHeight }
    readonly property int rowStep: 26
    readonly property int maxPullX: 30
    FontMetrics { id: labelMetrics }
    FontMetrics { id: titleMetrics; font.bold: true }
    readonly property var inputNames: ({grassColor:qsTr("草地颜色"),screeColor:qsTr("碎石颜色"),rockColor:qsTr("岩石颜色"),wear:qsTr("冲刷蒙版"),talus:qsTr("碎石覆盖"),structure:qsTr("结构保护"),phase:qsTr("相位"),reference:qsTr("参考图"),color:qsTr("颜色"),green:qsTr("绿色"),blue:qsTr("蓝色"),u:"U",v:"V",bx:qsTr("B 横移"),bz:qsTr("B 纵移"),roughness:qsTr("粗糙度"),width:qsTr("宽度"),density:qsTr("密度"),bias:qsTr("偏置"),gain:qsTr("增益"),offset:qsTr("偏移"),period:qsTr("周期"),supply:qsTr("降雪供给"),domain:qsTr("模拟范围"),sun:qsTr("日照"),a:"A",b:"B",t:qsTr("权重"),mask:qsTr("遮罩"),guide:qsTr("引导图"),dx:qsTr("X 位移"),dz:qsTr("Z 位移"),sample:qsTr("采样图"),angle:qsTr("角度"),amount:qsTr("强度"),noise:qsTr("噪声"),hardness:qsTr("硬度"),deposit:qsTr("堆积"),rain:qsTr("降雨"),preserve:qsTr("保留区"),water:qsTr("水域"),sources:qsTr("源头"),distance:qsTr("岸距"),c:"C",d:"D",value:host.terrainMode?qsTr("高度"):qsTr("数值")})
    // Measure the same single-line labels for live nodes and menu placement.
    function cardLayout(n) {
        const spec = host.nodeSpec(n), output = !n.type.startsWith("output_")
        const macro = n.type === "macro" ? host.macroTools.display(n.parameters.definition) : null
        const named=["named_mask","output_named_mask"].includes(n.type)
        const title = host.singleLine(named ? spec.name+" · "+(n.parameters.maskName||"") : spec.name)
        const inlet = n.type==="layers" ? qsTr("基础颜色") : n.type==="output_albedo" ? qsTr("地表底色") :
                      n.type.endsWith("_weight") ? qsTr("权重") :
                      n.type.endsWith("_mask") ? qsTr("蒙版") : ""
        const labels = spec.inputs.map((key,i) => host.singleLine(macro?.inputs[i]?.label || spec.labels?.[key] ||
            (key==="value" && inlet) || (n.type==="layers" && key==="b" && qsTr("图层颜色")) || inputNames[key] || key))
        const summary = n.type === "constant" ? String(n.parameters.value ?? 1) :
                        n.type === "parameter" ? host.singleLine(n.parameters.name || "") : ""
        const ports = spec.outputs || ["value"]
        const names = spec.outputLabels || spec.choices?.field || []
        const field = n.parameters?.field ?? spec.parameters?.field ?? 0
        const outputs = output ? GraphPorts.visible(ports, n.type==="snow_world_v1" || n.type==="quick_texture" || picked.includes(n.id),
                                    links.filter(c=>c.fromNode===n.id).map(c=>c.fromPort)) : []
        const outputLabels = outputs.map(port => host.singleLine(
            names[port==="value" ? field : ports.indexOf(port)] || (port==="value" ? qsTr("数值") : port)))
        const outLabel = outputLabels[0] || ""
        const outWidth = output ? Math.max(...outputLabels.map(s=>labelMetrics.advanceWidth(s))) + 8 : 0
        let content = labelMetrics.advanceWidth(summary) + outWidth
        for (let i=0; i<labels.length; ++i)
            content = Math.max(content,labelMetrics.advanceWidth(labels[i]) + (i<outputs.length ? outWidth : 0))
        // Cap even user-defined macro labels inside the original 256-unit column pitch.
        const width = Math.min(232, Math.ceil(Math.max(minCardWidth, titleMetrics.advanceWidth(title)+64, content+2*cardPadding+2)))
        return {width:width, title:title, labels:labels, inputs:spec.inputs, output:output,
                compactInset:blockPreview.insetForInputs(Math.max(spec.inputs.length,outputs.length)),
                outLabel:outLabel, outputs:outputs, outputLabels:outputLabels, summary:summary,
                portHeight:blockPreview.fullHeight(spec.inputs.length, outputs.length)}
    }
    property real zoom: 1
    property point pan: Qt.point(0, 0)
    property real lastWidth: 0
    property real lastHeight: 0
    property bool awaitingLayout: true
    // The terrain workspace can finish loading the graph after the editor
    // becomes visible. Wait for the first actual graph and a layout pass.
    Timer {
        id: initialFit
        interval: 32
        running: board.awaitingLayout && board.visible && !!board.graph.id && board.width>0 && board.height>0
        onTriggered: {
            board.awaitingLayout=false
            board.frame(false)
        }
    }
    onWidthChanged: if (width>0) {
        if(lastWidth>0) pan=Qt.point(pan.x+(width-lastWidth)/2,pan.y)
        lastWidth=width
    }
    onHeightChanged: if (height>0) {
        if(lastHeight>0) pan=Qt.point(pan.x,pan.y+(height-lastHeight)/2)
        lastHeight=height
    }
    property point cursor: Qt.point(0, 0)
    property point start: Qt.point(0, 0)
    property point oldPan
    property bool panned: false
    property point delta: Qt.point(0, 0)
    property string mode: ""
    property var group: []
    property var beforeBox: []
    property var sourcePin: null
    property var over: null
    property var reroute: null
    property var disconnectOnDrop: null
    property int hoveredWire: -1
    property var clipboard: null
    property int serial: 0
    property bool snapping: true
    readonly property var picked: host.selected && !group.includes(host.selected) ? [host.selected] : group
    readonly property var pickedSet: new Set(picked)
    readonly property var table: {
        const rows = Object.create(null)
        for (let i = 0; i < nodes.length; ++i) {
            const n = nodes[i], p = n.parameters
            const x=p.uiX ?? (48 + 256 * (i % 4)), y=p.uiY ?? (64 + 160 * Math.floor(i / 4))
            rows[n.id] = Object.assign(cardLayout(n), {id:n.id, x:x, y:y})
        }
        return rows
    }
    function lifted(c) {
        return !!reroute && c.toNode === reroute.toNode && c.toPort === reroute.toPort
    }
    readonly property var occupied: {
        const pins = Object.create(null)
        for (const c of links) {
            if (!lifted(c)) pins[c.toNode + ":" + c.toPort] = c
            pins[socket(c.fromNode,true,c.fromPort).key] = c
        }
        return pins
    }
    // All inputs of a card have the same cycle constraint. Walk the graph once
    // per drag, upstream from an output or downstream from an input.
    readonly property var blocked: {
        const ids = new Set()
        if (!sourcePin) return ids
        const neighbors = Object.create(null)
        for (const c of links) {
            if (lifted(c)) continue
            const id = sourcePin.output ? c.toNode : c.fromNode
            if (!neighbors[id]) neighbors[id] = []
            neighbors[id].push(sourcePin.output ? c.fromNode : c.toNode)
        }
        const queue = [sourcePin.id]
        while (queue.length) {
            const id = queue.pop()
            if (ids.has(id)) continue
            ids.add(id)
            for (const next of neighbors[id] || []) queue.push(next)
        }
        return ids
    }
    readonly property bool snapped: compatible(over)
    readonly property point pull: {
        if (!snapped) return Qt.point(0,0)
        const p = anchor(over), q = world(cursor)
        // Keep the enlarged dot clear of the fixed label and adjacent rows.
        const inward = cardPadding - 9
        const dx = Math.max(over.output ? -inward : -maxPullX,
                            Math.min(over.output ? maxPullX : inward,(q.x-p.x)*.3))
        return Qt.point(dx,
                        Math.max(-6,Math.min(6,(q.y-p.y)*.3)))
    }
    clip: true
    color: "#1b1c1e"
    function groupColor(kind) {
        return ({"生成":"#75b8d1","塑形":"#9caeeb","侵蚀":"#dca268","选区":"#bb99de",
            "合成":"#df92a1","输出":"#80c3a1","输入":"#82aee6","空间":"#78c4cd",
            "地形":"#8bc19c","噪声":"#e6ac78","运算":"#df92a1","宏":"#efbd75"})[kind] || "#74bfca"
    }
    function tone(type) { return groupColor(host.categoryOf(type)) }
    function world(p) { return Qt.point((p.x-pan.x)/zoom, (p.y-pan.y)/zoom) }
    function position(id) {
        const row = table[id]
        if (!row) return Qt.point(0,0)
        if(frameLayerItem?.moving && frameLayerItem.activeMembers.has(id))
            return Qt.point(row.x+frameLayerItem.shift.x,row.y+frameLayerItem.shift.y)
        const moving = mode === "move" && pickedSet.has(id)
        return Qt.point(row.x + (moving ? delta.x : 0), row.y + (moving ? delta.y : 0))
    }
    function pin(id, output, index) {
        const p = position(id), row = table[id], inset = blockInset(row)
        return Qt.point(p.x + (output ? row.width-inset : inset), p.y + pinY + index * rowStep)
    }
    function socket(id, output, port) {
        return {id:id, output:output, port:port, key:id+":"+(output ? (port==="value" ? "out" : "out:"+port) : port)}
    }
    function anchor(s) {
        if (!s || !table[s.id]) return Qt.point(0,0)
        return pin(s.id, s.output, s.output ? Math.max(0,table[s.id].outputs.indexOf(s.port)) : table[s.id].inputs.indexOf(s.port))
    }
    function endOf(s) {
        const p = anchor(s)
        return snapped && s && s.key === over.key ? Qt.point(p.x+pull.x,p.y+pull.y) : p
    }
    function hit(p) {
        const q = world(p), margin = Math.min(18, Math.max(10, 11/zoom))
        for (let layer = 1; layer >= 0; --layer) {
            for (let i = nodes.length-1; i >= 0; --i) {
                const row = table[nodes[i].id]
                if (Number(pickedSet.has(row.id)) !== layer) continue
                const x = q.x - row.x, y = q.y - row.y
                if (x < -margin || x > row.width+margin || y < 0 || (!compact && y > row.portHeight)) continue
                if (compact && y > blockHeight(row)) {
                    if (!overview && x >= 0 && x <= row.width && y <= blockHeight(row)+captionHeight)
                        return {id:row.id}
                    continue
                }
                const inset = blockInset(row)
                if (!overview && row.output && Math.abs(x-row.width+inset) <= margin) {
                    const j=Math.round((y-pinY)/rowStep)
                    if(j>=0 && j<row.outputs.length && Math.abs(y-pinY-j*rowStep)<=margin)
                        return {pin:socket(row.id,true,row.outputs[j]), id:row.id}
                }
                const k = Math.round((y-pinY)/rowStep)
                if (!overview && Math.abs(x-inset) <= margin && k >= 0 && k < row.inputs.length && Math.abs(y-pinY-k*rowStep) <= margin)
                    return {pin:socket(row.id,false,row.inputs[k]), id:row.id}
                if (x >= inset && x <= row.width-inset) return {id:row.id}
            }
        }
        return {}
    }
    function compatible(s) {
        if (!sourcePin || !s || sourcePin.output === s.output || blocked.has(s.id)) return false
        const from = sourcePin.output ? sourcePin : s, to = sourcePin.output ? s : sourcePin
        const src = nodes.find(n => n.id === from.id), dst = nodes.find(n => n.id === to.id)
        if (!host.terrainMode) {
            if (src?.type==="macro" || dst?.type==="macro") return true
            if (src?.type==="color_blocks") return dst?.type==="output_surface" && to.port==="t"
            const expects=(dst?.type==="color_layers" && ["a","b"].includes(to.port)) ||
                    (to.port==="value" && ["select_color","rgb_split","color_blocks"].includes(dst?.type))
            return expects===(host.spec(src?.type).valueType==="color")
        }
        if (dst?.type==="quick_texture" && src?.type!=="macro")
            return to.port.endsWith("Color")===colorPort(src,from.port)
        if (dst?.type==="output_water_depth") {
            const depth = src?.type==="river" ? 3 : src?.type==="waterways" ? 5 : -1
            return depth>0 && (from.port==="field"+depth || (from.port==="value" && src.parameters?.field===depth))
        }
        if (dst?.type==="output_named_mask" && src?.type!=="macro" && colorPort(src,from.port)) return false
        return src?.type !== "quick_texture" || textureLink(from.port,dst?.type,to.port)
    }
    function colorPort(n,port) {
        if (!n) return false
        const spec=host.spec(n.type), p=n.parameters||{}
        if (n.type==="palette" || n.type==="image_input") return (p.component??spec.parameters.component)===1
        if (["mix","switch","gamma","combine","multiply","subtract"].includes(n.type))
            return !!(p.rgb??spec.parameters.rgb)
        const k=port==="value" ? (p.field??spec.parameters.field??0) : spec.outputs?.indexOf(port)
        return spec.outputTypes?.[k]==="color"
    }
    function textureLink(port,type,inlet) {
        if (type==="quick_texture") return (port==="value")===!!inlet?.endsWith("Color")
        if (type === "output_albedo") return port === "value"
        if (type === "output_snow_depth" || type === "output_snow_cover") return false
        if (type?.startsWith("output_")) return port !== "value"
        return true
    }
    function nearbyCard(p) {
        // Only extend the hit area while wiring. The closest compatible card wins.
        const q = world(p)
        let best = (snapRadius/zoom)**2, id = ""
        for (const n of nodes) {
            const r = table[n.id]
            if (blocked.has(r.id) || !(sourcePin.output ? r.inputs.length : r.output)) continue
            const inset = blockInset(r)
            const dx = Math.max(0,r.x+inset-q.x,q.x-r.x-r.width+inset)
            if (dx*dx > best) continue
            const dy = Math.max(0,r.y-q.y,q.y-r.y-blockHeight(r))
            const distance = dx*dx+dy*dy
            if (distance <= best) { best = distance; id = r.id }
        }
        return id
    }
    function wireTarget(item) {
        if (item.pin || !item.id || blocked.has(item.id)) return item.pin || null
        const row = table[item.id]
        if (!sourcePin.output) {
            const index=Math.round((world(cursor).y-row.y-pinY)/rowStep)
            return row.output ? socket(row.id,true,row.outputs[index] || "value") : null
        }
        if (!row.inputs.length) return null

        // An explicit row can replace its connection. Elsewhere on the card,
        // prefer the nearest free input over replacing one by accident.
        const y = (world(cursor).y-row.y-pinY)/rowStep
        const index = Math.round(y)
        if (index >= 0 && index < row.inputs.length) return socket(row.id,false,row.inputs[index])
        const first = y < 0 ? 0 : row.inputs.length-1
        const step = y < 0 ? 1 : -1
        for (let i = first; i >= 0 && i < row.inputs.length; i += step) {
            const s = socket(row.id,false,row.inputs[i])
            if (!occupied[s.key]) return s
        }
        return socket(row.id,false,row.inputs[first])
    }
    function wireAt(p) {
        const q = world(p), radius = 6/zoom
        let best = radius*radius, index = -1
        for (let i = wires.count-1; i >= 0; --i) {
            const wire = wires.itemAt(i)
            if (!wire || !wire.visible) continue
            const distance = wire.distanceSquared(q,radius)
            if (distance < best) {
                best = distance
                index = i
            }
        }
        return index
    }
    function choose(ids, primary) {
        if(frameLayerItem)frameLayerItem.selected=""
        group = ids
        host.selected = primary || ids[ids.length-1] || ""
    }
    function cancel() {
        if (mode === "box") choose(beforeBox)
        if (mode === "pan") pan = oldPan
        mode = ""
        sourcePin = null
        over = null
        reroute = null
        disconnectOnDrop = null
        hoveredWire = -1
        delta = Qt.point(0,0)
    }
    function resetView() {
        cancel()
        menu.close()
        actions.close()
        choose([])
        clipboard = null
        frameLayerItem.reload(true)
        awaitingLayout=true
    }
    function frame(selection) {
        if (width<=0 || height<=0)return
        let left = Infinity, top = Infinity, right = -Infinity, bottom = -Infinity
        for (const n of nodes) {
            if (selection && (frameLayerItem.active || (picked.length && !pickedSet.has(n.id)))) continue
            const r = table[n.id]
            left = Math.min(left,r.x)
            top = Math.min(top,r.y)
            right = Math.max(right,r.x+r.width)
            bottom = Math.max(bottom,r.y+r.portHeight)
        }
        for(const f of frameLayerItem.frames) {
            if(selection && f.id!==frameLayerItem.selected)continue
            left=Math.min(left,f.x);top=Math.min(top,f.y)
            right=Math.max(right,f.x+f.width);bottom=Math.max(bottom,f.y+f.height)
        }
        if (!isFinite(left)) return
        over = null
        hoverId = ""
        hoveredWire = -1
        zoom = Math.max(.15, Math.min(selection ? 1.25 : 1, (width-96)/(right-left), (height-96)/(bottom-top)))
        pan = Qt.point(Math.round((width-(left+right)*zoom)/2), Math.round((height-(top+bottom)*zoom)/2))
    }
    function zoomAt(p,factor) {
        const anchor = world(p)
        zoom = Math.max(.15, Math.min(2.5, zoom*factor))
        pan = Qt.point(p.x-anchor.x*zoom,p.y-anchor.y*zoom)
    }
    function removeSelected() {
        if (!picked.length) return
        const g = host.clone()
        g.nodes = g.nodes.filter(n => !pickedSet.has(n.id))
        g.connections = g.connections.filter(c => !pickedSet.has(c.fromNode) && !pickedSet.has(c.toNode))
        if (host.save(g)) choose([])
    }
    function copy() {
        if (!picked.length) return false
        const g = host.clone()
        clipboard = {nodes:g.nodes.filter(n => pickedSet.has(n.id)),
                     links:g.connections.filter(c => pickedSet.has(c.fromNode) && pickedSet.has(c.toNode))}
        for (const n of clipboard.nodes) {
            n.parameters.uiX = table[n.id].x
            n.parameters.uiY = table[n.id].y
        }
        return true
    }
    function freeMaskName(g) {
        for (let i=1; i<=16; ++i) {
            const label = "Mask " + i
            if (!g.nodes.some(n => n.type==="output_named_mask" && n.parameters.maskName===label)) return label
        }
        return ""
    }
    function lowerLayer(id) {
        return links.find(c => c.toNode===id && c.toPort==="value")?.fromNode || ""
    }
    function upperLayer(id) {
        const consumers=links.filter(c=>c.fromNode===id && c.fromPort==="value")
        if (consumers.length!==1 || consumers[0].toPort!=="value") return ""
        const next=host.node(consumers[0].toNode)
        return next?.type==="layers" ? next.id : ""
    }
    function canLower(id) {
        const lower=lowerLayer(id)
        return host.node(lower)?.type==="layers" && upperLayer(lower)===id && !!lowerLayer(lower)
    }
    function moveLayer(id, direction) {
        const above=direction>0 ? upperLayer(id) : id
        if (!above || !canLower(above)) return
        const below=lowerLayer(above)
        const g=host.clone()
        // Side inputs travel with their layer. The lower result must feed only
        // the upper layer so exchanging them cannot silently affect a branch.
        for (const c of g.connections) {
            if (c.fromNode===above) c.fromNode=below
            else if (c.fromNode===below && c.toNode===above) {
                c.fromNode=above
                c.toNode=below
            } else if (c.toNode===below && c.toPort==="value") c.toNode=above
        }
        const low=g.nodes.find(n=>n.id===below), high=g.nodes.find(n=>n.id===above)
        for (const key of ["uiX","uiY"]) {
            const v=low.parameters[key]
            low.parameters[key]=high.parameters[key]
            high.parameters[key]=v
        }
        if (host.save(g)) choose([id])
    }
    function removeLayer(id) {
        if (host.node(id)?.type!=="layers") return
        const g=host.clone(), base=g.connections.find(c=>c.toNode===id && c.toPort==="value")
        g.nodes=g.nodes.filter(n=>n.id!==id)
        g.connections=g.connections.filter(c=>c.toNode!==id && (base || c.fromNode!==id))
        for (const c of g.connections) if (c.fromNode===id) {
            c.fromNode=base.fromNode
            c.fromPort=base.fromPort
        }
        if (host.save(g)) choose(base ? [base.fromNode] : [])
    }
    function addLayer(id) {
        const base=host.node(id)
        if (!base || !["quick_texture","layers","palette","output_albedo"].includes(base.type)) return
        const g=host.clone()
        const newKey=newId()
        const output=base.type==="output_albedo"
        const src=output ? g.connections.find(c=>c.toNode===id && c.toPort==="value")?.fromNode : id
        if (!src) return
        const pos=table[src]
        let x=pos.x+264,y=pos.y
        const clear=()=>nodes.every(n=>Math.abs(table[n.id].x-x)>=246 ||
            y>=table[n.id].y+table[n.id].portHeight+14 || y+174<=table[n.id].y)
        while (!clear()) y+=176
        const props=Object.assign({},host.spec("layers").parameters,{uiX:x,uiY:y})
        g.nodes.push({id:newKey,type:"layers",parameters:props})
        let port="value"
        for (const c of g.connections) {
            if (output ? c.toNode!==id : c.fromNode!==id || c.fromPort!=="value") continue
            port=c.fromPort
            c.fromNode=newKey
            c.fromPort="value"
        }
        g.connections.push({fromNode:src,fromPort:port,toNode:newKey,toPort:"value"})
        if (host.save(g)) choose([newKey])
    }
    function newId() { return "node-" + Date.now() + "-" + (++serial) }
    function paste(duplicate) {
        if (!clipboard || !clipboard.nodes.length) return
        const g = host.clone(), ids = [], rename = Object.create(null)
        const p = world(cursor), first = clipboard.nodes[0].parameters
        const dx = duplicate ? 32 : Math.round(p.x-first.uiX), dy = duplicate ? 32 : Math.round(p.y-first.uiY)
        for (const n of JSON.parse(JSON.stringify(clipboard.nodes))) {
            n.parameters.uiX += dx
            n.parameters.uiY += dy
            n.id = rename[n.id] = newId()
            ids.push(n.id)
            if (n.type==="output_named_mask") n.parameters.maskName=freeMaskName(g)
            g.nodes.push(n)
        }
        for (const c of clipboard.links)
            g.connections.push({fromNode:rename[c.fromNode], fromPort:c.fromPort, toNode:rename[c.toNode], toPort:c.toPort})
        if (host.save(g)) choose(ids)
    }
    function duplicate() {
        const saved = clipboard
        if (copy()) paste(true)
        clipboard = saved
    }
    function disconnectPin(s) {
        const g = host.clone()
        g.connections = g.connections.filter(c => s.output ? c.fromNode !== s.id || c.fromPort !== s.port : c.toNode !== s.id || c.toPort !== s.port)
        if (links.length !== g.connections.length) host.save(g)
    }
    function link(g,a,b,old) {
        const from = a.output ? a : b, to = a.output ? b : a
        if (old ? old.toNode === to.id && old.toPort === to.port : occupied[to.key]?.fromNode === from.id && occupied[to.key]?.fromPort === from.port)
            return false
        g.connections = g.connections.filter(c => !(c.toNode === to.id && c.toPort === to.port) &&
            !(old && c.toNode === old.toNode && c.toPort === old.toPort))
        g.connections.push({fromNode:from.id,fromPort:from.port,toNode:to.id,toPort:to.port})
        return true
    }
    property string category:""
    property string hoverId:""
    function showMenu(p,s,old,context,filter) {
        category=filter||""
        menu.where = world(p)
        menu.origin = s || null
        menu.previous = old || null
        if (context) {
            actions.popup(board,p.x,p.y)
            return
        }
        hoverId = ""
        search.text = ""
        menu.x = Math.max(0,Math.min(width-menu.width,p.x))
        menu.y = Math.max(0,Math.min(height-menu.height,p.y))
        menu.open()
    }
    function insertIsolation(g,id,x,y,spec) {
        let output=g.nodes.find(n=>n.type==="output_coverage")
        if (!output) {
            const gap = Math.max(256,cardLayout(spec).width+48)
            output={id:newId(),type:"output_coverage",parameters:{uiX:x+gap,uiY:y}}
            g.nodes.push(output)
        }
        const previous=g.connections.find(c=>c.toNode===output.id && c.toPort==="value")
        if (previous) { previous.toNode=id;previous.toPort=spec.inputs[0] }
        link(g,socket(id,true,"value"),socket(output.id,false,"value"),null)
    }
    function add(spec,drop) {
        if (!spec) return
        const g = host.clone(), id = newId(), origin = menu.origin
        const layout = cardLayout(spec), inset = blockInset(layout)
        let x = menu.where.x-inset, y = menu.where.y
        if (origin) {
            if (!origin.output) x -= layout.width-2*inset
            y -= pinY
            let port = origin.output ? spec.inputs[0] : "value"
            if (host.terrainMode) {
                const other = nodes.find(n => n.id === origin.id)?.type
                if (origin.output && spec.type==="quick_texture" && colorPort(host.node(origin.id),origin.port))
                    port="grassColor"
                if (origin.output && other==="quick_texture" && !textureLink(origin.port,spec.type,port)) return
                if (!origin.output && spec.type === "quick_texture") {
                    const weights = {output_wetness:"field5",output_grass_weight:"field1",output_scree_weight:"field2",output_rock_weight:"field3"}
                    port = weights[other] || (other==="output_named_mask" ? "field4" : "value")
                    if (!textureLink(port,other,origin.port)) return
                }
            }
            link(g,origin,socket(id,!origin.output,port),menu.previous)
        }
        if (drop) {
            x=drop.x
            y=drop.y
        }
        if (!origin && host.terrainMode && (spec.type==="isolate" ||
            (spec.type==="macro" && spec.parameters.definition.id==="builtin-mask")))
            insertIsolation(g,id,x,y,spec)
        const params=Object.assign({},spec.parameters,{uiX:Math.round(x),uiY:Math.round(y)})
        if (spec.type==="output_named_mask") params.maskName=freeMaskName(g)
        g.nodes.push({id:id,type:spec.type,parameters:params})
        menu.close()
        if (host.save(g)) {
            choose([id])
        }
    }
    function press(m) {
        forceActiveFocus()
        host.message = ""
        hoveredWire = -1
        over = null
        cursor = start = Qt.point(m.x,m.y)
        const target = hit(start), s = target.pin
        if (m.button !== Qt.LeftButton) {
            mode = "pan"
            panned = false
            oldPan = pan
            return
        }
        if (s) {
            if (m.modifiers & Qt.AltModifier) { disconnectPin(s); return }
            // Lift only the destination. The graph stays intact until a valid drop.
            reroute = s.output ? null : occupied[s.key] || null
            disconnectOnDrop = reroute && !(m.modifiers & Qt.ShiftModifier) ? s : null
            sourcePin = reroute ? socket(reroute.fromNode,true,reroute.fromPort) : s
            if (reroute) over = s
            mode = "wire"
            return
        }
        if(!target.id && frameLayerItem.press(m))return
        const ctrl = m.modifiers & Qt.ControlModifier, shift = m.modifiers & Qt.ShiftModifier
        if (target.id) {
            if (ctrl && pickedSet.has(target.id)) { choose(picked.filter(id=>id!==target.id)); return }
            mode = "move"
            if (!pickedSet.has(target.id)) choose(ctrl || shift ? picked.concat(target.id) : [target.id])
            else choose(picked,target.id)
        } else {
            beforeBox = picked.slice()
            mode = "box"
            if (!ctrl && !shift) choose([])
        }
    }
    function move(m) {
        cursor = Qt.point(m.x,m.y)
        const dx = cursor.x-start.x, dy = cursor.y-start.y
        if(frameLayerItem.moving || frameLayerItem.sizing){
            frameLayerItem.move(dx,dy,snapping && !(m.modifiers & Qt.AltModifier)?8:1)
        } else if (mode === "pan") {
            if (Math.abs(dx)+Math.abs(dy) > 3) panned = true
            if (panned) pan = Qt.point(oldPan.x+dx,oldPan.y+dy)
        } else if (mode === "move") {
            const grid = snapping && !(m.modifiers & Qt.AltModifier) ? 8 : 1
            delta = Qt.point(Math.round(dx/zoom/grid)*grid,Math.round(dy/zoom/grid)*grid)
        } else if (mode === "box") {
            const a = world(start), b = world(cursor)
            const ids = nodes.filter(n=>{
                const r = table[n.id], inset = blockInset(r)
                return r.x+inset <= Math.max(a.x,b.x) && r.x+r.width-inset >= Math.min(a.x,b.x) &&
                       r.y <= Math.max(a.y,b.y) && r.y+blockHeight(r) >= Math.min(a.y,b.y)
            }).map(n=>n.id)
            if (m.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)) {
                const before = new Set(beforeBox), inside = new Set(ids)
                const keep = (m.modifiers & Qt.ControlModifier) ? beforeBox.filter(id=>!inside.has(id)) : beforeBox
                choose(keep.concat(ids.filter(id=>!before.has(id))))
            } else choose(ids)
        } else {
            const item = hit(cursor)
            if (sourcePin && !item.id) item.id = nearbyCard(cursor)
            hoverId = item.id || ""
            const next = sourcePin ? wireTarget(item) : item.pin || null
            if (next?.key !== over?.key) over = next
            hoveredWire = !mode && !item.id ? wireAt(cursor) : -1
        }
    }
    function release(m) {
        if (!mode) return
        move(m)
        const dragged = Math.abs(m.x-start.x)+Math.abs(m.y-start.y) > 3
        if(frameLayerItem.moving || frameLayerItem.sizing){
            if(dragged)frameLayerItem.release()
        } else if (mode === "move" && !dragged && !(m.modifiers & (Qt.ControlModifier | Qt.ShiftModifier))) {
            choose([host.selected])
        } else if (mode === "move" && (delta.x || delta.y)) {
            const g = host.clone()
            for (const n of g.nodes) if (pickedSet.has(n.id)) {
                const p = position(n.id)
                n.parameters.uiX = p.x
                n.parameters.uiY = p.y
            }
            host.commitMove(g,picked)
        } else if (mode === "wire" && dragged && contains(cursor)) {
            if (!hoverId) {
                if (!disconnectOnDrop) showMenu(cursor,sourcePin,reroute,false)
                else if (wireAt(cursor) < 0) disconnectPin(disconnectOnDrop)
            } else if (snapped) {
                const g = host.clone()
                if(link(g,sourcePin,over,reroute) && !host.save(g))host.rejectedConnection(hoverId)
            } else {
                host.rejectedConnection(hoverId)
                host.message = qsTr("连接已取消，请选择另一节点上方向相反且不形成循环的端口")
            }
        } else if (mode === "pan" && !panned && m.button === Qt.RightButton) {
            const target = hit(cursor)
            const wire = !target.id && links[wireAt(cursor)]
            if (target.pin && !target.pin.output) disconnectPin(target.pin)
            else if (wire) disconnectPin(socket(wire.toNode,false,wire.toPort))
            else {
                if (target.id && !pickedSet.has(target.id)) choose([target.id])
                showMenu(cursor,null,null,!!target.id)
            }
        }
        mode = ""
        cancel()
    }
    Keys.onShortcutOverride: function(event) {
        if (!activeFocus) return
        if ((event.modifiers & Qt.ControlModifier) &&
            [Qt.Key_A,Qt.Key_C,Qt.Key_X,Qt.Key_V,Qt.Key_D,Qt.Key_G].includes(event.key))
            event.accepted = true
        else if ([Qt.Key_Delete,Qt.Key_F,Qt.Key_Home,Qt.Key_Tab,Qt.Key_Escape].includes(event.key))
            event.accepted = true
    }
    Keys.onPressed: function(event) {
        if (!activeFocus) return
        const ctrl = event.modifiers & Qt.ControlModifier
        if (event.key === Qt.Key_Escape) cancel()
        else if (mode) return
        else if (event.key === Qt.Key_Delete) {
            if(frameLayerItem.active)frameLayerItem.remove()
            else removeSelected()
        }
        else if (event.key === Qt.Key_F) frame(true)
        else if (event.key === Qt.Key_Home) frame(false)
        else if (event.key === Qt.Key_Tab) showMenu(cursor)
        else if (ctrl && event.key === Qt.Key_A) choose(nodes.map(n=>n.id))
        else if (ctrl && event.key === Qt.Key_C) copy()
        else if (ctrl && event.key === Qt.Key_X) { if (copy()) removeSelected() }
        else if (ctrl && event.key === Qt.Key_V) paste(false)
        else if (ctrl && event.key === Qt.Key_D) duplicate()
        else if (ctrl && event.key === Qt.Key_G) {
            if (event.modifiers & Qt.ShiftModifier) {
                if (picked.length===1 && host.node(picked[0])?.type==="macro")host.macroTools.unpack(picked[0])
                else host.message=qsTr("请选择一个要展开的宏")
            } else host.macroTools.open()
        }
        else return
        event.accepted = true
    }
    onActiveFocusChanged: if (!activeFocus && mode && !menu.visible) cancel()
    onLinksChanged: hoveredWire = -1
    onNodesChanged: {
        over = null
        if (mode && host && host.committingMove) return
        if (mode) cancel()
        if (host && !frameLayerItem?.active) {
            const current = new Set(nodes.map(n=>n.id))
            const ids = picked.filter(id=>current.has(id))
            choose(ids,ids.includes(host.selected) ? host.selected : "")
        }
    }
    Item {
        anchors.fill: parent
        property real step: 24 * board.zoom * (board.zoom < .45 ? 4 : 1)
        id: grid
        Repeater {
            model: Math.ceil(grid.width/grid.step)+5
            Rectangle {
                required property int index
                x: Math.round((index-4)*grid.step + ((board.pan.x % (4*grid.step))+4*grid.step)%(4*grid.step))
                height: grid.height
                width: 1
                color: index%4 ? "#252629" : "#303135"
            }
        }
        Repeater {
            model: Math.ceil(grid.height/grid.step)+5
            Rectangle {
                required property int index
                y: Math.round((index-4)*grid.step + ((board.pan.y % (4*grid.step))+4*grid.step)%(4*grid.step))
                width: grid.width
                height: 1
                color: index%4 ? "#252629" : "#303135"
            }
        }
    }
    component Wire: Shape {
        id: wire
        required property point a
        required property point b
        property color ink: "#90b4e0"
        property real bend: Math.min(240,Math.max(48,Math.abs(b.x-a.x)*.48))
        preferredRendererType: Shape.CurveRenderer
        function distanceSquared(q,radius) {
            // Cull by the cubic's control bounds, then project onto short
            // segments of the same curve. This also handles backward links.
            const x0 = a.x, y0 = a.y, x1 = b.x, y1 = b.y
            if (q.y < Math.min(y0,y1)-radius || q.y > Math.max(y0,y1)+radius ||
                q.x < Math.min(x0,x1-bend)-radius || q.x > Math.max(x0+bend,x1)+radius) return Infinity
            const dx = x1-x0, dy = y1-y0
            const steps = Math.min(96, Math.max(12,Math.ceil(Math.sqrt((Math.abs(dx-3*bend)+Math.abs(dy))*board.zoom))))
            let best = Infinity, x = x0, y = y0
            for (let i = 1; i <= steps; ++i) {
                const t = i/steps, f = t*t*(3-2*t)
                const nx = x0+dx*f+3*bend*t*(1-t)*(1-2*t), ny = y0+dy*f
                const vx = nx-x, vy = ny-y, px = q.x-x, py = q.y-y
                const u = Math.max(0,Math.min(1,(px*vx+py*vy)/(vx*vx+vy*vy || 1)))
                const ex = px-u*vx, ey = py-u*vy
                best = Math.min(best,ex*ex+ey*ey)
                x = nx
                y = ny
            }
            return best
        }
        ShapePath {
            fillColor: "transparent"
            strokeColor: wire.ink
            strokeWidth: Math.max(2.4,1.4/board.zoom)
            capStyle: ShapePath.RoundCap
            startX: wire.a.x
            startY: wire.a.y
            PathCubic {
                x: wire.b.x
                y: wire.b.y
                control1X: wire.a.x+wire.bend
                control1Y: wire.a.y
                control2X: wire.b.x-wire.bend
                control2Y: wire.b.y
            }
        }
    }
    component Socket: Rectangle {
        id: dot
        required property var socketData
        readonly property bool hot: !!board.over && board.over.key === socketData.key
        readonly property bool live: !!board.occupied[socketData.key]
        readonly property bool valid: board.compatible(socketData)
        readonly property point offset: hot && valid ? board.pull : Qt.point(0,0)
        required property real inset
        x: (socketData.output ? parent.width-inset : inset) - width/2
        transform: Translate { x: dot.offset.x; y: dot.offset.y }
        width: board.compact ? Math.min(19, 8/board.zoom) : 12
        height: width
        radius: width/2
        border.width: board.compact ? Math.min(5, Math.round(1.5/board.zoom)) : 2
        border.color: hot && board.sourcePin ? (valid ? Theme.success : "#ee7777")
                       : hot ? "white" : Theme.nodeSocket
        color: live || hot ? border.color : Theme.field
        scale: hot ? 1.25 : 1
        opacity: board.sourcePin && !valid && !hot && board.sourcePin.key !== socketData.key ? .4 : 1
        objectName: "pcgPin_" + socketData.key
        property string label: ""
        Accessible.name: label
    }
    GraphPortHint {
        id: portHint
        objectName: "graphPortHint"
        z: 5
        readonly property var pin: board.visible && board.compact && !board.overview &&
            !board.mode && !menu.visible && !actions.visible && board.over && board.table[board.over.id]
            ? board.over : null
        portKey: pin ? pin.key : ""
        output: !!pin?.output
        text: {
            if (!pin) return ""
            const row = board.table[pin.id]
            return output ? row.outputLabels[row.outputs.indexOf(pin.port)] : row.labels[row.inputs.indexOf(pin.port)] || pin.port
        }
        anchorPoint: {
            if (!pin) return Qt.point(0,0)
            const p = board.anchor(pin)
            return Qt.point(board.pan.x + p.x*board.zoom, board.pan.y + p.y*board.zoom)
        }
    }
    Item {
        z: 1
        x: board.pan.x
        y: board.pan.y
        scale: board.zoom
        transformOrigin: Item.TopLeft
        GraphFrames { id:frameLayerItem; board:parent.parent; z:-1 }
        Repeater {
            id: wires
            model: board.links.length
            delegate: Wire {
                required property int index
                readonly property var modelData: board.links[index] || {fromNode:"",toNode:"",toPort:""}
                objectName: "pcgWire_"+modelData.toNode+"_"+modelData.toPort
                a: board.endOf(board.socket(modelData.fromNode,true,modelData.fromPort))
                b: board.endOf(board.socket(modelData.toNode,false,modelData.toPort))
                readonly property color baseInk: board.pickedSet.has(modelData.fromNode) || board.pickedSet.has(modelData.toNode) ? "#acd1ff" : "#759bca"
                z: board.hoveredWire === index ? .5 : 0
                ink: board.hoveredWire === index ? Qt.lighter(baseInk,1.2) : baseInk
                visible: !board.lifted(modelData)
            }
        }
        Repeater {
            model: board.nodes.length
            delegate: Rectangle {
                id: card
                required property int index
                readonly property var modelData: board.nodes[index] || {id:"",type:"",parameters:{}}
                objectName: "pcgNode_" + modelData.id
                ToolTip.delay:450
                ToolTip.visible:!board.mode && !menu.visible && titleHover.hovered && ToolTip.text.length>0
                ToolTip.text:[titleText.truncated ? row.title : "", board.host.nodeSpec(modelData).description].filter(Boolean).join("\n")
                readonly property var row: board.table[modelData.id] || {inputs:[],portHeight:72,width:board.minCardWidth,compactInset:0,
                    labels:[],title:"",outLabel:"",outputs:[],outputLabels:[],summary:""}
                readonly property point spot: board.position(modelData.id)
                readonly property real inset: board.blockInset(row)
                readonly property bool chosen: board.pickedSet.has(modelData.id)
                readonly property color accent: board.tone(modelData.type)
                readonly property string buildState: (board.host.buildStates || {})[modelData.id] || "pending"
                x: spot.x
                y: spot.y
                z: chosen ? 2 : 1
                width: row.width
                height: row.portHeight
                radius: 6
                color: board.compact ? "transparent" : Theme.nodeBody
                border.color: chosen ? Theme.accent : Qt.tint(Theme.nodeBorder, Qt.rgba(accent.r,accent.g,accent.b,.80))
                border.width: board.compact ? 0 : chosen ? 2 : 1
                GraphNodeBlock {
                    objectName: "pcgBlock_"+card.modelData.id
                    buildLight.objectName: "pcgBlockLight_"+card.modelData.id
                    label.objectName: "pcgBlockLabel_"+card.modelData.id
                    visible: board.compact
                    x: card.inset
                    footprintWidth: card.width
                    inputCount: card.row.inputs.length
                    outputCount: card.row.outputs.length
                    nodeKind: card.modelData.type
                    title: card.row.title
                    accent: card.accent
                    selected: card.chosen
                    zoom: board.zoom
                    showLabel: !board.overview
                    buildState: card.buildState
                    hint: board.host.nodeSpec(card.modelData).description || ""
                    tipsEnabled: !board.mode && !menu.visible && !board.over
                }
                Rectangle {
                    visible: board.snapped && board.over.id === card.modelData.id
                    x: card.inset + 3
                    y: visible ? board.anchor(board.over).y-card.y-height/2 : 0
                    width: card.width-2*x
                    height: board.rowStep-2
                    radius: 4
                    color: Theme.success
                    opacity: .16
                }
                Rectangle {
                    visible: !board.compact
                    anchors { top:parent.top; left:parent.left; right:parent.right; margins:2 }
                    height: 33
                    radius: 4
                    color: Qt.tint("#27292b",Qt.rgba(card.accent.r,card.accent.g,card.accent.b,.23))
                    NodeGlyph { x:7; y:6; kind:card.modelData.type; ink:card.accent }
                    Text {
                        id: titleText
                        elide: Text.ElideRight
                        anchors { left:parent.left; leftMargin:33; right:parent.right; rightMargin:26; verticalCenter:parent.verticalCenter }
                        HoverHandler { id:titleHover }
                        text: card.row.title
                        textFormat: Text.PlainText
                        font.bold: true
                        color: Theme.text
                        wrapMode: Text.NoWrap
                    }
                    NodeBuildLight {
                        objectName: "pcgBuildLight_" + card.modelData.id
                        anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                        buildState: card.buildState
                        tipsEnabled: !board.mode && !menu.visible
                    }
                }
                Repeater {
                    model: card.row.outputs.slice(1)
                    delegate: Item {
                        required property string modelData
                        required property int index
                        width: card.width
                        y: board.pinY+(index+1)*board.rowStep
                        Socket {
                            id: extraDot
                            y: -height/2
                            inset: card.inset
                            visible: !board.overview
                            label: card.row.outputLabels[index+1] || ""
                            socketData: board.socket(card.modelData.id,true,modelData)
                        }
                        Text {
                            objectName: "pcgPinLabel_" + extraDot.socketData.key
                            visible: !board.compact
                            anchors.right: parent.right
                            anchors.rightMargin: board.cardPadding
                            y: -height/2
                            color: Theme.secondary
                            text: extraDot.label
                        }
                    }
                }
                Socket {
                    id: outputDot
                    inset: card.inset
                    visible: !board.overview && !!card.row.output
                    label: card.row.outLabel
                    y: board.pinY-height/2
                    socketData: board.socket(card.modelData.id,true,"value")
                }
                Text {
                    id: outputLabel
                    objectName: "pcgPinLabel_" + outputDot.socketData.key
                    visible: !board.compact && !!card.row.output
                    anchors.right: parent.right
                    anchors.rightMargin: board.cardPadding
                    y: board.pinY-height/2
                    color: Theme.secondary
                    text: card.row.outLabel
                }
                Text {
                    visible: !board.compact
                    x: board.cardPadding
                    y: board.pinY-height/2
                    color: card.accent
                    width: Math.max(0,card.width - 2*board.cardPadding - outputLabel.width - 8)
                    elide: Text.ElideRight
                    text: card.row.summary
                    textFormat: Text.PlainText
                }
                Repeater {
                    model: card.row.inputs
                    delegate: Item {
                        required property string modelData
                        required property int index
                        y: board.pinY + index*board.rowStep
                        Socket {
                            id:inputDot
                            inset: card.inset
                            visible: !board.overview
                            y:-height/2
                            socketData:board.socket(card.modelData.id,false,modelData)
                            label: card.row.labels[index] || modelData
                        }
                        Text {
                            objectName: "pcgPinLabel_" + inputDot.socketData.key
                            visible: !board.compact
                            x:board.cardPadding; y:-height/2
                            color: Theme.text
                            wrapMode: Text.NoWrap
                            width: Math.max(0,card.width - 2*x - (index<card.row.outputs.length ? board.cardPadding+labelMetrics.advanceWidth(card.row.outputLabels[index])+8 : 0))
                            elide: Text.ElideRight
                            ToolTip.visible: truncated && pinHover.hovered && !board.mode
                            ToolTip.text: text
                            HoverHandler { id: pinHover }
                            text: inputDot.label
                            textFormat: Text.PlainText
                        }
                    }
                }
            }
        }
        Wire {
            objectName: "pcgWirePreview"
            z: 4
            visible: !!board.sourcePin
            readonly property point fixedPin: board.endOf(board.sourcePin)
            readonly property point loose: board.snapped ? board.endOf(board.over) : board.world(board.cursor)
            a: board.sourcePin && board.sourcePin.output ? fixedPin : loose
            b: board.sourcePin && board.sourcePin.output ? loose : fixedPin
            ink: board.snapped ? Theme.success : board.hoverId ? "#ee7777" : "#b8d9ff"
        }
    }
    Rectangle {
        z: 2
        visible: board.mode === "box"
        x: Math.min(board.cursor.x,board.start.x)
        y: Math.min(board.cursor.y,board.start.y)
        width: Math.abs(board.cursor.x-board.start.x)
        height: Math.abs(board.cursor.y-board.start.y)
        color: "#22709fe3"
        border.color: Theme.accent
    }
    Label {
        anchors.centerIn: parent
        visible: !board.nodes.length && !frameLayerItem.frames.length
        text: qsTr("双击空白处、右键或按 Tab 添加第一个节点")
        color: Theme.secondary
    }
    Label {
        anchors { right: parent.right; bottom: parent.bottom; margins: 12 }
        text: Math.round(board.zoom*100)+"%   ·   "+board.nodes.length+qsTr(" 个节点")
        color: Theme.muted
        font.pixelSize: 11
    }
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
        hoverEnabled: true
        preventStealing: true
        cursorShape: board.mode==="pan" ? Qt.ClosedHandCursor : board.over || board.hoveredWire >= 0 ? Qt.PointingHandCursor : Qt.ArrowCursor
        onPressed: m=>board.press(m)
        onPositionChanged: m=>board.move(m)
        onReleased: m=>board.release(m)
        onDoubleClicked: function(m) {
            const p = Qt.point(m.x,m.y)
            if (m.button !== Qt.LeftButton || board.hit(p).id || board.wireAt(p) >= 0) {
                m.accepted = false
                return
            }
            board.cancel()
            board.showMenu(p)
        }
        onCanceled: board.cancel()
        onExited: {board.hoverId=""; board.hoveredWire=-1; if (!pressed) board.over = null}
        onWheel: function(w) {
            if (!board.mode) {
                board.zoomAt(Qt.point(w.x,w.y),Math.pow(1.14,w.angleDelta.y/120))
                board.move(w)
            }
            w.accepted = true
        }
    }
    WorkbenchMenu {
        id:actions
        objectName:"pcgNodeContext"
        onClosed:board.forceActiveFocus()
        ContextAction {glyph:"copy";text:qsTr("复制");shortcutText:"Ctrl+C";onTriggered:board.copy()}
        ContextAction {glyph:"cut";text:qsTr("剪切");shortcutText:"Ctrl+X";onTriggered:if(board.copy())board.removeSelected()}
        ContextAction {glyph:"copy";text:qsTr("创建副本");shortcutText:"Ctrl+D";onTriggered:board.duplicate()}
        ContextAction {glyph:"trash";text:qsTr("删除");shortcutText:"Delete";onTriggered:board.removeSelected()}
        MenuSeparator {}
        ContextAction {glyph:"graphGroup";objectName:"groupSelection";text:qsTr("为所选节点编组");enabled:board.picked.length>0;onTriggered:frameLayerItem.create(null)}
        ContextAction {glyph:"macro";objectName:"packMacro";text:qsTr("创建宏…");shortcutText:"Ctrl+G";enabled:board.picked.length>0;onTriggered:board.host.macroTools.open()}
        ContextAction {glyph:qsTr("输出");text:qsTr("导出宏…");enabled:board.picked.length===1 && board.host.node(board.picked[0])?.type==="macro";onTriggered:board.host.macroTools.exportNode(board.picked[0])}
        ContextAction {glyph:"expand";text:qsTr("展开宏");shortcutText:"Ctrl+Shift+G";enabled:board.picked.length===1 && board.host.node(board.picked[0])?.type==="macro";onTriggered:board.host.macroTools.unpack(board.picked[0])}
        MenuSeparator {}
        ContextAction {glyph:qsTr("选区");text:qsTr("聚焦所选");shortcutText:"F";onTriggered:board.frame(true)}
    }
    Rectangle {
        z: 2
        visible:menu.dragSpec!==null && menu.inside
        x:board.pan.x+menu.drop.x*board.zoom
        y:board.pan.y+menu.drop.y*board.zoom
        width:menu.dragWidth
        height:blockPreview.fullHeight(blockPreview.inputCount, blockPreview.outputCount)
        scale:board.zoom;transformOrigin:Item.TopLeft
        radius:5;opacity:.88;color:board.compact ? "transparent" : Theme.panel;border.color:Theme.accent
        border.width: board.compact ? 0 : 1
        NodeGlyph {visible:!board.compact;x:7;y:6;kind:menu.dragSpec?.type||"";ink:board.tone(kind)}
        Label {visible:!board.compact;x:33;y:8;text:menu.dragSpec?.name||"";color:Theme.text}
        GraphNodeBlock {
            id: blockPreview
            visible: board.compact
            inputCount: menu.dragSpec ? board.host.nodeSpec(menu.dragSpec).inputs.length : 0
            outputCount: menu.dragSpec?.outputs?.length || 1
            footprintWidth: parent.width
            nodeKind: menu.dragSpec?.type || ""
            x: (footprintWidth-width)/2
            selected: true
            showLabel: !board.overview
            title: menu.dragSpec?.name || ""
            accent: board.tone(menu.dragSpec?.type || "")
            zoom: board.zoom
            tipsEnabled: false
        }
    }
    Popup {
        id: menu
        objectName: "pcgAddMenu"
        property point where
        property var origin: null
        property var previous: null
        property var dragSpec:null
        readonly property real dragWidth:dragSpec ? board.cardLayout(dragSpec).width : board.minCardWidth
        property point drop
        property bool inside:false
        function resetDrag() {
            dragSpec=null
            inside=false
        }
        onAboutToShow:resetDrag()
        width: Math.min(308,board.width)
        height: Math.min(402,board.height)
        padding: 4
        focus: true
        background: MenuSurface {}
        onOpened: {
            search.forceActiveFocus()
            results.currentIndex = 0
            results.positionViewAtBeginning()
        }
        onAboutToHide:resetDrag()
        onClosed: board.forceActiveFocus()
        ColumnLayout {
            anchors.fill: parent
            spacing:4
            RowLayout {
                Layout.fillWidth:true;spacing:0
                Repeater {
                    model:[""].concat(board.host.groups)
                    delegate:WorkbenchButton {
                        id:tab
                        required property string modelData
                        Layout.fillWidth:true;implicitWidth:24;implicitHeight:28;padding:4;flat:true
                        checked:board.category===modelData && !search.text
                        Accessible.name:qsTranslate("Category",modelData)||qsTr("全部")
                        ToolTip.visible:hovered;ToolTip.text:qsTranslate("Category",modelData)||qsTr("全部");ToolTip.delay:250
                        contentItem:Item {
                            WorkbenchGlyph {anchors.centerIn:parent;kind:tab.modelData||"all";ink:board.groupColor(kind)}
                        }
                        onClicked:{board.category=modelData;search.clear();search.forceActiveFocus();results.currentIndex=0;results.positionViewAtBeginning()}
                    }
                }
            }
            WorkbenchTextField {
                id: search
                objectName: "pcgSearch"
                Layout.fillWidth:true
                placeholderText:menu.origin?qsTr("搜索兼容节点…"):(qsTranslate("Category",board.category)||qsTr("全部"))+qsTr(" · 搜索或拖动添加…")
                onTextChanged: results.currentIndex=0
                onAccepted: board.add(results.model[results.currentIndex])
                Keys.onDownPressed: results.incrementCurrentIndex()
                Keys.onUpPressed: results.decrementCurrentIndex()
            }
            RowLayout {
                Layout.fillWidth:true;visible:board.category==="宏"&&!search.text
                Label {Layout.fillWidth:true;elide:Text.ElideRight;color:Theme.muted;text:qsTr("预设和本机宏库");Layout.leftMargin:7}
                WorkbenchButton {
                    objectName:"importGraphMacro"
                    flat:true;text:qsTr("导入宏…")
                    onClicked:{menu.close();board.host.macroTools.importFile()}
                }
            }
            ListView {
                id: results
                Layout.fillHeight:true
                Layout.fillWidth:true
                clip:true
                boundsBehavior:Flickable.StopAtBounds
                model: board.host.types.concat(board.host.macroTools.types).filter(s =>
                    (!board.host.terrainMode || !s.type.startsWith("output_") || (s.type==="output_named_mask" ? board.nodes.filter(n=>n.type===s.type).length<16 : !board.nodes.some(n=>n.type===s.type))) &&
                    (!board.category || search.text || board.host.categoryOf(s.type)===board.category) &&
                    s.type !== (board.graph.surfaceMaterial ? "output_scatter" : "output_surface") &&
                    (!menu.origin || (menu.origin.output ? s.inputs.length>0 : !s.type.startsWith("output_"))) &&
                    (s.name+" "+s.type+" "+qsTranslate("Category",s.category||"")+" "+(s.description||"")).toLowerCase().includes(search.text.trim().toLowerCase()))
                ScrollBar.vertical: WorkbenchScrollBar {}
                delegate: MenuHighlight {
                    required property var modelData
                    required property int index
                    objectName:"pcgAdd_"+modelData.type+(modelData.type==="macro"?"_"+modelData.parameters.definition.id:"")
                    ToolTip.delay:350
                    ToolTip.visible:hover.containsMouse && !menu.dragSpec && menu.visible && !!modelData.description
                    ToolTip.text:modelData.description||""
                    width: results.width-13
                    height: 30
                    active:hover.containsMouse || ListView.isCurrentItem
                    NodeGlyph { x:8; y:5; kind:parent.modelData.type;ink:board.tone(kind) }
                    Text { x:35;width:parent.width-101;elide:Text.ElideRight;anchors.verticalCenter:parent.verticalCenter; text:modelData.name; color:Theme.text }
                    Text {
                        anchors.right:parent.right;anchors.rightMargin:9;anchors.verticalCenter:parent.verticalCenter
                        color:Theme.muted;font.pixelSize:11
                        visible:!erase.visible
                        text:qsTranslate("Category",modelData.category||"")
                    }
                    WorkbenchButton {
                        id:erase
                        visible:parent.modelData.type==="macro" && !parent.modelData.parameters.definition.id.startsWith("builtin-")
                        width:28;height:26;flat:true;anchors.right:parent.right;anchors.verticalCenter:parent.verticalCenter;z:1
                        contentItem:Item{WorkbenchGlyph{anchors.centerIn:parent;kind:"trash";ink:Theme.muted}}
                        ToolTip.visible:hovered;ToolTip.text:qsTr("从本机宏库移除");Accessible.name:ToolTip.text
                        onClicked:{const def=parent.modelData.parameters.definition;menu.close();board.host.macroTools.forget(def)}
                    }
                    MouseArea {
                        id:hover
                        anchors.fill:parent;hoverEnabled:true;preventStealing:true
                        property point down
                        onPositionChanged:m=>{if(pressed)update(m);else if(!menu.dragSpec)results.currentIndex=parent.index}
                        onPressed:m=>{down=Qt.point(m.x,m.y)}
                        function update(m) {
                            if (!menu.visible) return
                            if (!menu.dragSpec && Math.hypot(m.x-down.x,m.y-down.y)<6) return
                            menu.dragSpec=parent.modelData
                            const p=mapToItem(board,m.x,m.y), q=board.world(p)
                            const grid=board.snapping && !(m.modifiers & Qt.AltModifier) ? 8 : 1
                            menu.inside=p.x>=0 && p.y>=0 && p.x<board.width && p.y<board.height
                            menu.drop=Qt.point(Math.round((q.x-menu.dragWidth/2)/grid)*grid,Math.round((q.y-16)/grid)*grid)
                        }
                        onCanceled:menu.resetDrag()
                        onReleased:m=>{
                            if(!menu.visible)return
                            update(m)
                            const spec=menu.dragSpec, inside=menu.inside, at=menu.drop
                            menu.resetDrag()
                            if(!spec)board.add(parent.modelData)
                            else if(inside)board.add(spec,at)
                            else menu.close()
                        }
                    }
                }
                Label { anchors.centerIn:parent; visible:!results.count; text:qsTr("没有匹配的节点"); color:Theme.secondary }
            }
        }
    }
}
