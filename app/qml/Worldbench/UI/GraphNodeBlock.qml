import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

// The rectangle anchors wires. Keep the light and caption in one centered
// row, fitting the gap between nodes at the lowest labelled zoom.
Rectangle {
    id: block
    required property string title
    property color accent: Theme.accent
    property bool selected: false
    property bool showLabel: zoom >= Theme.graphLabelZoom
    property real zoom: 1
    property int inputCount: 1
    property int outputCount: 1
    property real footprintWidth: 202
    // Reclaim the side gutters as inputs are added. Even large macros stay
    // inside the full card footprint, keeping neighbouring columns clear.
    function insetForInputs(count) { return 26 / Math.max(1, count) }
    property real captionWidth: footprintWidth
    property string hint: ""
    property alias buildState: light.buildState
    property alias tipsEnabled: light.tipsEnabled
    property alias buildLight: light
    property alias label: caption
    function fullHeight(inputs, outputs) { return 72 + 26 * (Math.max(1, inputs, outputs) - 1) }
    readonly property int socketRows: Math.max(1,inputCount,outputCount)
    implicitWidth: footprintWidth - 2 * insetForInputs(socketRows)
    implicitHeight: fullHeight(inputCount, outputCount) - 36
    property string nodeKind: ""
    readonly property real unit: 1 / Math.max(.15, zoom)
    radius: Math.min(height/3, 4 * unit)
    color: Qt.tint(Theme.nodeBody, Qt.rgba(accent.r, accent.g, accent.b, showLabel ? .23 : .50))
    border.color: selected ? Theme.accent : Qt.tint(Theme.nodeBorder, Qt.rgba(accent.r, accent.g, accent.b, .80))
    NodeGlyph {
        visible: block.showLabel && !!kind
        kind: block.nodeKind
        ink: Qt.lighter(block.accent,1.25)
        anchors.centerIn: parent
        scale: Math.min((block.height - 2*block.border.width-2)/height, 15*block.unit/height)
    }
    border.width: Math.max(1, Math.min(Math.floor(height / 4), Math.round((selected ? 2 : 1.3) / zoom)))
    Accessible.name: title
    Item {
        id: captionRow
        visible: block.showLabel
        anchors.top: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.alignWhenCentered: false
        transformOrigin: Item.Top
        scale: block.unit * Theme.graphCaptionScale(block.zoom)
        readonly property real available: block.captionWidth / scale
        readonly property real gap: 3
        width: light.width + gap + caption.width
        height: Theme.graphCaptionHeight
        NodeBuildLight {
            id: light
            anchors.verticalCenter: parent.verticalCenter
            anchors.alignWhenCentered: false
            width: 9
            height: width
        }
        Text {
            id: caption
            anchors.left: light.right
            anchors.leftMargin: captionRow.gap
            anchors.verticalCenter: parent.verticalCenter
            anchors.alignWhenCentered: false
            height: parent.height
            verticalAlignment: Text.AlignVCenter
            width: Math.min(implicitWidth+2, Math.max(1, captionRow.available-light.width-captionRow.gap))
            horizontalAlignment: Text.AlignHCenter
            fontSizeMode: Text.HorizontalFit
            minimumPixelSize: 10
            text: block.title
            textFormat: Text.PlainText
            font.pixelSize: block.zoom < .26 ? 11 : Theme.smallFontSize
            color: block.selected ? "#ffffff" : Theme.text
            style: Text.Outline
            styleColor: Theme.field
            elide: Text.ElideRight
            ToolTip.text: [text, block.hint].filter(Boolean).join("\n")
            ToolTip.visible: block.tipsEnabled && visible && captionHover.hovered && ToolTip.text.length > 0
            ToolTip.delay: Theme.helpDelay
            HoverHandler { id: captionHover }
        }
    }
}
