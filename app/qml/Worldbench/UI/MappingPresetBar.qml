import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: bar
    property var entries: []
    property string currentId
    property int viewMode: 0
    property bool allowSave: entries.some(item => item.id === currentId)
    signal saveRequested(string name)
    signal applyRequested(string graphId)
    signal viewRequested(int mode)
    spacing: Theme.rowGap
    WorkbenchComboBox {
        id: modeBox
        objectName: "mappingView"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        model: [qsTr("视口 · 实际场景"), qsTr("视口 · 连续底色"), qsTr("视口 · 方块映射")]
        currentIndex: bar.viewMode
        onActivated: i => bar.viewRequested(i)
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.rowGap
        WorkbenchComboBox {
            id: list
            objectName: "mappingList"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            model: bar.entries.map(item => item.name)
            displayText: currentIndex < 0 ? qsTr("项目中暂无颜色映射") : currentText
            enabled: count > 0
        }
        WorkbenchIconButton {
            objectName: "mappingApply"
            glyph: "applySelection"
            hint: qsTr("复制映射图并应用到当前范围")
            focusPolicy: Qt.StrongFocus
            enabled: list.currentIndex >= 0 && list.currentIndex < bar.entries.length
            onClicked: bar.applyRequested(bar.entries[list.currentIndex].id)
        }
    }
    RowLayout {
        visible: bar.allowSave
        Layout.fillWidth: true
        spacing: Theme.rowGap
        WorkbenchTextField {
            id: title
            objectName: "mappingTitle"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            maximumLength: 96
            placeholderText: qsTr("新映射预设名称")
            onAccepted: if (save.enabled) bar.saveRequested(text.trim())
        }
        WorkbenchIconButton {
            id: save
            objectName: "mappingSave"
            glyph: "save"
            hint: qsTr("另存为项目材质，可在资产库管理")
            focusPolicy: Qt.StrongFocus
            enabled: bar.allowSave && title.text.trim().length > 0
            onClicked: bar.saveRequested(title.text.trim())
        }
    }
}
