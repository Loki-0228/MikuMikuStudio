# Round 14B：真实宿主窗口隔离桌面 DLL 实测 `legacy_ui_coord_forward`

## 变更概要

1. **探测 DLL 与实窗宿主接入**：
   - 在 [ui_catalog_probe.cpp](../../tests/plugins/ui_catalog_probe.cpp) 与 [ui_catalog_probe.def](../../tests/plugins/ui_catalog_probe.def) 中新增只读导出 `UiLegacyCoordRawApis`，向实窗宿主测试夹具暴露独立探针 DLL 从宿主 `queryService` 取得的真实 `MmsUiGeometryApiV1`、`MmsUiTimelineApiV1`、`MmsUiCurveApiV1`、`MmsUiCanvasGeometryApiV1` 公开服务表指针。
   - 在 [CMakeLists.txt](../../CMakeLists.txt) 中将 `src/plugins/legacy_ui_coord_forward.cpp` 链接进 `ui_catalog_host_tests`，并在 [ui_catalog_host_tests.cpp](../../tests/ui_catalog_host_tests.cpp) 中绑定 `legacyCoordRawApis`。
2. **真实宿主窗口实测覆盖**（[ui_timeline_scroll_checks.inc](../../tests/ui_timeline_scroll_checks.inc)）：
   - **默认布局真机往返**：以主窗口真实 `ClientToScreen` 原点与实时 `app.ViewportRect()` 构造 `LegacyCoordTargetBundle`，实测时间轴标尺（`firstFrame + 2`）、网格（`firstFrame + 1, row 0`）与轨道名（`row 0`）的 `ResolveLegacyCoordForward` + `ResolveLegacyCoordInverse` 往返，并核对原版分隔线 `(20, 170)` / `(120, 160)` 返回 `OutsideRegion`。
   - **L3 `mms.ui.shell` 嵌入视口真机往返**：激活 L3 壳并设置精确嵌入视口 `{80, 60, 560, 380}` 后，验证原版视口中心精确映射至实时 `(320, 220)` 且逆变换还原；L3 壳隐藏视口（`hiddenVp`）时严格返回 `TargetHiddenOrUnpublished`。
   - **真实拖动捕获会话（`LegacyCoordDragSession`）**：在真实主窗口时间轴网格上执行 `Begin` → 网格内 `Move` → 移出至视口 `Move`（保持捕获网格不误切）→ `Commit`。

## 定向验证结果

- 增量构建：`cmake --build MMS-ABI/build/modern --config Release --target mms_plugin_ui_catalog_probe ui_catalog_host_tests` → PASS（0 error）。
- **隔离非输入桌面实窗 DLL 探针（10/10 串行全部通过）**：
  - `build/modern/legacy-coord-live-01a26bf5/ui-verified/summary.json`：**8/8 PASS**（`host=0e6a75112e97`, `plugin=f28530951182`, `facade=d7106453ef3a`，含 `members`、`reference`、`settings`、`handles`、`noinput`、`nocommand`、`safe-ui`、`workspace-disabled`，单组最高 234,956 checks）。
  - `build/modern/legacy-coord-live-01a26bf5/ui-models/summary.json`：**2/2 PASS**（`pmx`、`pmd`，最高 236,482 checks）。
  - 实窗日志确认：`Legacy coord live round-trip PASS: mode=camera firstFrame=0` 在 `safe-ui`、`pmx` 等用例中实际执行并通过。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 维持 2,114 项完全一致（`已验证: 80`、`部分实现: 649`、`仅布局核对: 65`、`待核查: 1320`）。
