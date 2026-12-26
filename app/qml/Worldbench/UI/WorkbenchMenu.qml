import QtQuick
import QtQuick.Controls
Menu {
 id:control
 // Place dock menus outside the panel whenever either side can fit.
 function popupBeside(panel, y) {
     const overlay = panel.Overlay.overlay
     if (!overlay) { popup(); return }
     const pos = panel.mapToItem(overlay,0,y)
     const gap = 8
     const right = pos.x + panel.width + gap
     const left = pos.x - width - gap
     const x = left >= 0 ? left : right+width<=overlay.width ? right : Math.max(0,left)
     popup(overlay,x,Math.max(0,Math.min(pos.y,overlay.height-implicitHeight-gap)))
 }
 implicitWidth:300
 padding:4
 background:MenuSurface {}
 delegate:ContextAction {}
}
