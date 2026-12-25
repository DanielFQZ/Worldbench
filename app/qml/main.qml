import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import com.kdab.dockwidgets 2.0 as KDDW

ApplicationWindow {
    id: win
    width: 1440; height: 900; minimumWidth: 500; minimumHeight: 420
    visible: true
    readonly property string productLabel: ("Worldbench " + Qt.application.version).trim()
    title: projectHubOpen ? productLabel : (editor.modified ? "● " : "") + editor.projectName + " — " + productLabel
    flags: Qt.platform.os === "windows" ? Qt.FramelessWindowHint | Qt.Window : Qt.Window
    color: Theme.window
    font.family: "Microsoft YaHei UI"; font.pixelSize: 13
    palette.window: Theme.panel; palette.windowText: Theme.text
    palette.base: Theme.field; palette.alternateBase: Theme.raised
    palette.text: Theme.text; palette.button: Theme.raised; palette.buttonText: Theme.text
    palette.placeholderText: Theme.muted
    palette.highlight: Theme.selectionHover; palette.highlightedText: Theme.text
    palette.light: Theme.border; palette.midlight: Theme.raised; palette.mid: Theme.border; palette.dark: Theme.field; palette.shadow: Theme.divider
    ListModel { id: openTabs }
    property string activeId: ""
    property bool projectHubOpen:false
    readonly property bool inScene: activeId === "" && !projectHubOpen
    readonly property int openAssetCount: openTabs.count
    property var catalog: editor.libraryAssets
    readonly property var activeAsset: catalog.find(a => a.id === activeId) || {}
    property var editorSplit
    property var browserSplit
    readonly property bool alongside: !!activeId && !!editorSplit && editorSplit.mode!=="home"
    readonly property bool sceneVisible: inScene || (alongside && !projectHubOpen)
    readonly property bool sceneInput: inScene || (sceneVisible && !editorSplit.panelFocused)
    readonly property var renderViewport: sceneInput ? editor.cameraController :
                                         (editorSplit?.assetViewport ?? (sceneVisible ? editor.cameraController : null))
    function openRendererSettings() {
        settingsContent.page = "performance"
        settingsDialog.open()
    }
    function arrange(id,edge) {
        if(id) activate(id)
        if(editorSplit && activeId) editorSplit.place(edge)
    }
    property bool restoreSceneDock: true
    readonly property bool compactScene: width < (toolSettings.visible ? 950 : 750)
    property bool autoClosedDock: false
    onCompactSceneChanged: {
        if (!worldDock || !worldDock.dockWidget) return
        if (compactScene && worldDock.isOpen && !worldDock.isFloating) {
            autoClosedDock = true
            worldDock.close()
        } else if (!compactScene && autoClosedDock && !activeId) {
            autoClosedDock = false
            worldDock.open()
        }
    }
    function activate(id) {
        if (!id && editorSplit && editorSplit.mode!=="home") editorSplit.place("home")
        if (activeId === id) {
            if (id && editorSplit && editorSplit.floating) editorSplit.place("float")
            return
        }
        if (inScene && id) restoreSceneDock = autoClosedDock || worldDock.isOpen
        activeId = id
        if (activeAsset.kind === "terrain") editor.selectedNode = id
        if (id && worldDock.isOpen) worldDock.close()
        else if (!id && restoreSceneDock) {
            autoClosedDock = compactScene
            if (!compactScene) worldDock.open()
        }
    }
    function openAsset(id) {
        const asset = editor.libraryAssets.find(a => a.id === id)
        if (!asset || !editor.prepareLibraryAsset(id)) return
        for (let i=0; i<openTabs.count; ++i)
            if (openTabs.get(i).assetId === id) { activate(id); tabStrip.positionViewAtIndex(i,ListView.Contain); return }
        openTabs.append({assetId:id,caption:asset.name,assetKind:asset.kind||"open"})
        activate(id)
        tabStrip.positionViewAtEnd()
    }
    property string pendingAssetClose: ""
    property bool approvingAssetClose:false
    function closeTab(id) {
        if(!approvingAssetClose && editor.structureEditor.isModified(id)){pendingAssetClose=id;assetUnsaved.open();return}
        editor.structureEditor.discard(id)
        for (let i=0; i<openTabs.count; ++i) {
            if (openTabs.get(i).assetId !== id) continue
            if (activeId === id) activate("")
            openTabs.remove(i)
            break
        }
    }
    function syncTabs() {
        for (let i=openTabs.count-1; i>=0; --i) {
            const tab=openTabs.get(i)
            const asset=catalog.find(a => a.id === tab.assetId)
            if (!asset) closeTab(tab.assetId)
            else if (asset.name !== tab.caption) openTabs.setProperty(i,"caption",asset.name)
        }
    }
    MessageDialog {
        id:assetUnsaved;title:qsTr("保存建筑草稿？");text:qsTr("此资产有未保存的部件、枢轴或开口修改。");buttons:MessageDialog.Save|MessageDialog.Discard|MessageDialog.Cancel
        onButtonClicked:function(button,role){
            if(button===MessageDialog.Cancel)return
            if(button===MessageDialog.Save){editor.structureEditor.open(win.pendingAssetClose);if(!editor.structureEditor.save())return}
            win.approvingAssetClose=true;win.closeTab(win.pendingAssetClose);win.approvingAssetClose=false
        }
    }
    MessageDialog {
        id:allAssetsUnsaved;title:qsTr("保存建筑草稿？");text:qsTr("操作前请选择如何处理尚未保存的建筑草稿。");buttons:MessageDialog.Save|MessageDialog.Discard|MessageDialog.Cancel
        onButtonClicked:function(button,role){
            if(button===MessageDialog.Cancel){win.pendingAction="";return}
            if(button===MessageDialog.Save){if(!editor.structureEditor.saveAll())return}
            else editor.structureEditor.discardAll()
            if(editor.modified)unsaved.open();else win.finishAction()
        }
    }
    readonly property bool inBuilder:!!activeId && !sceneInput && (activeAsset.kind==="open"||activeAsset.kind==="closed")
    property string browserScope:editor.libraryScope
    onBrowserScopeChanged:{win.activate("");openTabs.clear()}
    onCatalogChanged: if (openTabs.count) syncTabs()
    onActiveChanged: {
        if (active && !projectHubOpen) activationRefresh.restart()
        else activationRefresh.stop()
    }
    Timer {
        id: activationRefresh
        interval: 300
        onTriggered: if (win.active && !win.projectHubOpen) editor.requestLibraryRefresh()
    }
    Connections { target:editor; function onWorldReset(){win.activate("");openTabs.clear()} }
    Connections { target:editor.structureEditor; function onAssetOpened(id){if(win.inBuilder&&win.activeId!==id)win.openAsset(id)} }
    Connections {target:editor;function onTerrainCreated(id){win.openAsset(id)}}
    function newGraph(material,folder) {
        if (!editor.createPcgGraph("",material)) return
        const id=editor.pcgGraphs[editor.pcgGraphs.length-1].id
        if(folder)editor.moveLibraryAsset(id,folder)
        openAsset(id)
    }
    function importAsset(folder) {
        structureFile.destination=folder||""
        structureFile.currentFolder=editor.dialogFolder("structureImport")
        structureFile.open()
    }
    FileDialog {
        id:structureFile; title:qsTr("导入资产")
        property string destination:""
        nameFilters:[qsTr("地形、结构或 PCG (*.png *.wblib *.schem *.schematic *.nbt *.json *.wbasset *.wbpcg)")]
        onRejected:editor.rememberDialogFolder("structureImport",currentFolder,true)
        onAccepted:{
            editor.rememberDialogFolder("structureImport",selectedFile)
            const before=editor.libraryAssets.map(a=>a.id)
            const graph=String(selectedFile).toLowerCase().endsWith(".wbpcg")
            if (graph ? editor.creationFile("load_graph","",selectedFile) : editor.importStructureAsset(selectedFile)) {
                const imported=editor.libraryAssets.find(a=>!before.includes(a.id) && (!graph || a.collection==="graphs"))
                if(imported) {
                    if(destination) editor.moveLibraryAsset(imported.id,destination)
                    win.openAsset(imported.id)
                }
            }
        }
    }
    property string pendingAction: ""
    property int shortcutRevision: 0
    function shortcut(action) { shortcutRevision; return editor.shortcut(action) }
    Connections { target: editor; function onShortcutsChanged() { win.shortcutRevision++ } }
    function editingText() {
        const item = activeFocusItem
        return item && (typeof item.selectAll === "function" || typeof item.inputMethodComposing === "boolean")
    }
    readonly property bool canEditObjects: (sceneInput || inBuilder) && !projectHubOpen &&
        !editor.commandBusy && !editor.exportBusy && !editor.shortcutRecording && !saveSelection.visible
    function objectClipboard(action) {
        if (!canEditObjects) return
        const cut = action === "cutObjects"
        if (inBuilder) {
            if (action === "pasteObjects") editor.structureEditor.pasteParts()
            else editor.structureEditor.copyParts(cut)
        } else {
            if (action === "pasteObjects") editor.pasteInstances()
            else editor.copyInstances(cut)
        }
    }
    Instantiator {
        model: ["copyObjects", "cutObjects", "pasteObjects"]
        delegate: Shortcut {
            required property string modelData
            sequence: win.shortcut(modelData)
            enabled: win.canEditObjects && !win.editingText()
            onActivated: win.objectClipboard(modelData)
        }
    }
    Shortcut {sequence:win.shortcut("clearSelection");enabled:win.sceneInput&&!win.editingText()&&!editor.commandBusy;onActivated:if(!editor.commandBusy)editor.clearSelection()}
    Shortcut {
        sequence: win.shortcut("deleteTerrain")
        enabled: win.sceneInput && !win.editingText() && !editor.commandBusy && !editor.exportBusy &&
                 editor.selectedNodes.length === 1 && (editor.terrainDetails.valid || editor.creationDetails.valid ||
                 (editor.layerDetails.id === editor.selectedNode && editor.layerDetails.removable))
        onActivated: editor.deleteSceneNode()
    }
    property url pendingProject: ""
    function requestProjectDrop(urls) {
        if (!editor.acceptsProjectDrop(urls)) return false
        if (editor.assetBusy || editor.exportBusy) return false
        pendingProject = urls[0]
        requestAction("drop")
        return true
    }
    property bool allowClose: false
    property bool autoCloseResources:false
    Rectangle {
        objectName: "windowOutline"
        parent: win.contentItem.parent
        anchors.fill: parent
        z: 1001
        visible: win.visibility === Window.Windowed
        color: "transparent"
        border.color: win.active ? "#686868" : "#494949"
        border.width: 1 / Screen.devicePixelRatio
        border.pixelAligned: false
    }
    Item {
        // Cover the complete window, including its menu/title area. Content
        // coordinates otherwise leave the top border below the menu bar.
        parent: win.contentItem
        x: -win.contentItem.x; y: -win.contentItem.y
        width: win.width; height: win.height; z: 1000
        visible: Qt.platform.os === "windows" && win.visibility !== Window.Maximized
        Repeater {
            model: [Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge, Qt.BottomEdge,
                    Qt.TopEdge | Qt.LeftEdge, Qt.TopEdge | Qt.RightEdge,
                    Qt.BottomEdge | Qt.LeftEdge, Qt.BottomEdge | Qt.RightEdge]
            MouseArea {
                required property int modelData
                readonly property bool corner: (modelData & (Qt.LeftEdge | Qt.RightEdge)) && (modelData & (Qt.TopEdge | Qt.BottomEdge))
                readonly property int grip: corner ? 9 : 5
                width: (modelData & (Qt.LeftEdge | Qt.RightEdge)) ? grip : parent.width - 18
                height: (modelData & (Qt.TopEdge | Qt.BottomEdge)) ? grip : parent.height - 18
                x: (modelData & Qt.RightEdge) ? parent.width - width : (modelData & Qt.LeftEdge) ? 0 : 9
                y: (modelData & Qt.BottomEdge) ? parent.height - height : (modelData & Qt.TopEdge) ? 0 : 9
                cursorShape: corner ? ((modelData === (Qt.TopEdge | Qt.LeftEdge) || modelData === (Qt.BottomEdge | Qt.RightEdge)) ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor) : (modelData & (Qt.LeftEdge | Qt.RightEdge)) ? Qt.SizeHorCursor : Qt.SizeVerCursor
                onPressed: win.startSystemResize(modelData)
            }
        }
    }
    menuBar: Column {
      width: win.width
      Rectangle {
        id: windowChrome
        objectName: "windowChrome"
        width: parent.width
        height: visible ? 32 : 0
        visible: Qt.platform.os === "windows"
        color: Theme.window
        RowLayout {
            id: titleRow
            anchors.fill: parent
            anchors.leftMargin: 12
            spacing: 9
            Image {
                source: "qrc:/worldbench.png"
                sourceSize: Qt.size(48, 48)
                Layout.preferredWidth: 24
                Layout.preferredHeight: 24
                fillMode: Image.PreserveAspectFit
            }
            Text {
                text: win.title
                color: Theme.text
                font.pixelSize: 13
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            WorkbenchButton {
                id: updateBadge
                objectName: "windowUpdate"
                visible: updater.updateAvailable
                Layout.preferredWidth: 34
                Layout.preferredHeight: 30
                flat: true
                padding: 0
                focusPolicy: Qt.NoFocus
                contentItem: Item {
                    WorkbenchGlyph { anchors.centerIn: parent; width: 21; height: 21; kind: "update"; ink: Theme.success }
                }
                ToolTip.visible: hovered
                ToolTip.delay: 300
                ToolTip.text: qsTr("发现新版本 ") + updater.latestVersion + qsTr(" · 查看更新")
                Accessible.name: ToolTip.text
                onClicked: updateDialog.open()
            }
            RowLayout {
                id: windowButtons
                Layout.fillHeight: true
                spacing: 0
                WindowButton {
                    objectName: "windowMinimize"
                    symbol: "minimize"
                    ToolTip.text: qsTr("最小化")
                    ToolTip.visible: hovered
                    onClicked: win.showMinimized()
                }
                WindowButton {
                    objectName: "windowMaximize"
                    symbol: win.visibility === Window.Maximized ? "restore" : "maximize"
                    ToolTip.text: qsTr("最大化 / 还原")
                    ToolTip.visible: hovered
                    onClicked: win.visibility === Window.Maximized ? win.showNormal() : win.showMaximized()
                }
                WindowButton {
                    objectName: "windowClose"
                    symbol: "close"
                    ToolTip.text: qsTr("关闭")
                    ToolTip.visible: hovered
                    onClicked: win.requestAction("close")
                }
            }
        }
        MouseArea {
            objectName: "windowTitleDrag"
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: titleRow.x + (updateBadge.visible ? updateBadge.x : windowButtons.x)
            onPressed: win.startSystemMove()
            onDoubleClicked: win.visibility === Window.Maximized ? win.showNormal() : win.showMaximized()
        }
      }
      MenuBar {
        objectName: "mainMenuBar"
            visible: !win.projectHubOpen
        width: parent.width
        background:Rectangle{color:Theme.panel}
        delegate:MenuBarItem {
            id:barItem
            implicitHeight:28; leftPadding:12; rightPadding:12
            contentItem:Text{text:barItem.text;font:barItem.font;horizontalAlignment:Text.AlignHCenter;verticalAlignment:Text.AlignVCenter;color:barItem.highlighted?Theme.text:Theme.text}
            background:Rectangle{color:barItem.highlighted?Theme.selection:"transparent"}
        }
        WorkbenchMenu {
            objectName: "fileMenu"
            title: qsTr("文件")
            Action {icon.name:"folder";text:qsTr("项目启动界面");onTriggered:win.requestAction("hub")}
            Action {icon.name:"save";text:qsTr("另存为目录项目…");enabled:!editor.commandBusy;onTriggered:win.requestAction("copyProject")}
            Action {icon.name:"new"; text: qsTr("新建工程     Ctrl+N"); enabled: !editor.assetBusy && !editor.exportBusy; onTriggered: win.requestAction("new") }
            Action {icon.name:"import";text:qsTr("导入 Minecraft 存档…");enabled:!editor.assetBusy && !editor.exportBusy;onTriggered:win.requestAction("minecraft")}
            Action {icon.name:"folder"; text: qsTr("打开工程…    Ctrl+O"); enabled: !editor.assetBusy && !editor.exportBusy; onTriggered: win.requestAction("open") }
            Action {icon.name:"save"; text: qsTr("保存全部…    Ctrl+S"); enabled: !editor.commandBusy && !editor.exportBusy; onTriggered: saveSelection.showChanges() }
            Action {icon.name:"save"; text: qsTr("另存为…"); enabled: !editor.assetBusy; onTriggered: win.chooseSave() }
            MenuSeparator {}
            Action {icon.name:qsTr("输出"); text: qsTr("导出 Minecraft 1.20.1…"); enabled: !editor.exportBusy && !editor.assetBusy; onTriggered: exportDialog.open() }
            MenuSeparator {}
            Action { text: qsTr("退出"); onTriggered: win.requestAction("close") }
        }
        WorkbenchMenu {
            title: qsTr("编辑")
            Action {icon.name:"undo"; text: qsTr("撤销    Ctrl+Z"); enabled: (win.inBuilder?editor.structureEditor.state.canUndo:editor.canUndo) && !editor.assetBusy; onTriggered: win.inBuilder?editor.structureEditor.undo():editor.undo() }
            Action {icon.name:"redo"; text: qsTr("重做    Ctrl+Y"); enabled: (win.inBuilder?editor.structureEditor.state.canRedo:editor.canRedo) && !editor.assetBusy; onTriggered: win.inBuilder?editor.structureEditor.redo():editor.redo() }
            MenuSeparator {}
            Action {icon.name:"copy"; text: qsTr("复制    ") + win.shortcut("copyObjects"); enabled: win.canEditObjects; onTriggered: win.objectClipboard("copyObjects") }
            Action {icon.name:"cut"; text: qsTr("剪切    ") + win.shortcut("cutObjects"); enabled: win.canEditObjects; onTriggered: win.objectClipboard("cutObjects") }
            Action {icon.name:"paste"; text: qsTr("粘贴    ") + win.shortcut("pasteObjects"); enabled: win.canEditObjects; onTriggered: win.objectClipboard("pasteObjects") }
            MenuSeparator {}
            Action {icon.name:qsTr("选区");text:qsTr("清除选区    Ctrl+D");enabled:editor.selection.valid&&!editor.commandBusy;onTriggered:editor.clearSelection()}
            Action {icon.name:"trash";text:qsTr("删除地貌实例    Delete");enabled:win.inScene&&editor.terrainDetails.valid&&!editor.commandBusy&&!editor.exportBusy;onTriggered:editor.removeTerrain()}
            MenuSeparator {}
            Action {icon.name:"settings"; text: qsTr("偏好设置…"); onTriggered: { settingsContent.page = "camera"; settingsDialog.open() } }
        }
        WorkbenchMenu {
            title: qsTr("工具")
            Action { text: qsTr("选择 / 导航"); onTriggered: editor.tool = -1 }
            MenuSeparator {}
            Action { text: qsTr("抬升 / 降低"); onTriggered: editor.tool = 0 }
            Action { text: qsTr("整平地表"); onTriggered: editor.tool = 1 }
            Action {icon.name:"material"; text: qsTr("材质涂绘"); onTriggered: editor.tool = 4 }
            Action { text: qsTr("平滑地形"); onTriggered: editor.tool = 5 }
            MenuSeparator {}
            WorkbenchMenu {
                title:qsTr("新建节点地形")
                enabled:!editor.commandBusy&&!editor.generatingTerrain
                Action {icon.name:"terrain";text:qsTr("大陆架 · 海岸剖面");onTriggered:editor.generateTerrain("",{},7)}
                Action {icon.name:"terrain";text:qsTr("破碎群岛 · 双层位移");onTriggered:editor.generateTerrain("",{},8)}
                Action {icon.name:"terrain";text:qsTr("玄武岩台地 · 局部晶格");onTriggered:editor.generateTerrain("",{},9)}
                Action {icon.name:"terrain";text:qsTr("熔岩裂谷 · 细胞边界");onTriggered:editor.generateTerrain("",{},10)}
                MenuSeparator {}
                Action {icon.name:"terrain";text:qsTr("起伏丘陵 · 叠加");onTriggered:editor.generateTerrain("",{},4)}
                Action {icon.name:"terrain";text:qsTr("独立山体 · 平滑取高");onTriggered:editor.generateTerrain("",{},5)}
                Action {icon.name:"river";text:qsTr("河谷下切 · 沿样条");onTriggered:editor.generateTerrain("",{},6)}
                WorkbenchMenu {
                    title:qsTr("完整示例")
                    Action {text:qsTr("雪岭河谷");onTriggered:editor.generateTerrain("",{},1)}
                    Action {text:qsTr("赤岩峡谷");onTriggered:editor.generateTerrain("",{},2)}
                    Action {text:qsTr("峡谷与雪岭 · 跨区示例");onTriggered:editor.generateTerrain("",{},3)}
                }
            }
            Action {icon.name:qsTr("输入"); text: qsTr("导入高度图地貌 PNG…");enabled:!editor.assetBusy&&!editor.exportBusy;onTriggered:{heightmapDialog.currentFolder=editor.dialogFolder("heightmap");heightmapDialog.open()} }
            Action {icon.name:"material";text:qsTr("地表高度主题…");enabled:!editor.commandBusy&&!editor.exportBusy;onTriggered:surfaceThemeDialog.open()}
        }
        WorkbenchMenu {
            title: qsTr("创作")
            Action {icon.name:"graph"; text:qsTr("新建 PCG 图"); enabled:!editor.commandBusy; onTriggered:win.newGraph(false) }
            Action {icon.name:"material"; text:qsTr("新建地表材质"); enabled:!editor.commandBusy; onTriggered:win.newGraph(true) }
            Action {icon.name:qsTr("输入"); text:qsTr("导入资产…"); enabled:!editor.commandBusy; onTriggered:win.importAsset() }
            Action {icon.name:"river";text:qsTr("新建河道截面");enabled:!editor.commandBusy;onTriggered:{const id=editor.createRiverProfile("",{});if(id)win.openAsset(id)}}
            MenuSeparator {}
            Action {icon.name:"water";text:qsTr("水体 · 河道、湖泊与排除海水");onTriggered:{win.activate("");editor.beginPlacement("@water")}}
            Action {icon.name:"road";text:qsTr("路网 · 沿线放置结构");onTriggered:{win.activate("");editor.beginPlacement("@road")}}
        }
        WorkbenchMenu {
            title: qsTr("视图")
            Action { icon.name: "settings"; text: qsTr("视口渲染模式…"); enabled: Qt.platform.os === "windows"; onTriggered: win.openRendererSettings() }
            Action {icon.name:"expand"; text: qsTr("全图高精度渲染…"); enabled: win.inScene && !editor.commandBusy && !editor.fullRender.busy; onTriggered: fullRenderDialog.open() }
            Action {text:qsTr("资产浏览器独立窗口");onTriggered:win.browserSplit.place("float")}
            Action {text:qsTr("与场景左右分屏");enabled:!!win.activeId;onTriggered:win.arrange(win.activeId,"right")}
            Action {text:qsTr("当前资产独立窗口");enabled:!!win.activeId;onTriggered:win.arrange(win.activeId,"float")}
            Action {text:qsTr("还原工作区");onTriggered:{win.browserSplit.place("home");win.editorSplit.place("home")}}
            Action { text: qsTr("场景大纲 / 详细信息"); onTriggered: { win.activate(""); worldDock.open(); win.restoreSceneDock=true } }
            Action { text: qsTr("跳转至坐标…"); onTriggered: jumpDialog.open() }
            Action {icon.name:qsTr("选区"); text: qsTr("矩形选区"); onTriggered: editor.tool=6 }
            Action {icon.name:qsTr("选区"); text: qsTr("重置视角"); onTriggered: if(editor.cameraController) editor.cameraController.resetCamera() }
        }
        WorkbenchMenu {
            title: qsTr("资源")
            Action { text: qsTr("载入客户端 JAR / 基础 ZIP…"); enabled: !editor.assetBusy && !editor.exportBusy; onTriggered: win.chooseResources(false) }
            Action { text: qsTr("叠加资源包 ZIP…"); enabled: !editor.assetBusy && !editor.exportBusy; onTriggered: win.chooseResources(true) }
            Action {icon.name:"settings"; text: qsTr("管理资源来源"); onTriggered: { win.autoCloseResources=false; settingsContent.page = "resources"; settingsDialog.open() } }
        }
        WorkbenchMenu {
            title: qsTr("自动化")
            Action { text: qsTr("MCP / LLM 接入…"); onTriggered: mcpDialog.open() }
        }
        WorkbenchMenu {
            title: qsTr("帮助")
            Action {
                text: qsTr("视口操作说明")
                onTriggered: {
                    const key = action => editor.shortcutLabel(win.shortcut(action)) || qsTr("未绑定")
                    errorBox.text = [
                        qsTr("按住 %1 转向，滚轮调速").arg(key("look")),
                        qsTr("%1 / %2 前进、后退，%3 / %4 左移、右移").arg(key("flyForward")).arg(key("flyBackward")).arg(key("flyLeft")).arg(key("flyRight")),
                        qsTr("%1 / %2 上升、下降，%3 加速").arg(key("flyUp")).arg(key("flyDown")).arg(key("flyFast")),
                        qsTr("%1 围绕视口中心环绕，%2 围绕光标指向点环绕").arg(key("orbit")).arg(key("orbitCursor")),
                        qsTr("%1 或 %2 平移，%3 推拉").arg(key("pan")).arg(key("panAlternate")).arg(key("dolly")),
                        qsTr("%1 聚焦选中实例或指向位置").arg(key("focus")),
                        qsTr("雕刻时 Shift 反向，%1 / %2 调整半径").arg(key("brushSmaller")).arg(key("brushLarger")),
                        qsTr("左侧选择工具并展开设置\n地图图标显示全图，导航工具双击地表进入近景\n抬升/平整/平滑可从远处直接落笔\n太阳图标开关光照，参数在环境组件详情")
                    ].join("\n")
                    errorBox.open()
                }
            }
            Action { text: qsTr("关于 Worldbench"); onTriggered: { errorBox.text = win.productLabel + qsTr(" · 开发测试版\nC++20 / Qt 6.8.3 / QRhi D3D11\n本轮测试见仓库 TESTING.md。"); errorBox.open() } }
            Action { text: qsTr("检查更新…"); enabled: !updater.downloading; onTriggered: win.checkUpdates() }
        }
    }
      Rectangle {
        width:parent.width; visible: !win.projectHubOpen; height: visible ? 34 : 0; color:Theme.window
        RowLayout {
            anchors.fill:parent; spacing:0
            WorkbenchButton {
                objectName:"sceneTab";text:qsTr("场景");flat:true;background:Rectangle{color:Theme.window;Rectangle{anchors.bottom:parent.bottom;width:parent.width;height:2;color:win.inScene?Theme.accent:Theme.divider}}
                leftPadding:30
                WorkbenchGlyph {anchors.left:parent.left;anchors.leftMargin:10;anchors.verticalCenter:parent.verticalCenter;width:16;height:16;kind:"scene";ink:Theme.accent}
                checked:win.inScene;Layout.preferredWidth:84;Layout.fillHeight:true
                onClicked:win.activate("")
            }
            ListView {
                id:tabStrip;objectName:"workspaceTabs";Layout.fillWidth:true;Layout.fillHeight:true
                orientation:ListView.Horizontal;clip:true;model:openTabs
                delegate:Rectangle {
                    id:tab;required property string assetId;required property string caption;required property string assetKind
                    width:Math.min(235,Math.max(130,label.implicitWidth+48));height:tabStrip.height
                    color:label.hovered || closeButton.hovered ? Theme.hover : win.activeId===assetId ? Theme.raised : Theme.window
                    RowLayout {
                        anchors.fill:parent;spacing:0
                        WorkbenchButton {
                            id:label;objectName:"openTab-"+tab.assetId;text:(editor.structureEditor.anyModified&&editor.structureEditor.isModified(tab.assetId)?"● ":"")+tab.caption;background:Item{}
                            flat:true;Layout.fillWidth:true;Layout.minimumWidth:0;Layout.fillHeight:true
                            leftPadding:32
                            WorkbenchGlyph {anchors.left:parent.left;anchors.leftMargin:10;anchors.verticalCenter:parent.verticalCenter;width:16;height:16;kind:tab.assetKind;ink:Theme.accent}
                            onClicked:win.activate(tab.assetId)
                            DragHandler {
                                id:tabDrag;target:null
                                onActiveChanged:{
                                    if(active)win.activate(tab.assetId)
                                    else if(win.editorSplit)win.editorSplit.drop()
                                }
                                onActiveTranslationChanged:if(active && win.editorSplit)win.editorSplit.drag(label,centroid.position)
                                onCanceled:if(win.editorSplit)win.editorSplit.cancelDrag()
                            }
                        }
                        WorkbenchButton {
                            id:closeButton;objectName:"closeTab-"+tab.assetId;text:"×";flat:true;background:Item{}
                            Layout.preferredWidth:26;Layout.fillHeight:true
                            Accessible.name:qsTr("关闭 ")+tab.caption
                            onClicked:win.closeTab(tab.assetId)
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.MiddleButton
                        onClicked: win.closeTab(tab.assetId)
                    }
                    Rectangle{anchors.bottom:parent.bottom;width:parent.width;height:2;color:win.activeId===tab.assetId?Theme.accent:Theme.divider}
                }
            }
        }
        Rectangle{anchors.bottom:parent.bottom;width:parent.width;height:1;color:Theme.divider}
      }
    }
    function openProject(url) { return editor.openInteractive(url) }
    ProjectLoading {
        id: loading
        onEnterScene: {
            win.projectHubOpen = false
            if (loading.project.startsWith(qsTr("导入 Minecraft · ")) && minecraftDialog.requested) importReport.details=editor.minecraftReport()
            minecraftDialog.requested=false
        }
        onClosed: {
            minecraftDialog.requested=false
            if(importReport.details && importReport.details.chunks) importReport.open()
        }
    }
    Dialog {
        id:importReport;title:qsTr("Minecraft 导入完成");modal:true;anchors.centerIn:parent;width:470
        property var details:null
        standardButtons:Dialog.Ok
        onClosed:details=null
        contentItem:ColumnLayout {
            spacing:10
            Label {
                Layout.fillWidth:true;color:Theme.text;wrapMode:Text.WordWrap
                text:importReport.details ? importReport.details.width+" × "+importReport.details.depth+qsTr(" 格   ·   ")+
                    importReport.details.chunks+qsTr(" 个区块   ·   数据版本 ")+(importReport.details.version||qsTr("未标记")) : ""
            }
            Label {
                Layout.fillWidth:true;color:Theme.secondary;wrapMode:Text.WordWrap
                text:importReport.details ? qsTr("已转换到 Java 1.20.1，水面参考高度 ")+importReport.details.seaLevel+
                    qsTr("。未迁移实体和 ")+importReport.details.blockEntities+qsTr(" 个方块实体的附加数据。") : ""
            }
            Label {
                Layout.fillWidth:true;color:Theme.secondary;wrapMode:Text.WordWrap;textFormat:Text.PlainText
                text:importReport.details ? qsTr("调整状态 ")+importReport.details.adjustedStates+qsTr(" 种，未匹配群系 ")+
                    importReport.details.unknownBiomes+qsTr(" 种，转为石头 ")+importReport.details.substitutions.length+
                    qsTr(" 种。")+importReport.details.substitutions.slice(0,5).join("、") : ""
            }
        }
    }
    function requestAction(action) {
        if (editor.exportBusy || editor.assetBusy) { errorBox.text = editor.regionBusy ? qsTr("请等待区域操作完成，或点击底栏的取消区域操作。") : qsTr("请等待当前资源处理或导出完成，导出可从底栏取消。"); errorBox.open(); return }
        pendingAction = action
        if(editor.structureEditor.anyModified)allAssetsUnsaved.open();else if (editor.modified) unsaved.open(); else finishAction()
    }
    function finishAction() {
        const action = pendingAction; pendingAction = ""
        if (action === "new") {newWorldDialog.sceneOnly=false;newWorldDialog.projectCopy=false;newWorldDialog.open()}
        else if(action==="minecraft") minecraftDialog.open()
        else if(action==="hub") {win.activate("");openTabs.clear();win.projectHubOpen=true}
        else if(action==="copyProject") {newWorldDialog.sceneOnly=false;newWorldDialog.projectCopy=true;newWorldDialog.open()}
        else if (action === "open") { openDialog.currentFolder=editor.dialogFolder("openProject"); openDialog.open() }
        else if (action === "drop") { const url = pendingProject; pendingProject=""; editor.rememberDialogFolder("openProject",url); win.openProject(url) }
        else if (action === "installUpdate") updater.applyUpdate()
        else if (action === "close") { allowClose = true; Qt.callLater(function(){win.close()}) }
    }
    function chooseResources(overlay) {
        resourceDialog.overlay=overlay
        resourceDialog.currentFolder=editor.dialogFolder(overlay?"overlayResource":"baseResource")
        resourceDialog.open()
    }
    function chooseSave() { saveDialog.currentFolder=editor.dialogFolder("saveProject"); saveDialog.open() }
    function saveCurrent() {
        if (editor.assetBusy) return
        if (editor.projectPath.length === 0) chooseSave()
        else if (editor.save()) finishAction()
    }
    onClosing: function(close) {
        if (saveSelection.visible) { close.accepted = false; return }
        if (!allowClose) { close.accepted = false; requestAction("close"); return }
        // Floating tools must not keep a closed editor session alive.
        Qt.callLater(function(){if(!win.visible && win.allowClose)Qt.quit()})
    }
    SaveSelectionDialog { id: saveSelection; onPathRequested: win.chooseSave() }
    Window {
        id: buildWindow
        objectName:"terrainBuildWindow"
        transientParent:win
        flags:Qt.Dialog | Qt.WindowTitleHint | Qt.WindowCloseButtonHint
        title:qsTr("Worldbench · 地形构建")
        width:510;height:344;minimumWidth:380;minimumHeight:245;color:Theme.window
        property int percent:0
        property string heading:""
        function line(message){buildLog.append(Qt.formatTime(new Date(),"hh:mm:ss")+"    "+message)}
        onClosing:function(e){if(editor.generatingTerrain){e.accepted=false;if(percent<97)editor.cancelTerrainGeneration()}}
        Connections {
            target:editor
            function onTerrainBuildProgress(value,message){
                if(value===0){buildLog.clear();buildWindow.showNormal();buildWindow.raise()}
                buildWindow.percent=value
                buildWindow.heading=qsTranslate("Build",message)
                buildWindow.line(buildWindow.heading)
            }
            function onTerrainBuildFinished(success,message){
                if(success)buildWindow.percent=100
                buildWindow.heading=qsTranslate("Build",message)
                buildWindow.line(buildWindow.heading)
            }
        }
        ColumnLayout {
            anchors.fill:parent;anchors.margins:16;spacing:12
            Label {Layout.fillWidth:true;text:buildWindow.heading;color:Theme.text;wrapMode:Text.WordWrap}
            BlueProgressBar {Layout.fillWidth:true;from:0;to:100;value:buildWindow.percent}
            WorkbenchScrollView {
                Layout.fillWidth:true;Layout.fillHeight:true;clip:true
                TextArea {id:buildLog;readOnly:true;selectByMouse:true;textFormat:Text.PlainText;color:Theme.secondary
                    background:Rectangle{color:Theme.panel}
                    onTextChanged:cursorPosition=length}
            }
            RowLayout {
                Label {text:buildWindow.percent+"%";color:Theme.accent;Layout.fillWidth:true}
                WorkbenchButton {text:editor.generatingTerrain?qsTr("取消构建"):qsTr("关闭");enabled:!editor.generatingTerrain || buildWindow.percent<97
                    onClicked:editor.generatingTerrain?editor.cancelTerrainGeneration():buildWindow.close()}
            }
        }
    }
    ExportProgress { id: exportProgress; transientParent: win }
    SurfaceThemeDialog{id:surfaceThemeDialog}
    RowLayout {
        anchors.fill: parent; spacing: 0
        visible: !win.projectHubOpen
        ToolRail {
            onMapRequested:mode=>{
                editor.beginPlacement("")
                editor.tool=-1
                mapWindow.mode=mode
                mapWindow.open()
            }
            visible:win.sceneVisible; Layout.preferredWidth: 46; Layout.fillHeight: true }
        Pane {
            objectName: "leftBrushSettings"
            id:toolSettings
            readonly property bool water:editor.placementAsset==="@water"
            readonly property bool road:editor.placementAsset==="@road"
            visible: win.sceneVisible && (editor.tool >= 0 || water || road)
            Layout.preferredWidth: Math.min(256, win.width * .36); Layout.fillHeight: true; padding: 0
            background: Rectangle { color: Theme.panel; border.color: Theme.border }
            WorkbenchScrollView {
                id: brushScroll; anchors.fill: parent; clip: true; contentWidth: availableWidth
                readonly property int activeMode:toolSettings.road?8:toolSettings.water?7:editor.tool
                onActiveModeChanged:if(contentItem)contentItem.contentY=0
                Column {
                    width:brushScroll.availableWidth
                    spacing:0
                    PanelHeading {
                        x:12; width:parent.width-20; height:40
                        glyph:toolSettings.road?"road":toolSettings.water?"water":"tool"+editor.tool
                        title:toolSettings.road?qsTr("路网设置"):toolSettings.water?qsTr("水体设置"):([qsTr("抬升 / 降低"),qsTr("整平地表"),qsTr("挖掘"),qsTr("填充"),qsTr("材质涂绘"),qsTr("平滑地形"),qsTr("矩形选区")][editor.tool]||"")
                        helpName:"sceneToolHelp"
                        hint:toolSettings.road?qsTr("从节点的 ＋ 拖到地面延伸，拖到另一节点连接。点击连线可插入节点或断开。"):toolSettings.water?qsTr("拖动 ＋ 沿地势连线，Shift 连线指定瀑布。点击连线插点、断开或设置河段。"):
                            ([qsTr("左键抬升地表，Shift + 左键降低。"),qsTr("左键整平至落笔高度，可选择仅抬高或降低。"),qsTr("从笔刷范围内挖去方块。"),qsTr("在笔刷范围内填充方块。"),qsTr("左键涂绘表面材质。"),qsTr("柔化局部高度差，保留地下空腔和瀑布落差。"),qsTr("按住左键拖出矩形。选区只在本次会话有效，可用于限制笔刷和导出。")][editor.tool]||"")
                    }
                    Rectangle {width:parent.width-24;x:12;height:1;color:Theme.border}
                    Item {width:1;height:10}
                    ToolPanel{width:parent.width;visible:!toolSettings.water && !toolSettings.road && editor.tool<=5}
                    SelectionPanel{width:parent.width;visible:!toolSettings.water && !toolSettings.road && editor.tool===6}
                    ColumnLayout {
                        visible:toolSettings.water || toolSettings.road
                        width:parent.width;spacing:10
                        Repeater {
                            model:toolSettings.road?[["road",qsTr("道路节点"),"road",qsTr("拖到地面放置节点")]]:[["water",qsTr("河道"),"river",qsTr("拖到地面，连接节点开挖河道")],["lake",qsTr("湖泊"),"lake",qsTr("拖到洼地，按水位填水")],
                                   ["excludeSea",qsTr("排除海水"),"excludeSea",qsTr("拖到海平面以下的封闭盆地，仅排除自动海水，保留河道和湖泊")]]
                            delegate:Rectangle {
                                id:waterCard
                                required property var modelData
                                objectName:toolSettings.road?"roadPlacement_road":"waterPlacement_"+modelData[0]
                                Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
                                implicitHeight:42;radius:Theme.radius
                                ToolTip.visible:grab.containsMouse && !grab.pressed
                                ToolTip.delay:350
                                ToolTip.text:modelData[3]
                                color:grab.containsMouse?Theme.hover:Theme.field
                                border.color:grab.dragging?Theme.accent:Theme.border
                                Accessible.name:modelData[1]
                                RowLayout {
                                    anchors.fill:parent;anchors.margins:9;spacing:10
                                    WorkbenchGlyph {kind:waterCard.modelData[2];ink:toolSettings.road?"#ebc598":"#8acde5";Layout.preferredWidth:22;Layout.preferredHeight:22}
                                    Label {text:waterCard.modelData[1];Layout.fillWidth:true;Layout.leftMargin:4}
                                    WorkbenchGlyph {kind:"grip";ink:Theme.muted}
                                }
                                MouseArea {
                                    id:grab
                                    anchors.fill:parent;hoverEnabled:true;preventStealing:true
                                    cursorShape:dragging?Qt.ClosedHandCursor:Qt.OpenHandCursor
                                    property point start
                                    property bool dragging:false
                                    onPressed:mouse=>{start=Qt.point(mouse.x,mouse.y);dragging=false}
                                    onPositionChanged:mouse=>{
                                        if(!pressed)return
                                        if(Math.hypot(mouse.x-start.x,mouse.y-start.y)>5)dragging=true
                                        const p=mapToItem(win.contentItem,mouse.x,mouse.y)
                                        ghost.x=p.x-16;ghost.y=p.y-16
                                    }
                                    onCanceled:dragging=false
                                    onReleased:mouse=>{
                                        const view=editor.cameraController
                                        const drop=dragging && view && view.visible && (toolSettings.water || toolSettings.road) && win.sceneVisible
                                        dragging=false
                                        if(!drop)return
                                        const p=mapToItem(view,mouse.x,mouse.y)
                                        if(p.x>=0 && p.y>=0 && p.x<view.width && p.y<view.height){
                                            view.forceActiveFocus()
                                            if(toolSettings.road)view.dropRoad("",p)
                                            else view.dropWater(waterCard.modelData[0]==="lake",p.x,p.y,waterCard.modelData[0]==="excludeSea")
                                        }
                                    }
                                }
                                Rectangle {
                                    id:ghost;parent:win.contentItem;z:9999;visible:grab.dragging && (toolSettings.water || toolSettings.road)
                                    width:32;height:32;radius:16;color:"#d5202c3b";border.color:"#82cfdd"
                                    WorkbenchGlyph{anchors.centerIn:parent;kind:waterCard.modelData[2];ink:toolSettings.road?"#ebc598":"#8acde5"}
                                }
                            }
                        }
                        Label {
                            visible:toolSettings.road
                            Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
                            color:Theme.secondary;wrapMode:Text.Wrap
                            text:qsTr("拖动 ＋ 延伸或连接节点。在大纲选择路网，添加结构并调整采样密度。")
                        }
                    }
                }
            }
        }
        KDDW.DockingArea {
            id: workspace; Layout.fillWidth: true; Layout.fillHeight: true
            uniqueName: "WorldbenchWorkspace"
            options: KDDW.KDDockWidgets.MainWindowOption_HasCentralWidget
            persistentCentralItemComponent: PanelSplit {
                id:shelfHost;objectName:"shelfHost";anchors.fill:parent
                browser:true;title:qsTr("资产浏览器");shortcutRevision:win.shortcutRevision
                homeHeight:assetShelf.expanded&&!assetShelf.temporarilyHidden?expandedHeight:30
                readonly property real expandedHeight:Math.min(260,Math.max(30,Math.round(height*.36)))
                Behavior on homeHeight {enabled:shelfHost.mode==="home";NumberAnimation{duration:195;easing.type:Easing.OutCubic}}
                onPlacing:edge=>{if(edge!=="home")assetShelf.expanded=true}
                onSaveRequested:{win.requestActivate();saveSelection.showChanges()}
                Component.onCompleted:win.browserSplit=shelfHost
                primary: PanelSplit {
                    id:assetHost;objectName:"assetHost";anchors.fill:parent
                    readonly property var assetViewport: creationPanel.assetViewport
                    canEditParts:win.inBuilder && win.canEditObjects
                    shortcutRevision:win.shortcutRevision
                    onClipboardRequested:action=>win.objectClipboard(action)
                    building:win.inBuilder;title:win.activeAsset.name||qsTr("资产编辑器");opened:!!win.activeId&&!win.projectHubOpen
                    onSaveRequested:{win.requestActivate();saveSelection.showChanges()}
                    Component.onCompleted:win.editorSplit=assetHost
                    primary: ViewportPane {id:sceneViewport;visible:win.sceneVisible}
                    content: CreationPanel {
                        id:creationPanel
                        anchors.fill:parent;asset:win.activeAsset
                        onPlaceRequested:win.activate("")
                        onAssetRequested:id=>win.openAsset(id)
                    }
                }
                content: AssetShelf {
                    id:assetShelf;objectName:"assetShelf";anchors.fill:parent
                    docking:shelfHost
                    viewport:win.sceneVisible ? sceneViewport.sceneView : null
                    onEditorRequested:id=>win.openAsset(id)
                    onImportRequested:win.importAsset(assetShelf.folder)
                    onGraphRequested:material=>win.newGraph(material,assetShelf.folder)
                }
                Shortcut {
                    sequence:win.shortcut("assetLibrary")
                    enabled:!win.projectHubOpen && !win.editingText() && !editor.shortcutRecording
                    onActivated:assetShelf.expanded=!assetShelf.expanded
                }
                Connections {
                    target:win
                    function onInSceneChanged(){if(win.inScene)Qt.callLater(function(){sceneViewport.focusViewport()})}
                    function onProjectHubOpenChanged(){if(win.projectHubOpen)shelfHost.place("home")}
                }
                Connections {target:editor;function onWorldReset(){shelfHost.place("home")}}
            }
            KDDW.DockWidget { id: worldDock; uniqueName: "world-info"; source: "qrc:/WorldPanel.qml" }
            Component.onCompleted: {
                worldDock.dockWidget.title = qsTr("场景")
                addDockWidget(worldDock, KDDW.KDDockWidgets.Location_OnRight, null, Qt.size(310, 0))
            }
        }
    }
    // Cover the dock frame's outer seam at the client edge.
    Rectangle {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 1
        color: Theme.window
        z: 40
    }
    DropArea {
        objectName:"projectDropArea";anchors.fill:parent;z:50
        onEntered:function(drag){drag.accepted=!editor.assetBusy&&!editor.exportBusy&&editor.acceptsProjectDrop(drag.urls)}
        onDropped:function(drop){if(win.requestProjectDrop(drop.urls))drop.acceptProposedAction()}
        Rectangle{anchors.fill:parent;visible:parent.containsDrag;color:"#302080a0";border.color:Theme.accent;border.width:3
            Label{anchors.centerIn:parent;text:qsTr("松开以打开 Worldbench 工程");color:Theme.text;font.pixelSize:22}
        }
    }
    Timer{id:resourceCloseTimer;interval:350;onTriggered:{if(!win.autoCloseResources)return;if(editor.assetBusy||editor.meshBusy){restart();return}settingsDialog.close();win.autoCloseResources=false}}
    FileDialog{id:heightmapDialog;title:qsTr("导入地貌实例：8/16 位灰度 PNG");fileMode:FileDialog.OpenFile;nameFilters:[qsTr("灰度 PNG (*.png)")];onAccepted:{editor.rememberDialogFolder("heightmap",selectedFile);editor.importHeightmap(selectedFile)}onRejected:editor.rememberDialogFolder("heightmap",currentFolder,true)}
    Dialog {
        id:jumpDialog;title:qsTr("跳转至坐标");modal:true;anchors.centerIn:parent;width:440;standardButtons:Dialog.Ok|Dialog.Cancel
        contentItem:ColumnLayout{
            Label{text:qsTr("移动到地图内的指定位置，自动加载附近区块。");wrapMode:Text.WordWrap;Layout.fillWidth:true}
            RowLayout{Label{text:"X"} WorkbenchSpinBox{id:jumpX;from:editor.layerDetails.originX;to:from+editor.layerDetails.width-1;editable:true;Layout.fillWidth:true}}
            RowLayout{Label{text:"Z"} WorkbenchSpinBox{id:jumpZ;from:editor.layerDetails.originZ;to:from+editor.layerDetails.depth-1;editable:true;Layout.fillWidth:true}}
        }
        onAccepted:if(editor.cameraController)editor.cameraController.jumpTo(jumpX.value,jumpZ.value)
    }
    FileDialog {
        id: resourceDialog; property bool overlay: false
        title: overlay ? qsTr("叠加资源包") : qsTr("载入基础 Minecraft 资源")
        fileMode: FileDialog.OpenFile; nameFilters: [qsTr("Minecraft 资源 (*.jar *.zip)")]
        onAccepted: { editor.rememberDialogFolder(overlay?"overlayResource":"baseResource",selectedFile); editor.importResource(selectedFile, overlay) }
        onRejected: editor.rememberDialogFolder(overlay?"overlayResource":"baseResource",currentFolder,true)
    }
    Connections {
        target:editor
        function onCreateSceneRequested(folder) {
            newWorldDialog.projectCopy=false
            newWorldDialog.sceneFolder=folder
            newWorldDialog.sceneOnly=true
            newWorldDialog.open()
        }
    }
    Popup {
        id:mapWindow;objectName:"mapWindow"
        property string mode:""
        anchors.centerIn:parent
        width:parent.width-24;height:parent.height-24
        modal:true;focus:true;padding:1
        closePolicy:Popup.CloseOnEscape
        background:Rectangle{color:Theme.border;radius:4}
        contentItem:Loader{
            id:mapLoader
            active:mapWindow.visible
            source:mapWindow.mode==="partitions"?"MapPartitions.qml":"MapMarkers.qml"
            onLoaded:item.forceActiveFocus()
            Connections{target:mapLoader.item;function onCloseRequested(){mapWindow.close()}}
        }
        Connections{target:editor;function onWorldReset(){mapWindow.close()}}
    }
    NewWorldDialog { id:newWorldDialog;anchors.centerIn:parent;onProjectCreated:win.projectHubOpen=false }
    MinecraftImportDialog { id:minecraftDialog; anchors.centerIn:parent }
    ProjectHub {onMinecraftRequested:win.requestAction("minecraft");onUpdatesRequested:win.checkUpdates();anchors.fill:parent;z:900;visible:win.projectHubOpen;onNewRequested:win.requestAction("new");onOpenRequested:win.requestAction("open");onProjectRequested:function(path){win.pendingProject="file:///"+encodeURI(path.replace(/\\/g,"/")).replace(/#/g,"%23");win.requestAction("drop")};onReturnRequested:win.projectHubOpen=false}
    Dialog {
        id:resourceSetup;title:qsTr("设置默认 Minecraft 资源");modal:true;width:520;anchors.centerIn:parent
        standardButtons:Dialog.Close
        contentItem:ColumnLayout {
            Label{text:qsTr("选择一次客户端 JAR，此后启动或新建地图会自动加载。你可以随时从资源菜单更换。");Layout.fillWidth:true;wrapMode:Text.WordWrap}
            WorkbenchButton {text:qsTr("选择客户端 JAR / 基础 ZIP…");onClicked:{resourceSetup.close();win.chooseResources(false)}}
            Label{text:qsTr("也可以稍后设置，先用内置材质试用。");color:Theme.secondary}
        }
    }
    function displayMessage(message) {
        const translated = qsTranslate("Message",message)
        if(translated !== message)return translated
        for (const prefix of ["已保存：","当前已是最新版本 · ","发现新版本 · ","正在下载 "])
            if (message.startsWith(prefix))return qsTranslate("Message",prefix)+message.slice(prefix.length)
        return message
    }
    function checkUpdates() {
        updateCheckTimer.stop()
        updateDialog.open()
        if (!updater.ready) updater.checkForUpdates(true)
    }
    Connections {
        target: updater
        function onCheckFinished(available) { if (available && !windowChrome.visible) updateDialog.open() }
        function onInstallReady() { win.requestAction("installUpdate") }
        function onExitingForUpdate() { win.allowClose = true }
    }
    property bool checkUpdatesOnStartup: false
    Timer {
        id: updateCheckTimer
        interval: 1800
        running: win.checkUpdatesOnStartup
        repeat: false
        onTriggered: updater.checkForUpdates(false)
    }
    Dialog {
        id: updateDialog; objectName: "updateDialog"; title: qsTr("Worldbench 更新"); modal: true
        width: Math.min(680, win.width - 80); height: Math.min(540, win.height - 120)
        anchors.centerIn: parent; standardButtons: Dialog.NoButton
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                objectName: "updateHeading"
                text: updater.checking ? qsTr("正在检查更新…") : updater.updateAvailable ? qsTr("发现新版本 ") + updater.latestVersion : qsTr("Worldbench 更新检查")
                color: Theme.text; font.bold: true; font.pixelSize: 17; Layout.fillWidth: true
            }
            Label { text: win.displayMessage(updater.status); color: Theme.secondary; Layout.fillWidth: true; wrapMode: Text.WordWrap }
            Label { text: qsTr("当前版本：") + updater.currentVersion; color: Theme.muted }
            BusyIndicator { running: updater.checking; visible: running; Layout.alignment: Qt.AlignHCenter }
            WorkbenchScrollView {
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                TextArea {
                    text: updater.updateAvailable ? updater.releaseNotes : ""
                    readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap
                    color: Theme.text; background: Rectangle { color: Theme.field; border.color: Theme.border; radius: 3 }
                }
            }
            BlueProgressBar { objectName: "updateProgress"; visible: updater.downloading; Layout.fillWidth: true; from: 0; to: 100; value: updater.progress }
            Label { visible: updater.downloading; text: updater.progress + "%"; color: Theme.muted; Layout.alignment: Qt.AlignRight }
            RowLayout {
                Layout.fillWidth: true; spacing: 8
                Item { Layout.fillWidth: true }
                WorkbenchButton { objectName: "updateRetry"; text: qsTr("重新检查"); enabled: !updater.checking && !updater.downloading; onClicked: updater.checkForUpdates(true) }
                WorkbenchButton { objectName: "updateReleasePage"; text: qsTr("打开发布页"); enabled: updater.releaseUrl.length > 0; onClicked: updater.openReleasePage() }
                WorkbenchButton { text: updater.downloading ? qsTr("下载中…") : updater.ready ? qsTr("安装并重启") : qsTr("立即更新"); enabled: updater.updateAvailable && !updater.downloading && !editor.commandBusy && !editor.assetBusy && !editor.exportBusy; onClicked: updater.installUpdate() }
                WorkbenchButton { text: updater.updateAvailable ? qsTr("稍后") : qsTr("关闭"); enabled: !updater.downloading; onClicked: updateDialog.close() }
            }
        }
    }
    Dialog {
        id: settingsDialog; objectName: "editorSettingsDialog"
        title: qsTr("偏好设置")
        modal: false; width: Math.min(900, win.width - 60); height: Math.min(680, win.height - 100)
        anchors.centerIn: parent; standardButtons: Dialog.Close
        contentItem: SettingsPanel { id: settingsContent; objectName: "settingsContent"; statusViewport: win.renderViewport }
    }
    Dialog {
        id: mcpDialog; title: qsTr("MCP / LLM 接入"); modal: true; width: 670; anchors.centerIn: parent
        standardButtons: Dialog.Close
        contentItem: ColumnLayout {
            spacing: 12
            WorkbenchCheckBox { text: qsTr("允许本机 LLM 客户端操作当前编辑器"); checked: editor.mcpEnabled; onToggled: editor.mcpEnabled = checked }
            Label { text: qsTr("MCP 默认随软件启动，仅允许本机当前用户连接。客户端运行 WorldbenchMcp.exe 即可自动连接，无需每次复制配置。多窗口时用 --list 查看，再用 --pid 指定。\n关闭后记住此选择。下方自动连接配置可跨重启使用。LLM 可编辑工程，不提供任意代码执行。"); wrapMode: Text.WordWrap; Layout.fillWidth: true; color: Theme.secondary }
            WorkbenchScrollView {
                Layout.fillWidth: true; Layout.preferredHeight: 230; clip: true
                TextArea { text: {
                    if (!editor.mcpEnabled) return qsTr("MCP 已关闭");
                    const configuration=JSON.parse(editor.mcpConfiguration);
                    configuration.mcpServers.worldbench.args=[];
                    return JSON.stringify(configuration,null,4);
                }
                readOnly: true; selectByMouse: true; wrapMode: TextEdit.WrapAnywhere; font.family: "Consolas"; font.pixelSize: 12 }
            }
            WorkbenchButton { text: qsTr("复制自动连接配置"); enabled: editor.mcpEnabled; onClicked: editor.copyMcpConfiguration() }
            Label { text: editor.mcpActivity; Layout.fillWidth: true; wrapMode: Text.WordWrap; color: Theme.muted }
        }
    }
    // Scene-wide warnings must never participate in an asset editor's layout.
    Connections {
        target: win
        enabled: warningPopup.opened
        function onActiveFocusItemChanged() {
            if (win.active && !warningPopup.activeFocus)
                Qt.callLater(warningPopup.restoreFocus)
        }
        function onActiveChanged() {
            if (win.active) Qt.callLater(warningPopup.restoreFocus)
        }
    }
    Popup {
        id: warningPopup
        objectName: "sceneWarningPopup"
        function restoreFocus() {
            if (opened && win.active && !activeFocus) warningList.forceActiveFocus()
        }
        onOpened: warningList.forceActiveFocus()
        parent: Overlay.overlay
        width: Math.min(640, win.width - 24)
        height: Math.min(380, Math.round(win.height * 0.55), 66 + warningList.contentHeight)
        x: win.width - width - 12
        y: win.height - height - 32
        padding: 10
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        background: Rectangle { color: Theme.panel; border.color: Theme.border; radius: Theme.radius }
        contentItem: ColumnLayout {
            spacing: 6
            RowLayout {
                Layout.fillWidth: true
                Label { text: warningButton.text; color: Theme.warning; font.bold: true; Layout.fillWidth: true }
                WorkbenchButton { flat: true; text: qsTr("关闭"); onClicked: warningPopup.close() }
            }
            ListView {
                id: warningList
                objectName: "sceneWarningList"
                focus: true
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: warningPopup.visible ? editor.sceneWarnings : []
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                delegate: Label {
                    required property string modelData
                    width: warningList.width - 16
                    topPadding: 5
                    bottomPadding: 5
                    text: modelData
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Theme.text
                }
            }
        }
    }
    footer: Rectangle {
        visible: !win.projectHubOpen
        height: visible ? 27 : 0; color: Theme.window
        RowLayout {
            anchors.fill: parent; anchors.leftMargin: 16; anchors.rightMargin: 14; spacing: 12
            Label { visible: editor.fullRender.busy; text: qsTr("全图渲染 ") + editor.fullRender.progress + "%"; color: Theme.accent }
            WorkbenchButton { visible: editor.fullRender.busy; text: qsTr("取消渲染"); implicitHeight: 28; onClicked: editor.cancelFullRender() }
            Rectangle { implicitWidth: 6; implicitHeight: 6; radius: 3; color: editor.meshBusy ? "#e4b763" : Theme.accent }
            Label { text: editor.creationBusy ? qsTr("正在更新创作对象") : win.displayMessage(editor.regionBusy ? editor.regionStatus : editor.status); color: Theme.secondary; font.pixelSize: 11; Layout.fillWidth: true; elide: Text.ElideMiddle }
            BlueProgressBar {objectName:"creationProgressBar";visible:editor.creationBusy;from:0;to:100;value:editor.creationProgress;Layout.preferredWidth:140}
            WorkbenchButton {text:qsTr("取消生成");visible:editor.creationBusy && editor.creationCancellable;implicitHeight:28;onClicked:editor.cancelCreation()}
            BlueProgressBar {objectName:"regionProgressBar";visible:editor.regionBusy;from:0;to:100;value:editor.regionProgress;Layout.preferredWidth:140}
            WorkbenchButton {objectName:"cancelRegionButton";text:qsTr("取消区域操作");visible:editor.regionBusy;implicitHeight:28;onClicked:editor.cancelRegion()}
            WorkbenchButton {
                id: warningButton
                objectName: "sceneWarningsButton"
                readonly property int count: editor.sceneWarnings.length
                visible: count > 0 && !win.projectHubOpen
                onVisibleChanged: if (!visible && warningPopup.visible) warningPopup.close()
                text: qsTr("场景警告（%1）").arg(count)
                implicitHeight: 23
                font.pixelSize: 11
                flat: true
                contentItem: Text {
                    text: warningButton.text
                    font: warningButton.font
                    color: Theme.warning
                    verticalAlignment: Text.AlignVCenter
                }
                onClicked: warningPopup.open()
            }
            WorkbenchButton {
                objectName: "rendererStatusButton"
                visible: Qt.platform.os === "windows" && !!win.renderViewport
                flat: true; implicitHeight: 23; font.pixelSize: 11
                text: ["Qt", qsTr("Wicked 加载中"), "Wicked", "Wicked · DXR", qsTr("Qt · 回退"),
                       qsTr("Wicked · 无光追"), qsTr("Qt · 临时"), qsTr("Wicked · 远景"), qsTr("Wicked · 待用")][settingsContent.rendererStatus] || "Qt"
                ToolTip.visible: hovered
                ToolTip.delay: 300
                ToolTip.text: settingsContent.rendererStatusText
                Accessible.name: settingsContent.rendererStatusText
                onClicked: win.openRendererSettings()
            }
            Label { objectName:"backgroundBuildStatus";text: editor.exportBusy ? qsTr("烘焙 ") + editor.exportProgress + "%" : editor.meshBusy ? qsTr("网格更新中") : qsTr("就绪"); color: Theme.accent; font.pixelSize: 11 }
            WorkbenchButton { text: qsTr("导出日志"); visible: editor.exportBusy; implicitHeight: 28; onClicked: exportProgress.present() }
        }
    }
    Shortcut { sequence: win.shortcut("save"); enabled: !win.projectHubOpen && !win.pendingAction && !saveSelection.visible; onActivated: saveSelection.showChanges() }
    Shortcut { sequence: win.shortcut("open"); onActivated: win.requestAction("open") }
    Shortcut { sequence: win.shortcut("new"); onActivated: win.requestAction("new") }
    Shortcut { sequence: win.shortcut("undo"); enabled: !win.projectHubOpen && !win.editingText() && !editor.commandBusy; onActivated: win.inBuilder?editor.structureEditor.undo():editor.undo() }
    Shortcut { sequences: [win.shortcut("redo"), win.shortcut("redoAlternate")]; enabled: !win.projectHubOpen && !win.editingText() && !editor.commandBusy; onActivated: win.inBuilder?editor.structureEditor.redo():editor.redo() }
    FileDialog {
        id: saveDialog; title: qsTr("保存 Worldbench 工程"); fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("Worldbench 工程 (*.wbench)")]; defaultSuffix: "wbench"
        onAccepted: {
            editor.rememberDialogFolder("saveProject",selectedFile)
            if (saveSelection.awaitingPath) saveSelection.startSaving(selectedFile)
            else if (editor.save(selectedFile)) win.finishAction()
        }
        onRejected: {
            editor.rememberDialogFolder("saveProject",currentFolder,true)
            saveSelection.awaitingPath = false
            win.pendingAction = ""
        }
    }
    Dialog {
        id: fullRenderDialog; objectName: "fullRenderDialog"; title: qsTr("全图高精度渲染"); modal: true
        anchors.centerIn: parent; width: 480; standardButtons: Dialog.Ok | Dialog.Cancel
        contentItem: ColumnLayout {
            spacing: 12
            Label { text: qsTr("从当前相机输出完整场景 PNG，不受实时精确范围限制。"); Layout.fillWidth: true; wrapMode: Text.WordWrap }
            WorkbenchComboBox { id: fullRenderSize; Layout.fillWidth: true; model: ["1280 × 720", "1920 × 1080", "2560 × 1440", "3840 × 2160"] }
            WorkbenchCheckBox { id: fullRenderAA; text: qsTr("4 次采样抗锯齿（耗时更长）"); checked: true }
            Label { text: qsTr("采用原生方块和资源模型，包含视野外阴影与反射。光照和水面为离线预览，与实时视口或游戏光影效果可能不同。\n独显不会隐藏渲染中的其他实例。运行中可继续编辑，图片使用开始时的工程快照。请使用新文件名，已有图片不会被覆盖。"); color: Theme.secondary; Layout.fillWidth: true; wrapMode: Text.WordWrap }
        }
        onAccepted: Qt.callLater(function() { fullRenderFile.open() })
    }
    FileDialog {
        id: fullRenderFile; title: qsTr("保存高精度 PNG（请使用新文件名）"); fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("PNG 图片 (*.png)")]; defaultSuffix: "png"
        onAccepted: editor.renderFullMap(selectedFile, [1280,1920,2560,3840][fullRenderSize.currentIndex], [720,1080,1440,2160][fullRenderSize.currentIndex], fullRenderAA.checked ? 4 : 1)
    }
    FileDialog { id: openDialog; title: qsTr("打开 Worldbench 工程"); fileMode: FileDialog.OpenFile; nameFilters: [qsTr("Worldbench 工程 (*.wbench)")]; onAccepted: { editor.rememberDialogFolder("openProject",selectedFile); win.openProject(selectedFile) } onRejected: editor.rememberDialogFolder("openProject",currentFolder,true) }
    MessageDialog {
        id: unsaved; objectName:"unsavedDialog"; title: qsTr("保存当前改动？"); text: qsTr("当前工程有未保存的改动。")
        buttons: MessageDialog.Save | MessageDialog.Discard | MessageDialog.Cancel
        onRejected:{win.pendingAction="";win.pendingProject=""}
        onButtonClicked: function(button, role) {
            if (button === MessageDialog.Save) win.saveCurrent()
            else if (button === MessageDialog.Discard) win.finishAction()
            else {win.pendingAction = "";win.pendingProject=""}
        }
    }
    function useLibraryFolder(folder) { if (editor.setLibraryPath(folder)) librarySetup.close() }
    Component.onCompleted: Qt.callLater(function() { if (editor.libraryNeedsSetup) librarySetup.open() })
    Dialog {
        id: librarySetup; objectName: "librarySetupDialog"
        title: qsTr("选择资产库位置"); modal: true; anchors.centerIn: parent; width: 520
        closePolicy: Popup.NoAutoClose
        contentItem: ColumnLayout {
            spacing: 14
            Label {text: qsTr("当前资产库位置无法写入。请选择一个你有写入权限、空间充足的专用文件夹。这里用于跨项目共享素材；项目自身资产保存在各自 Content 目录。");wrapMode: Text.WordWrap;Layout.fillWidth: true;color: Theme.text}
            Label {text: editor.sharedLibraryPath;wrapMode: Text.WrapAnywhere;Layout.fillWidth: true;color: Theme.secondary}
            Label {text: qsTr("例如 D:/WorldbenchAssets。已有素材会复制并核验，原目录保留。");wrapMode: Text.WordWrap;Layout.fillWidth: true;color: Theme.secondary}
            RowLayout {
                Item {Layout.fillWidth: true}
                WorkbenchButton {text: qsTr("稍后设置");onClicked: librarySetup.close()}
                WorkbenchButton {objectName: "librarySetupChoose";text: qsTr("选择文件夹…");enabled: !editor.commandBusy && !editor.exportBusy;onClicked: librarySetupFolder.open()}
            }
        }
    }
    FolderDialog {
        id: librarySetupFolder;objectName: "librarySetupFolder";title: qsTr("选择共享资产库专用文件夹")
        onAccepted: win.useLibraryFolder(selectedFolder)
    }
    MessageDialog { id: errorBox; objectName:"errorDialog"; title: "Worldbench"; buttons: MessageDialog.Ok }
    FolderDialog { id: exportFolder; title: qsTr("选择存放新 Minecraft 存档的父目录"); onAccepted: { editor.rememberDialogFolder("exportParent",selectedFolder,true); exportParent.text = selectedFolder.toString() } onRejected: editor.rememberDialogFolder("exportParent",currentFolder,true) }
    Dialog {
        id: exportDialog; title: qsTr("导出 Minecraft Java 1.20.1"); modal: true
        anchors.centerIn: parent; width: 520
        standardButtons: Dialog.Ok | Dialog.Cancel
        contentItem: ColumnLayout {
            spacing: 13
            Label { text: qsTr("将当前编辑结果烘焙为独立游戏存档。"); color: Theme.text }
            Label { text: qsTr("父目录（可选择 .minecraft/saves）"); color: Theme.secondary }
            RowLayout {
                WorkbenchTextField { id: exportParent; Layout.fillWidth: true; readOnly: true; placeholderText: qsTr("选择已有目录…") }
                WorkbenchButton { text: qsTr("浏览"); onClicked: { exportFolder.currentFolder=editor.dialogFolder("exportParent"); exportFolder.open() } }
            }
            WorkbenchCheckBox {id:exportSelection;text:qsTr("仅导出当前选区（扩展到完整区块）");enabled:editor.selection.valid;checked:editor.selection.valid}
            Label{visible:editor.layerDetails.width>256||editor.layerDetails.depth>256;text:qsTr("大地图建议先导出小选区。全图烘焙可能耗时很长，可取消。");color:"#d5ba82";Layout.fillWidth:true;wrapMode:Text.WordWrap}
            Label { text: qsTr("新存档名称"); color: Theme.secondary }
            WorkbenchTextField { id: exportName; text: "Worldbench-001"; Layout.fillWidth: true; selectByMouse: true; maximumLength: 64 }
            Label { text: qsTr("使用字母、数字、短横线或下划线。已存在的目录不会被覆盖。\nP0：地形范围外为虚空；光照由游戏重新计算。\n资产携带的受支持实体/NBT一并导出；其他版本和自定义高度尚未开放。动态方块需 1.20.1 JAR。"); wrapMode: Text.WordWrap; Layout.fillWidth: true; font.pixelSize: 12; color: Theme.secondary }
        }
        onAccepted: editor.exportWorld(exportParent.text, exportName.text,exportSelection.checked&&editor.selection.valid)
    }
    Connections {
        target: editor
        function onResourceSetupRequested() { resourceSetup.open() }
        function onProjectOpening(name) {
            resourceCloseTimer.stop()
            win.autoCloseResources = false
            settingsDialog.close()
            loading.begin(name)
        }
        function onResourceLoadStarted() {
            if (loading.visible) {
                loading.restoring = true
                loading.advance(45, editor.assetStage)
                return
            }
            win.autoCloseResources=true
            settingsContent.page="resources"
            settingsDialog.open()
        }
        function onResourceLoadFinished(success) { if (loading.visible) return; if(success) resourceCloseTimer.restart(); else win.autoCloseResources=false }
        function onFailure(message) { errorBox.text = qsTranslate("Message",message); errorBox.open() }
        function onFullRenderChanged() {
            if (editor.fullRender.state === "completed") { errorBox.text = qsTr("全图高精度 PNG 已保存：\n") + editor.fullRender.path; errorBox.open() }
        }
    }
}
