import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
Dialog {
 id:dialog;objectName:"newWorldDialog"
 property bool projectCopy:false
 title:projectCopy?"另存为目录项目":"新建项目";modal:true;width:580
 signal projectCreated()
 function urlForPath(path){return "file:///"+encodeURI(path.replace(/\\/g,"/")).replace(/#/g,"%23").replace(/\?/g,"%3F")}
 FolderDialog {id:parentPicker;title:"选择项目父目录";onAccepted:projectParent.text=decodeURIComponent(String(selectedFolder).replace(/^file:\/\/\//,""))}
 onOpened:{projectParent.text=editor.defaultProjectsPath;projectName.forceActiveFocus()}
 footer:DialogButtonBox {
  WorkbenchButton{text:"取消";DialogButtonBox.buttonRole:DialogButtonBox.RejectRole;onClicked:dialog.reject()}
  WorkbenchButton{objectName:"createDirectoryProject";text:dialog.projectCopy?"保存项目副本":"创建项目";DialogButtonBox.buttonRole:DialogButtonBox.ActionRole
   onClicked:{const ok=dialog.projectCopy?editor.copyProject(dialog.urlForPath(projectParent.text),projectName.text.trim()):editor.createProject(dialog.urlForPath(projectParent.text),projectName.text.trim(),mapWidth.value,mapDepth.value,seed.value,baseHeight.value,variation.value,seaLevel.value,terrainType.currentIndex===1);if(ok){dialog.close();dialog.projectCreated()}}}
 }

 contentItem:ColumnLayout {
  spacing:12
  Label{text:"项目名称";color:Theme.secondary}
  WorkbenchTextField{id:projectName;objectName:"newProjectName";Layout.fillWidth:true;placeholderText:"我的世界项目";maximumLength:128;text:"新项目"}
  Label{text:"保存位置";color:Theme.secondary}
  RowLayout {Layout.fillWidth:true;WorkbenchTextField{id:projectParent;objectName:"newProjectParent";Layout.fillWidth:true;text:editor.defaultProjectsPath} WorkbenchButton{text:"浏览…";onClicked:parentPicker.open()}}
  Label{text:projectParent.text+"/"+projectName.text;elide:Text.ElideMiddle;Layout.fillWidth:true;color:Theme.muted}
  Label{visible:!dialog.projectCopy;text:"Minecraft Java 1.20.1 · Y −64…319";color:Theme.secondary}
  GridLayout {
   visible:!dialog.projectCopy;columns:2;columnSpacing:16;rowSpacing:10;Layout.fillWidth:true
   Label{text:"尺寸预设"}
   WorkbenchComboBox{id:mapSize;model:["128 × 128","256 × 256","512 × 512 · 实验","1024 × 1024 · 实验","2048 × 2048 · 实验","3072 × 3072 · 实验","4096 × 4096 · 实验","8192 × 8192 · 实验","16384 × 16384 · 实验"];Layout.fillWidth:true;onActivated:{const sizes=[128,256,512,1024,2048,3072,4096,8192,16384];mapWidth.value=sizes[currentIndex];mapDepth.value=sizes[currentIndex]}}
   Label{text:"宽度 X（格）"}
   WorkbenchSpinBox{id:mapWidth;objectName:"newMapWidth";from:32;to:16384;value:128;editable:true;Layout.fillWidth:true}
   Label{text:"长度 Z（格）"}
   WorkbenchSpinBox{id:mapDepth;objectName:"newMapDepth";from:32;to:16384;value:128;editable:true;Layout.fillWidth:true}
   Label{text:"地形类型"}
   WorkbenchComboBox{id:terrainType;model:["丘陵","平坦"];Layout.fillWidth:true}
   Label{text:"种子"}
   WorkbenchSpinBox{id:seed;from:-1000000;to:1000000;value:2026;editable:true;Layout.fillWidth:true}
   Label{text:"基础高度 Y"}
   WorkbenchSpinBox{id:baseHeight;from:-63;to:318;value:24;editable:true;Layout.fillWidth:true}
   Label{visible:terrainType.currentIndex===0;text:"起伏幅度"}
   WorkbenchSpinBox{id:variation;visible:terrainType.currentIndex===0;from:0;to:128;value:12;editable:true;Layout.fillWidth:true}
   Label{text:"海平面 Y"}
   WorkbenchSpinBox{id:seaLevel;from:-64;to:319;value:12;editable:true;Layout.fillWidth:true}
  }
  Label{text:"自动使用默认 Minecraft 资源。相同种子和参数生成相同地形。长宽可独立填写 32–16384 格。大图默认显示全貌，远景采用简化体素轮廓。双击远处地表或通过“视图 → 跳转至坐标”进入附近的精确编辑；点击地图图标返回全图。";wrapMode:Text.WordWrap;Layout.fillWidth:true;color:Theme.secondary}
 }

}
