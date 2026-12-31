import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import "Theme.js" as Theme

Item {
    id: root
    property var rows: []
    property int current: -1
    property var toneFor: null
    property var materialFor: null
    property bool resourceMatch: false
    property var thumbnailFor: null
    property int resourceRevision: 0
    property int arrangement: 0
    property int filterMode: 0
    property bool editable: true
    property string targetId: ""
    signal picked(int index)
    signal assignRequested(int index)
    signal addRequested()
    signal deleteRequested(int index)
    readonly property int mappedCount: rows.filter(r=>!!r.block).length
    readonly property var colours: {
        resourceRevision
        return rows.map(r=>r.color!==undefined ? r.color :
            parseInt(((r.block && toneFor ? toneFor(r.block) : "") || "#808080").slice(1),16))
    }
    // Work entirely in original row indices. A block (and even its colour)
    // can appear more than once. Changing the view never edits the palette.
    readonly property var order: {
        const indices=[]
        for (let i=0;i<rows.length;++i)
            if (!filterMode || (filterMode===1 ? !rows[i].block : !!rows[i].block)) indices.push(i)
        if (arrangement!==0 || indices.length<2) return indices
        const rgb=colours
        const ordered=[]
        let next=0
        for (let i=1;i<indices.length;++i)
            if (rgb[indices[i]]<rgb[indices[next]]) next=i
        while (indices.length) {
            const origin=indices.splice(next,1)[0]
            ordered.push(origin)
            const a=rgb[origin]
            let best=Infinity
            for (let i=0;i<indices.length;++i) {
                const b=rgb[indices[i]]
                const r=(a>>16)-(b>>16),g=((a>>8)&255)-((b>>8)&255),bl=(a&255)-(b&255)
                const d=r*r+g*g+bl*bl
                if (d<best) {best=d;next=i}
            }
        }
        return ordered
    }
    readonly property int displayIndex: order.indexOf(current)
    function hex(rgb) { return "#" + Number(rgb).toString(16).padStart(6,"0").toUpperCase() }
    function reveal() {
        if (displayIndex>=0 && displayIndex<grid.count)
            grid.positionViewAtIndex(displayIndex,GridView.Contain)
    }
    onDisplayIndexChanged: Qt.callLater(reveal)
    onOrderChanged: {
        if (menu && menu.visible) menu.close()
        Qt.callLater(reveal)
    }
    onTargetIdChanged: if (menu) menu.close()
    function selectAt(i) {
        if (i>=0 && i<order.length) picked(order[i])
    }
    function showMenu(x,y,index) {
        if (!editable) return
        if (index>=0) picked(index)
        menu.row=index
        menu.signature=JSON.stringify([targetId,index,rows[index]])
        menu.popup(root,x,y)
    }
    WorkbenchMenu {
        id: menu
        objectName: "mappingContext"
        property int row: -1
        property string signature
        implicitWidth: 202
        ContextAction {
            objectName: "mappingContextAdd"
            glyph: "mappingPlus"
            text: qsTr("添加颜色…")
            enabled: root.editable && root.rows.length<256
            onTriggered: root.addRequested()
        }
        ContextAction {
            objectName: "mappingContextDelete"
            glyph: "trash"
            included: menu.row>=0
            text: qsTr("删除颜色")
            enabled: root.editable && root.rows.length>0
            onTriggered: if (menu.row>=0 && root.current===menu.row &&
                menu.signature===JSON.stringify([root.targetId,menu.row,root.rows[menu.row]]))
                root.deleteRequested(menu.row)
        }
    }
    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: (point,button)=>{
            const p=point.position
            const pos=grid.contentItem.mapFromItem(root,p)
            const i=grid.indexAt(pos.x,pos.y)
            const cell=i>=0 ? grid.itemAtIndex(i) : null
            const inside=cell && pos.x-cell.x>=4 && pos.x-cell.x<grid.cellWidth-4 &&
                         pos.y-cell.y>=4 && pos.y-cell.y<grid.cellHeight-4
            root.showMenu(p.x,p.y,inside ? root.order[i] : -1)
        }
    }
    Label {
        anchors.centerIn: parent
        width: Math.max(0,parent.width-18)
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        visible: !grid.count
        color: Theme.secondary
        text: !root.rows.length ? qsTr("右键添加颜色，或从场景和资产自动添加。") :
              root.filterMode===1 ? qsTr("所有颜色均已映射") : qsTr("还没有已映射的颜色")
    }
    GridView {
        id: grid
        objectName: "mappingRows"
        readonly property var order: root.order
        anchors.fill: parent
        clip: true
        readonly property int columns: Math.max(1,Math.round((width-10)/80))
        cellWidth: Math.max(1,Math.floor((width-10)/columns))
        cellHeight: cellWidth
        model: order.length
        boundsBehavior: Flickable.StopAtBounds
        currentIndex: root.displayIndex
        keyNavigationEnabled: false
        Keys.onDownPressed: root.selectAt(currentIndex+columns)
        Keys.onUpPressed: root.selectAt(currentIndex-columns)
        Keys.onLeftPressed: root.selectAt(currentIndex-1)
        Keys.onRightPressed: root.selectAt(currentIndex+1)
        Keys.onMenuPressed: if (currentItem) root.showMenu(currentItem.x+10,currentItem.y-contentY+10,root.current)
        Keys.onReturnPressed: if (root.current>=0 && root.editable) root.assignRequested(root.current)
        ScrollBar.vertical: WorkbenchScrollBar {}
        delegate: Item {
            id: cell
            required property int index
            readonly property int sourceIndex: root.order[index] ?? -1
            readonly property var row: root.rows[sourceIndex] || {}
            readonly property string block: row.block || ""
            readonly property string target: root.hex(root.colours[sourceIndex] ?? 0)
            readonly property bool selected: sourceIndex===root.current
            readonly property var material: {
                root.resourceRevision
                return block && root.materialFor ? root.materialFor(row) : ({})
            }
            width: grid.cellWidth
            height: grid.cellHeight
            WorkbenchButton {
                id: tile
                objectName: "mappingRow_"+cell.sourceIndex
                anchors.fill: parent
                anchors.margins: 4
                padding: 0
                leftPadding: 0
                rightPadding: 0
                focusPolicy: Qt.ClickFocus
                Accessible.name: cell.target+" · "+(cell.block || qsTr("待映射"))
                ToolTip.visible: hovered && !menu.visible
                ToolTip.delay: Theme.helpDelay
                ToolTip.text: Accessible.name+(cell.material.color ? " · "+qsTr("片区色")+" "+cell.material.color : "")+
                              (cell.material.fallback ? " · "+qsTr("含备用颜色") : "")
                onClicked: {root.picked(cell.sourceIndex);grid.forceActiveFocus()}
                background: Rectangle {
                    radius: Theme.radius
                    color: cell.target
                    border.color: tile.hovered ? Theme.text : Qt.rgba(1,1,1,.12)
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -3
                        radius: Theme.radius+2
                        color: "transparent"
                        border.color: Theme.accent
                        border.width: 2
                        visible: cell.selected
                    }
                }
                contentItem: Item {
                    Rectangle {
                        visible: cell.selected
                        width: 21; height: 21
                        radius: Theme.radius
                        color: Theme.selection
                        Text {anchors.centerIn: parent;text:"✓";color:Theme.text}
                    }
                    Repeater {
                        model: !cell.block ? 0 : Math.min(3,cell.row.mixture?.length||1)
                        delegate: Rectangle {
                            id: preview
                            required property int index
                            readonly property string block: cell.row.mixture?.[index]?.block || cell.block
                            anchors.right: parent.right; anchors.bottom: parent.bottom
                            anchors.margins: 5+index*6
                            z: 3-index
                            width: Math.floor(parent.width*.49)
                            height: width
                            radius: 2
                            color: cell.material.color || Theme.field
                            border.color: Qt.rgba(0,0,0,.52)
                            Image {
                                anchors.fill: parent; anchors.margins: 1
                                smooth: false
                                source: {
                                    root.resourceRevision
                                    return root.thumbnailFor && preview.block ? root.thumbnailFor(preview.block) : ""
                                }
                            }
                        }
                    }
                    WorkbenchButton {
                        objectName: "mappingAssign_"+cell.sourceIndex
                        visible: !cell.block
                        enabled: root.editable
                        anchors.right: parent.right; anchors.bottom: parent.bottom
                        anchors.margins: 5
                        width: 25; height: 25
                        Accessible.name: qsTr("选择方块…")
                        onClicked: {root.picked(cell.sourceIndex);root.assignRequested(cell.sourceIndex)}
                        background: Canvas {
                            onPaint: {
                                const c=getContext("2d")
                                c.reset()
                                c.fillStyle=Qt.rgba(0,0,0,.35)
                                c.fillRect(0,0,width,height)
                                c.strokeStyle=Theme.text
                                c.beginPath()
                                for (let i=0;i<width;i+=5) {
                                    c.moveTo(i,.5);c.lineTo(i+3,.5)
                                    c.moveTo(i,height-.5);c.lineTo(i+3,height-.5)
                                    c.moveTo(.5,i);c.lineTo(.5,i+3)
                                    c.moveTo(width-.5,i);c.lineTo(width-.5,i+3)
                                }
                                c.stroke()
                            }
                        }
                        contentItem: WorkbenchGlyph {kind:"mappingPlus";ink:Theme.text}
                        padding: 4; leftPadding: 4; rightPadding: 4
                    }
                }
            }
        }
    }
}
