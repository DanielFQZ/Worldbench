# Worldbench

Worldbench 是一个面向大型 Minecraft 世界的开源 3D 地形与资产编辑器。它把体素雕刻、实时预览、程序化实例和 Minecraft 导出放在同一个创作工作流中，目标是让 8K、16K 以及更大地图可以被持续编辑和预览。

## 当前版本

预览版 **[1.2.0-pre.8](https://github.com/DanielFQZ/Worldbench/releases/tag/v1.2.0-pre.8)** 为地形、地表材质和 PCG 图加入三档缩放、构建状态灯和带说明的节点组。选择节点后单击「节点组」即可编组。拖动组标题可移动整组。大纲支持 Ctrl 多选、Shift 连选和右键操作，编组随本机布局保存。升级前请先备份整个项目目录。早期预览版可能丢失多边形轮廓，1.1.0 无法读取新分区格式。详见 [开发文档 §12.96](DEVELOPMENT.md)。

当前正式版本为 **[1.1.0](https://github.com/DanielFQZ/Worldbench/releases/tag/v1.1.0)**。新增地形节点编辑、河湖与岩浆、结构路网、可共享快捷键预设和可选的 Wicked · DXR 近景光追。Minecraft 资源与导出基线为 **1.20.1**。已有用户可通过「帮助 → 检查更新」升级。开发记录见 [DEVELOPMENT.md](DEVELOPMENT.md) §12.88。

分区与标记面板统一使用 [Worldbench.UI](app/qml/Worldbench/UI)，附 [QML 示例](examples/UiKit.qml)。

## 已实现能力

- 体素地形的 3D 视口编辑，支持抬升/降低、整平、涂绘、平滑和选区操作
- 近景高精度方块网格与远景高保真地形预览
- 高度图地貌实例，支持位置、旋转、缩放、智能混合和实时变换预览
- PCG 地表材质、植被散点和封闭结构资产
- Minecraft JAR 与资源包导入，方块纹理、模型和中文方块名称读取
- 建筑、植物、洞穴等结构资产的导入、资产库管理、缩略图和实例放置
- 天光、平行光、阴影、天空图、水体、反射和水下雾预览
- MCP 接口，可由支持 MCP 的 LLM 客户端读取和编辑工程
- Minecraft Java 1.20.1 地图导出
- GitHub Releases 更新检查和 Windows x64 直接更新

## 快速开始

1. 从 [Releases](https://github.com/DanielFQZ/Worldbench/releases) 下载 Windows x64 安装包。
2. 首次启动导入 Minecraft 1.20.1 客户端 JAR 或资源包；后续启动校验来源并恢复本地缓存，无需重复解压和解析。
3. 新建或打开 `.wbench` 工程，在 3D 视口中编辑地形和资产。
4. 使用“文件 → 导出 Minecraft 1.20.1”生成游戏存档。

测试步骤和当前限制见 [TESTING.md](TESTING.md)，完整路线与审计记录见 [DEVELOPMENT.md](DEVELOPMENT.md)。

## 构建

构建环境为 Windows x64、Visual Studio 2022、Qt 6.8.3 MSVC x64、CMake 3.24 或更高版本及 Python 3.11+。构建前需要准备 Qt ShaderTools、Qt Multimedia（含 FFmpeg 后端）和可用的 CMake/Ninja。

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Package
powershell -ExecutionPolicy Bypass -File scripts/package.ps1
```

先提交代码和文档，保持源码工作树干净。`build.ps1 -Package` 强制完整回归并生成可运行目录（不可搭配 `-SkipTests`），`package.ps1` 会生成 Windows x64 ZIP、Inno Setup 标准安装包、自签名证书和 SHA-256 校验文件。安装器支持自选安装目录、开始菜单/桌面快捷方式、`.wbench` 文件关联和标准卸载；卸载时可选择是否删除 `Documents\\Worldbench` 用户数据。自签名证书用于标识和完整性校验，Windows 初次运行时可能显示发布者未受信任。

## 致谢

感谢 Turánszki János 和 [Wicked Engine](https://github.com/turanszkij/WickedEngine) 的贡献者。Worldbench 使用其屏幕空间间接光采样算法，并在 [Windows 模块](src/WickedSurface.cpp) 中使用 Wicked Engine 的 D3D12 设备、渲染路径、后处理和共享纹理。体素绘制和 DXR 光追由 Worldbench 实现。详见 [MIT 许可](licenses/WickedEngine-MIT.txt)。

Windows 版默认使用 Qt。点击底栏渲染状态，或到「偏好设置 → 性能与精度 → 视口渲染模式」选择「Wicked Engine」或「Wicked Engine + 硬件光追」。打开「环境预览 → 启用光照预览」及「太阳投影阴影」，在偏好设置中开启「间接光」。靠近冰面或玻璃斜看画外物体的倒影。底栏显示「Wicked · DXR」时当前画面使用了光追。选择会保存在个人设置里。`Worldbench.exe --wicked-preview` 和 `Worldbench.exe --wicked-dxr` 可分别临时试用两种模式。

水和岩浆露天液面低于方块上沿 1/8 格。三种模式的主要水面都能映出冰和玻璃。近景 DXR 还支持冰和玻璃相互映照，可合成最多两层透明表面及后方实体。Qt 和普通 Wicked 的冰和玻璃表面使用环境反射。

光追需要 DXR 1.1、Shader Model 6.5 和资源绑定层级 2 或以上，使用额外显存。近景支持光追阴影、一次间接光反弹和反射。远景使用光栅渲染，设备不可用或资源加载时可回退。构建 Windows 模块时给 `scripts/build.ps1` 传入 `-WickedEngineRoot` 和 [固定源码版本](https://github.com/turanszkij/WickedEngine/tree/755b51790c7d0e17032e5cf4c7f9127b91fbeb9a) 的本地路径。使用 Windows SDK 的 `dxc` 编译光追着色器，在支持的设备上可加 `-ValidateDxr` 验证。

## 许可

Worldbench 以 GNU GPL v3.0 发布，详见 [LICENSE](LICENSE)。第三方组件和资源的许可信息见 [licenses](licenses)。Minecraft JAR、资源包和用户资产不随项目分发。

---

# Worldbench (English)

Worldbench is an open-source 3D terrain and asset editor for large Minecraft worlds. It combines voxel sculpting, live preview, procedural instances, asset authoring, and Minecraft export in one workflow, with 8K, 16K, and larger worlds as the long-term target.

## Current version

**[1.2.0-pre.8](https://github.com/DanielFQZ/Worldbench/releases/tag/v1.2.0-pre.8)** adds three zoom levels, build indicators and annotated groups to terrain, surface material and PCG graphs. Select nodes and click Group, then drag the header to move the group. Use Ctrl to toggle rows and Shift to select a range in the outliner. Right-click for actions. Groups are saved in the local layout. Back up your entire project directory before upgrading. Early previews can lose polygon outlines. Version 1.1.0 cannot read the new partition format.

The current stable release is **[1.1.0](https://github.com/DanielFQZ/Worldbench/releases/tag/v1.1.0)**. It adds node-based terrain editing, rivers, lakes and lava, structure-based road networks, shareable keymaps and optional near-field ray tracing with Wicked · DXR. Minecraft resources and export target **1.20.1**. Use Help → Check for Updates to upgrade. See [DEVELOPMENT.md](DEVELOPMENT.md) §12.88 for release details.

The partition and marker panels share [Worldbench.UI](app/qml/Worldbench/UI). See the [standalone QML example](examples/UiKit.qml).

## Features

- 3D voxel terrain editing with raise/lower, flatten, paint, smooth, and selection tools
- High-fidelity near terrain and distant terrain preview
- Heightmap terrain instances with transform controls, smart blending, and interactive previews
- PCG surface materials, vegetation scattering, and enclosed structure assets
- Minecraft JAR and resource-pack import with block textures, models, and localized block names
- Asset library with imported structures, thumbnails, folders, dependencies, and scene instances
- Preview lighting, shadows, sky images, water, reflections, and underwater fog
- MCP integration for LLM-assisted project inspection and editing
- Minecraft Java 1.20.1 world export
- GitHub Releases update checks and direct Windows x64 updates

## Getting started

1. Download the Windows x64 installer from [Releases](https://github.com/DanielFQZ/Worldbench/releases).
2. Import a Minecraft 1.20.1 client JAR or resource pack once. Subsequent launches validate the sources and restore a local cache without repeating archive extraction and parsing.
3. Create or open a `.wbench` project and edit the terrain and assets in the 3D viewport.
4. Use “File → Export Minecraft 1.20.1” to create a playable world.

See [TESTING.md](TESTING.md) for verification steps and current limitations. The audited roadmap is in [DEVELOPMENT.md](DEVELOPMENT.md).

## Acknowledgements

Thanks to Turánszki János and the [Wicked Engine](https://github.com/turanszkij/WickedEngine) contributors. Worldbench adapts their screen-space diffuse sampling. The [Windows module](src/WickedSurface.cpp) uses a custom Wicked Engine render path, D3D12 device, post-processing and shared textures. Worldbench implements voxel rendering and DXR ray queries. See the [MIT license](licenses/WickedEngine-MIT.txt).

Windows defaults to Qt. Click the renderer in the status bar or open **Preferences → Performance → Viewport renderer** to select **Wicked Engine** or **Wicked Engine + hardware ray tracing**. Enable lighting preview and sun shadows in Environment and indirect light in Preferences. Look across ice or glass at an angle to see reflections of nearby objects outside the view. **Wicked · DXR** indicates a ray-traced frame. The app saves your choice in your preferences. To try either mode for one session, run `Worldbench.exe --wicked-preview` or `Worldbench.exe --wicked-dxr`.

Exposed water and lava sit 1/8 block below the rim. In all three modes the dominant water plane reflects ice and glass. Nearby DXR reflections also show glass in ice and ice in glass, compositing up to two transparent surfaces over the opaque background. Ice and glass use environment reflections in Qt and standard Wicked mode.

Ray tracing requires DXR 1.1, Shader Model 6.5 and Resource Binding Tier 2 or higher. It uses additional video memory for nearby shadows, single-bounce indirect light and reflections. Distant views use rasterization. The renderer can fall back during loading or on unsupported devices. To build the Windows module, pass `-WickedEngineRoot` and the local path to the [pinned source](https://github.com/turanszkij/WickedEngine/tree/755b51790c7d0e17032e5cf4c7f9127b91fbeb9a) to `scripts/build.ps1`. The ray shaders use `dxc` from the Windows SDK. Add `-ValidateDxr` on supported hardware to run the GPU checks.

## License

Worldbench is released under the GNU GPL v3.0. See [LICENSE](LICENSE). Third-party licenses are listed in [licenses](licenses). Minecraft JARs, resource packs, and user assets are not distributed with the project.
