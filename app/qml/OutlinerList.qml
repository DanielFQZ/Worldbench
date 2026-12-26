import QtQuick
import QtQuick.Controls

ListView {
    id: list
    property string anchorId: ""
    // Resolve a stable ID against the current, visible order after folding or sorting.
    function rangeTo(order, id, fallback) {
        let a=order.indexOf(anchorId)
        if (a<0) {
            anchorId=order.includes(fallback) ? fallback : id
            a=order.indexOf(anchorId)
        }
        const b=order.indexOf(id)
        if(a<0 || b<0)return [id]
        return a<=b ? order.slice(a,b+1) : order.slice(b,a+1).reverse()
    }
    clip: true
    interactive: false
    boundsBehavior: Flickable.StopAtBounds
    currentIndex: -1
    readonly property real rowWidth: Math.max(0, width - Math.max(14, rail.width + 4))
    ScrollBar.vertical: WorkbenchScrollBar { id: rail }
    function scrollTo(y) {
        contentY = Math.max(originY, Math.min(originY + Math.max(0, contentHeight - height), y))
    }
    function clampScroll() {
        if (contentHeight >= 0) scrollTo(contentY)
    }
    onOriginYChanged: Qt.callLater(clampScroll)
    onHeightChanged: Qt.callLater(clampScroll)
    onContentHeightChanged: Qt.callLater(clampScroll)
    WheelHandler {
        target: null
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: event => {
            list.cancelFlick()
            list.scrollTo(list.contentY - (event.pixelDelta.y || event.angleDelta.y / 3))
            event.accepted = true
        }
    }
}
