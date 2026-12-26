import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as FileDialogs
import "Theme.js" as Theme

Item {
    id: root
    required property var host
    required property var board
    property var saved:[]
    property var draft:null
    property var external:[]
    property var candidates:[]
    property var exposed:[]
    property var aliases:({})
    property var inputNames:({})
    function renameField(input,key,value) {
        const next=Object.assign({},input?inputNames:aliases)
        next[key]=value.trim()
        if(input)inputNames=next
        else aliases=next
    }
    function named(row,names){return Object.assign({},row,{label:names[row.key]||row.label})}
    Connections {target:editor;function onMacroLibraryChanged(){root.refresh()}}
    property var selectedIds:[]
    property var current:null
    property string status:""
    readonly property var currentNode:host.node(host.detailId)
    function refresh() { saved=editor.graphMacros(host.terrainMode) }
    Component.onCompleted:refresh()
    Connections {target:host;function onTerrainModeChanged(){root.refresh()}}
    function preset(id,name,description,op,params,last,lastParams,fieldKeys) {
        const first={id:"base",type:op,parameters:Object.assign({uiX:0,uiY:0},params)}
        const second={id:"finish",type:last,parameters:Object.assign({uiX:248,uiY:0},lastParams)}
        const fields=fieldKeys.map((p,i)=>({node:p[0],param:p[1],label:p[2],key:"m"+i}))
        return {id:id,version:1,terrain:host.terrainMode,name:name,description:description,
            nodes:[first,second],result:"finish",connections:[{fromNode:"base",fromPort:"value",toNode:"finish",toPort:"value"}],
            inputs:[{node:"base",port:"value",key:"in0",label:qsTr("输入")}],fields:fields}
    }
    readonly property var presets:host.terrainMode?[
        preset("builtin-mask",qsTr("山体软选区"),qsTr("将输入蒙版裁为椭圆，平滑边界。接到实例蒙版输出。"),"isolate",
            {centerX:.5,centerZ:.5,radiusX:.35,radiusZ:.35,feather:.25},"blur",{radius:2},
            [["base","centerX",qsTr("中心 X")],["base","centerZ",qsTr("中心 Z")],["base","radiusX",qsTr("横向半径")],["base","radiusZ",qsTr("纵向半径")],["base","feather",qsTr("羽化")],["finish","radius",qsTr("平滑半径")]]),
        preset("builtin-level",qsTr("山峰提取"),qsTr("保留高于阈值的山体，重映射高度并柔化边界。"),"levels",
            {inMin:.35,inMax:1,outMin:0,outMax:1,extend:0},"blur",{radius:2},
            [["base","inMin",qsTr("最低高度")],["base","inMax",qsTr("最高高度")],["finish","radius",qsTr("平滑半径")]])
    ]:[
        preset("builtin-gate",qsTr("柔和区间"),qsTr("按数值范围生成有柔和边缘的蒙版。"),"range",
            {min:.35,max:.85,feather:.12},"curve",{exponent:1.4},
            [["base","min",qsTr("下限")],["base","max",qsTr("上限")],["base","feather",qsTr("羽化")],["finish","exponent",qsTr("对比度")]]),
        preset("builtin-balance",qsTr("强度映射"),qsTr("将输入拉伸到目标强度范围并限制为 0–1。"),"remap",
            {inMin:0,inMax:1,outMin:.15,outMax:.9},"clamp",{min:0,max:1},
            [["base","inMin",qsTr("输入下限")],["base","inMax",qsTr("输入上限")],["base","outMin",qsTr("输出下限")],["base","outMax",qsTr("输出上限")]])
    ]
    function sensitivity(node,key) {
        let current=node, param=key
        while(current?.type==="macro") {
            const definition=current.parameters.definition
            const field=definition.fields.find(f=>f.key===param)
            if(!field)break
            current=definition.nodes.find(n=>n.id===field.node)
            param=field.param
        }
        return host.stepFor(param,current?.type||"")
    }
    function parameters(def) {
        const params={definition:def}
        for(const f of def.fields)params[f.key]=def.nodes.find(n=>n.id===f.node).parameters[f.param]
        return params
    }
    function display(def) {
        if(!def || !def.id?.startsWith("builtin-"))return def
        return presets.find(p=>p.id===def.id)||def
    }
    function spec(def) {
        const translated=display(def)
        return {type:"macro",name:translated.name,description:translated.description||qsTr("可展开的节点宏"),category:"宏",
            inputs:def.inputs.map(p=>p.key),parameters:parameters(def)}
    }
    readonly property var types:presets.concat(saved).map(d=>spec(d))
    function showLibrary() {refresh();board.showMenu(Qt.point(22,20),null,null,false,"宏")}
    function open() {
        const ids=board.picked.slice(), chosen=new Set(ids)
        const g=host.clone()
        const nodes=g.nodes.filter(n=>chosen.has(n.id))
        if (!nodes.length || nodes.some(n=>n.type.startsWith("output_"))) {
            host.message=qsTr("请选择要组合的节点，把输出节点留在外面。")
            return
        }
        const outgoing=g.connections.filter(c=>chosen.has(c.fromNode)&&!chosen.has(c.toNode))
        const exits=Array.from(new Set(outgoing.map(c=>c.fromNode)))
        if(exits.length>1) {host.message=qsTr("同一宏只能向外输出一个字段，请把其他分支留在宏外");return}
        const internal=g.connections.filter(c=>chosen.has(c.fromNode)&&chosen.has(c.toNode))
        const sinks=nodes.filter(n=>!internal.some(c=>c.fromNode===n.id))
        if(sinks.length!==1 || (exits.length && exits[0]!==sinks[0].id)){
            host.message=qsTr("请选择汇入同一个结果的节点，保留一个输出")
            return
        }
        const result=sinks[0].id, origin=board.position(result), inputs=[],fields=[]
        let i=0
        for(const node of nodes) {
            const type=host.nodeSpec(node)
            node.parameters=Object.assign({},type.parameters,node.parameters)
            const pos=board.position(node.id)
            node.parameters.uiX=Math.round(pos.x-origin.x)
            node.parameters.uiY=Math.round(pos.y-origin.y)
            const label=type.name+" "+(++i)
            for(const socket of type.inputs) {
                if(internal.some(c=>c.toNode===node.id && c.toPort===socket))continue
                const inherited=node.parameters.definition?.inputs.find(p=>p.key===socket)
                const title=inherited?.label||({value:qsTr("输入"),a:"A",b:"B",t:qsTr("权重"),mask:qsTr("遮罩"),guide:qsTr("引导")})[socket]||socket
                inputs.push({node:node.id,port:socket,key:"in"+inputs.length,label:label+" · "+title})
            }
            for(const key of Object.keys(node.parameters)) {
                if(["uiX","uiY","mode","rawGradient","extend","linear"].includes(key) ||
                    typeof node.parameters[key]!=="number" || g.connections.some(c=>c.toNode===node.id&&c.toPort===key))continue
                const inherited=node.parameters.definition?.fields.find(p=>p.key===key)
                fields.push({node:node.id,param:key,key:"m"+fields.length,label:label+" · "+(inherited?.label||host.paramName(key))})
            }
        }
        if(inputs.length>32){host.message=qsTr("输入端口超过 32 个，请缩小选区");return}
        root.selectedIds=ids
        root.draft={terrain:host.terrainMode,nodes:nodes,connections:internal,result:result,inputs:inputs,fields:[]}
        root.aliases={}
        root.inputNames={}
        root.candidates=fields
        root.exposed=fields.slice(0,8).map(f=>f.key)
        root.status=""
        titleField.text=host.nodeSpec(sinks[0]).name.slice(0,62)+qsTr("组合")
        noteField.text=""
        saveToLibrary.checked=true
        create.open()
        titleField.forceActiveFocus()
        titleField.selectAll()
    }
    function pack() {
        if(exposed.length>128){status=qsTr("最多公开 128 个参数，请取消部分勾选");return}
        const body=Object.assign({},draft,{name:titleField.text.trim(),description:noteField.text.trim(),
            inputs:draft.inputs.map(f=>named(f,inputNames)),
            fields:candidates.filter(f=>exposed.includes(f.key)).map(f=>named(f,aliases))})
        const response=editor.createGraphMacro({terrain:host.terrainMode,definition:body})
        if(response.error){status=response.error;return}
        const def=response.definition
        const graph=host.clone(),anchor=board.position(def.result),ids=selectedIds,chosen=new Set(ids)
        const links=[]
        for(const link of graph.connections) {
            if(chosen.has(link.fromNode) && chosen.has(link.toNode))continue
            if(chosen.has(link.toNode)) {
                const input=def.inputs.find(p=>p.node===link.toNode && p.port===link.toPort)
                if(!input){status=qsTr("连线已变化，请重新选择");return}
                link.toNode=def.result
                link.toPort=input.key
            }
            links.push(link)
        }
        graph.connections=links
        graph.nodes=graph.nodes.filter(n=>!chosen.has(n.id))
        graph.nodes.push({id:def.result,type:"macro",parameters:Object.assign(parameters(def),{uiX:anchor.x,uiY:anchor.y})})
        if(!host.save(graph)){status=host.message||qsTr("无法创建宏");return}
        const stored=saveToLibrary.checked && editor.storeGraphMacro(def,false)
        board.choose([def.result]);create.close()
        host.message=qsTr("已封装 ")+ids.length+qsTr(" 个节点")+(stored?qsTr(" · 已存入本机宏库"):qsTr(" · 仅保存在图中"))
    }
    function unpack(id) {
        const before=host.clone()
        const response=editor.createGraphMacro({terrain:host.terrainMode,graph:before,expand:id})
        if(response.error){host.message=response.error;return}
        if(host.save(response.graph)){
            const ids=response.graph.nodes.filter(n=>n.id===id||!before.nodes.some(m=>m.id===n.id)).map(n=>n.id)
            board.choose(ids);board.frame(true)
            host.message=qsTr("宏已展开 · Ctrl+Z 恢复")
        }
    }
    function snapshot(node) {
        const def=JSON.parse(JSON.stringify(node.parameters.definition))
        for(const f of def.fields) {
            const params=def.nodes.find(n=>n.id===f.node).parameters
            if(node.parameters[f.key]!==undefined)params[f.param]=node.parameters[f.key]
        }
        return def
    }
    function exportNode(id) {
        const node=host.node(id)
        if(!node || node.type!=="macro")return
        current=snapshot(node)
        exchange.fileMode=FileDialogs.FileDialog.SaveFile
        exchange.currentFolder=editor.dialogFolder("graphMacros")
        exchange.open()
    }
    function importFile(){
        exchange.fileMode=FileDialogs.FileDialog.OpenFile
        exchange.currentFolder=editor.dialogFolder("graphMacros")
        exchange.open()
    }
    FileDialogs.FileDialog {
        id:exchange
        title:fileMode===FileDialogs.FileDialog.OpenFile?qsTr("导入到本机宏库"):qsTr("导出宏及当前参数")
        nameFilters:[qsTr("Worldbench 宏 (*.wbmacro)")];defaultSuffix:"wbmacro"
        onAccepted:{
            editor.rememberDialogFolder("graphMacros",selectedFile)
            if(fileMode===FileDialogs.FileDialog.SaveFile){
                if(editor.exportGraphMacro(root.current,selectedFile))root.host.message=qsTr("已导出 ")+root.current.name
            }else{
                const reply=editor.importGraphMacro(selectedFile,root.host.terrainMode)
                if(reply.error){root.host.message=reply.error;return}
                root.host.message=qsTr("已导入 ")+reply.definition.name
                root.showLibrary()
            }
        }
    }
    function storeCopy(node) {
        if(!node || node.type!=="macro")return
        const def=snapshot(node)
        current=def
        copyName.text=def.name
        saveCopy.open()
    }
    function forget(def) {current=def;remove.open()}
    Dialog {
        id:create;objectName:"createMacroDialog";modal:true;parent:Overlay.overlay
        anchors.centerIn:parent;width:Math.min(480,parent?parent.width-20:480)
        height:Math.min(340+Math.min(8,root.candidates.length+(root.draft?.inputs.length||0))*38,parent?parent.height-20:600);title:qsTr("创建节点宏")
        background:Rectangle {radius:5;color:Theme.panel;border.color:Theme.border}
        contentItem:ColumnLayout {
            spacing:9
            WorkbenchTextField {id:titleField;objectName:"macroTitle";Layout.fillWidth:true;maximumLength:64;placeholderText:qsTr("宏名称")}
            WorkbenchTextField {id:noteField;Layout.fillWidth:true;maximumLength:180;placeholderText:qsTr("用途和接线说明（可选）")}
            Label {text:(root.draft?.nodes.length||0)+qsTr(" 个节点   ·   ")+(root.draft?.inputs.length||0)+qsTr(" 个输入   ·   1 个输出");color:Theme.secondary}
            RowLayout {
                Label {text:qsTr("输入端口和公开参数");font.bold:true;Layout.fillWidth:true}
                WorkbenchButton {text:qsTr("全选");flat:true;onClicked:root.exposed=root.candidates.map(c=>c.key)}
                WorkbenchButton {text:qsTr("清空");flat:true;onClicked:root.exposed=[]}
            }
            ListView {
                Layout.fillWidth:true;Layout.fillHeight:true;clip:true
                model:(root.draft?.inputs||[]).concat(root.candidates)
                boundsBehavior:Flickable.StopAtBounds;ScrollBar.vertical:WorkbenchScrollBar {}
                delegate:RowLayout {
                    id:parameter
                    required property var modelData
                    readonly property bool input:modelData.key.startsWith("in")
                    width:ListView.view.width-15;height:38
                    WorkbenchGlyph {visible:parameter.input;kind:"输入";ink:Theme.accent;Layout.preferredWidth:23}
                    WorkbenchCheckBox {
                        visible:!parameter.input
                        checked:root.exposed.includes(modelData.key)
                        Accessible.name:modelData.label
                        onToggled:root.exposed=checked?root.exposed.concat([modelData.key]):root.exposed.filter(k=>k!==modelData.key)
                    }
                    Label {
                        text:modelData.label;Layout.fillWidth:true;elide:Text.ElideRight
                        ToolTip.visible:truncated && labelHover.hovered;ToolTip.text:text
                        HoverHandler{id:labelHover}
                    }
                    WorkbenchTextField {
                        objectName:"macroAlias_"+modelData.key
                        Layout.preferredWidth:150;maximumLength:40
                        enabled:parameter.input||root.exposed.includes(modelData.key)
                        placeholderText:parameter.input?qsTr("端口名称"):qsTr("参数别名")
                        text:(parameter.input?root.inputNames:root.aliases)[modelData.key]||""
                        onTextEdited:root.renameField(parameter.input,modelData.key,text)
                    }
                }
                Label {anchors.centerIn:parent;visible:!parent.count;text:qsTr("没有可公开的数值参数");color:Theme.secondary}
            }
            WorkbenchCheckBox {id:saveToLibrary;text:qsTr("保存到本机宏库，跨工程复用");checked:true}
            Label {visible:!!root.status;text:root.status;color:Theme.warning;Layout.fillWidth:true;wrapMode:Text.WordWrap}
            RowLayout {
                Item{Layout.fillWidth:true}
                WorkbenchButton{text:qsTr("取消");onClicked:create.close()}
                WorkbenchButton{objectName:"confirmMacro";text:qsTr("创建宏");primary:true;enabled:!!titleField.text.trim();onClicked:root.pack()}
            }
        }
    }
    Dialog {
        id:saveCopy;title:qsTr("保存当前参数到宏库");modal:true;parent:Overlay.overlay;anchors.centerIn:parent;width:360
        contentItem:ColumnLayout {
            WorkbenchTextField {id:copyName;maximumLength:64;Layout.fillWidth:true}
            RowLayout {
                Item{Layout.fillWidth:true}
                WorkbenchButton {text:qsTr("取消");onClicked:saveCopy.close()}
                WorkbenchButton {
                    text:qsTr("另存");primary:true;enabled:!!copyName.text.trim()
                    onClicked:{
                        const body=Object.assign({},root.current,{name:copyName.text.trim()})
                        const out=editor.createGraphMacro({terrain:host.terrainMode,definition:body})
                        if(out.definition && editor.storeGraphMacro(out.definition,false)){root.refresh();saveCopy.close()}
                    }
                }
            }
        }
    }
    Dialog {
        id:remove;title:qsTr("从本机宏库移除");modal:true;parent:Overlay.overlay;anchors.centerIn:parent;width:340
        contentItem:ColumnLayout {
            Label {text:qsTr("移除“")+(root.current?.name||"")+qsTr("”？已放入工程的宏仍可使用。");wrapMode:Text.WordWrap;Layout.fillWidth:true}
            RowLayout {
                Item {Layout.fillWidth:true}
                WorkbenchButton {text:qsTr("取消");onClicked:remove.close()}
                WorkbenchButton {text:qsTr("移除");onClicked:{editor.removeGraphMacro(root.current.id);root.refresh();remove.close()}}
            }
        }
    }
}
