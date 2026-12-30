pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: bar
    property var terrain: ({})
    property bool inEditor: false
    readonly property bool linked: !!terrain.tileGroup
    signal layoutRequested(int columns, int rows)
    signal editRequested()
    spacing: Theme.rowGap

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.rowGap
        Label {
            Layout.fillWidth: true
            text: bar.linked ? qsTr("同域分片 · 第 %1 / %2 片")
                .arg(1 + bar.terrain.tileRow * bar.terrain.tileColumns + bar.terrain.tileColumn)
                .arg(bar.terrain.tileRows * bar.terrain.tileColumns) : qsTr("同域分片")
            elide: Text.ElideRight
            color: bar.linked ? Theme.accent : Theme.secondary
        }
        HelpIcon {
            hint: qsTr("各片共用一张地形图。构建时先算整幅，再按范围分片，内部边缘不做羽化。\n仅适用于已构建、未旋转、水平缩放为 100% 且没有实例笔刷记录的地形。")
        }
    }
    RowLayout {
        visible: !bar.linked
        Layout.fillWidth: true
        spacing: Theme.rowGap
        WorkbenchComboBox {
            id: grid
            objectName: "terrainTileGrid"
            Layout.fillWidth: true
            Layout.minimumWidth: 60
            model: [qsTr("左右两片"), qsTr("前后两片"), qsTr("四片 · 2 × 2")]
        }
        WorkbenchButton {
            objectName: "terrainSplit"
            text: qsTr("分片")
            enabled: !bar.terrain.pending
            onClicked: bar.layoutRequested(grid.currentIndex === 1 ? 1 : 2, grid.currentIndex === 0 ? 1 : 2)
        }
    }
    Label {
        visible: bar.linked || !!bar.terrain.pending
        Layout.fillWidth: true
        color: Theme.secondary
        font.pixelSize: Theme.smallFontSize
        wrapMode: Text.Wrap
        text: bar.linked ? qsTr("整幅 %1 × %2 格。构建会更新所有分片。移动、缩放或雕刻实例前请先合并。")
            .arg(bar.terrain.domainWidth).arg(bar.terrain.domainDepth) : qsTr("先构建地形，再分片。")
    }
    RowLayout {
        visible: bar.linked
        Layout.fillWidth: true
        spacing: Theme.rowGap
        WorkbenchButton {
            visible: !bar.inEditor
            objectName: "terrainTileEdit"
            Layout.fillWidth: true
            text: qsTr("编辑共用图")
            onClicked: bar.editRequested()
        }
        WorkbenchButton {
            objectName: "terrainMerge"
            Layout.fillWidth: true
            text: qsTr("合并分片")
            onClicked: bar.layoutRequested(1, 1)
        }
    }
}
