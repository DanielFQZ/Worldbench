import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

OutlinerList {
    id: list
    objectName: "sceneNodeList"
    model: ListModel { id: rows }
    property var collapsed: Object.create(null)
    property var groups: []
    property var sources: Object.create(null)
    property var owners: Object.create(null)
    property var members: Object.create(null)
    property var order: []
    property string scope: ""
    property string locatedId: ""
    property string pendingReveal: ""
    signal revealRequested(string id)
    property int shortcutRevision: 0
    readonly property var selection: Array.from(editor.selectedNodes)
    readonly property var picked: new Set(selection)
    readonly property bool editable: !editor.commandBusy && !editor.exportBusy && !editor.shortcutRecording
    function shortcut(action) {
        shortcutRevision
        return editor.shortcutLabel(editor.shortcut(action))
    }
    function toggle(id) {
        const next=Object.assign(Object.create(null),collapsed)
        next[id]=!next[id]
        collapsed=next
        refreshNodes()
    }
    function instance(n) {
        return n && ["heightmap","pcg-volume","asset-instance"].includes(n.kind)
    }
    function groupable(n) {
        return instance(n) || (n && n.kind==="terrain" && n.id!=="terrain-foundation")
    }
    function refreshNodes() {
        const key=JSON.stringify([editor.projectPath,editor.activeSceneId])
        if(scope!==key) {
            scope=key
            collapsed=Object.create(null)
            anchorId=""
            pendingReveal=""
            locatedId=""
            context.close()
            rename.close()
        }
        const nodes=editor.sceneNodesSnapshot()
        const map=Object.create(null), byMember=Object.create(null), live=Object.create(null)
        for(const n of nodes) map[n.id]=n
        groups=editor.outlineGroups()
        for(const g of groups) {
            const valid=g.members.filter(id=>groupable(map[id]))
            if(!valid.length)continue
            live[g.id]=valid
            for(const id of valid)byMember[id]=g
        }
        sources=map
        members=live
        owners=byMember
        const added=new Set(), visibleIds=[]
        let index=0
        function append(n,depth,folder) {
            const row={nodeId:n.id,nodeName:folder ? n.name+"  ("+live[n.id].length+")" : n.name.trim(),
                nodeKind:folder ? "folder" : n.kind, nodeVisible:folder || !!n.visible, nodeActive:!!n.active,
                nodeGlyph:folder ? "folder" : n.glyph||"scene", nodeDepth:depth,
                nodeBranch:folder || n.kind==="road-network" || n.kind==="water-system" || n.id==="environment"}
            if(!folder)visibleIds.push(n.id)
            if(index===rows.count)rows.append(row)
            else {
                const current=rows.get(index)
                if(current.nodeId!==n.id)rows.set(index,row)
                else for(const k in row)if(current[k]!==row[k])rows.setProperty(index,k,row[k])
            }
            ++index
        }
        for(const n of nodes) {
            if(n.parent && collapsed[n.parent])continue
            const owner=byMember[n.id]
            if(!owner)append(n,n.parent ? 1 : 0,false)
            else if(!added.has(owner.id)){
                added.add(owner.id)
                append(owner,0,true)
                if(!collapsed[owner.id])for(const id of live[owner.id])append(map[id],1,false)
            }
        }
        if(rows.count>index)rows.remove(index,rows.count-index)
        order=visibleIds
    }
    function selectRow(id,modifiers) {
        const ctrl=!!(modifiers & Qt.ControlModifier)
        const shift=!!(modifiers & Qt.ShiftModifier)
        const folder=members[id]
        if(folder) {
            const remove=ctrl && folder.every(v=>picked.has(v))
            const keep=ctrl ? selection.filter(v=>!folder.includes(v)) : []
            editor.selectSceneNodes(remove ? keep : keep.concat(folder))
            anchorId=folder[0]
        } else if(shift) {
            const ids=rangeTo(order,id,editor.selectedNode)
            const set=new Set(ids)
            editor.selectSceneNodes(ctrl ? selection.filter(v=>!set.has(v)).concat(ids) : ids)
        } else {
            anchorId=id
            editor.selectSceneNode(id,ctrl)
        }
    }
    function showMenu(id, y) {
        const folder=members[id]
        if(id && (folder || !picked.has(id)))selectRow(id,0)
        context.fromViewport=false
        context.target=id
        context.popupBeside(list,y)
    }
    function showViewportMenu(id, view, position) {
        // The viewport already resolved the selection. Look up the exact hit,
        // even when a different member of the selection is active.
        refreshNodes()
        if(!sources[id] || !picked.has(id))return
        context.fromViewport=true
        context.target=id
        context.popup(view,position.x,position.y)
    }
    function revealRow(id) {
        if(!sources[id])return
        const parentId=owners[id]?.id || sources[id].parent
        if(parentId && collapsed[parentId])toggle(parentId)
        pendingReveal=id
        Qt.callLater(positionTarget)
    }
    function positionTarget() {
        if(!pendingReveal || !visible || width<=0 || height<=0)return
        const id=pendingReveal
        pendingReveal=""
        for(let i=0;i<rows.count;++i) {
            if(rows.get(i).nodeId!==id)continue
            cancelFlick()
            forceLayout()
            positionViewAtIndex(i,ListView.Center)
            locatedId=id
            clearLocation.restart()
            return
        }
    }
    onVisibleChanged: if(visible && pendingReveal)Qt.callLater(positionTarget)
    onWidthChanged: if(pendingReveal)Qt.callLater(positionTarget)
    onHeightChanged: if(pendingReveal)Qt.callLater(positionTarget)
    Timer {
        id: clearLocation
        interval: 1800
        onTriggered: list.locatedId=""
    }
    function store(next) {
        if(editor.setOutlineGroups(next))refreshNodes()
    }
    function regroup(create) {
        const selected=new Set(selection)
        const next=groups.map(g=>({id:g.id,name:g.name,members:g.members.filter(v=>!selected.has(v))}))
                         .filter(g=>g.members.length)
        if(create) {
            let number=1
            while(next.some(g=>g.name===qsTr("分组 %1").arg(number)))++number
            next.push({id:"outline-group-"+Date.now()+"-"+Math.floor(Math.random()*1000000),
                       name:qsTr("分组 %1").arg(number),members:selection.slice()})
        }
        store(next)
    }
    Component.onCompleted: refreshNodes()
    Connections {
        target: editor
        function onChanged() { Qt.callLater(list.refreshNodes) }
        function onLayoutRestored() { list.refreshNodes() }
        function onProjectScenesChanged() { Qt.callLater(list.refreshNodes) }
        function onShortcutsChanged() { list.shortcutRevision++ }
    }
    delegate: OutlinerRow {
        required property string nodeId
        required property string nodeName
        required property string nodeKind
        required property string nodeGlyph
        required property bool nodeVisible
        required property bool nodeActive
        required property int nodeDepth
        required property bool nodeBranch
        readonly property bool folder: nodeKind==="folder"
        objectName: "outline_"+nodeId
        width: list.rowWidth
        enabled: !editor.regionBusy
        text: nodeName
        glyph: nodeGlyph
        depth: nodeDepth
        branch: nodeBranch
        expanded: !list.collapsed[nodeId]
        located: list.locatedId===nodeId
        highlighted: folder ? !!list.members[nodeId]?.every(id=>list.picked.has(id)) : list.picked.has(nodeId)
        ink: nodeKind==="environment" ? Theme.warning : nodeActive || folder || list.instance(list.sources[nodeId]) ?
             Theme.accent : nodeKind.startsWith("road-") ? "#ebc598" : nodeKind.startsWith("water-") ? "#89cde5" : Theme.secondary
        shown: nodeVisible
        showEye: !folder
        eyeName: "eye_"+nodeId
        eyeEnabled: !editor.assetBusy && nodeId!=="terrain-foundation" && nodeId!=="scene-sea"
        eyeHint: nodeKind==="environment" ? (shown ? qsTr("关闭此预览效果") : qsTr("开启此预览效果")) :
                 (shown ? qsTr("隐藏（同时停用生成）") : qsTr("显示并启用"))
        onSelectedWith: modifiers=>list.selectRow(nodeId,modifiers)
        onMenuRequested: list.showMenu(nodeId, mapToItem(list,0,height/2).y)
        onExpansionRequested: list.toggle(nodeId)
        onVisibilityRequested: editor.setNodeVisible(nodeId,!nodeVisible)
    }
    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: eventPoint=>{
            if(list.indexAt(eventPoint.position.x,eventPoint.position.y+list.contentY)<0){
                list.showMenu("",eventPoint.position.y)
            }
        }
    }
    WorkbenchMenu {
        id: context
        objectName: "outlineMenu"
        property string target: ""
        property bool fromViewport: false
        readonly property var source: list.sources[target]
        readonly property var folder: list.groups.find(g=>g.id===target) || null
        readonly property bool applicable: list.editable && list.selection.length>0 &&
                                           (folder!==null || list.picked.has(target))
        readonly property bool transferable: applicable && list.selection.every(id=>list.instance(list.sources[id]))
        ContextAction {
            objectName: "outlineCopy"
            glyph: "copy"
            text: qsTr("复制")
            enabled: context.transferable
            shortcutText: list.shortcut("copyObjects")
            onTriggered: editor.copyInstances(false)
        }
        ContextAction {
            objectName: "outlineCut"
            glyph: "cut"
            text: qsTr("剪切")
            enabled: context.transferable
            shortcutText: list.shortcut("cutObjects")
            onTriggered: editor.copyInstances(true)
        }
        ContextAction {
            objectName: "outlinePaste"
            glyph: "paste"
            text: qsTr("粘贴")
            enabled: list.editable && editor.canPasteInstances
            shortcutText: list.shortcut("pasteObjects")
            onTriggered: editor.pasteInstances()
        }
        MenuSeparator {}
        ContextAction {
            objectName: "outlineGroup"
            glyph: "folder"
            text: qsTr("分组")
            enabled: context.applicable && !context.folder && list.selection.every(id=>list.groupable(list.sources[id]))
            onTriggered: list.regroup(true)
        }
        ContextAction {
            objectName: "outlineRename"
            glyph: "edit"
            text: qsTr("重命名分组…")
            enabled: list.editable && !!context.folder
            onTriggered: {
                rename.groupId=context.folder.id
                groupName.text=context.folder.name
                rename.open()
            }
        }
        ContextAction {
            objectName: "outlineUngroup"
            glyph: "graphGroup"
            text: context.folder ? qsTr("解散分组") : qsTr("移出分组")
            enabled: context.applicable && list.selection.some(id=>!!list.owners[id])
            onTriggered: {
                if(context.folder)list.store(list.groups.filter(g=>g.id!==context.target))
                else list.regroup(false)
            }
        }
        MenuSeparator {}
        ContextAction {
            objectName: "viewportLocateOutline"
            glyph: "focus"
            text: qsTr("在大纲中定位")
            visible: context.fromViewport
            height: visible ? implicitHeight : 0
            enabled: visible && !!context.source
            onTriggered: list.revealRequested(context.target)
        }
        ContextAction {
            objectName: "outlineLocate"
            glyph: "search"
            text: qsTr("在资产浏览器中定位")
            enabled: list.editable && !!context.source?.assetId
            onTriggered: editor.locateReferenceAsset(context.source.assetId,true)
        }
        ContextAction {
            objectName: "outlineDelete"
            glyph: "trash"
            text: qsTr("删除")
            shortcutText: list.shortcut("deleteTerrain")
            enabled: context.applicable && !context.folder && list.selection.length===1 &&
                     (editor.terrainDetails.valid || (editor.creationDetails.valid && editor.creationDetails.kind!=="waterSystems") ||
                     (editor.layerDetails.id===context.target && editor.layerDetails.removable))
            onTriggered: editor.deleteSceneNode()
        }
    }
    Dialog {
        id: rename
        property string groupId
        title: qsTr("重命名分组…")
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        width: 360
        standardButtons: Dialog.Ok | Dialog.Cancel
        WorkbenchTextField {
            id: groupName
            width: 320
            maximumLength: 96
            onAccepted: rename.accept()
        }
        onOpened: {groupName.forceActiveFocus();groupName.selectAll()}
        onAccepted: {
            const name=groupName.text.trim()
            if(name)list.store(list.groups.map(g=>g.id===groupId ? {id:g.id,name:name,members:g.members} : g))
        }
    }
}
