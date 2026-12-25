import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Worldbench 1.0

Item {
    id: root
    objectName: "assetEditor"
    property var controller: editor
    property string assetId: ""
    property string kind: "closed"
    readonly property alias buildingViewport: preview
    readonly property var builder: controller.structureEditor
    readonly property var viewState: builder.state
    property int shortcutRevision: 0
    Connections { target: controller; function onShortcutsChanged() { root.shortcutRevision++ } }
    function shortcut(action) { shortcutRevision; return controller.shortcutLabel(controller.shortcut(action)) || qsTr("未绑定") }
    Shortcut {
        sequence: root.shortcutRevision >= 0 ? controller.shortcut("clearSelection") : ""
        enabled: root.visible
        onActivated: root.buildingViewport.clearBuilderSelection()
    }
    signal placeRequested
    function activate() {
        if (visible && assetId)
            builder.open(assetId);
    }
    onAssetIdChanged: activate()
    onVisibleChanged: activate()
    Component.onCompleted: {
        activate();
        panelExpanded = false;
    }
    readonly property string activeTool: builder.tool === "face" ? "select" : builder.tool === "inside" ? "opening" : builder.tool
    readonly property string currentShape: activeTool === "block" ? builder.options.blockShape : builder.options.shape
    readonly property var toolItems: [
        {
            id: "select",
            name: qsTr("部件选择"),
            icon: "cursor",
            hint: qsTr("点击选择部件；拖动平面矩形批量选择部件。Shift 可追加。")
        },
        {
            id: "shape",
            name: qsTr("形状工具"),
            icon: "primitives",
            hint: qsTr("拖动下方形状到视口，松手创建。选中后拖控制柄调整外形，在右侧更换材质或添加修改器。")
        },
        {
            id: "block",
            name: qsTr("方块编辑"),
            icon: "cube",
            hint: qsTr("单方块：左键敲除、右键短按放置。结构：左键三次减去、右键三次添加，高度可向上或向下；替换仅影响右键。%1 拖动转向，%2 放弃预览。").arg(shortcut("look")).arg(shortcut("cancelSelection"))
        },
        {
            id: "sculpt",
            name: qsTr("结构雕刻"),
            icon: "sculpt",
            hint: qsTr("左键雕刻，Shift 临时平滑，Esc 取消。Ctrl+滚轮调半径，Shift+滚轮调强度。雕刻会将受影响的形状和修改器转为普通方块。")
        },
        {
            id: "box",
            name: qsTr("立体选框"),
            icon: "selectionBox",
            hint: qsTr("拖出底面建立立体选框，可继续拖动添加多个框。%1 清空。").arg(shortcut("clearSelection"))
        },
        {
            id: "pivot",
            name: qsTr("枢轴"),
            icon: "pivot",
            key: "P",
            hint: qsTr("拖动高亮方块的移动手柄，保存后应用。")
        },
        {
            id: "opening",
            name: qsTr("开口定位"),
            icon: "door",
            key: "O",
            hint: qsTr("用高亮体积覆盖开口，松手后自动检查。")
        },
        {
            id: "settings",
            name: qsTr("资产设置"),
            icon: "sliders",
            hint: qsTr("设置结构类别与放置规则，保存后应用。")
        }
    ]
    readonly property var activeInfo: toolItems.find(t => t.id === activeTool) || toolItems[0]
    property bool panelExpanded: false
    readonly property var activeBox: (viewState.selectionBoxes || []).find(b => b.id === viewState.activeBox) || ({})
    readonly property var selectedPart: (viewState.parts || []).find(p => p.selected) || ({})
    readonly property var selectedItem: (viewState.parts || []).concat(viewState.openings || []).find(p => p.selected) || ({})
    readonly property bool hasSelection: (viewState.selection || []).length > 0 || (viewState.selectedCells || 0) > 0
    onActiveToolChanged: panelExpanded = activeTool !== "select"
    function tool(id) {
        const collapse = activeTool === id && panelExpanded;
        builder.tool = id;
        panelExpanded = id !== "select" && !collapse;
        if (id === "pivot")
            root.buildingViewport.gizmoMode = 0;
        root.buildingViewport.forceActiveFocus();
    }
    component SectionTitle: Label {
        Layout.fillWidth: true
        Layout.topMargin: 12
        font.bold: true
        font.pixelSize: 13
    }
    component ToolAction: WorkbenchButton {
        Layout.fillWidth: true
    }

    Dialog {
        id: saveAsDialog
        width: 340
        title: qsTr("建筑另存为")
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        WorkbenchTextField {
            id: newName
            width: 280
            placeholderText: qsTr("新资产名称")
        }
        onAccepted: builder.saveAs(newName.text)
    }
    ColumnLayout {
        anchors.fill: parent
        spacing: 1
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 8
            Label {
                Layout.fillWidth: true
                text: (root.viewState.modified ? "● " : "") + (root.viewState.name || qsTr("建筑编辑器"))
                elide: Text.ElideRight
            }
            WorkbenchButton {
                objectName: "builderUndo"
                text: qsTr("撤销")
                enabled: root.viewState.canUndo || false
                onClicked: builder.undo()
            }
            WorkbenchButton {
                text: qsTr("重做")
                enabled: root.viewState.canRedo || false
                onClicked: builder.redo()
            }
            WorkbenchButton {
                objectName: "builderSave"
                text: qsTr("保存当前资产")
                onClicked: builder.save()
            }
            WorkbenchButton {
                text: qsTr("另存为…")
                onClicked: {
                    newName.text = root.viewState.name + qsTr(" 副本");
                    saveAsDialog.open();
                }
            }
            WorkbenchButton {
                text: qsTr("在场景放置")
                enabled: !builder.modified && (kind === "open" || root.viewState.analysis?.valid === true)
                onClicked: {
                    controller.beginPlacement(root.assetId);
                    root.placeRequested();
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            Rectangle {
                objectName: "builderToolRail"
                Layout.preferredWidth: 46
                Layout.fillHeight: true
                color: Theme.window
                Rectangle {
                    anchors.right: parent.right
                    width: 1
                    height: parent.height
                    color: Theme.border
                }
                Column {
                    anchors.top: parent.top
                    anchors.topMargin: 8
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 4
                    Repeater {
                        model: root.toolItems
                        delegate: ViewportIconButton {
                            required property var modelData
                            objectName: "builderTool_" + modelData.id
                            width: 36
                            height: 36
                            glyph: modelData.icon
                            hint: modelData.id === "slope" ? qsTr("斜坡：连续倾斜表面，落成方块后形成细密坡面。") : modelData.id === "stairs" ? qsTr("楼梯：具有明确踏面；可设置每级台阶深度。") : modelData.id === "wall" ? qsTr("墙：拖动两个端点确定方向，可以沿斜线建墙，再拉出高度。") : modelData.name + (modelData.key ? " · " + modelData.key : "")
                            visible: modelData.id !== "opening" || root.viewState.category === "closed"
                            checkable: true
                            checked: root.activeTool === modelData.id
                            onClicked: root.tool(modelData.id)
                        }
                    }
                    Rectangle {
                        width: 28
                        height: 1
                        color: Theme.border
                        anchors.horizontalCenter: parent.horizontalCenter
                    }
                    ViewportIconButton {
                        width: 36
                        height: 36
                        glyph: "focus"
                        hint: qsTr("聚焦建筑 · F")
                        onClicked: {
                            root.buildingViewport.resetCamera();
                            root.buildingViewport.forceActiveFocus();
                        }
                    }
                }
            }
            SplitView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Rectangle {
                    objectName: "builderToolPanel"
                    visible: root.panelExpanded
                    SplitView.preferredWidth: 256
                    SplitView.minimumWidth: 236
                    SplitView.maximumWidth: 360
                    color: Theme.panel
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0
                        PanelHeading {
                            Layout.leftMargin: 12
                            Layout.rightMargin: 8
                            viewportGlyph: root.activeInfo.icon
                            title: root.activeInfo.name
                            titleName: "builderToolTitle"
                            shortcut: root.activeInfo.key || ""
                            helpName: "builderToolHelp"
                            hint: {
                                const lines = [root.activeInfo.hint]
                                switch (root.activeTool) {
                                case "sculpt":
                                    lines.push(sculptModes.model[sculptModes.active][2])
                                    lines.push(builder.options.sculptMode === "move" ? qsTr("强度控制拖拽跟随速度。") : qsTr("按住持续雕刻，强度越低变化越慢。"))
                                    lines.push(builder.options.brushFalloff === 1 || !builder.options.brushDecay ? qsTr("当前为硬边。") :
                                               builder.options.brushDecay === 100 ? qsTr("从笔心向外逐渐减弱。") : qsTr("亮圈内为完整强度，向外圈逐渐减弱。"))
                                    break
                                case "block":
                                    if (root.currentShape !== "block")
                                        lines.push(qsTr("蓝色添加，红色减去，黄色替换。仅预览实际变动的方块，确认后恢复原材质。"))
                                    break
                                case "box":
                                    lines.push(qsTr("单击已有线框选中，再拖动面或顶点控制柄。Shift 多选，W 移动，E 旋转，R 缩放。"))
                                    break
                                case "pivot":
                                    lines.push(qsTr("按格拖动，Esc 取消拖动，Ctrl+S 选择保存项。"))
                                    break
                                }
                                return lines.join("\n")
                            }
                            ViewportIconButton {
                                objectName: "builderCollapseTools"
                                glyph: "collapse"
                                hint: qsTr("收起工具参数")
                                onClicked: root.panelExpanded = false
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            implicitHeight: 1
                            color: Theme.border
                        }
                        WorkbenchScrollView {
                            id: left
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            contentWidth: availableWidth
                            clip: true
                            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                            ColumnLayout {
                                width: left.availableWidth
                                spacing: 8
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 8
                                    Layout.leftMargin: 12
                                    Layout.rightMargin: 12
                                    Layout.bottomMargin: 16
                                    spacing: 8
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    visible: root.activeTool === "sculpt"
                                    spacing: 8
                                    SectionTitle { text: qsTr("雕刻模式  ·  ") + sculptModes.model[sculptModes.active][1] }
                                    GridLayout {
                                        Layout.fillWidth: true
                                        columns: 4
                                        Repeater {
                                            id: sculptModes
                                            model: [["standard",qsTr("标准"),qsTr("沿表面推起，Ctrl 压入")],["clay",qsTr("黏土"),qsTr("平顶堆塑，Ctrl 刮除")],
                                                    ["inflate",qsTr("膨胀"),qsTr("沿周围暴露面扩张，Ctrl 收缩")],["move",qsTr("移动"),qsTr("按住并拖拽局部体积")],
                                                    ["pinch",qsTr("捏合"),qsTr("向笔心收紧，Ctrl 撑开")],["twist",qsTr("扭转"),qsTr("绕笔心旋转，Ctrl 反转")],
                                                    ["crease",qsTr("刻线"),qsTr("刻出细槽，Ctrl 拉出棱线")],["smooth",qsTr("平滑"),qsTr("柔化棱角并补凹点")],
                                                    ["flatten",qsTr("抹平"),qsTr("以起笔面为准削凸补凹")],["trim",qsTr("削平"),qsTr("只削去凸起，Ctrl 补平")],
                                                    ["fill",qsTr("补平"),qsTr("从已有表面补到起笔面，Ctrl 削平")],["polish",qsTr("抛光"),qsTr("按邻近表面修整起伏")],
                                                    ["add",qsTr("堆积"),qsTr("填入所选材质，Ctrl 挖减")],["carve",qsTr("挖减"),qsTr("挖去笔刷范围，Ctrl 堆积")],
                                                    ["paint",qsTr("涂色"),qsTr("替换表面材质")],["erode",qsTr("侵蚀"),qsTr("侵蚀失去支撑的区域，碎块遇到下方结构会堆积，落空则溶解")]]
                                            readonly property int active: Math.max(0, model.findIndex(m => m[0] === builder.options.sculptMode))
                                            delegate: ViewportIconButton {
                                                required property var modelData
                                                objectName: "sculpt_" + modelData[0]
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 34
                                                glyph: "brush_" + modelData[0]
                                                hint: modelData[1] + " · " + modelData[2]
                                                checked: builder.options.sculptMode === modelData[0]
                                                onClicked: builder.setOption("sculptMode", modelData[0])
                                            }
                                        }
                                    }
                                    SectionTitle { text: qsTr("刷头") }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Repeater {
                                            model: [["round",qsTr("圆头")],["soft",qsTr("软边")],["box",qsTr("方头")]]
                                            delegate: ViewportIconButton {
                                                required property var modelData
                                                Layout.fillWidth: true
                                                objectName: "tip_" + modelData[0]
                                                glyph: "tip_" + modelData[0]
                                                hint: modelData[1]
                                                Layout.preferredHeight: 34
                                                checked: builder.options.brush === modelData[0]
                                                onClicked: {
                                                    const wasSoft = builder.options.brush === "soft"
                                                    builder.setOption("brush", modelData[0])
                                                    if (modelData[0] === "soft") {
                                                        builder.setOption("brushDecay", 100)
                                                        builder.setOption("brushFalloff", 2)
                                                    } else if (wasSoft && builder.options.brushDecay === 100 && builder.options.brushFalloff === 2) {
                                                        builder.setOption("brushDecay", 40)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        visible: !["erode","inflate","smooth","move"].includes(builder.options.sculptMode)
                                        Label { text: qsTr("方向"); color: Theme.secondary }
                                        Repeater {
                                            model: [["face",qsTr("方块面")],["surface",qsTr("曲面")],["view",qsTr("视角")]]
                                            delegate: WorkbenchButton {
                                                required property var modelData
                                                Layout.fillWidth: true
                                                leftPadding: 3
                                                rightPadding: 3
                                                text: modelData[1]
                                                checked: builder.options.brushDirection === modelData[0]
                                                onClicked: builder.setOption("brushDirection", modelData[0])
                                            }
                                        }
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label { text: qsTr("对称"); color: Theme.secondary }
                                        Repeater {
                                            model: ["x","y","z"]
                                            delegate: WorkbenchButton {
                                                required property string modelData
                                                Layout.fillWidth: true
                                                text: modelData.toUpperCase()
                                                checked: builder.options.symmetry.includes(modelData)
                                                objectName: "symmetry_" + modelData
                                                ToolTip.text: qsTr("沿资产枢轴对称雕刻")
                                                ToolTip.visible: hovered
                                                onClicked: {
                                                    const axes = builder.options.symmetry
                                                    builder.setOption("symmetry", checked ? axes.replace(modelData,"")
                                                        : (axes+modelData).split("").sort().join(""))
                                                }
                                            }
                                        }
                                    }
                                    Repeater {
                                        model: [["brushRadius",qsTr("半径"),qsTr(" 格"),16],["brushStrength",qsTr("强度"),"%",100],["brushDecay",qsTr("边缘过渡"),"%",100]]
                                        delegate: RowLayout {
                                            required property var modelData
                                            Layout.fillWidth: true
                                            spacing: 6
                                            Label {
                                                Layout.preferredWidth: 56
                                                color: Theme.secondary
                                                text: modelData[1]
                                            }
                                            WorkbenchSlider {
                                                Layout.minimumWidth: 40
                                                Layout.fillWidth: true
                                                objectName: "sculpt_" + modelData[0]
                                                enabled: modelData[0] !== "brushDecay" || builder.options.brushFalloff !== 1
                                                from: modelData[0] === "brushDecay" ? 0 : 1
                                                to: modelData[3]
                                                stepSize: 1
                                                value: builder.options[modelData[0]]
                                                onMoved: builder.setOption(modelData[0], Math.round(value))
                                            }
                                            Label {
                                                Layout.preferredWidth: 40
                                                horizontalAlignment: Text.AlignRight
                                                text: modelData[0] === "brushDecay" && builder.options.brushFalloff === 1
                                                      ? qsTr("关闭") : builder.options[modelData[0]] + modelData[2]
                                            }
                                        }
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label { text: qsTr("力度分布"); color: Theme.secondary }
                                        WorkbenchComboBox {
                                            objectName: "sculptFalloff"
                                            Layout.fillWidth: true
                                            model: [qsTr("线性衰减"), qsTr("恒定（无衰减）"), qsTr("柔和衰减")]
                                            currentIndex: builder.options.brushFalloff
                                            onActivated: builder.setOption("brushFalloff", currentIndex)
                                        }
                                    }
                                }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "shape" || root.activeTool === "block"
                                        SectionTitle {
                                            text: root.activeTool === "shape" ? qsTr("拖入视口创建") : qsTr("结构类型")
                                            Layout.topMargin: 0
                                        }
                                        WorkbenchButton {
                                            objectName: "builderShape_block"
                                            Layout.fillWidth: true
                                            visible: root.activeTool === "block"
                                            text: qsTr("单方块")
                                            checkable: true
                                            checked: root.currentShape === "block"
                                            onClicked: builder.setOption("blockShape", "block")
                                        }
                                        GridLayout {
                                            columns: 4
                                            Layout.fillWidth: true
                                            rowSpacing: 8
                                            columnSpacing: 6
                                            Repeater {
                                                model: [
                                                    {
                                                        id: "cuboid",
                                                        name: qsTr("长方体")
                                                    },
                                                    {
                                                        id: "cylinder",
                                                        name: qsTr("圆柱")
                                                    },
                                                    {
                                                        id: "ellipsoid",
                                                        name: qsTr("椭球")
                                                    },
                                                    {
                                                        id: "cone",
                                                        name: qsTr("圆锥")
                                                    },
                                                    {
                                                        id: "pyramid",
                                                        name: qsTr("棱锥")
                                                    },
                                                    {
                                                        id: "polygon",
                                                        name: qsTr("多边形")
                                                    },
                                                    {
                                                        id: "slope",
                                                        name: qsTr("斜坡")
                                                    },
                                                    {
                                                        id: "verticalSlope",
                                                        name: qsTr("竖直斜面")
                                                    },
                                                    {
                                                        id: "stairs",
                                                        name: qsTr("楼梯")
                                                    },
                                                    {
                                                        id: "dome",
                                                        name: qsTr("穹顶")
                                                    },
                                                    {
                                                        id: "wall",
                                                        name: qsTr("墙")
                                                    },
                                                    {
                                                        id: "floor",
                                                        name: qsTr("平面")
                                                    }
                                                ]
                                                delegate: ColumnLayout {
                                                    required property var modelData
                                                    Layout.fillWidth: true
                                                    spacing: 2
                                                    ViewportIconButton {
                                                        objectName: "builderShape_" + modelData.id
                                                        Layout.alignment: Qt.AlignHCenter
                                                        implicitWidth: 44
                                                        implicitHeight: 36
                                                        glyph: "shape_" + modelData.id
                                                        hint: modelData.id === "stairs" ? qsTr("楼梯：自动吸附为等高、等深的台阶。") : modelData.id === "slope" ? qsTr("斜坡：连续坡度按方块离散，不使用楼梯的等高等深约束。") : modelData.name
                                                        checkable: root.activeTool === "block"
                                                        checked: checkable && root.currentShape === modelData.id
                                                        onClicked: if (checkable) builder.setOption("blockShape", modelData.id)
                                                        MouseArea {
                                                            id: shapeSource
                                                            anchors.fill: parent
                                                            enabled: root.activeTool === "shape"
                                                            preventStealing: true
                                                            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                                                            property string asset: ""
                                                            property bool draggingShape: false
                                                            function cancelShape() {
                                                                draggingShape = false
                                                                preview.dropShape("", Qt.point(0, 0), false)
                                                            }
                                                            onPressed: {
                                                                asset = builder.assetId
                                                                draggingShape = true
                                                                preview.forceActiveFocus()
                                                            }
                                                            onPositionChanged: mouse => {
                                                                if (pressed && draggingShape && asset === builder.assetId)
                                                                    preview.dropShape(modelData.id, mapToItem(preview, mouse.x, mouse.y), false)
                                                            }
                                                            onReleased: mouse => {
                                                                if (draggingShape && asset === builder.assetId)
                                                                    preview.dropShape(modelData.id, mapToItem(preview, mouse.x, mouse.y), true)
                                                                cancelShape()
                                                            }
                                                            onCanceled: cancelShape()
                                                            Shortcut {
                                                                enabled: shapeSource.draggingShape
                                                                sequence: "Escape"
                                                                onActivated: shapeSource.cancelShape()
                                                            }
                                                        }
                                                    }
                                                    Label {
                                                        text: modelData.name
                                                        font.pixelSize: 11
                                                        Layout.alignment: Qt.AlignHCenter
                                                        color: Theme.secondary
                                                    }
                                                }
                                            }
                                        }
                                        RowLayout {
                                            visible: root.activeTool === "block" && (root.currentShape === "polygon" || root.currentShape === "pyramid")
                                            Layout.fillWidth: true
                                            Label {
                                                text: qsTr("多边形边数")
                                                Layout.fillWidth: true
                                                color: Theme.secondary
                                            }
                                            WorkbenchSpinBox {
                                                from: 3
                                                to: 32
                                                value: builder.options.sides
                                                Layout.preferredWidth: 110
                                                onValueModified: builder.setOption("sides", value)
                                            }
                                        }
                                        Rectangle {
                                            visible: root.activeTool === "block"
                                            Layout.fillWidth: true
                                            Layout.topMargin: 8
                                            implicitHeight: 1
                                            color: Theme.border
                                        }
                                        SectionTitle {
                                            visible: root.activeTool === "block"
                                            text: qsTr("生成模式")
                                            Layout.topMargin: 4
                                        }
                                        RowLayout {
                                            visible: root.activeTool === "block"
                                            Layout.fillWidth: true
                                            spacing: 6
                                            Repeater {
                                                model: [
                                                    {
                                                        key: "hollow",
                                                        name: qsTr("空心"),
                                                        hint: qsTr("仅生成外壳，保留内部空腔。与框架模式互斥。")
                                                    },
                                                    {
                                                        key: "frame",
                                                        name: qsTr("框架"),
                                                        hint: qsTr("只生成结构边缘骨架。与空心模式互斥，可调整骨架粗细。")
                                                    },
                                                    {
                                                        key: "subtract",
                                                        name: qsTr("减去"),
                                                        hint: qsTr("删除形状覆盖的已有方块，不新增部件。与替换互斥。")
                                                    },
                                                    {
                                                        key: "replace",
                                                        name: qsTr("替换"),
                                                        hint: qsTr("只替换与形状相交的已有方块材质，不填充空气。与减去互斥。")
                                                    }
                                                ]
                                                delegate: ColumnLayout {
                                                    required property var modelData
                                                    visible: root.activeTool !== "block" || modelData.key !== "subtract"
                                                    spacing: 2
                                                    ViewportIconButton {
                                                        objectName: "builderMode_" + modelData.key
                                                        implicitWidth: 44
                                                        implicitHeight: 36
                                                        glyph: "mode_" + modelData.key
                                                        hint: root.activeTool === "block" && modelData.key === "replace" ? qsTr("右键只替换相交方块，不填空气；左键始终减去。") : modelData.hint
                                                        checked: !!builder.options[modelData.key]
                                                        onClicked: builder.setOption(modelData.key, !builder.options[modelData.key])
                                                    }
                                                    Label {
                                                        text: modelData.name
                                                        color: Theme.secondary
                                                        font.pixelSize: 11
                                                        Layout.alignment: Qt.AlignHCenter
                                                    }
                                                }
                                            }
                                        }
                                        RowLayout {
                                            visible: root.activeTool === "block" && root.currentShape === "stairs"
                                            Label {
                                                text: qsTr("台阶深度 / 格")
                                                color: Theme.secondary
                                                Layout.fillWidth: true
                                            }
                                            WorkbenchSpinBox {
                                                from: 1
                                                to: 128
                                                value: builder.options.stepDepth
                                                Layout.preferredWidth: 100
                                                onValueModified: builder.setOption("stepDepth", value)
                                            }
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            visible: root.activeTool === "block" && (builder.options.hollow || builder.options.frame)
                                            Label {
                                                text: builder.options.frame ? qsTr("骨架粗细 / 格") : qsTr("壁厚 / 格")
                                                color: Theme.secondary
                                                Layout.fillWidth: true
                                            }
                                            WorkbenchSpinBox {
                                                Layout.preferredWidth: 128
                                                from: 1
                                                to: 128
                                                value: builder.options.thickness
                                                onValueModified: builder.setOption("thickness", value)
                                            }
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "box"
                                        SectionTitle {
                                            text: qsTr("创建选框")
                                            Layout.topMargin: 0
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                text: qsTr("初始高度 / 格")
                                                Layout.fillWidth: true
                                                color: Theme.secondary
                                            }
                                            WorkbenchSpinBox {
                                                Layout.preferredWidth: 110
                                                from: 1
                                                to: 384
                                                value: builder.options.boxHeight
                                                onValueModified: builder.setOption("boxHeight", value)
                                            }
                                        }
                                        ToolAction {
                                            text: qsTr("清空全部选框 · %1").arg(root.shortcut("clearSelection"))
                                            onClicked: builder.clearSelectionBoxes()
                                        }
                                        SectionTitle {
                                            text: qsTr("选择框列表")
                                        }
                                        Repeater {
                                            model: root.viewState.selectionBoxes || []
                                            delegate: RowLayout {
                                                required property var modelData
                                                required property int index
                                                Layout.fillWidth: true
                                                ToolAction {
                                                    text: qsTr("选框 ") + (index + 1)
                                                    checkable: true
                                                    checked: modelData.active
                                                    onClicked: builder.selectionBox("select", {
                                                        id: modelData.id
                                                    })
                                                }
                                                WorkbenchButton {
                                                    text: "×"
                                                    onClicked: builder.selectionBox("remove", {
                                                        id: modelData.id
                                                    })
                                                }
                                            }
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            visible: !!root.activeBox.id
                                            SectionTitle {
                                                text: qsTr("当前选框位置 / 格")
                                            }
                                            Repeater {
                                                model: ["X", "Y", "Z"]
                                                delegate: RowLayout {
                                                    required property string modelData
                                                    required property int index
                                                    Layout.fillWidth: true
                                                    Label {
                                                        text: modelData
                                                        Layout.fillWidth: true
                                                        color: Theme.secondary
                                                    }
                                                    WorkbenchSpinBox {
                                                        onScrubStarted: builder.beginBoxGesture()
                                                        onScrubFinished: cancelled => builder.endBoxGesture(cancelled)
                                                        objectName: "builderBoxPosition" + index
                                                        Layout.preferredWidth: 140
                                                        from: -4096
                                                        to: 4096
                                                        value: root.activeBox.position ? root.activeBox.position[index] : 0
                                                        onValueModified: builder.selectionBox("update", {
                                                            id: root.activeBox.id,
                                                            field: "position",
                                                            axis: index,
                                                            value: value
                                                        })
                                                    }
                                                }
                                            }
                                            SectionTitle {
                                                text: qsTr("当前选框尺寸 / 格")
                                            }
                                            Repeater {
                                                model: [qsTr("宽 X"), qsTr("高 Y"), qsTr("深 Z")]
                                                delegate: RowLayout {
                                                    required property string modelData
                                                    required property int index
                                                    Layout.fillWidth: true
                                                    Label {
                                                        text: modelData
                                                        Layout.fillWidth: true
                                                        color: Theme.secondary
                                                    }
                                                    WorkbenchSpinBox {
                                                        onScrubStarted: builder.beginBoxGesture()
                                                        onScrubFinished: cancelled => builder.endBoxGesture(cancelled)
                                                        objectName: "builderBoxSize" + index
                                                        Layout.preferredWidth: 140
                                                        from: 1
                                                        to: 512
                                                        value: root.activeBox.size ? root.activeBox.size[index] : 1
                                                        onValueModified: builder.selectionBox("update", {
                                                            id: root.activeBox.id,
                                                            field: "size",
                                                            axis: index,
                                                            value: value
                                                        })
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "box"
                                        SectionTitle {
                                            text: qsTr("选择范围")
                                            Layout.topMargin: 0
                                        }
                                        ToolAction {
                                            objectName: "builderFaceSelect"
                                            visible: root.activeTool === "select"
                                            text: qsTr("选面")
                                            checkable: true
                                            checked: builder.tool === "face"
                                            onClicked: {
                                                builder.tool = "face";
                                                root.buildingViewport.forceActiveFocus();
                                            }
                                        }
                                        Label {
                                            text: qsTr("已选 ") + (root.viewState.selection || []).length + qsTr(" 个部件 / ") + (root.viewState.selectedCells || 0) + qsTr(" 个方块")
                                            color: Theme.muted
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                        }
                                        SectionTitle {
                                            text: qsTr("选区编辑")
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                text: qsTr("推拉 / 格")
                                                color: Theme.secondary
                                                Layout.fillWidth: true
                                            }
                                            WorkbenchSpinBox {
                                                Layout.preferredWidth: 128
                                                from: -128
                                                to: 128
                                                value: builder.options.pushDistance
                                                onValueModified: builder.setOption("pushDistance", value)
                                            }
                                        }
                                        ToolAction {
                                            text: qsTr("推拉选区 / 面")
                                            enabled: root.viewState.selectedCells > 0
                                            onClicked: builder.command("push")
                                        }
                                        ToolAction {
                                            text: qsTr("拆为独立部件")
                                            enabled: root.viewState.selectedCells > 0
                                            onClicked: builder.command("extract")
                                        }
                                        SectionTitle {
                                            text: qsTr("部件组合")
                                        }
                                        ToolAction {
                                            text: qsTr("直接创建副本")
                                            enabled: root.hasSelection
                                            onClicked: builder.command("copy")
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            ToolAction {
                                                text: qsTr("镜像 X")
                                                enabled: root.hasSelection
                                                onClicked: builder.command("mirror", {
                                                    axis: 0
                                                })
                                            }
                                            ToolAction {
                                                text: qsTr("镜像 Z")
                                                enabled: root.hasSelection
                                                onClicked: builder.command("mirror", {
                                                    axis: 2
                                                })
                                            }
                                        }
                                        ToolAction {
                                            text: qsTr("合并选中部件")
                                            enabled: (root.viewState.selection || []).length > 1
                                            onClicked: builder.command("merge")
                                        }
                                    }
                                    WorkbenchCheckBox {
                                        visible: root.activeTool === "block"
                                        text: qsTr("放置 / 敲除音效")
                                        checked: builder.options.sound
                                        onToggled: builder.setOption("sound", checked)
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: ["block", "box"].includes(root.activeTool) || (root.activeTool === "sculpt" && ["add","paint"].includes(builder.options.sculptMode))
                                        SectionTitle {
                                            text: (root.activeTool === "select" || root.activeTool === "box") ? qsTr("替换材质") : qsTr("绘制材质")
                                        }
                                        MaterialPicker {
                                            objectName: "builderMaterialPicker"
                                            Layout.fillWidth: true
                                            controller: root.controller
                                            selectedMaterial: builder.options.state
                                            onMaterialChosen: state => builder.setOption("state", state)
                                        }
                                        ToolAction {
                                            visible: root.activeTool === "box"
                                            text: qsTr("替换选中内容的材质")
                                            enabled: root.hasSelection
                                            onClicked: builder.command("material")
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "pivot"
                                        SectionTitle {
                                            text: qsTr("快速定位")
                                            Layout.topMargin: 0
                                        }
                                        Repeater {
                                            model: [
                                                {
                                                    id: "bottom",
                                                    name: qsTr("底部中心")
                                                },
                                                {
                                                    id: "center",
                                                    name: qsTr("整体中心")
                                                },
                                                {
                                                    id: "selection",
                                                    name: qsTr("选中部件中心")
                                                }
                                            ]
                                            delegate: ToolAction {
                                                required property var modelData
                                                text: modelData.name
                                                onClicked: builder.command("pivot", {
                                                    mode: modelData.id
                                                })
                                            }
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "opening"
                                        ToolAction {
                                            objectName: "builderAddOpening"
                                            text: qsTr("＋ 添加开口")
                                            onClicked: {
                                                builder.command("opening");
                                                root.buildingViewport.forceActiveFocus();
                                            }
                                        }
                                        SectionTitle {
                                            text: qsTr("开口列表")
                                        }
                                        Label {
                                            visible: !(root.viewState.openings || []).length
                                            text: qsTr("尚未添加开口")
                                            color: Theme.muted
                                        }
                                        Repeater {
                                            model: root.viewState.openings || []
                                            delegate: RowLayout {
                                                required property var modelData
                                                Layout.fillWidth: true
                                                WorkbenchCheckBox {
                                                    checked: modelData.enabled
                                                    onToggled: builder.command("visible", {
                                                        id: modelData.id,
                                                        visible: checked
                                                    })
                                                }
                                                ToolAction {
                                                    text: modelData.name || modelData.kind
                                                    checkable: true
                                                    checked: modelData.selected
                                                    onClicked: {
                                                        builder.select(modelData.id);
                                                        root.buildingViewport.forceActiveFocus();
                                                    }
                                                }
                                                WorkbenchButton {
                                                    text: "×"
                                                    Accessible.name: qsTr("删除开口")
                                                    onClicked: builder.command("remove", {
                                                        id: modelData.id
                                                    })
                                                }
                                            }
                                        }
                                        SectionTitle {
                                            text: qsTr("定位与变换")
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                text: qsTr("旋转步进 / °")
                                                color: Theme.secondary
                                                Layout.fillWidth: true
                                            }
                                            WorkbenchSpinBox {
                                                Layout.preferredWidth: 112
                                                from: 1
                                                to: 90
                                                value: builder.options.rotationStep
                                                onValueModified: builder.setOption("rotationStep", value)
                                            }
                                        }
                                        ToolAction {
                                            text: qsTr("创建开口副本")
                                            enabled: root.hasSelection
                                            onClicked: builder.command("copy")
                                        }
                                        ToolAction {
                                            text: qsTr("在视口指定内部")
                                            checkable: true
                                            checked: builder.tool === "inside"
                                            onClicked: {
                                                builder.tool = "inside";
                                                root.buildingViewport.forceActiveFocus();
                                            }
                                        }
                                        SectionTitle {
                                            text: qsTr("封闭状态")
                                        }
                                        Label {
                                            objectName: "builderClosure"
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                            color: root.viewState.analysis?.valid ? Theme.success : Theme.warning
                                            text: ({
                                                    pending: qsTr("待检查"),
                                                    checking: qsTr("正在检查封闭状态…"),
                                                    pass: qsTr("封闭检查通过"),
                                                    fail: qsTr("封闭检查未通过")
                                                })[root.viewState.analysis?.status] || qsTr("待检查")
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                            text: (root.viewState.analysis?.diagnostics || []).join("\n")
                                            color: Theme.secondary
                                            visible: text.length > 0
                                        }
                                        ToolAction {
                                            text: root.viewState.analysis?.focus ? qsTr("定位问题位置") : qsTr("查看所选开口")
                                            enabled: root.viewState.analysis?.status === "fail"
                                            onClicked: root.buildingViewport.builderView("problem")
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "settings"
                                        SectionTitle {
                                            text: qsTr("结构类别")
                                            Layout.topMargin: 0
                                        }
                                        WorkbenchComboBox {
                                            Layout.fillWidth: true
                                            model: [qsTr("开放结构"), qsTr("封闭结构")]
                                            currentIndex: root.viewState.category === "closed" ? 1 : 0
                                            onActivated: builder.command("settings", {
                                                category: currentIndex === 0 ? "open" : "closed"
                                            })
                                        }
                                        SectionTitle {
                                            text: qsTr("场景放置")
                                        }
                                        WorkbenchComboBox {
                                            Layout.fillWidth: true
                                            model: [
                                                {
                                                    id: "place",
                                                    name: qsTr("仅放实体块")
                                                },
                                                {
                                                    id: "carve",
                                                    name: qsTr("实体形状挖空")
                                                },
                                                {
                                                    id: "ignore",
                                                    name: qsTr("保留目标")
                                                },
                                                {
                                                    id: "cave",
                                                    name: qsTr("壳体与内部挖空")
                                                }
                                            ].filter(a => a.id !== "cave" || root.viewState.category === "closed")
                                            textRole: "name"
                                            valueRole: "id"
                                            currentIndex: Math.max(0, model.findIndex(a => a.id === root.viewState.placement))
                                            onActivated: builder.command("settings", {
                                                placement: currentValue
                                            })
                                        }
                                        SectionTitle {
                                            text: qsTr("地基处理")
                                        }
                                        WorkbenchComboBox {
                                            Layout.fillWidth: true
                                            model: [qsTr("刚性放置"), qsTr("切填地形"), qsTr("支撑地基")]
                                            currentIndex: root.viewState.groundBlend || 0
                                            onActivated: builder.command("settings", {
                                                groundBlend: currentIndex
                                            })
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                ColumnLayout {
                    SplitView.fillWidth: true
                    spacing: 1
                    RowLayout {
                        Layout.fillWidth: true
                        Repeater {
                            model: [
                                {
                                    glyph: "move",
                                    hint: qsTr("移动 · W")
                                },
                                {
                                    glyph: "rotate",
                                    hint: qsTr("旋转 · E")
                                },
                                {
                                    glyph: "scale",
                                    hint: qsTr("缩放 · R")
                                }
                            ]
                            delegate: ViewportIconButton {
                                required property var modelData
                                required property int index
                                objectName: "builderTransform" + index
                                glyph: modelData.glyph
                                readonly property bool auxiliary: ["box", "block", "sculpt", "settings"].includes(builder.tool)
                                hint: modelData.hint + (auxiliary ? qsTr(" · 拖动选中内容，Q 收起手柄") : "")
                                enabled: builder.tool !== "pivot" || index === 0
                                checkable: true
                                checked: root.buildingViewport.gizmoMode === index
                                onClicked: {
                                    root.buildingViewport.setGizmoMode(auxiliary && root.buildingViewport.gizmoMode === index ? -1 : index);
                                    root.buildingViewport.forceActiveFocus();
                                }
                            }
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                        Label {
                            text: qsTr("剖切 Y")
                        }
                        WorkbenchSpinBox {
                            objectName: "builderClipHeight"
                            from: 1
                            to: 384
                            value: builder.options.clipHeight
                            onValueModified: builder.setOption("clipHeight", value)
                        }
                        Repeater {
                            model: [
                                {
                                    id: "front",
                                    name: qsTr("前")
                                },
                                {
                                    id: "side",
                                    name: qsTr("侧")
                                },
                                {
                                    id: "top",
                                    name: qsTr("顶")
                                },
                                {
                                    id: "perspective",
                                    name: qsTr("透视")
                                }
                            ]
                            delegate: WorkbenchButton {
                                required property var modelData
                                text: modelData.name
                                onClicked: root.buildingViewport.builderView(modelData.id)
                            }
                        }
                        ViewportIconButton {
                            glyph: "grid"
                            hint: qsTr("方块网格")
                            checkable: true
                            checked: root.buildingViewport.blockGrid
                            onClicked: root.buildingViewport.blockGrid = !root.buildingViewport.blockGrid
                        }
                        ViewportIconButton {
                            objectName: "assetLighting"
                            glyph: "sun"
                            hint: qsTr("光照预览")
                            checkable: true
                            checked: controller.assetInspector.environmentDetails.enabled
                            onClicked: controller.assetInspector.setEnvironment({
                                enabled: !controller.assetInspector.environmentDetails.enabled
                            })
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        color: "#151e29"
                        clip: true
                        VoxelViewport {
                            id: preview
                            objectName: "assetPreviewViewport"
                            anchors.fill: parent
                            editor: root.controller.assetInspector
                            navigationSource: root.controller.cameraController
                            builder: root.builder
                            textureAnisotropy: root.controller.cameraController?.textureAnisotropy ?? 8
                        }
                        Canvas {
                            id: overlay
                            anchors.fill: parent
                            property var boxes: root.buildingViewport.builderOverlay
                            onBoxesChanged: requestPaint()
                            onPaint: {
                                let c = getContext("2d");
                                c.reset();
                                let faces = [[0, 1, 3, 2], [4, 5, 7, 6], [0, 2, 6, 4], [1, 3, 7, 5], [0, 1, 5, 4], [2, 3, 7, 6]];
                                for (let b of boxes) {
                                    if (b.brush) {
                                        c.strokeStyle = b.color
                                        c.lineWidth = 1.5
                                        for (let index = 0; index < 2; ++index) {
                                            const ring = index ? b.core : b.outline
                                            if (ring.length === 0) continue
                                            c.beginPath()
                                            c.globalAlpha = b.faded && !index ? .45 : 1
                                            for (let i=0; i<ring.length; ++i) {
                                                const x = ring[i].x, y = ring[i].y
                                                if (i) c.lineTo(x,y)
                                                else c.moveTo(x,y)
                                            }
                                            c.closePath()
                                            c.stroke()
                                        }
                                        c.globalAlpha = 1
                                        c.fillStyle = b.color
                                        c.fillRect(b.x-1,b.y-1,2,2)
                                        continue
                                    }
                                    if (b.rectangle) {
                                        c.strokeStyle = "#7bd9ec";
                                        c.strokeRect(...b.rectangle);
                                        continue;
                                    }
                                    if (b.handle) {
                                        c.globalAlpha = b.behind ? .18 : .9;
                                        c.lineWidth = 1;
                                        c.strokeStyle = "#e9d69b";
                                        c.fillStyle = b.selected ? "#e9d69b" : "#273744";
                                        c.beginPath();
                                        if (b.axis >= 0)
                                            c.rect(b.x - 4, b.y - 4, 8, 8);
                                        else
                                            c.arc(b.x, b.y, 3.5, 0, Math.PI * 2);
                                        c.fill();
                                        c.stroke();
                                        c.globalAlpha = 1;
                                        continue;
                                    }
                                    let p = b.points;
                                    if (b.face) {
                                        c.globalAlpha = .8;
                                        c.lineWidth = 1.2;
                                        c.strokeStyle = b.color;
                                        c.beginPath();
                                        p.forEach((v, i) => {
                                            if (i)
                                                c.lineTo(v.x, v.y);
                                            else
                                                c.moveTo(v.x, v.y);
                                        });
                                        c.closePath();
                                        c.stroke();
                                        c.globalAlpha = 1;
                                        continue;
                                    }
                                    if (b.id !== "placement-hover") continue
                                    c.strokeStyle = b.color;
                                    c.fillStyle = b.color;
                                    c.lineWidth = b.lineWidth || 1.5;
                                    for (let face of faces) {
                                        c.beginPath();
                                        face.forEach((v, i) => {
                                            if (i)
                                                c.lineTo(p[v].x, p[v].y);
                                            else
                                                c.moveTo(p[v].x, p[v].y);
                                        });
                                        c.closePath();
                                        if (b.fill) {
                                            c.globalAlpha = .08;
                                            c.fill();
                                            c.globalAlpha = 1;
                                        }
                                    }
                                    c.globalAlpha = b.opacity === undefined ? 1 : b.opacity;
                                    c.beginPath();
                                    for (let i = 0; i < 8; i++)
                                        for (let axis = 0; axis < 3; axis++)
                                            if (!(i & (1 << axis))) {
                                                let j = i | (1 << axis);
                                                c.moveTo(p[i].x, p[i].y);
                                                c.lineTo(p[j].x, p[j].y);
                                            }
                                    c.stroke();
                                    c.globalAlpha = 1;
                                }
                            }
                        }
                        GizmoOverlay {
                            anchors.fill: parent
                            viewport: preview
                            visible: !preview.builderControlGizmo.active
                        }
                        GizmoOverlay {
                            anchors.fill: parent
                            viewport: preview
                            overlay: preview.builderControlGizmo
                        }
                        Label {
                            anchors.top: parent.top
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.margins: 12
                            visible: preview.buildingPreviewBusy
                            text: qsTr("正在生成方块预览…")
                            color: Theme.secondary
                        }
                        Label {
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.margins: 8
                            text: root.activeInfo.name + " · " + (root.viewState.blocks || 0) + qsTr(" 方块")
                            color: Theme.secondary
                            font.pixelSize: 11
                        }
                    }
                }
                ColumnLayout {
                    SplitView.preferredWidth: 250
                    SplitView.minimumWidth: 200
                    spacing: 0
                    Label {
                        text: qsTr("结构大纲")
                        font.bold: true
                        Layout.margins: 12
                    }
                    OutlinerList {
                        id: partList
                        objectName: "builderPartList"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: 120
                        clip: true
                        readonly property var rows: root.viewState.parts || []
                        model: rows.length
                        delegate: ItemDelegate {
                            id: partRow
                            required property int index
                            readonly property var modelData: partList.rows[index] || ({})
                            width: partList.rowWidth
                            implicitHeight: 30
                            rightPadding: 38
                            highlighted: modelData.selected
                            objectName: "builderPart_" + modelData.id
                            background: Rectangle {
                                color: parent.highlighted ? Theme.selection : parent.hovered ? Theme.hover : "transparent"
                            }
                            contentItem: RowLayout {
                                spacing: 8
                                Canvas {
                                    Layout.preferredWidth: 16
                                    Layout.preferredHeight: 16
                                    onPaint: {
                                        let c = getContext("2d");
                                        c.reset();
                                        c.strokeStyle = Theme.secondary;
                                        c.lineWidth = 1.2;
                                        c.strokeRect(2, 2, 12, 12);
                                        c.beginPath();
                                        c.moveTo(2, 6);
                                        c.lineTo(14, 6);
                                        if (partRow.modelData.subtract) {
                                            c.moveTo(5, 10);
                                            c.lineTo(11, 10);
                                        }
                                        c.stroke();
                                    }
                                }
                                Text {
                                    text: partRow.modelData.name
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    color: partRow.modelData.visible ? Theme.text : Theme.muted
                                    font.pixelSize: 12
                                }
                            }
                            function choose(toggle) {
                                const targetId = modelData.id
                                const targetBuilder = root.builder
                                const targetViewport = root.buildingViewport
                                targetBuilder.tool = "select"
                                targetBuilder.select(targetId, toggle)
                                targetViewport.forceActiveFocus()
                            }
                            MouseArea {
                                anchors.fill: parent
                                anchors.rightMargin: 32
                                onPressed: partList.cancelFlick()
                                onClicked: mouse => partRow.choose(!!(mouse.modifiers & Qt.ShiftModifier))
                            }
                            onClicked: choose(false)
                            ViewportIconButton {
                                objectName: "partVisible_" + partRow.modelData.id
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 30
                                height: 28
                                glyph: partRow.modelData.visible ? "eye" : "eyeOff"
                                hint: partRow.modelData.visible ? qsTr("隐藏部件") : qsTr("显示部件")
                                onClicked: builder.command("visible", {
                                    id: partRow.modelData.id,
                                    visible: !partRow.modelData.visible
                                })
                            }
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 1
                        color: Theme.border
                    }
                    WorkbenchScrollView {
                        id: detailsScroll
                        objectName: "builderDetailsScroll"
                        contentWidth: availableWidth
                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                        padding: 10
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(520, parent.height * .58)
                        clip: true
                        ColumnLayout {
                            width: detailsScroll.availableWidth
                            spacing: 12
                            PanelHeading {
                                title: qsTr("详细信息")
                                helpName: "builderDetailsHelp"
                                hint: (root.selectedPart.id ? qsTr("点击顶点、边或面，拖动 XYZ 轴调整。部件围绕自身枢轴变换，按 P 编辑部件枢轴。")
                                                            : qsTr("单击或框选部件，Shift 追加选择。取消选择后按 P 编辑资产枢轴。"))
                                    + qsTr("\n形状是独立部件。方块编辑与选区修改记录为撤销步骤。")
                                    + (["pyramid", "polygon"].includes(root.selectedPart.shape) ? qsTr("\n改变边数会重建规则轮廓，可撤销。") : "")
                            }
                            WorkbenchTextField {
                                Layout.fillWidth: true
                                visible: (root.viewState.selection || []).length === 1
                                text: root.selectedItem.name || ""
                                placeholderText: qsTr("所选部件 / 开口名称")
                                onEditingFinished: {
                                    if (text)
                                        builder.command("rename", {
                                            name: text
                                        });
                                }
                            }
                            Label {
                                visible: !!root.selectedPart.id
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.secondary
                                text: (root.selectedPart.subtract ? qsTr("减去部件") : qsTr("实体部件")) + " · " + (root.selectedPart.blocks || 0) + qsTr(" 方块")
                            }
                            ReferencePicker {
                                objectName: "builderPartMaterial"
                                Layout.fillWidth: true
                                visible: !!root.selectedPart.id && (root.viewState.selection || []).length === 1
                                enabled: !!root.selectedPart.material
                                controller: root.controller
                                selected: root.selectedPart.material || ""
                                thumbnailName:"partMaterialPreview"
                                onChosen:state=>builder.command("material",{id:root.selectedPart.id,state:state})
                            }
                            RowLayout {
                                visible: root.selectedPart.shape === "pyramid" || root.selectedPart.shape === "polygon"
                                Layout.fillWidth: true
                                Label {
                                    text: root.selectedPart.shape === "pyramid" ? qsTr("底面棱数") : qsTr("多边形边数")
                                    color: Theme.secondary
                                    Layout.fillWidth: true
                                }
                                WorkbenchSpinBox {
                                    objectName: "builderSelectedSides"
                                    from: 3
                                    to: 32
                                    value: root.selectedPart.shapeSides || 4
                                    Layout.preferredWidth: 100
                                    onValueModified: builder.command("shapeParameters", {
                                        id: root.selectedPart.id,
                                        sides: value
                                    })
                                }
                            }
                            RowLayout {
                                visible: root.selectedPart.shape === "stairs"
                                Layout.fillWidth: true
                                Label {
                                    text: qsTr("台阶深度")
                                    color: Theme.secondary
                                    Layout.fillWidth: true
                                }
                                WorkbenchSpinBox {
                                    from: 1
                                    to: 128
                                    value: root.selectedPart.shapeStepDepth || 2
                                    Layout.preferredWidth: 100
                                    onValueModified: builder.command("shapeParameters", {
                                        id: root.selectedPart.id,
                                        stepDepth: value
                                    })
                                }
                            }
                            Repeater {
                                model: [
                                    {
                                        key: "position",
                                        name: qsTr("位移"),
                                        min: -4096,
                                        max: 4096
                                    },
                                    {
                                        key: "rotation",
                                        name: qsTr("旋转 / 90°"),
                                        min: -360,
                                        max: 360
                                    },
                                    {
                                        key: root.selectedPart.shape ? "shapeSize" : "scale",
                                        name: root.selectedPart.shape ? qsTr("尺寸 / 格") : qsTr("缩放"),
                                        min: 1,
                                        max: root.selectedPart.shape ? 512 : 16
                                    }
                                ]
                                delegate: ColumnLayout {
                                    required property var modelData
                                    property var transformInfo: modelData
                                    visible: !!root.selectedPart.id
                                    Layout.fillWidth: true
                                    Label {
                                        text: parent.transformInfo.name
                                        color: Theme.secondary
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 4
                                        Repeater {
                                            model: 3
                                            delegate: ColumnLayout {
                                                required property int index
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                Layout.preferredWidth: 1
                                                Label {
                                                    text: ["X", "Y", "Z"][index]
                                                    color: ["#ef6666", "#76d789", "#70a9ff"][index]
                                                }
                                                WorkbenchSpinBox {
                                                    objectName: "builderPart_" + transformInfo.key + "_" + index
                                                    onScrubStarted: builder.beginGesture()
                                                    onScrubFinished: function (cancelled) {
                                                        builder.endGesture(cancelled);
                                                    }
                                                    compact: true
                                                    Layout.fillWidth: true
                                                    Layout.minimumWidth: 0
                                                    Layout.preferredWidth: 1
                                                    from: transformInfo.min
                                                    to: transformInfo.max
                                                    stepSize: transformInfo.key === "rotation" ? 90 : 1
                                                    value: (root.selectedPart[transformInfo.key] || [0, 0, 0])[index]
                                                    onValueModified: {
                                                        let v = (root.selectedPart[transformInfo.key] || [0, 0, 0]).slice();
                                                        v[index] = value;
                                                        let data = {
                                                            id: root.selectedPart.id
                                                        };
                                                        data[transformInfo.key] = v;
                                                        builder.command(transformInfo.key === "shapeSize" ? "shapeSize" : "transform", data);
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            Rectangle {
                                visible: !!root.selectedPart.id
                                Layout.fillWidth: true
                                implicitHeight: 1
                                color: Theme.border
                            }
                            ModifierStack {
                                visible: !!root.selectedPart.id
                                Layout.fillWidth: true
                                part: root.selectedPart
                                editor: builder
                            }
                            ToolAction {
                                text: qsTr("删除选中 · Delete")
                                enabled: (root.viewState.selection || []).length > 0
                                onClicked: builder.command("remove")
                            }
                        }
                    }
                }
            }
        }
    }
}
