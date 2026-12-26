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
    property var statusViewport: editor.cameraController
    readonly property int rendererStatus: statusViewport?.rendererStatus ?? 0
    readonly property bool rendererWarning: rendererStatus === 4 || rendererStatus === 5 || rendererStatus >= 9
    readonly property string rendererStatusText: !statusViewport ? qsTr("当前页面没有 3D 视口") : [
        qsTr("当前使用 Qt，硬件光追未开启"),
        qsTr("Wicked Engine 正在加载，硬件光追尚未生效"),
        qsTr("当前使用 Wicked Engine，硬件光追未开启"),
        qsTr("当前使用 Wicked Engine，硬件光追已生效"),
        qsTr("无法启用 Wicked Engine，已回退至 Qt，硬件光追未生效"),
        qsTr("设备或场景暂不支持硬件光追，当前使用 Wicked Engine"),
        qsTr("正在交互或准备资源，暂用 Qt，硬件光追未生效"),
        qsTr("当前使用 Wicked Engine，靠近地形或物体后自动启用光追"),
        qsTr("当前画面没有启用光追效果。请检查环境中的光照预览、阴影和偏好设置中的间接光。"),
        qsTr("Wicked 网格超出显存预算。当前由 Qt 显示完整画面，硬件光追未生效。释放显存后将自动重试。"),
        qsTr("Wicked 纹理超出显存预算。当前由 Qt 显示完整画面，硬件光追未生效。释放显存后将自动重试。"),
        qsTr("当前场景超出 Wicked 单帧绘制限制。已切换到 Qt 显示完整画面，硬件光追未生效。")
    ][rendererStatus] || ""
    property int pageIndex: page === "camera" ? 0 : page === "performance" ? 1 : page === "shortcuts" ? 2 : 3
    component SettingRow: RowLayout {
        Layout.leftMargin: 20
        Layout.rightMargin: 20
        spacing: 6
        Layout.alignment: Qt.AlignLeft
    }

    property int shortcutRevision: 0
    property bool navigationOnly: false
    onPageChanged: {
        if (page !== "shortcuts") navigationOnly = false
        if (contentScroll.contentItem) contentScroll.contentItem.contentY = 0
    }
    Connections {target:editor;function onShortcutsChanged(){panel.shortcutRevision++}}
    function binding(action){shortcutRevision;editor.language;return editor.shortcutLabel(editor.shortcut(action))}
    FileDialog {
        id:readPreset
        title:qsTr("导入快捷键预设")
        nameFilters:["JSON (*.json)"]
        onAccepted:if(editor.importShortcuts(selectedFile))presetStatus.text=qsTr("已导入快捷键")
    }
    FileDialog {
        id:writePreset
        fileMode:FileDialog.SaveFile
        title:qsTr("导出快捷键预设")
        nameFilters:["JSON (*.json)"];defaultSuffix:"json"
        onAccepted:if(editor.exportShortcuts(selectedFile))presetStatus.text=qsTr("已导出快捷键")
    }
    function recordShortcut(action,label){
        capture.action=action;capture.actionLabel=label;capture.candidate=editor.shortcut(action)
        capture.conflicts=[];capture.invalid=false;capture.open()
    }
    Controls.Dialog {
        id:capture;objectName:"shortcutCaptureDialog";parent:Overlay.overlay
        width:460;anchors.centerIn:parent;modal:true;focus:true;closePolicy:Popup.NoAutoClose
        title:qsTr("快捷键 · ")+actionLabel
        property string action:""
        property string actionLabel:""
        property string candidate:""
        property var conflicts:[]
        property bool invalid:false
        readonly property string inputType:editor.shortcutType(action)
        function record(sequence) {
            invalid = !editor.validShortcut(action,sequence)
            if(!invalid) candidate=sequence
        }
        function saveBinding(){
            const found=[]
            if(candidate.length) for(let i=0;i<shortcutModel.count;++i){
                const row=shortcutModel.get(i)
                if(row.action!==action && !editor.canShareShortcut(action,row.action) && editor.shortcut(row.action)===candidate)found.push({action:row.action,label:qsTranslate("Shortcuts",row.label)})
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
        Connections {
            target:editor
            function onShortcutCaptured(sequence) {
                if(!capture.visible || capture.conflicts.length || capture.inputType==="mouse") return
                if(capture.action!=="flyFast" && ["Ctrl","Alt","Shift","Meta"].includes(sequence)) return
                capture.record(sequence)
            }
        }
        contentItem:ColumnLayout {
            spacing:16
            Label {
                text: capture.conflicts.length ? qsTr("此快捷键已被占用")
                    : capture.inputType==="mouse" ? qsTr("按住修饰键（可选），在下方区域按鼠标键。单独左键保留给编辑工具。")
                    : capture.action==="flyFast" ? qsTr("按一个键，可单独使用 Shift、Ctrl、Alt 或 Meta。")
                    : capture.inputType==="flight" ? qsTr("按一个键。漫游时优先使用此绑定。")
                    : qsTr("按下需要绑定的快捷键")
                color:Theme.text;font.pixelSize:16;Layout.fillWidth:true;wrapMode:Text.WordWrap
            }
            Rectangle {
                visible:capture.inputType==="mouse" && !capture.conflicts.length
                Layout.fillWidth:true;Layout.preferredHeight:70;radius:5
                color:Theme.panel;border.color:mousePad.containsMouse?Theme.accent:Theme.border
                Label {anchors.centerIn:parent;color:Theme.secondary;text:qsTr("在此按下鼠标键或组合键")}
                MouseArea {
                    id:mousePad;objectName:"shortcutMousePad";anchors.fill:parent;hoverEnabled:true
                    acceptedButtons:Qt.LeftButton|Qt.RightButton|Qt.MiddleButton|Qt.BackButton|Qt.ForwardButton
                    onPressed: mouse => capture.record(editor.mouseShortcut(mouse.buttons,mouse.modifiers))
                }
            }
            Label {objectName:"shortcutCandidate";text:capture.invalid?qsTr("无法绑定，请重新输入"):editor.shortcutLabel(capture.candidate)||qsTr("未绑定");color:Theme.accent;font.pixelSize:22;Layout.fillWidth:true;wrapMode:Text.WrapAnywhere}
            Label {visible:capture.conflicts.length>0;text:qsTr("占用功能：")+capture.conflicts.map(row=>row.label).join("、")+qsTr("\n确认将解除以上绑定，优先绑定到“")+capture.actionLabel+"”。";wrapMode:Text.WordWrap;color:Theme.secondary;Layout.fillWidth:true}
            RowLayout {
                Layout.fillWidth:true
                WorkbenchButton {objectName:"shortcutClear";text:qsTr("清除绑定");visible:!capture.conflicts.length;onClicked:{capture.invalid=false;capture.candidate=""}}
                Item {Layout.fillWidth:true}
                WorkbenchButton {objectName:"shortcutCancel";text:qsTr("取消");onClicked:capture.close()}
                WorkbenchButton {objectName:"shortcutSave";enabled:!capture.invalid;text:capture.conflicts.length?qsTr("确认"):qsTr("保存");onClicked:capture.conflicts.length?capture.commitBinding():capture.saveBinding()}
            }
        }
    }
    FolderDialog {
        id:libraryFolderDialog;title:qsTr("选择共享资产库文件夹")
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
                Label { objectName:"preferencesHeading"; text: qsTr("偏好设置"); color: Theme.text; font.pixelSize: 17; font.bold: true; Layout.leftMargin: 18; Layout.bottomMargin: 8 }
                Repeater {
                    model: [
                        { key: "camera", label: qsTr("相机与输入"), icon: "⌁" },
                        { key: "performance", label: qsTr("性能与精度"), icon: "◈" },
                        { key: "shortcuts", label: qsTr("快捷键"), icon: "⌨" },
                        { key: "resources", label: qsTr("资源与诊断"), icon: "▣" }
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
                Label {text:qsTr("界面语言");Layout.leftMargin:16;color:Theme.secondary}
                WorkbenchComboBox {
                    objectName:"languageBox"
                    Layout.fillWidth:true;Layout.leftMargin:12;Layout.rightMargin:12
                    textRole:"name";valueRole:"code";model:editor.languages
                    currentIndex:model.findIndex(p=>p.code===editor.language)
                    onActivated:i=>editor.language=model[i].code
                }
                Label { text: qsTr("本机偏好\n不会写入 .wbench 工程"); color: Theme.muted; font.pixelSize: 11; Layout.leftMargin: 18; Layout.bottomMargin: 4 }
            }
        }
        Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }
        WorkbenchScrollView {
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
                    Label { text: qsTr("透视相机与输入"); font.pixelSize: 19; color: Theme.text; Layout.margins: 20; Layout.bottomMargin: 0 }
                    Label { text: editor.cameraController ? editor.cameraController.cameraText : ""; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: Theme.secondary }
                    SettingRow {
                        WorkbenchCheckBox { text: qsTr("Windows 原始鼠标输入"); checked: editor.cameraController ? editor.cameraController.rawInput : false; onToggled: if (editor.cameraController) editor.cameraController.rawInput = checked }
                        HelpIcon { hint: qsTr("原始输入绕过系统指针加速。松开鼠标、Esc 或切出窗口会释放捕获。关闭时使用普通相对拖动，受桌面边界限制。") }
                    }
                    SettingRow {
                        WorkbenchCheckBox { text: qsTr("飞行惯性（平滑加速 / 减速）"); checked: editor.cameraController ? editor.cameraController.flightInertia : true; onToggled: if (editor.cameraController) editor.cameraController.flightInertia = checked }
                        HelpIcon { hint: qsTr("松开方向键时短暂减速。松开漫游键、取消操作或切换窗口立即停止。") }
                    }
                    SettingRow {
                        WorkbenchButton {
                            text: qsTr("编辑视口导航快捷键…")
                            onClicked: { panel.page = "shortcuts"; panel.navigationOnly = true }
                        }
                    }
                    Label { text: qsTr("旋转灵敏度  ") + (editor.cameraController ? editor.cameraController.sensitivity.toFixed(2) : "") + qsTr(" °/计数"); color: Theme.secondary; Layout.leftMargin: 20 }
                    WorkbenchSlider { Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; from: .01; to: .5; stepSize: .01; value: editor.cameraController ? editor.cameraController.sensitivity : .12; onMoved: if (editor.cameraController) editor.cameraController.sensitivity = value }
                    Label { text: editor.cameraController && editor.cameraController.rawActive ? qsTr("原始输入：捕获中") : qsTr("原始输入：导航时启用"); color: Theme.muted; Layout.leftMargin: 20 }
                    Label { text: qsTr("已接收原始输入包：") + (editor.cameraController ? editor.cameraController.rawPackets : 0); color: Theme.secondary; Layout.leftMargin: 20 }
                    WorkbenchButton { text: qsTr("重置视角"); Layout.leftMargin: 20; onClicked: if (editor.cameraController) editor.cameraController.resetCamera() }
                    Item { Layout.preferredHeight: 20 }
                }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 12
                    Label { text: qsTr("性能与精度"); font.pixelSize: 19; color: Theme.text; Layout.margins: 20; Layout.bottomMargin: 0 }
                    SettingRow {
                        visible: Qt.platform.os === "windows"
                        Label { text: qsTr("视口渲染模式"); color: Theme.text }
                        HelpIcon { hint: qsTr("切换后立即应用于场景和资产视口。硬件光追需要支持 DXR 的设备和场景。交互或加载时可能暂用 Qt。") }
                    }
                    WorkbenchComboBox {
                        objectName: "rendererMode"
                        visible: Qt.platform.os === "windows"
                        enabled: !!editor.cameraController
                        Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20
                        model: [qsTr("Qt（默认）"), "Wicked Engine", qsTr("Wicked Engine + 硬件光追")]
                        currentIndex: editor.cameraController?.rendererMode ?? 0
                        onActivated: index => editor.cameraController.rendererMode = index
                    }
                    Label {
                        objectName: "rendererStatus"
                        visible: Qt.platform.os === "windows"
                        Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20
                        text: panel.rendererStatusText; wrapMode: Text.Wrap
                        color: panel.rendererWarning ? Theme.warning : Theme.secondary
                    }
                    SettingRow {
                        WorkbenchCheckBox { text: qsTr("4× 多重采样抗锯齿"); checked: editor.cameraController ? editor.cameraController.antialiasing : true; onToggled: if (editor.cameraController) editor.cameraController.antialiasing = checked }
                        HelpIcon { hint: qsTr("使用视口原生多重采样平滑体素轮廓和水面边缘。关闭后使用单采样，可在低端设备上节省显存与带宽。") }
                    }
                    SettingRow {
                        Label {text:qsTr("方块贴图各向异性过滤");color:Theme.text}
                        HelpIcon { hint: qsTr("斜视地面时沿像素覆盖方向过滤贴图，减少闪烁与摩尔纹；8× 需要更多纹理采样。") }
                    }
                    WorkbenchComboBox {objectName:"textureAnisotropy";Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;model:[qsTr("关闭 · 常规 MIP"),qsTr("4× · 均衡"),qsTr("8× · 清晰（默认）")];currentIndex:editor.cameraController?(editor.cameraController.textureAnisotropy===8?2:editor.cameraController.textureAnisotropy===4?1:0):2;onActivated:if(editor.cameraController)editor.cameraController.textureAnisotropy=[1,4,8][currentIndex]}
                    SettingRow {
                        Label {text:qsTr("视口渲染比例 · ")+(editor.cameraController?editor.cameraController.renderScale:100)+"%";color:Theme.text}
                        HelpIcon { hint: qsTr("只缩放 3D 像素缓冲，界面文字、命中和地形精度不变。大窗口渲染吃力时可以试试 75%。") }
                    }
                    WorkbenchSlider {objectName:"renderScale";Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;from:50;to:100;stepSize:5;value:editor.cameraController?editor.cameraController.renderScale:100;onMoved:if(editor.cameraController)editor.cameraController.renderScale=Math.round(value)}
                    SettingRow {
                        WorkbenchCheckBox {text:qsTr("大窗口导航自动降分辨率");checked:editor.cameraController?editor.cameraController.navigationScale:true;onToggled:if(editor.cameraController)editor.cameraController.navigationScale=checked}
                        HelpIcon {hint:qsTr("连续移动时降低大视口的 3D 渲染分辨率，停止约 0.3 秒后恢复。界面和鼠标定位不变。")}
                    }
                    SettingRow {
                        WorkbenchCheckBox {text:qsTr("间接光");checked:editor.cameraController?editor.cameraController.screenGI:true;onToggled:if(editor.cameraController)editor.cameraController.screenGI=checked}
                        HelpIcon {hint:qsTr("开启光照预览后，附近的亮面会为墙角和地面补光。硬件光追可采样画面外的光源，其他模式从屏幕取样。")}
                    }
                    SettingRow {
                        WorkbenchCheckBox {text:qsTr("导航运动模糊");checked:editor.cameraController?editor.cameraController.motionBlur:false;onToggled:if(editor.cameraController)editor.cameraController.motionBlur=checked}
                        HelpIcon {hint:qsTr("模糊随转向和飞行速度变化。停止后恢复清晰，图标和文字始终保持清晰。")}
                        Label {text:(editor.cameraController?editor.cameraController.motionBlurStrength:100)+"%";color:Theme.secondary}
                    }
                    WorkbenchSlider {
                        objectName:"motionBlurStrength"
                        Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20
                        from:25;to:200;stepSize:5
                        enabled:editor.cameraController ? editor.cameraController.motionBlur : false
                        value:editor.cameraController ? editor.cameraController.motionBlurStrength : 100
                        onMoved:if(editor.cameraController)editor.cameraController.motionBlurStrength=Math.round(value)
                    }
                    Label {text:qsTr("太阳阴影质量 · 近景 / 全图");Layout.leftMargin:20;color:Theme.text}
                    WorkbenchComboBox {objectName:"shadowQuality";Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;model:[qsTr("节省 · 1024 / 512"),qsTr("均衡 · 2048 / 1024"),qsTr("精细 · 4096 / 2048")];currentIndex:editor.cameraController?editor.cameraController.shadowQuality:2;onActivated:if(editor.cameraController)editor.cameraController.shadowQuality=currentIndex}
                    SettingRow {
                        Label {text:qsTr("地形工作内存");font.pixelSize:15;color:Theme.text;}
                        HelpIcon { hint: qsTr("地形、已放置资产、散点网格和颜色页共用此预算。相同散点网格只计一次。默认 50%，可设 5%–80%，修改后自动重新构建。撤销、原始地形、构建临时数据和显存另有开销，软件总占用可能高于此值。未放置的资产库素材不计入场景网格。显存上传另按显卡驱动报告的额度控制。") }
                    }
                    Label {objectName:"terrainMemorySummary";text:editor.physicalMemoryGiB>0 ? qsTr("物理内存 ") + editor.physicalMemoryGiB.toFixed(1) + qsTr(" GiB · 工作预算 ") + editor.terrainMemoryGiB.toFixed(2) + " GiB" : qsTr("未能读取物理内存，暂用 512 MiB 工作预算");wrapMode:Text.WordWrap;Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;color:Theme.accent}
                    RowLayout {
                        Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20
                        WorkbenchSpinBox {objectName:"terrainMemoryPercent";from:5;to:80;value:editor.terrainMemoryPercent;editable:true;enabled:editor.physicalMemoryGiB>0;onValueModified:editor.terrainMemoryPercent=value}
                        Label {text:qsTr("% 的物理内存");color:Theme.secondary}
                        Item {Layout.fillWidth:true}
                        WorkbenchButton {objectName:"resetTerrainMemory";text:qsTr("恢复 50%");onClicked:editor.terrainMemoryPercent=50}
                    }
                    SettingRow {
                        Label { text: qsTr("全精度区域半径（区块）"); color: Theme.text }
                        HelpIcon { hint: qsTr("范围越大，近处真实方块细节越多，同时构网、显存和后台线程开销也会增加。远景使用误差约束的连续地表。") }
                    }
                    RowLayout { Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20
                        WorkbenchSlider { id: exactRadius; from: 1; to: 12; stepSize: 1; snapMode: Slider.SnapAlways; value: editor.exactRadiusChunks; Layout.fillWidth: true; onMoved: editor.exactRadiusChunks = Math.round(value) }
                        Label { text: editor.exactRadiusChunks + qsTr(" · 约 ") + (editor.exactRadiusChunks * 2 + 1) + "×" + (editor.exactRadiusChunks * 2 + 1) + qsTr(" 区块"); Layout.preferredWidth: 180; color: Theme.accent }
                    }
                    SettingRow {
                        Label { text: qsTr("交互预览"); font.pixelSize: 15; color: Theme.text }
                        HelpIcon { hint: qsTr("地貌实例拖动期间发布完整的低精度预览快照，保证轮廓实时更新且不混入旧碎片；松开后合并脏区域并只进行一次正式高精度构建。") }
                    }
                    Label { text: qsTr("当前构网：") + editor.meshUpdateSummary; color: Theme.secondary; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20 }
                    Item { Layout.preferredHeight: 20 }
                }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 8
                    SettingRow {
                        Layout.topMargin: 20
                        Label { text: qsTr("快捷键绑定"); font.pixelSize: 19; color: Theme.text }
                        HelpIcon { hint: qsTr("点击绑定按钮后按下组合键，再保存。冲突时确认可解除原功能绑定，取消则不修改。录制时不会执行快捷键；支持清空绑定。") }
                    }
                    SettingRow {
                        Label {text:qsTr("快捷键预设");color:Theme.secondary}
                        WorkbenchComboBox {
                            id:presets;objectName:"shortcutPresets"
                            Layout.fillWidth:true;Layout.minimumWidth:80
                            textRole:"name"
                            property int baseIndex: 0
                            function refresh() {
                                const rows = editor.shortcutPresets()
                                let active = rows.findIndex(row => row.active)
                                baseIndex = Math.max(0, rows.findIndex(row => row.base))
                                if (active < 0 || editor.hasCustomShortcuts())
                                    rows.push({name: qsTr("自定义")})
                                model = rows
                                currentIndex = active < 0 ? rows.length - 1 : active
                            }
                            Component.onCompleted: refresh()
                            onActivated: index => {
                                const row = model[index]
                                if (!(row.url ? editor.importShortcuts(row.url) : editor.selectCustomShortcuts()))
                                    refresh()
                            }
                        }
                        WorkbenchButton {
                            objectName:"restoreShortcutPreset"
                            text:qsTr("恢复")
                            enabled: presets.currentIndex >= 0 && !presets.model[presets.currentIndex].url
                            onClicked: {
                                const base = presets.model[presets.baseIndex]
                                if (base.url) editor.importShortcuts(base.url)
                                else editor.resetShortcuts()
                            }
                        }
                    }
                    SettingRow {
                        WorkbenchButton {text:qsTr("导入预设…");onClicked:readPreset.open()}
                        WorkbenchButton {text:qsTr("导出预设…");onClicked:writePreset.open()}
                        Label {id:presetStatus;Layout.fillWidth:true;color:Theme.accent;elide:Text.ElideRight}
                        Connections {target:editor;function onShortcutsChanged(){presetStatus.text="";presets.refresh()}}
                    }
                    SettingRow {
                        WorkbenchCheckBox {
                            objectName:"navigationShortcutsOnly"
                            text:qsTr("仅显示视口导航")
                            checked:panel.navigationOnly
                            onToggled:panel.navigationOnly=checked
                        }
                        HelpIcon { hint:qsTr("按住转向键后，方向键和加速键优先用于漫游。滚轮调整漫游速度。") }
                    }
                    ListModel { id: shortcutModel
                        ListElement { action: "save"; label: "保存全部…" }
                        ListElement { action: "copyObjects"; label: "复制实例或部件" }
                        ListElement { action: "cutObjects"; label: "剪切实例或部件" }
                        ListElement { action: "pasteObjects"; label: "粘贴实例或部件" }
                        ListElement { action: "open"; label: "打开工程" }
                        ListElement { action: "new"; label: "新建工程" }
                        ListElement { action: "undo"; label: "撤销" }
                        ListElement { action: "redo"; label: "重做" }
                        ListElement { action: "redoAlternate"; label: "重做（备用）" }
                        ListElement { action: "assetLibrary"; label: "展开 / 收起资产浏览器" }
                        ListElement { action: "clearSelection"; label: "清除选区" }
                        ListElement { action: "cancelSelection"; label: "取消选择 / 当前操作" }
                        ListElement { action: "brushSmaller"; label: "减小笔刷" }
                        ListElement { action: "brushLarger"; label: "增大笔刷" }
                        ListElement { action: "deleteTerrain"; label: "删除地貌实例" }
                        ListElement { action: "focus"; label: "聚焦" }
                        ListElement { action: "orbit"; label: "环绕（视口中心）" }
                        ListElement { action: "orbitCursor"; label: "环绕（光标指向点）" }
                        ListElement { action: "pan"; label: "平移视口" }
                        ListElement { action: "panAlternate"; label: "平移视口（备用）" }
                        ListElement { action: "dolly"; label: "推拉视口" }
                        ListElement { action: "look"; label: "转向 / 按住漫游" }
                        ListElement { action: "flyForward"; label: "漫游前进" }
                        ListElement { action: "flyBackward"; label: "漫游后退" }
                        ListElement { action: "flyLeft"; label: "漫游向左" }
                        ListElement { action: "flyRight"; label: "漫游向右" }
                        ListElement { action: "flyUp"; label: "漫游上升" }
                        ListElement { action: "flyDown"; label: "漫游下降" }
                        ListElement { action: "flyFast"; label: "漫游加速" }
                        ListElement { action: "frameWorld"; label: "显示全图" }
                        ListElement { action: "resetCamera"; label: "重置视角" }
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
                    Repeater { model: shortcutModel; delegate: RowLayout {
                        id: shortcutRow
                        required property string action
                        required property string label
                        visible: !panel.navigationOnly || editor.shortcutType(action)!=="keyboard" ||
                                 ["focus","frameWorld","resetCamera"].includes(action)
                        Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20
                        Label { text: qsTranslate("Shortcuts",shortcutRow.label); Layout.fillWidth: true; color: Theme.text; wrapMode: Text.WordWrap }
                        WorkbenchButton {
                            objectName:"shortcutBind-"+shortcutRow.action
                            text: panel.binding(shortcutRow.action)||qsTr("未绑定");Layout.preferredWidth:205
                            ToolTip.visible:hovered;ToolTip.delay:400;ToolTip.text:text
                            onClicked:panel.recordShortcut(shortcutRow.action,qsTranslate("Shortcuts",shortcutRow.label))
                        }
                    }}
                    Item { Layout.preferredHeight: 20 }
                }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 12
                    SettingRow {
                        Layout.topMargin: 20
                        Label {text:qsTr("共享资产库");font.pixelSize:19;color:Theme.text;}
                        HelpIcon { hint: qsTr("所有工程共用。导入素材会转换为 Worldbench 资产；切换位置会复制并校验现有库，成功后保留原目录。已放置的实例随工程保存。") }
                    }
                    Label {objectName:"libraryLocation";text:editor.sharedLibraryPath;wrapMode:Text.WrapAnywhere;Layout.fillWidth:true;Layout.leftMargin:20;Layout.rightMargin:20;color:Theme.accent}
                    WorkbenchButton {objectName:"chooseLibraryLocation";text:qsTr("更改资产库位置…");Layout.leftMargin:20;enabled:!editor.commandBusy&&!editor.exportBusy;onClicked:libraryFolderDialog.open()}
                    SettingRow {
                        Layout.topMargin: 20
                        Label { text: qsTr("Minecraft 资源与导入诊断"); font.pixelSize: 19; color: Theme.text }
                        HelpIcon { hint: qsTr("从顶部“资源”菜单载入客户端 JAR，然后叠加 ZIP。后载入的包优先。\n专用实体渲染模型、动画及模组格式尚未支持；缺失模型显示洋红色方块。\n手动成功导入或移除来源后会记为默认资源。打开工程优先使用工程自带来源；清除默认设置不移除当前工程资源。") }
                    }
                    Label { text: editor.assetStage; visible: editor.assetStage.length > 0; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; wrapMode: Text.WordWrap; color: Theme.accent }
                    BlueProgressBar { id: resourceProgress; objectName: "resourceProgress"; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; visible: editor.assetStage.length > 0; from: 0; to: 100; value: editor.assetProgress
                    }
                    Label { visible: editor.assetBusy; text: qsTr("解析进度 ") + editor.assetProgress + qsTr("% · 可以移动或关闭此窗口，后台任务会继续"); color: Theme.secondary; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20 }
                    WorkbenchScrollView {
                        visible: editor.assetLog.length > 0; Layout.fillWidth: true; Layout.preferredHeight: 180; Layout.leftMargin: 20; Layout.rightMargin: 20; clip: true
                        TextArea { objectName: "resourceLiveLog"; text: editor.assetLog; readOnly: true; selectByMouse: true; wrapMode: TextEdit.WrapAnywhere; font.pixelSize: 11; color: Theme.secondary; background: Rectangle { color: "#151f2a" }
                            onTextChanged: cursorPosition = length
                        }
                    }
                    Label { text: editor.defaultResourceSources.length ? qsTr("默认资源：") + editor.defaultResourceSources.join("\n") : qsTr("尚未设置默认资源"); Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; wrapMode: Text.WrapAnywhere; color: Theme.secondary; font.pixelSize: 11 }
                    WorkbenchButton { text: qsTr("清除默认资源设置"); enabled: !editor.assetBusy && editor.defaultResourceSources.length > 0; Layout.leftMargin: 20; onClicked: editor.clearDefaultResources() }
                    Label { text: editor.resourceSummary; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: Theme.secondary }
                    Repeater { model: editor.resourceSources; delegate: ColumnLayout { required property string modelData; required property int index; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20
                        Label { text: (index === 0 ? qsTr("基础 · ") : qsTr("覆盖 ") + index + " · ") + modelData; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true; font.pixelSize: 11; color: Theme.text }
                        WorkbenchButton { text: index === 0 ? qsTr("清除所有来源") : qsTr("移除此覆盖包"); enabled: !editor.assetBusy && !editor.exportBusy; onClicked: editor.removeResource(index) }
                    }}
                    Label { text: editor.resourceDiagnostics; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true; Layout.leftMargin: 20; Layout.rightMargin: 20; color: "#d5ba82"; font.pixelSize: 11 }
                    Item { Layout.preferredHeight: 20 }
                }
            }
        }
    }
}
