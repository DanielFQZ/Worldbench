import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import "Theme.js" as Theme
import "Arithmetic.js" as Arithmetic

// Only the leading overrides are stored. Removing the last overrides
// restores the inherited style without changing the global controls.
ColumnLayout {
    id: root
    required property var bands
    required property var styles
    property int defaultStyle: 0
    property int limit: 16
    readonly property int count: bands.length
    signal editRequested(var nextBands)
    spacing: Theme.rowGap

    function change(i, style, amplitude) {
        if (i < 0 || i >= count || style < 0 || style >= styles.length ||
            amplitude < 0 || amplitude > 4 || !Number.isFinite(amplitude)) return
        if (bands[i][0] === style && bands[i][1] === amplitude) return
        const next = bands.slice()
        next[i] = [style, amplitude]
        editRequested(next)
    }
    RowLayout {
        Layout.fillWidth: true
        Label {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            color: Theme.secondary
            elide: Text.ElideRight
            text: qsTr("逐层风格与振幅")
        }
        WorkbenchIconButton {
            objectName: "octaveAdd"
            glyph: "partitionAdd"
            enabled: root.count < root.limit && root.styles.length > 0
            hint: qsTr("从第一层起依次指定风格与振幅")
            onClicked: root.editRequested(root.bands.concat([[root.defaultStyle, 1]]))
        }
        WorkbenchIconButton {
            objectName: "octaveRemove"
            glyph: "trash"
            enabled: root.count > 0
            hint: qsTr("末层恢复继承")
            onClicked: root.editRequested(root.bands.slice(0, -1))
        }
    }
    Repeater {
        model: root.count
        delegate: RowLayout {
            id: row
            required property int index
            readonly property var pair: root.bands[index] || [0, 1]
            Layout.fillWidth: true
            spacing: Theme.rowGap
            Label {
                text: String(row.index + 1)
                color: Theme.secondary
            }
            WorkbenchComboBox {
                objectName: "octaveStyle" + row.index
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                model: root.styles
                currentIndex: row.pair[0]
                Accessible.name: qsTr("第 %1 层风格").arg(row.index + 1)
                onActivated: i => root.change(row.index, i, row.pair[1])
            }
            WorkbenchSpinBox {
                objectName: "octaveGain" + row.index
                Layout.preferredWidth: 80
                compact: true
                from: 0; to: 4000; stepSize: 10; dragStep: 5
                value: Math.round(row.pair[1] * 1000)
                Accessible.name: qsTr("第 %1 层振幅").arg(row.index + 1)
                textFromValue: v => String(v / 1000)
                valueFromText: t => {
                    const n = Arithmetic.calculate(t)
                    return Number.isFinite(n) ? Math.max(0, Math.min(4000, Math.round(n * 1000))) : value
                }
                onValueModified: if (!scrubbing) root.change(row.index, row.pair[0], value / 1000)
                onScrubFinished: cancelled => { if (!cancelled) root.change(row.index, row.pair[0], value / 1000) }
            }
        }
    }
}
