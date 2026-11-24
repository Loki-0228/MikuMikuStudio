# 骨骼位置读数与数值输入回到原版动画位移口径

日期：2026-11-24。基线：`ee1e757`（`abi` 分支工作树）。本轮只改位置读数与位置输入的解释口径，不改姿态数据、关键帧、物理模拟或相机。

## 报告与结论

用户报告「骨骼处于默认位置时数值不为 0」。核对后确认这是显示与输入层的口径差异，不是骨骼数据被改写，也不是某次提交新引入的问题。

- 面板位置框、菜单 `300` 数值输入对话框、轴复位回填和批量数值输入都把 `BoneParentBindOffset`（`bone.position[axis] - parent.position[axis]`）加到动画位移 `bone.trans[axis]` 上。没有动画位移的骨骼因此显示父骨骼到自身的固定绑定距离，而不是 `0.00`。
- 原版 MMD 9.32 x64 的同一读数只写 `bone->trans`。静态核对：`PostViewRefresh` 位于文件内 VA `0x140020DD0`，骨骼分支在 `0x140021246`、`0x1400212A2`、`0x1400212FE` 分别读 `[bone+0x148]`、`[+0x14C]`、`[+0x150]`（x64 `BoneRecord::trans`，见 [bone_layout.hpp](../../include/mikumikustudio/bone_layout.hpp)），再以 `%1.2f` 写入控件 `0x220..0x222`；全程没有读取 `position`（`+0x13C`）或父骨骼记录。物理布局分支读 `ikBackup`（`+0x190`）的既有规则不变。

## 改动

- 读数：`src/window/ui_view_refresh.cpp` 去掉三处叠加，位置框只显示 `trans`。
- 输入：`src/window/ui_edit_commit.cpp`（面板失焦与回车提交、绑定数值入口）、`src/window/command_view_menu.cpp`（菜单 `300`、批量数值对话框）、`src/plugins/native_pose_axis.cpp`（轴复位草稿、批量输入、`BoneNumericEdit`）改为直接读写 `trans`，不再加减绑定偏移。
- 复位回填：`src/window/command_control_450.cpp` 的 495 九框回填改为 `0.00`。
- 删除已无调用方的 `include/mikumikustudio/bone_parent_coordinates.hpp`。
- 当前行为文档同步口径：[abi/history.md](../abi/history.md)、[PLUGIN_EDIT_INTEGRATION.md](../PLUGIN_EDIT_INTEGRATION.md)、[PLUGIN_ABI_IMPLEMENTATION.md](../PLUGIN_ABI_IMPLEMENTATION.md)。

## 回归

- `tests/panel_key_tests.cpp`：夹具的子骨骼与父骨骼绑定位置不同，默认姿态下断言 `PostViewRefresh` 后位置框为 `0.00`；既有轴复位、撤销重做与登记断言保留。
- `tests/native_pose_numeric_checks.inc` 新增 `NumericDefaultReadoutChecks`：绑定偏移为 (3,4,5)、动画位移为零时，三个位置框均为 `0.00`。
- 既有断言按新口径调整：`native_pose_axis_checks.inc`（复位回填）、`native_pose_physics_readout_checks.inc`（作者和物理来源的位移读数）、`native_pose_reset_draft_checks.inc`、`native_pose_takeover_checks.inc`、`native_pose_numeric_checks.inc`、`pmm_project_settings_tests.cpp`、`model_edit_controls_checks.hpp`。

## 本机验收

构建：`MSBuild build/modern/native_edit_history_tests.vcxproj` 与 `panel_key_tests.vcxproj`（`/p:Configuration=Release /p:Platform=x64`）直接重建成功。`pmm_project_settings_tests` 需先按下文临时消歧 `pmm_invalid_save_checks.hpp` 才能重建。

| 运行 | 结果 |
| --- | --- |
| `panel_key_tests.exe --bone-translation-reset` | 通过。PMD/PMX、主/分离面板共 12 组 × 3 轴 × 4 提交模式的复位读数全部为 `0.00`。 |
| `native_edit_history_tests.exe --pose-numeric-only` | 448 项通过（含新增的默认姿态零读数用例）。 |
| `native_edit_history_tests.exe --pose-axis-only` | 8,302 项通过，含物理读数、轴复位草稿与接管。 |
| `native_edit_history_tests.exe --pose-command-only` | 7,927 项通过，含 495 九框回填。 |
| `pmm_project_settings_tests.exe --batch-bone-numeric <新目录>` | 通过，覆盖普通失焦批量输入、双击复位、撤销重做与 PMM 重开。 |

## 尚未覆盖

- 未做真实模型的人工窗口视觉复测。本轮证据来自隐藏窗口断言与静态反汇编核对。
- `pmm_project_settings_tests` 的完整目标在本轮时不能直接重建：`tests/pmm_invalid_save_checks.hpp:151` 以 `&plugins::StorageStore::Capture` 取成员地址时，与 [storage_store.hpp](../../src/plugins/storage_store.hpp) 的两个 `Capture` 重载歧义。该问题与本轮无关，已在[后续修复](abi-pmm-invalid-save-probe-2026-11-24.md)中关闭。
