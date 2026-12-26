import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

ApplicationWindow {
    color: Theme.window
    font.pixelSize: Theme.fontSize
    palette.window: Theme.panel; palette.windowText: Theme.text
    palette.base: Theme.field; palette.alternateBase: Theme.raised
    palette.text: Theme.text; palette.button: Theme.raised; palette.buttonText: Theme.text
    palette.placeholderText: Theme.muted
    palette.highlight: Theme.selectionHover; palette.highlightedText: Theme.text
    palette.light: Theme.border; palette.midlight: Theme.raised; palette.mid: Theme.border; palette.dark: Theme.field; palette.shadow: Theme.divider
}
