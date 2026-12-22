# `mms.localization` 1.0 — 多语言与作用域翻译规范

## 1. 设计目标
- 所有语种注册、切换、广播、作用域替换规则及可见文本采集均通过统一的 `1.0` 服务 `mms.localization` 完成。
- 宿主默认首次启动语言为 **`en`**（英文），单击原版语言切换菜单时按当前已注册语种列表顺序轮询（默认内置 `en → ja → zh-CN`，后续接插件动态注册的语种）。
- Windows 的「帮助」首项（命令 `260`）显示下一种语言的本族语名称。默认英文界面显示「日本語」，日文界面显示「简体中文」，中文界面显示「English」。打开菜单时读取当前注册顺序，单击使用同一顺序切换。插件注册和注销会在下次打开时反映在标题上。打开菜单本身不切换语言、不广播通知。
- 「帮助 → 设置… → 常规与界面 → 语言与翻译 → 界面语言」列出注册表中的显示名，直接按语言代码切换。插件语种即使共用英文的旧式界面标记，也能单独选中。切换后刷新当前设置页和主窗口，插件收到一次语言变更通知。选项在窗口打开期间被注销时，丢弃该次选择并刷新列表。
- 宿主**不内置**任何 LLM 调用，也不在公共 ABI 中提供二进制/文本 hack 注入接口。外部翻译工具通过 `collectVisibleTexts()` 获取带混淆 `entryHash` 的可见文本表，导出跨平台 `.ods` 语言包供人工或 LLM 翻译后交由宿主读取。

## 2. 模块作用域命名规范（编写辅助准则）
虽然不强制硬拒绝未注册模块的插件，但所有宿主模块与插件**应当**在启动时调用 `registerModule()` 声明可读的模块 ID，便于翻译表格按作用域精准生效、避免误替换：

| 作用域级别 | 示例 ID | 说明 |
| --- | --- | --- |
| 全局 (`GLOBAL`) | `""` | 最低优先级，仅当无更细作用域规则命中时使用 |
| 本体模块 (`HOST_MODULE`) | `mms.core`、`mms.menu.file`、`mms.panel.camera`、`mms.panel.shadow`、`mms.dialog.settings` | MMS 本体各功能区 |
| 插件根 (`PLUGIN`) | `org.dxfx12`、`org.mmv`、`org.physx_mms`、`org.ppf_bone`、`org.bullet3`、`org.path_tracing` | 整个插件共用翻译 |
| 插件模块 (`PLUGIN_MOD`) | `org.dxfx12.menu`、`org.dxfx12.progress`、`org.mmv.window` | 插件内部子模块 |

## 3. 查找优先级与匹配规则
`translate()` 按以下顺序依次尝试命中，且相同文本自动复用：
1. 当前指定作用域（如 `PLUGIN_MOD` 或 `HOST_MODULE`）
2. 父插件作用域（当传入 `PLUGIN_MOD` 时，取其 `.` 前缀）
3. `mms.core`
4. `GLOBAL`
5. 原文回退

每条规则支持：
- **`matchMode`**：
  - `MMS_I18N_MATCH_EXACT`（全匹配：整串完全相等）
  - `MMS_I18N_MATCH_REGEX`（模糊/正则匹配：ECMAScript 正则语法）
  - `MMS_I18N_MATCH_SUBSTRING`（截取匹配：逐字匹配并替换子串）
- **`caseSensitive`**：`MMS_I18N_RULE_CASE_SENSITIVE` 置位时区分大小写。
- **`readKind`**：区分静态 UI 文本（`STATIC_UI`）与从资产读取的动态名称（`READ_VALUE`，如模型名、骨骼名、表情名）。

## 4. 跨平台语言包格式（`.ods` + 运行时 JSON 缓存）
语言包使用开放标准 OpenDocument 电子表格 **`.ods`**（Excel 与 LibreOffice 均原生支持打开，包含两个分页）：
1. **`ReplaceTable`（替换表）**：左侧固定列为 `ScopeKind | ScopeId | MatchMode | CaseSensitive | ReadKind | Source`，右侧按语种顺序排列（`en | ja | zh-CN | ...`）。
2. **`HookTextTable`（一对一显示文本表）**：`EntryHash`（带盐混淆的入口标识，不暴露原始指针/偏移）+ `ScopeId` + `MatchMode` + `CaseSensitive` + `ReadKind` + 各语种明文译文。

## 5. Windows 菜单与设置验证

验收时在原生、Facade 9.32、Facade 9.26 三个独立安装副本中加载 DXFX12、MMV、翻译、Bullet3、路径追踪和 PPFBone。检查首项名称和实际切换目标一致，设置和关于保持可见，关闭后原设置命令各恢复一份。旧版 `84f6e88d7895` 的记录只验证快捷入口和三语切换。

[菜单测试](../../tests/menu_language_tests.cpp)覆盖两套菜单资源。[设置对话框测试](../../tests/settings_center_checks.inc)从英文直接选择简体中文，再切到日文、临时注册的法文并返回英文，核对当前语言、显示名与通知次数。重复选择法文不再广播。该用例验证语言注册和选择，法文的实际翻译内容由语言包提供。
