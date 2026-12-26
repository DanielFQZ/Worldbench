import QtQuick
import QtQuick.Controls
Menu {
 id:control
 implicitWidth:300
 padding:4
 background:MenuSurface {}
 delegate:ContextAction {}
}
