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
    Shortcut {
        sequence: "Ctrl+D"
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
            name: "部件选择",
            icon: "cursor",
            hint: "点击选择部件；拖动平面矩形批量选择部件。Shift 可追加。"
        },
        {
            id: "shape",
            name: "形状工具",
            icon: "cube",
            hint: "依次左键点击起点、底面终点和高度，可向上或向下拉出。不必按住鼠标；Shift 等比例，Esc 放弃预览。"
        },
        {
            id: "block",
            name: "方块编辑",
            icon: "blockAdd",
            hint: "单方块：左键敲除、右键短按放置。结构：左键三次减去、右键三次添加，高度可向上或向下；替换仅影响右键。右键长按或拖动转向，Esc 放弃预览。"
        },
        {
            id: "box",
            name: "立体选框",
            icon: "selectionBox",
            hint: "拖出底面建立立体选框，可继续拖动添加多个框。Ctrl+D 清空。"
        },
        {
            id: "pivot",
            name: "枢轴",
            icon: "pivot",
            key: "P",
            hint: "拖动高亮方块的移动手柄，保存后应用。"
        },
        {
            id: "opening",
            name: "开口定位",
            icon: "door",
            key: "O",
            hint: "用高亮体积覆盖开口，松手后自动检查。"
        },
        {
            id: "settings",
            name: "资产设置",
            icon: "sliders",
            hint: "设置结构类别与放置规则，保存后应用。"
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
        title: "建筑另存为"
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        WorkbenchTextField {
            id: newName
            width: 280
            placeholderText: "新资产名称"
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
                text: (root.viewState.modified ? "● " : "") + (root.viewState.name || "建筑编辑器")
                elide: Text.ElideRight
            }
            WorkbenchButton {
                objectName: "builderUndo"
                text: "撤销"
                enabled: root.viewState.canUndo || false
                onClicked: builder.undo()
            }
            WorkbenchButton {
                text: "重做"
                enabled: root.viewState.canRedo || false
                onClicked: builder.redo()
            }
            WorkbenchButton {
                objectName: "builderSave"
                text: "保存 · Ctrl+S"
                onClicked: builder.save()
            }
            WorkbenchButton {
                text: "另存为…"
                onClicked: {
                    newName.text = root.viewState.name + " 副本";
                    saveAsDialog.open();
                }
            }
            WorkbenchButton {
                text: "在场景放置"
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
                            hint: modelData.id === "slope" ? "斜坡：连续倾斜表面，落成方块后形成细密坡面。" : modelData.id === "stairs" ? "楼梯：具有明确踏面；可设置每级台阶深度。" : modelData.id === "wall" ? "墙：拖动两个端点确定方向，可以沿斜线建墙，再拉出高度。" : modelData.name + (modelData.key ? " · " + modelData.key : "")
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
                        hint: "聚焦建筑 · F"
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
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.margins: 12
                            Label {
                                objectName: "builderToolTitle"
                                Layout.fillWidth: true
                                text: root.activeInfo.name
                                font.bold: true
                                font.pixelSize: 14
                            }
                            Label {
                                text: root.activeInfo.key || ""
                                color: Theme.muted
                            }
                            ViewportIconButton {
                                objectName: "builderCollapseTools"
                                glyph: "collapse"
                                hint: "收起工具参数"
                                onClicked: root.panelExpanded = false
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            height: 1
                            color: Theme.border
                        }
                        ScrollView {
                            id: left
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            contentWidth: availableWidth
                            clip: true
                            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                            ColumnLayout {
                                width: left.availableWidth
                                spacing: 8
                                Label {
                                    Layout.fillWidth: true
                                    Layout.margins: 12
                                    wrapMode: Text.WordWrap
                                    color: Theme.secondary
                                    text: root.activeInfo.hint
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 12
                                    Layout.rightMargin: 12
                                    Layout.bottomMargin: 16
                                    spacing: 8
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "shape" || root.activeTool === "block"
                                        SectionTitle {
                                            text: "结构类型"
                                            Layout.topMargin: 0
                                        }
                                        WorkbenchButton {
                                            objectName: "builderShape_block"
                                            Layout.fillWidth: true
                                            visible: root.activeTool === "block"
                                            text: "单方块"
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
                                                        name: "长方体"
                                                    },
                                                    {
                                                        id: "cylinder",
                                                        name: "圆柱"
                                                    },
                                                    {
                                                        id: "ellipsoid",
                                                        name: "椭球"
                                                    },
                                                    {
                                                        id: "cone",
                                                        name: "圆锥"
                                                    },
                                                    {
                                                        id: "pyramid",
                                                        name: "棱锥"
                                                    },
                                                    {
                                                        id: "polygon",
                                                        name: "多边形"
                                                    },
                                                    {
                                                        id: "slope",
                                                        name: "斜坡"
                                                    },
                                                    {
                                                        id: "verticalSlope",
                                                        name: "竖直斜面"
                                                    },
                                                    {
                                                        id: "stairs",
                                                        name: "楼梯"
                                                    },
                                                    {
                                                        id: "dome",
                                                        name: "穹顶"
                                                    },
                                                    {
                                                        id: "wall",
                                                        name: "墙"
                                                    },
                                                    {
                                                        id: "floor",
                                                        name: "平面"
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
                                                        hint: modelData.id === "stairs" ? "楼梯：自动吸附为等高、等深的台阶。" : modelData.id === "slope" ? "斜坡：连续坡度按方块离散，不使用楼梯的等高等深约束。" : modelData.name
                                                        checkable: true
                                                        checked: root.currentShape === modelData.id
                                                        onClicked: builder.setOption(root.activeTool === "block" ? "blockShape" : "shape", modelData.id)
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
                                            visible: root.currentShape === "polygon" || root.currentShape === "pyramid"
                                            Layout.fillWidth: true
                                            Label {
                                                text: "多边形边数"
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
                                            Layout.fillWidth: true
                                            Layout.topMargin: 8
                                            implicitHeight: 1
                                            color: Theme.border
                                        }
                                        SectionTitle {
                                            text: "生成模式"
                                            Layout.topMargin: 4
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 6
                                            Repeater {
                                                model: [
                                                    {
                                                        key: "hollow",
                                                        name: "空心",
                                                        hint: "仅生成外壳，保留内部空腔。与框架模式互斥。"
                                                    },
                                                    {
                                                        key: "frame",
                                                        name: "框架",
                                                        hint: "只生成结构边缘骨架。与空心模式互斥，可调整骨架粗细。"
                                                    },
                                                    {
                                                        key: "subtract",
                                                        name: "减去",
                                                        hint: "删除形状覆盖的已有方块，不新增部件。与替换互斥。"
                                                    },
                                                    {
                                                        key: "replace",
                                                        name: "替换",
                                                        hint: "只替换与形状相交的已有方块材质，不填充空气。与减去互斥。"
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
                                                        hint: root.activeTool === "block" && modelData.key === "replace" ? "右键只替换相交方块，不填空气；左键始终减去。" : modelData.hint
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
                                        Label {
                                            visible: root.activeTool === "block" && root.currentShape !== "block"
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                            color: Theme.secondary
                                            text: "半透明预览：蓝色添加 · 红色减去 · 黄色替换\n只标记实际变动的方块，确认后恢复原材质。"
                                        }
                                        RowLayout {
                                            visible: root.currentShape === "stairs"
                                            Label {
                                                text: "台阶深度 / 格"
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
                                            visible: builder.options.hollow || builder.options.frame
                                            Label {
                                                text: builder.options.frame ? "骨架粗细 / 格" : "壁厚 / 格"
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
                                            text: "创建选框"
                                            Layout.topMargin: 0
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                text: "初始高度 / 格"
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
                                            text: "清空全部选框 · Ctrl+D"
                                            onClicked: builder.clearSelectionBoxes()
                                        }
                                        SectionTitle {
                                            text: "选择框列表"
                                        }
                                        Repeater {
                                            model: root.viewState.selectionBoxes || []
                                            delegate: RowLayout {
                                                required property var modelData
                                                required property int index
                                                Layout.fillWidth: true
                                                ToolAction {
                                                    text: "选框 " + (index + 1)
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
                                        Label {
                                            visible: !(root.viewState.selectionBoxes || []).length
                                            text: "拖动新建；单击已有线框选中。选中后可拖动面或顶点控制柄。"
                                            color: Theme.muted
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            visible: !!root.activeBox.id
                                            SectionTitle {
                                                text: "当前选框位置 / 格"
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
                                                text: "当前选框尺寸 / 格"
                                            }
                                            Repeater {
                                                model: ["宽 X", "高 Y", "深 Z"]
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
                                            text: "选择范围"
                                            Layout.topMargin: 0
                                        }
                                        ToolAction {
                                            objectName: "builderFaceSelect"
                                            visible: root.activeTool === "select"
                                            text: "选面"
                                            checkable: true
                                            checked: builder.tool === "face"
                                            onClicked: {
                                                builder.tool = "face";
                                                root.buildingViewport.forceActiveFocus();
                                            }
                                        }
                                        Label {
                                            text: "已选 " + (root.viewState.selection || []).length + " 个部件 / " + (root.viewState.selectedCells || 0) + " 个方块"
                                            color: Theme.muted
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                        }
                                        Label {
                                            text: "Shift 多选 · W 移动 · E 旋转 · R 缩放"
                                            color: Theme.secondary
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                        }
                                        SectionTitle {
                                            text: "选区编辑"
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                text: "推拉 / 格"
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
                                            text: "推拉选区 / 面"
                                            enabled: root.viewState.selectedCells > 0
                                            onClicked: builder.command("push")
                                        }
                                        ToolAction {
                                            text: "拆为独立部件"
                                            enabled: root.viewState.selectedCells > 0
                                            onClicked: builder.command("extract")
                                        }
                                        SectionTitle {
                                            text: "部件组合"
                                        }
                                        ToolAction {
                                            text: "复制选中内容"
                                            enabled: root.hasSelection
                                            onClicked: builder.command("copy")
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            ToolAction {
                                                text: "镜像 X"
                                                enabled: root.hasSelection
                                                onClicked: builder.command("mirror", {
                                                    axis: 0
                                                })
                                            }
                                            ToolAction {
                                                text: "镜像 Z"
                                                enabled: root.hasSelection
                                                onClicked: builder.command("mirror", {
                                                    axis: 2
                                                })
                                            }
                                        }
                                        ToolAction {
                                            text: "合并选中部件"
                                            enabled: (root.viewState.selection || []).length > 1
                                            onClicked: builder.command("merge")
                                        }
                                    }
                                    WorkbenchCheckBox {
                                        visible: root.activeTool === "block"
                                        text: "放置 / 敲除音效"
                                        checked: builder.options.sound
                                        onToggled: builder.setOption("sound", checked)
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: ["shape", "block", "box"].includes(root.activeTool)
                                        SectionTitle {
                                            text: (root.activeTool === "select" || root.activeTool === "box") ? "替换材质" : "绘制材质"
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
                                            text: "替换选中内容的材质"
                                            enabled: root.hasSelection
                                            onClicked: builder.command("material")
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "pivot"
                                        SectionTitle {
                                            text: "快速定位"
                                            Layout.topMargin: 0
                                        }
                                        Repeater {
                                            model: [
                                                {
                                                    id: "bottom",
                                                    name: "底部中心"
                                                },
                                                {
                                                    id: "center",
                                                    name: "整体中心"
                                                },
                                                {
                                                    id: "selection",
                                                    name: "选中部件中心"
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
                                        Label {
                                            Layout.topMargin: 8
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                            text: "按格拖动，Ctrl+S 保存。\nEsc 取消当前拖动。"
                                            color: Theme.muted
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "opening"
                                        ToolAction {
                                            objectName: "builderAddOpening"
                                            text: "＋ 添加开口"
                                            onClicked: {
                                                builder.command("opening");
                                                root.buildingViewport.forceActiveFocus();
                                            }
                                        }
                                        SectionTitle {
                                            text: "开口列表"
                                        }
                                        Label {
                                            visible: !(root.viewState.openings || []).length
                                            text: "尚未添加开口"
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
                                                    Accessible.name: "删除开口"
                                                    onClicked: builder.command("remove", {
                                                        id: modelData.id
                                                    })
                                                }
                                            }
                                        }
                                        SectionTitle {
                                            text: "定位与变换"
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                text: "旋转步进 / °"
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
                                            text: "复制所选开口"
                                            enabled: root.hasSelection
                                            onClicked: builder.command("copy")
                                        }
                                        ToolAction {
                                            text: "在视口指定内部"
                                            checkable: true
                                            checked: builder.tool === "inside"
                                            onClicked: {
                                                builder.tool = "inside";
                                                root.buildingViewport.forceActiveFocus();
                                            }
                                        }
                                        SectionTitle {
                                            text: "封闭状态"
                                        }
                                        Label {
                                            objectName: "builderClosure"
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                            color: root.viewState.analysis?.valid ? Theme.success : Theme.warning
                                            text: ({
                                                    pending: "待检查",
                                                    checking: "正在检查封闭状态…",
                                                    pass: "封闭检查通过",
                                                    fail: "封闭检查未通过"
                                                })[root.viewState.analysis?.status] || "待检查"
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                            text: (root.viewState.analysis?.diagnostics || []).join("\n")
                                            color: Theme.secondary
                                            visible: text.length > 0
                                        }
                                        ToolAction {
                                            text: root.viewState.analysis?.focus ? "定位问题位置" : "查看所选开口"
                                            enabled: root.viewState.analysis?.status === "fail"
                                            onClicked: root.buildingViewport.builderView("problem")
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "settings"
                                        SectionTitle {
                                            text: "结构类别"
                                            Layout.topMargin: 0
                                        }
                                        WorkbenchComboBox {
                                            Layout.fillWidth: true
                                            model: ["开放结构", "封闭结构"]
                                            currentIndex: root.viewState.category === "closed" ? 1 : 0
                                            onActivated: builder.command("settings", {
                                                category: currentIndex === 0 ? "open" : "closed"
                                            })
                                        }
                                        SectionTitle {
                                            text: "场景放置"
                                        }
                                        WorkbenchComboBox {
                                            Layout.fillWidth: true
                                            model: [
                                                {
                                                    id: "place",
                                                    name: "仅放实体块"
                                                },
                                                {
                                                    id: "carve",
                                                    name: "实体形状挖空"
                                                },
                                                {
                                                    id: "ignore",
                                                    name: "保留目标"
                                                },
                                                {
                                                    id: "cave",
                                                    name: "壳体与内部挖空"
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
                                            text: "地基处理"
                                        }
                                        WorkbenchComboBox {
                                            Layout.fillWidth: true
                                            model: ["刚性放置", "切填地形", "支撑地基"]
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
                                    hint: "移动 · W"
                                },
                                {
                                    glyph: "rotate",
                                    hint: "旋转 · E"
                                },
                                {
                                    glyph: "scale",
                                    hint: "缩放 · R"
                                }
                            ]
                            delegate: ViewportIconButton {
                                required property var modelData
                                required property int index
                                objectName: "builderTransform" + index
                                glyph: modelData.glyph
                                hint: root.activeTool === "block" && modelData.key === "replace" ? "右键只替换相交方块，不填空气；左键始终减去。" : modelData.hint
                                checkable: true
                                checked: root.buildingViewport.gizmoMode === index
                                onClicked: {
                                    if (builder.tool !== "pivot" && builder.tool !== "opening")
                                        builder.tool = "select";
                                    root.buildingViewport.gizmoMode = index;
                                    root.buildingViewport.forceActiveFocus();
                                }
                            }
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                        Label {
                            text: "剖切 Y"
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
                                    name: "前"
                                },
                                {
                                    id: "side",
                                    name: "侧"
                                },
                                {
                                    id: "top",
                                    name: "顶"
                                },
                                {
                                    id: "perspective",
                                    name: "透视"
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
                            hint: "方块网格"
                            checkable: true
                            checked: root.buildingViewport.blockGrid
                            onClicked: root.buildingViewport.blockGrid = !root.buildingViewport.blockGrid
                        }
                        ViewportIconButton {
                            objectName: "assetLighting"
                            glyph: "sun"
                            hint: "光照预览"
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
                            builder: root.builder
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
                                    if (b.rectangle) {
                                        c.strokeStyle = "#7bd9ec";
                                        c.strokeRect(...b.rectangle);
                                        continue;
                                    }
                                    if (b.handle) {
                                        c.globalAlpha = .9;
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
                                    if (b.mask) {
                                        c.beginPath();
                                        p.forEach((v, i) => {
                                            if (i)
                                                c.lineTo(v.x, v.y);
                                            else
                                                c.moveTo(v.x, v.y);
                                        });
                                        c.closePath();
                                        c.fillStyle = b.color;
                                        c.globalAlpha = .22;
                                        c.fill();
                                        c.globalAlpha = .6;
                                        c.strokeStyle = b.color;
                                        c.stroke();
                                        c.globalAlpha = 1;
                                        continue;
                                    }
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
                            text: "正在生成方块预览…"
                            color: Theme.secondary
                        }
                        Label {
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.margins: 8
                            text: (builder.tool === "block" ? "左键减去 / 右键添加 · 右键长按转向" : builder.tool === "box" ? "拖动添加立体选框 · Ctrl+D 清空" : "左键选择部件 · 右键转向 / Alt+左键环绕") + " · " + (root.viewState.blocks || 0) + " 方块"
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
                        text: "部件大纲"
                        font.bold: true
                        Layout.margins: 12
                    }
                    ListView {
                        id: partList
                        objectName: "builderPartList"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: 120
                        clip: true
                        model: root.viewState.parts || []
                        ScrollBar.vertical: ScrollBar {}
                        delegate: ItemDelegate {
                            id: partRow
                            required property var modelData
                            width: ListView.view.width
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
                            onClicked: {
                                // Selection rebuilds the model and can destroy this delegate.
                                const targetId = modelData.id;
                                const targetBuilder = root.builder;
                                const targetViewport = root.buildingViewport;
                                targetBuilder.tool = "select";
                                targetBuilder.selectFromUi(targetId);
                                targetViewport.forceActiveFocus();
                            }
                            ViewportIconButton {
                                objectName: "partVisible_" + partRow.modelData.id
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 30
                                height: 28
                                glyph: partRow.modelData.visible ? "eye" : "eyeOff"
                                hint: partRow.modelData.visible ? "隐藏部件" : "显示部件"
                                onClicked: builder.command("visible", {
                                    id: partRow.modelData.id,
                                    visible: !partRow.modelData.visible
                                })
                            }
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: Theme.border
                    }
                    ScrollView {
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
                            Label {
                                text: "详细信息"
                                font.bold: true
                            }
                            WorkbenchTextField {
                                Layout.fillWidth: true
                                visible: (root.viewState.selection || []).length === 1
                                text: root.selectedItem.name || ""
                                placeholderText: "所选部件 / 开口名称"
                                onEditingFinished: {
                                    if (text)
                                        builder.command("rename", {
                                            name: text
                                        });
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.secondary
                                text: root.selectedPart.id ? ((root.selectedPart.subtract ? "减去部件" : "实体部件") + " · " + root.selectedPart.blocks + " 方块") : "选择部件以查看详情"
                            }
                            RowLayout {
                                visible: root.selectedPart.shape === "pyramid" || root.selectedPart.shape === "polygon"
                                Layout.fillWidth: true
                                Label {
                                    text: root.selectedPart.shape === "pyramid" ? "底面棱数" : "多边形边数"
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
                            Label {
                                visible: root.selectedPart.shape === "pyramid" || root.selectedPart.shape === "polygon"
                                text: "改变边数会重建规则轮廓，可撤销。"
                                color: Theme.muted
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                            RowLayout {
                                visible: root.selectedPart.shape === "stairs"
                                Layout.fillWidth: true
                                Label {
                                    text: "台阶深度"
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
                                        name: "位移",
                                        min: -4096,
                                        max: 4096
                                    },
                                    {
                                        key: "rotation",
                                        name: "旋转 / 90°",
                                        min: -360,
                                        max: 360
                                    },
                                    {
                                        key: "scale",
                                        name: "缩放",
                                        min: 1,
                                        max: 16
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
                                                        builder.command("transform", data);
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
                            RowLayout {
                                visible: !!root.selectedPart.id
                                Layout.fillWidth: true
                                Label {
                                    text: "修改器"
                                    font.bold: true
                                    Layout.fillWidth: true
                                }
                                WorkbenchButton {
                                    objectName: "builderAddArrayModifier"
                                    text: "＋ 阵列"
                                    onClicked: builder.command("modifier", {
                                        id: root.selectedPart.id,
                                        operation: "add"
                                    })
                                }
                            }
                            Repeater {
                                model: root.selectedPart.modifiers || []
                                delegate: Frame {
                                    id: modifierCard
                                    required property var modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    function change(data) {
                                        data.id = root.selectedPart.id;
                                        data.modifierId = modelData.id;
                                        data.operation = data.operation || "update";
                                        builder.command("modifier", data);
                                    }
                                    ColumnLayout {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        spacing: 6
                                        RowLayout {
                                            Layout.fillWidth: true
                                            WorkbenchCheckBox {
                                                text: "阵列"
                                                checked: modifierCard.modelData.enabled
                                                onToggled: modifierCard.change({
                                                    enabled: checked
                                                })
                                                Layout.fillWidth: true
                                            }
                                            WorkbenchButton {
                                                Layout.preferredWidth: 30
                                                text: "↑"
                                                enabled: modifierCard.index > 0
                                                onClicked: modifierCard.change({
                                                    operation: "move",
                                                    direction: -1
                                                })
                                            }
                                            WorkbenchButton {
                                                Layout.preferredWidth: 30
                                                text: "×"
                                                onClicked: modifierCard.change({
                                                    operation: "remove"
                                                })
                                            }
                                        }
                                        RowLayout {
                                            Label {
                                                text: "数量"
                                                Layout.fillWidth: true
                                            }
                                            WorkbenchSpinBox {
                                                objectName: "builderArrayCount"
                                                Layout.preferredWidth: 100
                                                from: 2
                                                to: 128
                                                value: modifierCard.modelData.count
                                                onValueModified: modifierCard.change({
                                                    count: value
                                                })
                                            }
                                        }
                                        Repeater {
                                            model: [
                                                {
                                                    key: "relativeOffset",
                                                    flag: "relative",
                                                    name: "相对偏移 ×尺寸"
                                                },
                                                {
                                                    key: "constantOffset",
                                                    flag: "constant",
                                                    name: "固定偏移 / 格"
                                                }
                                            ]
                                            delegate: ColumnLayout {
                                                required property var modelData
                                                property var offsetInfo: modelData
                                                Layout.fillWidth: true
                                                WorkbenchCheckBox {
                                                    text: offsetInfo.name
                                                    checked: modifierCard.modelData[offsetInfo.flag]
                                                    onToggled: {
                                                        let d = {};
                                                        d[offsetInfo.flag] = checked;
                                                        modifierCard.change(d);
                                                    }
                                                }
                                                RowLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 4
                                                    Repeater {
                                                        model: 3
                                                        delegate: WorkbenchTextField {
                                                            required property int index
                                                            Layout.fillWidth: true
                                                            Layout.minimumWidth: 0
                                                            Layout.preferredWidth: 1
                                                            text: String(modifierCard.modelData[offsetInfo.key][index])
                                                            leftPadding: 18
                                                            Label {
                                                                text: ["X", "Y", "Z"][parent.index]
                                                                anchors.left: parent.left
                                                                anchors.leftMargin: 5
                                                                anchors.verticalCenter: parent.verticalCenter
                                                                color: ["#ef6666", "#76d789", "#70a9ff"][parent.index]
                                                                font.pixelSize: 10
                                                            }
                                                            validator: DoubleValidator {
                                                                bottom: -4096
                                                                top: 4096
                                                                decimals: 3
                                                                locale: "en_US"
                                                            }
                                                            onEditingFinished: {
                                                                let value = Number(text);
                                                                if (!isFinite(value))
                                                                    return;
                                                                let v = modifierCard.modelData[offsetInfo.key].slice();
                                                                v[index] = offsetInfo.flag === "constant" ? Math.round(value) : value;
                                                                let d = {};
                                                                d[offsetInfo.key] = v;
                                                                modifierCard.change(d);
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                        WorkbenchButton {
                                            objectName: "builderApplyArrayModifier"
                                            Layout.fillWidth: true
                                            text: "应用 · 烘焙到部件"
                                            onClicked: modifierCard.change({
                                                operation: "apply"
                                            })
                                        }
                                    }
                                }
                            }
                            Label {
                                visible: (root.selectedPart.modifiers || []).length > 0
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.muted
                                font.pixelSize: 11
                                text: "按顺序计算；相对偏移按部件尺寸换算并吸附到格。应用会烘焙本项及之前的修改器，可撤销。"
                            }
                            ToolAction {
                                text: "删除选中 · Delete"
                                enabled: (root.viewState.selection || []).length > 0
                                onClicked: builder.command("remove")
                            }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.muted
                                font.pixelSize: 11
                                text: "形状是独立部件；方块编辑与选区修改记录为撤销步骤。点击顶点、边或面后，拖动 XYZ 轴调整。部件变换围绕自身枢轴。选中部件按 P 编辑部件枢轴，取消选择后按 P 编辑资产枢轴。"
                            }
                        }
                    }
                }
            }
        }
    }
}
