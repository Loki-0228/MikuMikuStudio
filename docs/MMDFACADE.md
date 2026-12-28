# MMDFacade 与 Windows 原版插件兼容

**当前 Windows 完整档只交付一个 `MMDFacade.dll`，同时支持 MMD 9.32 和 9.26 两种 x64 布局。** 旧版 `MMDPlugin` 按所在目录（`plugins/legacy932/`、`plugins/legacy926/`）分别绑定各自独立的 9.32 / 9.26 投影视图、版本/EXE 哈希转发桩与共同历史写回仲裁，支持同一进程同时启用两套目录。Win7 与现代 Windows 是不同的编译目标。原生 MMS 插件统一使用 [MMS ABI 1.0](../sdk/mms/README.md)。

[架构与需求查询](SKILL.md) · [旧 MME 包](LEGACY_MME_PACKAGES.md) · [原版插件实测](abi/facade-original-plugins.md) · [分类证据](records/legacy-plugins.md)

## 可选插件安装

1. 将同一构建的 `MikuMikuStudio.exe` 和 `MMDFacade.dll` 放在同一目录。原生插件使用 `plugins/<插件名>/`。
2. 原版 x64 插件按目标放入 `plugins/legacy932/` 或 `plugins/legacy926/`。每个包保留原 DLL 及所需资源和依赖。旧版 `MMDPlugin` 允许两套目录在同一进程中同时启用；旧 MME 使用兼容的 `MMEffect.dll`，同一进程仍只启用一套。
3. 重启 MMS，核对宿主日志中启用的布局（单布局或双布局 `9.26 + 9.32`）和插件实际操作。不能仅依靠禁用列表或空目录指定布局。

| [扫描结果](../src/plugins/manifest.cpp#L315) | 进程采用的布局 |
| --- | --- |
| 只有 `plugins/legacy932/` 发现旧包，或两个专用目录均未发现旧包 | 9.32，默认 |
| 只有 `plugins/legacy926/` 发现旧包 | 9.26 |
| 两个目录均发现旧包 | **双布局并行（9.26 + 9.32）**：按插件所属目录分别绑定独立的 `MMDMainData` 投影视图、版本信息及 EXE 哈希兼容层，共用宿主权威场景与写回仲裁。 |

专用目录各自从深度 0 开始扫描。选择取决于发现的旧 MME 或 MMDPlugin 包。顶层 `plugins/legacy/` 已不用于选择布局。`plugins/config.json` 保留启禁列表与扫描深度，`legacyMmdVersion` 不能切换布局。见[发现测试](../tests/plugins/legacy_auto_discovery_tests.cpp#L132)和[布局实现](../src/plugins/legacy_mmd_layout.hpp)。

## 两条独立路径

| 路径 | 已实现 | 边界 |
| --- | --- | --- |
| 旧 MME | 单个 Facade 转发宿主 37 个 `Exp*` 导出，集成 MME 桥。默认用内置桥，可在清单中显式选择用户提供的 MMHack。 | [识别兼容的 x64 MMEffect](LEGACY_MME_PACKAGES.md)。启用旧效果时使用 D3D9 路径，包括 D3D9On12。原生 DX12 视口是否可用由[宿主](../src/render/d3d12_native.cpp#L6276)判断。 |
| 旧 MMDPlugin | Facade 提供 `getHWND`、`createWM_APP_ID` 等旧入口。宿主桥接菜单、输入、绘制与设备事件，按[目标布局](../src/plugins/legacy_mmd_layout.hpp)提供隔离视图。 | 旧插件的工厂版本、MMD 内存布局、MMS 原生 ABI 分别核对。具体回调范围见[覆盖清单](abi/mmd-plugin-coverage.json)。 |

主程序无需使用 `MikuMikuDance.exe` 文件名。加载器在缓存副本中处理旧模块导入，保留用户的源文件。原版插件附带的 `MMDPlugin.dll` 可留作原版 MMD 使用。MMS 随附的兼容组件不依赖另外分发一套 `MMDPlugin.dll` 和 `MMHack.dll`。

## 已验证范围

| 插件 | 完成状态与限制 |
| --- | --- |
| MMEffect 0.37 x64 | 已有内置桥加载、首帧、FX 像素、启停、撤销、重做和删除测试。其他构建需单独确认接口与行为。 |
| FirstPersonCamera v0.01 | 9.26 布局下键盘、鼠标和调整历史通过。9.32 下键盘位移通过，鼠标写入会与输出宽度冲突，宿主拒绝该调整。 |
| EffekseerForMMD v0.21 / v0.25 x64 | 已验证指定路径下的拖放、绘制、重置、删除、重开和 MME 共存。直接打开原始样本仍有限制。 |
| MMDUtility 与其他插件 | 按[原版插件实测](abi/facade-original-plugins.md)分别判断工厂、启停、回调与实际功能。单项成功不覆盖整个插件生态。 |

## DLL 改名与安装迁移

退出 MMS 后成套更新同一构建的 EXE 与 Facade。保留用户工程、资源、插件包和设置，按上表重新整理旧包。先核对布局，再验证菜单、键鼠、设备重置、效果、保存和重开。使用内置桥时不要叠加旧启动代理。显式外部桥的安装方式见[旧 MME 插件包](LEGACY_MME_PACKAGES.md)。

## 验证入口与证据

[发布文件清单](../tools/package-abi-release.py) · [宿主与 Facade 构建](../cmake/plugin_abi.cmake) · [原包实测与限制](abi/facade-original-plugins.md) · [旧插件专题记录](abi/legacy.md) · [分平台交付要求](development/pipeline-and-platforms.md)

原版 DLL 的 Windows 兼容路径保留在 Windows 发行物中。Linux 和 macOS 的目标是工程数据兼容和原生插件移植，不随包分发 Windows 加载器。
