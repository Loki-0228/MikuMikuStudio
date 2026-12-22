# Round 16Q: MMDAccessoryData 3 项绘制顺序/当前材质/行选中受控写回与验收

- 日期：2026-12-20
- 变更文件：
  - `src/plugins/legacy_global_key_history.inc`（扩展 `AccessoryLiveScalars` / `ReadAccessoryScalars` / `SameAccessoryScalars` / `ValidAccessoryScalars` / `WriteAccessoryScalars` / `AccessoryEditableByte`）
  - `tests/legacy_scene_history_tests.cpp`（扩展 `AccessoryRecordHistory()`：新增 backing `D3DMATERIAL9[4]` 与 `draw_order`/`current_material`/`is_selected` 写回、撤销、重做及越界拒绝）

## 覆盖范围（3 项）
- `mmp::MMDAccessoryData::draw_order`（`order`, `uint8_t`）
- `mmp::MMDAccessoryData::current_material`（`currentMaterial`, `int32_t`, `-1` 或 `< materialCount`）
- `mmp::MMDAccessoryData::is_selected`（`rowSelected`, `uint8_t`, `0..1`）

## 验证结果
- `ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" --output-on-failure`：**1/1 PASS (2.92 sec)**
- `tools/audit_mmd_plugin_contract.py`：`已验证` 578 → 581 (+3)。
