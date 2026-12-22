# Round 16A — 核心受控写回闭环全量复核与升级（+53 项晋升 `已验证`）

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（全量收口条件：布局一致或只读投影不算完成，须经受控写回、共同历史、撤销重做、过时代次拒绝与真实插件闭环验证）
- **前置轮次**：Round 15F（`docs/records/abi-runtime-maindata-media-matrix-2026-12-18.md`）

## 复核范围与实测证据

本轮逐项复核了兼容层经 `SharedHistory` 与公开 MMS ABI 完成受控写回的五大核心数据域，并同时执行了 CTest 历史契约套与隔离非输入桌面真实无清单 DLL（`legacy_scene_dispatch_fixture.dll` + `mms_legacy_mmd_provider.dll`）端到端回归：

1. **相机实时参数与关键帧池（22 项）**：
   - `MMDMainData`：`camera_pos`、`camera_rot_x/y/z`、`camera_distance`、`fov`、`is_orthographic`、`camera_watch_model`、`camera_watch_bone`、`camera_key_frame`（10 项）。
   - `CameraKeyFrameData`：全部 12 字段（`frame_no`、`prev`、`next`、`distance`、`pos`、`rot`、`interpolation`、`orthographic`、`fov`、`selected`、`watch_model`、`watch_bone`）。
   - 代码：`PlanLegacySceneCameraEdit`、`PlanLegacyOrdinaryCameraModeEdit`、`PlanOrdinaryCameraKeys`、`PlanLegacyCameraStructure`（`src/plugins/legacy_scene_history.cpp`）。
2. **主光方向与 `D3DLIGHT9` 完整镜像（2 项）**：
   - `MMDMainData`：`light_direction`、`light`（`src/plugins/legacy_light_history.inc`、`tests/legacy_light_history_checks.inc`、`light-ui` 真实 DLL 模式）。
3. **骨骼局部姿态、编辑标记与骨骼关键帧池（12 项）**：
   - `BoneCurrentData`：`translate`、`rotation`（2 项）。
   - `MMDModelData`：`bone_edited`、`bone_keyframe_pool`（2 项）。
   - `BoneKeyFrameData`：全部 8 字段（`frame_no`、`prev`、`next`、`interpolation`、`position`、`rotation`、`selected`、`physics_disabled`）。
   - 代码：`PlanBoneBlocks`、`BoneChange`、`legacy_bone_key_projection.hpp`。
4. **表情权重与表情关键帧池（7 项）**：
   - `MMDModelData`：`morph_data`（权重受控写回 + 元数据不可变校验）、`morph_keyframe`（2 项）。
   - `MMDModelData::MorphKeyFrame`：全部 5 字段（`frame_number`、`pre_index`、`next_index`、`value`、`is_selected`）。
   - 代码：`src/plugins/legacy_morph_history.inc`、`tests/legacy_morph_history_checks.inc`、`morph-key-move` / `morph-ui` 真实 DLL 模式。
5. **表示 / IK / 外部亲配置关键帧池（10 项）**：
   - `MMDModelData`：`configuration_keyframe`（1 项）。
   - `MMDModelData::ConfigurationKeyFrame`：全部 7 字段（`frame_number`、`pre_index`、`next_index`、`is_visible`、`ik_enabled_flags`、`is_selected`、`relation_setting`）。
   - `RelationSetting`：全部 2 字段（`parent_model_index`、`parent_bone_index`）。
   - 代码：`src/plugins/legacy_display_key_projection.hpp`、`tests/plugins/legacy_ordinary_display_checks.inc`、`display-key-move` / `model-key-move` 真实 DLL 模式。

## 验证结果

1. **核心写回与历史契约 CTest（5/5 PASS）**：
   - `legacy_accessory_mesh`（2,796 D3DX mesh checks）PASS
   - `legacy_scene_memory` PASS
   - `legacy_main_data_binding` PASS
   - `legacy_root_memory` PASS
   - `legacy_scene_history` PASS
2. **隔离非输入桌面真实无清单 DLL 端到端写回回归（11/11 PASS）**：
   - `python D:\MMD-Next\MMS-ABI\tests\plugins\run_legacy_scene_dispatch.py --build D:\MMD-Next\MMS-ABI\build\modern --private-desktop --mode normal --mode factory-write --mode ordinary-pose --mode model-key-move --mode morph-key-move --mode bone-key-move --mode display-key-move --mode global-key-move --mode light-ui --mode morph-ui --mode timeline-ui`
   - 全部 11 组通过（`verifiedNonInputDesktop: true`，证据：`D:\MMD-Next\MMS-ABI\build\legacy-scene-dispatch-36vp27um\summary.json`）。
3. **契约审计**：
   - `tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 完全一致：**2,114 项：`已验证 257`（+53） / `部分实现 864`（-53） / `仅布局核对 993` / `待核查 0`**。
