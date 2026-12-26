pragma ComponentBehavior: Bound
import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
ComboBox {
 id:control
 implicitHeight:Theme.controlHeight
 implicitWidth:160
 leftPadding:8;rightPadding:26;topPadding:4;bottomPadding:4
 contentItem:Text {text:control.displayText;font:control.font;color:control.enabled?Theme.text:Theme.disabled;verticalAlignment:Text.AlignVCenter;elide:Text.ElideRight}
 palette.text:Theme.text;palette.buttonText:Theme.text;palette.highlight:Theme.selection;palette.highlightedText:Theme.text
 background:Rectangle{color:control.down?Theme.selection:Theme.raised;border.color:control.activeFocus?Theme.accent:Theme.border;radius:Theme.radius}
 indicator:Text{text:"▾";color:Theme.secondary;font.pixelSize:18;anchors.right:parent.right;anchors.rightMargin:10;anchors.verticalCenter:parent.verticalCenter}
 delegate:ItemDelegate {
  id:row;required property int index;required property var modelData
  width:control.popup.availableWidth-12;implicitHeight:30;leftPadding:10;rightPadding:8;hoverEnabled:true
  highlighted:control.highlightedIndex===index
  contentItem:Text{text:control.textRole?row.modelData[control.textRole]:row.modelData;font:control.font;verticalAlignment:Text.AlignVCenter;color:Theme.text;elide:Text.ElideRight}
  background:MenuHighlight {active:row.hovered||row.highlighted;selected:row.index===control.currentIndex}
 }
 popup:Popup {
  y:control.height+2;width:Math.max(152,control.width);padding:4;margins:6
  implicitHeight:Math.min(contentItem.implicitHeight+8,320)
  background:MenuSurface {}
  contentItem:ListView {clip:true;implicitHeight:contentHeight;model:control.popup.visible?control.delegateModel:null;currentIndex:control.highlightedIndex;ScrollBar.vertical:WorkbenchScrollBar{}}
 }
}
