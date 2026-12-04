import "Theme.js" as Theme
import QtQuick
import QtQuick.Controls
import QtQuick.Controls as Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Item {
    id: panel
    objectName: "settingsPanel"
    property string page: "camera"
    property int pageIndex: page === "camera" ? 0 : page === "performance" ? 1 : page === "shortcuts" ? 2 : 3

    property int shortcutRevision: 0
    Connections {target:editor;function onShortcutsChanged(){panel.shortcutRevision++}}
    function binding(action){shortcutRevision;return editor.shortcut(action)}
    function recordShortcut(action,label){
        capture.action=action;capture.actionLabel=label;capture.candidate=editor.shortcut(action)
        capture.conflicts=[];capture.open()
    }
    Controls.Dialog {
        id:capture;objectName:"shortcutCaptureDialog";parent:Overlay.overlay
        width:460;anchors.centerIn:parent;modal:true;focus:true;closePolicy:Popup.NoAutoClose
        title:"快捷键 · "+actionLabel
        property string action:""
        property string actionLabel:""
        property string candidate:""
        property var conflicts:[]
        function saveBinding(){
            const found=[]
            if(candidate.length) for(let i=0;i<shortcutModel.count;++i){
                const row=shortcutModel.get(i)
                if(row.action!==action && editor.shortcut(row.action)===candidate)found.push({action:row.action,label:row.label})
            }
            conflicts=found
            if(!found.length) commitBinding()
        }
        function commitBinding(){
            for(const row of conflicts)editor.setShortcut(row.action,"")
            editor.setShortcut(action,candidate);close()
        }
        onAboutToShow:editor.shortcutRecording=true
        onClosed:editor.shortcutRecording=false
        Component.onDestruction:editor.shortcutRecording=false
        Connections {target:editor;function onShortcutCaptured(sequence){if(capture.visible&&!capture.conflicts.length)capture.candidate=sequence}}
        contentItem:ColumnLayout {
            spacing:16
            Label {text:capture.conflicts.length?"此快捷键已被占用":"按下需要绑定的快捷键";color:Theme.text;font.pixelSize:17;Layout.fillWidth:true}
            Label {objectName:"shortcutCandidate";text:capture.candidate||"未绑定";color:Theme.accent;font.pixelSize:22;Layout.fillWidth:true}
            Label {visible:capture.conflicts.length>0;text:"占用功能："+capture.conflicts.map(row=>row.label).join("、")+"\n确认将解除以上绑定，优先绑定到“"+capture.actionLabel+"”。";wrapMode:Text.WordWrap;color:Theme.secondary;Layout.fillWidth:true}
            RowLayout {
                Layout.fillWidth:true
                WorkbenchButton {objectName:"shortcutClear";text:"清除绑定";visible:!capture.conflicts.length;onClicked:capture.candidate=""}
                Item {Layout.fillWidth:true}
                WorkbenchButton {objectName:"shortcutCancel";text:"取消";onClicked:capture.close()}
                WorkbenchButton {objectName:"shortcutSave";text:capture.conflicts.length?"确认":"保存";onClicked:capture.conflicts.length?capture.commitBinding():capture.saveBinding()}
            }
        }
    }
    FolderDialog {
        id:libraryFolderDialog;title:"选择共享资产库文件夹"
        onAccepted:editor.setLibraryPath(selectedFolder)
    }
    RowLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            id: categoryPane
            Layout.fillHeight: true
            Layout.preferredWidth: 178
            color: Theme.window
            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: 14
                anchors.bottomMargin: 14
                spacing: 4
                Label { text: "偏好设置"; color: Theme.text; font.pixelSize: 17; font.bold: true; Layout.leftMargin: 18; Layout.bottomMargin: 8 }
                Repeater {
                    model: [
                        { key: "camera", label: "相机与输入", icon: "⌁" },
                        { key: "performance", label: "性能与精度", icon: "◈" },
                        { key: "shortcuts", label: "快捷键", icon: "⌨" },
                        { key: "resources", label: "资源与诊断", icon: "▣" }
                    ]
                    delegate: WorkbenchButton {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.preferredHeight: 42
                        flat: true
                        checkable: true
                        checked: panel.page === modelData.key
                        onClicked: panel.page = modelData.key
                        contentItem: RowLayout {
                            spacing: 10
                            Text { text: modelData.icon; color: parent.parent.checked ? Theme.accent : Theme.muted; font.pixelSize: 16; Layout.preferredWidth: 22; horizontalAlignment: Text.AlignHCenter }
                            Text { text: modelData.label; color: parent.parent.checked ? Theme.text : Theme.secondary; font.pixelSize: 13; Layout.fillWidth: true }
                        }
                        background: Rectangle {
                            color: parent.checked ? Theme.selection : (parent.hovered ? Theme.hover : "transparent")
                            radius: 4
                            Rectangle { visible: parent.parent.checked; width: 3; anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom; color: Theme.accent }
                        }
                    }
                }
                Item { Layout.fillHeight: true }
                Label { text: "本机偏好\n不会写入 .wbench 工程"; color: Theme.muted; font.pixelSize: 11; Layout.leftMargin: 18; Layout.bottomMargin: 4 }
            }
        }
        Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }
        ScrollView {
            id: contentScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            StackLayout {
                id: pages
                width: contentScroll.availableWidth
                currentIndex: panel.pageIndex
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 12
                    Label { text: "透视相机与输入"; font.pixelSize: 19; color: Theme.text; Layout.margins: 20; Layout.bottomMargin: 0 }
                    Label { text: editor.cameraController ? editor.cameraController.cameraText : ""; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: Theme.secondary }
                    WorkbenchCheckBox { text: "Windows 原始鼠标输入"; checked: editor.cameraController ? editor.cameraController.rawInput : false; Layout.leftMargin: 20; onToggled: if (editor.cameraController) editor.cameraController.rawInput = checked }
                    WorkbenchCheckBox { text: "飞行惯性（平滑加速 / 减速）"; checked: editor.cameraController ? editor.cameraController.flightInertia : true; Layout.leftMargin: 20; onToggled: if (editor.cameraController) editor.cameraController.flightInertia = checked }
                    Label { text: "松开方向键时短暂减速；松开右键、Esc 或切换窗口立即停止。"; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: Theme.secondary }
                    Label { text: "旋转灵敏度  " + (editor.cameraController ? editor.cameraController.sensitivity.toFixed(2) : "") + " °/计数"; color: Theme.secondary; Layout.leftMargin: 20 }
                    WorkbenchSlider { Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; from: .01; to: .5; stepSize: .01; value: editor.cameraController ? editor.cameraController.sensitivity : .12; onMoved: if (editor.cameraController) editor.cameraController.sensitivity = value }
                    Label { text: editor.cameraController && editor.cameraController.rawActive ? "原始输入：捕获中" : "原始输入：导航时启用"; color: Theme.muted; Layout.leftMargin: 20 }
                    Label { text: "已接收原始输入包：" + (editor.cameraController ? editor.cameraController.rawPackets : 0); color: Theme.secondary; Layout.leftMargin: 20 }
                    WorkbenchButton { text: "重置视角"; Layout.leftMargin: 20; onClicked: if (editor.cameraController) editor.cameraController.resetCamera() }
                    Label { text: "原始输入绕过系统指针加速。松开鼠标、Esc 或切出窗口会释放捕获。关闭时使用普通相对拖动，受桌面边界限制。"; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; wrapMode: Text.WordWrap; color: Theme.muted }
                    Item { Layout.preferredHeight: 20 }
                }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 12
                    Label { text: "性能与精度"; font.pixelSize: 19; color: Theme.text; Layout.margins: 20; Layout.bottomMargin: 0 }
                    WorkbenchCheckBox { text: "4× 多重采样抗锯齿"; checked: editor.cameraController ? editor.cameraController.antialiasing : true; Layout.leftMargin: 20; onToggled: if (editor.cameraController) editor.cameraController.antialiasing = checked }
                    Label { text: "使用视口原生多重采样平滑体素轮廓和水面边缘。关闭后使用单采样，可在低端设备上节省显存与带宽。"; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: Theme.secondary }
                    Label {text:"方块贴图各向异性过滤";Layout.leftMargin:20;color:Theme.text}
                    WorkbenchComboBox {objectName:"textureAnisotropy";Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;model:["关闭 · 常规 MIP","4× · 均衡","8× · 清晰（默认）"];currentIndex:editor.cameraController?(editor.cameraController.textureAnisotropy===8?2:editor.cameraController.textureAnisotropy===4?1:0):2;onActivated:if(editor.cameraController)editor.cameraController.textureAnisotropy=[1,4,8][currentIndex]}
                    Label {text:"斜视地面时沿像素覆盖方向过滤贴图，减少闪烁与摩尔纹；8× 需要更多纹理采样。";wrapMode:Text.WordWrap;Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;color:Theme.secondary}
                    Label {text:"视口渲染比例 · "+(editor.cameraController?editor.cameraController.renderScale:100)+"%";Layout.leftMargin:20;color:Theme.text}
                    WorkbenchSlider {objectName:"renderScale";Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;from:50;to:100;stepSize:5;value:editor.cameraController?editor.cameraController.renderScale:100;onMoved:if(editor.cameraController)editor.cameraController.renderScale=Math.round(value)}
                    Label {text:"只缩放3D像素缓冲，界面文字、命中位置和地形精度不变。大窗口GPU耗时较高时可试75%。这是空间缩放，不是DLSS/FSR或插帧。";Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;wrapMode:Text.WordWrap;color:Theme.secondary}
                    Label {text:"太阳阴影质量 · 近景 / 全图";Layout.leftMargin:20;color:Theme.text}
                    WorkbenchComboBox {objectName:"shadowQuality";Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;model:["节省 · 1024 / 512","均衡 · 2048 / 1024","精细 · 4096 / 2048"];currentIndex:editor.cameraController?editor.cameraController.shadowQuality:2;onActivated:if(editor.cameraController)editor.cameraController.shadowQuality=currentIndex}
                    Label {text:"地形工作内存";font.pixelSize:15;color:Theme.text;Layout.leftMargin:20}
                    Label {objectName:"terrainMemorySummary";text:editor.physicalMemoryGiB>0 ? "物理内存 " + editor.physicalMemoryGiB.toFixed(1) + " GiB · 工作预算 " + editor.terrainMemoryGiB.toFixed(2) + " GiB" : "未能读取物理内存，暂用 512 MiB 工作预算";wrapMode:Text.WordWrap;Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;color:Theme.accent}
                    RowLayout {
                        Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20
                        WorkbenchSpinBox {objectName:"terrainMemoryPercent";from:5;to:80;value:editor.terrainMemoryPercent;editable:true;enabled:editor.physicalMemoryGiB>0;onValueModified:editor.terrainMemoryPercent=value}
                        Label {text:"% 的物理内存";color:Theme.secondary}
                        Item {Layout.fillWidth:true}
                        WorkbenchButton {objectName:"resetTerrainMemory";text:"恢复 50%";onClicked:editor.terrainMemoryPercent=50}
                    }
                    Label {text:"控制场景网格与颜色数据的工作额度，默认50%，可设5%–80%；修改后自动重新构建，不改变地形精度。撤销、原始地形、构建临时数据和显存另有开销，软件总占用可能高于此值。未放置的资产库素材不计入场景网格。显存上传另按显卡驱动报告的额度控制。";wrapMode:Text.WordWrap;Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;color:Theme.secondary}
                    Label { text: "全精度区域半径（区块）"; color: Theme.text; Layout.leftMargin: 20 }
                    RowLayout { Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20
                        WorkbenchSlider { id: exactRadius; from: 1; to: 12; stepSize: 1; snapMode: Slider.SnapAlways; value: editor.exactRadiusChunks; Layout.fillWidth: true; onMoved: editor.exactRadiusChunks = Math.round(value) }
                        Label { text: editor.exactRadiusChunks + " · 约 " + (editor.exactRadiusChunks * 2 + 1) + "×" + (editor.exactRadiusChunks * 2 + 1) + " 区块"; Layout.preferredWidth: 180; color: Theme.accent }
                    }
                    Label { text: "范围越大，近处真实方块细节越多，同时构网、显存和后台线程开销也会增加。远景使用误差约束的连续地表。"; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: Theme.secondary }
                    Label { text: "交互预览"; font.pixelSize: 15; color: Theme.text; Layout.leftMargin: 20 }
                    Label { text: "地貌实例拖动期间发布完整的低精度预览快照，保证轮廓实时更新且不混入旧碎片；松开后合并脏区域并只进行一次正式高精度构建。"; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: Theme.secondary }
                    Label { text: "当前构网：" + editor.meshUpdateSummary; color: Theme.secondary; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20 }
                    Item { Layout.preferredHeight: 20 }
                }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 8
                    Label { text: "快捷键绑定"; font.pixelSize: 19; color: Theme.text; Layout.margins: 20; Layout.bottomMargin: 0 }
                    Label { text: "点击绑定按钮后按下组合键，再保存。冲突时确认可解除原功能绑定，取消则不修改。录制时不会执行快捷键；支持清空绑定。"; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: Theme.secondary }
                    ListModel { id: shortcutModel
                        ListElement { action: "save"; label: "保存工程" }
                        ListElement { action: "open"; label: "打开工程" }
                        ListElement { action: "new"; label: "新建工程" }
                        ListElement { action: "undo"; label: "撤销" }
                        ListElement { action: "redo"; label: "重做" }
                        ListElement { action: "redoAlternate"; label: "重做（备用）" }
                        ListElement { action: "assetLibrary"; label: "展开 / 收起资产库" }
                        ListElement { action: "clearSelection"; label: "清除选区" }
                        ListElement { action: "cancelSelection"; label: "取消选择 / 当前操作" }
                        ListElement { action: "brushSmaller"; label: "减小笔刷" }
                        ListElement { action: "brushLarger"; label: "增大笔刷" }
                        ListElement { action: "deleteTerrain"; label: "删除地貌实例" }
                        ListElement { action: "focus"; label: "聚焦" }
                        ListElement { action: "translateGizmo"; label: "位移操纵器" }
                        ListElement { action: "rotateGizmo"; label: "旋转操纵器" }
                        ListElement { action: "scaleGizmo"; label: "缩放操纵器" }
                        ListElement { action: "toolCycle"; label: "抬升 / 连续或长按循环工具" }
                        ListElement { action: "toolFlatten"; label: "整平地表" }
                        ListElement { action: "toolPaint"; label: "材质涂绘" }
                        ListElement { action: "toolSmooth"; label: "平滑地形" }
                        ListElement { action: "toolSelect"; label: "矩形选区" }
                        ListElement { action: "toolNavigate"; label: "选择 / 导航" }
                    }
                    Repeater { model: shortcutModel; delegate: RowLayout { required property string action; required property string label; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20
                        Label { text: label; Layout.fillWidth: true; color: Theme.text }
                        WorkbenchButton {
                            objectName:"shortcutBind-"+action
                            text: panel.binding(action)||"未绑定";Layout.preferredWidth:170
                            onClicked:panel.recordShortcut(action,label)
                        }
                    }}
                    WorkbenchButton { text: "恢复默认快捷键"; Layout.leftMargin: 20; onClicked: editor.resetShortcuts() }
                    Item { Layout.preferredHeight: 20 }
                }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 12
                    Label {text:"共享资产库";font.pixelSize:19;color:Theme.text;Layout.margins:20;Layout.bottomMargin:0}
                    Label {objectName:"libraryLocation";text:editor.sharedLibraryPath;wrapMode:Text.WrapAnywhere;Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;color:Theme.accent}
                    Label {text:"所有工程共用。导入素材会转换为 Worldbench 资产；切换位置会复制并校验现有库，成功后保留原目录。已放置的实例随工程保存。";wrapMode:Text.WordWrap;Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;color:Theme.secondary}
                    WorkbenchButton {objectName:"chooseLibraryLocation";text:"更改资产库位置…";Layout.leftMargin:20;enabled:!editor.commandBusy&&!editor.exportBusy;onClicked:libraryFolderDialog.open()}
                    Label { text: "Minecraft 资源与导入诊断"; font.pixelSize: 19; color: Theme.text; Layout.margins: 20; Layout.bottomMargin: 0 }
                    Label { text: editor.assetStage; visible: editor.assetStage.length > 0; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; wrapMode: Text.WordWrap; color: Theme.accent }
                    ProgressBar { id: resourceProgress; objectName: "resourceProgress"; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; visible: editor.assetStage.length > 0; from: 0; to: 100; value: editor.assetProgress
                        background: Rectangle { implicitHeight: 8; color: "#131d28"; radius: 4 }
                        contentItem: Item { implicitHeight: 8; Rectangle { width: parent.width * resourceProgress.visualPosition; height: parent.height; color: Theme.accent; radius: 4 } }
                    }
                    Label { visible: editor.assetBusy; text: "解析进度 " + editor.assetProgress + "% · 可以移动或关闭此窗口，后台任务会继续"; color: Theme.secondary; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20 }
                    ScrollView { visible: editor.assetLog.length > 0; Layout.fillWidth: true; Layout.preferredHeight: 180; Layout.leftMargin: 20; Layout.rightMargin: 20; clip: true
                        TextArea { objectName: "resourceLiveLog"; text: editor.assetLog; readOnly: true; selectByMouse: true; wrapMode: TextEdit.WrapAnywhere; font.pixelSize: 11; color: Theme.secondary; background: Rectangle { color: "#151f2a" }
                            onTextChanged: cursorPosition = length
                        }
                    }
                    Label { text: editor.defaultResourceSources.length ? "默认资源：" + editor.defaultResourceSources.join("\n") : "尚未设置默认资源"; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; wrapMode: Text.WrapAnywhere; color: Theme.secondary; font.pixelSize: 11 }
                    WorkbenchButton { text: "清除默认资源设置"; enabled: !editor.assetBusy && editor.defaultResourceSources.length > 0; Layout.leftMargin: 20; onClicked: editor.clearDefaultResources() }
                    Label { text: "手动成功导入或移除来源后会记为默认资源。打开工程优先使用工程自带来源；清除默认设置不移除当前工程资源。"; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; wrapMode: Text.WordWrap; color: Theme.secondary; font.pixelSize: 11 }
                    Label { text: editor.resourceSummary; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: Theme.secondary }
                    Repeater { model: editor.resourceSources; delegate: ColumnLayout { required property string modelData; required property int index; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20
                        Label { text: (index === 0 ? "基础 · " : "覆盖 " + index + " · ") + modelData; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true; font.pixelSize: 11; color: Theme.text }
                        WorkbenchButton { text: index === 0 ? "清除所有来源" : "移除此覆盖包"; enabled: !editor.assetBusy && !editor.exportBusy; onClicked: editor.removeResource(index) }
                    }}
                    Label { text: editor.resourceDiagnostics; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: "#d5ba82"; font.pixelSize: 11 }
                    Label { text: "从顶部“资源”菜单载入客户端 JAR，然后叠加 ZIP。后载入的包优先。\n专用实体渲染模型、动画及模组格式尚未支持；缺失模型显示洋红色方块。"; color: Theme.muted; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; wrapMode: Text.WordWrap }
                    Item { Layout.preferredHeight: 20 }
                }
            }
        }
    }
}
