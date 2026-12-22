# Round 16O：`MMDRigidBodyData` 17 项与 `MMDJointData` 12 项物理参数受控写回验收

- **日期**：2026-12-20
- **范围**：29 项物理刚体与关节字段由 `部分实现` 升级为 `已验证`（`LegacyRigidRecordChange` / `PlanOrdinaryRigidRecords`、`LegacyJointRecordChange` / `PlanOrdinaryJointRecords`，`src/plugins/legacy_editor_state_history.inc`，均保持 `RequiresPhysicsReset() == true`）：
  1. **`mmp::MMDRigidBodyData`（17 项）**：`name`、`bone_index`、`group`、`collision_mask`、`shape`、`size`、`position`、`rotation`、`mass`、`mode`、`physics_with_bone`、`no_physics`、`linear_damping`、`angular_damping`、`restitution`、`friction`、`world_matrix_inv`。
     - 精确转换 9.32 快照布局（`+0x64..+0x73`）与宿主 `mdl::RigidRecord` 布局（`+0x68..+0x77`），保护不可变 `body_serial`、堆串指针 `name_jp`/`name_en` 与原生 Bullet 指针 `body`。
  2. **`mmp::MMDJointData`（12 项）**：`name`、`rigid_body_a_index`、`rigid_body_b_index`、`position`、`rotation`、`translation_limit_upper`、`translation_limit_lower`、`rotation_limit_upper`、`rotation_limit_lower`、`spring_translation`、`spring_rotation`、`max_distance`。
     - 保护不可变约束 UID `joint_index` 与堆串指针 `name_jp`/`name_en`。

## 验证结果
- `legacy_scene_history` CTest **1/1 PASS (3.16s)**：`PhysicsRecordHistory()` 覆盖 17+12 项字段受控写回、`LastPublicationRequiresPhysicsReset() == true`、单步撤销/重做，以及不可变 `body_serial`/`joint_index`、越界 `group`/`rigid_body_a_index` 与并发过期拒收。
- 重跑 `tools/audit_mmd_plugin_contract.py`：`已验证` 由 **517 → 546（+29）**，`部分实现 771`，`仅布局核对 797`，`待核查 0`。
