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
    readonly property var builder: controller.structureEditor
    readonly property var viewState: builder.state
    signal placeRequested
    function activate() {
        if (visible && assetId)
            builder.open(assetId);
    }
    onAssetIdChanged: activate()
    onVisibleChanged: activate()
    Component.onCompleted: { activate(); panelExpanded = false }
    readonly property string activeTool: ["box", "face"].includes(builder.tool) ? "select" : builder.tool === "inside" ? "opening" : builder.tool
    readonly property var toolItems: [
        {
            id: "select",
            name: "选择 / 变换",
            icon: "cursor",
            hint: "选择部件或方块，进行变换与组合。"
        },
        {
            id: "shape",
            name: "拉出形状",
            icon: "cube",
            hint: "拖出底面，松开创建独立部件。"
        },
        {
            id: "block",
            name: "放置方块",
            icon: "blockAdd",
            hint: "沿表面点击或拖动；一次笔画为一个部件。"
        },
        {
            id: "erase",
            name: "敲除方块",
            icon: "blockRemove",
            hint: "沿表面点击或拖动；一次撤销恢复整笔。"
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
    readonly property bool hasSelection: (viewState.selection || []).length > 0 || (viewState.selectedCells || 0) > 0
    onActiveToolChanged: panelExpanded = true
    function tool(id) {
        const collapse = activeTool === id && panelExpanded;
        builder.tool = id;
        panelExpanded = !collapse;
        if (id === "pivot")
            preview.gizmoMode = 0;
        preview.forceActiveFocus();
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
                            hint: modelData.name + (modelData.key ? " · " + modelData.key : "")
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
                            preview.resetCamera();
                            preview.forceActiveFocus();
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
                                        visible: root.activeTool === "shape"
                                        SectionTitle {
                                            text: "形状设置"
                                            Layout.topMargin: 0
                                        }
                                        WorkbenchComboBox {
                                            Layout.fillWidth: true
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
                                                    name: "球 / 椭球"
                                                },
                                                {
                                                    id: "slope",
                                                    name: "斜坡"
                                                },
                                                {
                                                    id: "stairs",
                                                    name: "楼梯"
                                                }
                                            ]
                                            textRole: "name"
                                            valueRole: "id"
                                            currentIndex: Math.max(0, model.findIndex(t => t.id === builder.options.shape))
                                            onActivated: builder.setOption("shape", currentValue)
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                text: "高度 / 格"
                                                color: Theme.secondary
                                                Layout.fillWidth: true
                                            }
                                            WorkbenchSpinBox {
                                                objectName: "builderShapeHeight"
                                                Layout.preferredWidth: 128
                                                from: 1
                                                to: 384
                                                value: builder.options.height
                                                onValueModified: builder.setOption("height", value)
                                            }
                                        }
                                        WorkbenchCheckBox {
                                            text: "空心结构"
                                            checked: builder.options.hollow
                                            onToggled: builder.setOption("hollow", checked)
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            visible: builder.options.hollow
                                            Label {
                                                text: "壁厚 / 格"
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
                                        WorkbenchCheckBox {
                                            text: "减去已有方块"
                                            checked: builder.options.subtract
                                            onToggled: builder.setOption("subtract", checked)
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "select"
                                        SectionTitle {
                                            text: "选择范围"
                                            Layout.topMargin: 0
                                        }
                                        WorkbenchComboBox {
                                            Layout.fillWidth: true
                                            model: ["部件选择", "方块选择"]
                                            currentIndex: builder.options.selectionMode === "block" ? 1 : 0
                                            onActivated: builder.setOption("selectionMode", currentIndex === 0 ? "part" : "block")
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            ToolAction {
                                                objectName: "builderBoxSelect"
                                                text: "框选方块"
                                                checkable: true
                                                checked: builder.tool === "box"
                                                onClicked: {
                                                    builder.tool = "box";
                                                    preview.forceActiveFocus();
                                                }
                                            }
                                            ToolAction {
                                                objectName: "builderFaceSelect"
                                                text: "选面"
                                                checkable: true
                                                checked: builder.tool === "face"
                                                onClicked: {
                                                    builder.tool = "face";
                                                    preview.forceActiveFocus();
                                                }
                                            }
                                        }
                                        WorkbenchCheckBox {
                                            text: "框选穿透遮挡"
                                            checked: builder.options.through
                                            onToggled: builder.setOption("through", checked)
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
                                            text: "复制 · Ctrl+D"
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
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                text: "阵列数量"
                                                color: Theme.secondary
                                                Layout.fillWidth: true
                                            }
                                            WorkbenchSpinBox {
                                                Layout.preferredWidth: 128
                                                from: 2
                                                to: 128
                                                value: builder.options.count
                                                onValueModified: builder.setOption("count", value)
                                            }
                                        }
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                text: "X 间距 / 格"
                                                color: Theme.secondary
                                                Layout.fillWidth: true
                                            }
                                            WorkbenchSpinBox {
                                                Layout.preferredWidth: 128
                                                from: -512
                                                to: 512
                                                value: builder.options.spacing
                                                onValueModified: builder.setOption("spacing", value)
                                            }
                                        }
                                        ToolAction {
                                            text: "生成阵列"
                                            enabled: root.hasSelection
                                            onClicked: builder.command("array")
                                        }
                                        ToolAction {
                                            text: "合并选中部件"
                                            enabled: (root.viewState.selection || []).length > 1
                                            onClicked: builder.command("merge")
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: ["shape", "block", "select"].includes(root.activeTool)
                                        SectionTitle {
                                            text: root.activeTool === "select" ? "替换材质" : "绘制材质"
                                        }
                                        Label {
                                            text: "方块 ID / 状态"
                                            color: Theme.secondary
                                        }
                                        WorkbenchTextField {
                                            objectName: "builderMaterial"
                                            Layout.fillWidth: true
                                            text: builder.options.state
                                            placeholderText: "minecraft:stone"
                                            onEditingFinished: builder.setOption("state", text)
                                        }
                                        ToolAction {
                                            text: "使用当前材质"
                                            onClicked: builder.setOption("state", controller.structureMaterial)
                                        }
                                        ToolAction {
                                            visible: root.activeTool === "select"
                                            text: "替换选中内容的材质"
                                            enabled: root.hasSelection
                                            onClicked: builder.command("material")
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 8
                                        visible: root.activeTool === "erase"
                                        SectionTitle {
                                            text: "操作提示"
                                            Layout.topMargin: 0
                                        }
                                        Label {
                                            text: "左键敲除命中的方块。\n拖动可连续敲除。\n\nCtrl+Z 撤销整笔\nEsc 取消本次笔画"
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                            color: Theme.secondary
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
                                                preview.forceActiveFocus();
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
                                                        preview.forceActiveFocus();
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
                                                preview.forceActiveFocus();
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
                                            onClicked: preview.builderView("problem")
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
                                hint: modelData.hint
                                checkable: true
                                checked: preview.gizmoMode === index
                                onClicked: {
                                    if (builder.tool !== "pivot" && builder.tool !== "opening")
                                        builder.tool = "select";
                                    preview.gizmoMode = index;
                                    preview.forceActiveFocus();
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
                                onClicked: preview.builderView(modelData.id)
                            }
                        }
                        ViewportIconButton {
                            glyph: "grid"
                            hint: "方块网格"
                            checkable: true
                            checked: preview.blockGrid
                            onClicked: preview.blockGrid = !preview.blockGrid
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
                            property var boxes: preview.builderOverlay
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
                                    let p = b.points;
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
                                    c.lineWidth = 1.5;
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
                                        c.stroke();
                                    }
                                }
                            }
                        }
                        GizmoOverlay {
                            anchors.fill: parent
                            viewport: preview
                        }
                        Label {
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.margins: 8
                            text: "右键转向 / Alt+左键环绕 · 每次拖动一次撤销 · " + (root.viewState.blocks || 0) + " 方块"
                            color: Theme.secondary
                            font.pixelSize: 11
                        }
                    }
                }
                ScrollView {
                    id: right
                    SplitView.preferredWidth: 250
                    SplitView.minimumWidth: 200
                    contentWidth: availableWidth
                    clip: true
                    ColumnLayout {
                        width: right.availableWidth
                        spacing: 4
                        Label {
                            text: "部件大纲"
                            font.bold: true
                            Layout.margins: 8
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            text: "下方部件覆盖上方部件；减去部件只影响其上方内容。"
                            color: Theme.secondary
                            Layout.margins: 8
                        }
                        Repeater {
                            model: root.viewState.parts || []
                            delegate: RowLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                WorkbenchCheckBox {
                                    objectName: "partVisible_" + modelData.id
                                    checked: modelData.visible
                                    onToggled: builder.command("visible", {
                                        id: modelData.id,
                                        visible: checked
                                    })
                                }
                                WorkbenchButton {
                                    Layout.fillWidth: true
                                    text: (modelData.subtract ? "− " : "") + modelData.name
                                    checkable: true
                                    checked: modelData.selected
                                    onClicked: {
                                        builder.tool = "select";
                                        builder.selectFromUi(modelData.id);
                                        preview.forceActiveFocus();
                                    }
                                }
                            }
                        }
                        WorkbenchTextField {
                            Layout.fillWidth: true
                            visible: (root.viewState.selection || []).length === 1
                            placeholderText: "所选部件 / 开口名称"
                            onEditingFinished: {
                                if (text)
                                    builder.command("rename", {
                                        name: text
                                    });
                            }
                        }
                        WorkbenchButton {
                            text: "删除选中 · Delete"
                            enabled: (root.viewState.selection || []).length > 0
                            onClicked: builder.command("remove")
                        }
                    }
                }
            }
        }
    }
}
