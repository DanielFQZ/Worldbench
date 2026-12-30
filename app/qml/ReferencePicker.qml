import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

Item {
    id: root
    property string kind:"block"
    property string choicePrefix:root.objectName+"Choice_"
    property string thumbnailName:"referenceImage-"+key
    property var controller:editor
    property bool compact:false
    signal opening()
    function open(){button.clicked()}
    property string selected:""
    property string excludeId:""
    property string filterKind:""
    property var excludedBlocks:[]
    property var blockOptions:[]
    property string blockName:""
    property var states:({})
    property bool configuring:false
    function configure(value) {
        const block=controller.materialReference(value)
        if(!block.options?.length)return
        blockName=block.name
        blockOptions=block.options
        const values={}
        for(const option of blockOptions)values[option.key]=option.value
        states=values
        configuring=true
    }
    function stateString() {
        return blockName+"["+Object.keys(states).map(k=>k+"="+states[k]).join(",")+"]"
    }
    property bool allowClear:false
    property var options:null
    property string version:""
    property bool allowManual:true
    property bool allowStates:allowManual
    property bool fullBlocksOnly:false
    property string label:""
    readonly property bool material:kind==="block"
    readonly property string key:material?selected.split("[")[0]:selected
    property int catalogRevision:0
    readonly property var swatch:{
        const revision=catalogRevision
        return controller && material && selected ? controller.materialReference(selected) : ({})
    }
    readonly property string collection:kind==="graph"?"graphs":kind==="riverProfile"?"riverProfiles":
                                        kind==="structure"?"assets":kind==="terrain"?"terrains":""
    readonly property bool assetReference:!!collection
    function accepts(a) {
        return !!a && a.id!==excludeId && (!filterKind||a.kind===filterKind) && a.collection===collection
    }
    readonly property var entries:material||!visible?[]:options||controller.referenceAssets.filter(a=>accepts(a))
    readonly property string browserId:assetReference&&visible?controller.selectedLibraryAsset:""
    readonly property var browserEntry:browserId?controller.libraryAssets.find(a=>a.id===browserId):null
    // Unlike the other fields, terrain bindings target a placed scene instance.
    // With several instances of one source, let the operator pick the exact one.
    readonly property var matches:!accepts(browserEntry)?[]:kind==="terrain"?
        entries.filter(a=>a.librarySourceId===browserId||a.id===browserId):entries.filter(a=>a.id===browserId)
    readonly property string location:kind==="terrain"?(active.librarySourceId||key):key
    function applySelection() {
        if(!matches.length || controller.commandBusy || controller.exportBusy)return
        if(matches.length>1){open();popup.instancesOnly=true;return}
        const id=matches[0].id
        if(kind!=="terrain" && !controller.prepareReferenceAsset(id,collection,filterKind))return
        chosen(id)
    }
    readonly property var active:(material?swatch:entries?.find(a=>a.id===key))||({})
    readonly property string caption:label||active.title||active.name||selected||
        (material?qsTr("选择材质"):kind==="graph"?qsTr("选择子图"):qsTr("选择结构"))
    signal chosen(string value)
    implicitHeight:compact?40:48
    implicitWidth:215
    Connections {target:root.controller || null;function onCatalogChanged(){root.catalogRevision++;if(popup.visible)popup.load()}}
    function pick(value) {
        // Loading an asset or rebuilding a lake can run a nested event loop.
        // Let the option finish its click before the popup releases its delegates.
        Qt.callLater(root.commitPick, value)
    }
    function commitPick(value) {
        if(!popup.visible)return
        if(!material && value) {
            const entry=entries.find(a=>a.id===value)
            if(!entry)return
            if(!options && !entry.loaded && !controller.prepareReferenceAsset(value,collection,filterKind))return
        }
        popup.close()
        chosen(value)
    }
    Button {
        id:button;objectName:root.objectName+"Button"
        anchors.fill:parent;anchors.rightMargin:actions.visible?actions.width+3:0
        hoverEnabled:true;padding:5
        Accessible.name:root.caption
        background:Rectangle {color:button.hovered?Theme.hover:Theme.field;radius:3;border.color:popup.visible?Theme.accent:Theme.border}
        contentItem:RowLayout {
            spacing:8
            ReferenceThumb {objectName:root.objectName+"Thumb";version:root.version;entry:root.active || ({});material:root.material;imageName:root.thumbnailName;Layout.preferredWidth:root.compact?28:36;Layout.preferredHeight:root.compact?28:36}
            ColumnLayout {
                spacing:1;Layout.fillWidth:true
                Label {text:root.caption;Layout.fillWidth:true;color:Theme.text;elide:Text.ElideRight}
                Label {visible:!root.compact;text:root.active?.subtitle||root.active?.folder||root.selected||qsTr("点击搜索");elide:Text.ElideMiddle;color:Theme.muted;font.pixelSize:10;Layout.fillWidth:true}
            }
            Label {text:"▾";color:Theme.secondary;Layout.rightMargin:3}
        }
        onClicked:{
            root.opening()
            popup.instancesOnly=false
            const p=button.mapToItem(popup.parent,0,0)
            popup.x=Math.max(6,Math.min(p.x,popup.parent.width-popup.width-6))
            popup.y=Math.max(6,Math.min(p.y+height+3,popup.parent.height-popup.height-6))
            root.configuring=false
            query.text=""
            state.text=root.selected
            popup.open()
        }
    }
    component ReferenceAction: Item {
        id:iconSlot
        required property Item picker
        required property string glyph
        required property string hint
        required property string tag
        required property bool available
        signal triggered()
        width:iconSlot.picker.width<190?22:26;height:iconSlot.picker.height
        HoverHandler {id:tipHover}
        ToolTip.visible:tipHover.hovered
        ToolTip.delay:350
        ToolTip.text:hint
        WorkbenchButton {
            id:iconButton
            objectName:iconSlot.picker.objectName+iconSlot.tag
            anchors.fill:parent
            flat:true;padding:0;leftPadding:0;rightPadding:0
            Accessible.name:iconSlot.hint
            enabled:iconSlot.available && !iconSlot.picker.controller.commandBusy && !iconSlot.picker.controller.exportBusy
            contentItem:Item {
                WorkbenchGlyph {
                    anchors.centerIn:parent
                    ink:!iconButton.enabled?Theme.disabled:iconButton.hovered?Theme.accent:Theme.secondary
                    kind:iconSlot.glyph
                }
            }
            onClicked:iconSlot.triggered()
        }
    }
    Row {
        id:actions
        visible:root.assetReference
        anchors.right:parent.right;anchors.verticalCenter:parent.verticalCenter
        spacing:1
        ReferenceAction {
            picker:root
            tag:"UseSelected";glyph:"applySelection"
            available:root.matches.length>0
            hint:!root.browserId?qsTr("应用选中 · 请先在资产浏览器中选中资产"):
                 !root.accepts(root.browserEntry)?qsTr("应用选中 · 此处不能引用选中的资产"):
                 !available?qsTr("应用选中 · 请先将该地形放入场景"):
                 root.matches.length>1?qsTr("应用选中 · 请选择对应的地形实例"):
                 qsTr("应用选中 · ")+(root.browserEntry?.name||"")
            onTriggered:root.applySelection()
        }
        ReferenceAction {
            picker:root
            tag:"Locate";glyph:"browseReference"
            available:!!root.location
            hint:qsTr("在资产浏览器中定位")
            onTriggered:Qt.callLater(root.controller.locateReferenceAsset,root.location,!!root.active.loaded || root.kind==="terrain")
        }
    }
    Popup {
        id:popup;objectName:root.objectName+"Popup"
        parent:Overlay.overlay;focus:true;padding:6;modal:true;dim:false
        width:Math.min(364,parent?parent.width-12:364)
        height:Math.min(430,parent?parent.height-12:430)
        background:MenuSurface {}
        property bool instancesOnly:false
        onInstancesOnlyChanged:if(visible)load()
        function load(){
            const term=query.text.trim().toLowerCase()
            results.model=root.material ? controller.blockCatalog(term).filter(m=>m.name!=="minecraft:air" && !root.excludedBlocks.includes(m.name) && (!root.fullBlocksOnly || m.full))
                :(instancesOnly?root.matches:root.entries).filter(a=>(a.name+" "+a.id+" "+(a.folder||"")+" "+(a.subtitle||"")).toLowerCase().includes(term))
            const selected=term?-1:results.model.findIndex(a=>(root.material?a.name:a.id)===root.key)
            results.currentIndex=selected>=0?selected:(results.count?0:-1)
            if(results.currentIndex>=0)results.positionViewAtIndex(results.currentIndex,ListView.Contain)
        }
        onOpened:{load();query.forceActiveFocus();query.selectAll()}
        onClosed:{delay.stop();results.model=[]}
        Timer {id:delay;interval:105;onTriggered:if(popup.visible)popup.load()}
        contentItem:ColumnLayout {
            spacing:6
            WorkbenchTextField {
                visible:!root.configuring
                id:query;objectName:root.objectName+"Search";Layout.fillWidth:true
                placeholderText:root.material?qsTr("搜索中文、拼音、首字母或方块 ID"):root.kind==="scene"?qsTr("搜索节点名称或坐标"):qsTr("搜索名称、目录或 ID")
                onTextChanged:if(popup.visible)delay.restart()
                Keys.onDownPressed:results.incrementCurrentIndex()
                Keys.onUpPressed:results.decrementCurrentIndex()
                onAccepted:{
                    if(delay.running){delay.stop();popup.load()}
                    if(results.currentIndex>=0) {
                        const row=results.model[results.currentIndex]
                        root.pick(root.material?row.name:row.id)
                    }
                }
            }
            ListView {
                visible:!root.configuring
                id:results;objectName:root.objectName+"Results";clip:true
                Layout.fillWidth:true;Layout.fillHeight:true
                boundsBehavior:Flickable.StopAtBounds
                ScrollBar.vertical:WorkbenchScrollBar {}
                delegate:ReferenceOption {
                    objectName:root.choicePrefix+code
                    material:root.material
                    width:results.width-13
                    selected:root.key===code
                    highlighted:ListView.isCurrentItem
                    showSettings:root.allowStates
                    showLocate:root.assetReference
                    canLocate:showLocate && !!code && !root.controller.commandBusy && !root.controller.exportBusy
                    onLocate:{
                        const terrain=root.kind==="terrain"
                        const targetId=terrain?(modelData.librarySourceId||code):code
                        const project=terrain||!!modelData.loaded
                        Qt.callLater(root.controller.locateReferenceAsset,targetId,project)
                        popup.close()
                    }
                    onClicked:root.pick(code)
                    onConfigure:root.configure(selected?root.selected:code)
                }
                Label {anchors.centerIn:parent;visible:!results.count;text:qsTr("没有匹配的结果");color:Theme.secondary}
            }
            ColumnLayout {
                visible:root.configuring;Layout.fillWidth:true;Layout.fillHeight:true
                RowLayout {
                    WorkbenchButton {text:qsTr("‹ 返回");flat:true;onClicked:{root.configuring=false;query.forceActiveFocus()}}
                    Label {text:qsTr("方块状态");font.bold:true;Layout.fillWidth:true}
                }
                Label {text:root.blockName;elide:Text.ElideMiddle;color:Theme.secondary;Layout.fillWidth:true}
                ListView {
                    Layout.fillWidth:true;Layout.fillHeight:true;clip:true;spacing:4;model:root.blockOptions
                    boundsBehavior:Flickable.StopAtBounds;ScrollBar.vertical:WorkbenchScrollBar {}
                    delegate:RowLayout {
                        required property var modelData
                        width:ListView.view.width-14;height:34
                        Label {text:modelData.key;Layout.fillWidth:true;elide:Text.ElideRight}
                        WorkbenchComboBox {
                            objectName:root.objectName+"State_"+modelData.key
                            Layout.preferredWidth:146;model:modelData.values
                            currentIndex:modelData.values.indexOf(root.states[modelData.key])
                            onActivated:{
                                const next=Object.assign({},root.states)
                                next[modelData.key]=currentText
                                root.states=next
                            }
                        }
                    }
                }
                Label {text:root.stateString();Layout.fillWidth:true;wrapMode:Text.WrapAnywhere;color:Theme.muted;font.pixelSize:11}
                WorkbenchButton {objectName:root.objectName+"ApplyState";text:qsTr("应用方块状态");primary:true;Layout.fillWidth:true;onClicked:root.pick(root.stateString())}
            }
            RowLayout {
                visible:root.material&&root.allowManual&&!root.configuring
                Layout.fillWidth:true
                WorkbenchTextField {
                    id:state;Layout.fillWidth:true;placeholderText:qsTr("方块 ID 或完整方块状态")
                    text:root.selected
                    onAccepted:if(text.trim())root.pick(text.trim())
                }
                WorkbenchButton {text:qsTr("应用");enabled:!!state.text.trim();onClicked:root.pick(state.text.trim())}
            }
            WorkbenchButton {text:qsTr("清除引用");visible:root.allowClear&&!root.configuring;onClicked:root.pick("")}
        }
    }
}
