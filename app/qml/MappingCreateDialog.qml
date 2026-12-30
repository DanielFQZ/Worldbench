import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Files
import "Theme.js" as Theme

Dialog {
    id: dialog
    objectName: "mappingCreateDialog"
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(420, parent ? parent.width-16 : 420)
    modal: true
    focus: true
    title: request.script ? qsTr("导入为颜色映射") : request.graphId ? qsTr("保存并引用颜色映射") : qsTr("新建颜色映射")
    property var request: ({})
    signal created(string id)
    function start(options, label) {
        request=options
        field.text=label || qsTr("颜色映射")
        open()
    }
    function convert(folder) {
        request={folder:folder}
        scriptFile.currentFolder=editor.dialogFolder("wpPalette")
        scriptFile.open()
    }
    function submit() {
        if (!field.text.trim() || editor.commandBusy) return
        const previous=editor.colorMappings().map(a=>a.id)
        if (!editor.creationEdit("createMapping", Object.assign({},request,{name:field.text.trim()}))) return
        const added=editor.colorMappings().find(a=>!previous.includes(a.id))
        close()
        if (added) created(added.id)
    }
    onOpened: { field.forceActiveFocus(); field.selectAll() }
    contentItem: ColumnLayout {
        spacing: Theme.panelGap
        WorkbenchTextField {
            objectName: "mappingName"
            id: field
            maximumLength: 96
            Layout.fillWidth: true
            placeholderText: qsTr("颜色映射名称")
            onAccepted: dialog.submit()
        }
        Label {
            visible: !!dialog.request.script
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.secondary
            text: qsTr("把色表和方块保存到项目中。导入后可移走源文件。")
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            WorkbenchButton { text: qsTr("取消"); onClicked: dialog.reject() }
            WorkbenchButton {
                objectName: "mappingConfirm"
                primary: true
                enabled: !!field.text.trim() && !editor.commandBusy
                text: qsTr("新建")
                onClicked: dialog.submit()
            }
        }
    }
    Files.FileDialog {
        id: scriptFile
        title: qsTr("选择色表脚本")
        nameFilters: ["ColorToTerrain (*.js)"]
        onAccepted: {
            editor.rememberDialogFolder("wpPalette",selectedFile)
            worldFile.currentFolder=currentFolder
            worldFile.open()
        }
    }
    Files.FileDialog {
        id: worldFile
        title: qsTr("选择配套的 WorldPainter 工程")
        nameFilters: ["WorldPainter (*.world)"]
        onAccepted: dialog.start({folder:dialog.request.folder,script:scriptFile.selectedFile.toString(),world:selectedFile.toString()},
                                 qsTr("导入的颜色映射"))
    }
}
