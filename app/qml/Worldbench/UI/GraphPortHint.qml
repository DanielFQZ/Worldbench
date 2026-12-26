import QtQuick
import "Theme.js" as Theme

// One passive screen-space label per canvas. Leave the entire column of
// sockets clear, even when their vertical pitch is smaller than the text.
Rectangle {
    id: hint
    property string portKey: ""
    property string text: ""
    property point anchorPoint: Qt.point(0,0)
    property bool output: false
    property int delay: Theme.helpDelay
    readonly property real gap: 12
    readonly property real roomLeft: anchorPoint.x - gap - 2
    readonly property real roomRight: parent ? parent.width - anchorPoint.x - gap - 2 : 0
    readonly property bool placeRight: output ? roomRight >= implicitWidth ||
        (roomLeft < implicitWidth && roomRight >= roomLeft) :
        roomLeft < implicitWidth && roomRight > roomLeft
    property bool ready: false
    onPortKeyChanged: {
        ready = false
        if (portKey) reveal.restart()
        else reveal.stop()
    }
    Timer {
        id: reveal
        interval: hint.delay
        onTriggered: hint.ready = true
    }
    enabled: false
    visible: ready && !!portKey && !!text && width >= 20 && !!parent && parent.height >= height
    implicitWidth: Math.min(240, label.implicitWidth + 14)
    implicitHeight: 22
    width: Math.max(0, Math.min(implicitWidth, placeRight ? roomRight : roomLeft))
    x: Math.round(anchorPoint.x + (placeRight ? gap : -gap - width))
    y: parent ? Math.max(0, Math.min(parent.height-height,Math.round(anchorPoint.y-height/2))) : 0
    color: Theme.field
    radius: Theme.radius
    border.color: Theme.nodeSocket
    Text {
        id: label
        anchors.centerIn: parent
        width: Math.max(0,parent.width-12)
        text: hint.text
        textFormat: Text.PlainText
        elide: Text.ElideRight
        font.pixelSize: Theme.smallFontSize
        color: Theme.text
    }
}
