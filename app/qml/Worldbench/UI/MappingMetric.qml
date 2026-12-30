import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import "Theme.js" as Theme

ColumnLayout {
    id: root
    property int metric: 0
    signal edited(int metric)
    spacing: Theme.rowGap
    Label { Layout.fillWidth: true; text: qsTr("选色方式"); color: Theme.secondary }
    WorkbenchComboBox {
        objectName: "mappingMetric"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        model: [qsTr("感知色差 · OKLab"),qsTr("RGB 距离"),qsTr("按资源配色")]
        currentIndex: root.metric
        onActivated: i => root.edited(i)
    }
    Label {
        objectName: "mappingResourceHint"
        visible: root.metric === 2
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        color: Theme.secondary
        text: qsTr("按当前资源的顶面色和混合权重选块。手填色已保留，切回原方式即可使用。")
    }
}
