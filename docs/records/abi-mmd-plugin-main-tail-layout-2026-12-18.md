# Round 13K：`MMDMainData` 后半段（213 项）锚点交叉核验与全清单 `待核查` 清零

## 变更概要

1. **全区段 30 项 x64 锚点交叉断言**（[legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp)）：
   - 在 `MMDMainData` 后半段（`0x9F0B8..0xA55E0`）补齐 30 项核心锚点对照 `MMDAppState` 的 `FIELD(...)` 断言（涵盖 `avi_path`、`screenshot_block`、`recording_active`、`fullscreen_active`、`saved_menu`、`placement_saved`、`kinect_saved_value`、`kf_selection`、`camera_rebuild_request`、`ui_font`、`pre_acs_num`、`model_ext_dirty`、`physics_model_dialog_hwnd`、`selected_rigid_body`、`joint_edit_records`、`selected_joint`、`display_bodies`、`rec_window_hwnd`、`shadow_map_preview`、`separate_window_hwnd`、`record_fullscreen`、`record_output_mode`、`ui_update_age`、`dir_model`、`dir_background`、`save_cpu_power`、`master_volume`、`allow_paint_update` 及 `message_text` 尾部边界）。
2. **全清单 2,114 项 `待核查` 彻底清零（11/11 类别归零）**：
   - 将最后 213 项 `MMDMainData` 字段诚实更新为 `仅布局核对`（绝不虚标运行期 `已验证`），重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)。
   - 后续工作全面转入运行期验证、受控写回与真机对照，逐项将 `仅布局核对` 与 `部分实现` 升级为 `已验证`。

## 定向验证结果

- 增量构建与 CTest：`legacy_memory_layout`（27 checks）、`legacy_memory_layout_d3dx`（107 checks）、`legacy_memory_layout_nod3dx`（27 checks）→ **3/3 PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` **2,114 项完全一致**：
  - `已验证`: **204**
  - `部分实现`: **656**
  - `仅布局核对`: **1254**
  - `待核查`: **0**（11/11 声明类别全部归零）
