import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ItemDelegate {
    id: row
    property string glyph
    property color ink: Theme.accent
    property int depth: 0
    property bool branch: false
    property bool expanded: true
    property bool located: false
    property bool shown: true
    property bool showEye: true
    property bool eyeEnabled: true
    property string eyeHint: ""
    property string eyeName: ""
    signal selectedWith(int modifiers)
    signal menuRequested()
    signal expansionRequested()
    signal visibilityRequested()
    implicitHeight: Theme.outlinerHeight
    leftPadding: 7 + 18 * depth
    rightPadding: showEye ? 29 : 7
    verticalPadding: 0
    hoverEnabled: true
    background: Rectangle {
        color: row.located ? Theme.selectionHover : row.highlighted ? Theme.selection : row.hovered ? Theme.hover : "transparent"
        border.color: Theme.accent
        border.width: row.located ? 1 : 0
    }
    contentItem: RowLayout {
        spacing: 6
        Text {
            visible: row.branch
            Layout.preferredWidth: 12
            text: row.expanded ? "▾" : "▸"
            color: Theme.secondary
            horizontalAlignment: Text.AlignHCenter
        }
        WorkbenchGlyph {
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            kind: row.glyph
            ink: row.shown ? row.ink : Theme.muted
        }
        Text {
            id: caption
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: row.text
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: row.shown ? Theme.text : Theme.muted
            font.pixelSize: Theme.smallFontSize
            font.bold: row.branch
        }
    }
    onClicked: selectedWith(0)
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        hoverEnabled: true
        onPressed: if (row.ListView.view) row.ListView.view.cancelFlick()
        onClicked: mouse => {
            if (mouse.button === Qt.RightButton) row.menuRequested()
            else if (row.branch && mouse.x < row.leftPadding + 18) row.expansionRequested()
            else row.selectedWith(mouse.modifiers)
        }
        ToolTip.visible: containsMouse && caption.truncated && !pressed
        ToolTip.delay: Theme.helpDelay
        ToolTip.text: row.text
    }
    WorkbenchButton {
        id: eye
        objectName: row.eyeName
        anchors.right: parent.right
        anchors.rightMargin: 2
        anchors.verticalCenter: parent.verticalCenter
        visible: row.showEye
        enabled: row.eyeEnabled
        flat: true
        width: Theme.outlinerHeight
        height: width
        padding: 0
        focusPolicy: Qt.NoFocus
        Accessible.name: row.eyeHint
        contentItem: Item {
            WorkbenchGlyph {
                anchors.centerIn: parent
                width: 15
                height: width
                kind: row.shown ? "solo" : "hidden"
                ink: !eye.enabled ? Theme.disabled : row.shown ? Theme.text : Theme.muted
            }
        }
        onClicked: row.visibilityRequested()
        ToolTip.visible: hovered && !!row.eyeHint
        ToolTip.delay: Theme.helpDelay
        ToolTip.text: row.eyeHint
    }
}
