import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import "Theme.js" as Theme

ColumnLayout {
    id: root
    property var rows: []
    property int current: -1
    property var toneFor: null
    property var materialFor: null
    property bool resourceMatch: false
    property var thumbnailFor: null
    property int resourceRevision: 0
    signal picked(int index)
    spacing: Theme.rowGap
    function hex(rgb) { return "#" + Number(rgb).toString(16).padStart(6,"0").toUpperCase() }
    function reveal() {
        if (current >= 0 && current < list.count) list.positionViewAtIndex(current,ListView.Contain)
    }
    onCurrentChanged: Qt.callLater(reveal)
    RowLayout {
        Layout.fillWidth: true
        Layout.rightMargin: 14
        spacing: Theme.rowGap
        Label { Layout.minimumWidth: 36; Layout.maximumWidth: 36; text: "#"; color: Theme.muted; horizontalAlignment: Text.AlignHCenter }
        Label { Layout.minimumWidth: 60; Layout.maximumWidth: 60; text: root.resourceMatch ? qsTr("原设色") : qsTr("目标色"); elide: Text.ElideRight; color: Theme.secondary }
        Label { Layout.minimumWidth: 60; Layout.maximumWidth: 60; text: qsTr("片区色"); elide: Text.ElideRight; color: Theme.secondary }
        Label { Layout.fillWidth: true; Layout.minimumWidth: 0; text: qsTr("方块"); elide: Text.ElideRight; color:Theme.secondary }
    }
    ListView {
        id: list
        objectName: "mappingRows"
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        model: root.rows.length
        currentIndex: root.current
        boundsBehavior: Flickable.StopAtBounds
        keyNavigationEnabled: false
        Keys.onDownPressed: if (currentIndex+1 < count) root.picked(currentIndex+1)
        Keys.onUpPressed: if (currentIndex > 0) root.picked(currentIndex-1)
        ScrollBar.vertical: WorkbenchScrollBar {}
        delegate: WorkbenchButton {
            id: sample
            required property int index
            readonly property var row: root.rows[index] || {}
            readonly property string block: row.block || ""
            readonly property var material: {
                root.resourceRevision
                if (root.materialFor && block) return root.materialFor(row)
                return {color:root.toneFor && block ? root.toneFor(block) : "#808080",fallback:false}
            }
            readonly property string actual: material.color
            readonly property string target: {
                root.resourceRevision
                if (row.color !== undefined) return root.hex(row.color)
                return root.toneFor && block ? root.toneFor(block) : actual
            }
            objectName: "mappingRow_" + index
            width: Math.max(0,list.width-14)
            height: 48
            flat: true
            checked: index === root.current
            leftPadding: 0
            rightPadding: 0
            focusPolicy: Qt.ClickFocus
            Accessible.name: target + " → " + block
            ToolTip.visible: hovered
            ToolTip.delay: Theme.helpDelay
            ToolTip.text: Accessible.name + " · " + qsTr("片区色") + " " + actual +
                          (material.fallback ? " · " + qsTr("含备用颜色") : "")
            onClicked: { root.picked(index); list.forceActiveFocus() }
            contentItem: RowLayout {
                spacing: Theme.rowGap
                Label {
                    Layout.minimumWidth: 36
                    Layout.maximumWidth: 36
                    color: sample.material.fallback ? Theme.warning : sample.checked ? Theme.text : Theme.muted
                    text: (sample.index+1) + (sample.material.fallback ? "*" : "")
                    horizontalAlignment: Text.AlignHCenter
                }
                Repeater {
                    model: [sample.target, sample.actual]
                    delegate: ColumnLayout {
                        required property string modelData
                        Layout.minimumWidth: 60
                        Layout.maximumWidth: 60
                        spacing: 2
                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 18; radius: Theme.radius; color: parent.modelData; border.color: Theme.divider }
                        Label { text: parent.modelData; color: Theme.secondary; font.pixelSize: Theme.smallFontSize }
                    }
                }
                Image {
                    Layout.minimumWidth: 32
                    Layout.maximumWidth: 32
                    Layout.preferredHeight: 32
                    visible: root.width >= 260
                    fillMode: Image.PreserveAspectFit
                    smooth: false
                    source: {
                        root.resourceRevision
                        return visible && root.thumbnailFor && sample.block ? root.thumbnailFor(sample.block) : ""
                    }
                }
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    elide: Text.ElideMiddle
                    color: Theme.text
                    text: sample.block.replace("minecraft:","") +
                          (sample.row.mixture ? " +" + (sample.row.mixture.length-1) : "")
                }
            }
        }
    }
}
