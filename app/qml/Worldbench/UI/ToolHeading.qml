import QtQuick
import "Theme.js" as Theme

// Keeps the title, optional actions and help in one fixed row above a scrolling panel.
Item {
    id: root
    required property string title
    property alias glyph: caption.glyph
    property string hint
    property alias titleName: caption.titleName
    property alias helpName: caption.helpName
    property alias actions: caption.actions

    implicitWidth: caption.implicitWidth + 2 * Theme.panelInset
    implicitHeight: Theme.headingHeight + 1
    PanelHeading {
        id: caption
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: Theme.panelInset
        height: Theme.headingHeight
        title: root.title
        hint: root.hint
    }
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: Theme.panelInset
        anchors.rightMargin: Theme.panelInset
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.border
    }
}
