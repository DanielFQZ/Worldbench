import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import "Theme.js" as Theme
import "Arithmetic.js" as Arithmetic

ColumnLayout {
    id: root
    property var parameters: ({})
    signal edited(string key, var value)
    spacing: Theme.rowGap
    Label { Layout.fillWidth: true; text: qsTr("选色方式"); color: Theme.secondary }
    WorkbenchComboBox {
        objectName: "mappingMetric"
        Layout.fillWidth: true
        model: [qsTr("感知色差 · OKLab"),qsTr("RGB 距离")]
        currentIndex: root.parameters.metric ?? 0
        onActivated: i => root.edited("metric",i)
    }
    WorkbenchCheckBox {
        Layout.fillWidth: true
        text: qsTr("仅自然方块")
        checked: root.parameters.naturalOnly ?? true
        onClicked: root.edited("naturalOnly",checked)
    }
    WorkbenchCheckBox {
        Layout.fillWidth: true
        text: qsTr("限制地貌与过程")
        checked: root.parameters.landformAware ?? false
        onClicked: root.edited("landformAware",checked)
    }
    Label { Layout.fillWidth: true; text: qsTr("缓坡平滑"); color: Theme.secondary }
    WorkbenchComboBox {
        Layout.fillWidth: true
        model: [qsTr("关闭平滑"),"3 × 3","5 × 5","7 × 7"]
        currentIndex: root.parameters.smoothRadius ?? 0
        onActivated: i => root.edited("smoothRadius",i)
    }
    Repeater {
        model: [
            {key:"wpStrength", title:qsTr("邻格占比"), start:.3, high:1, enabled:!!root.parameters.wpOrder && root.parameters.smoothRadius===1},
            {key:"preserveSlope", title:qsTr("保留原色坡角（度）"), start:32, high:90, enabled:!!root.parameters.smoothRadius},
            {key:"blend", title:qsTr("混合比例"), start:0, high:1, enabled:true},
            {key:"patchSize", title:qsTr("斑块大小（格）"), start:6, high:65536, enabled:true},
            {key:"seed", title:qsTr("随机种子"), start:37, high:100000, enabled:true}
        ]
        delegate: RowLayout {
            id: line
            required property var modelData
            Layout.fillWidth: true
            visible: modelData.enabled
            Label {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                wrapMode: Text.Wrap
                color: Theme.secondary
                text: line.modelData.title
            }
            WorkbenchSpinBox {
                objectName: "mapping_" + line.modelData.key
                Layout.preferredWidth: 125
                Layout.minimumWidth: 80
                Layout.maximumWidth: 134
                Layout.fillWidth: true
                compact: width < 100
                variableDrag: true
                readonly property int unit: line.modelData.key==="seed" ? 1 : 1000
                readonly property int original: Math.round((root.parameters[line.modelData.key] ?? line.modelData.start)*unit)
                from: line.modelData.key==="seed" ? -100000 : 0
                to: line.modelData.high*unit
                value: original
                stepSize: unit===1 ? 1 : line.modelData.high===1 ? 10 : 1000
                dragStep: stepSize
                textFromValue: n => String(n/unit)
                valueFromText: s => {
                    const num = Arithmetic.calculate(s)
                    return isFinite(num) ? Math.round(num*unit) : value
                }
                function apply(n) { if (n!==original) root.edited(line.modelData.key,n/unit) }
                onValueEdited: (n,preview) => { if (!preview) apply(n) }
                onScrubFinished: cancelled => { if (!cancelled) apply(value) }
            }
        }
    }
}
