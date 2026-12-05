import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Worldbench 1.0
Item {
 id:root;objectName:"assetEditor"
 property var controller:editor
 property string assetId:""
 property string kind:"closed"
 readonly property var builder:controller.structureEditor
 readonly property var viewState:builder.state
 signal placeRequested()
 function activate(){if(visible&&assetId)builder.open(assetId)}
 onAssetIdChanged:activate()
 onVisibleChanged:activate()
 Component.onCompleted:activate()
 function tool(id){builder.tool=builder.tool===id?"select":id;if(id==="pivot")preview.gizmoMode=0;preview.forceActiveFocus()}
 Dialog {id:saveAsDialog;width:340;title:"建筑另存为";parent:Overlay.overlay;anchors.centerIn:parent;modal:true;standardButtons:Dialog.Ok|Dialog.Cancel
  WorkbenchTextField{id:newName;width:280;placeholderText:"新资产名称"}
  onAccepted:builder.saveAs(newName.text)
 }
 ColumnLayout {
  anchors.fill:parent;spacing:1
  RowLayout {Layout.fillWidth:true;Layout.margins:8
   Label{Layout.fillWidth:true;text:(root.viewState.modified?"● ":"")+(root.viewState.name||"建筑编辑器");elide:Text.ElideRight}
   WorkbenchButton{objectName:"builderUndo";text:"撤销";enabled:root.viewState.canUndo||false;onClicked:builder.undo()}
   WorkbenchButton{text:"重做";enabled:root.viewState.canRedo||false;onClicked:builder.redo()}
   WorkbenchButton{objectName:"builderSave";text:"保存 · Ctrl+S";onClicked:builder.save()}
   WorkbenchButton{text:"另存为…";onClicked:{newName.text=root.viewState.name+" 副本";saveAsDialog.open()}}
   WorkbenchButton{text:"在场景放置";enabled:!builder.modified&&(kind==="open"||root.viewState.analysis?.valid===true);onClicked:{controller.beginPlacement(root.assetId);root.placeRequested()}}
  }
  SplitView {Layout.fillWidth:true;Layout.fillHeight:true
   ScrollView {id:left;SplitView.preferredWidth:240;SplitView.minimumWidth:190;contentWidth:availableWidth;clip:true
    ColumnLayout {width:left.availableWidth;spacing:6
     Label{text:"建筑工具";font.bold:true;Layout.margins:8}
     Repeater{model:[{id:"select",name:"选择 / 变换"},{id:"shape",name:"拉出形状"},{id:"block",name:"放置方块"},{id:"erase",name:"敲除方块"},{id:"pivot",name:"枢轴 · P"},{id:"opening",name:"开口定位 · O"},{id:"settings",name:"资产设置"}]
      delegate:ColumnLayout{required property var modelData;Layout.fillWidth:true;visible:modelData.id!=="opening"||root.viewState.category==="closed"
       WorkbenchButton{objectName:"builderTool_"+modelData.id;Layout.fillWidth:true;text:modelData.name;checkable:true;checked:builder.tool===modelData.id;onClicked:root.tool(modelData.id)}
       ColumnLayout{Layout.fillWidth:true;visible:builder.tool===modelData.id;Layout.leftMargin:8;Layout.rightMargin:8
        Label{Layout.fillWidth:true;wrapMode:Text.WordWrap;color:Theme.secondary;text:({select:"点击选中部件，Shift 多选。W/E/R 切换变换工具；Esc 取消拖动。",shape:"在视口中拖出底面，松开创建独立部件。高度在下方设置。",block:"沿表面拖动放置；一次笔画为一个部件。",erase:"沿表面拖动敲除；撤销一次恢复整笔。",pivot:"拖动高亮方块的移动手柄设置资产枢轴，保存后应用。",opening:"用高亮体积堵住每个开口；松开变换后自动检查。",settings:"设置结构类别与放置方式，保存后应用。"})[modelData.id]}
        ColumnLayout{Layout.fillWidth:true;visible:modelData.id==="settings"
         WorkbenchComboBox{Layout.fillWidth:true;model:["开放结构","封闭结构"];currentIndex:root.viewState.category==="closed"?1:0;onActivated:builder.command("settings",{category:currentIndex===0?"open":"closed"})}
         WorkbenchComboBox{Layout.fillWidth:true;model:[{id:"place",name:"仅放实体块"},{id:"carve",name:"实体形状挖空"},{id:"ignore",name:"保留目标"},{id:"cave",name:"壳体与内部挖空"}].filter(a=>a.id!=="cave"||root.viewState.category==="closed");textRole:"name";valueRole:"id";currentIndex:Math.max(0,model.findIndex(a=>a.id===root.viewState.placement));onActivated:builder.command("settings",{placement:currentValue})}
         WorkbenchComboBox{Layout.fillWidth:true;model:["刚性放置","切填地形","支撑地基"];currentIndex:root.viewState.groundBlend||0;onActivated:builder.command("settings",{groundBlend:currentIndex})}
        }
        ColumnLayout{Layout.fillWidth:true;visible:modelData.id==="shape"
         WorkbenchComboBox{Layout.fillWidth:true;model:[{id:"cuboid",name:"长方体"},{id:"cylinder",name:"圆柱"},{id:"ellipsoid",name:"球 / 椭球"},{id:"slope",name:"斜坡"},{id:"stairs",name:"楼梯"}];textRole:"name";valueRole:"id";onActivated:builder.setOption("shape",currentValue)}
         RowLayout{Label{text:"高度"}WorkbenchSpinBox{objectName:"builderShapeHeight";from:1;to:384;value:builder.options.height;onValueModified:builder.setOption("height",value)}}
         WorkbenchCheckBox{text:"空心";checked:builder.options.hollow;onToggled:builder.setOption("hollow",checked)}
         RowLayout{visible:builder.options.hollow;Label{text:"壁厚"}WorkbenchSpinBox{from:1;to:128;value:builder.options.thickness;onValueModified:builder.setOption("thickness",value)}}
         WorkbenchCheckBox{text:"从下方部件减去";checked:builder.options.subtract;onToggled:builder.setOption("subtract",checked)}
        }
        ColumnLayout{Layout.fillWidth:true;visible:["shape","block","select"].includes(modelData.id)
         Label{text:"方块状态";color:Theme.secondary}
         WorkbenchTextField{objectName:"builderMaterial";Layout.fillWidth:true;text:builder.options.state;placeholderText:"minecraft:stone";onEditingFinished:builder.setOption("state",text)}
         WorkbenchButton{text:"使用当前材质";onClicked:builder.setOption("state",controller.structureMaterial)}
        }
        ColumnLayout{Layout.fillWidth:true;visible:modelData.id==="select"
         WorkbenchComboBox{Layout.fillWidth:true;model:["部件选择","方块选择"];onActivated:builder.setOption("selectionMode",currentIndex===0?"part":"block")}
         RowLayout{WorkbenchButton{text:"框选方块";onClicked:{builder.tool="box";preview.forceActiveFocus()}}WorkbenchButton{text:"选面";onClicked:{builder.tool="face";preview.forceActiveFocus()}}}
         WorkbenchCheckBox{text:"框选穿透遮挡";checked:builder.options.through;onToggled:builder.setOption("through",checked)}
         Label{text:"已选 "+(root.viewState.selectedCells||0)+" 方块";color:Theme.secondary}
         RowLayout{Label{text:"推拉格数"}WorkbenchSpinBox{from:-128;to:128;value:builder.options.pushDistance;onValueModified:builder.setOption("pushDistance",value)}}
         WorkbenchButton{text:"推拉选区 / 面";enabled:root.viewState.selectedCells>0;onClicked:builder.command("push")}
         WorkbenchButton{text:"选区拆为独立部件";enabled:root.viewState.selectedCells>0;onClicked:builder.command("extract")}
         WorkbenchButton{text:"复制 · Ctrl+D";onClicked:builder.command("copy")}
         RowLayout{WorkbenchButton{text:"镜像 X";onClicked:builder.command("mirror",{axis:0})}WorkbenchButton{text:"镜像 Z";onClicked:builder.command("mirror",{axis:2})}}
         RowLayout{Label{text:"阵列数量"}WorkbenchSpinBox{from:2;to:128;value:builder.options.count;onValueModified:builder.setOption("count",value)}}
         RowLayout{Label{text:"X 间距"}WorkbenchSpinBox{from:-512;to:512;value:builder.options.spacing;onValueModified:builder.setOption("spacing",value)}}
         WorkbenchButton{text:"生成阵列";onClicked:builder.command("array")}
         WorkbenchButton{text:"替换选中部件材质";onClicked:builder.command("material")}
         WorkbenchButton{text:"合并选中部件";onClicked:builder.command("merge")}
        }
        ColumnLayout{Layout.fillWidth:true;visible:modelData.id==="pivot"
         Repeater{model:[{id:"bottom",name:"底部中心"},{id:"center",name:"整体中心"},{id:"selection",name:"选中部件中心"}];delegate:WorkbenchButton{required property var modelData;text:modelData.name;onClicked:builder.command("pivot",{mode:modelData.id})}}
        }
        ColumnLayout{Layout.fillWidth:true;visible:modelData.id==="opening"
         WorkbenchButton{objectName:"builderAddOpening";Layout.fillWidth:true;text:"添加开口";onClicked:{builder.command("opening");preview.forceActiveFocus()}}
         Repeater{model:root.viewState.openings||[];delegate:RowLayout{required property var modelData;Layout.fillWidth:true
          WorkbenchCheckBox{checked:modelData.enabled;onToggled:builder.command("visible",{id:modelData.id,visible:checked})}
          WorkbenchButton{Layout.fillWidth:true;text:modelData.name||modelData.kind;checkable:true;checked:modelData.selected;onClicked:{builder.select(modelData.id);preview.forceActiveFocus()}}
          WorkbenchButton{text:"×";onClicked:builder.command("remove",{id:modelData.id})}
         }}
         RowLayout{Label{text:"旋转步进"}WorkbenchSpinBox{from:1;to:90;value:builder.options.rotationStep;onValueModified:builder.setOption("rotationStep",value)}}
         WorkbenchButton{text:"复制所选开口";onClicked:builder.command("copy")}
         WorkbenchButton{text:"在视口指定内部";onClicked:{builder.tool="inside";preview.forceActiveFocus()}}
         WorkbenchButton{text:root.viewState.analysis?.focus?"定位问题位置":"查看所选开口";enabled:root.viewState.analysis?.status==="fail";onClicked:preview.builderView("problem")}
         Label{objectName:"builderClosure";Layout.fillWidth:true;wrapMode:Text.WordWrap;color:root.viewState.analysis?.valid?"#80dacb":"#e5ba83";text:({pending:"待检查",checking:"正在检查封闭状态…",pass:"封闭检查通过",fail:"封闭检查未通过"})[root.viewState.analysis?.status]||"待检查"}
         Label{Layout.fillWidth:true;wrapMode:Text.WordWrap;text:(root.viewState.analysis?.diagnostics||[]).join("\n");color:Theme.secondary}
        }
       }
      }
     }
    }
   }
   ColumnLayout{SplitView.fillWidth:true;spacing:1
    RowLayout{Layout.fillWidth:true
     Repeater{model:[{glyph:"move",hint:"移动 · W"},{glyph:"rotate",hint:"旋转 · E"},{glyph:"scale",hint:"缩放 · R"}];delegate:ViewportIconButton{required property var modelData;required property int index;objectName:"builderTransform"+index;glyph:modelData.glyph;hint:modelData.hint;checkable:true;checked:preview.gizmoMode===index;onClicked:{if(builder.tool!=="pivot"&&builder.tool!=="opening")builder.tool="select";preview.gizmoMode=index;preview.forceActiveFocus()}}}
     Item{Layout.fillWidth:true}
     Label{text:"剖切 Y"}
     WorkbenchSpinBox{objectName:"builderClipHeight";from:1;to:384;value:builder.options.clipHeight;onValueModified:builder.setOption("clipHeight",value)}
     Repeater{model:[{id:"front",name:"前"},{id:"side",name:"侧"},{id:"top",name:"顶"},{id:"perspective",name:"透视"}];delegate:WorkbenchButton{required property var modelData;text:modelData.name;onClicked:preview.builderView(modelData.id)}}
     ViewportIconButton{glyph:"grid";hint:"方块网格";checkable:true;checked:preview.blockGrid;onClicked:preview.blockGrid=!preview.blockGrid}
     ViewportIconButton{objectName:"assetLighting";glyph:"sun";hint:"光照预览";checkable:true;checked:controller.assetInspector.environmentDetails.enabled;onClicked:controller.assetInspector.setEnvironment({enabled:!controller.assetInspector.environmentDetails.enabled})}
    }
    Rectangle{Layout.fillWidth:true;Layout.fillHeight:true;color:"#151e29";clip:true
     VoxelViewport{id:preview;objectName:"assetPreviewViewport";anchors.fill:parent;editor:root.controller.assetInspector;builder:root.builder}
     Canvas{id:overlay;anchors.fill:parent;property var boxes:preview.builderOverlay;onBoxesChanged:requestPaint()
      onPaint:{let c=getContext("2d");c.reset();let faces=[[0,1,3,2],[4,5,7,6],[0,2,6,4],[1,3,7,5],[0,1,5,4],[2,3,7,6]];for(let b of boxes){if(b.rectangle){c.strokeStyle="#7bd9ec";c.strokeRect(...b.rectangle);continue}let p=b.points;if(b.mask){c.beginPath();p.forEach((v,i)=>{if(i)c.lineTo(v.x,v.y);else c.moveTo(v.x,v.y)});c.closePath();c.fillStyle=b.color;c.globalAlpha=.22;c.fill();c.globalAlpha=.6;c.strokeStyle=b.color;c.stroke();c.globalAlpha=1;continue}c.strokeStyle=b.color;c.fillStyle=b.color;c.lineWidth=1.5;for(let face of faces){c.beginPath();face.forEach((v,i)=>{if(i)c.lineTo(p[v].x,p[v].y);else c.moveTo(p[v].x,p[v].y)});c.closePath();if(b.fill){c.globalAlpha=.08;c.fill();c.globalAlpha=1}c.stroke()}}}
     }
     GizmoOverlay{anchors.fill:parent;viewport:preview}
     Label{anchors.bottom:parent.bottom;anchors.left:parent.left;anchors.margins:8;text:"右键转向 / Alt+左键环绕 · 每次拖动一次撤销 · "+(root.viewState.blocks||0)+" 方块";color:Theme.secondary;font.pixelSize:11}
    }
   }
   ScrollView{id:right;SplitView.preferredWidth:250;SplitView.minimumWidth:200;contentWidth:availableWidth;clip:true
    ColumnLayout{width:right.availableWidth;spacing:4
     Label{text:"部件大纲";font.bold:true;Layout.margins:8}
     Label{Layout.fillWidth:true;wrapMode:Text.WordWrap;text:"下方部件覆盖上方部件；减去部件只影响其上方内容。";color:Theme.secondary;Layout.margins:8}
     Repeater{model:root.viewState.parts||[];delegate:RowLayout{required property var modelData;Layout.fillWidth:true
      WorkbenchCheckBox{objectName:"partVisible_"+modelData.id;checked:modelData.visible;onToggled:builder.command("visible",{id:modelData.id,visible:checked})}
      WorkbenchButton{Layout.fillWidth:true;text:(modelData.subtract?"− ":"")+modelData.name;checkable:true;checked:modelData.selected;onClicked:{builder.tool="select";builder.selectFromUi(modelData.id);preview.forceActiveFocus()}}
     }}
     WorkbenchTextField{Layout.fillWidth:true;visible:(root.viewState.selection||[]).length===1;placeholderText:"所选部件 / 开口名称";onEditingFinished:{if(text)builder.command("rename",{name:text})}}
     WorkbenchButton{text:"删除选中 · Delete";enabled:(root.viewState.selection||[]).length>0;onClicked:builder.command("remove")}
    }
   }
  }
 }
}
