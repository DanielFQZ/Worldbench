import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import "Theme.js" as Theme
import "Arithmetic.js" as Arithmetic

RowLayout {
    id: root
    property real weight: 1
    property int minimum: 0
    signal edited(real weight)
    spacing: Theme.rowGap
    Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        text: qsTr("混合权重")
        color: root.enabled ? Theme.secondary : Theme.disabled
        elide: Text.ElideRight
    }
    WorkbenchSpinBox {
        id: editor
        objectName: "candidateWeight"
        Layout.preferredWidth: 126
        Layout.minimumWidth: 84
        Layout.maximumWidth: 126
        Layout.fillWidth: true
        compact: width < 100
        variableDrag: true
        readonly property int factor: root.weight <= 2000000 ? 1000 : 1
        from: root.minimum
        to: Math.min(2000000000, factor * 1000000000)
        value: Math.round(root.weight * factor)
        stepSize: factor === 1 ? 1 : 100
        dragStep: factor === 1 ? 1 : 50
        textFromValue: function(n) { return String(n / factor) }
        valueFromText: function(s) {
            const parsed = Arithmetic.calculate(s)
            return isFinite(parsed) ? Math.round(Math.max(0,Math.min(to / factor,parsed)) * factor) : value
        }
        function commit(n) {
            if (n !== Math.round(root.weight * factor)) root.edited(n / factor)
        }
        onValueEdited: (n,preview) => { if (!preview) commit(n) }
        onScrubFinished: cancelled => { if (!cancelled) commit(value) }
    }
    WorkbenchIconButton {
        objectName: "resetCandidateWeight"
        glyph: "applySelection"
        hint: qsTr("恢复默认权重")
        enabled: root.weight !== 1
        focusPolicy: Qt.StrongFocus
        onClicked: root.edited(1)
    }
}
