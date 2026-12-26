import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

TextArea {
    padding: 8
    selectByMouse: true
    wrapMode: TextEdit.Wrap
    textFormat: TextEdit.PlainText
    color: enabled ? Theme.text : Theme.disabled
    placeholderTextColor: Theme.muted
    selectionColor: Theme.selectionHover
    selectedTextColor: Theme.text
    background: Rectangle {
        radius: Theme.radius
        color: Theme.field
        border.color: parent.activeFocus ? Theme.accent : Theme.border
    }
}
