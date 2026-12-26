import QtQuick
import "Theme.js" as Theme

Rectangle {
    required property bool active
    property bool selected:false
    radius:Theme.radius
    color:active||selected?Theme.selection:"transparent"
    border.width:active?1:0
    border.color:Theme.accent
}
