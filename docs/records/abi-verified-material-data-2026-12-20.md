# Round 16N：`MMDMaterialData` 10 项可编辑材质字段受控写回验收

- **日期**：2026-12-20
- **范围**：`mmp::MMDMaterialData`（`mdl::ModelMaterialRecord`，2292 字节）10 项可编辑材质字段由 `部分实现` 升级为 `已验证`（`LegacyMaterialRecordChange` / `PlanOrdinaryMaterialRecords`，`src/plugins/legacy_editor_state_history.inc`，`RequiresPhysicsReset() == false`）：
  - `material`（`D3DMATERIAL9`：Diffuse/Ambient/Specular/Emissive/Power）、`texture_path`、`sphere_path`、`toon_index`、`edge_enabled`、`edge_color`、`edge_size`、`toon_path`、`material_flag`、`sphere_mode`。
  - 保护不可变结构字段 `face_index_count` 与保留区 `__reserved_6c0` / `__reserved_8c2`（写入返回 `MMS_E_UNSUPPORTED`）。

## 验证结果
- `legacy_scene_history` CTest **1/1 PASS (2.56s)**：`MaterialRecordHistory()` 覆盖全部 10 项字段受控写回、单步撤销/重做、`RequiresPhysicsReset() == false`，以及 `face_index_count` 拒收、越界 `sphere_mode`/`edge_size` 拒收与并发修改 `MMS_E_STALE` 拒收。
- 重跑 `tools/audit_mmd_plugin_contract.py` 更新 `mmd-plugin-coverage.json`。
