# `mms.localization` 1.0 分域规划与长度自适应审计

本文记录 MikuMikuStudio 宿主与插件的翻译分域现状、推荐规划、韩语示例语言包验证流程，以及当前 UI 对不同长度译文的自适应边界。

相关文档：[本地化服务规范](localization.md) · [头文件](../../sdk/mms/include/mms/localization.h) · [宿主实现](../../src/plugins/localization_service.cpp)

---

## 1. 分域现状（代码真值）

### 1.1 宿主已预注册域（14 个）
在 [localization_service.cpp](../../src/plugins/localization_service.cpp) 构造函数中已注册：

| 层级 | `scopeKind` | `scopeId` | 默认 `readKind` | 当前动态查表状态 |
| --- | --- | --- | --- | --- |
| 宿主核心 | `HOST_MODULE (1)` | `mms.core` | `STATIC_UI (0)` | 已通过 `RegisterBuiltinUiTranslations()` 灌入 `kLabels`，但 `ui_translation.cpp` 运行时仍只查静态 `kLabels` |
| 菜单 | `HOST_MODULE (1)` | `mms.menu.file` | `STATIC_UI (0)` | 域已注册，待接线 |
| 菜单 | `HOST_MODULE (1)` | `mms.menu.edit` | `STATIC_UI (0)` | 域已注册，待接线 |
| 菜单 | `HOST_MODULE (1)` | `mms.menu.view` | `STATIC_UI (0)` | 域已注册，待接线 |
| 菜单 | `HOST_MODULE (1)` | `mms.menu.background` | `STATIC_UI (0)` | 域已注册，待接线 |
| 菜单 | `HOST_MODULE (1)` | `mms.menu.help` | `STATIC_UI (0)` | 域已注册，待接线 |
| 面板 | `HOST_MODULE (1)` | `mms.panel.camera` | `STATIC_UI (0)` | 域已注册，待接线 |
| 面板 | `HOST_MODULE (1)` | `mms.panel.shadow` | `STATIC_UI (0)` | 域已注册，待接线 |
| 对话框 | `HOST_MODULE (1)` | `mms.dialog.settings` | `STATIC_UI (0)` | 域已注册，待接线 |
| 对话框 | `HOST_MODULE (1)` | `mms.dialog.progress` | `STATIC_UI (0)` | 域已注册，待接线 |
| 模型数据 | `HOST_MODULE (1)` | `mms.model.bone` | `READ_VALUE (1)` | **已接线**（[model_name_translation.cpp](../../src/main/model_name_translation.cpp)） |
| 模型数据 | `HOST_MODULE (1)` | `mms.model.morph` | `READ_VALUE (1)` | **已接线**（[model_name_translation.cpp](../../src/main/model_name_translation.cpp)） |
| 模型数据 | `HOST_MODULE (1)` | `mms.model.group` | `READ_VALUE (1)` | **已接线**（[model_name_translation.cpp](../../src/main/model_name_translation.cpp)） |
| 模型数据 | `HOST_MODULE (1)` | `mms.model.material` | `READ_VALUE (1)` | **已接线**（[model_name_translation.cpp](../../src/main/model_name_translation.cpp)） |

### 1.2 插件已接入域
| 插件 | 根域 (`PLUGIN = 2`) | 子域 (`PLUGIN_MOD = 3`) | 来源 |
| --- | --- | --- | --- |
| 路径追踪 | `org.path_tracing` | `org.path_tracing.menu` | [path_tracing/plugin.cpp](../../src/plugins/path_tracing/plugin.cpp) |

---

## 2. 推荐分域规划

原则：**按「所属功能区 + 文本性质（静态 UI / 动态资产名）」隔离，禁止跨插件抢词，避免短词误替换。**

```text
global ("")                          # 最低优先级兜底
├── mms.core                         # 宿主通用按钮/提示/回退（OK/Cancel/Save/Error）
├── mms.menu.*                       # 顶部主菜单与右键菜单
│   ├── mms.menu.file                # 文件、导入、导出
│   ├── mms.menu.edit                # 编辑、撤销、复制粘贴
│   ├── mms.menu.view                # 视图、显示
│   ├── mms.menu.background          # 背景图、视频、音频
│   └── mms.menu.help                # 帮助、语言切换、设置入口
├── mms.panel.*                      # 主界面常驻面板（待逐步细分注册）
│   ├── mms.panel.camera             # 相机面板
│   ├── mms.panel.shadow             # 阴影面板
│   ├── mms.panel.light              # [规划] 照明面板
│   ├── mms.panel.model              # [规划] 模型操作面板
│   ├── mms.panel.bone               # [规划] 骨骼操作面板
│   ├── mms.panel.facial             # [规划] 表情操作面板
│   ├── mms.panel.accessory          # [规划] 配件面板
│   ├── mms.panel.timeline           # [规划] 时间轴与帧操作
│   └── mms.panel.curve              # [规划] 插值曲线编辑器
├── mms.dialog.*                     # 独立弹窗
│   ├── mms.dialog.settings          # 设置中心与系统设置
│   ├── mms.dialog.cache             # [规划] 缓存管理
│   ├── mms.dialog.autosave          # [规划] 自动备份
│   ├── mms.dialog.shortcuts         # [规划] 快捷键编辑
│   └── mms.dialog.progress          # 进度条对话框
├── mms.model.*                      # 模型动态名称（READ_VALUE，仅在骨骼语言自动翻译开启时查询）
│   ├── mms.model.bone               # 骨骼名
│   ├── mms.model.morph              # 表情/モーフ名
│   ├── mms.model.group              # 显示分组名
│   └── mms.model.material           # 材质名
└── org.<plugin_id>                  # 插件根域（PLUGIN = 2）
    └── org.<plugin_id>.<submodule>  # 插件子域（PLUGIN_MOD = 3，如 .menu / .dialog / .progress）
```

### 查表优先级与隔离规则
1. **作用域链**：当前域 → 父插件域（逐级截断 `.`）→ `mms.core` → `global` → 原文回退。
2. **匹配顺序**（同一作用域内）：`exact` → `regex` → `substring`，新加载表覆盖旧表。
3. **`readKind` 严格隔离**：`STATIC_UI` 规则绝不作用于 `READ_VALUE`（模型/骨骼/表情名），反之亦然。
4. **短词安全**：诸如 `1`、`X`、`Y`、`ON`、`OFF`、`Vol` 等短词禁止放入 `global` 的 `substring` 规则；应限定在具体面板/菜单域并使用 `exact`。

---

## 3. 插件与语言包接入流程

### 插件侧（C/C++）
1. 查询 `mms.localization` 1.0（或使用 [cpp/localization.hpp](../../sdk/mms/include/mms/cpp/localization.hpp) 封装）。
2. `registerModule()` 注册根域（`PLUGIN`）和子域（`PLUGIN_MOD`）。
3. `registerTable()` 注册默认语种表（含 `scopeKind`、`scopeId`、`matchMode`、`readKind`、`source`、`target`）。
4. `reportVisibleText()` 上报可见 UI 文案，供宿主 `ExportCsvTemplate` 导出。
5. 绘制 UI 或响应 `subscribeLanguageChanged` 时调用 `translate()` 刷新控件文本。

### 语言包侧（无需写插件）
1. 在程序同级 `languages\` 目录放置 `.json`（可带 `displayName` 与 `fontFamily`）和/或 `.csv`（英文关键字，如 `rules.ko.csv`）。
2. 启动自动加载，或打开 **帮助 → 设置… → 系统设置 → 语言包 / 重载…** 即时重载并自动注册新语种（如 `ko` / `한국어`）。
3. 在 **帮助 → 设置… → 常规与界面 → 界面语言** 选择 `한국어`，或使用菜单 `260` 轮询切换。

---

## 4. 韩语示例包与 UI 长度自适应审计

已在构建产物目录生成可直接加载测试的韩语示例包：
- [ko.json](../../build/modern/Release/languages/ko.json)（注册 `ko` / `한국어` / `Malgun Gothic`，含短/中/长三级长度的韩语译文，覆盖 `mms.core`、`mms.menu.*`、`mms.dialog.settings`、`org.path_tracing.menu`）。
- [rules.ko.csv](../../build/modern/Release/languages/rules.ko.csv)（覆盖 `bone` / `morph` / `group` / `material` 正则与长短测试规则）。

### 代码级布局自适应核查结论

| 界面区域 | 关键文件与尺寸约束 | 不同长度语言（含长韩语）表现 | 状态 |
| --- | --- | --- | --- |
| 设置中心左侧导航 (`601`) | [res/settings_center.rc](../../res/settings_center.rc)：固定宽 `104 DLU`，`DrawTextW` 带 `DT_END_ELLIPSIS` | 超长文本不会撑破窗口，但会**以 `…` 省略截断**，不会自动加宽列 | ⚠️ 仅截断保护 |
| 设置中心右侧详情区 | [settings_center.inc](../../src/window/settings_center.inc)：固定宽 `338 DLU`；复选框 `14 DLU` 高、按钮 `18 DLU` 高 | 单行固定高度；超长韩语/英文不会自动换行或撑开卡片高度 | ⚠️ 固定宽高 |
| 设置中心语言标签与下拉框 | [settings_center.inc](../../src/window/settings_center.inc)：标签固定 `82 DLU`，下拉框固定宽 `232 DLU` | `한국어` 可完整显示；若其他语种标签超过 `82 DLU` 会截断 | ⚠️ 固定宽度 |
| 设置中心快捷键操作按钮 | [settings_center.inc](../../src/window/settings_center.inc)：`338 DLU` 三等分（约 `108 DLU`/个） | 短/中韩语正常；长译文可能被按钮边界裁剪 | ⚠️ 固定宽度 |
| 系统设置弹窗 (`109`/`110`/`OK`/`Cancel`) | [system_settings_ui.cpp](../../src/window/system_settings_ui.cpp)：固定 `284×238 DLU`；按钮宽 `78/70/52/52 DLU` | 不重叠，但超长文案不会自动扩宽按钮 | ⚠️ 固定宽度 |
| 状态栏 / 主面板硬编码字形 | [ui_translation.cpp](../../src/window/ui_translation.cpp)：`DrawStatusUiGlyphChecked` 仅检查 `kUiChinese`，字体写死 `Microsoft YaHei UI` | 非中文（包括 `ko`）走 ASCII/英文旧路径或系统字体回退，**未接 `mms.localization` 动态翻译** | ❌ 待接线 |
| 模型/骨骼/表情列表名 | [model_name_translation.cpp](../../src/main/model_name_translation.cpp)：已接 `mms.localization`（`READ_VALUE`） | 切换 `한국어` 且勾选「骨骼语言自动翻译」后立即生效；长名称按列表控件水平滚动/截断 | ✅ 已接线 |
| 插件菜单（如 `path_tracing`） | 走 Win32 原生菜单 `HMENU` | 系统菜单自动按最长项扩宽，韩语长译文可完整显示 | ✅ 原生自适应 |

### 后续建议（按优先级）
1. **接线动态翻译**：将 `ui_translation.cpp` 的 `SetUiControlText`、`AddUiComboText`、`settings_center.inc` 标题/按钮及菜单项统一接到 `GlobalLocalizationService().TranslateString(...)`，让 `ko` 等外部语言包真正驱动全部宿主 UI。
2. **动态测量宽度**：对 `settings_center.inc` 的导航栏、标签列与按钮行按 `GetTextExtentPoint32W` 动态留白或启用多行换行，并避免写死 `Microsoft YaHei UI`（改用当前注册语言的 `fontFamily`）。
3. **细分面板域**：按第 2 节逐步把 `mms.core` 的词条拆分到 `mms.panel.*` 与 `mms.dialog.*`。
