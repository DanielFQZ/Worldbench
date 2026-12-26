# Worldbench 1.2.0-pre.10 · EO 测试单

通过「帮助 → 检查更新」或 [GitHub 预览版](https://github.com/DanielFQZ/Worldbench/releases/tag/v1.2.0-pre.10) 安装。在「关于」中确认版本。请先备份整个工程目录，用副本测试。1.1.0 无法读取新的分区格式，早期预览版可能丢失多边形轮廓。改动和自动验证见[开发文档 §12.98](DEVELOPMENT.md)。

## 手动验收

| 编号 | 操作 | 预期 |
|---|---|---|
| EO01 | 地形图添加「位移扭曲」。缩到 20%、35%、49%，鼠标停在「引导图」直到名称出现，再移到下一行「X 位移」立即按住，连接分形噪声输出。重复一次，把节点移到画布左边。 | 提示避开接口列，靠边可换侧。拖线时消失，连接落在 X 位移上。撤销和重做各一次，检查端点。 |
| EO02 | 在 PCG 图里给双输入节点的 A、B 分别连线。先悬停 A，再从 B 提起线头，按 Esc 取消。悬停时用 Home 或 F 重新定位。 | 只提起 B，取消后原连线恢复。定位后没有残留提示。50% 显示完整卡片，低于 20% 只留节点和线。 |
| EO03 | 框选密集节点，追加和反选，拖动整组。在有很多文件夹的资产浏览器中滚动后拖动资产到文件夹。 | 选中范围、组内连线和落点正确，平移时没有持续卡顿。 |
| EO04 | 在大地图副本上连续画十笔，撤销、重做，再打开大型结构并移动选区。切换场景后再回来，保存重开。 | 笔画和选区位置正确，不出现上一场景的预览或错位光源。 |
| EO05 | 交替打开两个场景，重复预览和取消地形构建，关闭编辑器。使用本地 PNG 的节点可换图后重新构建。 | 新图生效，取消不覆盖上次成功构建。内存可随缓存波动，相同循环预热后不应持续累增。关闭后进程退出。 |

反馈请附编号、操作顺序、缩放比例和截图。若内存持续上涨，请附重复次数、起止内存和使用的工程。1.2.0 正式版等待用户确认。

## 开发回归

```powershell
build/worldbench_ui_tests.exe --outline-only
ctest --test-dir build --output-on-failure -R "^worldbench_(terrain_design_ui|stability_ui|ui_kit|terrain_editing|terrain_library|terrain_stress|stability_core|map_workflow|pool_optics|updates|release_gate)$"
```

性能对照单独运行。设置 `WB_SWITCH_PAIRS=50` 后运行 `build/worldbench_ui_tests.exe --map-workflow`，记录 100 次场景切换的私有字节和句柄，结束后还原环境变量。正式打包执行全量测试、Wicked 和 DXR 验证、升级及下载校验。
