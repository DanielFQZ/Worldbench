import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: bar
    property int count: 0
    property int mapped: 0
    property var sources: []
    property bool loading: false
    readonly property bool collectOpen: addMenu.visible
    property bool busy: false
    property bool available: true
    property string message: ""
    property alias filterMode: filter.currentIndex
    property alias arrangement: sort.currentIndex
    signal refreshSources()
    signal requested(string action,string sourceId)
    signal cancelRequested()
    readonly property bool stacked: width<850
    spacing: Theme.rowGap
    function closeMenus() { addMenu.close(); autoMenu.close() }
    component ActionButton: WorkbenchButton {
        id: button
        property string glyph
        Layout.minimumWidth: 0
        contentItem: RowLayout {
            spacing: Theme.rowGap
            WorkbenchGlyph { kind:button.glyph;ink:button.enabled ? Theme.text : Theme.disabled }
            Label {
                Layout.fillWidth: true;Layout.minimumWidth: 0
                text: button.text;elide: Text.ElideRight
                color: button.enabled ? Theme.text : Theme.disabled
            }
            Label {text:"▾";color:Theme.secondary}
        }
    }
    GridLayout {
        Layout.fillWidth: true
        columns: bar.stacked ? 1 : 3
        rowSpacing: Theme.rowGap
        columnSpacing: Theme.panelGap
        RowLayout {
            Layout.fillWidth: bar.stacked
            enabled: bar.available && !bar.busy
            spacing: Theme.rowGap
            ActionButton {
                id: add
                objectName: "mappingCollect"
                text: qsTr("自动添加颜色")
                glyph: "mappingPlus"
                checked: addMenu.visible
                Layout.preferredWidth: Math.max(150,implicitWidth)
                Layout.fillWidth: bar.stacked
                onClicked: {bar.refreshSources();addMenu.popup(add,0,height+3)}
                WorkbenchMenu {
                    id: addMenu
                    objectName: "mappingCollectMenu"
                    implicitWidth: Math.min(300,Math.max(205,bar.width-20))
                    margins: 6
                    height: Math.min(implicitHeight,Math.max(100,(bar.Window.window?.height||480)-160))
                    ContextAction {
                        objectName: "mappingCollectScene"
                        glyph: "scene"
                        text: qsTr("整个场景")
                        onTriggered: bar.requested("collect","")
                    }
                    MenuSeparator { visible:bar.sources.length>0 || bar.loading;implicitHeight:7 }
                    ContextAction {
                        included:bar.sources.length>0 || bar.loading
                        text:bar.loading ? qsTr("正在查找颜色来源…") : qsTr("可引用颜色的资产")
                        enabled:false
                    }
                    Instantiator {
                        model: bar.sources
                        delegate: ContextAction {
                            required property var modelData
                            required property int index
                            objectName:"mappingSource_"+index
                            glyph:modelData.kind==="terrain" ? "terrain" : "material"
                            text:modelData.name
                            ToolTip.visible:hovered
                            ToolTip.delay:Theme.helpDelay
                            ToolTip.text:text+" · "+modelData.id
                            onTriggered:bar.requested("collect",modelData.id)
                        }
                        onObjectAdded:(index,obj)=>addMenu.insertItem(index+3,obj)
                        onObjectRemoved:(index,obj)=>addMenu.removeItem(obj)
                    }
                }
            }
            ActionButton {
                id: autoMap
                objectName:"mappingAuto"
                text:qsTr("自动映射")
                glyph:"mapping"
                checked:autoMenu.visible
                enabled:bar.count>0
                Layout.preferredWidth:Math.max(124,implicitWidth)
                Layout.fillWidth:bar.stacked
                onClicked:autoMenu.popup(autoMap,0,height+3)
                WorkbenchMenu {
                    id: autoMenu
                    objectName:"mappingAutoMenu"
                    implicitWidth:232
                    component AutoItem: ContextAction {
                        required property string actionId
                        required property string description
                        objectName:"mappingAuto_"+actionId
                        ToolTip.visible:hovered || activeFocus
                        ToolTip.delay:Theme.helpDelay
                        ToolTip.text:description
                        Accessible.description:description
                        onTriggered:bar.requested(actionId,"")
                    }
                    AutoItem {
                        actionId:"natural";glyph:"mappingTree"
                        text:qsTr("自然方块映射")
                        description:qsTr("只从自然方块中，选择与目标色最接近的方块。")
                    }
                    AutoItem {
                        actionId:"building";glyph:"mappingBuilding"
                        text:qsTr("建筑方块映射")
                        description:qsTr("在自然方块的基础上，加入木板、砖块等建筑用方块。")
                    }
                    AutoItem {
                        actionId:"closest";glyph:"partitionHide"
                        text:qsTr("绝对近似颜色映射")
                        description:qsTr("不限方块类别，只按颜色接近程度选择。")
                    }
                }
            }
        }
        Label {
            objectName:"mappingCounts"
            Layout.fillWidth:true;Layout.minimumWidth:0
            text:qsTr("%1 种颜色　·　已映射 %2　·　待映射 %3").arg(bar.count).arg(bar.mapped).arg(bar.count-bar.mapped)
            color:Theme.secondary
            wrapMode:Text.Wrap
        }
        RowLayout {
            Layout.fillWidth:bar.stacked
            spacing:Theme.rowGap
            Label {text:qsTr("排列方式");color:Theme.secondary;visible:bar.width>295}
            WorkbenchComboBox {
                id:sort
                objectName:"mappingSort"
                Layout.preferredWidth:120;Layout.minimumWidth:0;Layout.fillWidth:bar.stacked
                model:[qsTr("相近 RGB"),qsTr("原始顺序")]
            }
            WorkbenchComboBox {
                id:filter
                objectName:"mappingFilter"
                Layout.preferredWidth:114;Layout.minimumWidth:0;Layout.fillWidth:bar.stacked
                model:[qsTr("全部颜色"),qsTr("待映射"),qsTr("已映射")]
            }
        }
    }
    RowLayout {
        visible:bar.busy || !!bar.message
        Layout.fillWidth:true
        Label {
            text:bar.message || qsTr("正在处理颜色映射…")
            Layout.fillWidth:true;Layout.minimumWidth:0
            wrapMode:Text.Wrap
            maximumLineCount:3
            elide:Text.ElideRight
            color:Theme.secondary
        }
        WorkbenchButton {
            objectName:"mappingCancel"
            visible:bar.busy
            text:qsTr("取消")
            onClicked:bar.cancelRequested()
        }
    }
}
