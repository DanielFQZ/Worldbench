import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "Theme.js" as Theme

// Keep the same live editor (including draft and scroll state) when moving windows.
Item {
    id: host
    property bool browser: false
    property bool building: false
    property bool canEditParts: false
    property int shortcutRevision: 0
    function shortcut(action) { shortcutRevision; return editor.shortcut(action) }
    signal clipboardRequested(string action)
    readonly property bool typing: !!popup.activeFocusItem && (typeof popup.activeFocusItem.selectAll==="function" ||
        typeof popup.activeFocusItem.inputMethodComposing==="boolean")
    property bool opened: true
    property string title
    property string mode: "home"
    property string candidate: ""
    property point pointer
    property real fraction: browser ? .34 : .53
    property alias primary: base.data
    property alias content: body.data
    readonly property bool floating: mode==="float"
    readonly property bool side: mode==="left" || mode==="right"
    readonly property bool split: opened && !floating && mode!=="home"
    readonly property bool first: mode==="left" || mode==="top"
    readonly property real span: side ? width : height
    readonly property real extent: split ? Math.round(Math.max(0,Math.min(span-170,
        Math.max(Math.min(span*.65, side ? (browser?390:640) : (browser?185:330)),span*fraction)))) : 0
    // Qt can keep a hidden transient window active after it docks. Its
    // shortcuts would then compete with the main window for the same key.
    readonly property bool floatingActive: floating && popup.visible && popup.active
    readonly property bool panelFocused: floating ? floatingActive : frame.activeFocus
    signal placing(string edge)
    signal saveRequested()
    function cancelDrag() {candidate=""}
    function drag(source,point) {
        pointer=source.mapToGlobal(point.x,point.y)
        const p=mapFromGlobal(pointer.x,pointer.y)
        if(p.x<0 || p.y<0 || p.x>width || p.y>height) {candidate="float";return}
        const d=[p.x,width-p.x,p.y,height-p.y]
        const m=Math.min(...d)
        candidate=m<Math.min(128,Math.min(width,height)*.24) ? ["left","right","top","bottom"][d.indexOf(m)] : (mode==="home"?"float":"home")
    }
    function drop() {
        if (!candidate) return
        const target=candidate
        cancelDrag()
        place(target,true)
    }
    function place(edge,fromDrag) {
        placing(edge)
        cancelDrag()
        if (edge==="float") {
            const pos=fromDrag ? pointer : mapToGlobal(50,50)
            popup.x=Math.round(pos.x-(fromDrag?Math.min(180,popup.width/3):0))
            popup.y=Math.round(pos.y-(fromDrag?12:0))
        }
        mode=edge
        if (floating) {popup.show();popup.raise();popup.requestActivate()}
        else popup.hide()
    }
    onOpenedChanged: if(!opened && mode!=="home")place("home")
    Item {
        id:base
        x:host.split && host.first && host.side ? host.extent+5 : 0
        y:host.split && host.first && !host.side ? host.extent+5 : 0
        width:Math.max(0,host.width-(host.split&&host.side?host.extent+5:0))
        height:Math.max(0,host.height-(host.split&&!host.side?host.extent+5:host.browser&&host.mode==="home"?30:0))
        clip:true
    }
    Window {
        id:popup
        objectName:host.objectName+"-window"
        transientParent:host.Window.window
        title:host.title+" — Worldbench"
        flags:Qt.Window | Qt.WindowTitleHint | Qt.WindowSystemMenuHint | Qt.WindowMaximizeButtonHint | Qt.WindowCloseButtonHint
        minimumWidth:host.browser?470:730;minimumHeight:host.browser?235:470
        width:host.browser?825:1060;height:host.browser?420:715
        color:Theme.panel
        onClosing:function(close){close.accepted=false;host.place("home")}
        Shortcut {sequence:host.shortcut("undo");enabled:host.floatingActive&&!host.browser&&(!editor.commandBusy||(!host.building&&editor.canUndoPendingTransform))&&!host.typing
            onActivated:host.building?editor.structureEditor.undo():editor.undo()}
        Shortcut {sequences:[host.shortcut("redo"),host.shortcut("redoAlternate")];enabled:host.floatingActive&&!host.browser&&!editor.commandBusy&&!host.typing
            onActivated:host.building?editor.structureEditor.redo():editor.redo()}
        Instantiator {
            model: ["copyObjects","cutObjects","pasteObjects"]
            delegate: Shortcut {
                required property string modelData
                sequence: host.shortcut(modelData)
                enabled: host.floatingActive && host.canEditParts && !host.typing
                onActivated: host.clipboardRequested(modelData)
            }
        }
        Shortcut {sequence:host.shortcut("save");enabled:host.floatingActive;onActivated:host.saveRequested()}
    }
    FocusScope {
        id:frame
        parent:host.floating ? popup.contentItem : host
        visible:host.opened
        x:host.mode==="right"?host.width-width:0
        y:host.mode==="bottom" || (host.browser && host.mode==="home") ? host.height-height:0
        width:host.floating?popup.width:host.side?host.extent:host.width
        height:host.floating?popup.height:host.split&&!host.side?host.extent:
            host.browser&&host.mode==="home"?host.homeHeight:host.height
        clip:true
        Rectangle {anchors.fill:parent;color:Theme.panel}
        MouseArea {
            anchors.fill:parent;enabled:host.browser && host.mode==="home"
            acceptedButtons:Qt.AllButtons;onWheel:event=>event.accepted=true
        }
        RowLayout {
            id:strip;visible:!host.browser && host.mode!=="home";height:visible?28:0;spacing:1
            anchors {left:parent.left;right:parent.right;top:parent.top}
            Label {
                id:grip;objectName:host.objectName+"-grip"
                Layout.fillWidth:true;Layout.fillHeight:true;Layout.minimumWidth:0
                leftPadding:10;text:host.title;color:Theme.text
                elide:Text.ElideRight;verticalAlignment:Text.AlignVCenter
                MouseArea {
                    anchors.fill:parent;cursorShape:Qt.SizeAllCursor;preventStealing:true
                    property point start
                    onPressed:mouse=>{start=Qt.point(mouse.x,mouse.y)}
                    onPositionChanged:mouse=>{
                        if(pressed && (host.candidate || Math.hypot(mouse.x-start.x,mouse.y-start.y)>6))
                            host.drag(grip,mouse)
                    }
                    onReleased:host.drop()
                    onCanceled:host.cancelDrag()
                    onDoubleClicked:host.place("home")
                }
            }
        }
        Item {
            id:body
            anchors {left:parent.left;right:parent.right;top:strip.bottom;bottom:parent.bottom}
        }
    }
    property real homeHeight: 30
    Rectangle {
        id:handle;visible:host.split;objectName:host.objectName+"-divider"
        x:host.side?(host.first?host.extent:base.width):0
        y:host.side?0:(host.first?host.extent:base.height)
        width:host.side?5:host.width;height:host.side?host.height:5
        color:resize.containsMouse||resize.pressed?Theme.accent:Theme.divider
        MouseArea {
            id:resize;anchors.fill:parent;hoverEnabled:true;preventStealing:true
            cursorShape:host.side?Qt.SplitHCursor:Qt.SplitVCursor
            onPositionChanged:function(mouse){
                if(!pressed)return
                const p=mapToItem(host,mouse.x,mouse.y)
                const f=(host.side?p.x:p.y)/Math.max(1,host.span)
                host.fraction=Math.max(.1,Math.min(.9,host.first?f:1-f))
            }
            onDoubleClicked:host.fraction=host.browser? .34:.53
        }
    }
    Rectangle {
        z:100;visible:!!host.candidate
        x:host.candidate==="right"?parent.width*.5:0;y:host.candidate==="bottom"?parent.height*.5:0
        width:parent.width*(["left","right"].includes(host.candidate)? .5:1)
        height:parent.height*(["top","bottom"].includes(host.candidate)? .5:1)
        color:"#334d96e8";border.color:Theme.accent;border.width:2
        Label {anchors.centerIn:parent;text:host.candidate==="float"?qsTr("松开以创建独立窗口"):host.candidate==="home"?qsTr("松开以还原"):qsTr("松开以分屏");color:"white";padding:9;background:Rectangle{color:Theme.selection;radius:4}}
    }
}
