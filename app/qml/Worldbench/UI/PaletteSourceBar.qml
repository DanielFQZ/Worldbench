import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: root
    property var sources: []
    property string mappingId: ""
    readonly property int activeIndex: sources.findIndex(s => s.id === mappingId)
    signal bindRequested(string id)
    signal saveRequested()
    signal editRequested(string id)
    spacing: Theme.rowGap

    WorkbenchComboBox {
        id: choice
        objectName: "paletteSources"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        model: [qsTr("内嵌色表")].concat(root.sources.map(s => s.name))
        currentIndex: root.activeIndex + 1
        displayText: root.mappingId && root.activeIndex < 0 ? qsTr("引用的颜色映射不可用") : currentText
        onActivated: i => {
            const id = root.sources[i-1]?.id || ""
            if (id !== root.mappingId) root.bindRequested(id)
            currentIndex = Qt.binding(() => root.activeIndex + 1)
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.rowGap
        WorkbenchButton {
            objectName: "mappingEdit"
            visible: root.activeIndex >= 0
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: qsTr("编辑资产")
            onClicked: root.editRequested(root.mappingId)
        }
        WorkbenchButton {
            objectName: "mappingCreate"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: root.mappingId ? qsTr("另存副本") : qsTr("保存为颜色映射…")
            onClicked: root.saveRequested()
        }
        WorkbenchIconButton {
            objectName: "mappingDetach"
            visible: !!root.mappingId
            focusPolicy: Qt.StrongFocus
            glyph: "unlink"
            hint: qsTr("解除引用，保留当前色表")
            onClicked: root.bindRequested("")
        }
    }
    Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        color: Theme.secondary
        text: root.activeIndex < 0 ? qsTr("可从项目资产库拖入颜色映射") :
              qsTr("当前场景有 %1 个节点引用这份资产").arg(root.sources[root.activeIndex].uses)
    }
}
