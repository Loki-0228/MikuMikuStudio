# 隔离桌面真实 DLL 联合回归验收（Round 15I + 16K + 17B + 17C + MMD 9.26）

- **日期**：2026-12-20
- **构建产物**：`D:\MMD-Next\MMS-ABI\build\modern\Release\MikuMikuStudio.exe` 与 `MMDFacade.dll`（增量构建零错误，已包含 Round 15I 64 项实时投影/镜像、Round 16K 34 项受控写回、Round 17B `mms.ui.style` 主题令牌、Round 17C `mms.ui.workspace` L2 停靠树及 MMD 9.26 全量布局/版本锚点兼容）。

## 回归结果（89/89 PASS）
1. **首轮联合回归（Round 15I/16K/17B/17C/MMD 9.26）**：
   - `run_legacy_scene_dispatch.py --build build/modern --private-desktop`：**62/62 PASS (41s)**，`build/legacy-scene-dispatch-kfs9dml0/summary.json`。
   - `run_mmdfacade_callbacks.py --build build/modern --modes duplicate-zh array peer --private-desktop`：**27/27 PASS (32s)**，`build/mmdfacade-callbacks-ajw56b51/summary.json`。
2. **次轮联合回归（追加 Round 16L/16M/16N/17D/17E）**：
   - `run_legacy_scene_dispatch.py --build build/modern --private-desktop`：**62/62 PASS (43s)**，`build/legacy-scene-dispatch-z_wtrxjn/summary.json`。
   - `run_mmdfacade_callbacks.py --build build/modern --modes duplicate-zh array peer --private-desktop`：**27/27 PASS (34s)**，`build/mmdfacade-callbacks-mh3c52pn/summary.json`。
