import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

WorkbenchCheckBox {
    id: control
    property bool separatorBefore: false
    property string hint: ""

    Accessible.description: hint
    ToolTip.text: hint
    ToolTip.delay: Theme.helpDelay
    ToolTip.visible: hint.length > 0 && (hovered || visualFocus)
    Rectangle {
        visible: control.separatorBefore
        anchors.top: parent.top
        width: parent.width
        height: 1
        color: Theme.border
    }
}
