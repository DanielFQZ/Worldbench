import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: body
    required property var host
    required property var current
    readonly property int padding: 12
    readonly property var fields: {
        if(!current)return {}
        const macro=current.type==="macro" ? macros.display(current.parameters.definition) : null
        return host.parameterFields(current,host.nodeSpec(current),macro)
    }
    readonly property var instructions: {
        if(!host.terrainMode)return []
        switch(current?.type){
        case "shapes":return qsTr("拖动白点 · 单击加点 · 右键删点\nShift 拖动或按住中键移动同组形状").split("\n")
        case "point_curve":return [qsTr("拖动调节 · 单击加点 · 右键删点")]
        case "linear_gradient":return [qsTr("拖动两端调整方向和范围")]
        default:return []
        }
    }
    readonly property string nodeId: current?.id || ""
    readonly property var macros: host.macroTools
    readonly property string hint: {
       const lines=[body.host.nodeSpec(body.current).description||""]
       lines.push(isolatePad.enabled?qsTr("点击或拖动预览图定位中心。横纵半径控制保留范围，羽化控制交界。"):curve.visible?qsTr("在预览图拖动控制点，左键追加，右键移除。半径使用 0 至 1 的相对值。"):body.host.terrainMode?qsTr("黑色为 0，白色为 1。将字段接到对应输出，构建后可在材质和散点图直接读取。"):qsTr("字段预览中黑色为 0，白色为 1。手绘蒙版可点击图像绘制圆盘，范围取当前图的第一个实例。"))
       if(numericFields.count>0)lines.push(qsTr("拖动数值时，Shift 精调 ×0.1，Ctrl 快调 ×10。"))
       return lines.filter(Boolean).join("\n")
    }
    spacing: 5
    function patchParam(key,value,preview) { host.patchParam(nodeId,key,value,preview) }

     Loader {
      active:body.current?.type==="macro";visible:active
      Layout.leftMargin:body.padding;Layout.rightMargin:body.padding;Layout.fillWidth:true
      sourceComponent:RowLayout {
       spacing:3
       WorkbenchButton {objectName:"unpackMacro";leftPadding:2;rightPadding:2;text:qsTr("展开编辑");Layout.fillWidth:true;onClicked:body.macros.unpack(body.nodeId)}
       WorkbenchButton {objectName:"storeMacro";leftPadding:2;rightPadding:2;text:qsTr("另存到宏库");Layout.fillWidth:true;onClicked:body.macros.storeCopy(body.current)}
       WorkbenchButton {
        objectName:"exportMacro";implicitWidth:28;ToolTip.visible:hovered;ToolTip.text:qsTr("导出宏及当前参数");Accessible.name:ToolTip.text
        contentItem:Item {WorkbenchGlyph{kind:"输出";anchors.centerIn:parent}}
        onClicked:body.macros.exportNode(body.nodeId)
       }
      }
     }
     Image {
      id: fieldPreview
      objectName: "pcgFieldPreview"
      readonly property string activeNode: body.nodeId
      Layout.fillWidth:true; Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      Layout.preferredHeight:180
      Layout.minimumWidth:0
      fillMode:Image.PreserveAspectFit; cache:false
      source:body.host.fieldSource
      Rectangle { anchors.fill:parent; z:-1; color:Theme.field; radius:3 }
      TerrainHandlePad {
       id:pad
       host:body.host
       item:body.current
       anchors.centerIn:parent
       width:Math.min(parent.width,parent.height);height:width
      }
      Canvas {
       id:curve
       anchors.centerIn:parent
       width:Math.min(parent.width,parent.height);height:width
       property var pathNode:body.current
       visible:body.host.terrainMode && !!pathNode && pathNode.type==="spline"
       property var knots:visible?(pathNode.parameters.points||body.host.spec(pathNode.type).parameters.points):[]
       property var activeKnots:knots
       onKnotsChanged:{activeKnots=knots;requestPaint()}
       onActiveKnotsChanged:requestPaint()
       onPaint:{
        const ctx=getContext("2d")
        ctx.reset()
        if(!visible||activeKnots.length<2)return
        ctx.lineWidth=1.5;ctx.strokeStyle="#4fcaff";ctx.beginPath()
        ctx.moveTo(activeKnots[0][0]*width,activeKnots[0][1]*height)
        for(let p of activeKnots)ctx.lineTo(p[0]*width,p[1]*height)
        ctx.stroke()
        for(let p of activeKnots){
         ctx.beginPath();ctx.arc(p[0]*width,p[1]*height,4,0,2*Math.PI)
         ctx.fillStyle="#ffffff";ctx.fill();ctx.stroke()
        }
       }
       MouseArea {
        anchors.fill:parent;acceptedButtons:Qt.LeftButton|Qt.RightButton;preventStealing:true
        property int handle:-1
        function coord(m){return [Math.max(0,Math.min(1,m.x/width)),Math.max(0,Math.min(1,m.y/height))]}
        onPressed:function(m){
         const a=curve.knots.slice(),p=coord(m)
         handle=a.findIndex(q=>Math.hypot(p[0]-q[0],p[1]-q[1])*width<10)
         if(m.button===Qt.RightButton){
          if(handle>=0&&a.length>2){a.splice(handle,1);body.patchParam("points",a)}
          handle=-1;return
         }
         if(handle<0&&a.length<64){handle=a.length;a.push(p)}
         if(handle>=0){curve.activeKnots=a;body.host.beginParameter();body.patchParam("points",a,true)}
        }
        onPositionChanged:function(m){
         if(handle<0)return
         const a=curve.activeKnots.slice();a[handle]=coord(m)
         curve.activeKnots=a;body.patchParam("points",a,true)
        }
        onReleased:{if(handle>=0)body.host.finishParameter(false);handle=-1}
        onCanceled:{curve.activeKnots=curve.knots;body.host.finishParameter(true);handle=-1}
       }
      }
      MouseArea {
       id:isolatePad;objectName:enabled?"isolatePad":""
       anchors.centerIn:parent;width:Math.min(parent.width,parent.height);height:width
       readonly property var selected:body.current
       readonly property var maskKeys:{
        if(selected?.type!=="macro")return null
        const d=selected.parameters.definition
        const masks=d.nodes.filter(n=>n.type==="isolate")
        if(masks.length!==1)return null
        const mapping={}
        for(const field of d.fields)if(field.node===masks[0].id)mapping[field.param]=field.key
        if(mapping.centerX && mapping.centerZ)return mapping
        return null
       }
       enabled:body.host.terrainMode && (selected?.type==="isolate" || !!maskKeys)
       visible:enabled;preventStealing:true;cursorShape:Qt.CrossCursor
       function shiftCenter(m){
        const g=body.host.clone(),p=g.nodes.find(n=>n.id===body.nodeId).parameters
        p[maskKeys?.centerX||"centerX"]=Math.max(0,Math.min(1,m.x/width))
        p[maskKeys?.centerZ||"centerZ"]=Math.max(0,Math.min(1,m.y/height))
        body.host.pendingTerrain=g
       }
       onPressed:function(m){body.host.beginParameter();shiftCenter(m)}
       onPositionChanged:function(m){if(pressed)shiftCenter(m)}
       onReleased:body.host.finishParameter(false)
       onCanceled:body.host.finishParameter(true)
       readonly property var params:{
        if(!enabled)return {}
        const p=(body.host.pendingTerrain||body.host.graph).nodes.find(n=>n.id===body.nodeId)?.parameters||{}
        if(!maskKeys)return p
        const values=Object.assign({},p.definition?.nodes.find(n=>n.type==="isolate")?.parameters||{})
        for(const k of Object.keys(maskKeys))values[k]=p[maskKeys[k]]
        return values
       }
       clip:true
       Canvas {
        anchors.fill:parent
        property var dataSet:isolatePad.params
        onDataSetChanged:requestPaint()
        onVisibleChanged:if(visible)requestPaint()
        onPaint:{
         const c=getContext("2d"),p=dataSet
         c.reset()
         c.strokeStyle="#8ed5ff"
         c.lineWidth=1.5
         const x=(p.centerX??.5)*width,y=(p.centerZ??.5)*height
         for(let ratio of [1,1-Math.max(0,Math.min(1,p.feather??.2))]){
          if(ratio<=0)continue
          const rx=Math.max(.0001,p.radiusX??.34)*width*ratio,rz=Math.max(.0001,p.radiusZ??.34)*height*ratio
          c.globalAlpha=ratio===1?1:.55
          c.beginPath();c.ellipse(x-rx,y-rz,2*rx,2*rz);c.stroke()
         }
        }
       }
       Rectangle {
        readonly property var params:isolatePad.params
        x:(params.centerX??.5)*parent.width-5;y:(params.centerZ??.5)*parent.height-5
        width:10;height:10;radius:5;border.color:"white";color:Theme.accent
       }
      }
      MouseArea {anchors.fill:parent;enabled:!!body.current&&body.current.type==="paint_mask"
       function paint(m){let vols=editor.pcgVolumes.filter(v=>v.graphId===body.host.graph.id),v=vols.length?vols[0]:{footprint:[-32,-32,64,64]};let size=Math.min(width,height),left=(width-size)/2,top=(height-size)/2;if(m.x<left||m.x>left+size||m.y<top||m.y>top+size)return;let pts=(body.current.parameters.points||[]).slice();pts.push([v.footprint[0]+(m.x-left)/size*v.footprint[2],v.footprint[1]+(m.y-top)/size*v.footprint[3]]);body.patchParam("points",pts)}
       onClicked:function(m){paint(m)}
      }
     }
     ColumnLayout {
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      visible:pad.visible
      Repeater {
       model:body.instructions
       Label {required property string modelData;text:modelData;Layout.fillWidth:true;wrapMode:Text.Wrap;color:Theme.secondary}
      }
      WorkbenchComboBox {
       visible:pad.remap;Layout.fillWidth:true
       model:[qsTr("曲线预设…"),qsTr("线性"),qsTr("S 形"),qsTr("提亮阴影"),qsTr("反向")]
       onActivated:{
        const a=[[],[[0,0],[1,1]],[[0,0],[.3,.12],[.7,.88],[1,1]],[[0,0],[.3,.56],[1,1]],[[0,1],[1,0]]]
        if(currentIndex>0)body.patchParam("points",a[currentIndex])
        currentIndex=0
       }
      }
      ColumnLayout {
       visible:pad.shapes;Layout.fillWidth:true
       WorkbenchComboBox {
        Layout.fillWidth:true;objectName:"activeShape"
        model:pad.list.map((s,i)=>(i+1)+" · "+pad.names[s.kind??0]+(s.group?qsTr(" · 组 ")+s.group:""))
        currentIndex:pad.current
        onActivated:pad.selected=currentIndex
       }
       RowLayout {
        Layout.fillWidth:true
        WorkbenchComboBox {id:newShape;model:pad.names;Layout.fillWidth:true;Layout.minimumWidth:0}
        WorkbenchButton {objectName:"addShape";text:qsTr("添加");implicitWidth:54;onClicked:pad.add(newShape.currentIndex)}
       }
       RowLayout {
        Layout.fillWidth:true
        WorkbenchButton {text:qsTr("复制");Layout.fillWidth:true;onClicked:pad.duplicate()}
        WorkbenchButton {text:qsTr("删除");enabled:pad.list.length>1;Layout.fillWidth:true;onClicked:pad.remove()}
       }
       RowLayout {
        Repeater {
         model:["↶ 15°","↷ 15°","−10%","+10%"]
         WorkbenchButton {
          required property string modelData;required property int index
          text:modelData;implicitWidth:38;leftPadding:1;rightPadding:1;Layout.fillWidth:true
          objectName:"shapeTransform"+index
          onClicked:pad.adjust([1,1,.9,1.1][index],[-15,15,0,0][index])
         }
        }
       }
       WorkbenchComboBox {
        Layout.fillWidth:true;model:[qsTr("合并"),qsTr("挖除"),qsTr("相交"),qsTr("覆盖"),qsTr("相加"),qsTr("相减")]
        currentIndex:pad.figure.operation||0
        onActivated:pad.set("operation",currentIndex)
       }
       Repeater {
        model:pad.shapes?[["group",qsTr("分组 · 0 独立"),0],["height",qsTr("高度"),1],["opacity",qsTr("不透明度"),1],
               ["inside",qsTr("内羽化"),.02],["outside",qsTr("外羽化"),.02],["rough",qsTr("扰动"),0],["width",qsTr("路径半宽"),.04]]:[]
        RowLayout {
         id:shapeRow
         required property var modelData
         visible:modelData[0]!=="width" || pad.figure.kind===2
         Layout.fillWidth:true
         Label {text:shapeRow.modelData[1];color:Theme.secondary;Layout.fillWidth:true;Layout.minimumWidth:0;wrapMode:Text.Wrap}
         WorkbenchSpinBox {
          objectName:"shape_"+shapeRow.modelData[0]
          readonly property int factor:shapeRow.modelData[0]==="group"?1:1000
          from:0;to:factor===1?32:1000;stepSize:factor===1?1:5
          Layout.preferredWidth:88
          value:Math.round((pad.figure[shapeRow.modelData[0]]??shapeRow.modelData[2])*factor)
          textFromValue:v=>String(v/factor)
          valueFromText:t=>Math.round(Number(t)*factor)
          onValueModified:if(!scrubbing)pad.set(shapeRow.modelData[0],value/factor)
          onScrubFinished:cancelled=>{if(!cancelled)pad.set(shapeRow.modelData[0],value/factor)}
         }
        }
       }
      }
     }
     Loader {
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      active:body.current?.type==="subgraph";visible:active
      sourceComponent:Component {
       ReferencePicker {
        objectName:"pcgSubgraph";kind:"graph";excludeId:body.host.graphId
        selected:body.current?.parameters.graph?.id||""
        label:body.current?.parameters.graph?.name||""
        allowClear:true
        onChosen:id=>{
            if(!id){body.patchParam("graph",{});return}
            const result=editor.fieldGraph(id)
            if(result.error){body.host.message=result.error;return}
            body.patchParam("graph",result.graph)
            body.host.message=qsTr("已复制该图的数值分支。地表和散布设置保留在原图。")
        }
       }
      }
     }
     WorkbenchButton {
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      visible:body.host.terrainMode && body.current?.type==="image_input"
      text:body.current?.parameters.bitmap?qsTr("重新定位 PNG…"):qsTr("选择 PNG…")
      objectName:"terrainSelectImage";onClicked:body.host.selectBitmap(body.nodeId,false)
     }
     WorkbenchButton {
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      visible:body.host.terrainMode && body.current?.type==="image_input"
      text:(body.current?.parameters.bitmap||"").startsWith("png:")?qsTr("替换已嵌入的 PNG…"):qsTr("嵌入 PNG（≤ 512 KiB）…")
      onClicked:body.host.selectBitmap(body.nodeId,true)
     }
     RowLayout {
      visible:body.host.terrainMode && !!body.nodeId
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      WorkbenchComboBox {
       id:bitmapMode;objectName:"terrainBitmapMode";Layout.fillWidth:true; Layout.minimumWidth:0
       readonly property bool weights:body.current?.type==="weightmap"
       readonly property int exportMode:weights && currentIndex===4?7:currentIndex
       model:[qsTr("节点位图"),qsTr("数值蒙版 · 16 位"),qsTr("湿度 / 侵蚀 / 沉积 RGB"),qsTr("全部输出 · PNG")].concat(
             weights?[qsTr("四层权重 · RGBA")]:body.current?.type==="vdm_output"?[qsTr("三维网格 · OBJ"),qsTr("三轴位移 · PFM"),qsTr("方块外壳 · SCHEM")]:[])
      }
      WorkbenchButton {
       objectName:"exportTerrainField";text:qsTr("导出…");Layout.minimumWidth:66
       leftPadding:6;rightPadding:6
       enabled:bitmapMode.currentIndex!==2||!body.host.unbuilt
       onClicked:body.host.exportBitmap(body.nodeId,bitmapMode.exportMode)
      }
     }
     WorkbenchCheckBox {
      visible:!body.host.terrainMode && ["output_surface","output_scatter"].includes(body.current?.type)
      Layout.leftMargin:body.padding
      text:body.current?.type==="output_surface"?qsTr("显示选材和层厚输入"):qsTr("显示结构选择输入")
      checked:body.host.extendedOutput===body.nodeId
      onToggled:body.host.extendedOutput=checked?body.nodeId:""
     }
     Loader {
      active:["quick_texture","scene_quick"].includes(body.current?.type)
      visible:active
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      sourceComponent:TerrainPalette {
       objectName:"quickTexturePalette"
       targetId:JSON.stringify([body.host.graphId,body.nodeId])
       property bool scene:body.current?.type==="scene_quick"
       property var params:Object.assign({},body.host.spec(body.current?.type||"").parameters,body.current?.parameters||{})
       colors:scene?({colorA:parseInt(params.low.slice(1),16),colorB:parseInt(params.middle.slice(1),16),colorC:parseInt(params.high.slice(1),16)}):params
       onEditRequested:function(key,rgb){
        if(scene)body.patchParam(({colorA:"low",colorB:"middle",colorC:"high"})[key],hex(rgb))
        else body.patchParam(key,rgb)
       }
      }
     }
     Loader {
      active:body.host.terrainMode && (["layers","quick_texture"].includes(body.current?.type) ||
          (body.current?.type==="palette" && (body.current.parameters.component??1)===1) ||
          (body.current?.type==="output_albedo" && !!body.host.layerBoard.lowerLayer(body.nodeId)))
      visible:active
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      sourceComponent:TerrainLayerActions {
       readonly property var board:body.host.layerBoard
       removable:body.current?.type==="layers"
       canRaise:removable && !!board.upperLayer(body.nodeId) && !!board.lowerLayer(body.nodeId)
       canLower:removable && board.canLower(body.nodeId)
       onAddRequested:board.addLayer(body.nodeId)
       onRemoveRequested:board.removeLayer(body.nodeId)
       onMoveRequested:offset=>board.moveLayer(body.nodeId,offset)
      }
     }
     Loader {
      active:body.host.terrainMode && body.current?.type==="perlin"
      visible:active
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      sourceComponent:OctaveBands {
       objectName:"terrainOctaves"
       bands:body.current?.parameters.octaveBands||[]
       styles:body.host.spec("perlin").choices?.noiseStyle||[]
       defaultStyle:body.current?.parameters.noiseStyle||0
       onEditRequested:a=>body.patchParam("octaveBands",a)
      }
     }
     Loader {
      active:body.current?.type==="color_ramp" || (body.host.terrainMode && body.current?.type==="palette" && body.current.parameters.colors===4)
      visible:active
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      sourceComponent:TerrainRamp {
       objectName:"terrainRamp"
       targetId:JSON.stringify([body.host.graphId,body.nodeId])
       stops:body.current?.parameters.stops||body.host.spec(body.current?.type||"").parameters?.stops||[]
       onEditRequested:a=>body.patchParam("stops",a)
      }
     }
     Loader {
      active:body.current?.type==="color_blocks"
      visible:active
      Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
      sourceComponent:ColumnLayout {
       PaletteSourceBar {
        Layout.fillWidth:true
        visible:!body.host.rangePreset
        sources:body.host.paletteSources
        mappingId:body.current?.parameters.mappingId||""
        onBindRequested:id=>body.host.bindMapping(body.nodeId,id)
        onEditRequested:id=>body.host.graphImported(id)
        onSaveRequested:body.host.createMapping(body.nodeId)
       }
       BlockPaletteEditor {
        id:palette
        objectName:"graphBlockPalette"
        visible:!body.current?.parameters.mappingId
        targetId:body.host.graphId+"/"+body.nodeId
        resourceMatch: body.current?.parameters.metric === 2
        sampledColor:{resourceRevision;return entry.block ? editor.mappingTone(entry.block) : ""}
        Connections {
         target:editor
         function onCatalogChanged(){palette.resourceRevision++}
        }
        Layout.fillWidth:true
        group:body.current?.parameters.paletteGroup??0
        rule:body.current?.parameters.habitatRule??-1
        inheritedRule:body.current?.parameters.inheritedRule??false
        legacyNatural:body.current?.parameters.legacyNatural??false
        landformAware:body.current?.parameters.landformAware??false
        naturalOnly:body.current?.parameters.naturalOnly??true
        groups:body.host.spec("color_blocks").palettes||[]
        custom:body.current?.parameters.candidates||[]
        outputBlocks:body.host.outputBlocks(body.nodeId)
        onAddRequested:{picker.editKey=selectedKey;picker.open()}
        onEdited:function(groupId,candidates,ruleId,inherited,legacy){
         body.host.changePalette(body.nodeId,groupId,candidates,ruleId,inherited,legacy)
        }
       }
       ReferencePicker {
        id:picker
        objectName:"palettePicker"
        visible:false
        kind:"block";fullBlocksOnly:true
        property string editKey:""
        onChosen:value=>{
         if (!palette.visible || editKey!==palette.selectedKey) return
         if (palette.entries.length && !palette.entry.block) palette.replaceBlock(value)
         else palette.add(value)
        }
       }
      }
     }
     Repeater {
      id:numericFields
      // Keep editors alive when the values or node positions change.
      property string keys:Object.keys(body.fields).join("|")
      model:keys?keys.split("|"):[]
      delegate:GridLayout {
       id:row
       readonly property var field:body.fields[modelData] || {}
       readonly property bool inlineValue:!!field.inlineValue
       columns:inlineValue?2:1;columnSpacing:6;rowSpacing:2
       required property string modelData
       Layout.fillWidth:true;Layout.leftMargin:body.padding;Layout.rightMargin:body.padding
       readonly property var current:body.current
       readonly property string kind:current?.type||""
       readonly property var fieldValue:field.value
       readonly property bool blendMode:!!field.blendMode
       readonly property var choices:field.choices
       readonly property bool option:["extend","linear","rawGradient","bipolar","relative","rift","rgb","showOffsets","closed","invert","rawArea","positive","stretch","inverse","order","cycle","linearLight","reverse","invertA","invertB","absolute"].includes(modelData)
       readonly property bool material:modelData==="block"||modelData==="under"
       readonly property bool weighted:modelData==="assets"||modelData==="alternatives"
       readonly property var sensitivity:macros.sensitivity(current,modelData)
       visible:fieldValue!==undefined && !(kind==="combine" && modelData==="softness" && (current?.parameters.mode||0)>1)
       Label {
        objectName:"pcgParamLabel_"+row.modelData
        text:row.field.label || ""
        textFormat:Text.PlainText
        Layout.fillWidth:true; Layout.minimumWidth:0; wrapMode:Text.Wrap; color:Theme.secondary
       }
       Loader {
        Layout.fillWidth:!row.inlineValue; Layout.preferredWidth:row.inlineValue?104:-1
        sourceComponent:(row.modelData==="colorA"||row.modelData==="colorB")?colorField:row.weighted?weightsField:row.material||row.modelData==="assetId"?referenceField:row.blendMode?modeField:row.choices?choiceField:row.option?toggleField:typeof row.fieldValue==="number"?numberField:
                        typeof row.fieldValue==="boolean"?toggleField:textField
       }
       Component {
        id:colorField
        RowLayout {
         Rectangle {
          implicitWidth:24;implicitHeight:24;radius:3
          color:"#"+(Number(row.fieldValue)||0).toString(16).padStart(6,"0")
         }
         WorkbenchTextField {
          Layout.fillWidth:true;maximumLength:7
          text:"#"+(Number(row.fieldValue)||0).toString(16).padStart(6,"0").toUpperCase()
          onEditingFinished:{
           if(!row.current || row.fieldValue===undefined)return
           if(/^#?[a-f0-9]{6}$/i.test(text))body.patchParam(row.modelData,parseInt(text.replace("#",""),16))
           else body.host.message=qsTr("请填写六位十六进制色值")
          }
         }
        }
       }
       Component {
        id:choiceField
        WorkbenchComboBox {
         objectName:"terrainChoice_"+row.modelData
         model:row.choices||[];currentIndex:Number(row.fieldValue)
         onActivated:body.patchParam(row.modelData,currentIndex)
        }
       }
       Component {
        id:modeField
        WorkbenchComboBox {
         objectName:"pcgCombineMode";model:body.host.combineModes;currentIndex:Number(row.fieldValue)
         onActivated:body.patchParam("mode",currentIndex)
        }
       }
       Component {
        id:textField
        WorkbenchTextField {
         objectName:"pcgText_"+row.modelData
         maximumLength:row.modelData==="maskName"?32:32767
         text:typeof row.fieldValue==="object"?JSON.stringify(row.fieldValue):String(row.fieldValue??"")
         onEditingFinished:{
          if(!row.current || row.fieldValue===undefined)return
          try {
           const value=typeof row.fieldValue==="object"?JSON.parse(text):text
           if(text!==(typeof row.fieldValue==="object"?JSON.stringify(row.fieldValue):String(row.fieldValue)))
               body.patchParam(row.modelData,value)
          } catch(e){body.host.message=qsTr("参数格式错误：")+e}
         }
        }
       }
       Component {
        id:numberField
        WorkbenchSpinBox {
         readonly property var bounds:body.host.parameterBounds(row.kind,row.modelData,row.current?.parameters)
         readonly property real multiplier:["anchorX","anchorZ"].includes(row.modelData)?50:1000
         from:Math.round(bounds[0]*multiplier);to:Math.round(bounds[1]*multiplier)
         value:Math.round(Number(row.fieldValue??0)*multiplier)
         textFromValue:function(v){return String(v/multiplier)}
         valueFromText:function(t){return isFinite(Number(t))?Math.round(Number(t)*multiplier):value}
         stepSize:row.sensitivity.step;dragStep:row.sensitivity.drag
         dragQuantum:row.sensitivity.quantum;variableDrag:true
         objectName:"pcgParameter_"+row.modelData
         onScrubStarted:body.host.beginParameter()
         onScrubFinished:function(cancelled){body.host.finishParameter(cancelled)}
         onValueModified:body.patchParam(row.modelData,value/multiplier,scrubbing)
        }
       }
       Component {
        id:toggleField
        WorkbenchCheckBox {checked:!!row.fieldValue;text:qsTr("启用");onToggled:body.patchParam(row.modelData,row.option?Number(checked):checked)}
       }
       Component {
        id:referenceField
        ReferencePicker {
         objectName:"pcgRef_"+row.modelData
         selected:row.fieldValue||"";kind:row.material?"block":"structure"
         allowClear:!row.material
         onChosen:value=>body.patchParam(row.modelData,value)
        }
       }
       Component {
        id:weightsField
        ColumnLayout {
         id:weights
         readonly property bool blocks:row.modelData==="alternatives"
         readonly property string key:blocks?"block":"id"
         function change(i,field,value){
          const entries=JSON.parse(JSON.stringify(row.fieldValue||[]))
          if(i===entries.length)entries.push({weight:1})
          if(field)entries[i][field]=value
          else entries.splice(i,1)
          body.patchParam(row.modelData,entries)
         }
         Repeater {
          model:row.fieldValue||[]
          delegate:ColumnLayout {
           id:entry
           required property int index
           required property var modelData
           Layout.fillWidth:true
           ReferencePicker {
            objectName:"pcgWeighted_"+row.modelData+"_"+entry.index
            Layout.fillWidth:true;kind:weights.blocks?"block":"structure";selected:entry.modelData[weights.key]||""
            onChosen:value=>weights.change(entry.index,weights.key,value)
           }
           RowLayout {
            Label {text:qsTr("权重");color:Theme.secondary}
            WorkbenchTextField {
             Layout.fillWidth:true;text:String(entry.modelData.weight??1)
             validator:DoubleValidator{bottom:0;locale:"C"}
             onEditingFinished:{
              if(isFinite(Number(text)) && Number(text)>0 && Number(text)!==entry.modelData.weight)
               weights.change(entry.index,"weight",Number(text))
              else text=String(entry.modelData.weight??1)
             }
            }
            WorkbenchButton {text:qsTr("移除");onClicked:weights.change(entry.index,"",0)}
           }
          }
         }
         ReferencePicker {
          objectName:"pcgAddWeighted_"+row.modelData
          Layout.fillWidth:true;kind:weights.blocks?"block":"structure";label:weights.blocks?qsTr("添加材质"):qsTr("添加结构")
          onChosen:value=>weights.change(row.fieldValue.length,weights.key,value)
         }
        }
       }
      }
     }
}
