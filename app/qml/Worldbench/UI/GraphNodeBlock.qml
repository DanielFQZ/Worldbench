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
    property real captionWidth: width + 80
    property string hint: ""
    property alias buildState: light.buildState
    property alias tipsEnabled: light.tipsEnabled
    property alias buildLight: light
    property alias label: caption
    implicitWidth: 122
    implicitHeight: 36
    radius: 6
    color: Qt.tint(Theme.panel, Qt.rgba(accent.r, accent.g, accent.b, .84))
    border.color: selected ? "#ffffff" : Theme.field
    border.width: Math.max(1, Math.min(Math.floor(height / 4), Math.round((selected ? 2 : 1.3) / zoom)))
    Accessible.name: title
    Item {
        visible: block.showLabel
        anchors.top: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        transformOrigin: Item.Top
        scale: 1 / block.zoom
        width: light.width + 3 + caption.width
        height: 16
        NodeBuildLight {
            id: light
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            id: caption
            anchors.left: light.right
            anchors.leftMargin: 3
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(0, Math.min(implicitWidth, block.captionWidth * block.zoom - light.width - 3))
            text: block.title
            textFormat: Text.PlainText
            font.pixelSize: Theme.smallFontSize
            color: block.selected ? "#ffffff" : Theme.text
            style: Text.Outline
            styleColor: Theme.field
            elide: Text.ElideRight
            ToolTip.text: [truncated ? text : "", block.hint].filter(Boolean).join("\n")
            ToolTip.visible: block.tipsEnabled && visible && captionHover.hovered && ToolTip.text.length > 0
            ToolTip.delay: Theme.helpDelay
            HoverHandler { id: captionHover }
        }
    }
}
