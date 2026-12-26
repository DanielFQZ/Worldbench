import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: panel
    required property var frameModel
    readonly property var entry: frameModel.active
    readonly property string frameId: entry?.id || ""
    visible: !!entry
    spacing: Theme.rowGap
    function submit() {
        if(!frameId)return
        const name=titleEdit.text.trim() || qsTr("节点组")
        panel.frameModel.patch(frameId,{title:name,text:notes.text.slice(0,2048)})
        loadText()
    }
    function loadText() {
        titleEdit.text=entry?.title || ""
        notes.text=entry?.text || ""
    }
    onEntryChanged:loadText()
    Component.onCompleted:loadText()
    Label {text:qsTr("标题");color:Theme.secondary}
    WorkbenchTextField {
        id:titleEdit
        objectName:"frameTitle"
        Layout.fillWidth:true
        maximumLength:96
        onAccepted:panel.submit()
        onEditingFinished:if(panel.entry && text!==panel.entry.title)panel.submit()
        Keys.onEscapePressed:{panel.loadText();panel.frameModel.board.forceActiveFocus()}
    }
    Label {text:qsTr("说明");color:Theme.secondary}
    WorkbenchTextArea {
        id:notes
        objectName:"frameNotes"
        placeholderText:qsTr("输入分组说明…")
        Layout.fillWidth:true;Layout.minimumWidth:0
        Layout.minimumHeight:94
        onTextChanged:if(length>2048)remove(2048,length)
        onEditingFinished:if(panel.entry && text!==panel.entry.text)panel.submit()
        Keys.onEscapePressed:{panel.loadText();panel.frameModel.board.forceActiveFocus()}
    }
    RowLayout {
        spacing:Theme.rowGap
        Layout.fillWidth:true
        Repeater {
            model:panel.frameModel.palette
            WorkbenchButton {
                id:swatch
                required property int index
                required property string modelData
                objectName:"frameColor"+index
                Layout.fillWidth:true
                Layout.minimumWidth:20
                padding:0;leftPadding:0;rightPadding:0
                checked:panel.entry?.color===index
                Accessible.name:qsTr("分组颜色 %1").arg(index+1)
                contentItem: Rectangle {
                    color:swatch.modelData
                    radius:Theme.radius
                    border.width:swatch.checked ? 2 : 0
                    border.color:Theme.text
                    opacity:swatch.checked || swatch.hovered ? 1 : .68
                }
                onClicked:panel.frameModel.patch(panel.frameId,{color:index})
            }
        }
    }
    Label {
        Layout.fillWidth:true
        text:qsTr("拖入节点以加入分组，拖出即可移除。拖动标题移动整组，拖动右下角调整大小。")
        color:Theme.secondary;wrapMode:Text.Wrap
    }
    WorkbenchButton {
        objectName:"frameSelectMembers"
        Layout.fillWidth:true
        text:qsTr("选中组内节点")
        enabled:!!panel.entry?.members.some(id=>!!panel.frameModel.board.table[id])
        onClicked:{
            const board=panel.frameModel.board
            board.choose(panel.entry.members.filter(id=>!!board.table[id]))
            board.forceActiveFocus()
        }
    }
    WorkbenchButton {
        objectName:"frameRemove"
        Layout.fillWidth:true
        text:qsTr("解散分组")
        onClicked:panel.frameModel.remove()
    }
}
