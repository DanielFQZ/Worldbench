import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: bar
    property string status: "synced"
    property string sourceName
    property bool canPublish: true
    property bool canEditSource: true
    property bool inEditor: false
    signal requested(string operation)
    spacing: 3
    readonly property string caption: ({
        synced:qsTr("已同步"), local:qsTr("本地修改"), source_changed:qsTr("源有更新"),
        conflict:qsTr("冲突 · 两边均有修改"), legacy:qsTr("旧实例 · 尚未核对"),
        missing:qsTr("未找到源资产"),source:qsTr("正在编辑源资产")
    })[status] || ""
    Label {
        Layout.fillWidth: true
        text: bar.caption + (bar.sourceName ? " · " + bar.sourceName : "")
        color: bar.status==="conflict" ? Theme.invalid : bar.status==="synced" ? Theme.accent : Theme.warning
        elide: Text.ElideRight
        font.pixelSize: 12
    }
    RowLayout {
        visible: bar.status!=="source"
        spacing: 4
        WorkbenchIconButton {
            objectName:"editPlacedTerrain"
            glyph:"terrain"; hint:qsTr("编辑当前实例")
            visible:!bar.inEditor
            onClicked:bar.requested("edit_instance")
        }
        WorkbenchIconButton {
            objectName:"editSourceTerrain"
            glyph:"graph";hint:qsTr("编辑源资产")
            enabled:bar.canEditSource && bar.status!=="missing"
            onClicked:bar.requested("edit_source")
        }
        WorkbenchIconButton {
            objectName:"publishTerrain"
            glyph:"save";hint:qsTr("应用到源资产")
            enabled:bar.canPublish && bar.canEditSource && !["source_changed","conflict","missing"].includes(bar.status)
            onClicked:bar.requested("apply")
        }
        WorkbenchIconButton {
            objectName:"saveTerrainAs"
            glyph:"copy";hint:qsTr("另存为新资产")
            enabled:bar.canPublish
            onClicked:bar.requested("save_as")
        }
        WorkbenchIconButton {
            objectName:"restoreTerrain"
            glyph:"undo";hint:qsTr("还原为源资产")
            enabled:bar.status!=="missing"
            onClicked:bar.requested("restore")
        }
    }
}
