# Round 17D：`mms.ui.keymap` 1.0 上下文分层快捷键与冲突仲裁验收

- **日期**：2026-12-20
- **ABI 新增**（遵循 `AGENTS.md` 单一 1.0 规范，无外部插件破坏）：
  1. **`sdk/mms/include/mms/ui_keymap.h`**：
     - 服务 ID `MMS_UI_KEYMAP_SERVICE`（`"mms.ui.keymap"`，`major = 1, minor = 0`）。
     - `MmsUiKeyBindingV1`（152B）、`MmsUiKeyResolveResultV1`（160B）、`MmsUiKeymapApiV1`（72B：`@16 registerBinding`、`@24 unregisterBinding`、`@32 setActiveScopes`、`@40 resolveKey`、`@48 queryBindings`、`@56 setUserOverride`、`@64 clearUserOverride`）。
     - 明确 `text_input` / IME 保护不变量：当活动焦点作用域包含 `"text_input"` 时，无 Ctrl/Alt/Meta 修饰的普通键必返回 `matched = 0`，带修饰键仅放行声明 `MMS_UI_KEYMAP_FLAG_ALLOW_IN_TEXT_INPUT` 的命令。
  2. **`src/plugins/manager.cpp`**：
     - 接入 `KeymapApi` 服务端、按插件实例归属的自动卸载清理、同作用域冲突检测（`MMS_UI_KEYMAP_FLAG_CONFLICT` 与 `conflictCount`）、用户改键覆盖优先于插件优先级，以及单调递增 `keymapRevision`。

## 验证结果
- **`mms_abi_c_check`（`tests/plugins/abi_c.c` C11 `_Static_assert`）** 与 **`ui_catalog_c_layout_contract`**：编译通过，**PASS (0.02s)**。
- **`ui_style_canvas_time`（`tests/plugins/ui_style_canvas_time_tests.cpp`）**：**PASS (0.20s)**，覆盖普通键 `ALLOW_IN_TEXT_INPUT` 拒收、作用域栈优先级覆盖、冲突诊断与 `conflictCount`、`text_input` IME 保护与 `Ctrl+Z` 放行、`queryBindings` 容量探测与 `MMS_E_MEMORY` 输出保护、`setUserOverride`/`clearUserOverride` 与 `unregisterBinding`。
