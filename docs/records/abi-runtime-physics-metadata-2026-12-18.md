# Round 15C — 刚体/关节表隔离投影（修正 4 字节偏移）与扩展元数据运行期读回（+67 项升级至部分实现）

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（持续主动发现并补齐 ABI 缺口 / 全量收口条件）
- **前置轮次**：Round 15B（`docs/records/abi-runtime-bone-model-readback-2026-12-18.md`）

## 发现的缺口与实现

1. **补齐 `LegacySceneMemory::Geometry` 刚体表与关节表隔离投影**（`src/plugins/legacy_scene_memory.cpp`）：
   - 此前 `Pointers(mdl::ModelRecord&)` 虽已注册 `rigidTable` / `jointTable`，但 `LegacySceneMemory::Geometry` 从未投影两张表，导致真实插件读取 `MMDModelData::rigid_bodies` / `rigid_body_count` / `joints` / `joint_count` 只能看到空指针与 `0`。
   - 新增 `Pointers(mdl::RigidRecord&)` 与 `Pointers(mdl::JointRecord&)` 枚举 `jpText`/`enText`，自动纳入 `CollectPointers()` 指针归属校验与分离视图重定位。
   - 显式按 MMD 9.32 x64 布局序列化 `MMDRigidBodyData`：修正宿主 `mdl::RigidRecord` 在 `+0x60` 处因 `void* keyData`（8B）与原版 `int body_serial`（4B）导致的 `linear_damping` / `angular_damping` / `restitution` / `friction`（`+0x64..+0x70`）4 字节偏移差异；仅当 `keyData` 落在 `int32_t` 范围内时写入 `body_serial`，超出范围（如 `physics_bake` 临时存入的 64 位 `btMotionState*` 指针）统一净化为 `-1`；宿主 `btRigidBody*`（`body`）强制置空，绝不泄漏宿主指针；独立克隆 `name_jp`/`name_en`。
   - 独立投影 `MMDJointData` 全 15 字段并克隆 `name_jp`/`name_en`，且仅在 `geometry_ == true` 时投影（普通动作快照不复制物理表）。
2. **扩展元数据运行期读回与源释放隔离测试**（`tests/legacy_scene_geometry_tests.cpp`）：
   - 新增 `CheckPhysicsAndExtendedMetadataReadback()`，覆盖：
     - `MMDRigidBodyData` 20 个 CPU 字段（`body` 保持 `仅布局核对`）+ 4 字节偏移精准断言 + 64 位 `keyData` 净化 + `CheckRange` + 源释放隔离。
     - `MMDJointData` 全 15 字段 + `CheckRange` + 源释放隔离。
     - `BoneCurrentData` 剩余 16 个 `BoneMetadata` 投影字段（`tail_pos`、`tail_screen_x/y`、`inherit_index`、`append_weight`、`fixed_axis`、`local_axis`、`unknown_228`、`ik_target/loop/limit/link_count`、`limit_enable/a/b`、`deferred`）。
     - `MMDModelData` 12 个字段（`comment_jp`、`comment_en`、`morph_material_count`、`rigid_bodies`、`joints`、`rigid_body_count`、`joint_count` 及 `ExternalParentBone` 全 5 字段）。
     - `MMDMainData` 4 个 `legacy_root_fields.inc` 字段（`output_width`、`output_height`、`fps`、`english_mode`）。

## 验证结果

- 增量构建与测试：`cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_geometry_tests && ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_geometry$" -V --output-on-failure` — **PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 输出与 `docs/abi/mmd-plugin-coverage.json` 一致：**2,114 项：`已验证 204` / `部分实现 786`（+67） / `仅布局核对 1,124`（-67） / `待核查 0`**。
