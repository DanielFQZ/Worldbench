import QtQuick
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: root
    property var sources: []
    signal importRequested()
    signal reuseRequested(string graphId, string nodeId)
    spacing: Theme.rowGap
    WorkbenchComboBox {
        objectName: "paletteSources"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        visible: root.sources.length > 0
        model: [qsTr("从工程复用调色板")].concat(root.sources.map(s => s.name))
        currentIndex: 0
        onActivated: i => {
            const source = root.sources[i-1]
            currentIndex = 0
            if (source) root.reuseRequested(source.graphId,source.nodeId)
        }
    }
    WorkbenchButton {
        objectName: "importWpPalette"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        text: qsTr("导入 WP 色表…")
        onClicked: root.importRequested()
    }
}
