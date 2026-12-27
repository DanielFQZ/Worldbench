import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

MenuItem {
    id: row
    property string shortcutText:""
    property string glyph:icon.name
    readonly property var columns:text.split(/\s{2,}(?=Ctrl|Alt|Shift|Delete|F\d+)/)
    readonly property string shortcutHint:shortcutText||columns[1]||""
    // Menu's ListView reserves space for invisible delegates. Keep the menu's
    // layout independent of inherited visibility while its popup is closed.
    property bool included: true
    visible: included
    implicitHeight: included ? 30 : 0
    hoverEnabled:true
    contentItem: Item {
        implicitWidth:220
        implicitHeight:22
        WorkbenchGlyph {
            visible:!!row.glyph;kind:row.glyph
            anchors.left:parent.left;anchors.leftMargin:6;anchors.verticalCenter:parent.verticalCenter
            width:16;height:16;ink:row.enabled?Theme.secondary:Theme.disabled
        }
        Text {
            anchors.left:parent.left;anchors.right:key.left;anchors.verticalCenter:parent.verticalCenter
            leftPadding:31;rightPadding:10;text:row.columns[0];font:row.font
            elide:Text.ElideRight;color:row.enabled?Theme.text:Theme.muted
        }
        Text {
            id:key
            anchors.right:parent.right;anchors.verticalCenter:parent.verticalCenter
            rightPadding:10;text:row.shortcutHint;font:row.font;color:Theme.secondary
        }
    }
    background:MenuHighlight {active:row.enabled && (row.highlighted||row.hovered)}
}
