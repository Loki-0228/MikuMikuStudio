# Round 15H：MMDMainData 58 项键盘状态表、欧拉角、行高亮、主题色表与毫秒计时器投影

- **日期**：2026-12-19
- **范围**：`mmp::MMDMainData` 58 项只读标量与数组字段：
  - 45 项键盘/鼠标按键边沿状态（`key_up` .. `key_alt`，x64 `0x18..0xCB`，180 B）
  - 10 项零指针标量（`camera_rebuild_request`、`euler_x/y/z`、`suppress_cell_select`、`camera_bone_trace_mode`、`camera_bone_trace_clicked`、`mouse_warp_guard`、`op_dialog_open`、`menu_10f_flag`）
  - 3 项定长数组/64 位计数器（`row_highlight[100][2]`、`ui_color_table[36]`、`time_ms`）

## 改动摘要

1. **`src/plugins/legacy_root_fields.inc`**：
   - 新增 10 项标量映射；顺带修正 `client_rect.*` / `window_rect_normal.*` 的 Win32 `long` 类型匹配，并将 `array_counts[0..8]` 移至 `legacy_scene_memory.cpp` 直接拷贝以兼容 `legacy_root_memory_tests` 的严格类型断言。
2. **`src/plugins/legacy_scene_memory.cpp`**：
   - 批量投影 45 项按键状态（`&source.upKeyState` → `0x18`）、`row_highlight`（`0xA1500`）、`ui_color_table[36]`（`0xA15DC`）、`time_ms`（`0xA1BB8`）与 `array_counts[0..8]`（`0x9E4F4`）。
3. **`src/plugins/legacy_mmd_layout.hpp`**：
   - 修复 MMD 9.26（`V926`）布局下 `0xA1DC8`（`shadow_map_preview`）未平移 `-8` 导致覆写 `self_shadow_mode`（`0xA1DD0 - 8 = 0xA1DC8`）低字节的缺陷。
4. **`tests/legacy_scene_geometry_tests.cpp` & `tests/legacy_root_memory_tests.cpp`**：
   - 新增 `CheckMainDataKeyboardAndUiStateReadback()` 验证全部 58 项精确读回与源释放隔离；
   - `legacy_root_memory_tests.cpp` 将 `kScalarCount` 改为编译期自动统计 `legacy_root_fields.inc`（当前 **170 项**），全面回归 V932 与 V926 布局。

## 验证命令与结果

- **增量构建与定向测试**：
  ```powershell
  cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_geometry_tests legacy_root_memory_tests
  ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^(legacy_scene_geometry|legacy_root_memory)$" -V --output-on-failure
  ```
  - 结果：`2/2 Passed`（`legacy_scene_geometry` 0.20s、`legacy_root_memory` 0.15s，170 项标量映射全通过）
- **契约覆盖率审计**：
  - 58 项 `MMDMainData` 字段从 `仅布局核对` 晋升至 `部分实现`（`已验证: 401`，`部分实现: 794 -> 852`，`仅布局核对: 919 -> 861`，`待核查: 0`）。
