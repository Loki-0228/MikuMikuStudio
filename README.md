# MikuMikuStudio (MMS)

[English](#english) | [中文](#中文) | [日本語](#日本語) · [Releases](https://github.com/Loki-0228/MikuMikuStudio/releases) · [Docs](docs/README.md)

Windows ABI builds pair `MikuMikuStudio.exe` with a matching `MMDFacade.dll` (legacy x64 `MMDPlugin` packages support simultaneous 9.32 and 9.26 layouts isolated by folder).

当前 Windows ABI 完整档由同一构建的 `MikuMikuStudio.exe` 与配套 `MMDFacade.dll` 组成（原版 x64 `MMDPlugin` 支持按目录隔离的 9.32 与 9.26 双布局同进程并行）。

Windows ABI 完全版は、同一ビルドの `MikuMikuStudio.exe` と `MMDFacade.dll` を組み合わせて使用します（旧 x64 `MMDPlugin` はフォルダー別分離により 9.32 と 9.26 の同時稼働に対応）。

<details>
<summary>Developer &amp; platform docs / 开发与平台文档 / 開発・プラットフォーム資料</summary>

- [Plugin SDK / 插件 SDK / プラグイン SDK](sdk/mms/README.md)
- [Facade installation / Facade 安装 / 導入方法](docs/MMDFACADE.md)
- [Agent guide / 架构与需求查询 / 設計と要件の検索](docs/SKILL.md)
- [Platform builds / 分平台编译与验收 / プラットフォーム別ビルド](docs/development/pipeline-and-platforms.md)
- [Linux builds / Linux 无界面与 GPU 构建设计 / Linux ビルド](docs/development/linux-build.md)
- [Compact editor prototype / 小屏编辑原型 / 小画面向け試作](docs/ui/compact-editor.html) · [Design spec / 设计规范](docs/ui/compact-editor.md)

</details>

---

## English

MikuMikuStudio (MMS) is a Windows desktop application for creating and editing MMD dance animations. The following sections describe the current MMS-ABI source architecture, single-Facade legacy compatibility, and features.

### ABI architecture refactoring

- **Unified C ABI 1.0**: Plugins receive `MmsHostV1` and query full service tables with `(name, 1, 0)` through `queryService`, with no linking against the host EXE or legacy bridges. Native DLLs can embed `MMS_PLUGIN_MANIFEST_V1` as an `RCDATA` resource or be auto-discovered by exporting `MMSPluginGetApi` (assigned a deterministic `auto.native.*` ID). *(Note: ABI changes are currently folded directly into `1.0`; once third-party plugins appear, we will consider stopping flattening and moving to versioned evolution.)*
- **Modular service surface**: Core capabilities are separated into explicit services declared under `sdk/mms/include/mms/` and wired in `src/plugins/manager.cpp`:
  - Scene, animation & data: `mms.scene`, `mms.scene.evaluate`, `mms.scene.topology`, `mms.animation.time`, `mms.animation.layers`, `mms.animation.bone_curve`, `mms.edit`, `mms.events`, `mms.tasks`, `mms.data.schema`, `mms.formats`, `mms.settings`, `mms.cache`, `mms.storage`.
  - UI, layout & refresh: `mms.ui`, `mms.ui.catalog`, `mms.ui.surface`, `mms.ui.layout`, `mms.ui.layout.session`, `mms.ui.style`, `mms.ui.canvas`, and asynchronous `mms.ui.refresh` (`bind`, `subscribe`, `property`, `dependencies`, `state`), plus gesture/HUD interfaces on modern Windows builds.
  - Compute & rendering: `mms.compute.deformer`, `mms.compute.parameters`, `mms.render`, `mms.render.image`, and DX12 extensions (`mms.render.dx12.material`, `mms.render.dx12.postprocess`, `mms.render.dx12.depth-transfer`, `mms.render.dx12.export-history`, plus named frame layers).
- **Shared history and transactional editing**: `SharedHistory` unifies undo/redo and state transitions across native host edits, ABI plugins, and legacy plugin callbacks.
- **Separated platform backends**: Windows keeps Win32 + DirectX (`modern-x64` and `win7-x64` built independently). The repository also houses cross-platform core, Linux headless/Vulkan compute (including a Verlet/Jacobi cloth solver), Qt adaptive compact layout (`QSplitter` for landscape/portrait), and macOS/iOS arm64 CI build entries (pending Apple SDK/hardware verification where noted in docs).

### Single-Facade legacy compatibility

- **One `MMDFacade.dll`, simultaneous dual layouts**: The Windows full build ships a single `MMDFacade.dll` alongside `MikuMikuStudio.exe`, supporting **MMD 9.32** and **9.26** x64 layouts simultaneously in the same process with per-module isolated `MMDMainData` views, version/EXE-hash thunks, and shared writeback arbitration.
- **Zero-rename & folder-based layout isolation**: Neither renaming the executable to `MikuMikuDance.exe` nor installing extra `MMDPlugin.dll` / `MMHack.dll` proxies is required. Place 9.32 packages under `plugins/legacy932/` and 9.26 packages under `plugins/legacy926/` (defaults to 9.32 when both are empty; when both contain packages, each module binds to its folder's layout in parallel). Legacy `MMEffect.dll` remains one instance per process.
- **Two isolated paths**:
  - **Legacy MME**: Forwards 37 `Exp*` host exports and provides a built-in MME bridge (with optional explicit external MMHack selection), preserving D3D9 / D3D9On12 rendering when legacy effects are active.
  - **Legacy MMDPlugin**: Exposes legacy entries such as `getHWND` and `createWM_APP_ID`, isolating memory views by layout version and bridging menus, input, drawing, and device events.
- **Controlled `MMDMainData` writebacks**: `legacy_mmd_plugin.cpp` routes legacy callback mutations through `LegacySceneSession` and `SharedHistory` for controlled writebacks including `select_object`, `select_bone_type`, `object_list_scroll`, global row/display flags, `physics_mode`, `floorVisible`, `self_shadow_mode`, `self_shadow_param`, `is_orthographic`, `fov`, `light_direction`, and camera pose scalars—preventing silent corruption or bypassed undo history.

### Installing legacy MMD 9.32 / 9.26 plugins

1. Extract each x64 legacy plugin package (DLL plus its dependencies/resources) into a subfolder under its matching layout directory: `plugins/legacy932/<package>/` for **9.32** plugins and `plugins/legacy926/<package>/` for **9.26** plugins. Both directories can coexist in the same installation—the host isolates their 9.32 and 9.26 views per module (keep only one `MMEffect.dll` per installation).
2. Ensure `plugins/config.json` sets a sufficient `maxDepth` (the Facade release package defaults to `maxDepth: 2`; depth resets to `0` inside `plugins/legacy932/` and `plugins/legacy926/`).
3. Restart `MikuMikuStudio.exe`. The host detects `plugins/legacy932/` and `plugins/legacy926/` automatically and binds each module to its matching **9.32** or **9.26** layout view.

### Recent ABI additions

- **DX12 named frame layers & compositing**: Cooperative layer producers and host compositor ABI, paired with M4Layer-style named layer compositing, model filtering, and alpha cutout in the path-tracing plugin.
- **Per-model hybrid physics routing**: Per-model backend assignment with proxy isolation and UI, allowing external physics plugins (Bullet3, PPFBone, PhysX 5, Nedo) to coexist with the built-in Bullet 2.75 solver.
- **Fitted outline hull**: DX9/DX12 renderers use a fitted outline hull and remove the old vector outline path.
- **Unified touchpad gestures & HUD**: Precision touchpad and touch gestures route to the unified camera with live readout alongside two-finger pan/pinch in the viewport, timeline, and curve editor.
- **Enhanced camera**: Supports expanded camera workflows including multi-camera management alongside the existing camera controls.
- **Legacy config import & managed cache**: Imports `MMV.Deformer` v2–v4 (`.vmm`) and `MMV.Preset` v1 (`.vem`) configs via `mms.data.schema` with strict float validation; moves `video_source_index.dat` into the managed cache directory with safe inspection/clearing in the cache manager.
- **Cross-zero & signed history editing**: Supports cross-zero signed paste for global and model keys (421 display and 422 mirror paste, rejecting ambiguous duplicate bone names) and HIS-02 pass-over/exact overwrite relinking for signed key moves.

### Features

- **Models**: PMD / PMX loading (incl. BDEF4/SDEF weights), bone trees, IK,
  morphs, toon rendering
- **Animation**: VMD load/save, VPD export, frame editor (bone / morph /
  camera / lighting / self-made expression / accessory tracks), and frame playback with physics preview
- **Bone box selection**: The full build uses the former Box-sel button for Scale. In Select mode, hold Shift and drag with the left mouse button in the viewport to select a box.
- **Frame sequence scatter**: Select morph keys on at least two frames and choose Edit → Scatter selected frame sequence. Set a target range, gap, and speed. Each copy scales the selected keys’ frame offsets by the inverse speed and is placed after the previous copy. Preview / reroll regenerates the placement, and Scatter inserts it. Source keys stay intact. Conflicting or incomplete copies are skipped.
- **Project frame rate scaling**: In Edit → Project-wide frame rate scaling, enter both rates, preview, then apply. Adjacent camera cuts are preserved by default. Compression may lose motion detail. Applying opens Save As.
- **Real-time physics stepping**: Built-in physics uses a fixed step at 60 Hz by default. Real-time physics settings lets you adjust ERP, CFM, substeps, the base rate, and the multiplier, or follow the playback FPS.
- **Physics**: Bullet 2.75 rigid bodies + constraints (6DOF spring),
  deterministic solve order, physics baking and per-frame bone-motion
  resampling. Supports frame ranges, ERP/CFM, substeps, simulation rate,
  undo/cancel, and unencrypted UTF-8 JSON presets. The baking UI has English,
  Chinese, and Japanese labels and tooltips, with Bullet defaults. See
  [physics baking](docs/guides/physics-baking.md).
- **Mesh baking and export**: Alembic export includes MME vertex deformations. Exporting ABC and baking into the project can be selected
  independently; project baking warns about its effects. Clear mesh bake
  restores live deformation for the current model or all objects while keeping
  disabled FX disabled. See [mesh export and baking](docs/guides/mesh-export.md).
- **Rendering**: Native DX12 preview and GPU skinning with DX9/CPU fallback when
  DX12 is unavailable; MME Effect support, toon textures, ground shadows,
  stereoscopic 3D (NVIDIA 3D Vision), and separate device choices for main
  rendering and vertex processing
- **Multimedia**: Imports many audio formats and MP4/MOV video through Windows
  Media Foundation, depending on installed Windows media components;
  plays Wave audio; records AVI through installed DirectShow codecs, MP4/H.264
  through Media Foundation, and transparent MOV. The export dialog lists
  registered H.264 encoders and supports aspect-ratio-preserving output sizes.
  VSQ and Kinect input are also supported.
- **UI and compatibility**: English/Chinese/Japanese interface, Unicode file paths, timeline, accessory editing, undo/redo
- **Automatic editing capacity**: Names retain complete Unicode text; bone, morph, display, camera, light, shadow, gravity, and accessory key pools grow as needed without capacity settings, and display groups / facial display lists retain counts beyond original byte fields. Frame numbers extend through 2,147,483,646 with checked arithmetic and precise playback timing for adjacent keys (bounded by memory and file field sizes).
- **Image sequence export and backups**: Supports image sequence export with configurable directory, filename prefix, image format, and frame range. Auto-save settings control interval (minutes), backup directory (default `data/backups`), max count, and rotation without overwriting manual saves. Crash recovery remains active even when periodic backups are off, prioritizing the latest safe snapshot on fatal errors (including plugin crashes) and recording `crash_backup=` in `cache/logs/error-*.log`.
- **Viewport and shadow controls**: The full build supports window-matched viewports, low-resolution preview (nearest-neighbor upscaling), and supersampling without changing export dimensions, rendering HUD/toolbars at display resolution with adaptive layout and counting completed submitted scene frames for FPS. Fixed and dynamic self-shadow precision share one slider, Fine Shadow doubles baseline resolution (2048 → 4096), and enhanced filtering is on by default (can be disabled for standard depth sampling).
- **Outlines, anti-aliasing, and project settings**: Defaults to classic MMD outlines, with optional **Outline overflow control** (Settings → Rendering & Devices → Model appearance → Model outlines, 25% default push-back, saved per installation) to retract front-facing hull extrusion. Offers MSAA, FXAA, motion-vector TAA, and SMAA (1x and T2x, standard or diagonal/corner enhancement), using GPU vertex-texture capture when supported, temporal sampling for single-frame and image-sequence exports, and [PMM v2 extension](docs/reference/pmm-extensions.md) persistence without overwriting local defaults. Optional `MMSNvidiaAAFix.dll` beside `MikuMikuStudio.exe` adds Help-menu install/uninstall for the NVIDIA-only MSAA white-edge/seam driver fix.
- **Curve editor**: Native curve editor for nine bone channels (position, XYZ rotation, scale) plus morph, camera, lighting, self-shadow, gravity, and accessory tracks, supporting shape-preserving key insertion, numeric control points, slope/weight dragging, and keyframe navigation. See [MMS native feature audit](docs/records/development/features.md#record-mms-native-features-audit).
- **Native bone scaling**: Uniform and XYZ controls support local, global, and view axes for every bone; PMM preserves full scale data, and VMD stores scale in a versioned tail extension while preserving its standard prefix. See [bone scaling](docs/guides/bone-scaling.md).
- **Extended self-shadow range**: Removes the original MMD restriction on self-shadow generation range (note: because MMS changes the self-shadow lighting mode, non-rendered models containing a skybox may appear completely dark compared to original MMD).
- **Dynamic shadow scaling**: Matches shadow-map resolution to projected geometry density within shadow-quality and device limits, sharing one shadow-range slider with fixed precision and preserving coverage at high precision.
- **Error reporting**: Writes no log files by default (diagnostic file tracing can be enabled explicitly); fatal errors open a modal window copyable with `Ctrl+C`, with `build/symbols/` PDBs resolving source lines.
- **IME and hotkeys**: Letter hotkeys (`P` play/stop and `A/S/D/F/G/H/I/J/K/L/U/V/X/Z/B/C/R`) remain active with a Chinese/Japanese IME enabled, except inside text fields.
- **Transparent sorting preference**: Provides five selectable sorting levels (including disable) to tune transparency ordering per scene.
- **Playback and output frame rates**: **View → Playback frame rate…** accepts 1–240 FPS (default 30) and adjusts timeline ticks/second highlights; display cap can follow playback FPS or use fixed 30 / 60 / unlimited. **Adjacent-key interpolation (camera/accessory/shadow)** (off by default) evaluates interpolation curves between adjacent keys during playback while preserving explicit Step cuts. **Video export** inherits the playback range and remembers output FPS for the session (settings apply to the current session).

### Building from Source

Dependencies: Windows 10/11, Visual Studio 2022 (v143 toolset + Desktop
development with C++ workload), [CMake](https://cmake.org/) ≥ 3.21,
[Conan](https://conan.io/) 2.x.

Choose a [Windows preset](CMakePresets.json). Prepare the [modern Bullet dependencies](recipes/bullet275-softbody/README.md) or follow the [Win7 instructions](docs/development/win7-build.md). Keep separate build trees and package manifests. Windows uses Win32 and DirectX. Qt and Vulkan are excluded.

```bat
cmake --preset modern-x64
cmake --build --preset modern-x64-release --target MikuMikuStudio
```

The modern presets use Windows SDK 10.0.26100.0 and enable [gestures and HUD input](docs/abi/windows-gestures.md) by default. Use a touchscreen or a supported precision touchpad to pan with two fingers or pinch to zoom in the viewport, timeline and [native curve editor](docs/guides/animation-curves.md#移动和缩放视野).

The modern target writes `build/modern/Release/MikuMikuStudio.exe` and `MMDFacade.dll`. The separate Win7 target uses `build/cmake/Release/`, DX9 and CPU skinning. Regenerate Conan files when moving the checkout. The
DirectShow push source used for AVI is linked into the executable, and MP4
recording uses Windows Media Foundation; neither recording path requires an
external `MMDxShow.dll`. Other build products stay out of the runtime directory
with static libraries, import libraries and debug symbols kept in the build tree. Default Toon
textures are embedded in the executable, so no extra Toon files are required.
To change the default rendering style, place any of `toon01.bmp` through
`toon10.bmp` in the `Data/` directory next to `MikuMikuStudio.exe`, then restart
MMS. Each readable file overrides its corresponding embedded texture.
Missing or unreadable files fall back to the embedded defaults. Models with
their own Toon textures continue to use those textures. A release tree
contains the shipped files only:

```bat
cmake --install build/modern --config Release --prefix build/install/modern-x64
```

The source repository does not contain compiled release packages. Archives
attached to GitHub Releases are binary distributions, not source files.
`res/assets/` contains application resources; `docs/images/` contains images
used by the documentation.

Regression tests are never part of a release artifact (excluded from the default
build, no install rule). To run them:

```bat
cmake --preset modern-x64 -DMIKUMIKUSTUDIO_BUILD_INPUT_TESTS=ON
cmake --build build/modern --config Release --target keyboard_input_tests
ctest --test-dir build/modern -C Release -R keyboard_input_regressions --output-on-failure
```

For another target, use its own dependency lock and build directory. See [platform builds](docs/development/pipeline-and-platforms.md).

### MikuMikuEffect (MME)

Keep the matching `MMDFacade.dll` beside the Windows ABI executable. Install one compatible x64 `MMEffect.dll` in `plugins/legacy932/MME/` (or `plugins/legacy926/MME/` if targeting 9.26; keep only one `MMEffect.dll` per installation). Restart MMS. The built-in bridge works without renaming the EXE or adding a startup proxy. See [MME packages](docs/LEGACY_MME_PACKAGES.md) and [effect assignment](docs/guides/effects.md).

### Contributions

This project modifies code that [XiaHan](https://blog.han.moe)
reverse-engineered from the original 32-bit mmd932 and refactored into the
[MikuMikuStudio](https://github.com/jstzwj/MikuMikuStudio) port, which carried
out the bulk of the behavior-level port and the x64 alignment. 洛琪
(GitHub: [Loki-0228](https://github.com/Loki-0228)) maintains this repository
and contributes MME compatibility work, Chinese UI improvements, playback and
input fixes, crash diagnostics, and build and release organization.

For feedback and bug reports, you can also reach out on X (Twitter) at
[@luoqi268](https://x.com/luoqi268). If you have a GitHub account, please
prefer [GitHub Issues](https://github.com/Loki-0228/MikuMikuStudio/issues)
for easier issue tracking.

### Acknowledgments

- Yu Higuchi (樋口優), original author of
  [MikuMikuDance](https://learnmmd.com/downloads/), whose application provides
  the behavior and feature reference for this project.
- [Bullet Physics](https://github.com/bulletphysics/bullet3) developers and
  contributors, for the physics engine used in this project (zlib license).
- [XiaHan](https://blog.han.moe), who reverse-engineered the original 32-bit
  mmd932 and refactored it into the code this project modifies, and the other
  contributors to the
  [MikuMikuStudio port](https://github.com/jstzwj/MikuMikuStudio).
- 舞力介入P, original author of MikuMikuEffect (MME), for bringing effect
  extensions to MMD. See the [MME introduction coauthored by its creator](https://codezine.jp/article/detail/5997).
- MME community effect authors and contributors, for sharing effects,
  tools, and knowledge.
- [@DanFessler](https://x.com/DanFessler), for the Silhouette Hull outline
  concept that inspired MMS's Silhouette Hull outline implementation.
- 老面星星 (StarNoodle495) for continued testing and suggestions ([BowlRoll](https://bowlroll.net/user/182602)); 沙拉酱 ([Bilibili](https://space.bilibili.com/3493080791517295)) and 肖尔万 ([Bilibili](https://space.bilibili.com/506630118)) for technical guidance; and 微波叮桃子 ([AplayBox](https://www.aplaybox.com/u/972840773)), 靡苦居士 ([Bilibili](https://space.bilibili.com/8545990)), 幽灵_U0 ([Bilibili](https://space.bilibili.com/454701392)), and 低智商鼻嘎 for testing and bug reports.

### License

The original and modified MMS-ABI host may be redistributed free of charge. Monetizing the host itself is prohibited. Plugins and works made with the host may be sold subject to the licenses of the plugins and assets used. See the [host license](LICENSE) and the [adaptive UI template license](third_party/native_ui/LICENSE). Third-party components follow their own licenses:
Bullet Physics (zlib), Alembic and Imath (BSD-3-Clause), MinHook (BSD-2-Clause), DirectX SDK / Windows SDK (Microsoft EULA). Export dependency notices are in [licenses](licenses/README.md).

---

## 中文

MikuMikuStudio（MMS）是用于制作和编辑 MMD 舞蹈动画的 Windows 桌面应用。以下说明以当前 MMS-ABI 源码为准，并结合提交记录补充结构重构、单 Facade 兼容机制及新增功能。

### ABI 版本结构重构特色

- **统一 C ABI 1.0**：宿主通过 `MmsHostV1` 与 `queryService(name, 1, 0, ...)` 提供完整服务表，原生插件无需链接宿主 EXE 或旧插件桥。支持在 DLL 中嵌入 `MMS_PLUGIN_MANIFEST_V1`（`RCDATA` 资源）描述清单，也支持仅导出 `MMSPluginGetApi` 的无清单自动发现（生成确定性 `auto.native.*` ID）。*（注：当前阶段 ABI 变更仍直接拍扁合入 `1.0`；待有第三方插件出现后，再考虑停止拍扁并转为按版本演进。）*
- **模块化服务分层**：能力按职责拆分到 `sdk/mms/include/mms/` 并在 `src/plugins/manager.cpp` 注册：
  - 场景、动画与数据：`mms.scene`、`mms.scene.evaluate`、`mms.scene.topology`、`mms.animation.time`、`mms.animation.layers`、`mms.animation.bone_curve`、`mms.edit`、`mms.events`、`mms.tasks`、`mms.data.schema`、`mms.formats`、`mms.settings`、`mms.cache`、`mms.storage`。
  - 界面、布局与异步刷新：`mms.ui`、`mms.ui.catalog`、`mms.ui.surface`、`mms.ui.layout`、`mms.ui.layout.session`、`mms.ui.style`、`mms.ui.canvas` 及 `mms.ui.refresh`（含 `bind`、`subscribe`、`property`、`dependencies`、`state`），现代 Windows 档同时启用手势与 HUD 接口。
  - 计算与渲染：`mms.compute.deformer`、`mms.compute.parameters`、`mms.render`、`mms.render.image` 及 DX12 扩展（`mms.render.dx12.material`、`mms.render.dx12.postprocess`、`mms.render.dx12.depth-transfer`、`mms.render.dx12.export-history` 与命名帧图层接口）。
- **共享历史与事务化编辑**：引入 `SharedHistory` 统一宿主原生操作、ABI 插件和旧版插件回调的编辑事务与撤销/重做。
- **跨平台后端解耦**：Windows 保持 Win32 + DirectX（现代档 `modern-x64` 与 Win7 档 `win7-x64` 独立构建）；仓库另有跨平台核心、Linux 无界面/Vulkan 计算（含 Verlet/Jacobi 布料求解器）、Qt 横竖屏自适应 `QSplitter` 紧凑布局及 macOS/iOS arm64 构建工作流入口（部分 Apple 平台仍待真机与 SDK 验证）。

### 单 Facade 兼容特色

- **单个 `MMDFacade.dll` 支持双布局同进程并行**：Windows 完整档只交付一个与 `MikuMikuStudio.exe` 配套的 `MMDFacade.dll`，支持在同一进程内按模块目录同时运行 **MMD 9.32** 与 **9.26** 两套 x64 `MMDPlugin`（各自隔离 `MMDMainData` 投影视图、版本/EXE 哈希转发与共同写回仲裁）。
- **免改名与目录隔离**：无需把主程序改名为 `MikuMikuDance.exe`，也无需另装 `MMDPlugin.dll` 或 `MMHack.dll`。9.32 旧插件放入 `plugins/legacy932/`、9.26 旧插件放入 `plugins/legacy926/` 即可按目录分别绑定（两目录均为空时默认 9.32；两目录均有旧包时自动启用双布局并行；旧版 `MMEffect.dll` 仍为每进程单套）。
- **双路径隔离与桥接**：
  - **旧 MME 路径**：转发 37 个 `Exp*` 宿主导出并集成内置 MME 桥（支持显式切换外部 MMHack），启用旧效果时保留 D3D9 / D3D9On12 绘制路径。
  - **旧 MMDPlugin 路径**：提供 `getHWND`、`createWM_APP_ID` 等旧入口，按目标布局提供隔离内存视图并桥接菜单、输入、绘制与设备事件。
- **`MMDMainData` 受控写回**：`legacy_mmd_plugin.cpp` 通过 `LegacySceneSession` 与 `SharedHistory` 接管旧插件回调写回（覆盖 `select_object`、`select_bone_type`、`object_list_scroll`、全局行与显示标记、`physics_mode`、`floorVisible`、`self_shadow_mode`、`self_shadow_param`、`is_orthographic`、`fov`、`light_direction` 及镜头姿态标量等），避免绕过撤销历史或破坏宿主状态。

### 原版 MMD 9.32 / 9.26 插件安装方式

1. 将原版 x64 插件包（DLL 及其所需资源/依赖）按对应版本解压到隔离目录下的独立子目录：9.32 插件放入 `plugins/legacy932/<插件包>/`，9.26 插件放入 `plugins/legacy926/<插件包>/`。两类旧 `MMDPlugin` 可在同一安装目录中共存，宿主会按模块目录隔离各自的 9.32 / 9.26 视图（但每个安装目录只保留一套 `MMEffect.dll`）。
2. 确认 `plugins/config.json` 中的 `maxDepth` 足够（Facade 发行包默认设为 `2`；进入 `plugins/legacy932/` 与 `plugins/legacy926/` 后扫描深度会重置为 `0`）。
3. 重启 `MikuMikuStudio.exe`，宿主会自动识别 `plugins/legacy932/` 与 `plugins/legacy926/`，并为各模块分别绑定对应的 **9.32** 或 **9.26** 布局视图。

### ABI 新增功能

- **DX12 命名帧图层与合成**：新增 DX12 命名帧图层 ABI、协作图层生产者与宿主合成器；`path_tracing` 插件支持类似 M4Layer 的命名图层合成、模型过滤与 Alpha 裁切。
- **每模型混合物理路由**：支持按模型指定物理后端并做代理隔离与 UI 配置，外部插件（Bullet3、PPFBone、PhysX 5、Nedo 等）可与内置 Bullet 2.75 共存。
- **贴合轮廓壳渲染**：DX9/DX12 渲染器采用贴合轮廓壳方案，并移除旧矢量轮廓线路径。
- **触控板手势与统一相机/HUD**：精密触控板与触屏手势路由到统一相机并带实时读数，主视口、时间轴与曲线编辑器支持双指平移与捏合缩放。
- **增强摄像机**：在原有镜头控制基础上提供多摄像机等扩展镜头工作流。
- **旧版配置导入与缓存管理**：通过 `mms.data.schema` 解析 `MMV.Deformer` v2–v4（`.vmm`）与 `MMV.Preset` v1（`.vem`）配置并做严格浮点校验；`video_source_index.dat` 纳入受管缓存目录，缓存管理器支持查看与安全清理。
- **跨零点与有符号历史编辑**：支持全局与模型关键帧跨零点有符号粘贴、421 显示与 422 镜像粘贴（拒绝歧义重名骨骼），以及 HIS-02 有符号移动的越过与精确覆盖重链。

### 功能

- **模型**：PMD / PMX（含 BDEF4/SDEF 权重）加载，骨骼树、IK、形态（morph）、toon 渲染
- **动画**：VMD 加载/保存、VPD 导出、帧编辑器（骨骼/形态/相机/照明/自作表情/附件轨道）、
  帧回放与物理预览
- **骨骼框选**：完整版的「框选」按钮现为「缩放」。在「选择」模式下，按住 Shift 并在视口内用鼠标左键拖动即可框选骨骼。
- **帧序列散布**：选中至少两帧的表情关键帧，打开「编辑 → 选中帧序列散布」。设置目标范围、片段间隔和速度。每份副本按速度缩放帧间距，再依次排布。「预览 / 重新随机」重算位置，「散布」插入副本。原帧保留，冲突或放不完整的副本会跳过。
- **全工程帧率缩放**：在「编辑」中填写原帧率和现帧率，先预览再应用。默认保留相邻镜头的直接切换。压缩可能损失动作细节，应用后打开工程另存为。
- **实时物理步进**：内置物理默认以独立的 60 Hz 固定步长计算。「物理计算 → 实时物理设置」可调整 ERP、CFM、子步数、基准频率及倍率，也可跟随播放帧率。
- **物理**：Bullet 2.75 刚体与约束（6DOF spring），确定性求解顺序；支持烧录物理结果和逐帧重采样骨骼动作。可设置帧范围、ERP、CFM、子步数和计算频率，支持撤销、取消及 UTF-8 非加密 JSON 预设。界面提供中英日三语和悬浮说明，初始值采用 Bullet 默认参数。见[物理烧录](docs/guides/physics-baking.md)
- **网格烧录与导出**：Alembic 可导出包含 MME 顶点变形的网格；导出 ABC 与烧录回工程可分别选择，只有选择烧录时才提示影响。清除网格烧录可恢复当前模型或全部对象的实时变形，已停用的 FX 保持关闭。见[网格导出与烧录](docs/guides/mesh-export.md)
- **渲染**：原生 DX12 预览与 GPU 蒙皮；DX12 不可用时回退到 DX9/CPU。支持 MME Effect、toon 纹理、地面阴影、立体视觉（NVIDIA 3D Vision），并可分别选择主渲染和顶点计算设备
- **多媒体**：通过 Windows Media Foundation 导入多种音频格式和 MP4/MOV 视频，具体格式取决于系统媒体组件。支持 Wave 音频播放、DirectShow AVI（使用已安装的传统编码器）、Media Foundation MP4/H.264 录制，以及透明 MOV 录制。导出页列出系统已注册的 H.264 编码器并支持等比例修改分辨率。另支持 VSQ 乐谱导入和 Kinect 骨骼输入
- **UI 与兼容**：英中日三语界面、Unicode 文件路径、时间轴、附件编辑、撤销/重做
- **编辑容量自动扩展**：名称保留完整 Unicode 文本，骨骼、表情、显示、镜头、灯光、自阴影、重力和附件关键帧按需扩容，显示分组与表情显示项也不再受原有单字节计数限制，无需手动填写容量。帧号通过溢出检查扩展至 2,147,483,646，大帧号播放仍能区分相邻关键帧（受可用内存与文件字段范围约束）。
- **图片序列与自动备份**：支持图片序列输出，可设置目录、文件名前缀、图片格式和帧范围；「自动保存设置…」可配置分钟间隔、备份目录（默认 `data/backups`）、数量上限和覆盖旧备份，不覆盖手动保存的工程。关闭定时备份后崩溃恢复仍然生效，捕获致命异常（含插件崩溃）时优先写出最近安全快照至 `data/backups`，并在 `cache/logs/error-*.log` 中记录 `crash_backup=`。
- **视口与阴影控制**：完整版支持自动匹配窗口、低比例预览（最近邻放大）和超采样且不改变导出尺寸，HUD 和工具条按显示分辨率绘制并自适应排布，FPS 统计实际完成并提交的场景帧。固定精度与动态精度共用自阴影滑块，「美影」将基准分辨率从 2048 提高到 4096，默认开启「滤波加强」（关闭可恢复普通深度采样）。
- **轮廓线、抗锯齿与工程设置**：默认使用经典 MMD 轮廓线，可在「设置 → 渲染与设备 → 模型外观 → 模型轮廓线」开启**轮廓线溢出控制**收回朝向相机的顶点挤出（默认视线后推 25%，按安装独立保存）。提供 MMD 原始（MSAA）、FXAA、带运动矢量的 TAA 和 SMAA（1x / T2x，含标准与斜线拐角增强），显卡支持顶点纹理读取时在 GPU 保留变形位置并复用捕获，支持单帧与连续图片序列时间抗锯齿采样，设置随 [PMM v2 扩展](docs/reference/pmm-extensions.md)保存且不改写本机默认设置。另可单独下载 `MMSNvidiaAAFix.dll` 放至主程序同目录，通过「帮助」菜单管理仅限 NVIDIA 的 MSAA 白边/接缝驱动修复。
- **曲线编辑器**：原生曲线编辑器支持骨骼位移、XYZ 角度和缩放的九通道曲线，也可编辑表情、相机、照明、自阴影、重力和附件轨道，支持保持曲线形状的插帧、控制点数值输入、斜率与权重拖动及关键帧跳转。见[MMS 原生功能审计](docs/records/development/features.md#record-mms-native-features-audit)。
- **原生骨骼缩放**：所有骨骼支持整体及 XYZ 缩放，统一使用局部、全局和视图坐标系；PMM 保存完整数据，VMD 在保留标准前缀的同时将缩放写入文件尾部。见[骨骼缩放说明](docs/guides/bone-scaling.md)。
- **扩展自阴影产生范围**：取消原版 MMD 对自阴影产生范围的限制（**注意**：由于 MMS 更改了自阴影光照模式，载入带有天空盒的无渲染模型时可能显示全暗，与原版视觉效果不同）。
- **动态阴影缩放**：按可见几何的投影密度匹配阴影贴图分辨率（受美影设置与显卡上限限制），与固定精度共用同一阴影范围滑条，并在高精度下保留覆盖范围以减少裁切。
- **错误提示**：程序默认不写日志文件（可显式开启诊断文件跟踪）；遇到致命错误时弹出可按 `Ctrl+C` 复制的对话框，可结合 `build/symbols/` 下对应 PDB 定位源码。
- **输入法与快捷键**：开启中文或日文输入法时，字母快捷键（`P` 播放/停止及 `A/S/D/F/G/H/I/J/K/L/U/V/X/Z/B/C/R`）仍有效，编辑框内输入文字时除外。
- **透明排序偏好**：提供关闭、低、标准、高、最高五档，便于按场景调整透明排序。
- **播放与输出帧率**：「显示 → 播放帧率…」默认 30 FPS（支持 1–240 整数）并同步调整时间轴刻度与整秒高亮；显示帧率上限可跟随播放帧率，或选固定 30/60 FPS 与不限帧率。「相邻帧补间（镜头/附件/阴影）」默认关闭，开启后播放时按补间曲线在相邻关键帧间取样（不影响骨骼帧，显式直接切换区间仍跳变）。视频输出带入当前播放范围并在本次运行内记住输出帧率（播放与显示设置在本次运行内生效）。

### 从源码构建

#### 准备环境

- Windows 10/11。
- Visual Studio 2022：安装 **C++ 桌面开发**工作负载和 **v143** 工具集。
- [CMake](https://cmake.org/) ≥ 3.21、[Conan](https://conan.io/) 2.x。

从仓库根目录选择一个[构建预设](CMakePresets.json)。现代档按[软体版 Bullet 配方](recipes/bullet275-softbody/README.md)准备锁定依赖。Win7 使用[独立的基础配置与依赖锁](docs/development/win7-build.md)。两档均保留 Win32 和 DirectX，不引入 Qt、Vulkan 或其他平台的运行库。

#### 1. 准备 Bullet 源码

按[源码与依赖核对说明](docs/development/windows-abi-build-readiness.md)验证 Bullet 2.75。现代档使用 `profiles/modern-x64.lock` 和 `build/conan-modern`，Win7 使用 `profiles/win7-x64.lock` 和 `build/conan`。移动工作区后重新生成对应工具链文件。

#### 2. 安装依赖并编译

完成对应配方的依赖安装后，以现代档为例执行以下命令。

```bat
cmake --preset modern-x64
cmake --build --preset modern-x64-release --target MikuMikuStudio
```

现代档预设使用 Windows SDK 10.0.26100.0，默认启用[手势和 HUD 输入](docs/abi/windows-gestures.md)。使用触屏或受支持的精确触控板，可在主视口、时间轴和[原生曲线编辑器](docs/guides/animation-curves.md#移动和缩放视野)中双指平移、捏合缩放。

| 目标 | Release 目录 | 运行组件 |
| --- | --- | --- |
| `modern-x64` | `build/modern/Release/` | 同一构建的 `MikuMikuStudio.exe` 和 `MMDFacade.dll` |
| `win7-x64` | `build/cmake/Release/` | 对应该构建的 EXE 和 Facade，关闭 DX12 |

AVI 使用的 DirectShow 推源过滤器已静态链接进主程序；MP4 使用 Windows
Media Foundation。AVI 和 MP4 录制都不要求用户另行放置或注册 `MMDxShow.dll`。

#### 3. 整理发布目录

```bat
cmake --install build/modern --config Release --prefix build/install/modern-x64
```

安装树按目标分开。ABI 完整档用[发布清单](tools/package-abi-release.py)核对运行组件、配置和许可。不要把不同平台、Win7、现代档和用户插件打成一个通用包。

默认 Toon 贴图已内置，无需额外放置 Toon 文件。
如需改变默认渲染风格，可将 `toon01.bmp` 至 `toon10.bmp` 中任意所需的文件放入
`MikuMikuStudio.exe` 同目录下的 `Data/`，然后重启 MMS。
程序优先读取这些同名文件，分别覆盖对应的内置 Toon；缺失或读取失败时使用内置贴图。
模型自带并指定的 Toon 贴图仍按模型设置加载。
静态库、导入库、PDB 和回归测试程序不随此命令安装。
源码仓库不包含编译后的发行包；GitHub Release 中的压缩包属于二进制分发文件，不是源码。仓库里的 `res/assets/` 是程序使用的资源文件，`docs/images/` 是文档配图。

#### 可选：运行输入回归测试

测试程序不参与默认构建，需启用选项并显式构建测试目标：

```bat
cmake --preset modern-x64 -DMIKUMIKUSTUDIO_BUILD_INPUT_TESTS=ON
cmake --build build/modern --config Release --target keyboard_input_tests
ctest --test-dir build/modern -C Release -R keyboard_input_regressions --output-on-failure
```

### MikuMikuEffect（MME）支持

#### 安装与使用

将配套的 `MMDFacade.dll` 放在 Windows ABI 主程序旁。把可信来源的 x64 `MMEffect.dll` 放入 `plugins/legacy932/MME/`（或 9.26 对应的 `plugins/legacy926/MME/`，同一进程只保留一套 `MMEffect.dll`）并重启。默认桥无需改名或另装启动代理。详见[旧 MME 插件包](docs/LEGACY_MME_PACKAGES.md)。

#### 兼容实现说明

[MMDFacade](docs/MMDFACADE.md) 提供旧宿主导出、MMDPlugin 接口和内置 MME 桥。开启旧效果时保留 D3D9 绘制路径。效果分配、预览与重载见 [MME 使用与兼容说明](docs/guides/effects.md)。

### 项目来源与维护

本项目在 [XiaHan](https://blog.han.moe) 对 mmd932 32 位原版逆向并重构的代码基础上修改。
上游的 [MikuMikuStudio](https://github.com/jstzwj/MikuMikuStudio)
移植工程完成了主体行为级移植与 x64 对齐，是本项目继续开发的基础。

本项目由洛琪（[Loki-0228](https://github.com/Loki-0228)）维护，
主要改动包括 MME 兼容适配、中文界面改进、播放与输入修复、崩溃诊断，以及构建与发布整理。

问题反馈与建议也可通过 X（Twitter）[@luoqi268](https://x.com/luoqi268) 联系；
如有 GitHub 账号，建议优先在 [GitHub Issues](https://github.com/Loki-0228/MikuMikuStudio/issues) 提交，方便后续问题追踪。

### 致谢

- 樋口優：[MikuMikuDance](https://learnmmd.com/downloads/) 原作者。
  原版 MMD 是本项目行为与功能对齐的基础。
- [Bullet Physics](https://github.com/bulletphysics/bullet3) 开发者与贡献者：
  本项目使用其物理引擎（zlib 许可）。
- [XiaHan](https://blog.han.moe)：本项目在他对 mmd932 32 位原版逆向并重构的代码基础上修改，
  感谢他提供逆向成果与重构代码。也感谢
  [MikuMikuStudio](https://github.com/jstzwj/MikuMikuStudio) 移植工程的其他贡献者。
- 舞力介入P：MikuMikuEffect（MME）原作者，感谢其为 MMD 带来的特效扩展能力。
  可参阅[作者参与撰写的 MME 介绍](https://codezine.jp/article/detail/5997)。
- MME 社区的特效作者与贡献者：感谢他们创作和分享特效、工具与使用经验。
- [@DanFessler](https://x.com/DanFessler)：感谢其提出的 Silhouette Hull 轮廓壳思路，为 MMS 的壳状轮廓线实现提供了灵感。
- 老面星星（StarNoodle495，[BowlRoll](https://bowlroll.net/user/182602)）：感谢一直以来持续进行测试并提出建议；感谢沙拉酱（[Bilibili](https://space.bilibili.com/3493080791517295)）和肖尔万（[Bilibili](https://space.bilibili.com/506630118)）提供技术指导；感谢微波叮桃子（[AplayBox](https://www.aplaybox.com/u/972840773)）、靡苦居士（[Bilibili](https://space.bilibili.com/8545990)）、幽灵_U0（[Bilibili](https://space.bilibili.com/454701392)）和低智商鼻嘎参与测试并提交 bug。

### 许可

MMS-ABI 本体的原版及修改版均可免费再发布，禁止以本体本身盈利。插件和动画作品可以商用，须遵守实际使用的插件与素材的商用条件。自适应 UI 模板允许制作和销售产品，模板源码本身须免费分发。详见[本体许可](LICENSE)和[模板许可](third_party/native_ui/LICENSE)。
第三方组件遵循各自许可：Bullet Physics（zlib）、Alembic 与 Imath（BSD-3-Clause）、MinHook（BSD-2-Clause）、DirectX SDK / Windows SDK（微软 EULA）。新增导出依赖的许可文本见 [licenses](licenses/README.md)。

---

## 日本語

MikuMikuStudio（MMS）は、MMD のダンスアニメーションを制作・編集する Windows デスクトップアプリです。以下は現在の MMS-ABI ソースに基づく構造再構成、単一 Facade 互換、追加機能の説明です。

### ABI 版の構造再構成の特徴

- **統一 C ABI 1.0**：プラグインは `MmsHostV1` と `queryService(name, 1, 0, ...)` で完全なサービステーブルを取得し、ホスト EXE や旧ブリッジへのリンクは不要です。`MMS_PLUGIN_MANIFEST_V1`（`RCDATA` リソース）の埋め込み、または `MMSPluginGetApi` のみの自動検出（`auto.native.*` ID）に対応します。*（注：現段階では ABI 変更を `1.0` に直接統合（フラット化）していますが、サードパーティ製プラグインが登場した段階でフラット化をやめ、バージョン進化による管理への移行を検討します。）*
- **モジュール化されたサービス構成**：`sdk/mms/include/mms/` と `src/plugins/manager.cpp` により、シーン／アニメーション／データ、UI／レイアウト／非同期更新（`mms.ui.refresh`）、計算／描画（`mms.compute.deformer`、`mms.render`、DX12 拡張および名前付きフレームレイヤー）を分離しています。
- **共有履歴とトランザクション編集**：`SharedHistory` により、本体・ABI プラグイン・旧プラグインの編集と元に戻す／やり直しを統一管理します。
- **プラットフォームバックエンドの分離**：Windows は Win32 + DirectX（`modern-x64` と `win7-x64` を個別ビルド）を維持し、リポジトリには Linux ヘッドレス／Vulkan 計算（Verlet/Jacobi 布ソルバーを含む）、Qt 適応型 `QSplitter` コンパクトレイアウト、macOS/iOS arm64 ビルドワークフロー入口を含みます（一部 Apple 環境は実機検証待ち）。

### 単一 Facade 互換の特徴

- **1 つの `MMDFacade.dll` で 2 レイアウト同時稼働**：Windows 完全版は `MikuMikuStudio.exe` と組み合わせた単一の `MMDFacade.dll` のみで、同一プロセス内で **MMD 9.32** と **9.26** の旧 x64 `MMDPlugin` をモジュール別に分離した `MMDMainData` ビュー・バージョン／EXE ハッシュ転送・共通書き戻し調停付きで同時実行できます。
- **リネーム不要・フォルダー別レイアウト分離**：`MikuMikuDance.exe` への改名や `MMDPlugin.dll` / `MMHack.dll` の追加配置は不要です。9.32 向けは `plugins/legacy932/`、9.26 向けは `plugins/legacy926/` に配置してください（両方空なら既定で 9.32。両方に存在する場合はそれぞれ対応するレイアウトで並行稼働します。旧 `MMEffect.dll` は引き続き 1 プロセス 1 セットです）。
- **2 つの分離パス**：旧 MME（37 個の `Exp*` 転送と内蔵ブリッジ、有効時は D3D9 / D3D9On12 維持）と旧 MMDPlugin（`getHWND` / `createWM_APP_ID`、レイアウト別メモリビュー、メニュー・入力・描画・デバイスイベントのブリッジ）。
- **`MMDMainData` の制御付き書き戻し**：`legacy_mmd_plugin.cpp` が `LegacySceneSession` と `SharedHistory` を介して選択状態・スクロール・表示フラグ・`physics_mode`・`floorVisible`・シャドウ／投影／視野角・ライト方向・カメラ姿勢スカラーなどを安全に書き戻します。

### 旧 MMD 9.32 / 9.26 プラグインの導入方法

1. 旧 x64 プラグイン（DLL および必要なリソース／依存ファイル）を対応バージョンのフォルダー配下の個別サブフォルダーへ展開します。9.32 向けは `plugins/legacy932/<パッケージ>/`、9.26 向けは `plugins/legacy926/<パッケージ>/` に配置してください。両方の旧 `MMDPlugin` は同じインストール先で共存でき、モジュール単位で 9.32 / 9.26 ビューが分離されます（ただし `MMEffect.dll` は 1 セットのみ配置してください）。
2. `plugins/config.json` の `maxDepth` を確認してください（Facade 配布パッケージの既定値は `2` で、`plugins/legacy932/` と `plugins/legacy926/` に入ると階層が `0` にリセットされます）。
3. `MikuMikuStudio.exe` を再起動すると、`plugins/legacy932/` と `plugins/legacy926/` が自動検出され、各モジュールが対応する **9.32** または **9.26** レイアウトビューにバインドされます。

### ABI 版の主な追加機能

- **DX12 名前付きフレームレイヤーと合成**：協調レイヤープロデューサーとホスト合成器 ABI を追加し、`path_tracing` プラグインで M4Layer 風の名前付きレイヤー合成、モデル絞り込み、アルファ抜きに対応。
- **モデル単位のハイブリッド物理ルーティング**：プロキシ分離と UI を備え、内蔵 Bullet 2.75 と外部物理プラグイン（Bullet3 / PPFBone / PhysX 5 / Nedo）をモデル単位で混在可能。
- **フィット輪郭線シェル**：DX9/DX12 レンダラーでフィット輪郭線シェルを採用し、旧ベクター輪郭線パスを廃止。
- **タッチパッドジェスチャーと統合カメラ／HUD**：高精度タッチパッド／タッチ操作を統合カメラへルーティングし、ライブ表示とともにビューポート・タイムライン・カーブエディターでの 2 本指操作に対応。
- **拡張カメラ**：既存のカメラ制御に加え、マルチカメラを含む拡張カメラワークフローに対応。
- **旧設定インポートと管理キャッシュ**：`mms.data.schema` 経由で `MMV.Deformer` v2–v4（`.vmm`）および `MMV.Preset` v1（`.vem`）を厳格な検証付きで読み込み。`video_source_index.dat` を管理キャッシュへ移行し、安全な確認・削除に対応。
- **ゼロ跨ぎ編集と符号付き履歴操作**：グローバル／モデルキーのゼロ跨ぎ貼り付け、421 表示／422 ミラー貼り付け（曖昧な同名ボーンを拒否）、HIS-02 の追い越し／上書き再リンクに対応。

### 機能

- **モデル**：PMD / PMX（BDEF4/SDEF ウェイト対応）読み込み、ボーンツリー、IK、
  モーフ、トゥーンレンダリング
- **アニメーション**：VMD 読み込み／保存、VPD エクスポート、フレームエディタ
  （ボーン／モーフ／カメラ／照明／自作表情／アクセサリトラック）、物理プレビュー付き
  フレーム再生
- **ボーンの範囲選択**：完全版では従来の「BOX選択」ボタンが「拡縮」になりました。「選択」モードで Shift を押しながら、ビューポート上でマウスの左ボタンをドラッグすると範囲選択できます。
- **選択フレーム列を散布**：少なくとも 2 フレームのモーフのキーを選び、「編集 → 選択フレーム列を散布」を開きます。範囲、コピー間隔、速度を指定します。キー間隔を速度に応じて伸縮し、コピーを順に配置します。「再ランダム化」で配置を確認し、「散布」で挿入します。元のキーは保持され、衝突するコピーや範囲に収まらないコピーは省かれます。
- **プロジェクト全体のフレームレート拡縮**：「編集」で変換前後の FPS を入力し、プレビューして適用します。隣接するカメラのカットは既定で保持します。圧縮で動きが失われる場合があり、適用後は「名前を付けて保存」が開きます。
- **リアルタイム物理演算**：内蔵物理は既定で 60 Hz の固定ステップで計算します。「リアルタイム物理演算設定」で ERP、CFM、サブステップ、基準周波数、倍率を調整したり、再生 FPS に合わせたりできます。
- **物理**：Bullet 2.75 剛体とコンストレイント（6DOF スプリング）、決定論的な求解順序。物理結果のベイクとボーン動作のフレーム単位再サンプリングにも対応します。フレーム範囲、ERP、CFM、サブステップ、計算周波数を設定でき、取り消し・キャンセルと暗号化しない UTF-8 JSON プリセットを利用できます。UI とツールチップは日英中に対応し、初期値は Bullet の既定値です。[物理ベイク](docs/guides/physics-baking.md)
- **メッシュベイクと出力**：Alembic は MME の頂点変形を含むメッシュを出力します。ABC 出力とプロジェクトへのベイクは個別に選択でき、ベイクを選んだ場合だけ影響を警告します。メッシュベイク解除で選択モデルまたは全オブジェクトの変形を元に戻し、無効化済み FX は無効のままです。[メッシュ出力・ベイク](docs/guides/mesh-export.md)
- **レンダリング**：ネイティブ DX12 プレビューと GPU スキニングに対応し、DX12 が使えない場合は DX9/CPU にフォールバックします。MME Effect、トゥーンテクスチャ、地面影、立体視（NVIDIA 3D Vision）をサポートし、メイン描画と頂点計算のデバイスを個別に選べます。
- **マルチメディア**：Windows Media Foundation を使って多くの音声形式と MP4/MOV 動画を読み込みます。利用可能な形式は Windows のメディアコンポーネントに依存します。Wave 再生、インストール済みコーデックを使う DirectShow AVI、Media Foundation による MP4/H.264、透過 MOV の録画にも対応します。出力画面で登録済み H.264 エンコーダーを確認でき、縦横比を保った解像度変更も可能です。VSQ と Kinect 入力も利用できます。
- **UI**：英語・中国語・日本語 UI、タイムライン、Unicode ファイルパス、アクセサリ編集、元に戻す／やり直し
- **編集容量の自動拡張**：名前は完全な Unicode 文字列を保持し、ボーン・モーフ・表示・カメラ・照明・セルフシャドウ・重力・アクセサリのキーフレーム容量と表示グループ／モーフ表示項目は必要に応じ手動設定なしで拡張します。フレーム番号はオーバーフロー検査付きで 2,147,483,646 まで扱い、大きなフレーム番号でも隣接キーの再生時刻を区別します（メモリとファイル表現範囲に制約）。
- **連番画像と自動バックアップ**：保存先・ファイル名接頭辞・画像形式・フレーム範囲を指定した連番画像出力に対応します。自動保存設定では間隔（分）、保存先（既定 `data/backups`）、上限、古いバックアップの上書きを設定でき、手動保存プロジェクトは上書きしません。定期バックアップ無効時もクラッシュ復旧は有効で、致命的例外（プラグイン含む）時に直近の安全スナップショット保存を優先し、`cache/logs/error-*.log` に `crash_backup=` を記録します。
- **ビューポートと影の設定**：完全版は出力サイズを変えずにウィンドウ自動調整・低解像度プレビュー（最近傍補間）・スーパーサンプリングに対応し、HUD／ツールバーを表示解像度で適応描画し、完了送出フレーム数で FPS を集計します。固定・動的精度は同じセルフシャドウのスライダーを使い、「美影」は基準解像度を 2048 から 4096 に上げ、既定有効の「フィルター強化」もオフにできます。
- **輪郭線・アンチエイリアスとプロジェクト設定**：既定は MMD 標準の輪郭線で、「設定 → 描画とデバイス → モデルの外観 → モデルの輪郭線」の **輪郭線のはみ出し抑制**（既定 25% 押し込み、インストール先ごとに保存）によりカメラ側の押し出しを抑えられます。MSAA、FXAA、モーションベクトル対応 TAA、SMAA（1x／T2x の標準および斜線・コーナー強化）を提供し、対応 GPU では頂点テクスチャ参照で変形座標を保持、単一／連番出力での時間的サンプリングと [PMM v2 拡張](docs/reference/pmm-extensions.md)保存に対応します。別途 `MMSNvidiaAAFix.dll` を本体横に配置すると、ヘルプメニューから NVIDIA 専用の MSAA 白縁／継ぎ目修復を管理できます。
- **曲線エディタ**：ネイティブの曲線エディタで、ボーンの移動・XYZ 回転・拡大縮小の 9 チャンネルに加え、モーフ・カメラ・照明・セルフシャドウ・重力・アクセサリのトラックを編集でき、形状維持のキー挿入、制御点数値入力、傾き／ウェイトドラッグ、キー移動に対応します。[MMS ネイティブ機能監査](docs/records/development/features.md#record-mms-native-features-audit)を参照してください。
- **ボーンスケール**：すべてのボーンを一括または XYZ 軸ごとにローカル・グローバル・ビュー座標で拡大縮小でき、PMM に保存します。VMD は標準部分を維持しつつ末尾にスケール拡張を保存します。[詳細](docs/guides/bone-scaling.md)。
- **セルフシャドウ範囲の拡張**：オリジナル MMD にあるセルフシャドウ生成範囲の制限をなくしました（**注意**：MMS はセルフシャドウの照明モードが異なるため、スカイボックスを含む非描画モデルは真っ暗に表示される場合があります）。
- **動的スケーリング**：表示ジオメトリの投影密度に応じて影マップ解像度を調整し、固定精度と同じ影範囲スライダーを使用して高精度時も範囲を保持します。
- **エラー表示**：既定ではログファイルを出力しません（診断ログは明示的に有効化可能）。致命的エラー時は Ctrl+C コピー可能なモーダルウィンドウを表示し、`build/symbols/` の PDB でソース行を特定できます。
- **入力メソッドとショートカット**：中国語／日本語の入力メソッド ON 時でも、テキスト入力欄を除き英字ショートカット（P 再生／停止、A/S/D/F/G/H/I/J/K/L/U/V/X/Z/B/C/R）が有効です。
- **透明ソート設定**：シーンに合わせて無効・低・標準・高・最高の五段階を選べます。
- **再生と出力のフレームレート**：「表示 → 再生フレームレート…」は既定 30 FPS（1–240 整数対応）でタイムライン目盛りと毎秒強調を調整し、表示上限は再生 FPS 連動・30/60 FPS・無制限から選択できます。「隣接フレーム補間（カメラ・アクセ・影）」（既定無効）は再生時に隣接キー間を補間評価しつつ明示的な Step 区間を保持します。動画出力は再生範囲を引き継ぎ、起動中の出力 FPS を記憶します（再生・表示設定はその起動中に有効）。

### ソースからのビルド

必要環境：Windows 10/11、Visual Studio 2022（v143 ツールセット＋「C++ による
デスクトップ開発」ワークロード）、[CMake](https://cmake.org/) ≥ 3.21、
[Conan](https://conan.io/) 2.x。

[モダン版の依存関係](recipes/bullet275-softbody/README.md)または[Win7 版の手順](docs/development/win7-build.md)に従い、ビルド先を分けてください。Windows 版は Win32 と DirectX を使い、Qt と Vulkan は含めません。

```bat
cmake --preset modern-x64
cmake --build --preset modern-x64-release --target MikuMikuStudio
```

モダン版のプリセットでは Windows SDK 10.0.26100.0 を使用し、[ジェスチャーと HUD 入力](docs/abi/windows-gestures.md)が標準で有効です。タッチスクリーンまたは対応する高精度タッチパッドでは、ビューポート、タイムライン、[カーブエディター](docs/guides/animation-curves.md#移动和缩放视野)で 2 本指のパンとピンチズームを使えます。

モダン版の出力先は `build/modern/Release/`、Win7 版は `build/cmake/Release/` です。AVI 用の
DirectShow プッシュソースは実行ファイルに静的リンクされ、MP4 録画は Windows Media
Foundation を使用します。いずれも外部の `MMDxShow.dll` を配置・登録する必要はありません。
静的ライブラリ、インポートライブラリと PDB は配布対象外です。
既定のトゥーンテクスチャは実行ファイルに内蔵されているため、追加の配置は不要です。
既定の描画スタイルを変更する場合は、`toon01.bmp` から `toon10.bmp` のうち必要なファイルを
`MikuMikuStudio.exe` と同じディレクトリの `Data/` に配置し、MMS を再起動してください。
読み込める同名ファイルが対応する内蔵テクスチャより優先されます。
ファイルがない場合や読み込みに失敗した場合は、内蔵テクスチャを使用します。
モデル独自のトゥーンテクスチャは、引き続きモデルの設定に従って読み込まれます。
テスト実行ファイルは `EXCLUDE_FROM_ALL` のため既定のビルドにも配布物にも含まれません。
配布ディレクトリには配布ファイルのみが含まれます：

```bat
cmake --install build/modern --config Release --prefix build/install/modern-x64
```

ソースリポジトリにはビルド済みの配布パッケージを含めません。GitHub Releases に添付する
アーカイブはソースではなくバイナリ配布物です。`res/assets/` はアプリケーションのリソース、
`docs/images/` はドキュメント用の画像です。

ビルドごとに依存関係と出力先を分けます。[構成一覧](docs/development/pipeline-and-platforms.md)を参照してください。

### MikuMikuEffect（MME）対応

同じビルドの `MMDFacade.dll` を本体の隣に置きます。対応する x64 版 `MMEffect.dll` を `plugins/legacy932/MME/`（または 9.26 向けの `plugins/legacy926/MME/`。1 プロセスにつき `MMEffect.dll` は 1 セットのみ）に置いて再起動してください。内蔵ブリッジでは EXE の改名や起動用プロキシの追加は不要です。[導入方法](docs/LEGACY_MME_PACKAGES.md)と[エフェクトの割り当て](docs/guides/effects.md)を参照してください。

### 貢献

本プロジェクトは、[XiaHan](https://blog.han.moe) 氏が mmd932 32 ビット版オリジナルを
リバースエンジニアリングしてリファクタリングしたコードを基に改変したものです。
移植本体と x64 対応は同氏によるもので、上流の
[MikuMikuStudio](https://github.com/jstzwj/MikuMikuStudio) 移植プロジェクトとして
公開されています。洛琪（GitHub：[Loki-0228](https://github.com/Loki-0228)）が
本リポジトリを保守し、MME 互換対応、中国語 UI の改善、再生・入力の不具合修正、
クラッシュ診断、ビルド・配布構成の整備に取り組んでいます。

フィードバックや不具合報告は X（Twitter）の [@luoqi268](https://x.com/luoqi268) でも
受け付けていますが、GitHub アカウントをお持ちの方は追跡管理のしやすさのため、
できる限り [GitHub Issues](https://github.com/Loki-0228/MikuMikuStudio/issues) のご利用をおすすめします。

### 謝辞

- 樋口優氏：[MikuMikuDance](https://learnmmd.com/downloads/) の原作者。
  オリジナル MMD の動作と機能を本プロジェクトの目標としています。
- [Bullet Physics](https://github.com/bulletphysics/bullet3) の開発者・貢献者の皆様：
  本プロジェクトで使用する物理エンジン（zlib ライセンス）に感謝します。
- [XiaHan](https://blog.han.moe) 氏：本プロジェクトは、同氏が mmd932 32 ビット版
  オリジナルをリバースエンジニアリングしリファクタリングしたコードを基に改変した
  ものです。同氏ならびに上流の
  [MikuMikuStudio](https://github.com/jstzwj/MikuMikuStudio) の貢献者の皆様に
  感謝します。
- 舞力介入P 氏：MikuMikuEffect（MME）の原作者。
  MMD にエフェクト拡張機能をもたらしてくださったことに感謝します。
  [作者が共著した MME 紹介記事](https://codezine.jp/article/detail/5997)もご覧ください。
- MME コミュニティのエフェクト作者・貢献者の皆様：
  エフェクト、ツール、ノウハウの共有に感謝します。
- [@DanFessler](https://x.com/DanFessler) 氏：MMS のシルエットハル輪郭線実装の着想源となった
  Silhouette Hull 輪郭線のコンセプトに感謝します。
- 老面星星氏（StarNoodle495、[BowlRoll](https://bowlroll.net/user/182602)）：継続的なテストと提案に感謝します。沙拉酱氏（[Bilibili](https://space.bilibili.com/3493080791517295)）と肖尔万氏（[Bilibili](https://space.bilibili.com/506630118)）には技術指導を、微波叮桃子氏（[AplayBox](https://www.aplaybox.com/u/972840773)）、靡苦居士氏（[Bilibili](https://space.bilibili.com/8545990)）、幽灵_U0 氏（[Bilibili](https://space.bilibili.com/454701392)）、低智商鼻嘎氏にはテストとバグ報告に感謝します。

### ライセンス

MMS-ABI 本体は原版・改変版ともに無償で再配布できます。本体自体の収益化は禁止されています。プラグインや制作した作品は、使用したプラグイン・素材の条件に従って商用利用できます。UI テンプレートで制作した製品には[テンプレートの許諾](third_party/native_ui/LICENSE)が適用されます。
詳細は [LICENSE](LICENSE) を参照してください。サードパーティコンポーネントは
それぞれのライセンスに従います：Bullet Physics（zlib）、
DirectX SDK / Windows SDK（マイクロソフト EULA）。
