// From the repository root with Qt 6.8: qml -style Basic -I app/qml examples/UiKit.qml
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Worldbench.UI 1.0 as WB

WB.WorkbenchWindow {
    id: gallery
    title: "Worldbench UI"
    visible: true
    width: 380
    height: 760
    minimumWidth: 320
    minimumHeight: 680
    property point pin: Qt.point(-1, -1)

    WB.ToolHeading {
        id: heading
        width: parent.width
        glyph: "markers"
        title: qsTr("标记")
        hint: qsTr("将标记拖至下方的预览区域。")
        actions: [
            WB.WorkbenchIconButton {
                glyph: "trash"
                hint: qsTr("删除标记")
                enabled: gallery.pin.x >= 0
                onClicked: gallery.pin = Qt.point(-1, -1)
            }
        ]
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: WB.Theme.panelInset
        anchors.topMargin: heading.height + WB.Theme.panelGap
        spacing: WB.Theme.rowGap
        RowLayout {
            Layout.fillWidth: true
            spacing: WB.Theme.rowGap
            Repeater {
                model: ["scene_color","scene_quick","color_ramp","color_layers","color_blocks","road_mask","bridge_mask","river_bed","output_water_depth"]
                delegate: WB.NodeGlyph {
                    required property string modelData
                    kind: modelData
                    ink: WB.Theme.accent
                }
            }
        }
        WB.PaletteSourceBar {
            Layout.fillWidth: true
            sources: [{name:"Ridge",id:"ridge",uses:2}]
            onBindRequested: id=>mappingId=id
        }
        WB.MappingMetric {
            id: metricPicker
            Layout.fillWidth: true
            metric: 2
            onEdited: value=>metric=value
        }
        WB.MappingToolbar {
            id: sampleToolbar
            Layout.fillWidth: true
            count: samplePalette.entries.length
            mapped: sampleGrid.mappedCount
            sources: [{id:"hill",name:qsTr("山地"),kind:"terrain"}]
            onRequested: (action,sourceId)=>{
                if (action==="collect") samplePalette.addColour(0x74824f)
                else if (samplePalette.entries.length)
                    samplePalette.replaceBlock(action==="natural" ? "minecraft:grass_block" :
                                               action==="building" ? "minecraft:bricks" : "minecraft:stone")
            }
        }
        WB.MappingSamples {
            id: sampleGrid
            // Selection uses only the blue outline. Keep the target color unobstructed.
            arrangement: sampleToolbar.arrangement
            filterMode: sampleToolbar.filterMode
            resourceMatch: metricPicker.metric === 2
            Layout.fillWidth: true
            Layout.preferredHeight: 160
            rows: samplePalette.entries
            current: samplePalette.current
            toneFor: block=>block==="minecraft:grass_block" ? "#749747" : "#858682"
            onPicked: index=>samplePalette.selected=index
            onAssignRequested: index=>samplePalette.replaceBlock("minecraft:tuff")
            onAddRequested: samplePalette.addColour(0x948566)
            onDeleteRequested: index=>samplePalette.change(-1,true)
        }
        WB.MappingBlendHeading {
            Layout.fillWidth: true
            withinSwatch: true
        }
        WB.MixtureSizeEditor {
            Layout.fillWidth: true
            sizeInBlocks: 14
            onEdited: n => sizeInBlocks=n
        }
        WB.MappingOptions {
            showMetric: false
            Layout.fillWidth: true
            parameters: ({metric:1,naturalOnly:false,smoothRadius:1,blend:.25,patchSize:32})
            onEdited: (key,value)=>{
                const next=Object.assign({},parameters)
                next[key]=value
                parameters=next
            }
        }
        WB.BlockPaletteEditor {
            id: samplePalette
            resourceMatch: metricPicker.metric === 2
            group: 6
            gridMode: true
            assetMode: true
            custom: [{block:"minecraft:stone",color:0x939181}, {block:"",color:0x94a047},
                     {block:"minecraft:stone",color:0x78746e}]
            materialFor: row=>({color:row.block==="minecraft:grass_block" ? "#749747" : "#858682"})
            onPickRequested: i=>{
                if (i<0) replaceBlock("minecraft:grass_block")
                else setMember(i,"minecraft:tuff",1)
            }
            groups: ({
                5: [{block:"minecraft:stone"},{block:"minecraft:grass_block"},{block:"minecraft:tuff"}],
                9: [{block:"minecraft:grass_block"},{block:"minecraft:mossy_cobblestone",weight:.45},{block:"minecraft:tuff"}]
            })
            Layout.fillWidth: true
            outputBlocks: [{block:"minecraft:stone"},{block:"minecraft:grass_block"}]
            landformAware: true
            onEdited: function(groupId,candidates,ruleId,inherited,legacy) {
                samplePalette.inheritedRule=inherited
                samplePalette.legacyNatural=legacy
                samplePalette.rule=ruleId
                samplePalette.custom=candidates
                samplePalette.group=groupId
            }
            sampledColor: entry.block==="minecraft:grass_block" ? "#749747" : "#858682"
            onAddRequested: add("minecraft:gravel")
        }
        WB.MappingPresetBar {
            Layout.fillWidth: true
            entries: [{name:qsTr("山地"),id:"alpine"}]
            currentId: "alpine"
            onViewRequested: mode => viewMode=mode
            onSaveRequested: name => entries=entries.concat([{name:name,id:String(entries.length)}])
            onApplyRequested: graphId => currentId=graphId
        }
        WB.SurfaceLayerBar {
            Layout.fillWidth: true
            layerData: ({scope:"polygon",strength:.7})
            onEdit: function(key,next,preview) {
                let updated=Object.assign({},layerData)
                updated[key]=next
                layerData=updated
            }
        }
        WB.AssetLinkBar {
            Layout.fillWidth: true
            status: "local"
            sourceName: qsTr("山地")
            onRequested: function(action) { status = action==="edit_instance" ? "local" : "synced" }
        }
        WB.TerrainTileBar {
            Layout.fillWidth: true
            terrain: ({})
            onLayoutRequested: function(columns, rows) {
                terrain = {tileGroup: columns * rows > 1 ? "preview" : "", tileColumns: columns,
                           tileRows: rows, tileColumn: 0, tileRow: 0, domainWidth: 1024, domainDepth: 512}
            }
        }
        WB.TerrainScaleBar {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            property var draft: ({width: 1024, depth: 512, low: 16, high: 208,
                                  sampleX: 0, sampleZ: 0, previewEdge: 257, buildEdge: 1025})
            property var initial
            property bool initialPending: false
            terrain: {
                const x = draft.width - 1, z = draft.depth - 1
                const ratio = (draft.buildEdge - 1) / Math.max(1, x, z)
                const w = x ? Math.max(2, Math.round(x * ratio) + 1) : 1
                const d = z ? Math.max(2, Math.round(z * ratio) + 1) : 1
                return Object.assign({}, draft, {buildWidth: w, buildDepth: d, rise: draft.high - draft.low,
                                                spacingX: x / Math.max(1, w - 1), spacingZ: z / Math.max(1, d - 1)})
            }
            onScrubStarted: { initial = draft; initialPending = pending }
            onScrubFinished: cancelled => { if (cancelled) { draft = initial; pending = initialPending } }
            onEditRequested: function(key, nextValue) {
                const options = Object.assign({}, draft)
                options[key] = nextValue
                draft = options
                if (key !== "previewEdge") pending = true
            }
            onBuildRequested: pending = false
        }
        WB.TerrainPalette {
            Layout.fillWidth: true
            colors: ({colorA: 0x626d43, colorB: 0xc4ae6c, colorC: 0xb3c0b8})
            onEditRequested: function(key, rgb) {
                const next = Object.assign({}, colors)
                next[key] = rgb
                colors = next
            }
        }
        WB.OctaveBands {
            Layout.fillWidth: true
            styles: [qsTr("基础"), qsTr("山脊"), qsTr("云团")]
            bands: [[2, 1], [1, 0.75]]
            onEditRequested: updated => bands = updated
        }
        WB.TerrainRamp {
            Layout.fillWidth: true
            stops: [[0,0x35542c],[.45,0xba9f61],[1,0xd7dbd5]]
            onEditRequested: updated => stops = updated
        }
        WB.TerrainLayerActions {
            Layout.fillWidth: true
            property int count: 1
            property int activeLayer: 1
            removable: count > 0
            canLower: activeLayer > 1
            canRaise: activeLayer < count
            onMoveRequested: step => activeLayer += step
            onAddRequested: { count++; activeLayer++ }
            onRemoveRequested: { count--; activeLayer = Math.min(activeLayer, count) }
            onActiveLayerChanged: result.text = qsTr("图层 %1").arg(activeLayer)
        }
        WB.RecentFileActions {
            Layout.alignment: Qt.AlignRight
            onOpenRequested: result.text = openHint
            onRevealRequested: result.text = qsTr("在资源管理器中打开")
            onRenameRequested: result.text = renameHint
            onForgetRequested: result.text = qsTr("移出列表，保留磁盘文件")
            onTrashRequested: result.text = deleteHint
        }
        Label {
            id: result
            Layout.fillWidth: true
            color: WB.Theme.secondary
            text: qsTr("最近项目")
        }
        WB.PlacementCard {
            Layout.fillWidth: true
            title: name.text || name.placeholderText
            glyph: "marker_spawn"
            hint: heading.hint
            selected: gallery.pin.x >= 0
            dropTarget: target
            onDropped: p => gallery.pin = p
        }
        WB.WorkbenchTextField {
            id: name
            Layout.fillWidth: true
            placeholderText: qsTr("出生点")
        }
        RowLayout {
            Label { text: qsTr("大小") + "  " + size.committedSize }
            WB.WorkbenchSlider {
                Layout.fillWidth: true
                from: size.from
                to: size.to
                value: size.value
                stepSize: 1
                onMoved: size.committedSize = size.value = Math.round(value)
            }
            WB.WorkbenchSpinBox {
                id: size
                property int committedSize: 28
                onValueEdited: function(nextValue, preview) {
                    if (!preview) committedSize = nextValue
                }
                onScrubFinished: function(cancelled) {
                    if (!cancelled) committedSize = value
                }
                from: 16
                to: 60
                value: 28
            }
        }
        RowLayout {
            Layout.fillWidth: true
            WB.WorkbenchCheckBox {
                id: label
                text: qsTr("显示名称")
                checked: true
            }
            WB.MenuCheckBox {
                id: outline
                Layout.fillWidth: true
                text: qsTr("实例线框")
                hint: qsTr("隐藏实例图标后，仍可单独显示线框。")
                checked: true
            }
        }
        Rectangle {
            id: target
            TapHandler {
                acceptedButtons: Qt.RightButton
                onTapped: previewActions.popup()
            }
            WB.WorkbenchMenu {
                id: previewActions
                WB.ContextAction {
                    included: label.checked
                    text: qsTr("显示名称"); checkable: true; checked: label.checked
                    onTriggered: label.checked = false
                }
                WB.ContextAction {
                    text: qsTr("居中")
                    onTriggered: gallery.pin = Qt.point(target.width / 2, target.height / 2)
                }
            }
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            color: WB.Theme.field
            radius: WB.Theme.radius
            border.color: WB.Theme.border
            Label {
                anchors.centerIn: parent
                visible: gallery.pin.x < 0
                color: WB.Theme.secondary
                text: heading.hint
            }
            Rectangle {
                visible: gallery.pin.x >= 0 && outline.checked
                anchors.centerIn: glyph
                width: glyph.width + 6
                height: glyph.height + 6
                color: "transparent"
                border.color: WB.Theme.secondary
            }
            WB.WorkbenchGlyph {
                id: glyph
                visible: gallery.pin.x >= 0
                kind: "marker_spawn"
                ink: WB.Theme.accent
                x: gallery.pin.x - width / 2
                y: gallery.pin.y - height / 2
                width: size.value
                height: width
            }
            Label {
                visible: glyph.visible && label.checked
                anchors.horizontalCenter: glyph.horizontalCenter
                anchors.top: glyph.bottom
                text: name.text || name.placeholderText
                textFormat: Text.PlainText
            }
        }
        WB.OutlinerRow {
            Layout.fillWidth: true
            text: qsTr("地形")
            glyph: "terrain"
            onSelectedWith: highlighted = !highlighted
            onVisibilityRequested: shown = !shown
        }
        WB.GraphGroupFrame {
            Layout.fillWidth: true
            Layout.preferredHeight: 148
            title: qsTr("节点组") + "  ·  3 / " + WB.GraphLimits.terrainNodes()
            description: notes.text
            WB.GraphPortHint {
                portKey: "mask"
                text: qsTr("遮罩")
                anchorPoint: Qt.point(parent.width/2, 67)
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 82
                spacing: 8
                Repeater {
                    model: ["built", "pending", "error"]
                    WB.GraphNodeBlock {
                        required property string modelData
                        required property int index
                        width: 84
                        captionWidth: width
                        inputCount: [3,5,1][index]
                        outputCount: [WB.GraphPorts.visible(["value","dx","dz"],false,["dx"]).length,3,0][index]
                        nodeKind: ["vdm_displace", "snow_world_v1", "output_height"][index]
                        title: [qsTr("三维位移"), qsTr("积雪与滑移 · 世界尺度"), qsTr("高度输出")][index]
                        buildState: modelData
                        accent: ["#64b794", "#7ba8e7", "#df887c"][index]
                    }
                }
            }
        }
        WB.WorkbenchTextArea {
            id: notes
            Layout.fillWidth: true
            Layout.preferredHeight: 56
            placeholderText: qsTr("输入分组说明…")
        }
        RowLayout {
            Layout.fillWidth: true
            WB.WorkbenchButton {
                warning: gallery.pin.x < 0
                flat: true
                text: warning ? qsTr("尚未放置标记") : qsTr("删除标记")
                onClicked: gallery.pin = Qt.point(-1, -1)
            }
            Item { Layout.fillWidth: true }
            WB.WorkbenchButton {
                primary: true
                text: qsTr("居中")
                onClicked: gallery.pin = Qt.point(target.width / 2, target.height / 2)
            }
        }
    }
}
