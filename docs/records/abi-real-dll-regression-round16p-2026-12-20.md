# 独立桌面真实 DLL 回归（Round 16O/16P/17F + plugins/legacy926/932）

- 日期：2026-12-20
- 构建：`MikuMikuStudio.exe` 增量构建通过（11s）。
- `run_legacy_scene_dispatch.py --build build/modern --private-desktop`：**62/62 PASS (42s)**，摘要：`build/legacy-scene-dispatch-v4tonjt5/summary.json`。
- `run_mmdfacade_callbacks.py --build build/modern --modes duplicate-zh array peer --private-desktop`：**27/27 PASS (35s)**，摘要：`build/mmdfacade-callbacks-gp_lzvqn/summary.json`。
- 说明：覆盖本轮 `effect_paths.cpp`（`SetCurrentDirectoryA`/`GetCurrentDirectoryA`）、`plugins/legacy932`/`plugins/legacy926` 目录拆分与小写 `plugins` 路径统一，以及 Round 16O/16P/17F 改动后的真实宿主集成回归。
