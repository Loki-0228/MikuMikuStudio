# 独立桌面真实 DLL 回归（Round 16Q/16R + com_wrappers/scene_router 修复）

- 日期：2026-12-20
- 构建：`MikuMikuStudio.exe` 串行增量构建通过。
- `run_legacy_scene_dispatch.py --build build/modern --private-desktop`：**62/62 PASS (46s)**，摘要：`build/legacy-scene-dispatch-dd0e05dm/summary.json`。
- `run_mmdfacade_callbacks.py --build build/modern --modes duplicate-zh array peer --private-desktop`：**27/27 PASS (38s)**，摘要：`build/mmdfacade-callbacks-6dhdh_ol/summary.json`。
- 覆盖内容：`com_wrappers.cpp` `resolve_main_window`、`scene_router.cpp` `initialize` 失败诊断输出，以及 Round 16Q（`MMDAccessoryData` +3）与 Round 16R（`MMDMainData` +22）改动后的真实宿主回归。
