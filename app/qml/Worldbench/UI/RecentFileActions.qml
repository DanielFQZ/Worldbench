import QtQuick
import "Theme.js" as Theme

Row {
    id: actions
    property bool available: true
    property bool editable: available
    property bool canReveal: available
    property string openHint: qsTr("打开工程")
    property string renameHint: qsTr("重命名工程")
    property string deleteHint: qsTr("删除工程…")
    signal openRequested()
    signal revealRequested()
    signal renameRequested()
    signal forgetRequested()
    signal trashRequested()
    spacing: Theme.rowGap

    WorkbenchIconButton {
        objectName: "recentOpen"
        glyph: "enter"; hint: actions.openHint
        primary: true; focusPolicy: Qt.StrongFocus
        enabled: actions.available
        onClicked: actions.openRequested()
    }
    WorkbenchIconButton {
        objectName: "recentReveal"
        glyph: "folder"; hint: qsTr("在资源管理器中打开")
        enabled: actions.canReveal; focusPolicy: Qt.StrongFocus
        onClicked: actions.revealRequested()
    }
    WorkbenchIconButton {
        objectName: "recentRename"
        glyph: "edit"; hint: actions.renameHint
        enabled: actions.editable; focusPolicy: Qt.StrongFocus
        onClicked: actions.renameRequested()
    }
    WorkbenchIconButton {
        objectName: "recentForget"
        glyph: "listRemove"; hint: qsTr("移出列表，保留磁盘文件")
        focusPolicy: Qt.StrongFocus
        onClicked: actions.forgetRequested()
    }
    Rectangle {
        anchors.verticalCenter: parent.verticalCenter
        width: 1; height: 16; color: Theme.border
    }
    WorkbenchIconButton {
        objectName: "recentTrash"
        glyph: "trash"; hint: actions.deleteHint
        enabled: actions.editable; focusPolicy: Qt.StrongFocus
        warning: true
        onClicked: actions.trashRequested()
    }
}
