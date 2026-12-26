import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

ScrollBar {
    id: rail
    policy: ScrollBar.AlwaysOn
    hoverEnabled: true
    padding: 2
    minimumSize: Math.min(1, 24 / Math.max(1, vertical ? height : width))
    background: Rectangle {
        color: Theme.window
    }
    contentItem: Rectangle {
        implicitWidth: 7
        implicitHeight: 7
        radius: Theme.radius
        color: rail.pressed ? Theme.accent : rail.hovered ? Theme.text : Theme.muted
        opacity: rail.size >= 1 ? 0.22 : rail.hovered || rail.pressed ? 1 : 0.74
    }
}
