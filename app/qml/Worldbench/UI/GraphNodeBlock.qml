import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

// The rectangle is the wire anchor. Its caption stays at screen size below
// the block even when an enclosing graph scales the entire item tree.
Rectangle {
    id: block
    required property string title
    property color accent: Theme.accent
    property bool selected: false
    property bool showLabel: true
    property real zoom: 1
    property int inputCount: 1
    property real footprintWidth: 202
    // Reclaim the side gutters as inputs are added. Even large macros stay
    // inside the full card footprint, keeping neighbouring columns clear.
    function insetForInputs(count) { return 26 / Math.max(1, count) }
    property real captionWidth: width + 80
    property string hint: ""
    property alias buildState: light.buildState
    property alias tipsEnabled: light.tipsEnabled
    property alias buildLight: light
    property alias label: caption
    implicitWidth: footprintWidth - 2 * insetForInputs(inputCount)
    implicitHeight: 36 + 26 * Math.max(0, inputCount - 1)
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
        visible: block.showLabel
        anchors.top: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        transformOrigin: Item.Top
        scale: block.unit
        width: caption.width
        height: 16
        NodeBuildLight {
            id: light
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.top
            anchors.bottomMargin: Math.max(1,block.height*block.zoom/2 - height/2)
            anchors.horizontalCenterOffset: -block.width*block.zoom/2 + 14
            width: 9
            height: width
        }
        Text {
            id: caption
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth+2, Math.max(1,block.captionWidth*block.zoom))
            horizontalAlignment: Text.AlignHCenter
            fontSizeMode: Text.HorizontalFit
            minimumPixelSize: 10
            text: block.title
            textFormat: Text.PlainText
            font.pixelSize: Theme.smallFontSize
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
