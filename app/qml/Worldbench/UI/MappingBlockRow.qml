import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

ColumnLayout {
    id: root
    property string block: ""
    property var details: ({})
    property string thumbnail: ""
    property bool removable: false
    signal pickRequested()
    signal stateRequested()
    signal removeRequested()
    spacing: Theme.rowGap
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.rowGap
        WorkbenchButton {
            objectName: root.objectName+"Pick"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            implicitHeight: root.block ? 52 : Theme.controlHeight
            leftPadding: 6
            rightPadding: 6
            text: root.block ? root.details.title || root.block.split("[")[0] : qsTr("选择方块…")
            ToolTip.visible: hovered && !!root.block
            ToolTip.text: root.block
            ToolTip.delay: Theme.helpDelay
            onClicked: root.pickRequested()
            contentItem: RowLayout {
                spacing: 8
                Image {
                    visible: !!root.block && !!root.thumbnail
                    Layout.preferredWidth: 38
                    Layout.preferredHeight: 38
                    smooth: false
                    source: root.thumbnail
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 2
                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        color: Theme.text
                        elide: Text.ElideRight
                        text: root.block ? root.details.title || root.block.split("[")[0] : qsTr("选择方块…")
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        visible: !!root.block
                        color: Theme.muted
                        font.pixelSize: Theme.smallFontSize
                        elide: Text.ElideMiddle
                        text: root.block
                    }
                }
                Label { text: "▾"; color: Theme.secondary }
            }
        }
        WorkbenchIconButton {
            objectName: root.objectName+"Remove"
            visible: root.removable
            glyph: "trash"
            hint: qsTr("移除混合方块")
            focusPolicy: Qt.StrongFocus
            onClicked: root.removeRequested()
        }
    }
    RowLayout {
        visible: !!root.details.options?.length
        Layout.fillWidth: true
        Label {
            text: qsTr("方块状态")
            color: Theme.secondary
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            elide: Text.ElideRight
        }
        WorkbenchButton {
            objectName: root.objectName+"State"
            Layout.preferredWidth: 132
            Layout.minimumWidth: 0
            text: (root.block.includes("[") ? qsTr("自定义状态") : qsTr("默认状态"))+"  ▾"
            onClicked: root.stateRequested()
        }
    }
}
