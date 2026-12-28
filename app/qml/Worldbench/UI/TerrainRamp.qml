import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "Theme.js" as Theme

// RGB stops are supplied by the graph. A drag changes only the local preview
// until release, giving the host a single transaction and a single undo step.
ColumnLayout {
    id: ramp
    required property var stops
    property string targetId
    property int selected: 0
    property var moving: null
    readonly property var points: moving || stops
    readonly property int index: Math.max(0, Math.min(selected, points.length - 1))
    readonly property var activePoint: points[index] || [0, 0]
    signal editRequested(var nextStops)
    spacing: Theme.rowGap
    function reset() {
        moving = null
        if (picker.visible) picker.close()
    }
    onTargetIdChanged: { reset(); selected = 0 }
    onStopsChanged: reset()
    function hex(rgb) { return "#" + Number(rgb).toString(16).padStart(6, "0").toUpperCase() }
    function recolor(rgb) {
        if (rgb === activePoint[1]) return
        const a = stops.slice()
        a[index] = [activePoint[0], rgb]
        editRequested(a)
    }
    function relocate(t) {
        const a = stops.slice()
        const low = index ? a[index - 1][0] + .001 : 0
        const high = index + 1 < a.length ? a[index + 1][0] - .001 : 1
        if (low > high) return a
        a[index] = [Math.max(low, Math.min(high, Math.round(t * 1000) / 1000)), activePoint[1]]
        return a
    }
    function addPoint() {
        if (stops.length >= 16) return
        const a = stops.slice()
        let at = index + 1
        if (at === a.length || a[at][0] - a[at - 1][0] < .002) {
            at = 1
            for (let i = 2; i < a.length; ++i)
                if (a[i][0] - a[i - 1][0] > a[at][0] - a[at - 1][0]) at = i
        }
        const l = a[at - 1], r = a[at]
        const midpoint = (l[0] + r[0]) / 2
        if (midpoint <= l[0] || midpoint >= r[0]) return
        let rgb = 0
        for (const shift of [0, 8, 16])
            rgb |= Math.round((((l[1] >> shift) & 255) + ((r[1] >> shift) & 255)) / 2) << shift
        a.splice(at, 0, [midpoint, rgb])
        editRequested(a)
        selected = at
    }
    function removePoint() {
        if (stops.length <= 2) return
        const a = stops.slice()
        a.splice(index, 1)
        editRequested(a)
        selected = Math.min(selected, a.length - 1)
    }
    ColorDialog {
        id: picker
        options: ColorDialog.DontUseNativeDialog
        title: qsTr("选择色点颜色")
        onAccepted: ramp.recolor(parseInt(selectedColor.toString().slice(-6), 16))
    }
    Item {
        id: track
        Layout.fillWidth: true
        implicitHeight: 34
        Canvas {
            id: strip
            anchors.fill: parent
            anchors.margins: 5
            anchors.bottomMargin: 10
            property var dataSet: ramp.points
            onDataSetChanged: requestPaint()
            onWidthChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const grad = ctx.createLinearGradient(0, 0, width, 0)
                for (const stop of dataSet) grad.addColorStop(stop[0], ramp.hex(stop[1]))
                ctx.fillStyle = grad
                ctx.fillRect(0, 0, width, height)
            }
        }
        Repeater {
            model: ramp.points.length
            delegate: Rectangle {
                required property int index
                readonly property var point: ramp.points[index] || [0, 0]
                width: 10; height: 13; radius: Theme.radius
                x: point[0] * strip.width
                y: track.height - height
                color: ramp.hex(point[1])
                border.color: index === ramp.index ? Theme.accent : Theme.text
                border.width: index === ramp.index ? 2 : 1
                z: index === ramp.index ? 1 : 0
            }
        }
        MouseArea {
            anchors.fill: parent
            preventStealing: true
            z: 2
            cursorShape: Qt.PointingHandCursor
            property int dragIndex: -1
            property string owner
            function ratio(x) { return (x - strip.x) / Math.max(1, strip.width) }
            onPressed: mouse => {
                const t = ratio(mouse.x)
                let ix = 0
                for (let i = 1; i < ramp.points.length; ++i)
                    if (Math.abs(t - ramp.points[i][0]) < Math.abs(t - ramp.points[ix][0])) ix = i
                ramp.selected = ix
                dragIndex = ix
                owner = ramp.targetId
            }
            onPositionChanged: mouse => {
                if (pressed && owner === ramp.targetId && dragIndex === ramp.index)
                    ramp.moving = ramp.relocate(ratio(mouse.x))
            }
            onReleased: {
                const a = ramp.moving
                ramp.moving = null
                if (a && owner === ramp.targetId && dragIndex === ramp.index &&
                        a[dragIndex][0] !== ramp.activePoint[0]) ramp.editRequested(a)
                dragIndex = -1
            }
            onCanceled: { ramp.moving = null; dragIndex = -1 }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 3
        WorkbenchButton {
            objectName: "rampSwatch"
            implicitWidth: 30
            leftPadding: 4; rightPadding: 4
            Accessible.name: picker.title
            contentItem: Rectangle { color: ramp.hex(ramp.activePoint[1]); radius: Theme.radius }
            onClicked: { picker.selectedColor = ramp.hex(ramp.activePoint[1]); picker.open() }
        }
        WorkbenchTextField {
            objectName: "rampHex"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: ramp.hex(ramp.activePoint[1])
            maximumLength: 7
            Accessible.name: picker.title
            property string owner
            property int targetIndex
            onTextEdited: { owner = ramp.targetId; targetIndex = ramp.index }
            onEditingFinished: {
                if (owner === ramp.targetId && targetIndex === ramp.index && /^#?[a-f0-9]{6}$/i.test(text))
                    ramp.recolor(parseInt(text.replace("#", ""), 16))
                text = Qt.binding(() => ramp.hex(ramp.activePoint[1]))
            }
        }
        WorkbenchIconButton {
            objectName: "rampAdd"
            glyph: "partitionAdd"; hint: qsTr("插入色点")
            enabled: ramp.stops.length < 16
            onClicked: ramp.addPoint()
        }
        WorkbenchIconButton {
            objectName: "rampRemove"
            glyph: "trash"; hint: qsTr("移除色点")
            enabled: ramp.stops.length > 2
            onClicked: ramp.removePoint()
        }
    }
    RowLayout {
        Layout.fillWidth: true
        Label {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            elide: Text.ElideRight
            color: Theme.secondary
            text: qsTr("位置 % · %1/%2").arg(ramp.index + 1).arg(ramp.points.length)
        }
        WorkbenchSpinBox {
            objectName: "rampPosition"
            Layout.preferredWidth: 100
            from: 0; to: 1000; stepSize: 5
            value: Math.round(ramp.activePoint[0] * 1000)
            textFromValue: v => String(v / 10)
            valueFromText: t => Math.round(Number(t) * 10)
            onValueModified: if (!scrubbing) ramp.editRequested(ramp.relocate(value / 1000))
            onScrubFinished: cancelled => { if (!cancelled) ramp.editRequested(ramp.relocate(value / 1000)) }
        }
    }
}
