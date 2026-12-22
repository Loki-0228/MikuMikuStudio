# MMDFacade MMD 9.26 全量布局与版本锚点（RVA 0x132EA8）兼容验收

- **日期**：2026-12-20
- **实测依据**：直接对照 `refs/MikuMikudance 926 Bridge/MikuMikuDance.exe`、`refs/MikuMikudance 926 CHS/MikuMikudance.exe` 与 `refs/MikuMikuDance_v932x64/MikuMikuDance.exe` 原件反汇编与 PE 数据核对：
  - 全部 37 项 `ExpGet*` 导出名一致，全局 `MMDMainData*` 根指针 RVA 均为 `0x1445F8`；
  - 原始 EXE 版本号双精度常量均位于 RVA `0x132EA8`（9.26 为 `double(9.26)`，9.32 为 `double(9.32)`）；
  - `MMDMainData` 自 `view_width`（`0xA16E8`）起至结构体末尾（`0xA55DF`）在 9.26 下整体前移 `-8` 字节（如 `work_dir_path` `0xA16EE -> 0xA16E6`、`output_width` `0xA18F8 -> 0xA18F0`、`pmm_path` `0xA1924 -> 0xA191C`、`pre_acs_num` `0xA1B50 -> 0xA1B48`、`english_mode` `0xA1B90 -> 0xA1B88`、`physics_mode` `0xA1D4C -> 0xA1D44`、`dir_model` `0xA1E1C -> 0xA1E14`、`master_volume` `0xA54D0 -> 0xA54C8`，尾偏移 `0xA55E0 -> 0xA55D8`）。

## 改动摘要

1. **`src/plugins/legacy_mmd_layout.hpp`**：
   - 将 V926 偏移转换从原先 9 个零散硬编码偏移扩展为全范围 `[0xA16E8, 0xA55E0) -> offset - 8`，并新增 `VersionDouble()`（`9.26` / `9.32`）。
2. **`src/plugins/legacy_scene_memory.hpp` & `src/plugins/legacy_scene_memory.cpp`**：
   - 解除 `layout.version == LegacyMmdVersion::V932` 限制，使路径、矩阵、按键表、行高亮、主题色表、`time_ms`、`array_counts` 与 `playbackPhysicsMode` 均经 `layout.Offset(...)` 在 9.26 与 9.32 下完整投影。
3. **`src/plugins/legacy_main_data_binding.hpp` & `src/plugins/legacy_main_data_binding.cpp`**：
   - 在 `Anchor` 中新增只读页面映射 RVA `0x132EA8`，按配置写入 `double(9.26)` 或 `double(9.32)`；
   - `GetterUse` 同时识别 `0x1445F8`（主数据根）与 `0x132EA8`（版本号，含 `lea`/`mov`/`add` 与 SSE2 `movsd`/`comisd`/`ucomisd` 指令），版本查询直接返回只读锚点，无场景锁、跨线程及早期 `Initialize` 阶段均可安全读回；
   - 同时挂钩 `GetModuleHandleW` 与 `GetModuleHandleA`，并放行 `nullptr` 与 `"MikuMikuDance.exe"` 两种模块名查询。
4. **`src/plugins/legacy_mmd_plugin.cpp`**：
   - 将 `discovered.config.legacyMmdVersion`（`PLUGINS/config.json` 中的 `"legacyMmdVersion": "9.26"`）透传至 `mmeModule` 及所有旧插件的 `LegacyMainDataBinding`。
5. **`tests/legacy_root_memory_tests.cpp`**：
   - 扩展 V926 校验至 `0xA16E0 (view_width)`、`0xA1900 (bone_offset_x)`、`0xA1DC0 (shadow_map_preview)`、`0xA54C8 (master_volume)` 等全区间偏移。
6. **`tests/plugins/legacy_main_data_fixture.cpp` & `tests/plugins/legacy_main_data_binding_tests.cpp`**：
   - 在 `/O2` 与 `/Od` 两个真实 DLL 夹具中新增 `ReferenceVersionW/A`、`ReferenceVersionNamedW/A`、`ReferenceRootA`，并新增 `VersionAnchorChecks` 专项验证 RVA `0x132EA8` 双精度版本（`9.26` / `9.32`）、`GetModuleHandleA`/`GetModuleHandleW` 及 `"MikuMikuDance.exe"` 查询路径；同步修复 `GetterUse` 指令边界（`pos + 7`）、`REX.B` 掩码（`& 0xF1`）与外部 hook 顺序。

## 验证结果
- 4 项核心契约测试全部通过（`4/4 Passed`, 4.70s），专项补强后 `legacy_main_data_binding` 再次通过（`1/1 Passed`, 0.21s）：
  - `legacy_main_data_binding` PASS（含 `/O2` + `/Od` 双夹具 9.26/9.32 版本锚点与 `GetModuleHandleA` 专项测试）
  - `legacy_scene_geometry` PASS
  - `legacy_root_memory` PASS（170 项标量映射 + V926/V932 全区间验证）
  - `legacy_scene_history` PASS
- 最新 `MikuMikuStudio.exe` 隔离桌面回调回归（`run_mmdfacade_callbacks.py --build D:\MMD-Next\MMS-ABI\build\modern --modes duplicate-zh array peer --private-desktop`）：**27/27 PASS (32s)**，汇总见 `build/mmdfacade-callbacks-mktgpfmh/summary.json`。
