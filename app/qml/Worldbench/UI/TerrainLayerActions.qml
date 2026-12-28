import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

RowLayout {
    id: row
    property bool removable: false
    property bool canRaise: false
    property bool canLower: false
    signal addRequested()
    signal moveRequested(int offset)
    signal removeRequested()
    spacing: 2
    WorkbenchButton {
        objectName: "layerAdd"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        leftPadding: 4; rightPadding: 4
        text: qsTr("＋ 图层")
        ToolTip.visible: hovered
        ToolTip.text: qsTr("在上方添加颜色图层")
        onClicked: row.addRequested()
    }
    WorkbenchIconButton {
        objectName: "layerRaise"
        glyph: "up"; hint: qsTr("上移图层")
        visible: row.removable
        enabled: row.canRaise
        onClicked: row.moveRequested(1)
    }
    WorkbenchIconButton {
        objectName: "layerLower"
        glyph: "down"; hint: qsTr("下移图层")
        visible: row.removable
        enabled: row.canLower
        onClicked: row.moveRequested(-1)
    }
    WorkbenchIconButton {
        objectName: "layerRemove"
        glyph: "trash"; hint: qsTr("删除此层并保留下层连接")
        visible: row.removable
        onClicked: row.removeRequested()
    }
}
