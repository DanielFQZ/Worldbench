pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import "Theme.js" as Theme

// All clicks go through the viewport, including navigation shortcuts and
// click-through. Keep the delegates alive while the camera and preview move.
Item {
    id: root
    objectName: "volumePolygon"
    required property var view
    property var overlay: ({})
    readonly property var handles: overlay.handles || []
    readonly property var inserts: overlay.inserts || []
    readonly property var heights: overlay.heights || []
    readonly property bool moving: view?.gizmoMode === 0
    readonly property color ink: overlay.invalid ? Theme.warning : overlay.material ? "#ffc66c" : "#71e2bd"
    // Numeric Repeater models rebuild every delegate when the count changes.
    // Append only the extra slots and reuse them on subsequent camera moves.
    ListModel { id: vertexSlots }
    ListModel { id: insertSlots }
    readonly property int handleCount: handles.length
    readonly property int insertCount: inserts.length
    onHandleCountChanged: {
        while (vertexSlots.count < handleCount) vertexSlots.append({slot: vertexSlots.count})
    }
    onInsertCountChanged: {
        while (insertSlots.count < insertCount) insertSlots.append({slot: insertSlots.count})
    }
    clip: true

    function refresh() {
        if (view && visible) overlay = view.volumePolygonOverlay()
    }
    Connections {
        target: root.view
        function onIconProjectionChanged() { root.refresh() }
        function onVolumePreviewChanged() { root.refresh() }
    }
    Component.onCompleted: refresh()
    onMovingChanged: refresh()
    onVisibleChanged: refresh()
    onWidthChanged: refresh()
    onHeightChanged: refresh()

    component ControlPoint: Rectangle {
        id: grip
        required property var point
        required property string hint
        property int pointer: Qt.OpenHandCursor
        x: (point?.x || 0) - width/2
        y: (point?.y || 0) - height/2
        color: hover.hovered ? "#375669" : "#ec172832"
        border.color: root.ink
        HoverHandler { id: hover; cursorShape: grip.pointer }
        ToolTip.visible: hover.hovered && !root.overlay.dragging
        ToolTip.text: hint
        ToolTip.delay: 360
        Accessible.name: hint
    }
    Repeater {
        model: vertexSlots
        delegate: ControlPoint {
            required property int index
            visible: index < root.handleCount
            point: visible ? root.handles[index] : null
            objectName: visible ? "volumeVertex_" + point?.index : ""
            width: 13; height: 13; radius: 7; border.width: 2
            hint: root.overlay.count > 3 ? qsTr("拖动顶点 · Shift + 单击删除") : qsTr("拖动顶点 · 至少保留三个顶点")
        }
    }
    Repeater {
        model: insertSlots
        delegate: ControlPoint {
            required property int index
            visible: index < root.insertCount
            point: visible ? root.inserts[index] : null
            objectName: visible ? "volumeInsert_" + point?.index : ""
            width: 17; height: 17; radius: 4
            hint: qsTr("单击或拖动以插入顶点")
            pointer: Qt.PointingHandCursor
            WorkbenchGlyph { anchors.centerIn: parent; width: 16; height: 16; kind: "partitionAdd"; ink: root.ink }
        }
    }
    Repeater {
        model: 2
        delegate: ControlPoint {
            id: badge
            required property int index
            point: root.heights[index]
            readonly property bool upper: point?.index === 1
            visible: !!point
            objectName: visible ? (upper ? "volumeUpper" : "volumeLower") : ""
            hint: upper ? qsTr("上下拖动调整范围上界") : qsTr("上下拖动调整范围下界")
            pointer: Qt.SizeVerCursor
            width: 68; height: 22; radius: 4
            WorkbenchGlyph {
                anchors.left: parent.left; anchors.leftMargin: 4; anchors.verticalCenter: parent.verticalCenter
                width: 15; height: 15; ink: root.ink
                kind: badge.upper ? "up" : "down"
            }
            Text {
                anchors.left: parent.left; anchors.leftMargin: 21; anchors.right: parent.right; anchors.rightMargin: 4
                anchors.verticalCenter: parent.verticalCenter
                color: Theme.text; font.pixelSize: 11; minimumPixelSize: 8; fontSizeMode: Text.HorizontalFit
                text: "Y " + Math.round(badge.point?.value ?? 0)
                horizontalAlignment: Text.AlignHCenter
            }
        }
    }
    Label {
        visible: !!root.overlay.invalid
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: 12
        text: qsTr("轮廓无效 · 松手取消本次调整")
        color: Theme.warning; padding: 7
        background: Rectangle { color: "#e6192229"; radius: 4 }
    }
}
