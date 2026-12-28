import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "Theme.js" as Theme

// Three opaque RGB24 swatches. The host owns the values and commits one edit
// per confirmed change, including when an external undo updates the palette.
ColumnLayout {
    id: terrainPaint
    required property var colors
    property string targetId: ""
    signal editRequested(string key, int rgb)
    spacing: Theme.rowGap

    function hex(rgb) {
        return "#" + (Number(rgb) & 0xffffff).toString(16).padStart(6, "0").toUpperCase()
    }
    function submit(target, key, original, input) {
        if (target !== targetId || colors[key] !== original || !/^#?[a-f0-9]{6}$/i.test(input))
            return
        const rgb = parseInt(input.replace("#", ""), 16)
        if (rgb !== original) editRequested(key, rgb)
    }
    onTargetIdChanged: if (picker.visible) picker.close()
    ColorDialog {
        id: picker
        property string owner
        property string key
        property int original
        options: ColorDialog.DontUseNativeDialog
        onAccepted: terrainPaint.submit(owner, key, original, selectedColor.toString())
    }

    component ColorRow: RowLayout {
        id: row
        required property string key
        required property string label
        readonly property int rgb: terrainPaint.colors[key] ?? 0
        Layout.fillWidth: true
        spacing: Theme.rowGap
        WorkbenchButton {
            id: swatch
            objectName: "terrainSwatch_" + row.key
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            leftPadding: 5
            rightPadding: 5
            text: row.label
            Accessible.name: row.label + " " + terrainPaint.hex(row.rgb)
            ToolTip.visible: hovered
            ToolTip.delay: Theme.helpDelay
            ToolTip.text: qsTr("选择%1颜色").arg(row.label)
            contentItem: RowLayout {
                spacing: Theme.rowGap
                Rectangle {
                    implicitHeight: 18
                    implicitWidth: 30
                    color: terrainPaint.hex(row.rgb)
                    border.color: Theme.divider
                    radius: Theme.radius
                }
                Label {
                    text: row.label
                    elide: Text.ElideRight
                    color: Theme.text
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                }
            }
            onClicked: {
                picker.owner = terrainPaint.targetId
                picker.key = row.key
                picker.original = row.rgb
                picker.title = ToolTip.text
                picker.selectedColor = terrainPaint.hex(row.rgb)
                picker.open()
            }
        }
        WorkbenchTextField {
            objectName: "terrainHex_" + row.key
            Layout.preferredWidth: 90
            maximumLength: 7
            Accessible.name: row.label + " RGB"
            text: terrainPaint.hex(row.rgb)
            property string owner
            property int original
            property bool edited: false
            onTextEdited: {
                if (!edited) {
                    owner = terrainPaint.targetId
                    original = row.rgb
                    edited = true
                }
            }
            onEditingFinished: {
                if (!edited) return
                edited = false
                terrainPaint.submit(owner, row.key, original, text)
                text = Qt.binding(() => terrainPaint.hex(row.rgb))
            }
            readonly property bool invalid: edited && !/^#?[a-f0-9]{6}$/i.test(text)
            color: invalid ? Theme.invalid : Theme.text
            ToolTip.visible: activeFocus && invalid
            ToolTip.text: qsTr("请填写六位十六进制色值")
        }
    }
    ColorRow { key: "colorA"; label: qsTr("草地") }
    ColorRow { key: "colorB"; label: qsTr("碎石") }
    ColorRow { key: "colorC"; label: qsTr("岩石") }
}
