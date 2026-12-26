# Worldbench 1.2.0-pre.11 · EP 测试单

通过「帮助 → 检查更新」或 [GitHub 预览版](https://github.com/DanielFQZ/Worldbench/releases/tag/v1.2.0-pre.11) 安装并在「关于」中核对版本。用完整工程目录的副本测试。1.1.0 无法读取新分区格式，早期预览版可能丢失多边形轮廓。改动和计时见[开发文档 §12.99](DEVELOPMENT.md)。

## 手动验收

| 编号 | 操作 | 预期 |
|---|---|---|
| EP01 | 在原来出问题的复杂组中关掉实例图标，选组后水平移动，停住鼠标先不松手。再取消分组，用大纲 Ctrl 或视口 Shift 多选后重复。 | 两种方式都能直接看到结构腾出原位并跟随移动，未选中的结构保持不动。只有 Alt 拖动保留原件并预览副本。 |
| EP02 | 连拖同一组两次，松手后立刻按 Ctrl+Z。等后台完成后再次撤销，再重做两次，保存并重开。另试拖到一半按 Esc。 | 每次移动单独撤销，第二次撤销回到起点。重做和重开保留两次位移。Esc 不增加历史记录。 |
| EP03 | 在大图上移动含地形、地表材质、PCG 范围和结构的组，单独移动、旋转或缩放范围，再连续调整右侧坐标。 | 撒点和结构跟随，临时地表显示近似起伏与覆盖区。松手后可接着调，最终地形、植被和材质按新位置重算，不跳回旧位置。 |
| EP04 | 移动道路和水系父级，再将父级与一个子节点同时选中平移。单独移动一个端点，试一次取消。 | 端点只移动一次，临时路径跟随。后台完成后检查道路结构、地表、湖盆、河道和水位。 |
| EP05 | 在四大陆或 SeamAtlas 副本连续画十笔，移动地形后不等后台结束就再画。切换场景后回来，保存重开。 | 新笔能接着画，每笔修改都保留。混合笔刷和变换等生成完成后按次撤销。切换场景后看不到旧预览。 |
| EP06 | 在原来出现「画面更新失败」的视角连续移动，分别在 Qt、Wicked、Wicked · DXR 下观察。 | 切换精度时保留完整画面，持续编辑后最终网格能替换预览。若再次出现提示，记录地图、所选类型和数量、渲染模式、显存占用以及重试结果。 |

1.2.0 正式版等待用户确认。反馈请指明编号，并区分按住拖动时的卡顿、松手后操作被锁和等待高精度结果三种现象。

## 开发回归

```powershell
ctest --test-dir build --output-on-failure -R "^worldbench_(instance_gestures|pcg_preview|structure_road_ui|water_macros|terrain_library|terrain_editing_ui|ui_kit|stability_ui|updates|release_gate)$"
$env:WB_TEST_MESH_BUDGET_MIB='900'
try { ctest --test-dir build -V -R "^worldbench_terrain_library$" }
finally { Remove-Item Env:WB_TEST_MESH_BUDGET_MIB }
```

压测在单独的副本目录运行 `build/worldbench_ui_tests.exe --edit-latency <四大陆副本.wbench> <新报告.json> --check-edit-roundtrip`。同时核对输入、活动帧、预览和网格修订延迟、后台收敛及保存重开。完整发布验证另跑全量 CTest、Wicked、DXR、隔离升级和线上下载校验。
