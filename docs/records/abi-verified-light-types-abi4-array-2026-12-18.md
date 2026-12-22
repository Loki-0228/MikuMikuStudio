# Round 16B — `MMDLight9` 与五大关键帧类型闭环晋升（+18 `已验证`）及 ABI 4 数组/标题查询回归修复

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（全量收口条件：诚实区分带已知边界的部分实现与全闭环已验证项）
- **前置轮次**：Round 16A（`docs/records/abi-verified-controlled-writeback-2026-12-18.md`）

## 审查与修复内容

1. **修复 `legacy_callback_tests.cpp` 中文本地化错误断言回归**：
   - 定位到 `tests/plugins/legacy_callback_tests.cpp:717` 在 `array` 模式下仍断言英文字符串 `L"start callback failed"` / `L"invalid object array"`，而宿主已统一输出中文本地化诊断（`L"插件启动回调失败。"` / `L"旧版 MMDPlugin 返回了无效的对象数组。"`）。
   - 修复后重建 `legacy_callback_tests`，实跑 `run_mmdfacade_callbacks.py --observer-abi 4 --modes array peer --private-desktop` **18/18 全绿通过**（`build/mmdfacade-callbacks-q9ykh1ei/summary.json`），覆盖 `MikuMikuDance.exe` / `Renamed Studio.exe` / `中文工作室.exe` 三种宿主文件名 × 三种插件目录布局下的 ABI 4 `createArray4` / `destroyArray4` 与 `getDLL3Object` 跨插件标题查询。
2. **核心回调与钩子 CTest 复核（6/6 PASS）**：
   - `legacy_effect_vtable`（79 typed methods）、`legacy_effect_vtable_real`（real D3DX43 & D3DX32）、`legacy_device_dispatch`（119 SDK methods / 238 callbacks）、`legacy_mme_callback_discovery`、`legacy_file_callbacks`、`legacy_mmd_menu_commands` 全部 PASS。
   - 经逐项复核既有说明，D3D9 设备钩子、窗口钩子、79 项 `HookEffect*` 及 `createWM_APP_ID`/`reserveWM_APP_ID` 仍存在明确记录的未覆盖边界（裸设备、原版 MMHack、跨线程、动态私有依赖等），严格保持 `部分实现`，不降低验收标准。
3. **18 项全闭环项晋升 `已验证`**：
   - **`MMDLight9` 全部 13 字段**（`type`、`diffuse`、`specular`、`ambient`、`position`、`direction`、`range`、`falloff`、`attenuation0/1/2`、`theta`、`phi`）：`legacy_memory_layout` + `legacy_light_history_checks.inc` 全 26 dword 写回/撤销/重做/别名保留/非法值拒绝 + 隔离桌面 `light-ui` 真实无清单 DLL 通过。
   - **5 个成员已全量 `已验证` 的关键帧 `类型`**：`CameraKeyFrameData`、`BoneKeyFrameData`、`MMDModelData::MorphKeyFrame`、`MMDModelData::ConfigurationKeyFrame`、`MMDModelData::ConfigurationKeyFrame::RelationSetting`。

## 契约审计结果

- `tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 完全一致：**2,114 项：`已验证 275`（+18） / `部分实现 847`（-17） / `仅布局核对 992`（-1） / `待核查 0`**。
