# 真实 DLL 隔离桌面全量回归验收（Rounds 15G / 16F–16I / 17A 集成后）

- **日期**：2026-12-19
- **被测宿主**：增量重链后的 `build/modern/Release/MikuMikuStudio.exe` 与 `MMDFacade.dll`（包含 Round 15G 9 类剪贴板投影、Round 16F–16I 63 项标量/开关受控写回及 Round 17A L3 Shell NcHitTest/ViewportInput ABI）

## 实测命令与结果

1. **真实无 manifest 旧插件场景分发全套回归（62/62 PASS）**
   ```powershell
   python D:\MMD-Next\MMS-ABI\tests\plugins\run_legacy_scene_dispatch.py --build D:\MMD-Next\MMS-ABI\build\modern --private-desktop
   ```
   - 汇总：`build/legacy-scene-dispatch-xxfp4oz1/summary.json`
   - 结果：**62/62 PASSED**（全部在非输入隔离 Windows 桌面 `verifiedNonInputDesktop: true` 实测通过，涵盖 `normal`、`listener*`、`drop`、`file-*`、`save-*`、`light-ui`、`timeline-*`、`global/display/bone/morph/model/signed-key-move`、`ordinary-pose` 等全部模式）。

2. **MMDFacade ABI 4 真实回调 / 重名 / 数组 / 对等插件回归（27/27 PASS）**
   ```powershell
   python D:\MMD-Next\MMS-ABI\tests\plugins\run_mmdfacade_callbacks.py --build D:\MMD-Next\MMS-ABI\build\modern --modes duplicate-zh array peer --private-desktop
   ```
   - 汇总：`build/mmdfacade-callbacks-c0urou7e/summary.json`
   - 结果：**27/27 PASSED**（`duplicate-zh` 9/9、`array` 9/9、`peer` 9/9，全部覆盖 `PLUGINS/LEGACY`、`PLUGINS/legacy-mmdplugin`、`legacy-mmdplugin` × `MikuMikuDance.exe` / `Renamed Studio.exe` / `中文工作室.exe`）。

## 覆盖率快照（未改动声明计数）
- `已验证`: 401 ｜ `部分实现`: 794 ｜ `仅布局核对`: 919 ｜ `待核查`: 0（总计 2,114 项）
