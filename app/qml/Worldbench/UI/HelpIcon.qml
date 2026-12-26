import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

Item {
    id: help
    required property string hint
    readonly property bool showing: tip.visible
    visible: hint.length > 0
    implicitWidth: Theme.controlHeight
    implicitHeight: Theme.controlHeight
    Accessible.role: Accessible.StaticText
    Accessible.name: qsTr("说明")
    Accessible.description: hint
    HoverHandler { id: hover }
    WorkbenchGlyph {
        anchors.centerIn: parent
        kind: "info"
        ink: hover.hovered ? Theme.accent : Theme.secondary
    }
    ToolTip {
        id: tip
        objectName: "helpPopup"
        visible: help.visible && hover.hovered
        delay: Theme.helpDelay
        timeout: -1
        width: Math.min(336, label.implicitWidth + 24, Math.max(120, (help.Window.width || 380) - 24))
        margins: 8
        padding: 10
        text: help.hint
        contentItem: Text {
            id: label
            text: tip.text
            textFormat: Text.PlainText
            color: Theme.text
            wrapMode: Text.Wrap
            lineHeight: 1.25
        }
        background: Rectangle { color: Theme.raised; radius: Theme.radius; border.color: Theme.border }
    }
}
