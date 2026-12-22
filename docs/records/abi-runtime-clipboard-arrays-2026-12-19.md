# Round 15G：9 类剪贴板明细数组与配置关键帧嵌套子数组只读隔离投影

- **日期**：2026-12-19
- **范围**：`mmp::MMDMainData` 的 9 个剪贴板指针（`bone_pose_cache`、`bone_key_cache`、`morph_key_cache`、`config_key_cache`、`camera_key_cache`、`light_key_cache`、`shadow_key_cache`、`physics_key_cache`、`object_key_cache`）及其 11 个结构体类型与全部字段（共 73 项）：
  - `MMDCopyBonePose`（3 字段）
  - `MMDCopyBoneKey`（6 字段）
  - `MMDCopyMorphKey`（3 字段）
  - `MMDKeyConfigBoneRef`（2 字段）、`MMDKeyConfigOpRef`（3 字段）、`MMDCopyConfigKey`（6 字段，含 `ik_bones` / `op_bones` 嵌套数组）
  - `MMDCopyCameraKey`（9 字段）
  - `MMDCopyLightKey`（3 字段）
  - `MMDCopyShadowKey`（3 字段）
  - `MMDCopyPhysicsKey`（5 字段）
  - `MMDCopyObjectKey`（10 字段）

## 改动摘要

1. **`src/plugins/legacy_scene_memory.hpp`**：
   - 在 `LegacyMemoryCapacities` 中新增 `Clipboard` 结构体，承接 `MMDApp` x64 镜像上的全部 9 类剪贴板源指针。
2. **`src/plugins/legacy_scene_memory.cpp`**：
   - 新增 `BonePoseClipboardRecord`（48 B ABI 断言）与 `Pointers(mdl::DisplayClipboardRecord&)`，并在 `Pointers(MMDAppState&)` 中登记 `0x388..0x3C8` 连续 9 个剪贴板指针槽位，确保快照重定位与指针隔离无宿主地址泄漏。
   - 在 `LegacySceneMemory` 构造期间按 `copiedBoneCount` / `clipboardCounts` 上界校验并深拷贝 9 类数组及 `DisplayClipboardRecord` 内部的 `ikStates` / `selectorStates` 子数组。
3. **`src/plugins/legacy_memory_bridge.cpp` & `src/plugins/legacy_scene_session.cpp`**：
   - 两个生产态快照采集入口均接入 `app.BoneCopyRecords()` / `app.BoneClipboard()` .. `app.AccessoryClipboard()`。
4. **`tests/legacy_scene_geometry_tests.cpp`**：
   - 新增 `CheckClipboardDetailArraysReadback()`，覆盖 9 类剪贴板数组与 2 类嵌套子数组的精确读回及宿主源清零后的完全隔离验证。

## 验证命令与结果

- **增量构建与定向测试**：
  ```powershell
  cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_geometry_tests legacy_scene_memory_tests
  ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^(legacy_scene_geometry|legacy_scene_memory)$" -V --output-on-failure
  ```
  - 结果：`2/2 Passed`（`legacy_scene_memory` 0.88s、`legacy_scene_geometry` 0.28s）
  - 关键输出：`PASS Round 15G 9 clipboard detail arrays + nested config subarrays isolated readback`
- **契约覆盖率审计**：
  - 73 项声明（11 个结构体类型 + 53 个结构体字段 + 9 个 `MMDMainData` 指针字段）从 `仅布局核对` 晋升至 `部分实现`（`已验证: 374`，`部分实现: 748 -> 821`，`仅布局核对: 992 -> 919`，`待核查: 0`）。
