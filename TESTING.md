# Worldbench 1.2.0 · ER 测试单

从「帮助 → 检查更新」或 [GitHub 正式版](https://github.com/DanielFQZ/Worldbench/releases/tag/v1.2.0) 安装。先保存修改并备份完整工程目录，重启后在「关于」核对版本。建议用 SeamAtlas-12K 副本。1.1.0 无法读取新版分区，早期预览版可能丢失多边形数据。实现和统计见[开发文档 §12.101](DEVELOPMENT.md)。

## 手动验收

| 编号 | 操作 | 预期 |
|---|---|---|
| ER01 | 开启太阳、阴影、水面和倒影，在设置中选择 Wicked Engine + 硬件光追。打开大工程，飞近陆地后停稳。 | 初次准备可短暂使用 Qt，资源完成后切到 Wicked · DXR。全图俯瞰时可显示 Wicked · 远景。若持续停在 Qt，记录悬停提示。 |
| ER02 | 拉远到能看到整张地图，检查最小的岛、海岸和分区拼接处。贴地飞行、快速转身，再拉回全图。切换 Qt 和 Wicked 对比。 | 所有启用分区都可见。未编辑的空洞仍为空，水面不缺片，远处地形不会因距离消失。 |
| ER03 | 从浅海飞向深水和湖岸。抬升海床、修改海面高度、移动地形后撤销。检查排海区、河湖与近远景交界。 | 等深区域连续，岸边跟随地形。水深过渡、倒影和遮挡正常，原本无水的位置没有新增海面。 |
| ER04 | 同时打开场景和资产视口，在两个窗口切换渲染模式后回到场景。若恰好遇到显存压力，观察右下角再关闭空闲视口。 | 若发生超限，会提示网格、纹理或绘制限制并显示完整 Qt 画面。显存预算恢复后活动视口自动重试。无需刻意耗尽显存。 |
| ER05 | 在大图连续涂画，拖动复杂实例组后立即再移动，撤销并保存副本后重开。 | 编辑时可见反馈，结果收敛后渲染恢复，海面和地形不回弹。 |
| ER06 | 在全图快速框选，拖标记卡片到场景后画出矩形。右键实例并在大纲中定位。 | 松手位置与框选终点一致，卡片能落到目标位置，定位保留原多选。 |

反馈请附编号、工程名、机位、显卡和右下角悬停提示。

## 正式版升级

- ER07 分别从 1.1.0 和 1.2.0-pre.12 的独立副本升级。核对版本号、程序文件、项目内容与共享库。再次检查更新时不得把同版本或旧预览版当作新版。
- ER08 在项目副本里创建第二个场景，复用已有资产，调整分区、基础地面与海面，保存重开后检查各场景的内容和引用。

## 开发回归

在已编译带 Wicked 模块的 Release 目录并配置好 Qt 运行环境后执行。复现 12K 测试时将 $atlas 指向完整副本的 .wbench 文件，$out 指向尚不存在的证据目录。每次测试使用新目录。

~~~powershell
ctest --test-dir build --output-on-failure
./build/worldbench_dx12_tests.exe --wicked --dxr
./build/worldbench_render_tests.exe --renderer-switch
$env:WB_TEST_MESH_BUDGET_MIB='900'
try {
    ctest --test-dir build -V -R '^worldbench_terrain_library$'
} finally {
    Remove-Item Env:WB_TEST_MESH_BUDGET_MIB
}
$env:WB_DX12_INTEROP='2'
$env:WB_DX12_PRESENT='1'
$env:WB_DX12_RAYTRACING='1'
try {
    ./build/worldbench_render_tests.exe --renderer-benchmark $atlas $out --seam-atlas
} finally {
    Remove-Item Env:WB_DX12_INTEROP,Env:WB_DX12_PRESENT,Env:WB_DX12_RAYTRACING
}
~~~

在独立进程重复 Qt 和 Wicked 光栅对照。检查 frames.json 的 coverage_complete、实际后端、主画面与效果绘制数、几何预算、积压以及两次全图水面绘制增量。用真实 WorldbenchMcp.exe --pid 连接隔离进程，调用 world_info 核对 rendering.active_renderer、dxr_active、shared_limit、shared_pending、shared_frame_dropped 和帧标识。发布前验证预览版及稳定版升级、模块缺失回退、安装包摘要和线上下载。
