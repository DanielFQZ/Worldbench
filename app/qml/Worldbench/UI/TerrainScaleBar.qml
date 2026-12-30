pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

Rectangle {
    id: bar
    required property var terrain
    property bool pending: false
    property bool building: false
    property bool canBuild: true
    property Item returnFocusTarget
    signal editRequested(string key, int nextValue)
    signal scrubStarted()
    signal scrubFinished(bool cancelled)
    signal buildRequested()

    color: Theme.raised
    implicitHeight: fields.height + Theme.rowGap + rail.implicitHeight
    implicitWidth: fields.width + actions.implicitWidth + 2 * Theme.panelInset + Theme.panelGap

    component Field: Column {
        id: field
        required property string key
        required property string caption
        required property int minimum
        required property int maximum
        property int fieldWidth: 68
        spacing: 2
        width: Math.max(fieldWidth, title.implicitWidth)
        Label {
            id: title
            text: field.caption
            color: Theme.secondary
            font.pixelSize: Theme.smallFontSize
        }
        WorkbenchSpinBox {
            objectName: "terrainScale_" + field.key
            Accessible.name: field.caption
            width: field.width
            compact: true
            variableDrag: true
            from: field.minimum
            to: field.maximum
            value: bar.terrain[field.key] ?? field.minimum
            returnFocusTarget: bar.returnFocusTarget
            onScrubStarted: bar.scrubStarted()
            onValueEdited: nextValue => bar.editRequested(field.key, nextValue)
            onScrubFinished: cancelled => bar.scrubFinished(cancelled)
            onActiveFocusChanged: {
                if (!activeFocus || scrubbing) return
                if (field.x < strip.contentX) strip.contentX = field.x
                else if (field.x + field.width > strip.contentX + strip.width)
                    strip.contentX = Math.max(0, field.x + field.width - strip.width)
            }
        }
    }

    // Keep the build controls in view even when the dock is narrow.
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.panelInset
        anchors.rightMargin: Theme.panelInset
        spacing: Theme.panelGap
        Flickable {
            id: strip
            objectName: "terrainScaleStrip"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            flickableDirection: Flickable.HorizontalFlick
            boundsBehavior: Flickable.StopAtBounds
            contentWidth: fields.width
            contentHeight: height
            ScrollBar.horizontal: WorkbenchScrollBar { id: rail; policy: ScrollBar.AsNeeded }
            Row {
                id: fields
                y: Math.round((strip.height - height - (strip.contentWidth > strip.width ? rail.implicitHeight : 0)) / 2)
                spacing: Theme.rowGap
                enabled: !bar.building && !bar.terrain.tileGroup
                Field { key: "width"; caption: qsTr("占地宽 X"); minimum: 1; maximum: 16384 }
                Field { key: "depth"; caption: qsTr("占地深 Z"); minimum: 1; maximum: 16384 }
                Field { key: "low"; caption: qsTr("黑色映射 Y"); minimum: -63; maximum: bar.terrain.high ?? 318 }
                Field { key: "high"; caption: qsTr("白色映射 Y"); minimum: bar.terrain.low ?? -63; maximum: 318 }
                Field { key: "sampleX"; caption: qsTr("采样偏移 X"); minimum: -2000000; maximum: 2000000; fieldWidth: 88 }
                Field { key: "sampleZ"; caption: qsTr("采样偏移 Z"); minimum: -2000000; maximum: 2000000; fieldWidth: 88 }
                Field { key: "previewEdge"; caption: qsTr("预览长边"); minimum: 32; maximum: 2049 }
                Field { key: "buildEdge"; caption: qsTr("构建长边"); minimum: 2; maximum: 16384 }
                Column {
                    id: summary
                    spacing: Theme.rowGap
                    anchors.verticalCenter: parent.verticalCenter
                    function distance(value) { return Number.isFinite(value) ? String(Number(value.toPrecision(4))) : "–" }
                    Label {
                        objectName: "terrainBuildSummary"
                        text: qsTr("%1 × %2 像素 · 高差 %3 格").arg(bar.terrain.buildWidth ?? "–")
                            .arg(bar.terrain.buildDepth ?? "–").arg(bar.terrain.rise ?? "–")
                        color: Theme.text
                        font.pixelSize: Theme.smallFontSize
                    }
                    Label {
                        objectName: "terrainSampleSpacing"
                        text: qsTr("采样间距 X %1 · Z %2 格").arg(summary.distance(bar.terrain.spacingX))
                            .arg(summary.distance(bar.terrain.spacingZ))
                        color: Theme.secondary
                        font.pixelSize: Theme.smallFontSize
                    }
                }
            }
        }
        RowLayout {
            id: actions
            spacing: Theme.rowGap
            HelpIcon {
                visible: bar.width >= 420
                hint: qsTr("占地宽深决定生成范围，黑白值对应最低和最高高程。采样偏移会换一片地形，移动实例请用侧栏的位置。\n预览长边只影响查看效果。采样间距按构建尺寸计算，点击构建后才会更新完整高度图。")
            }
            NodeBuildLight { buildState: bar.pending || bar.building ? "pending" : "built"; tipsEnabled: !bar.building }
            Label {
                text: bar.building ? qsTr("正在构建…") : bar.pending ? qsTr("待构建") : qsTr("已构建")
                color: bar.pending ? Theme.warning : Theme.secondary
            }
            WorkbenchButton {
                objectName: "buildTerrain"
                text: qsTr("构建")
                primary: true
                enabled: bar.canBuild && !bar.building
                onClicked: bar.buildRequested()
            }
        }
    }
}
