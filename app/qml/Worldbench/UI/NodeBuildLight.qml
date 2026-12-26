import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

Rectangle {
    id: light
    property string buildState: "pending"
    property bool tipsEnabled: true
    readonly property string description: buildState === "built" ? qsTr("已构建")
        : buildState === "error" ? qsTr("无法构建，请检查节点和连线") : qsTr("未构建")
    implicitWidth: 11
    implicitHeight: implicitWidth
    radius: width / 2
    color: buildState === "built" ? "#59d58b" : buildState === "error" ? "#ff6969" : "#ffcc4d"
    border.color: Theme.field
    Accessible.name: description
    ToolTip.text: description
    ToolTip.delay: Theme.helpDelay
    ToolTip.visible: tipsEnabled && visible && lightHover.hovered
    HoverHandler { id: lightHover; margin: 2 }
}
