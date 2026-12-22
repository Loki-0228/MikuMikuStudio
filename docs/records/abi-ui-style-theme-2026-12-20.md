# Round 17B：`mms.ui.style` 1.0 全局语义主题 Token 与可访问性优先级契约验收

- **日期**：2026-12-20
- **依据**：`docs/PLUGIN_UI_PRESENTATION.md` §7.1 与根目录 `AGENTS.md` ABI 1.0 拍扁规范

## 改动摘要

1. **`sdk/mms/include/mms/ui_style.h`**：
   - 新增主题与密度常量：`MMS_UI_THEME_DARK (1u)`、`MMS_UI_THEME_HIGH_CONTRAST (2u)`、`MMS_UI_THEME_REDUCED_MOTION (4u)`、`MMS_UI_DENSITY_{COMPACT,STANDARD,SPACIOUS}`、`MMS_UI_THEME_SOURCE_{HOST_DEFAULT,OVERRIDE,HIGH_CONTRAST}`。
   - 新增 8 字节对齐结构 `MmsUiThemeTokensV1`（104 B）与 `MmsUiThemeOverrideV1`（96 B），拍扁扩展 `MmsUiStyleApiV1`（48 B → 72 B，新增 `@48 getTheme`、`@56 setThemeOverride`、`@64 clearThemeOverride`）并同步 C++ `static_assert`。
2. **`src/plugins/manager.cpp`**：
   - 接入 Windows `SPI_GETHIGHCONTRAST` / `SPI_GETCLIENTAREAANIMATION` 实时查询，严格执行 `系统高对比度 > 激活覆写 > 宿主默认` 优先级；
   - 维护单调 `themeRevision` 与唯一 `themeOverrideOwner`，冲突返回 `MMS_E_CONFLICT`，非所有者清除返回 `MMS_E_NOT_FOUND`，插件停止/卸载时自动撤销覆写并递增 `themeRevision`；`getPalette` 与 `getTheme` 共享解析结果。
3. **`tests/plugins/abi_c.c` & `tests/plugins/ui_style_canvas_time_tests.cpp`**：
   - 同步 C11 `_Static_assert`（`104 B` / `96 B` / `72 B` 及成员偏移）；
   - 新增默认主题快照、非法标志/密度/负圆角拒绝、`setThemeOverride`/`getPalette` 联动、`clearThemeOverride` 恢复及卸载自动回滚验证。

## 验证结果
- `ui_style_canvas_time` CTest：`PASS (60 checks)`（0.13s）。
- 工作区其余插件全仓检索确认 0 外部引用 `ui_style.h`。
