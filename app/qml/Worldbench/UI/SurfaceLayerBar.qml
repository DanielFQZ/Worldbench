import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme
import "Arithmetic.js" as Arithmetic

ColumnLayout {
    id: bar
    property var layerData: ({})
    property bool creating: false
    property bool allowTerrain: false
    property bool allowScene: true
    property bool quickOnly: false
    readonly property var scopes: ["polygon","scene","terrain"]
    readonly property var presets: ["direct","mixed","recolor","brick","gravel","pine","foundation"]
    property bool showPreview: false
    property string previewSource
    signal previewRequested(int mode)
    signal apply(string preset, string scope)
    signal edit(string key, var value, bool preview)
    signal scrubStarted()
    signal scrubFinished(bool cancelled)
    spacing: Theme.rowGap
    RowLayout {
        visible: !bar.creating
        Layout.fillWidth: true
        spacing: Theme.rowGap
        WorkbenchCheckBox {
            objectName: "layerEnabled"
            text: qsTr("启用")
            checked: bar.layerData.enabled!==false
            onToggled: bar.edit("enabled",checked,false)
        }
        WorkbenchComboBox {
            id: scopePicker
            objectName: "layerScope"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            model: [qsTr("自定义多边形"),qsTr("整个场景"),qsTr("绑定地形")]
            currentIndex: Math.max(0,bar.scopes.indexOf(bar.layerData.scope||"polygon"))
            onActivated: function(i) {
                if ((i===2 && !bar.allowTerrain) || (i===1 && !bar.allowScene)) {
                    currentIndex=Math.max(0,bar.scopes.indexOf(bar.layerData.scope||"polygon"))
                    info.visible=true
                    return
                }
                info.visible=false
                bar.edit("scope",bar.scopes[i],false)
            }
        }
    }
    Label {
        id: info
        Layout.fillWidth: true
        visible: false
        color: Theme.warning
        font.pixelSize: Theme.smallFontSize
        wrapMode: Text.Wrap
        text: qsTr("请先在下方选择地形。应用到整个场景前，请先清除绑定。")
    }
    GridLayout {
        visible: !bar.creating
        columns: 2
        columnSpacing: Theme.rowGap
        rowSpacing: Theme.rowGap
        Layout.fillWidth: true
        Repeater {
            model: [
                ["strength",qsTr("强度 (%)"),0,100,100,1],
                ["priority",qsTr("优先级"),-10000,10000,1,0],
                ["falloff",qsTr("过渡曲线"),1,100,10,1]
            ]
            delegate: RowLayout {
                id: row
                required property var modelData
                Layout.columnSpan: 2
                Layout.fillWidth: true
                spacing: Theme.rowGap
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: row.modelData[1]
                    color: Theme.secondary
                    elide: Text.ElideRight
                }
                WorkbenchSpinBox {
                    objectName: "layer_"+row.modelData[0]
                    Layout.preferredWidth: Math.min(126,bar.width*.55)
                    Layout.minimumWidth: 82
                    readonly property int factor: row.modelData[4]
                    from: row.modelData[2]
                    to: row.modelData[3]
                    value: Math.round((bar.layerData[row.modelData[0]]??row.modelData[5])*factor)
                    textFromValue: function(n) { return String(row.modelData[0]==="falloff"?n/factor:n) }
                    valueFromText: function(s) {
                        const next=Arithmetic.calculate(s)
                        return isFinite(next)?Math.round(next*(row.modelData[0]==="falloff"?factor:1)):value
                    }
                    onScrubStarted: bar.scrubStarted()
                    onScrubFinished: function(cancelled) { bar.scrubFinished(cancelled) }
                    onValueEdited: function(n,preview) { bar.edit(row.modelData[0],n/factor,preview) }
                }
            }
        }
    }
    WorkbenchCheckBox {
        visible: !bar.creating && bar.layerData.surfaceMaterial!==false
        text: qsTr("排除植被")
        checked: !!bar.layerData.excludeVegetation
        onToggled: bar.edit("excludeVegetation",checked,false)
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.rowGap
        WorkbenchComboBox {
            id: preset
            objectName: "surfacePreset"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            model: [qsTr("实例底色"),qsTr("融合着色"),qsTr("场景重着色"),qsTr("铺石砖"),
                    qsTr("撒碎石"),qsTr("种松树"),qsTr("建筑地基")].slice(0,bar.quickOnly?3:7)
        }
        WorkbenchButton {
            objectName: "surfaceApply"
            text: bar.creating ? qsTr("生成材质图") : qsTr("应用预设")
            onClicked: bar.apply(bar.presets[preset.currentIndex],bar.layerData.scope||"polygon")
        }
    }
    WorkbenchComboBox {
        id: preview
        visible: bar.showPreview
        objectName: "surfacePreviewMode"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        model: [qsTr("地表预览"),qsTr("连续底色"),qsTr("方块映射"),qsTr("实际场景")]
        onActivated: function(i) { bar.previewRequested(i) }
    }
    Image {
        visible: bar.showPreview && source.toString().length>0
        Layout.fillWidth: true
        Layout.preferredHeight: 136
        Layout.minimumWidth: 0
        fillMode: Image.PreserveAspectFit
        cache: false
        source: bar.previewSource
    }
}
