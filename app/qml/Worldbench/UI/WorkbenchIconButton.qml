import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

WorkbenchButton {
    id: button
    required property string glyph
    required property string hint
    implicitWidth: Theme.actionWidth
    padding: 0
    leftPadding: 0
    rightPadding: 0
    flat: true
    focusPolicy: Qt.NoFocus
    Accessible.name: hint
    ToolTip.visible: hovered
    ToolTip.delay: Theme.helpDelay
    ToolTip.text: hint
    contentItem: Item {
        WorkbenchGlyph {
            anchors.centerIn: parent
            kind: button.glyph
            ink: !button.enabled ? Theme.disabled
                 : button.warning ? (button.hovered || button.activeFocus ? Theme.invalid : Theme.warning)
                 : button.hovered || button.checked ? Theme.accent : Theme.text
        }
    }
}
