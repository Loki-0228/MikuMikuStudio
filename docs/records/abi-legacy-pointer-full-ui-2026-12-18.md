# Round 14D — 生产旧坐标逆变换全 `mms.ui.*` 服务束接线（DPI / L2 替换面板 / 侧栏变化）

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（先补通用 UI 能力，再做旧坐标转发 第 3–5 条）
- **前置轮次**：Round 14C（`docs/records/abi-legacy-pointer-inverse-2026-12-18.md`）

## 改动内容

1. **MMDFacade 公开 UI 坐标服务束只读导出（不绕行私有宿主状态）**：
   - `src/legacy_adapter/CMakeLists.txt`：导出 `MMSFacadeReadUiCoordApis`。
   - `src/legacy_adapter/native_scene.hpp` / `src/legacy_adapter/native_scene.cpp`：在 `Instance` 中增加 `MmsUiGeometryApiV1 geometry`、`MmsUiTimelineApiV1 timelineUi`、`MmsUiCanvasGeometryApiV1 canvasGeometry` 成员（`Stop` 时清零），新增 `CompleteReader` 重载，并实现 `MMSFacadeReadUiCoordApis` 通过公开 `host.queryService` 惰性获取 `MMS_UI_GEOMETRY_SERVICE`、`MMS_UI_TIMELINE_SERVICE`、`MMS_UI_CURVE_SERVICE` 与 `MMS_UI_CANVAS_GEOMETRY_SERVICE`。
2. **宿主侧 `ReadFacadePointerState` 与 `ObserveMouse` 全服务束接线**：
   - `src/plugins/legacy_native_client.hpp` / `src/plugins/integration.cpp`：声明并实现 `ReadFacadeUiCoordApis(...)`，升级 `ReadFacadePointerState`，当满足 `owner->shellActive || owner->hiddenWorkspaceRegions != 0 || ui_scale::Percent() != 100 || owner->SidebarWidth() != 242` 时，装配完整 `LegacyCoordTargetBundle`（含 `geometry`/`timeline`/`curve`/`canvasGeometry` 与 `viewportRect`），经 `TranslateLivePointerStateToClassic` 将 live 指针坐标按语义逆变换回原版 9.32 客户区坐标。
   - `src/plugins/legacy_mmd_plugin.cpp`：在 `ObserveMouse` 中采用同等完整 `mms.ui.*` 服务束逆变换逻辑作用于 `legacyMouse` 副本，保持原生 `MOUSEHOOKSTRUCT` 不被篡改。
3. **定向契约测试扩展**：
   - `tests/legacy_ui_coord_forward_tests.cpp`：在 `TestTranslateLivePointerStateToClassic()` 中新增 200% DPI 滚动时间轴网格与 150% DPI L2 替换插值曲线手柄两组实测断言。

## 验证结果

1. **增量构建**：
   - `cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target MMDFacade legacy_ui_coord_forward_tests MikuMikuStudio` — **PASS**。
2. **契约与性能测试**：
   - `ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_ui_coord_forward$" -V --output-on-failure` — **PASS（84 checks）**，`PERF: 20000 forward+inverse pairs in 10314 us (0.5157 us/pair)`。
3. **隔离桌面真机 MMDFacade 回调回归**：
   - `python D:\MMD-Next\MMS-ABI\tests\plugins\run_mmdfacade_callbacks.py --build D:\MMD-Next\MMS-ABI\build\modern --modes duplicate-zh --private-desktop` — **9/9 PASS**（`D:\MMD-Next\MMS-ABI\build\mmdfacade-callbacks-3_z_h03k\summary.json`）。
