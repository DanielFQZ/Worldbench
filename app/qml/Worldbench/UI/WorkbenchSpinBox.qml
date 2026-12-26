import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import "Arithmetic.js" as Arithmetic
SpinBox {
 id:control
 property bool compact:false
 property color axisColor:"transparent"
 property real dragStep:1
 property bool variableDrag:false
 property int dragQuantum:1
 property Item returnFocusTarget: null
 signal scrubStarted()
 signal scrubFinished(bool cancelled)
 // Only user input emits this. Programmatic changes never queue an edit.
 // A preview is finalized by scrubFinished, including Escape/capture loss.
 signal valueEdited(int nextValue, bool preview)
 onValueModified:control.valueEdited(control.value,control.scrubbing)
 property bool scrubbing:false
 Shortcut {
  sequence:"Escape";context:Qt.WindowShortcut;enabled:control.scrubbing
  onActivated:mouse.finish(true)
 }
 function cancelScrub(){mouse.finish(true)}
 function commitDrag(v){var n=Math.max(from,Math.min(to,Math.round(v)));if(n!==value){var oldStep=stepSize;stepSize=Math.abs(n-value);if(n>value)increase();else decrease();stepSize=oldStep;valueModified()}}
 editable:true
 textFromValue:function(value,locale){return String(value)}
 valueFromText:function(text,locale){var n=Arithmetic.calculate(text);return isFinite(n)?Math.max(from,Math.min(to,Math.round(n))):value}
 validator:RegularExpressionValidator{regularExpression:/[0-9+*/().\s-]{0,128}/}
 leftPadding:compact?0:down.indicator.width
 rightPadding:compact?0:up.indicator.width
 implicitWidth:compact?80:140
 implicitHeight:Theme.controlHeight
 up.indicator:Rectangle {
  x:control.width-width;width:22;height:control.height;visible:!control.compact
  color:control.up.pressed?Theme.selection:control.up.hovered?Theme.hover:"transparent"
  Text{anchors.centerIn:parent;text:"+";font.pixelSize:15;color:control.up.indicator.enabled?Theme.secondary:Theme.disabled}
 }
 down.indicator:Rectangle {
  width:22;height:control.height;visible:!control.compact
  color:control.down.pressed?Theme.selection:control.down.hovered?Theme.hover:"transparent"
  Text{anchors.centerIn:parent;text:"−";font.pixelSize:15;color:control.down.indicator.enabled?Theme.secondary:Theme.disabled}
 }
 background:Rectangle{color:Theme.field;border.color:control.axisColor!=="transparent"?control.axisColor:control.activeFocus?Theme.accent:Theme.border;border.width:1}
 contentItem:TextInput {
  id:input
  z:2;padding:6;clip:width<implicitWidth
  text:control.displayText;font:control.font
  selectionColor:control.palette.highlight;selectedTextColor:control.palette.highlightedText
  horizontalAlignment:Qt.AlignHCenter;verticalAlignment:Qt.AlignVCenter
  readOnly:!control.editable;validator:control.validator
  inputMethodHints:Qt.ImhNoPredictiveText;selectByMouse:true
  property bool invalid:activeFocus&&text.length>0&&!isFinite(Arithmetic.calculate(text))
  color:invalid?Theme.invalid:control.enabled?Theme.text:Theme.disabled
  ToolTip.visible:invalid
  ToolTip.text:qsTr("请输入四则表达式，例如 (256+128)/2；不能除以零")
  onActiveFocusChanged:if(activeFocus)Qt.callLater(function(){if(!mouse.pressed)input.selectAll()})
  Keys.onEscapePressed:{if(control.scrubbing)mouse.finish(true);text=Qt.binding(function(){return control.displayText});focus=false}
  MouseArea {
   id:mouse;anchors.fill:parent;acceptedButtons:Qt.LeftButton;preventStealing:true
   property bool hadFocus:false
   property real startX:0
   property real lastX:0
   property real positionValue:0
   property bool cancelled:false
   property int startValue:0
   property int cancelValue:0
   property int anchor:0
   property bool selectText:false
   property bool doubleTap:false
   property bool dragged:false
   cursorShape:selectText?Qt.IBeamCursor:Qt.SizeHorCursor
   onPressed:function(e){
    doubleTap=false;dragged=false;cancelled=false
    hadFocus=input.activeFocus
    lastX=startX=e.x
    cancelValue=control.value
    const parse=control.valueFromText
    startValue=typeof parse==="function" ? parse.call(control,input.text,control.locale) : control.value
    positionValue=startValue
    anchor=input.positionAt(e.x,e.y)
    selectText=!control.variableDrag && !!(e.modifiers & Qt.ShiftModifier)
   }
   onPositionChanged:function(e){
    if(!pressed||cancelled)return
    if(!selectText&&Math.abs(e.x-startX)>4&&!control.scrubbing){dragged=true;control.scrubbing=true;control.scrubStarted();input.forceActiveFocus()}
    if(control.scrubbing){
     // Apply the new sensitivity only to motion since the previous event.
     const rate=!control.variableDrag?1:(e.modifiers&Qt.ShiftModifier) ? 0.1 : (e.modifiers&Qt.ControlModifier)?10:1
     positionValue=Math.max(control.from,Math.min(control.to,positionValue+(e.x-lastX)*control.dragStep*rate/3))
     lastX=e.x
     control.commitDrag(Math.round(positionValue/control.dragQuantum)*control.dragQuantum)
    }
    else if(selectText&&Math.abs(e.x-startX)>3)input.select(anchor,input.positionAt(e.x,e.y))
   }
   function finish(cancel){
    if(!control.scrubbing)return
    if(cancel){cancelled=true;control.commitDrag(cancelValue)}
    control.scrubbing=false;control.scrubFinished(cancel)
    input.deselect();input.focus=false;control.focus=false
    if(control.returnFocusTarget)control.returnFocusTarget.forceActiveFocus()
   }
   onReleased:function(e){
    if(control.scrubbing){finish(false);return}
    if(dragged)return // Escape may already have finished and returned focus.
    if(selectText&&Math.abs(e.x-startX)>3)return
    if(doubleTap){input.selectAll();return}
    input.forceActiveFocus()
    if(!hadFocus)Qt.callLater(function(){input.selectAll()})
    else if(Math.abs(e.x-startX)<3){input.deselect();input.cursorPosition=input.positionAt(e.x,e.y)}
   }
   onDoubleClicked:{doubleTap=true;input.selectAll()}
   onCanceled:finish(true)
  }
  Text{text:"⋮";x:3;anchors.verticalCenter:parent.verticalCenter;color:Theme.muted;font.pixelSize:10}
 }
}
