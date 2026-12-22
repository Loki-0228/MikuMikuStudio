# Round 16T: MMDMainData 45 项 key_* 输入状态受控写回与验收

- 日期：2026-12-20
- 变更文件：
  - `src/plugins/legacy_editor_state_history.inc`（`KeyStateByte` / `ReadKeyStates` / `LoadKeyStates` / `SameKeyStatesMasked` / `ValidKeyStatesMasked` / `WriteKeyStatesMasked` / `LegacyKeyStateChange` / `PlanKeyStateBlock`）
  - `src/plugins/legacy_scene_history.cpp`（接入 `PlanCameraBlock` 字节白名单、`PlanLegacyOrdinaryCameraModeEdit`、`PlanLegacySceneEdit`）
  - `tests/legacy_scene_history_tests.cpp`（新增 `KeyStateHistory()`）

## 覆盖范围（45 项）
- `0x00018..0x000CB`（45 × `int32_t` = 180B，`upKeyState..menuKeyState`）：
  `key_up` .. `key_alt` 全部 45 个输入状态槽。
- 校验：仅允许 `0..3`（0=未按、1=刚按下、3=按住、2=刚松开），越界/负数返回 `MMS_E_ARGUMENT`，过期快照返回 `MMS_E_STALE`；`RequiresPhysicsReset() == false`。

## 验证结果
- `ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" --output-on-failure`：**1/1 PASS (2.57 sec)**
- `tools/audit_mmd_plugin_contract.py`：`已验证` 619 → 664 (+45)。
