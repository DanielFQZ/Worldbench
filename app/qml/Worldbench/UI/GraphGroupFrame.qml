import QtQuick
import "Theme.js" as Theme

// Passive backdrop. The graph owns picking, selection and the world transform.
Rectangle {
    id: frame
    property string title: ""
    property string description: ""
    property color accent: Theme.accent
    property bool selected: false
    property bool receiving: false
    property real zoom: 1
    readonly property real inverse: 1 / Math.max(.15, zoom)
    readonly property real textScale: Math.min(1.65, Math.max(.85, inverse))
    readonly property real headerHeight: Math.min(height, Math.max(34, 22 * inverse))
    readonly property real handleSize: Math.max(14, 14 * inverse)
    implicitWidth: 440
    implicitHeight: 272
    radius: 5 * inverse
    color: Qt.rgba(accent.r, accent.g, accent.b, receiving ? .38 : selected ? .27 : .19)
    border.color: selected || receiving ? Qt.lighter(accent, 1.32) : Qt.rgba(accent.r,accent.g,accent.b,.67)
    border.width: (selected || receiving ? 2 : 1) * inverse
    clip: true
    Accessible.name: title
    Accessible.description: description
    Rectangle {
        x: frame.border.width
        y: x
        width: parent.width - 2*x
        height: frame.headerHeight - y
        radius: frame.radius
        color: Qt.rgba(frame.accent.r,frame.accent.g,frame.accent.b,.17)
        visible: frame.zoom >= .32 || frame.selected || frame.receiving
    }
    Text {
        id: heading
        visible: frame.zoom >= .32
        x: 12 * frame.textScale
        width: Math.max(0, frame.width - 2*x)
        y: (frame.headerHeight-height)/2
        font.pixelSize: Math.min(frame.headerHeight-4, Math.round(16*frame.textScale))
        font.bold: true
        color: Qt.lighter(frame.accent,1.46)
        elide: Text.ElideRight
        textFormat: Text.PlainText
        text: frame.title
    }
    Rectangle {
        visible: heading.visible
        x: heading.x
        y: frame.headerHeight
        width: heading.width
        height: frame.inverse
        color: frame.accent
        opacity: .55
    }
    Text {
        x: heading.x
        width: heading.width
        y: frame.headerHeight + 6
        visible: frame.zoom >= .32 && !!text
        font.pixelSize: Math.round(13*frame.textScale)
        textFormat: Text.PlainText
        text: frame.description
        color: Theme.text
        maximumLineCount: frame.zoom >= .65 ? 4 : 2
        elide: Text.ElideRight
        wrapMode: Text.Wrap
    }
    Repeater {
        model: frame.selected ? 2 : 0
        Rectangle {
            required property int index
            antialiasing: true
            width: (index ? 7 : 13)*frame.inverse
            height: 1.6*frame.inverse
            x: frame.width-width-(index ? 2 : 3)*frame.inverse
            y: frame.height-(index ? 6 : 10)*frame.inverse
            rotation: -45
            color: Theme.text
        }
    }
}
