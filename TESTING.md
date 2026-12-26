# Worldbench 1.2.0-pre.6 · EK 测试单

从「帮助 → 检查更新」或 [GitHub 预览版](https://github.com/DanielFQZ/Worldbench/releases/tag/v1.2.0-pre.6) 升级。开始前备份整个项目目录。旧客户端可能丢失多边形轮廓。SeamAtlas 复现方法见[开发文档 §12.93](DEVELOPMENT.md)，本轮记录见 §12.94。

## 手动验收

| 编号 | 操作 | 预期 |
|---|---|---|
| EK-01 | 打开 SeamAtlas 副本，在霜石原地面上方约 20 格连续贴地飞行，左右快速转向。松开右键立刻点选、移动、再切到笔刷 | 飞行时地形挡住后方实例，松开后拾取位置正确，停止后远处阴影更新。不要出现旧画面回跳或连续掉帧 |
| EK-02 | 分别拖入 PCG 范围和地表材质，将过渡带调大，取消选择。在同一视角插入顶点、改成凹多边形，再恢复矩形 | 每个范围只有一套外框，过渡仍生效。相同选中状态下粗细和颜色一致。单选直立范围仍保留贴合地表的接触线 |
| EK-03 | 单选上面的范围，用移动模式快速转向和飞行，让部分顶点出入画面。拖动顶点、加号和上下箭头，按 Esc 取消，再实际提交一次并撤销 | 控件贴住轮廓，悬停、拾取与画面位置一致。取消不改工程，一次撤销还原一次提交 |
| EK-04 | 在星环大陆先浏览标记，再选中保护区飞行，移入海面和山脊。连续移动顶点、插点、改名、取消后重新选择 | 选择前后操控连贯。顶点、加号、标签跟随视角。关闭或取消草稿不会抹去其他区域或残留旧色 |
| EK-05 | 在有陡坡和悬崖的位置绘制相交的圈地、地名和群系，包含凹口，重复选择与取消。低视角查看山背，再从高处查看 | 坡面颜色连续，凹口无越界，山后区域不透出。多类叠色，同类重叠不重复加深。界面染色不写入地表材质和导出数据 |
| EK-06 | 用默认、Wicked、Wicked · DXR 重复上一步，在水面、排海区及无地表的外围生成区域检查。退出标记后用笔刷，保存重开 | 海面和岸线正确染色，倒影中没有界面色，排海仍有效。外围生成区域在虚空中有预览，退出工具后颜色消失，重开标记数据不变 |
| EK-07 | 依次打开笔刷、选区、水体、道路、分区、标记，缩窄左栏，切换中英文，试用帮助、返回和拖放 | 标题图标、分隔线、帮助按钮对齐，工具动作不会与标题重叠。地面和水面编辑、拖入节点、标记闭合均可用 |

## 开发者复测

在已有 Qt 6.8 环境中，从仓库根目录运行 `qml -style Basic -I app/qml examples/UiKit.qml`，试用拖放、按钮、滑条、输入框与数值框。构建后，在构建目录执行以下命令。将工程路径替换成未改动的 33 标记副本，证据写入新的独立目录。

```powershell
ctest -R "worldbench_(ui_kit|polygons|map_workflow|marker_ui|instance_gestures)$" --output-on-failure
foreach ($mode in 1,2) {
    $env:WB_POLYGON_RENDERER = "$mode"
    .\worldbench_ui_tests.exe --polygon-workflow
}
$env:WB_POLYGON_RENDERER = $null
$copy = "E:\Test\SeamAtlas-12K\SeamAtlas-12K.wbench"
.\worldbench_ui_tests.exe --marker-benchmark $copy "$PWD\density"
$env:WB_NAVIGATION_CHECK = "1"
.\worldbench_ui_tests.exe --marker-benchmark $copy "$PWD\navigation"
$env:WB_NAVIGATION_CHECK = $null
```

常规基准比较 33 和 193 个标记，结束时撤销新增区域。导航基准依次记录近地转向、近地飞行、单选 PCG、浏览标记、选中圈地，另对照 332 个视角的图标投影。两者均不保存工程。若要留存界面测试截图，先把 `WB_MAP_EVIDENCE` 设为已有目录。反馈请附编号、相机位置、渲染模式、窗口分辨率与截图或帧时间记录。
