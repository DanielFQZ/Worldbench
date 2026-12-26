import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

RowLayout {
    id: heading
    required property string title
    property string nodeType: ""
    property color nodeColor: Theme.accent
    property string glyph: ""
    property string viewportGlyph: ""
    property string shortcut: ""
    property alias titleName: label.objectName
    property alias helpName: info.objectName
    property alias hint: info.hint
    property alias actions: trailing.data
    spacing: Theme.rowGap
    Layout.fillWidth: true
    Layout.preferredHeight: Theme.headingHeight
    WorkbenchGlyph {
        visible: !heading.nodeType && !!heading.glyph
        kind: heading.glyph
        ink: Theme.accent
        Layout.preferredWidth: Theme.headingIconSize
        Layout.preferredHeight: Theme.headingIconSize
    }
    NodeGlyph {
        visible: !!heading.nodeType
        kind:heading.nodeType
        ink:heading.nodeColor
        Layout.preferredWidth:22
        Layout.preferredHeight:22
    }
    ViewportGlyph {
        visible: !!heading.viewportGlyph
        glyph: heading.viewportGlyph
        ink: Theme.accent
    }
    Label {
        id: label
        text: heading.title
        color: Theme.text
        font.pixelSize: Theme.headingSize
        font.bold: true
        elide: Text.ElideRight
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        ToolTip.visible: truncated && hover.hovered
        ToolTip.delay: Theme.helpDelay
        ToolTip.text: text
        HoverHandler { id: hover }
    }
    Label { text: heading.shortcut; visible: !!text; color: Theme.muted }
    Row {
        id: trailing
        visible: implicitWidth > 0
        spacing: 2
    }
    HelpIcon { id: info; hint: "" }
}
