import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme
Rectangle {
    id:hub;objectName:"projectHub";color:Theme.window
    signal newRequested()
    signal openRequested()
    signal projectRequested(string path)
    signal returnRequested()
    MouseArea {anchors.fill:parent;acceptedButtons:Qt.AllButtons}
    RowLayout {
        anchors.fill:parent;anchors.margins:48;spacing:40
        ColumnLayout {
            Layout.preferredWidth:280;Layout.maximumWidth:300;Layout.minimumWidth:260;Layout.fillHeight:true;spacing:18
            Label{text:"W";font.pixelSize:62;font.bold:true;color:Theme.accent}
            Label{text:"Worldbench";font.pixelSize:30;color:Theme.text}
            Label{text:"项目与资产工作空间";font.pixelSize:15;color:Theme.secondary}
            Item{Layout.preferredHeight:20}
            WorkbenchButton{objectName:"hubNewProject";text:"＋ 新建项目";Layout.fillWidth:true;implicitHeight:44;onClicked:hub.newRequested()}
            WorkbenchButton{objectName:"hubOpenProject";text:"打开已有项目…";Layout.fillWidth:true;implicitHeight:40;onClicked:hub.openRequested()}
            WorkbenchButton{text:"返回当前工程";visible:!!editor.projectPath;Layout.fillWidth:true;onClicked:hub.returnRequested()}
            Item{Layout.fillHeight:true}
            Label{text:"每个项目拥有独立 Content 目录。\n共享素材可复制到任意项目。";wrapMode:Text.WordWrap;Layout.fillWidth:true;color:Theme.muted;font.pixelSize:12}
        }
        Rectangle{Layout.preferredWidth:1;Layout.fillHeight:true;color:Theme.border}
        ColumnLayout {
            Layout.fillWidth:true;Layout.fillHeight:true;spacing:16
            RowLayout{Layout.fillWidth:true;Label{text:"最近项目";font.pixelSize:24;color:Theme.text}Item{Layout.fillWidth:true}Label{text:editor.recentProjects.length+" 个项目";color:Theme.muted}}
            ListView {
                objectName:"recentProjects";Layout.fillWidth:true;Layout.fillHeight:true;clip:true;spacing:8;model:editor.recentProjects
                ScrollBar.vertical:ScrollBar{}
                delegate:Rectangle {
                    required property var modelData;width:ListView.view.width;height:94;color:open.hovered?Theme.hover:Theme.panel;border.color:Theme.border;radius:6
                    RowLayout {anchors.fill:parent;anchors.margins:14;spacing:16
                        ColumnLayout {Layout.fillWidth:true;spacing:6
                            Label{text:modelData.name;font.pixelSize:16;color:Theme.text}
                            Label{text:modelData.path;elide:Text.ElideMiddle;Layout.fillWidth:true;color:Theme.secondary;font.pixelSize:12}
                            Label{text:modelData.exists?"最近打开 · "+modelData.opened:"路径不存在 · 可通过“打开已有项目”重新定位";color:modelData.exists?Theme.muted:Theme.accent;font.pixelSize:11}
                        }
                        WorkbenchButton{id:open;text:"打开";enabled:modelData.exists;onClicked:{hub.projectRequested(modelData.path)}}
                        WorkbenchButton{text:"移出列表";flat:true;onClicked:editor.forgetRecentProject(modelData.path)}
                    }
                }
                Label{anchors.centerIn:parent;visible:parent.count===0;text:"从创建第一个项目开始";color:Theme.secondary}
            }
        }
    }
}
