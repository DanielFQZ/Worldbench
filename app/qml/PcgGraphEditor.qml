import "Theme.js" as Theme
import "GraphLimits.js" as GraphLimits
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Rectangle {
 id: root
 color: Theme.panel
 objectName:"pcgGraphEditor"
 property bool rangePreset:false
 property bool terrainMode:false
 readonly property var types: {
     const catalog=terrainMode ? editor.terrainTypes() : editor.pcgNodeTypes
     return catalog.map(s=>{
         const choices={}
         for(const key in s.choices)choices[key]=s.choices[key].map(v=>qsTranslate("Node",v))
         const labels={}
         for(const key in s.labels)labels[key]=qsTranslate("Node",s.labels[key])
         const outputLabels=(s.outputLabels||[]).map(v=>qsTranslate("Node",v))
         return Object.assign({},s,{labels:labels,outputLabels:outputLabels,name:qsTranslate("Node",s.name),description:qsTranslate("Node",s.description||""),choices:choices})
     })
 }
 property var computedStates: ({})
 property string rejectedTarget:""
 readonly property var buildStates: {
     if(!rejectedTarget)return computedStates
     const result=Object.assign(Object.create(null),computedStates)
     result[rejectedTarget]="error"
     return result
 }
 function rejectedConnection(id) {
     if(!id)return
     rejectedTarget=id
     rejectionDelay.restart()
 }
 Timer {id:rejectionDelay;interval:1600;onTriggered:root.rejectedTarget=""}
 function updateStates(){
     computedStates=graph.id ? editor.graphBuildStates(graphId,terrainMode) : {}
 }
 property string fieldSignature:""
 property string fieldSource:""
 property int previewTicket:-1
 function queueField(clear) {
     previewTicket=-1
     if(clear)fieldSource=""
     if(visible && detailId)previewDelay.restart()
     else previewDelay.stop()
 }
 onFieldSignatureChanged:{rejectedTarget="";queueField(false);updateStates()}
 onDetailIdChanged:queueField(true)
 Timer {
     id:previewDelay
     interval:100
     onTriggered:{
         if(!root.visible || !root.graph.id || !root.node(root.detailId))return
         if(canvasView.mode || root.parameterGesture || root.terrainScrubbing){restart();return}
         root.previewTicket=editor.requestFields(root.graphId,[root.detailId],root.terrainMode)
     }
 }
 Connections {
     target:editor
     function onFieldsReady(number,urls){
         if(number===root.previewTicket)root.fieldSource=urls[root.detailId]||""
     }
 }
 GraphMacros {id:macros;host:root;board:canvasView}
 readonly property alias macroTools:macros
 readonly property alias layerBoard:canvasView
 property string extendedOutput:""
 function nodeSpec(n) {
     if(!terrainMode && ["output_surface","output_scatter"].includes(n?.type) && extendedOutput!==n.id) {
         const full=spec(n.type)
         return Object.assign({},full,{inputs:full.inputs.filter(p=>p==="value" ||
             (graph.connections||[]).some(c=>c.toNode===n.id && c.toPort===p))})
     }
     if(terrainMode && ["perlin","fractal","ridge","radial","shapes"].includes(n?.type) && selected!==n.id) {
         const full=spec(n.type)
         return Object.assign({},full,{inputs:full.inputs.filter(p=>!["u","v"].includes(p) ||
              (graph.connections||[]).some(c=>c.toNode===n.id && c.toPort===p))})
     }
     if(terrainMode && n?.type==="crystallize" && !n.parameters?.showOffsets) {
         const full=spec(n.type)
         const wired=(graph.connections||[]).some(c=>c.toNode===n.id && (c.toPort==="dx"||c.toPort==="dz"))
         if(!wired)return Object.assign({},full,{inputs:full.inputs.filter(p=>p!=="dx" && p!=="dz")})
     }
     return n?.type==="macro" && n.parameters?.definition?macros.spec(n.parameters.definition):spec(n?.type||"")
 }
 property var pendingTerrain:null
 property bool terrainScrubbing:false
 property bool unbuilt:false
 function submitTerrain(g) {
     if (editor.generatingTerrain) return false
     if(!editor.stageTerrain(graphId,g))return false
     refresh()
     message=qsTr("草稿已更新 · Ctrl+S 保存，构建后应用到场景")
     return true
 }
 signal graphImported(string assetId)
 property string graphId: ""
 property var graph: ({nodes:[],connections:[]})
 property string selected: ""

 property string message: ""
 property string signature:""
 property bool committingMove:false
 property string detailId:""
 onSelectedChanged: {
     if(canvasView.mode) detailDelay.restart()
     else detailId=selected
 }
 Timer {
     id:detailDelay
     interval:35
     onTriggered:{
         if(canvasView.mode){restart();return}
         root.detailId=root.selected
     }
 }
 function commitMove(g,ids) {
     const movingIds=new Set(ids)
     const changes=g.nodes.filter(n=>movingIds.has(n.id)).map(n=>({id:n.id,x:n.parameters.uiX,y:n.parameters.uiY}))
     if(canvasView.frameLayer.frames.length){
         if(!canvasView.frameLayer.moveNodes(changes,ids))return
     }else if(!editor.moveGraphNodes(g.id,terrainMode,changes))return
     committingMove=true
     canvasView.delta=Qt.point(0,0)
     graph=g
     signature=JSON.stringify(g)
     committingMove=false
     message=qsTr("已调整布局 · Ctrl+Z 撤销")
 }
 property bool parameterGesture:false
 function beginParameter(){if(terrainMode){terrainScrubbing=true;return}parameterGesture=editor.beginCreationParameterEdit()}
 function finishParameter(cancel){
     if(terrainScrubbing){
         terrainScrubbing=false
         if(!cancel && pendingTerrain)submitTerrain(pendingTerrain)
         pendingTerrain=null
         return
     }if(parameterGesture){parameterGesture=false;signature="";editor.endCreationParameterEdit(cancel)}}
 onVisibleChanged:{
     if(!visible){finishParameter(true);canvasView.cancel()}
     queueField(!visible)
 }
 Component.onDestruction:finishParameter(true)
 function refresh(){
     if(editor.creationBusy)return
     const pending=terrainMode && editor.terrainPending(graphId)
     const value=terrainMode ? editor.terrainGraph(graphId) : editor.graphData(graphId)
     const sig=JSON.stringify(value)
     const previous=unbuilt
     unbuilt=pending
     if(sig!==signature){
         signature=sig
         graph=value.nodes ? value : {nodes:[],connections:[]}
         fieldSignature=JSON.stringify(graph,(key,v)=>key==="uiX"||key==="uiY"?undefined:v)
     }
     if(previous!==unbuilt)updateStates()
 }
 onGraphIdChanged: {
     queueField(true)
     finishParameter(true)
     signature = ""
     refresh()
     canvasView.resetView()
 }
 Component.onCompleted: { refresh(); canvasView.resetView() }
 Connections {
     target:editor
     function onChanged(){root.refresh()}
     function onLayoutRestored(){root.refresh();canvasView.frameLayer.reload(false)}
     function onTerrainBuildFinished(){
         if(root.terrainMode){root.refresh();root.updateStates()}
     }
 }
 function clone(){return JSON.parse(JSON.stringify(graph))}
 readonly property var catalog: {
     const entries = Object.create(null)
     for (const s of types) entries[s.type] = s
     return entries
 }
 readonly property var groups:terrainMode?["生成","塑形","侵蚀","选区","合成","输出","宏"]:["输入","空间","地形","噪声","选区","运算","输出","宏"]
 readonly property var combineModes:[qsTr("平滑取高"),qsTr("平滑取低"),qsTr("相加"),qsTr("相减"),qsTr("相乘"),qsTr("滤色"),qsTr("叠加细节"),qsTr("替换"),qsTr("平均"),qsTr("相除"),qsTr("绝对差"),qsTr("提取细节"),qsTr("重建细节")]
 function categoryOf(t) {
     const group = spec(t).category
     return t==="macro" ? "宏" : group==="颜色" ? "合成" : group||""
 }
 function parameterBounds(type,key,params) {
     if(!terrainMode && type==="color_blocks") {
         if(key==="preserveSlope")return [0,90]
         if(key==="wpStrength")return [0,1]
         if(key==="blend")return [0,1]
         if(key==="patchSize")return [0,65536]
     }
     if(terrainMode && key==="metersPerBlock")return [0,100000]
     if(terrainMode && type==="moisture" && key==="convergence" && params?.wetModel>0)return [0,1]
     const range=terrainMode && terrainBounds[type]?.[key]
     return range||[-100000,100000]
 }
 readonly property var terrainBounds: ({
    layers:{strength:[0,1],feather:[0,1],bias:[0,1]},
    coast:{shoreHeight:[.001,4096],fillRadius:[0,4096]},
    moisture:{moisture:[0,1],convergence:[0,32]},
    quick_texture:{stainStrength:[0,1],detailRadius:[0,4096],pigmentVariation:[0,1],reliefDetail:[0,2],moisture:[0,1],slopeInfluence:[0,1],emphasis:[0,1],talusMix:[0,1]},
    perlin:{anchorX:[-30000000,30000000],anchorZ:[-30000000,30000000],octaves:[0,10],firstStyleCount:[1,10],firstAmplitude:[0,4],steepness:[0,1],elevation:[0,1],
            detailPower:[0,1],detailGain:[0,1],detailOffset:[0,1],leadIn:[0,10]},
    erode:{featureScale:[0,4096],soilScour:[-1,1],maskStrength:[0,16]},
    weather:{iterations:[0,64],massBalance:[-1,1],talusScour:[0,256],talusSize:[0,256]},
    snow_world_v1:{removeDepth:[0,64]}
 })
 function stepFor(key,type) {
     if(["seed","octaves","firstStyleCount","leadIn","steps","iterations","depth","spacing","minScale","maxScale","embed"].includes(key))
         return {step:1000,drag:key==="seed"?1000:250,quantum:1000}
     if(["windDirection","windDrift","scale","warp","direction","distance","minSlope","maxSlope","altitude"].includes(key)
        || (key==="radius" && type==="blur"))
         return {step:1000,drag:1000,quantum:type==="blur"?1000:1}
     if(key==="talus")return {step:1,drag:1,quantum:1}
     if(!terrainMode && ["min","max","feather","inMin","inMax"].includes(key))
         return {step:1000,drag:500,quantum:1}
     return {step:10,drag:10,quantum:1}
 }
 function spec(type){return catalog[type] || {name:type,inputs:[],parameters:{}}}
 function save(g) {
     if (!graph.id || editor.commandBusy) return false
     if (terrainMode && !GraphLimits.terrainFits(g.nodes.length, g.connections.length)) {
         message=qsTr("每张地形图最多支持 %1 个节点和 %2 条连接").arg(GraphLimits.terrainNodes()).arg(GraphLimits.terrainLinks())
         return false
     }
     if (g.nodes.length > 256 || g.connections.length > 1024) {
         message = qsTr("每张图最多支持 256 个节点和 1024 条连接")
         return false
     }
     if (terrainMode) return submitTerrain(g)
     const ok = editor.creationEdit("graph",g)
     message = ok ? qsTr("已更新 · Ctrl+Z 撤销") : qsTr("修改未提交，请检查错误提示")
     refresh()
     return ok
 }
 function outputBlocks(id) {
     const edge=graph?.connections?.find(c=>c.fromNode===id && c.toPort==="t")
     const out=graph?.nodes?.find(n=>n.id===edge?.toNode)?.parameters
     if(!out)return []
     return [{block:out.block||"minecraft:stone",weight:out.baseWeight||1}].concat(
         (out.alternatives||[]).map(e=>({block:e.block,weight:e.weight??1})))
 }
 readonly property var paletteSources: {
     if(terrainMode || rangePreset || !(graph?.nodes||[]).some(n=>n.type==="color_blocks"))return []
     editor.libraryAssets
     return editor.colorMappings()
 }
 MappingCreateDialog {id:mappingDialog;onCreated:id=>root.refresh()}
 function createMapping(nodeId) {
     const source=paletteSources.find(m=>m.id===node(nodeId)?.parameters?.mappingId)
     mappingDialog.start({graphId:graphId,nodeId:nodeId},source?source.name+" · "+qsTr("副本"):qsTr("颜色映射"))
 }
 function bindMapping(nodeId,id) {
     if(editor.commandBusy || !graph.id || rangePreset || terrainMode || node(nodeId)?.type!=="color_blocks")return false
     const ok=editor.creationEdit("bindMapping",{graphId:graphId,nodeId:nodeId,id:id})
     message=ok?qsTr("已更新 · Ctrl+Z 撤销"):qsTr("修改未提交，请检查错误提示")
     refresh()
     return ok
 }
 function dropMapping(id,point) {
     if(!visible || !canvasView.enabled || !paletteSources.some(m=>m.id===id))return false
     const view=canvasView.mapFromGlobal(point.x,point.y)
     const target=canvasView.contains(view) ? canvasView.hit(view).id :
         inspector.contains(inspector.mapFromGlobal(point.x,point.y)) ? detailId : ""
     if(!target || node(target)?.type!=="color_blocks"){
         message=qsTr("请拖到颜色转方块节点")
         return false
     }
     if(!bindMapping(target,id))return false
     canvasView.choose([target],target)
     return true
 }
 function changePalette(id,group,candidates,rule,inherited,legacy) {
     const g=clone(),n=g.nodes.find(node=>node.id===id)
     if(!n)return
     // Picking a terrain palette activates its rules and candidates in one undo step.
     if(group>=7 && group!==n.parameters.paletteGroup)n.parameters.landformAware=true
     if(group!==6) {
         delete n.parameters.wpOrder
         delete n.parameters.wpStrength
     }
     n.parameters.habitatRule=rule
     n.parameters.inheritedRule=inherited
     n.parameters.legacyNatural=legacy
     n.parameters.paletteGroup=group
     n.parameters.candidates=candidates
     save(g)
 }
 function patchParam(id,key,value,preview) {
     const g=clone(), n=g.nodes.find(node=>node.id===id)
     if(!n)return
     n.parameters[key]=value
     if(terrainMode && n.type==="moisture" && key==="wetModel" && value>0) {
         // A drainage exponent can exceed the material model's unit range.
         for(const field of ["convergence","moisture"]) {
             if(n.parameters[field]===undefined)continue
             const limits=parameterBounds(n.type,field,n.parameters)
             n.parameters[field]=Math.max(limits[0],Math.min(limits[1],n.parameters[field]))
         }
     }
     if (n.type==="palette" && key==="colors" && value===4 && !n.parameters.stops) {
         const p=Object.assign({},spec(n.type).parameters,n.parameters)
         n.parameters.stops=[[0,p.colorA],[1,p.colorB]]
     }
     if(preview && terrainMode)pendingTerrain=g
     else if(preview)editor.previewCreationParameter("graph",g)
     else save(g)
 }
 function singleLine(text) { return String(text).replace(/[\r\n\u2028\u2029]+/g," ") }
 function parameterFields(n,spec,macro) {
     const fields=Object.create(null), kind=n.type
     const bandShore=kind==="coast" && n.parameters.shoreMode===1
     const labels=bandShore?{beachWidth:qsTr("水下带 · 高差比"),landWidth:qsTr("陆上带 · 高差比")}:
                  kind==="perlin"?{elevation:qsTr("高程偏移"),octaves:qsTr("噪声层数 · 0 自动")}:
                  kind==="weather"?{iterations:qsTr("迭代次数 0–64")}:
                  kind==="snowpack"?{iterations:qsTr("搬运步长 0–256")}:{}
     const fallback={
         vectorMode:[qsTr("兼容引导图"),qsTr("角度与强度"),qsTr("X / Z 双轴")],
         boundary:[qsTr("钳制"),qsTr("镜像"),qsTr("循环")],
         blurMode:[qsTr("二维高斯"),qsTr("方向性"),qsTr("保边"),qsTr("多尺度")],
         equalizationMode:[qsTr("中秩"),qsTr("固定区间"),qsTr("区间归一"),qsTr("自适应")],
         field:kind==="erode"?[qsTr("冲刷后高度"),qsTr("流量"),qsTr("侵蚀量"),qsTr("沉积量")]:null
     }
     for (const key of Object.keys(Object.assign({},spec.parameters,n.parameters))) {
         if (["uiX","uiY","graph","points","shapes","bitmap","definition","octaveBands"].includes(key)) continue
         if (kind==="coast" && (bandShore?["width","direction"]:["fillRadius"]).includes(key)) continue
         if (kind==="moisture" && ((n.parameters.wetModel||0)>0 ?
             ["humidity","area","radius"]:["metersPerBlock","moisture"]).includes(key)) continue
         if (kind==="color_blocks" && (key==="mappingId" || n.parameters.mappingId)) continue
         if (kind==="output_surface" && key==="biome") continue
         if (kind==="color_blocks" && (key==="wpOrder" || (key==="wpStrength" && (!n.parameters.wpOrder || n.parameters.smoothRadius!==1)))) continue
         if (kind==="scene_quick" && ["low","middle","high"].includes(key)) continue
         if (kind==="color_ramp" && key==="stops") continue
         if (kind==="color_blocks" && ["paletteGroup","habitatRule","inheritedRule","legacyNatural","candidates","preserveManual"].includes(key)) continue
         if (kind==="quick_texture" && ["colorA","colorB","colorC"].includes(key)) continue
         if (kind==="palette" && (key==="stops" ||
             (n.parameters.colors===4 && (key==="colorA" || key==="colorB")))) continue
         const value=n.parameters?.[key]??spec.parameters[key]
         const choices=kind==="color_blocks" && key==="metric"?[qsTr("感知色差 · OKLab"),qsTr("RGB 距离"),qsTr("按资源配色")]:
             kind==="color_blocks" && key==="smoothRadius"?[qsTr("关闭平滑"),"3 × 3","5 × 5","7 × 7"]:
             kind==="color_layers" && key==="mode"?[qsTr("正常"),qsTr("正片叠底"),qsTr("滤色")]:
             kind==="rgb_split" && key==="channel"?["R","G","B"]:spec.choices?.[key]||fallback[key]
         const blendMode=kind==="combine" && key==="mode"
         const inlineValue=!choices && !blendMode &&
             !["colorA","colorB","assetId","block","under","assets","alternatives"].includes(key) &&
             (typeof value==="number" || typeof value==="boolean")
         const label=singleLine(macro?.fields.find(f=>f.key===key)?.label || spec.labels?.[key] || labels[key] || paramName(key))
         fields[key]={label:label,value:value,choices:choices,blendMode:blendMode,inlineValue:inlineValue}
     }
     return fields
 }
 function paramName(k){return parameterNames[k] || k}
 readonly property var parameterNames: ({
    maskName:qsTr("蒙版名称"),pigmentVariation:qsTr("色调变化"),reliefDetail:qsTr("起伏细节"),
    anchorX:qsTr("噪声锚点 X（格）"),anchorZ:qsTr("噪声锚点 Z（格）"),
    wetModel:qsTr("湿度模型"),detailRadius:qsTr("起伏半径（格）"),stainStrength:qsTr("冲刷叠色强度"),
    wpStrength:qsTr("邻格占比"),metric:qsTr("选色方式"),smoothRadius:qsTr("缓坡平滑"),preserveSlope:qsTr("保留原色坡角（度）"),landformAware:qsTr("限制地貌与过程"),
    naturalOnly:qsTr("仅自然方块"),stops:qsTr("颜色序列"),channel:qsTr("颜色通道"),
    moisture:qsTr("湿润度"),slopeInfluence:qsTr("坡度影响"),emphasis:qsTr("特征强调"),talusMix:qsTr("碎石混合"),
    alluvial:qsTr("输沙方式"),uplift:qsTr("地层塑形"),morphKernel:qsTr("扩缩轮廓"),
    shoreMode:qsTr("海岸塑形"),shoreHeight:qsTr("滩面高差（格）"),fillRadius:qsTr("填洼半径（格）"),
    noiseStyle:qsTr("噪声风格"),firstStyle:qsTr("首层风格"),firstStyleCount:qsTr("首层风格作用层数"),firstAmplitude:qsTr("首层振幅"),steepness:qsTr("陡峭度"),
    detailPower:qsTr("细节强度"),detailGain:qsTr("细节增益"),detailOffset:qsTr("细节偏移"),leadIn:qsTr("细节起始层"),
    featureScale:qsTr("特征尺度（格）"),soilScour:qsTr("覆土冲刷"),maskStrength:qsTr("蒙版强度"),
    massBalance:qsTr("质量平衡"),talusScour:qsTr("碎石冲刷（格）"),talusSize:qsTr("碎石尺寸（格）"),
    applyDisplacement:qsTr("应用位移"),removeDepth:qsTr("去雪深度（格）"),softCover:qsTr("雪盖过渡"),
    colors:qsTr("配色"),colorA:qsTr("颜色 A"),colorB:qsTr("颜色 B"),component:qsTr("通道"),rgb:qsTr("RGB 颜色混合"),
    seaOffset:qsTr("海平面偏移（格）"),shelfWidth:qsTr("浅海宽度 · 图幅比"),shelfDepth:qsTr("架缘水深（格）"),slopeWidth:qsTr("大陆坡宽度 · 图幅比"),
    oceanDepth:qsTr("深海水深（格）"),landWidth:qsTr("内陆过渡 · 图幅比"),landRise:qsTr("陆地高出海面（格）"),
    snowLayers:qsTr("按雪厚铺雪块和薄雪（替换表层）"),zoomX:qsTr("横向缩放"),zoomZ:qsTr("纵向缩放"),
    phase:qsTr("相位"),skew:qsTr("峰值位置"),pinch:qsTr("收腰"),elevation:qsTr("仰角"),pin:qsTr("边界约束"),band:qsTr("修复范围"),cliffAngle:qsTr("悬崖角度"),fill:qsTr("空隙填充"),horizontal:qsTr("水平位移倍数"),
    field:qsTr("输出字段"),vectorMode:qsTr("位移方式"),boundary:qsTr("边界处理"),bipolar:qsTr("双向偏移"),cellSize:qsTr("晶格宽度"),grid:qsTr("格型"),variation:qsTr("高度变化"),
    gap:qsTr("格缝"),bevel:qsTr("倒角"),cut:qsTr("下切深度"),jitter:qsTr("单元抖动"),metric:qsTr("距离度量"),persistence:qsTr("振幅衰减"),lacunarity:qsTr("频率倍率"),midpoint:qsTr("中值"),
    repeat:qsTr("重复次数"),profile:qsTr("渐变剖面"),ring:qsTr("环心比"),mouth:qsTr("火山口占比"),rim:qsTr("边沿高度"),skew:qsTr("峰值位置"),rift:qsTr("双侧裂谷"),
    bias:qsTr("偏置"),gain:qsTr("增益"),interpolation:qsTr("插值方式"),axis:qsTr("翻转方式"),period:qsTr("周期"),translateX:qsTr("平移 X"),translateZ:qsTr("平移 Z"),
    zoomX:qsTr("缩放 X"),zoomZ:qsTr("缩放 Z"),elevation:qsTr("法线仰角（度）"),tolerance:qsTr("容差"),relative:qsTr("相对海面"),tilt:qsTr("地层倾斜"),
    sharpness:qsTr("山脊锐度"),continuity:qsTr("山脊连续度"),closed:qsTr("闭合"),endWidth:qsTr("末端宽度"),endHeight:qsTr("末端高度"),
    showOffsets:qsTr("显示双轴位移端口"),statistic:qsTr("单元统计"),percentile:qsTr("分位点"),background:qsTr("背景高度"),invert:qsTr("反选"),softClip:qsTr("软裁剪"),innerPower:qsTr("内侧指数"),
    convergence:qsTr("汇流集中度"),rawArea:qsTr("原始汇水面积"),debris:qsTr("初始松土（格）"),production:qsTr("岩石破碎比例"),breach:qsTr("切脊上限（格）"),
    operation:qsTr("操作"),units:qsTr("距离单位"),layers:qsTr("层数"),beachWidth:qsTr("沙滩宽度"),noiseMode:qsTr("噪声类型"),positive:qsTr("仅正值"),
    fadeDirection:qsTr("羽化位置"),stretch:qsTr("拉伸"),inverse:qsTr("反向曲线"),order:qsTr("计算顺序"),cycle:qsTr("循环选择"),
    nearest:qsTr("采样方式"),contrast:qsTr("渐变对比度"),linearLight:qsTr("线性光"),alphaA:qsTr("起始透明度"),alphaB:qsTr("结束透明度"),space:qsTr("比较分量"),
    method:qsTr("混合方法"),reverse:qsTr("交换权重"),invertA:qsTr("反相 A"),invertB:qsTr("反相 B"),absolute:qsTr("绝对差"),
    lineY:qsTr("雪线 Y（格）"),transition:qsTr("过渡宽度（格）"),fallDepth:qsTr("降雪深度（格）"),angleLimit:qsTr("临界角（度）"),
    adhesion:qsTr("附着力 0–1"),travel:qsTr("搬运距离（格）"),thaw:qsTr("热融（格）"),sunMelt:qsTr("日融（格）"),fullCover:qsTr("完全覆盖厚度（格）"),
    snowLine:qsTr("雪线"),thickness:qsTr("厚度"),drift:qsTr("风力"),depositRate:qsTr("沉积比例"),transport:qsTr("搬运比例"),area:qsTr("汇水面积比"),blurMode:qsTr("平滑模式"),equalizationMode:qsTr("均衡模式"),metersPerBlock:qsTr("每格米数（0 自动）"),
    width:qsTr("海岸带宽度"),range:qsTr("保边阈值"),plateau:qsTr("平台宽度调整"),stepHeight:qsTr("级高 · 0 按级数"),radiusX:qsTr("横向半径 · 0–1"),radiusZ:qsTr("纵向半径 · 0–1"),extend:qsTr("区间外延伸"),linear:qsTr("线性过渡"),rawGradient:qsTr("原始高度差"),inset:qsTr("边界内缩比例"),mode:qsTr("合成方式"),strength:qsTr("强度"),iterations:qsTr("迭代次数 1–32"),talus:qsTr("滑坡阈值"),direction:qsTr("方向（度）"),distance:qsTr("位移距离"),seed:qsTr("随机种子"),centerX:qsTr("中心 X · 0–1"),centerZ:qsTr("中心 Z · 0–1"),warp:qsTr("扰动幅度"),steps:qsTr("阶地级数"),softness:qsTr("柔和度"),probability:qsTr("按权重渐变铺设"),altitude:qsTr("雪线高度"),windDirection:qsTr("来风角度 · 0° 西 / 90° 北"),windDrift:qsTr("迎风积雪下延（格）"),lee:qsTr("背风减雪 · 0–1"),minSlope:qsTr("起始坡度"),maxSlope:qsTr("最大坡度"),a:qsTr("输入 A"),b:qsTr("输入 B"),t:qsTr("混合权重"),name:qsTr("暴露参数名"),default:qsTr("默认值"),graph:qsTr("内嵌字段子图"),value:qsTr("输入值"),threshold:qsTr("阈值"),block:qsTr("表层方块"),under:qsTr("下层方块"),depth:qsTr("材料深度（格）"),alternatives:qsTr("加权材质"),assets:qsTr("加权结构"),assetId:qsTr("散布资产"),density:qsTr("密度 0–1"),spacing:qsTr("采样格距（最小间距为一半）"),rotation:qsTr("随机朝向"),minScale:qsTr("最小整数缩放"),maxScale:qsTr("最大整数缩放"),embed:qsTr("根部埋入深度"),scale:qsTr("噪声尺度（格）"),octaves:qsTr("噪声层数"),amplitude:qsTr("幅度"),offset:qsTr("偏移"),min:qsTr("下限"),max:qsTr("上限"),feather:qsTr("过渡宽度"),inMin:qsTr("输入下限"),inMax:qsTr("输入上限"),outMin:qsTr("输出下限"),outMax:qsTr("输出上限"),exponent:qsTr("曲线指数"),radius:qsTr("半径"),points:qsTr("蒙版点 [[x,z]]")})
 function node(id){for(let n of graph.nodes||[])if(n.id===id)return n;return null}
 ColumnLayout {
  anchors.fill:parent;spacing:0
  RowLayout {
   Layout.fillWidth:true;Layout.margins:8
   WorkbenchButton {text:qsTr("＋ 添加节点"); enabled:!!root.graph.id; onClicked:canvasView.showMenu(Qt.point(24,12))}
   PlacementCard {
       objectName:"pcgAddFrame"
       title:root.width>860 ? qsTr("节点组") : ""
       compact:true
       glyph:"graphGroup"
       hint:qsTr("拖到画布创建空组，单击为所选节点编组。按住 Ctrl 单击组标题可加入所选节点。")
       enabled:!!root.graph.id && canvasView.enabled
       dropTarget:canvasView
       Layout.preferredHeight:Theme.controlHeight
       Layout.preferredWidth:root.width>860 ? 106 : 54
       onDropped:p=>canvasView.frameLayer.create(p)
       onActivated:canvasView.frameLayer.create(null)
   }
   Repeater {
       model:root.width>(root.terrainMode?710:900)?root.groups:[]
       delegate:WorkbenchButton {
           id:categoryButton
           required property string modelData
           objectName:"nodeCategory_"+modelData
           readonly property bool full:root.width>(root.terrainMode?1055:1220)+(editor.language==="zh-CN"?0:260)
           implicitWidth:full?Math.max(62,contentItem.implicitWidth+9):28
           flat:true;padding:3
           ToolTip.visible:hovered;ToolTip.text:qsTranslate("Category",modelData);ToolTip.delay:350;Accessible.name:ToolTip.text
           contentItem:RowLayout {
               spacing:3
               WorkbenchGlyph {kind:categoryButton.modelData;ink:canvasView.groupColor(kind);Layout.alignment:Qt.AlignHCenter}
               Label {visible:categoryButton.full;text:qsTranslate("Category",categoryButton.modelData);color:Theme.text}
           }
           onClicked:canvasView.showMenu(Qt.point(x,12),null,null,false,modelData)
       }
   }
   WorkbenchButton {text:qsTr("聚焦所选");visible:!root.terrainMode; enabled:canvasView.picked.length>0; onClicked:canvasView.frame(true)}
   WorkbenchButton {text:qsTr("显示全部"); onClicked:canvasView.frame(false)}
   WorkbenchCheckBox {visible:root.width>(root.terrainMode?955:1130);text:qsTr("网格吸附"); checked:true; onToggled:canvasView.snapping=checked}
   WorkbenchButton {text:qsTr("拆分旧混合图");visible:root.graph.version===1 && (root.graph.nodes||[]).some(n=>n.type==="output_surface") && (root.graph.nodes||[]).some(n=>n.type==="output_scatter");onClicked:editor.splitMixedGraph(root.graphId)}
   Item {Layout.fillWidth:true}
   HelpIcon {
       objectName:"nodeDetailsHelp"
       hint:qsTr("双击空白处或右键添加，右键拖动平移，滚轮缩放，左键框选。F 聚焦，Ctrl+D 创建副本，Delete 删除。\n")+
           qsTr("从输出拖出新线，保留原有连线。拖动已连接的输入可改接线尾，拖到空白处断开。靠近节点自动吸附，移到指定行可选端口。右键单击连线或 Alt 单击端口断开。Shift 拖到空白处添加节点。")+
           (root.terrainMode?"\n"+qsTr("从生成节点开始，接到高度输出。用实例蒙版控制与其他地形的交界。"):"")
   }
   WorkbenchButton {visible:root.terrainMode&&editor.generatingTerrain;text:qsTr("生成中 · 取消");onClicked:editor.cancelTerrainGeneration()}
   WorkbenchButton {visible:root.terrainMode;enabled:!root.unbuilt&&!editor.generatingTerrain;text:qsTr("导出 16 位 PNG");onClicked:heightFile.open()}
   WorkbenchButton {text:qsTr("导入图…");visible:!root.terrainMode;onClicked:{graphFile.fileMode=FileDialog.OpenFile;graphFile.currentFolder=editor.dialogFolder("pcgGraphImport");graphFile.open()}}
   WorkbenchButton {text:qsTr("保存图…");visible:!root.rangePreset&&!root.terrainMode;enabled:!!root.graph.id;onClicked:{graphFile.fileMode=FileDialog.SaveFile;graphFile.currentFolder=editor.dialogFolder("pcgGraphSave");graphFile.open()}}
  }
  SplitView {
   Layout.fillWidth:true;Layout.fillHeight:true
   PcgCanvas {
    id:canvasView
    host:root
    SplitView.fillWidth:true;SplitView.minimumWidth:260
    enabled:!!root.graph.id && !editor.creationBusy && !(root.terrainMode && editor.generatingTerrain)
   }
   ColumnLayout {
    id:inspector
    objectName:"pcgInspector"
    SplitView.preferredWidth:285;SplitView.minimumWidth:240
    spacing:6
    PanelHeading {
     Layout.leftMargin:12;Layout.rightMargin:8;Layout.topMargin:6
     title:canvasView.frameLayer.active ? qsTr("节点组") : qsTr("节点信息")+(nodeBody.current?" · "+root.singleLine(root.nodeSpec(nodeBody.current).name):"")
     glyph:canvasView.frameLayer.active ? "graphGroup" : root.terrainMode?"terrain":"graph"
     nodeType:nodeBody.current?.type||""
     nodeColor:canvasView.tone(nodeType)
     hint:nodeBody.current?nodeBody.hint:""
    }
    Label {
     visible:!nodeBody.current && !canvasView.frameLayer.active
     Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
     text:qsTr("选择节点以预览并编辑参数")
     wrapMode:Text.Wrap;color:Theme.secondary
    }
    WorkbenchScrollView {
     id:frameScroll
     visible:!!canvasView.frameLayer.active
     Layout.fillWidth:true;Layout.fillHeight:true;clip:true;contentWidth:availableWidth
     enabled:canvasView.enabled
     GraphFrameInspector {
      frameModel:canvasView.frameLayer
      x:Theme.panelInset
      width:Math.max(0,frameScroll.availableWidth-2*Theme.panelInset)
      onFrameIdChanged:frameScroll.contentItem.contentY=0
     }
    }
    WorkbenchScrollView {
     visible:!canvasView.frameLayer.active
     id:nodeDetailsScroll
     Layout.fillWidth:true;Layout.fillHeight:true
     clip:true;contentWidth:availableWidth
     enabled:!editor.creationBusy && !(root.terrainMode && editor.generatingTerrain)
     PcgNodeBody {
      id:nodeBody
      host:root
      current:root.node(root.detailId)
      visible:!!current
      width:nodeDetailsScroll.availableWidth
      onNodeIdChanged:nodeDetailsScroll.contentItem.contentY=0
     }
    }
   }
  }
  Label {
   Layout.fillWidth:true
   Layout.margins:8
   color:Theme.secondary
   elide:Text.ElideRight
   text:{
       if(!canvasView.sourcePin)return canvasView.hoveredWire>=0?qsTr("右键单击断开这条连线"):root.message||""
       if(canvasView.snapped){
           const input=canvasView.sourcePin.output?canvasView.over:canvasView.sourcePin
           if(canvasView.reroute && canvasView.reroute.toNode===input.id && canvasView.reroute.toPort===input.port)
               return qsTr("松开保留原连接")
           return canvasView.occupied[input.key]?qsTr("松开连接 · 已占用的输入将被替换"):qsTr("松开连接 · 移到目标行可指定端口")
       }
       if(canvasView.hoverId)return qsTr("没有兼容端口或会形成循环")
       if(canvasView.disconnectOnDrop)return qsTr("拖到其他输入改接 · 松到空白处断开这条线 · Esc 取消")
       return qsTr("松到空白处搜索兼容节点 · Esc 取消")
   }
  }
 }
 function selectBitmap(id,embed){imageFile.nodeId=id;imageFile.embed=embed;imageFile.open()}
 function exportBitmap(id,mode){
    if(mode===3){channelFolder.nodeId=id;channelFolder.open();return}
    bitmapFile.nodeId=id;bitmapFile.mode=mode;bitmapFile.open()
 }
 FolderDialog {
    id:channelFolder;property string nodeId
    title:qsTr("选择位置，所有输出会保存到一个新文件夹")
    onAccepted:editor.exportTerrainBitmap(root.graphId,nodeId,selectedFolder,3)
 }
 FileDialog {
    id:imageFile;property string nodeId;property bool embed:false;nameFilters:["PNG (*.png)"]
    onAccepted:editor.chooseTerrainBitmap(root.graphId,nodeId,selectedFile,embed)
 }
 FileDialog {
    id:bitmapFile;property string nodeId;property int mode;fileMode:FileDialog.SaveFile
    defaultSuffix:mode===6?"schem":mode===4?"obj":mode===5?"pfm":"png"
    nameFilters:mode===6?["Sponge Schematic (*.schem)"]:mode===4?["Wavefront OBJ (*.obj)"]:mode===5?["PFM (*.pfm)"]:["PNG (*.png)"]
    onAccepted:editor.exportTerrainBitmap(root.graphId,nodeId,selectedFile,mode)
 }
 FileDialog{id:heightFile;fileMode:FileDialog.SaveFile;defaultSuffix:"png";nameFilters:["PNG (*.png)"];onAccepted:editor.exportTerrainImage(root.graphId,selectedFile)}
 FileDialog{id:graphFile;title:fileMode===FileDialog.SaveFile?qsTr("保存 PCG 图"):qsTr("导入 PCG 图");nameFilters:["Worldbench PCG (*.wbpcg *.json)"];onRejected:editor.rememberDialogFolder(fileMode===FileDialog.SaveFile?"pcgGraphSave":"pcgGraphImport",currentFolder,true);onAccepted:{editor.rememberDialogFolder(fileMode===FileDialog.SaveFile?"pcgGraphSave":"pcgGraphImport",selectedFile);if(fileMode===FileDialog.OpenFile){let id=editor.importLibraryGraph(selectedFile);if(id)root.graphImported(id)}else editor.creationFile("save_graph",root.graphId,selectedFile)}}
}

