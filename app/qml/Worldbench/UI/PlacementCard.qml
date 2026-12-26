import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

// Drop coordinates are local to the target, including when the card is in a scroll view.
Rectangle {
    id: card
    required property string title
    required property string glyph
    required property string hint
    required property Item dropTarget
    property color ink: Theme.accent
    property bool selected: false
    property bool compact: false
    signal dropped(point position)
    signal activated()

    implicitWidth: row.implicitWidth + 2 * row.anchors.margins
    implicitHeight: Theme.placementHeight
    radius: Theme.radius
    color: grab.containsMouse ? Theme.hover : Theme.field
    border.color: grab.dragging || selected ? ink : Theme.border
    Accessible.name: title
    Accessible.description: hint
    ToolTip.visible: grab.containsMouse && !grab.pressed
    ToolTip.delay: Theme.helpDelay
    ToolTip.text: hint
    RowLayout {
        id: row
        anchors.fill: parent
        anchors.margins: card.compact ? 6 : 9
        spacing: card.compact ? 4 : Theme.panelGap
        WorkbenchGlyph {
            kind: card.glyph
            ink: card.ink
            Layout.preferredWidth: card.compact ? 18 : 22
            Layout.preferredHeight: Layout.preferredWidth
        }
        Label {
            text: card.title
            font.pixelSize: card.compact ? Theme.smallFontSize : Theme.fontSize
            elide: Text.ElideRight
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.leftMargin: card.compact ? 0 : 4
        }
        WorkbenchGlyph {
            kind: "grip"
            ink: Theme.muted
            Layout.preferredWidth: card.compact ? 12 : 18
            Layout.preferredHeight: card.compact ? 16 : 18
        }
    }
    MouseArea {
        id: grab
        property point start
        property bool dragging: false
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        cursorShape: dragging ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        onPressed: mouse => {
            start = Qt.point(mouse.x, mouse.y)
            dragging = false
        }
        onPositionChanged: mouse => {
            if (!pressed) return
            if (!dragging && Math.hypot(mouse.x - start.x, mouse.y - start.y) <= 5) return
            dragging = true
            const pt = mapToItem(ghost.parent, mouse.x, mouse.y)
            ghost.x = pt.x - ghost.width / 2
            ghost.y = pt.y - ghost.height / 2
        }
        onCanceled: dragging = false
        onReleased: mouse => {
            const target = card.dropTarget
            // A coalesced move may reach us only as the release position.
            const moved = dragging || Math.hypot(mouse.x - start.x, mouse.y - start.y) > 5
            if (!moved && containsMouse) card.activated()
            const drop = moved && card.visible && card.enabled && target && target.visible
            dragging = false
            if (!drop) return
            const pt = mapToItem(target, mouse.x, mouse.y)
            if (pt.x >= 0 && pt.y >= 0 && pt.x < target.width && pt.y < target.height)
                card.dropped(pt)
        }
    }
    Rectangle {
        id: ghost
        parent: card.Overlay.overlay
        z: 9999
        visible: grab.dragging && card.visible
        width: 32
        height: 32
        radius: width / 2
        color: Theme.dragGhost
        border.color: card.ink
        WorkbenchGlyph {
            anchors.centerIn: parent
            kind: card.glyph
            ink: card.ink
        }
    }
}
