import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme
Rectangle {
    id:hub;objectName:"projectHub";color:Theme.window
    readonly property bool compact: width < 1000
    onVisibleChanged: if (!visible) operation.close()
    signal newRequested()
    signal openRequested()
    signal minecraftRequested()
    signal projectRequested(string path)
    signal returnRequested()
    signal updatesRequested()
    MouseArea {anchors.fill:parent;acceptedButtons:Qt.AllButtons}
    RowLayout {
        anchors.fill:parent;anchors.margins:hub.compact ? 12 : 48;spacing:hub.compact ? 12 : 40
        ColumnLayout {
            Layout.preferredWidth:hub.compact ? 184 : 280
            Layout.maximumWidth:hub.compact ? 184 : 300
            Layout.minimumWidth:hub.compact ? 168 : 260
            Layout.fillHeight:true;spacing:hub.height < 550 ? 6 : 18
            Image { visible: hub.height > 520; source: "qrc:/worldbench.png"; Layout.preferredWidth: 84; Layout.preferredHeight: 84; mipmap: true }
            Label { text: "Worldbench"; font.pixelSize: hub.compact ? 22 : 30; font.weight: Font.DemiBold; color: Theme.text }
            Label { Layout.fillWidth: true; wrapMode: Text.Wrap; text: qsTr("项目与资产工作空间    ") + Qt.application.version; font.pixelSize: 13; color: Theme.secondary }
            Item{visible:hub.height>600; Layout.preferredHeight:20}
            WorkbenchButton{objectName:"hubNewProject";text:qsTr("＋ 新建项目");Layout.fillWidth:true;implicitHeight:44;onClicked:hub.newRequested()}
            WorkbenchButton{objectName:"hubOpenProject";text:qsTr("打开已有项目…");Layout.fillWidth:true;implicitHeight:40;onClicked:hub.openRequested()}
            WorkbenchButton{objectName:"hubImportMinecraft";text:qsTr("导入 Minecraft 存档…");Layout.fillWidth:true;implicitHeight:40;onClicked:hub.minecraftRequested()}
            WorkbenchButton{text:qsTr("返回当前工程");visible:!!editor.projectPath;Layout.fillWidth:true;onClicked:hub.returnRequested()}
            Item{Layout.fillHeight:true}
            WorkbenchButton { text: qsTr("检查更新…"); flat: true; enabled: !updater.downloading; onClicked: hub.updatesRequested() }
            Label{text:qsTr("每个项目拥有独立 Content 目录。\n共享素材可复制到任意项目。");wrapMode:Text.WordWrap;Layout.fillWidth:true;color:Theme.muted;font.pixelSize:12}
        }
        Rectangle{Layout.preferredWidth:1;Layout.fillHeight:true;color:Theme.border}
        ColumnLayout {
            Layout.fillWidth:true;Layout.fillHeight:true;spacing:16
            RowLayout{Layout.fillWidth:true;Label{text:qsTr("最近项目");font.pixelSize:hub.compact ? 18 : 24;color:Theme.text}Item{Layout.fillWidth:true}Label{text:recentList.count+qsTr(" 个项目");color:Theme.muted}}
            ListView {
                id:recentList;objectName:"recentProjects";Layout.fillWidth:true;Layout.fillHeight:true;clip:true;spacing:8;model:hub.visible ? editor.recentProjects : []
                ScrollBar.vertical: WorkbenchScrollBar {}
                delegate: Rectangle {
                    id: card
                    required property var modelData
                    readonly property string filePath: modelData.path
                    readonly property bool stacked: width < 424
                    objectName: "recentProjectCard"
                    width: ListView.view.width - 16
                    height: stacked ? 136 : 102
                    color: hover.hovered ? Theme.raised : Theme.panel
                    border.color: Theme.border
                    radius: 6
                    HoverHandler { id: hover }
                    Image {
                        id: cover
                        objectName: "projectCover"
                        visible: card.width >= 570
                        x: Theme.panelInset; y: 13
                        width: 122; height: 76
                        source: card.modelData.thumbnail || "qrc:/landscape.png"
                        asynchronous: true; cache: false; fillMode: Image.PreserveAspectCrop
                        clip: true; mipmap: true
                    }
                    ColumnLayout {
                        x: cover.visible ? cover.x + cover.width + 14 : Theme.panelInset
                        width: Math.max(0, (card.stacked ? card.width : tools.x) - x - Theme.panelInset)
                        y: card.stacked ? Theme.panelInset : Math.round((card.height - height) / 2)
                        spacing: Theme.rowGap
                        Label {
                            Layout.fillWidth: true; Layout.minimumWidth: 0
                            text: card.modelData.name; textFormat: Text.PlainText
                            elide: Text.ElideRight; font.pixelSize: 16; color: Theme.text
                        }
                        Label {
                            Layout.fillWidth: true; Layout.minimumWidth: 0
                            text: card.filePath; textFormat: Text.PlainText
                            elide: Text.ElideMiddle; font.pixelSize: 12; color: Theme.secondary
                            HoverHandler { id: pathHover }
                            ToolTip.visible: truncated && pathHover.hovered
                            ToolTip.delay: Theme.helpDelay; ToolTip.text: text
                        }
                        Label {
                            Layout.fillWidth: true; Layout.minimumWidth: 0
                            text: card.modelData.exists ? qsTr("最近打开 · ") + card.modelData.opened
                                                       : qsTr("路径不存在 · 可通过“打开已有项目”重新定位")
                            elide: Text.ElideRight
                            color: card.modelData.exists ? Theme.muted : Theme.accent; font.pixelSize: 11
                        }
                    }
                    RecentFileActions {
                        id: tools
                        x: card.width - width - Theme.panelInset
                        y: card.stacked ? card.height - height - Theme.panelInset : (card.height - height) / 2
                        available: card.modelData.exists
                        editable: available && !!card.modelData.editable
                        onOpenRequested: hub.projectRequested(card.filePath)
                        onRevealRequested: editor.revealRecentProject(card.filePath)
                        onRenameRequested: operation.showFor(card.modelData, false)
                        onForgetRequested: editor.forgetRecentProject(card.filePath)
                        onTrashRequested: operation.showFor(card.modelData, true)
                    }
                }
                Label{anchors.centerIn:parent;visible:parent.count===0;text:qsTr("从创建第一个项目开始");color:Theme.secondary}
            }
        }
    }

    Popup {
        id: operation
        objectName: "recentOperation"
        anchors.centerIn: parent
        width: Math.min(500, hub.width - 32)
        padding: 18
        modal: true; focus: true
        closePolicy: Popup.CloseOnEscape
        property bool deleting: false
        property string filePath
        property string originalName
        property string targetPath
        property bool managed
        function showFor(row, remove) {
            filePath = row.path
            originalName = row.name
            targetPath = row.trashPath
            managed = row.managed
            deleting = remove
            newName.text = originalName
            open()
        }
        function submit() {
            if (!visible || !confirm.enabled) return
            const ok = deleting ? editor.trashRecentProject(filePath, targetPath)
                                : editor.renameRecentProject(filePath, newName.text)
            if (ok) close()
        }
        onOpened: {
            if (deleting) cancel.forceActiveFocus()
            else { newName.forceActiveFocus(); newName.selectAll() }
        }
        background: Rectangle { color: Theme.panel; radius: 6; border.color: Theme.border }
        contentItem: ColumnLayout {
            spacing: Theme.panelGap
            Label {
                Layout.fillWidth: true
                text: operation.deleting ? qsTr("删除工程") : qsTr("重命名工程")
                color: operation.deleting ? Theme.warning : Theme.text
                font.pixelSize: Theme.headingSize; font.weight: Font.DemiBold
            }
            Label {
                Layout.fillWidth: true
                visible: operation.deleting
                wrapMode: Text.Wrap; color: Theme.text
                text: operation.managed ? qsTr("整个工程文件夹将移入回收站，包括场景、素材和保存记录。")
                                        : qsTr("仅将这个工程文件移入回收站，同目录的其他文件会保留。")
            }
            Label {
                objectName: "recentTarget"
                Layout.fillWidth: true
                text: operation.deleting ? operation.targetPath : operation.filePath
                textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere
                maximumLineCount: 5; elide: Text.ElideMiddle
                color: Theme.secondary; font.pixelSize: Theme.smallFontSize
            }
            WorkbenchTextField {
                id: newName
                objectName: "recentNewName"
                Layout.fillWidth: true; Layout.minimumWidth: 0; clip: true; visible: !operation.deleting
                placeholderText: qsTr("工程名称")
                onAccepted: if (!operation.deleting) operation.submit()
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                WorkbenchIconButton {
                    id: cancel; objectName: "recentCancel"
                    glyph: "dismiss"; hint: qsTr("取消")
                    focusPolicy: Qt.StrongFocus
                    onClicked: operation.close()
                }
                WorkbenchIconButton {
                    id: confirm; objectName: "recentConfirm"
                    glyph: operation.deleting ? "trash" : "check"
                    hint: operation.deleting ? qsTr("确认移入回收站") : qsTr("确认重命名")
                    enabled: operation.deleting ? !!operation.targetPath
                                                : !!newName.text.trim() && newName.text !== operation.originalName
                    warning: operation.deleting; primary: !operation.deleting
                    flat: false; focusPolicy: Qt.StrongFocus
                    onClicked: operation.submit()
                }
            }
        }
    }
}
