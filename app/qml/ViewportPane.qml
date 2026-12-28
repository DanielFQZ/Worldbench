import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Worldbench 1.0
import "Theme.js" as Theme

Rectangle {
    id:root
    anchors.fill: parent
    color: Theme.window
    property var controller: editor
    property Item mapToolPanel
    readonly property alias sceneView: viewport
    function focusViewport(){viewport.forceActiveFocus()}
    ColumnLayout {
        anchors.fill:parent;spacing:1
        Rectangle {
            Layout.fillWidth:true;Layout.preferredHeight:34;color:Theme.panel
            Flickable {
                id:viewportTools
                anchors.fill:parent;anchors.leftMargin:12;anchors.rightMargin:8
                clip:true
                contentWidth:Math.max(width, toolRow.implicitWidth)
                contentHeight:height
                boundsBehavior:Flickable.StopAtBounds
                flickableDirection:Flickable.HorizontalFlick
                ScrollBar.horizontal: ScrollBar {height:4;policy:ScrollBar.AsNeeded}
                RowLayout {
                    id:toolRow
                    width:viewportTools.contentWidth;height:viewportTools.height;spacing:3
                    Label{text:qsTr("透视");color:Theme.text;font.pixelSize:12}
                    Rectangle{Layout.preferredWidth:1;Layout.preferredHeight:16;color:Theme.border;Layout.leftMargin:8;Layout.rightMargin:8}
                    Label{text:editor.layerDetails.width+" × "+editor.layerDetails.depth;color:Theme.muted;font.pixelSize:11;Layout.fillWidth:true;elide:Text.ElideRight}
                    Repeater {
                        model:[{glyph:"move",hint:qsTr("位移 · W")},{glyph:"rotate",hint:qsTr("旋转 · E")},{glyph:"scale",hint:qsTr("局部轴缩放 · R")}]
                        ViewportIconButton {required property var modelData;required property int index;objectName:"transformMode"+index;glyph:modelData.glyph;hint:modelData.hint;visible:editor.tool<7 && (editor.selectedNodes.length>1 ? index===0 && editor.groupMovable : (index===0 && ["terrain-foundation","scene-sea"].includes(editor.selectedNode))||editor.terrainDetails.valid||(editor.creationDetails.valid && !["roadNetworks","waterSystems"].includes(editor.creationDetails.kind) && (index===0 || !["waterNodes","roadNodes"].includes(editor.creationDetails.kind))));checkable:true;checked:viewport.gizmoMode===index;onClicked:{editor.tool=-1;viewport.gizmoMode=index;viewport.forceActiveFocus()}}
                    }
                    ViewportIconButton {objectName:"snapToggle";glyph:"magnet";hint:qsTr("变换吸附 · 位移4格 / 旋转15° / 缩放10%（Ctrl临时开启）");checkable:true;checked:viewport.snapEnabled;onClicked:{viewport.snapEnabled=!viewport.snapEnabled;viewport.forceActiveFocus()}}
                    Rectangle{Layout.preferredWidth:1;Layout.preferredHeight:16;color:Theme.border;Layout.margins:5}
                    ViewportIconButton {objectName:"instanceIconsToggle";glyph:"eye";hint:qsTr("显示 / 隐藏全部实例图标与名称");checkable:true;checked:viewport.showInstanceIcons;onClicked:viewport.showInstanceIcons=!viewport.showInstanceIcons}
                    ViewportIconButton {
                        id:iconFilterButton
                        objectName:"instanceIconsFilter"
                        implicitWidth:20
                        hint:qsTr("实例图标与线框设置")
                        checked:iconFilter.visible
                        contentItem:Text {
                            text:"▾";font.pixelSize:16;color:Theme.text
                            horizontalAlignment:Text.AlignHCenter;verticalAlignment:Text.AlignVCenter
                        }
                        onClicked:iconFilter.visible?iconFilter.close():iconFilter.open()
                        Popup {
                            id:iconFilter
                            objectName:"instanceIconsMenu"
                            x:Math.max(-iconFilterButton.mapToItem(root,0,0).x,iconFilterButton.width-width)
                            y:iconFilterButton.height+3
                            padding:10
                            width:Math.min(306,root.width)
                            height:Math.min(root.height-38,options.implicitHeight+2*padding)
                            closePolicy:Popup.CloseOnEscape|Popup.CloseOnPressOutsideParent
                            background:MenuSurface {}
                            onClosed:viewport.forceActiveFocus()
                            contentItem:ScrollView {
                                id:optionScroller
                                clip:true
                                contentHeight:options.implicitHeight
                                contentWidth:availableWidth
                                ScrollBar.horizontal.policy:ScrollBar.AlwaysOff
                                Column {
                                    id:options
                                    width:optionScroller.availableWidth-10
                                    spacing:2
                                    Label {text:qsTr("实例显示");font.bold:true;leftPadding:4;bottomPadding:4}
                                    MenuCheckBox {
                                        objectName:"instanceBoundsToggle"
                                        width:options.width
                                        text:qsTr("实例线框")
                                        hint:qsTr("隐藏实例图标后，仍可单独显示线框。")
                                        checked:viewport.showInstanceBounds
                                        onClicked:viewport.showInstanceBounds=checked
                                    }
                                    Repeater {
                                        model:[
                                            [VoxelViewport.CompactIcons,qsTr("随距离缩小密集道路和河道节点")],
                                            [VoxelViewport.SelectedIconsOnly,qsTr("只显示选中项")],
                                            [VoxelViewport.TerrainIcons,qsTr("地形实例")],
                                            [VoxelViewport.VolumeIcons,qsTr("PCG 范围")],
                                            [VoxelViewport.StructureIcons,qsTr("结构实例")],
                                            [VoxelViewport.RoadIcons,qsTr("道路节点")],
                                            [VoxelViewport.WaterIcons,qsTr("河流与湖泊")],
                                            [VoxelViewport.LavaIcons,qsTr("岩浆")],
                                            [VoxelViewport.SeaExclusionIcons,qsTr("排除海水")],
                                            [VoxelViewport.PortIcons,qsTr("连接端口（＋）")],
                                            [VoxelViewport.NetworkLinks,qsTr("道路与水体连线")]
                                        ]
                                        delegate:MenuCheckBox {
                                            required property var modelData
                                            required property int index
                                            objectName:"instanceIconOption"+modelData[0]
                                            width:options.width
                                            separatorBefore:index===0||index===2||index===9
                                            text:modelData[1]
                                            checked:!!(viewport.instanceIconOptions & modelData[0])
                                            onClicked:viewport.instanceIconOptions^=modelData[0]
                                        }
                                    }
                                    Label {
                                        width:parent.width;wrapMode:Text.Wrap
                                        text:qsTr("水体标记在水体工具中显示。密集区域的小标记可点选，选中后显示连接端口。")
                                        font.pixelSize:11;color:Theme.muted;leftPadding:4;bottomPadding:6
                                    }
                                    WorkbenchButton {
                                        objectName:"restoreInstanceIcons"
                                        width:parent.width;text:qsTr("恢复默认")
                                        onClicked:{
                                            viewport.instanceIconOptions=VoxelViewport.DefaultIcons
                                            viewport.showInstanceIcons=true
                                            viewport.showInstanceBounds=true
                                        }
                                    }
                                }
                            }
                        }
                    }
                    ViewportIconButton {objectName:"blockGridToggle";glyph:"grid";hint:qsTr("显示 / 隐藏方块网格线");checkable:true;checked:viewport.blockGrid;onClicked:viewport.blockGrid=!viewport.blockGrid}
                    ViewportIconButton {
                        objectName:"transparentWaterToggle"
                        glyph:"transparentWater"
                        hint:qsTr("透明水体 · 查看水底，仅影响视口预览")
                        checkable:true
                        checked:viewport.transparentWater
                        onClicked:{viewport.transparentWater=!viewport.transparentWater;viewport.forceActiveFocus()}
                    }
                    ViewportIconButton {objectName:"environmentToggle";glyph:"sun";hint:qsTr("环境光照预览 · 参数见环境组件");checkable:true;checked:editor.environmentDetails.enabled;onClicked:editor.setEnvironment({enabled:!editor.environmentDetails.enabled})}
                    ViewportIconButton {objectName:"frameWorld";glyph:"map";hint:qsTr("显示全图 · 双击远处地表进入精确编辑");onClicked:{if(editor.tool>=7)viewport.framePartitions();else viewport.frameWorld();viewport.forceActiveFocus()}}
                    ViewportIconButton {glyph:"focus";hint:qsTr("聚焦 · F");onClicked:{viewport.focusTarget();viewport.forceActiveFocus()}}
                    ViewportIconButton {glyph:"reset";hint:qsTr("重置视角");onClicked:{viewport.resetCamera();viewport.forceActiveFocus()}}
                    ViewportIconButton {objectName:"viewportStatsToggle";glyph:"stats";hint:qsTr("显示 / 隐藏渲染统计");checkable:true;checked:diagnostics.visible;onClicked:diagnostics.visible=!diagnostics.visible}
                }
            }
        }
        Item {
            Layout.fillWidth:true;Layout.fillHeight:true
            VoxelViewport {id:viewport;objectName:"voxelViewport";anchors.fill:parent;editor:root.controller;focus:true}
            WorkbenchComboBox {
                objectName:"surfaceViewReturn"
                visible:editor.surfaceView!==0
                anchors.right:parent.right
                anchors.top:parent.top
                anchors.margins:Theme.panelInset
                width:Math.min(196,parent.width)
                z:50
                model:[qsTr("视口 · 实际场景"),qsTr("视口 · 连续底色"),qsTr("视口 · 方块映射")]
                currentIndex:editor.surfaceView
                onActivated: i => editor.surfaceView=i
            }
            Connections {
                target:editor
                function onChanged(){
                    if(viewport.gizmoMode!==0 && (editor.groupMovable || ["waterNodes","roadNodes"].includes(editor.creationDetails.kind) || ["terrain-foundation","scene-sea"].includes(editor.selectedNode)))viewport.gizmoMode=0
                }
            }
            CreationBoundsOverlay {anchors.fill:parent;viewport:viewport;visible:editor.tool<7}
            GizmoOverlay {anchors.fill:parent;viewport:viewport;visible:editor.tool<7}
            Loader {
                anchors.fill: parent
                active: root.visible && editor.tool===-1 && !editor.placementAsset &&
                        editor.selectedNodes.length===1 && editor.creationDetails.kind==="volumes"
                sourceComponent: VolumePolygon { view: viewport }
            }
            Loader {
                anchors.fill:parent
                active:editor.tool===7 && !!root.mapToolPanel && root.visible
                sourceComponent:MapPartitions {view:viewport;panel:root.mapToolPanel}
            }
            Loader {
                anchors.fill:parent
                active:editor.tool===8 && !!root.mapToolPanel && root.visible
                sourceComponent:MapMarkers {view:viewport;panel:root.mapToolPanel}
            }
            WorkbenchButton {
                objectName:"retryTerrainUpload";visible:viewport.uploadFailed
                anchors.top:parent.top;anchors.horizontalCenter:parent.horizontalCenter;anchors.topMargin:10
                text:qsTr("画面更新失败，已保留上一画面 · 重试上传")
                onClicked:viewport.retryTerrainUpload()
            }
            Rectangle {
                id:diagnostics;objectName:"viewportDiagnostics";visible:false
                anchors.bottom:parent.bottom;anchors.left:parent.left;anchors.right:parent.right
                height:96;color:"#e6202020"
                Column {
                    anchors.fill:parent;anchors.margins:10;spacing:4
                    Text {objectName:"terrainUpdateStatus";text:editor.terrainUpdateStatus;color:Theme.secondary;font.pixelSize:11;width:parent.width;elide:Text.ElideRight}
                    Text {text:viewport.hitText;color:Theme.text;font.pixelSize:11;width:parent.width;elide:Text.ElideRight}
                    Text {text:viewport.renderText;color:Theme.secondary;font.pixelSize:11;width:parent.width;elide:Text.ElideRight}
                    Text {text:viewport.cameraText+" · "+editor.meshUpdateSummary;color:Theme.muted;font.pixelSize:11;width:parent.width;elide:Text.ElideRight}
                }
            }
        }
    }
}
