# MMDFacade 与旧版 MMD 插件兼容性说明

[SDK 总览](README.md) · 插件开发 Skill（SDK 发布包根目录 `SKILL.md`）

本页面向同时接触旧版 MMD 插件（`MMEffect`、`MMDPlugin`）与新版原生 MMS ABI 1.0 插件的开发者，说明 `MMDFacade.dll` 的兼容机制、9.26 / 9.32 双布局目录隔离规则、已知限制以及与原生插件共存时的注意事项。

## 原生插件与旧版插件的边界

- **新开发插件请统一使用 MMS ABI 1.0**（导出 `MMSPluginGetApi`，查询 `MmsHostV1` 服务，详见 [README.md](README.md)）。不要在新插件中依赖 `MMDFacade.dll`、旧版 `MMDPlugin.dll`、`MMHack.dll` 或固定内存偏移。
- **平台范围**：`MMDFacade.dll` 与旧版 MMD DLL 兼容层仅随 **Windows x64 完整档**分发；`mmd932` 精简档以及 Linux / macOS 目标不包含旧版 Windows 插件加载器。
- **免额外代理 DLL**：MMS 完整档自带合并版 `MMDFacade.dll`，内置 37 个 `Exp*` 导出、MME 桥与 `MMDPlugin` 入口（`getHWND`、`getMMDPluginVersion` 等），不再需要额外放入旧版 `MMDPlugin.dll`、`MMHack.dll` 或上游 `d3d9.dll` 代理。

## 9.26 与 9.32 双布局目录隔离机制

在原版 MMD x64 中，`MMDMainData` 从 `view_width`（`0xA16E8`）到尾部（`0xA55DF`）的字段在 9.26 中全部比 9.32 提前 **8 字节**（例如 `0xA18F8` 在 9.26 是相机距离，在 9.32 是输出宽度）。

当前宿主支持在**同一进程内按目录隔离并同时运行 9.26 与 9.32 旧版 `MMDPlugin`**：

1. **按模块绑定独立投影视图**：来自 `PLUGINS/legacy926/` 的模块绑定到 9.26 偏移的 `MMDMainData` 视图与独立锚点（含 9.26 PE 头与 `0x132EA8` 版本号）；来自 `PLUGINS/legacy932/` 的模块绑定到 9.32 视图与锚点。两套视图分别维护各自的工作线程快照缓存。
2. **按调用方模块区分版本与 EXE 哈希**：兼容层在 `GetFileVersionInfo*` 与 CryptoAPI（`CryptCreateHash` / `CryptGetHashParam`）IAT 转发桩中识别调用方所属模块，分别返回对应 9.26 或 9.32 原版 `MikuMikuDance.exe` 的版本号与 SHA-256 摘要。
3. **跨视图写回仲裁**：两套视图共享同一权威宿主场景与共同撤销历史。某一方回调提交修改后，宿主推进场景修订号并刷新各布局工作线程快照；若嵌套回调期间另一布局已修改场景，过期的跨视图写回会被拒绝并回滚，防止字段错写。

## 目录安装与布局选择规则

旧版 x64 插件必须按目标版本放入对应的专用目录（各自从深度 0 开始扫描），原生 MMS 插件仍放在 `PLUGINS/<插件名>/`：

| 目录扫描结果 | 宿主采用的布局 |
| --- | --- |
| 仅 `PLUGINS/legacy932/` 发现旧包，或两个目录均为空 | 仅启用 **9.32**（默认） |
| 仅 `PLUGINS/legacy926/` 发现旧包 | 仅启用 **9.26** |
| `PLUGINS/legacy926/` 与 `PLUGINS/legacy932/` 同时发现旧包 | **双布局并行（9.26 + 9.32）**：按插件目录分别绑定 9.26 / 9.32 独立视图 |

注意事项：
- **必须放对目录**：依赖 9.26 偏移的旧插件（如 `FirstPersonCamera v0.01`）必须放入 `PLUGINS/legacy926/`；误放入 `legacy932/` 仍会因 8 字节偏移不匹配而被宿主校验拒绝写入。
- **旧版 `MMEffect.dll` 仍为单套**：同一进程只启用一套兼容的 x64 `MMEffect.dll`（其布局随所在 `legacy926/` 或 `legacy932/` 目录确定），不要在两个目录同时放置两份 `MMEffect.dll`。
- 顶层 `PLUGINS/legacy/` 已不再用于选择布局，请迁移到 `PLUGINS/legacy932/` 或 `PLUGINS/legacy926/`。
- `PLUGINS/config.json` 仅控制禁用列表与扫描深度，不能通过配置项切换布局；调整目录后需重启宿主。

## 渲染后端与原生插件共存注意事项

- **旧版 MMEffect 与 DX9 / DX12**：
  - 启用旧版 MME 效果时渲染走 D3D9 路径（含 D3D9On12），原生 DX12 视口服务（`mms.render.dx12.*`、`mms.compute.deformer` GPU 路径）可能不可用或处于回退状态。原生插件应先通过 `mms.render.viewport-backend` 与 `queryService` 检测当前后端能力，不得假定 DX12 始终激活。
- **文件名与副本缓存**：
  - 宿主不再要求主程序改名为 `MikuMikuDance.exe`。加载器会在缓存副本中重写旧 DLL 的导入表，不会修改用户的原始插件文件。
- **生命周期差异**：
  - 部分旧版 ABI 3 插件未导出 `destroy3`，停用后模块会保留至进程退出；原生 MMS 插件仍必须完整实现 `stop` / `destroy` 并在 `stop` 前释放全部句柄与租约。
  - 针对 MMD 9.31 x64 编译并严格校验版本号的旧插件（如 `qCameraModeUndo` 等）在工厂阶段可能主动返回空并拒绝加载，属正常行为。
- **写入权限与共同历史**：
  - 旧版插件通过 Facade 对受控字段（如相机、附件父绑定等）的修改会接入宿主的校验与共同撤销历史；绕过校验的非法写入会被拒绝并回滚。
  - 原生插件如需读取或修改场景、名称、来源路径和附件父绑定，请直接使用 `mms.scene` 1.0、`mms.scene.edit` 1.0 与 `mms.edit` 1.0（参见 [edit.md](edit.md)、[scene-names.md](scene-names.md)、[source-paths.md](source-paths.md)），不要读取或依赖旧版内存布局。
