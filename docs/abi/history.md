# 编辑事务、共同历史与负帧

[返回功能总览](README.md)

本功能按可验收阶段推进，阶段结束回到[日常替代main里程碑](main-parity.md#近期里程碑日常可替代-main)重新排序。新增登记、保存、跨零粘贴及其依赖全部保留，只降低后续扩展优先级；已开放负帧功能的错误仍优先修复。

2026-11-18：[旧插件与时间轴拖动的共同历史记录](../records/abi-legacy-timeline-history-gap-2026-11-18.md)已补上纯负帧共同事务，原失败回归及真实 HWND 移动/取消/释放、插件与拖动两级撤销重做通过。正帧、混合选择和跨零仍未迁移，普通启动共同历史继续关闭。

## 当前推进范围

### EDIT-01 · I10 普通启动模型顺序、轮廓线粗细弹窗与骨骼/表情关键帧倍增迁移（2026-12-07，通过）

已完成普通启动模型绘制/计算顺序（`NativeModelOrderPlan` / `CommitBoundModelOrder`，`HistoryKind::Scene`）、模型轮廓线粗细弹窗（`NativeModelOutlinePlan` / `native_model_outline_ui.cpp`，`HistoryKind::Scene`）及模型骨骼/表情关键帧倍增 `251/252`（`NativeModelMultiplyPlan` + `command_view_menu.cpp`，`HistoryKind::ModelKeys`，含 `GuardOrdinaryTimelineChange` 与 `DiscardOrdinaryTimelineRedo`）向共同历史的迁移；至此 `src/plugins/native_*.cpp` 中除 H1B 旧环探针 `native_vpd_import.cpp` 外其余原生命令普通启动路径已全部迁入共同历史。x64 Release 增量构建 `native_edit_history_tests` 与 `MikuMikuStudio` 零错误通过；SDK 头文件零变动；4 组定向回归（`--model-order-only` 5,774、`--model-outline-only` 1,874、`--model-outline-ui-only` 4,845、`--model-multiply-only` 2,989）共 **15,482 项检查全部通过**。I10 总收据（本地证据 `build/edit01-card-i10-20261207/verification.json`，未随本文发布）

### EDIT-01 · I9 普通启动动画曲线写回、VMD 导入、附件 HUD、视口操控与骨骼登记迁移（2026-12-07，通过）

已完成普通启动动画曲线编辑器写回（全局 `HistoryKind::GlobalKeys`、表情与骨骼 `HistoryKind::ModelKeys`，`native_curve_commands.cpp` + `animation_curve_host_ui.cpp`）、VMD 动作导入（模型 `HistoryKind::ModelKeys` / 全局 `HistoryKind::GlobalKeys`，`native_vmd_import.cpp`）、附件 HUD 轴拖动（`HistoryKind::Global`，`native_accessory_hud_history.cpp` + `frame_modes.cpp`）、视口拖动/滚轮/小键盘预设视角（`HistoryKind::Global` / `HistoryKind::Model`，`native_viewport_history.cpp`）及骨骼关键帧登记（`HistoryKind::ModelKeys`，`native_bone_registration.cpp`）向共同历史的迁移。x64 Release 增量构建 `native_edit_history_tests` 与 `MikuMikuStudio` 零错误通过；SDK 头文件零变动；5 组完整定向回归（`--morph-curve-write-only` 4,001 含普通启动表情与全局曲线写入、`--bone-curve-write-only` 4,157、`--vmd-import-only` 851、`--model-vmd-only` 683、`--accessory-hud-only` 9,771，共 **19,463 项检查**）及 `NativeViewportHistoryChecks` / `NativeBoneRegistrationChecks` 全部子用例（含 `OrdinaryViewportHistory` / `OrdinaryBoneRegistration`）通过。I9 总收据（本地证据 `build/edit01-card-i9-20261207/verification.json`，未随本文发布）

### EDIT-01 · I8 普通启动模型物理资源、表情分类清除、表情工具与背景图片迁移（2026-12-07，通过）

已完成普通启动模型物理资源编辑（`NativeModelPhysicsPlan` / `CommitBoundModelPhysics` / `physics_model_dialog.cpp`，`HistoryKind::Scene`）、清除表情分类关键帧（`PlanMorphCategoryPurge` / `TryPurgeBoundMorphCategory`，`HistoryKind::ModelKeys`，含 `GuardOrdinaryTimelineChange` 与 `DiscardOrdinaryTimelineRedo`）、表情工具随机眨眼与嘴型帧偏移（`NativeMorphToolsPlan` + `command_file_menu.cpp`，`HistoryKind::ModelKeys`）及背景图片导入/移除/可见性开关/拖动（`NativePicturePlan` / `native_picture_gesture.cpp` / `frame_modes.cpp`，`HistoryKind::Scene`）向共同历史的迁移。x64 Release 增量构建 `native_edit_history_tests`、`sidebar_resize_tests` 与 `MikuMikuStudio` 零错误通过；SDK 头文件零变动；6 组 `native_edit_history_tests` 定向回归（`--model-physics-only` 1,319、`--model-physics-resources-only` 276、`--model-physics-preparation-only` 7,491、`--model-physics-ui-only` 6,410、`--morph-category-only` 1,756、`--morph-tools-only` 786，共 **18,038 项检查**）及 2 组隐藏真实 D3D 宿主回归（`sidebar_resize_tests --picture-history-only`、`--picture-gesture-only`）全部退出 0。I8 总收据（本地证据 `build/edit01-card-i8-20261207/verification.json`，未随本文发布）

### EDIT-01 · I7 普通启动地面碰撞、模型英文名、Toon 列表、贴图重载与中心偏移迁移（2026-12-07，通过）

已完成普通启动地面物理碰撞开关（`PlanFloor` / `ApplyBoundFloor` / `TryToggleBoundFloor`，`HistoryKind::Scene`）、模型英文名编辑器（`NativeModelNamesPlan` / `TryEditBoundModelNames`，`HistoryKind::Scene`）、模型 Toon 文件名编辑器 `261`（`NativeModelToonPlan` / `TryEditBoundModelToon`，`HistoryKind::Scene`）、贴图重载 `278`（`NativeTextureReloadPlan` / `TryReloadNativeTextures`，`HistoryKind::Scene`）及模型中心偏移 `243`（`CenterOffsetEdit` / `TryEditBoundCenterOffset`，`HistoryKind::ModelKeys`，含 `GuardOrdinaryTimelineChange` 与 `DiscardOrdinaryTimelineRedo`）向共同历史的迁移；并同步适配 `ToonReloadImportDeleteChain` 对 `553957b` 删除编辑模型后切回相机视图的预期断言。x64 Release 增量构建 `native_edit_history_tests` 与 `MikuMikuStudio` 零错误通过；SDK 头文件零变动；5 组定向回归（`--floor-only` 1,440、`--model-names-only` 9,808、`--model-toon-only` 11,321、`--texture-reload-only` 16,622、`--center-offset-only` 602）共 **39,793 项检查全部通过**。I7 总收据（本地证据 `build/edit01-card-i7-20261207/verification.json`，未随本文发布）

### EDIT-01 · I6 普通启动模型轮廓色、物理开关标记、相机倍增与背景音频迁移（2026-12-07，通过）

已完成普通启动模型轮廓线颜色 `286`（`NativeModelOutlineColorPlan` / `TryEditBoundModelOutlineColor`，`HistoryKind::Scene`）、物理开关关键帧标记（`TryApplyBoundPhysicsKeyToggle`，`HistoryKind::ModelKeys`）、相机关键帧倍增对话框 `242`（`NativeCameraMultiplyPlan` + `command_file_menu.cpp`，`HistoryKind::GlobalKeys`）及背景音频导入/选择/清除（`NativeAudioPlan` / `TryLoadBoundAudio` / `TryPickBoundAudio` / `TryClearBoundAudio`，`HistoryKind::Scene`）向共同历史的迁移，并在普通 `400/401` 回放中补齐 `HistoryKind::GlobalKeys` 的 `RefreshBoundGlobalReadout` 刷新与 `HistoryKind::Scene` 的 `RefreshBoundAudioUi` 刷新；同时在 `native_object_commands.cpp` 与 `ui_windowsize.cpp` 补齐无渲染器单测环境下的 `Renderer()` / `PanelDC()` 空指针保护。x64 Release 增量构建 `native_edit_history_tests` 与 `MikuMikuStudio` 零错误通过；SDK 头文件零变动；4 组定向回归（`--model-outline-color-only` 4,252 含真实 GPU 蒙皮、`--physics-toggle-only` 7,563、`--camera-multiply-only` 3,934、`--audio-history-only` 397）共 **16,146 项检查全部通过**。I6 总收据（本地证据 `build/edit01-card-i6-20261207/verification.json`，未随本文发布）

### EDIT-01 · I5 普通启动表情权重/复位、相机跟随与物理模式迁移（2026-12-07，通过）

已完成普通启动表情权重文本/滑块（`ApplyBoundMorphValue` / `TryCommitBoundMorphSlider` / `CommitBoundMorphNumber`，`HistoryKind::Model`）、表情全部复位 `230`（`PlanMorphReset` / `TryResetBoundMorphs`，`HistoryKind::Model`）、相机跟随开关（`TrySetBoundCameraFollow`，`HistoryKind::Global`）及物理播放模式 `265/269/270/272`（`BuildPhysicsMode` / `TrySetBoundPhysicsMode`，`HistoryKind::Scene`）向共同历史的迁移。x64 Release 增量构建 `native_edit_history_tests` 与 `MikuMikuStudio` 零错误通过；SDK 头文件零变动；5 组定向 CPU 回归（`--morph-text-only` 803、`--morph-slider-only` 14,811、`--morph-reset-only` 1,190、`--camera-follow-only` 11,464、`--physics-mode-only` 1,988）共 **30,256 项检查全部通过**。I5 总收据（本地证据 `build/edit01-card-i5-20261206/verification.json`，未随本文发布）

### EDIT-01 · I4 普通启动灯光、场景显示开关与投影阴影环境光迁移（2026-12-06，通过）

已完成普通启动灯光 6 轴数值与滑块（`455..466`，`HistoryKind::Environment`）、场景显示开关（坐标轴网格 `215/557`、地面投影阴影 `221`、透明地面阴影 `254`、黑背景 `282`/`B` 键，`HistoryKind::Scene`）及地面投影阴影环境光对话框文本/滑块（`HistoryKind::Scene`）向共同历史的迁移，并在普通 `400/401` 回放中为 `HistoryKind::Scene` 补齐 `RefreshBoundGlobalReadout` 菜单与控件刷新（模型/相机双模式均支持撤销重做）。x64 Release 增量构建 `native_edit_history_tests` 与 `MikuMikuStudio` 零错误通过；SDK 头文件零变动；6 组定向 CPU 回归（`--light-text-only` 627、`--light-slider-only` 4,680、`--grid-display-only` 567、`--projected-shadow-only` 585、`--black-background-only` 1,535、`--shadow-ambient-only` 1,119）共 **9,113 项检查全部通过**。I4 总收据（本地证据 `build/edit01-card-i4-20261206/verification.json`，未随本文发布）

### EDIT-01 · I3 普通启动相机编辑组、自阴影与附件数值迁移（2026-12-06，通过）

已完成普通启动相机旋转复位 `302`、相机 7 轴数值与双击轴复位（`537..543` 及读数框提交，含 `TryResetBoundPoseAxis` 相机模式 `Position` 分支接线）、相机 FOV 文本/滑块与透视/正交切换 `446`、自阴影模式 `562..564` 与范围文本/滑块 `560/561`、以及附件 8 项数值编辑 `478..485`（X/Y/Z/Rx/Ry/Rz/Si/Tr）向共同历史 `HistoryKind::Global` 的迁移（`native_history_commands.hpp`、`native_global_commands.cpp`、`native_pose_axis.cpp`、`ui_edit_commit.cpp`）。x64 Release 增量构建 `native_edit_history_tests` 与 `MikuMikuStudio` 零错误通过；SDK 头文件零变动；8 组定向 CPU 回归（`--camera-reset-only` 105、`--camera-numeric-only` 80、`--camera-axis-only` 546、`--camera-projection-only` 228、`--shadow-parameters-only` 343、`--shadow-slider-only` 1,243、`--accessory-text-only` 773、`--accessory-flags-only` 712）共 **4,030 项检查全部通过**。I3 总收据（本地证据 `build/edit01-card-i3-20261206/verification.json`，未随本文发布）

### EDIT-01 · I2 普通启动相机复位 451 与附件开关 476/477/486 迁移（2026-12-06，通过）

已完成普通启动相机整机复位 `451`（`TryResetCamera`，复用 `CameraPoseChange`、无父级 `Y=10/dist=-45` 与有父级 `Y=0/dist=0`、已复位 NoOp 不污染 Redo、激活相机时间轴轨道）与附件开关 `476/477/486`（`ApplyBoundAccessoryFlag` / `TryToggleBoundAccessoryFlag`，`visible`/`additiveBlend`/`shadowEnabled`）向共同历史 `HistoryKind::Global` 的迁移，并在普通 `400/401` 回放中对 `HistoryKind::Global` 补齐 `RefreshBoundGlobalReadout` 读数与复选框刷新。x64 Release 增量构建 `native_edit_history_tests` 与 `MikuMikuStudio` 零错误通过；SDK 头文件零变动；5 组定向 CPU 回归（`--accessory-flags-only` 712、`--camera-reset-only` 99、`--camera-numeric-only` 80、`--camera-axis-only` 538、`--accessory-text-only` 743）共 **2,172 项检查全部通过**。I2 总收据（本地证据 `build/edit01-card-i2-20261206/verification.json`，未随本文发布）

### EDIT-01 · I1C 负帧刚体切换回放与普通启动 495/497/498 迁移（2026-12-06，通过）

已完成普通启动 `495/497/498` 共同历史迁移（`HistoryKind::Model`、空选区/NoOp 保留 Redo、超预算提示、旧环槽代次不变）与负帧骨骼刚体模式切换回放（`seek_rigid_source.hpp`、`negative_frames.cpp`、`native_bone_evaluation.*`、`native_bone_registration.*`、`native_pose_scope.*`、`command_control_450.cpp`），并同步更新 `LegacyPoseResetOrdinaryRuntimeChecks` 及 H1B 两处旧环探针（改由 `LoadVpdFile` 驱动）。x64 Release 增量构建 `MikuMikuStudio`、`native_edit_history_tests`、`sidebar_resize_tests` 零错误通过；75 份 SDK 头文件零变动；9 组定向 CPU 回归共 **20,754 项检查全部通过**，4 组本机桌面宿主回归（`--legacy-pose-reset-only`、`--pose-command-only`、`--ordinary-plugin-undo-order-only` PMX/PMD、`--ordinary-legacy-undo-wrap-only` PMX/PMD）全部自然退出 `0`。I1C 总收据（本地证据 `build/edit01-card-i1c-20261205/verification.json`，未随本文发布） · 桌面回归收据（本地证据 `build/edit01-card-i1c-20261205/desktop-regressions/desktop-regressions.json`，未随本文发布）

### EDIT-01 · I1B 普通启动复位契约（2026-12-05，停卡）

普通宿主导入 VPD 会由 `LoadVpdFile` 写入模型旧环，可用于两组 H1B 交错与绕回夹具。另有独立回归 `LegacyPoseResetOrdinaryRuntimeChecks` 在停靠和浮动面板分别执行普通启动的 `495`，要求旧槽前进、共同深度为零，并直接从旧环撤销和重做。该要求与迁移后的共同模型节点互斥。窗口路由和姿态作用域有未构建的在途修改。负帧刚体切换、预算提示和独立 PMM 重开均待实测。I1B 停卡收据（本地证据 `build/edit01-card-i1b-20261205/verification.json`，未随本文发布）

### EDIT-01 · I1 普通骨骼复位与旧环回归（2026-12-05，设计核对停卡）

在 `4d47f79` 上，两项 H1B 回归均以普通启动、有效模型和已选骨运行。第 63 帧从空历史执行 `495 → Edit probe → 495`，H1B 要求共同撤销深度依次为 0、1、1。I1 要求每次有效复位新增一个 `HistoryKind::Model` 节点，对应深度为 1、2、3。旧环绕回用例还要求 30 次复位后槽号相同、代次变化、共同深度保持 1。继续迁移前须调整回归分工，由仍走旧环的操作验证真实交错与槽代次，另验普通复位的共同节点。[交错断言](../../tests/plugins/force_paste_host_checks.inc#L227) · [绕回断言](../../tests/plugins/force_paste_host_checks.inc#L428)

当前确认的普通入口包括骨骼姿态复位 `495`、粘贴／镜像粘贴 `497/498`、相机复位 `451` 和附件显示／加算混合／阴影 `476/477/486`。负帧骨骼取样需要切换物理模式或取得工作姿态时仍受求值来源门禁约束。I1 停在只读核对阶段，刚体开关、姿态与 `PhysicsResetPending` 的联合回放及 PMM 重开留待实测。I1 停卡收据（本地证据 `build/edit01-card-i1-20261205/verification.json`，未随本文发布）

### EDIT-02 · 普通启动 mms.edit 1.0 正式放行（2026-12-05）

完整配置 x64 Release 宿主在普通启动时挂接 `AttachEditHost`，向原生插件开放唯一的 `mms.edit` 1.0。插件可将跨模型的骨骼、表情非负帧区间与插件状态暂存为一笔事务。无权限调用、陈旧修订、非法行和预算不足均整批拒绝，原有 Redo 仍可重放。普通窗口按钮与命令 `400/401` 按节点来源分派，与旧环命令 `495` 交错时校验槽号与代次。独立进程重开 PMM 后，两个模型的键和插件状态均已核对。双后端混合事务及独立重开（本地证据 `build/edit02-prod-h1b-20261205/ordinary/run-03/receipt.json`，未随本文发布） · 旧环交错与绕回（本地证据 `build/edit02-prod-h1b-20261205/legacy-wrap-01/report.json`，未随本文发布）

H1U 在非输入桌面通过模型面板载入 `panels.pmx`，导入 `assignment.emm`，核对轮廓粗细 1.00 与自阴影模式 1。两个后端都加载了固定宿主和 DXFX12。1920×1080 静帧的青色表面／品红轮廓像素分别为 DX9 的 129,703／98,814 和原生 DX12 的 129,629／99,600。绘制日志均记录了 `ShadowedPanel` 与 `Contour`。系统进程句柄确认 PID 8180、17112 均自然退出 0。DX9 实拍（本地证据 `build/edit02-prod-h1u-20261205/render/dx9/receipt.json`，未随本文发布） · 原生 DX12 实拍（本地证据 `build/edit02-prod-h1u-20261205/render/dx12/receipt.json`，未随本文发布）

放行还采用 H1P／H1Q 的 PMX／PMD 编辑历史、H1S 的双格式全局登记、H1T 的双格式相机插值与普通／绑定布局。H1B 的 55 个通过进程覆盖来源分派、旧环绕回和普通启动混合事务，并有 7 个下游插件的构建与契约记录。总收据列出各轮测试二进制指纹与原始日志。H1T 的 DX9 缺轮廓静帧作为历史失败样本保留。H1U 总收据（本地证据 `build/edit02-prod-h1u-20261205/verification.json`，未随本文发布） · H1T 停卡现场（本地证据 `build/edit02-prod-h1t-20261205/verification.json`，未随本文发布）

### EDIT-02 · H1C 帧行撤销复核（2026-12-05，暂缓放行）

H1B 的 PMX 帧行失败已定位到夹具。夹具只有槽 0 装有模型，却在第 23 帧选择了空槽 1。插件菜单在分派 Undo 之前刷新，宿主按已有的模型移除规则返回相机模式，重采了相机和灯光的 9 个姿态分量。Undo 实际返回 0，曲线、键池、插件值、帧号和历史深度均正确。F1-R3 与 H1B 在同一非输入桌面机制下生成了逐字节一致的差异记录。分段诊断（本地证据 `build/edit02-prod-h1c-20261205/diagnosis/diagnostics.json`，未随本文发布） · 旧宿主对照（本地证据 `build/edit02-prod-h1c-20261205/attribution.json`，未随本文发布）

夹具现导入真实第二模型，等待对象列表刷新后开始计数。PMX 的相机／灯光、插入／删除、有无碰撞、两种历史记录模式共 16 种组合均通过原精确断言。每次 Undo 后仍选中槽 1、第 23 帧。该模型已在后续用例前移除。首次修正尝试在导入后立即重置历史，因对象列表刷新待处理而退出 1；最终测试在正常刷新后通过此步骤。两轮夹具运行（本地证据 `build/edit02-prod-h1c-20261205/decision.json`，未随本文发布）

**独立阻塞在命令 `423` 的全局删键测试。** 同一 PMX 进程随后验证了 Undo／Redo 深度 `2／0`、插件值、帧号、姿态及脏状态，再检查 `NextLabel(false)` 时退出 1（PID 3484，系统进程句柄）。断言期望 `Delete global keys`，该生产路径登记 `Delete selected camera and accessory keys`。两处字面值在 H1B 之前已不同。PMD 整套、全局登记、相机插值、两种布局及 DXFX12 双后端渲染均留待续卡。H1C 宿主已独立链接；75 份 SDK 头及冻结的 27 份消费头与 H1B 逐文件一致。总收据（本地证据 `build/edit02-prod-h1c-20261205/verification.json`，未随本文发布） · 失败日志（本地证据 `build/edit02-prod-h1c-20261205/sidebar/edit-history-formal-02/fixtures/pmx/result.log`，未随本文发布）

### EDIT-02 · H1B 普通启动事务（2026-12-05，停卡）

**H1B 未放行。** PMX 的 `--edit-history-only` 在显式历史绑定下复现了帧行撤销正例失败。夹具先编辑相机／灯光帧行，撤销随后加入的插件节点，再切到模型槽 1、第 23 帧，第二次从插件菜单调用 Undo。原有联合断言比较稀疏自由曲线、相机和灯光键池字节、插件值、当前帧与姿态；日志未区分哪一项有差异。系统句柄记录 PID 35248 自然退出 1。全局登记、相机插值、普通／绑定布局、PMD 同例与新增下游 DXFX12 双后端渲染复核均留待续卡。总收据（本地证据 `build/edit02-prod-h1b-20261205/verification.json`，未随本文发布） · 停卡收据（本地证据 `build/edit02-prod-h1b-20261205/sidebar-extra/stop.json`，未随本文发布） · 失败日志（本地证据 `build/edit02-prod-h1b-20261205/sidebar-extra/edit-history-isolated/fixtures/pmx/result.log`，未随本文发布）

完整配置宿主在普通启动时挂接 `mms.edit`。宿主记录每个共同节点的来源。窗口按钮与命令 `400/401` 查询同一条可撤销或重做记录。插件事务同时保存各现存模型的旧环槽号、槽代次及负帧游标，事务显示名称可由插件自定。

公共 `mms.edit` 使用唯一 1.0 表，x64 大小为 112 字节。新增的 `stageMotionBatch` 在一次暂存中接收多模型骨骼与表情的非负区间，可与 serializer 参与者合并为一次提交。此前四个暂存入口继续遵守各自的区间与单候选规则。75 份 SDK 头中仅 `edit.h` 有变化，卡 7 的 27 个消费头逐文件一致。[编辑表契约](../../sdk/mms/edit.md) · SDK 逐文件核验（本地证据 `build/edit02-prod-h1b-20261205/sdk-after.json`，未随本文发布）

**旧环与普通窗口。** PMX、PMD 各自走过 `495 → Edit probe → 495`、跨模型切换及 30 槽绕回。按钮与 `400/401` 逐步对齐；较新的旧环操作先撤销，槽号绕回后仍校验代次。原版命令 `495` 的两条既有回归也分别通过。节点来源清单（本地证据 `build/edit02-prod-h1b-20261205/node-origins.json`，未随本文发布） · 交错验证（本地证据 `build/edit02-prod-h1b-20261205/plugin-order-01/report.json`，未随本文发布） · 旧环绕回（本地证据 `build/edit02-prod-h1b-20261205/legacy-wrap-01/report.json`，未随本文发布）

**双后端普通启动。** 免清单插件在 DX9 和原生 DX12 各提交一笔事务，包含两个模型的骨骼、表情及插件状态。第 12 帧在独立进程重开后，A 的位移／权重为 `2／0.2`，B 为 `7／0.7`，插件状态为 `37`。未经授权的回调、工作线程、陈旧修订或来源、末行非法、参与者准备失败及两阶段超预算均被拒绝。含 Redo 的拒绝用例保留了可重放的原节点。7 个正式宿主均在非输入桌面自然退出 0。首轮动态运行库探针加载失败，未取得该准备进程的退出码；第二轮控件尚未建立，宿主自然退出 0。双后端操作与系统句柄（本地证据 `build/edit02-prod-h1b-20261205/ordinary/run-03/receipt.json`，未随本文发布） · 准备记录（本地证据 `build/edit02-prod-h1b-20261205/ordinary/attempts.json`，未随本文发布）

**兼容回归。** 卡 D 的 19 步正例、8 类拒绝及 5 项最终核验失效均通过。独立重开后按稳定身份比对了 672 字节键载荷与 112 字节未登记父关系。B3 双模型 19 拍、卡 E 26 拍、卡 F 61 拍、两项预算提示、单／多骨专项及新链接的原生历史 66 项均通过。卡 D（本地证据 `build/edit02-prod-h1b-20261205/compat-D-assets/verification.json`，未随本文发布） · 日常编辑与原生历史（本地证据 `build/edit02-prod-h1b-20261205/compat/editing-regressions.json`，未随本文发布）

### EDIT-02 · H1 普通窗口撤销路由停卡（2026-12-05）

H1 停卡时，普通启动的公共 `mms.edit` 1.0 仍关闭。当时确认了与旧模型环的冲突。独立插件自定的事务名会原样成为共同历史标签。仓内探针使用 `Edit probe`，普通窗口 `400/401` 的 39 个宿主标签均不匹配。仅含插件状态的节点能使撤销按钮启用，窗口却会跳过该节点。以正帧、已选模型、无可回放的负帧历史为例，先执行旧环命令 `495`，再提交插件事务，点击撤销会进入旧模型环，可能先撤销较早的 `495`。本次依据为源码分派核对，DX9、DX12 及独立 PMM 重开均未启动。停卡收据（本地证据 `build/edit02-prod-h1-20261205/verification.json`，未随本文发布） · 标签逐项核对（本地证据 `build/edit02-prod-h1-20261205/label-check.json`，未随本文发布） · 源码摘录（本地证据 `build/edit02-prod-h1-20261205/source-route.log`，未随本文发布）

恢复 H1 的前置工作是由宿主在共同历史节点内记录来源，并让按钮和 `400/401` 共用兼顾旧环槽代次与撤销方向的判断。需覆盖插件事务在 `495` 之前、之后及 30 槽绕回的顺序。跨骨骼与表情的一次暂存还要遵守单次准备、预算和发布边界；当前 104 字节公开表只允许一个原生批。F1-R3 的十组日常放行记录与本卡各自保留。[旧环回归](../../tests/plugins/force_paste_host_checks.inc) · [现行表](../../sdk/mms/include/mms/edit.h)

### 负帧与正负跨零共同历史

2026-11-18 后续：五类正帧全局轨道的原子移动参与者及精确预算准备已加入，实际旧插件与移动的两级撤销重做通过；模型三类轨道和统一鼠标/跨零协调尚未接通。详见上述时间轴记录。

2026-11-18 后续：显示/IK 正帧移动参与者已补齐，保留父级绑定和后续选区，并验证草稿、预算及失效拒绝；2,105 项专项和30项真实免JSON加载器用例通过。骨骼/表情移动、模型聚合、统一鼠标与跨零仍待完成，普通启动共同历史未开启。证据：`build/legacy-memory-contract/display-timeline-move-20261118/summary.json`。

2026-11-18 后续：骨骼移动及私有作者曲线映射已加入，隐藏作者点、完整Euler圈数、原生物理/缩放字节和播放缓存得到保留；1,209项专项及31项实际插件加载器用例通过。表情移动、模型聚合和统一手势仍待完成，普通共同历史未开启。证据：`build/legacy-memory-contract/bone-timeline-move-20261118/summary.json`。

2026-11-18 后续：表情正帧移动和私有作者层重定时已加入，保留隐藏点、双精度控制值与未登记权重，支持预算准备及精确撤销重做；888项专项和32项实际插件加载器用例通过。模型元数据聚合、统一鼠标/混选/跨零仍待完成，普通共同历史未开启。证据：`build/legacy-memory-contract/morph-timeline-move-20261118/summary.json`。

2026-11-18 后续：模型骨骼/表情/显示移动已聚合为一次共同历史事务，元数据、父级窗口和预算统一准备，撤销保留独立选区；3,882项专项和33项实际插件用例通过。统一鼠标、正负混选、跨零及最终姿态仍未接通，普通共同历史未开启。证据：`build/legacy-memory-contract/model-timeline-move-20261118/summary.json`。

2026-11-18 后续：正负帧同区移动已共用一笔事务，负播放头协调目标零点并保留当前插件草稿；6,696项专项及34项真实免JSON插件用例通过。跨零、统一鼠标和新事务PMM闭环仍未完成，普通共同历史未开启。证据：`build/legacy-memory-contract/signed-timeline-move-20261118/summary.json`。

2026-11-18 后续：移动准备中新父级的身份代次、骨骼表/数量及共享资源预算已加入，10,564项专项、34项实际DLL及纯负拖动回归通过。鼠标统一接入、跨零与新事务PMM闭环仍待完成。证据：`build/legacy-memory-contract/signed-timeline-move-parents-20261118/summary.json`。

2026-11-18 后续：原生时间轴只读按下快照已接入纯负帧共同拖动，捕获未选中家族、作者层、草稿及关联对象；源变更使手势失效，3425项专项与34项实际DLL矩阵通过。正帧/混选鼠标和跨零仍未接入。证据：`build/legacy-memory-contract/timeline-move-source-20261118/summary.json`。

2026-11-18 后续：正帧、负帧及混选鼠标现已接入同一事务，私有预览和命中图不改键池；实际手势凭证控制最终发布，取消不回落旧栈。35061项专项及35项实际DLL矩阵通过。跨零、普通启动共同历史和新事务PMM闭环仍未完成。证据：`build/legacy-memory-contract/signed-timeline-gesture-20261118/summary.json`。


纯负绑定删除、粘贴与姿态恢复已实现。最新负帧共同历史专项 3,258 项、基础负帧 407 项通过，包含本页保活对象修复；当前验收（本地证据，未随本文发布）。早期历史模式独立 128 项及原基线仍保留于 `本地验收记录（未随本文发布）`。通过纯负回归不代表跨零完成。

HIS-01 绑定删除、生产420作者复制及负作者结构证据保留。普通负帧跳帧与共同历史现在共用采样器，保留旧v1舍入与插值；相机复用正帧宿主算法。实际回放/跳帧逐字节一致及纯采样专项2785项、相邻198247项通过（本地证据，未随本文发布），full/original构建通过。新作者尚未生产发布；零帧作者/物理视图、保存读取、真实编辑及421/422（本地证据，未随本文发布）继续，HIS03预算、可见/设备验收与整项目标保持开放。

HIS-02 部分实现。普通启动和测试绑定均使用私有预览，纯正帧、纯负帧和混选可按同一偏移提交。原生相机、灯光、自阴影和重力可混选双向跨零，各自的零帧锚点固定。附件、模型轨道、自由曲线和旧式负键的跨零转换、前台交互及 HIS-03 的全局生命周期预算继续验收。[普通宿主实现及回归](#普通时间轴拖动和帧行)

验收要求：有符号播放头；正负候选同笔准备/发布/撤销；从目标正帧候选取零帧基准；保留作者及选区；OOM/陈旧身份零部分写入；手势取消和释放无悬空。

依赖：ABI-00、ABI-01。任务标识：ABI-02。


### 负键生命周期与普通求值核对（HIS-03）

附件的两项风险已实际复现并修复。共同历史回归 3,258 项、基础负帧回归 407 项通过，full/original 核心库均构建通过；原始配置不生成该专项测试目标，未宣称其运行通过。证据见负键生命周期验收（本地证据，未随本文发布）。下表区分已验证范围与剩余工作：

| 范围 | 源码证据 | 必须补齐的验收 |
| --- | --- | --- |
| 删除对象后继续编辑 | 真实共同历史删除附件 A 后，登记相机/B负键的反例已由失败转通过；新增模型 A 删除后编辑相机/B模型的回归也已通过。候选允许未变缺席键保留，禁止改写缺席键；准备后成员状态改变仍拒绝。两种历史模式下撤销、重做、分支及旧负键恢复均通过。 | 模型原分配、平移/旋转/缩放与负键恢复已验证；稳定身份和全局预算属于下列独立未完成项。 |
| 附件槽位复用 | `EvaluateGlobalsImpl` 收集同kind关键帧时补查Current。不同地址A/B同槽、同帧及异帧反例转通过；旧键保留，切回A恢复其专属数据，相机和离槽对象不受影响。 | 同地址分配复用的稳定ID/代次，以及共同历史下同槽新导入仍待验证；当前证据为未绑定求值及另一组真实共同历史缺席对象回归。 |
| 预算和身份 | 单条共同历史候选已有保留/临时预算；私有历史仍最多30份整向量副本，对象资源计数未发现全局负键state计费接点。负键目前按对象/表地址识别。 | 活体、剪贴板、历史和候选全生命周期计费，删除回收与稳定ID/代次闭合；大工程及预算拒绝无半笔结果。 |
| 普通seek | 模型先求零帧再应用负帧；全局ReloadModels暂改播放头到0递归后恢复，再应用负帧。 | 普通seek与独立求值、跨零往返及异常中断后的状态一致。现有纯负局部套件不能替代全部对象覆盖。 |

定位：[共同删除协调器](../../src/plugins/native_signed_key_delete.inc)、[负键存储与求值](../../src/animation/negative_frames.cpp)、[对象历史保活](../../src/plugins/scene_object_history.cpp)、[资源计数](../../src/plugins/scene_resource_budget.cpp)、[模型seek](../../src/model/model_frame_seek.cpp)、[全局seek](../../src/app/timeline_advance.cpp)。方向目标准备方案（本地证据，未随本文发布）为历史设计；当前绑定删除已整合共享额度、保活记账去重、联合源守卫及固定发布顺序。该计数不等于HIS-03活体/剪贴板/历史全生命周期总预算，跨零paste与额外命令/视觉验收继续开放。

### 普通时间轴拖动和帧行

普通初始化的时间轴使用宿主共同历史。按下时保留两侧源数据和选择，移动时仅更新预览及命中位置，松开时用最后的指针位置提交一条记录。取消或捕获丢失会还原预览。相机和模型的真实 Win32 窗口夹具各使用 PMX 与 PMD，验证正负混选、同区移动、与先前删除共用撤销和重做，以及保存重开。相机拖动（本地证据 `build/ordinary-timeline-history-20261120/ordinary-window-drag-final/report.json`，未随本文发布） · 模型拖动（本地证据 `build/ordinary-timeline-history-20261120/ordinary-window-model-drag-final-v3/report.json`，未随本文发布）

命令 255–258 将非负帧位置的骨骼、表情、相机和灯光帧行插删接入同一历史。空操作、失败和负播放头下发起的帧行操作保留原有工程状态。骨骼帧行只把根记录和已有正帧记录纳入候选，首次准备与发布检查新增槽占用。默认 64 MiB 预算下，六笔连续帧行编辑在 PMX 中保留 8,538 字节，在 PMD 中保留 7,782 字节。两种格式均验证逐条撤销、重做、关键帧数据及 PMM 重开。模型帧行（本地证据 `build/ordinary-timeline-history-20261120/ordinary-window-model-frame-lines-final/report.json`，未随本文发布） · 相机与灯光帧行（本地证据 `build/ordinary-timeline-history-20261120/ordinary-window-global-frame-lines-final/report.json`，未随本文发布） · 相机帧行数据检查（本地证据 `build/ordinary-timeline-history-20261120/camera-frame-line-payload.log`，未随本文发布）

相机和灯光的帧行撤销与重做已支持负播放头。候选保存负轨代次，并用撤销前后各自的零帧姿态独立采样。有已登记负键时，使用原生零帧作为负段端点。没有负键时，使用包含自由曲线的有效零帧。零帧删除把原第一帧并入零帧，重新取样只更新仍与登记数据一致的姿态。负键数据和未登记的手工姿态均保留。普通窗口以 PMX 和 PMD 实测真实当前帧控件、四条命令、逐笔撤销重做及 PMM 重开。[实现](../../src/plugins/native_frame_lines.cpp) · 旧核心复现（本地证据 `build/negative-playhead-frame-lines-20261120/baseline-probe-v2.log`，未随本文发布） · 普通窗口验收（本地证据 `build/negative-playhead-frame-lines-20261120/verified-global-frame-lines/report.json`，未随本文发布） · 定向 CTest（本地证据 `build/negative-playhead-frame-lines-20261120/ctest.log`，未随本文发布） · 旧参考头免清单回归（本地证据 `build/legacy-scene-dispatch-ro689h5h/summary.json`，未随本文发布） · 原生 DX12 的旧版附件 1.31（本地证据 `build/negative-playhead-frame-lines-20261120/verified-release-1.31/accessory-tail-flo_ygq3/verification.json`，未随本文发布）

模型骨骼和表情帧行的负播放头回放复用同一份普通宿主历史。骨骼独立取样变更两侧的零帧平移、四元数和缩放，再取样登记负轨。表情以各自的有效零帧权重取样。候选校验负轨代次，发布时把键池、缩放作者状态和派生姿态一并提交。已在实际 PMX／PMD 窗口验证 255–258、帧 1 并入零帧、保留手工姿态和登记负键，以及 PMM 重开后的负帧采样。需要刚体模式切换或 IK 预备的样本继续由既有独立求值门禁拒绝。四条相机与灯光负帧回放也通过复测。模型窗口（本地证据 `build/model-negative-playhead-frame-lines-20261120/verified-model-frame-lines/report.json`，未随本文发布） · 全局窗口（本地证据 `build/model-negative-playhead-frame-lines-20261120/verified-global-frame-lines/report.json`，未随本文发布） · 旧核心复现（本地证据 `build/model-negative-playhead-frame-lines-20261120/baseline-probe.log`，未随本文发布）

骨骼求值专项的 299 个断言及 14 项定向 CTest 通过。完整历史套件在 Bullet 模式 0 切到 3 的单次模拟步计数断言失败，旧构建单独运行同一模式也出现同样失败。旧参考头 DLL 的四项免清单检查及标准 Release 的 DX9、原生 DX12 回归通过。骨骼求值专项（本地证据 `build/model-negative-playhead-frame-lines-20261120/bone-evaluation.log`，未随本文发布） · CTest 结果（本地证据 `build/model-negative-playhead-frame-lines-20261120/ctest-fixture-temp.log`，未随本文发布） · Bullet 旧版对照（本地证据 `build/model-negative-playhead-frame-lines-20261120/physics-mode-baseline.log`，未随本文发布） · Bullet 本轮对照（本地证据 `build/model-negative-playhead-frame-lines-20261120/physics-mode-current.log`，未随本文发布） · 旧参考头派发（本地证据 `build/legacy-scene-dispatch-taysnfch/summary.json`，未随本文发布） · Release 附件 1.31（本地证据 `build/model-negative-playhead-frame-lines-20261120/verified-release-1.31/accessory-tail-ydsx_ua9/verification.json`，未随本文发布）

初版普通时间轴构建通过 13 项定向 CTest 和 4 项按 `mmd_plugin.h` 编译的旧插件免清单派发回归。最终标准 Release 通过 PMX／PMD 的 DX9 与原生 DX12 各 16 步，以及旧版附件 1.31 插件的原生 DX12 23 步。定向 CTest（本地证据 `build/ordinary-timeline-history-20261120/ctest-final.log`，未随本文发布） · 旧参考头 DLL 派发（本地证据 `build/legacy-scene-dispatch-18hyy_99/summary.json`，未随本文发布） · DX9 PMX（本地证据 `build/ordinary-timeline-history-20261120/verified-release-dx9/ordinary-morph-pmx-vq0lsdk9/verification.json`，未随本文发布） · DX9 PMD（本地证据 `build/ordinary-timeline-history-20261120/verified-release-dx9/ordinary-morph-pmd-axjqhe2v/verification.json`，未随本文发布） · DX12 PMX（本地证据 `build/ordinary-timeline-history-20261120/verified-release-dx12/ordinary-morph-pmx-ky258q32/verification.json`，未随本文发布） · DX12 PMD（本地证据 `build/ordinary-timeline-history-20261120/verified-release-dx12/ordinary-morph-pmd-tabx1tf2/verification.json`，未随本文发布） · 附件 1.31（本地证据 `build/ordinary-timeline-history-20261120/verified-release-1.31/accessory-tail-rg1ea1em/verification.json`，未随本文发布）

### 骨骼多选数值输入与登记

多选骨骼后，面板位置、旋转和缩放输入以及「骨骼数值输入」对话框可编辑整批选中骨骼。对话框只应用实际改过的字段，位置按各骨骼的动画位移换算（原版口径，不含父骨骼绑定偏移）。双击面板数值框或使用对应轴按钮可复位，位置的本地位移与欧拉角回到零，缩放回到 1。编辑框内按回车会提交有效输入并登记所选骨骼的当前帧，双击复位后也可以直接按回车登记。位置与旋转各自遵守模型骨骼的可编辑标志。编辑期间切换旋转表示或缩放坐标系，会丢弃对应的旧输入。

普通宿主用真实 PMX 覆盖失焦提交、双击复位、对话框、无主选时的多选、过期输入丢弃、逐批撤销重做及 PMM 保存重开。DX9 和原生 DX12 的启动流程复测了输入后及双击复位后的回车登记。2026-11-22 验收时，普通启动使用本体撤销环，内部绑定的姿态编辑复用共同历史。 验收记录（本地证据 `build/bone-batch-controls-20261122/verification.json`，未随本文发布）

#### 2026-12-03 · 多选数值与轴复位接入普通共同历史

普通启动下，一次多选面板数值提交、数值对话框确认或双击轴复位各占一个 `Edit selected bones` 节点。无效输入、无变化输入保留原有历史。数值提交属于显式编辑，关闭“记录调整”时仍可撤销。节点核对场景、模型及旧撤销环的槽代次。较新的旧环骨骼登记先撤销，游标回到捕获的槽位后，才可撤销较早的批量姿态。切换模型时，撤销和重做按钮按当前模型可回放的节点刷新。卡 E 验收时单选沿用原路径，后续迁移见卡 F3 验收（本地证据 `build/bone-single-card-f-20261203/final-02/verification.json`，未随本文发布）。公共 `mms.edit` 沿用原开放策略。[批量编辑入口](../../src/plugins/native_pose_axis.cpp) · [共同历史准备与回放](../../src/plugins/native_pose_scope.cpp) · [普通历史命令及槽位校验](../../src/plugins/native_history_commands.cpp)

| 实测 | 结果 |
|---|---|
| 两个真实 PMX 的普通产品窗口 | 26 拍逐项读取按钮和原生轨道，覆盖拒绝无效输入、A 双骨失焦提交、对话框只改 Y、双击 X 复位、登记、B 单骨编辑及交错撤销重做。独立进程重开后，第 11 帧 A 两根骨的位置均为 (4, 3, 0)，B 单骨为 (9, 0, 0)，打开时两按钮均禁用。逐拍收据（本地证据 `build/bone-batch-card-e-20261203/edit-final/receipt.json`，未随本文发布） |
| 普通三骨 PMX 的原有数值回归 | 位置、旋转、缩放、无主选、过期输入、回车登记及 PMM 重开通过。读到失焦后的 Undo／Redo 深度为 1／0，撤销后为 0／1，重做再双击后为 2／0。这三个观测中旧环均为槽 0、代次 0。共同节点与旧槽原始观测（本地证据 `build/bone-batch-card-e-20261203/numeric-final/console.log`，未随本文发布） |
| 超出历史内存预算 | 仅在显式隔离测试桌面把实际共同历史预算收紧至 256 字节。本次普通批量操作需要 739 字节，位置 X=7 生效，无可撤销节点，原有登记键保留。客户区显示“Bone edit can't be undone (undo budget exceeded)”，提示消退后再次读回编辑值和按钮。正式设置的最低预算仍为 16 MiB。预算及窗口读数（本地证据 `build/bone-batch-card-e-20261203/budget-final/receipt.json`，未随本文发布） · 提示原图（本地证据 `build/bone-batch-card-e-20261203/budget-final/budget-status.png`，未随本文发布） |
| 既有历史及按钮 | B3 双模型 19 拍、原生历史命令 66 项，以及 PMX／PMD 各 30 槽绕回、代次和分支检查通过。B3 轨道与按钮（本地证据 `build/bone-batch-card-e-20261203/b3-final/result/receipt.json`，未随本文发布） · 原生命令（本地证据 `build/bone-batch-card-e-20261203/regression-native-history-final/receipt.json`，未随本文发布） · PMX（本地证据 `build/bone-batch-card-e-20261203/regression-pmx-final/receipt.json`，未随本文发布） · PMD（本地证据 `build/bone-batch-card-e-20261203/regression-pmd-final/receipt.json`，未随本文发布） |

首次独立重开观测在 File/Open 后又向帧框提交了已恢复的第 11 帧，随后读到 Undo 启用。用同一份 PMM 逐步重放，卡 D 与卡 E 都在 Open 和切到 A 时双禁用，重复提交第 11 帧后均可撤销。该操作触发既有的逐帧骨骼快照。正式重开用例在保存帧原位读数，保留双禁用断言。首次预算驱动已读到提示、宿主退出 0，驱动返回原桌面时发生 Win32 170；最终轮使用纯 GDI 取图，正常返回。首次重开（本地证据 `build/bone-batch-card-e-20261203/edit-01/receipt.json`，未随本文发布） · 卡 D 对照（本地证据 `build/bone-batch-card-e-20261203/open-old-01/receipt.json`，未随本文发布） · 卡 E 对照（本地证据 `build/bone-batch-card-e-20261203/open-new-01/receipt.json`，未随本文发布） · 首次预算记录（本地证据 `build/bone-batch-card-e-20261203/budget-01/receipt.json`，未随本文发布）

完整配置 x64 Release 验收宿主 SHA-256 为 `d937c755ab487e7927ba89559ade3fc03151d8801eb46f90c53fc358f64cad58`。8 个正式产品与回归进程均在非输入桌面自然退出，系统进程句柄退出码均为 0。SDK 75 份头文件逐文件一致，冻结的 27 个头文件、15 个服务指纹为 `9f2ef8d221e3fb76066046f1d4256b0eaa45088d58b5203ace4d2c0b94ccc7fe`。标准 CMake 构建（本地证据 `build/bone-batch-card-e-20261203/compile-final.json`，未随本文发布） · 总收据与逐进程退出码（本地证据 `build/bone-batch-card-e-20261203/verification.json`，未随本文发布） · SDK 文件哈希（本地证据 `build/bone-batch-card-e-20261203/sdk-after.json`，未随本文发布）

### 普通灯光跨零拖动

普通相机模式的原生灯光单族选择通过共同事务跨零。按下时冻结两侧记录和选区，沿同轨选中键计算统一偏移，并按相邻未选键限定范围。恰落在零帧的偏移会朝起点让开，零帧根保持固定。移动中的目标仅用来绘制预览，松开时两份键池一起提交。六个原生灯光数值原样迁移，转入负轨的记录使用原生插值，在重开 PMM 后可反向移回正轨。未选键和零帧数据保留。已登记的自由曲线、零帧入边、映射范围外的原生保留字段，以及没有原生插值记录的已选负键，继续走各自的同区移动路径，跨零转换仍待实现。[正轨候选](../../src/plugins/native_global_key_delete.cpp) · [负轨与偏移](../../src/animation/negative_bound_drag.inc)

普通启动的 PMX 和 PMD 隐藏 Win32 窗口通过双向拖动、落零避让、两侧固定键夹持、纯负视区绘制及命中、取消和失去捕获。每次松开只生成一条共同历史，保留选区，正负两侧分别通过 PMM 保存重开。窗口验收（本地证据 `build/light-cross-zero-20261120/verified-light-v2/report.json`，未随本文发布） · 14 项定向 CTest（本地证据 `build/light-cross-zero-20261120/ctest.log`，未随本文发布） · 4 项旧参考头 DLL 回归（本地证据 `build/legacy-scene-dispatch-ahybtoko/summary.json`，未随本文发布） · 同区相机拖动（本地证据 `build/light-cross-zero-20261120/verified-camera-drag/report.json`，未随本文发布） · 同区模型拖动（本地证据 `build/light-cross-zero-20261120/verified-model-drag/report.json`，未随本文发布） · 原生 DX12 附件回归（本地证据 `build/light-cross-zero-20261120/verified-release-1.31/accessory-tail-t18x0rc2/verification.json`，未随本文发布）

### 普通环境轨混选跨零拖动

原生灯光、自阴影和重力混选后使用一个按下快照和一条历史记录。各轨的未选邻键共同约束偏移。落在任一轨零帧的偏移会朝起点避开，包括连续多个零帧冲突。正轨和负轨分别准备，跨零前验证新邻接的原生插值与重力整数差值，再一次发布。重力噪声以整数可精确表示的值迁移，保留启用位。自阴影保留模式及原生距离。转入负侧的三类键保留原生取样语义。[正轨候选](../../src/plugins/native_global_key_delete.cpp) · [负轨候选](../../src/animation/negative_frames.cpp)

PMX 和 PMD 普通窗口实测三轨同时双向跨零、纯负视区三条命中表、取消和失去捕获、每次松手的一笔撤销重做，以及正负两侧的 PMM 保存重开。夹具覆盖重力噪声 16777217 和自阴影距离 1.125。原生灯光单轨及相机、模型的同区拖动继续通过。含自由曲线的参与轨、已选旧式负键，以及与其他家族同时选择的跨零转换继续跟踪。混选验收（本地证据 `build/environment-cross-zero-20261120/verified-environment-native-range/report.json`，未随本文发布） · 灯光单轨（本地证据 `build/environment-cross-zero-20261120/verified-light-final/report.json`，未随本文发布） · 相机同区（本地证据 `build/environment-cross-zero-20261120/verified-camera-drag-final/report.json`，未随本文发布） · 模型同区（本地证据 `build/environment-cross-zero-20261120/verified-model-drag-final/report.json`，未随本文发布） · 定向 CTest（本地证据 `build/environment-cross-zero-20261120/ctest-final.log`，未随本文发布）

按旧参考头编译的 DLL 通过四项免清单派发检查。最终 Release 的 DX9 和原生 DX12 均通过 PMX、PMD 的 16 步原生插件回归。首次并行验证遇到 DX9 窗口消息超时，顺序复测通过。旧 DLL 派发（本地证据 `build/legacy-scene-dispatch-a825gn8l/summary.json`，未随本文发布） · DX9 PMX（本地证据 `build/environment-cross-zero-20261120/verified-release-dx9-serial/ordinary-morph-pmx-yab6ws2i/verification.json`，未随本文发布） · DX9 PMD（本地证据 `build/environment-cross-zero-20261120/verified-release-dx9-serial/ordinary-morph-pmd-mkxr0lki/verification.json`，未随本文发布） · DX12 PMX（本地证据 `build/environment-cross-zero-20261120/verified-release-dx12/ordinary-morph-pmx-gd20l1af/verification.json`，未随本文发布） · DX12 PMD（本地证据 `build/environment-cross-zero-20261120/verified-release-dx12/ordinary-morph-pmd-lxly9bgl/verification.json`，未随本文发布）

附件 ABI 1.31 的原生 DX12 单独复测通过 23 步，覆盖普通撤销重做、另存为及 PMM 重开。首次运行在第 22 步之后的另存为遇到文件读取失败。首次报告（本地证据 `build/environment-cross-zero-20261120/verified-release-1.31/accessory-tail-piifyr8q/verification.json`，未随本文发布） · 复测报告（本地证据 `build/environment-cross-zero-20261120/verified-release-1.31-serial/accessory-tail-qr9ehsku/verification.json`，未随本文发布）

### 普通相机与环境轨混选跨零拖动

相机和环境轨共用位置约束、私有预览和提交。计划保留相机的 24 个原生插值字节、固定零帧、原生单位值和目标父模型及骨骼。两侧候选准备后才交换存储，负侧的父模型与正侧记录共用历史保活记账。PMX 和 PMD 普通窗口验收了两类固定邻键、取消、每次松手的一笔撤销重做、两个不同的父骨骼、负区间小数帧采样及两侧 PMM 重开。含自由曲线及已选旧式负键仍支持原有同区拖动。[正帧实现](../../src/plugins/native_global_key_delete.cpp) · [负帧实现](../../src/animation/negative_frames.cpp) · 窗口验收（本地证据 `build/camera-cross-zero-accessory-remove-20261120/verified-camera-cross-zero-v3/report.json`，未随本文发布）

同一核心通过灯光、自阴影和重力的混选回归，以及按旧参考头编译的 DLL 的四项免清单派发检查。环境轨回归（本地证据 `build/camera-cross-zero-accessory-remove-20261120/verified-environment-regression/report.json`，未随本文发布） · 旧 DLL 派发（本地证据 `build/legacy-scene-dispatch-uitbbwgr/summary.json`，未随本文发布）

### 普通模型对象导入

2026-12-13 更新。导入、复制、删除及其撤销和重做按模型的源路径计入静态资源预算。每个对象按实际 UTF-16 路径长度加一个终止符计费。同一路径的多个模型各自保留独立身份。顶点、索引、渲染缓存和贴图像素不再挤占撤销额度。可编辑名称、关键帧池、曲线、纹理引用、物理切换和外亲关系等状态仍单独计费。无路径或路径未终止的模型及附件沿用完整资源计量。历史步数上限和超额提示保持原有行为。

撤销和重做沿用原对象，源文件被移动、替换后仍可恢复当时的模型。未显示的模型仍可能占用内存和显存，最后一个历史引用回收后才释放。诊断用的 `MeasureResources` 继续报告完整资源。现代 PMD 沿用 PMX 的初始关键帧池策略，骨骼键至少 4,096 槽、表情键至少 1,024 槽，分别按骨骼或表情数量的四倍取较大值，写入时按需增长。原版配置的初始容量保持不变。

16 MiB 大网格回归（本地证据 `build/modern/model-path-undo-01a26ff2/review.json`，未随本文发布）使用 98,304 顶点的 PMX，单个工作顶点表为 18,481,152 字节。修改前插件导入返回 `MMS_E_MEMORY`，窗口导入后不可撤销。修改后 DX9 插件、窗口、拖放与 DX12 插件均能保留导入、移除和同槽 PMD 替换的历史，源文件失效时可撤销重做，恢复文件后通过 PMM 保存和重开。复跑 [导入探针](../../tests/plugins/run_model_import_probe.py) 时加入 `--path-budget`。另在普通编辑器（本地证据 `build/modern/model-path-undo-01a26ff2/editor-load.log`，未随本文发布）连续导入三次 Luka PMD，历史共计 1,319,202 字节，缩至 16 MiB 后三条记录均保留。

同一 11 模型 AllStar 工程在 DX12 非输入桌面按正反顺序交错播放，前后各四轮。播放前进程私有字节均值从 1,960.26 MiB 降至 1,210.57 MiB，工作集均值从 1,238.24 MiB 降至 866.88 MiB。合并帧间隔 P95 从 22.805 ms 变为 22.626 ms，GPU 均值从 3.088 ms 变为 3.154 ms，蒙皮均值从 0.347 ms 变为 0.358 ms。两组都出现了慢帧，修改后一轮出现 172.555 ms 的间隔。测量期间有其他构建，所有 Present 返回 `DXGI_STATUS_OCCLUDED`，不能据此判断可见窗口帧率或认定加速。见逐轮样本（本地证据 `build/modern/model-path-undo-01a26ff2/play-results.json`，未随本文发布）。

`mms.scene.edit` 1.3 按指定的 UTF-8 路径导入 PMD 或 PMX，先在独立场景准备物理资源，再把模型和纹理一并发布。普通文件对话框及拖放共用提交入口。启用旧 MME 或 MMHack 时仍使用原窗口加载路径。可撤销的导入占一条历史记录，撤销恢复原编辑选区，重做分配新的运行时代次。通过文件对话框或拖放载入的模型若超出历史预算，或其资源无法计入历史，宿主仍将模型加入场景。这次导入不占撤销记录，此前的撤销记录继续可用，旧重做分支在成功载入后清除。超出预算时，视口上方的保存提示区会短暂显示“导入无法撤销（超出撤销预算）”。[SDK](../../sdk/mms/edit.md#模型导入) · [私有加载](../../src/model/model_import.cpp) · [共享历史](../../src/plugins/native_object_commands.cpp)

原生 DX12 的免清单 DLL 导入带中文路径的 PMX，再导入 PMD 到同一槽位。DX9 通过窗口和拖放重复验证。三组均核对实际来源路径、菜单状态、冻结网格、刚体和关节、导入与删除的撤销顺序、源文件失效后的重做及 PMM 重开。当时按完整网格计费，隔离测试使用 256 MiB 预算，默认 64 MiB 会裁剪较早记录。原生 DX12 插件（本地证据 `build/scene-model-import-final-20261121/plugin-dx12/model-import-9bjujdc1/verification.json`，未随本文发布） · DX9 窗口（本地证据 `build/scene-model-import-final-20261121/window-dx9/model-import-6drll5ug/verification.json`，未随本文发布） · DX9 拖放（本地证据 `build/scene-model-import-final-20261121/drop-dx9/model-import-s2i2dg42/verification.json`，未随本文发布）

模型导入期间保留已有 DX12 设备，发布后按新几何请求刷新。原 1.20 求值探针在同一 Release 通过负帧前后外亲、IK 和实时 DX12 矩阵回归。C11 与 C++17 验证了先前版本的表前缀和新增函数位置。原生 1.0 DLL 与实际 MMEffect 0.37 通过嵌套离屏效果回归。负帧回归（本地证据 `build/scene-model-import-final-20261121/dx12-signed/signed-dependency-4cu7b35o/verification.json`，未随本文发布） · 布局（本地证据 `build/scene-model-import-final-20261121/probe-build.log`，未随本文发布） · 旧 MME（本地证据 `build/scene-model-import-final-20261121/old-mme/summary.json`，未随本文发布）

### 普通模型对象删除

在自由视角下删除正在编辑的模型时，宿主记下该视角，再显示当前帧的相机。撤销后重新选中模型且相机跟随仍关闭时，宿主恢复旋转、平移、距离、视野和投影模式。重做时重新记录当时的自由视角。此操作保留相机关键帧及当前帧号。投影和相机键回归（本地证据 `build/model-view-history-20261128/matrix.log`，未随本文发布） · 分发包实测（本地证据 `build/model-view-history-20261128/distribution/delete-view-6sq15t82/summary.json`，未随本文发布） · 硬件 DX12 交换链（本地证据 `build/model-view-history-20261128/device-dx12/delete-confirm-l6lbr1ie/model/probe.log`，未随本文发布） · WARP 交换链（本地证据 `build/model-view-history-20261128/device-warp/delete-confirm-ir5gukxr/model/probe.log`，未随本文发布）

普通模型面板的命令 437 与 `mms.scene.edit` 1.2 的 `removeModel` 共用模型保活事务。宿主保存模型、刚体和关节，并把外亲解除与对象退役发布为一条撤销记录。普通窗口保留确认步骤。插件按当前代次定位模型，撤销恢复原逻辑 ID 并发布新代次。删除当前模型进入相机模式，撤销恢复该模型的选区。删除未选模型时保留另一模型的选区。重做重新派发带有移除前引用的事件。删除的模型超出历史预算时宿主仍执行删除：这次移除不占撤销记录，状态条提示“删除无法撤销（超出撤销预算）”。[SDK](../../sdk/mms/edit.md#模型删除) · [宿主事务](../../src/plugins/native_object_commands.cpp) · [绑定和物理保活](../../src/plugins/scene_object_history.cpp)

真实双 PMX 工程在 DX9 与原生 DX12 通过插件删除，在 DX9 另通过普通删除按钮。回归覆盖负帧外亲、IK、原有快照继续读取、过期代次拒绝、撤销重做和 PMM 重开。刚体夹具验证两条刚体记录、弹簧关节以及关节连接的对象身份。原生 DX12 在源 PMX 无效期间完成撤销重做并验证绘制顺序及选区，恢复源后 PMM 重开通过。定向宿主测试验证物理资源版本、碰撞对象和约束的撤销及重做。DX9 插件（本地证据 `build/scene-model-remove-abi-20261121/dx9-plugin/signed-dependency-hnobs_ws/verification.json`，未随本文发布） · 原生 DX12 插件（本地证据 `build/scene-model-remove-abi-20261121/dx12-plugin/signed-dependency-35hhtmsg/verification.json`，未随本文发布） · DX9 窗口（本地证据 `build/scene-model-remove-abi-20261121/dx9-window/signed-dependency-20d6hr1x/verification.json`，未随本文发布） · PMX 刚体（本地证据 `build/scene-model-remove-abi-20261121/physical-model/signed-dependency-isiqjl7r/verification.json`，未随本文发布） · 源文件失效时撤销重做（本地证据 `build/scene-model-remove-abi-20261121/source-unavailable-final/signed-dependency-q0y_zkky/verification.json`，未随本文发布） · 物理资源（本地证据 `build/scene-model-remove-abi-20261121/physics-resources.log`，未随本文发布） · 物理成员关系（本地证据 `build/scene-model-remove-abi-20261121/physics-membership.log`，未随本文发布）

C11 和 C++17 核对了 1.2 布局及旧前缀。同一 Release 的 1.1 附件导入与删除回归通过，原始 1.0 DLL 和真实 MMEffect 0.37 也通过了附件嵌套离屏回归。布局检查（本地证据 `build/scene-model-remove-abi-20261121/probe-build.log`，未随本文发布） · 1.1 附件回归（本地证据 `build/scene-model-remove-abi-20261121/accessory-v1.1/accessory-delete-leih5y3b/verification.json`，未随本文发布） · 1.0 DLL 与旧 MME（本地证据 `build/scene-model-remove-abi-20261121/previous-v1-mme/summary.json`，未随本文发布）

### 模型删除恢复旧 MME 手工分配

HIS-03／EDIT-01。MMEffect 0.37 的 EMM 用当前绘制顺序构成的 `PmdN` 标记模型。普通模型历史在移除前捕获该模型的整件效果、各材质的 FX 和显示状态。重新发布模型后，宿主用稳定对象 ID 找到当前编号，核对 EMM 中的源文件，只向实时分配表合并该对象的条目。快照大小计入历史预算。启用 MME 时若无法读取快照，宿主取消此次操作并显示原因。[模型事务](../../src/plugins/native_object_commands.cpp) · [MME 分配读写](../../src/render/native_mesh.cpp)

普通 DX9 宿主通过原版“效果分配”窗口给两份 PMX 分配不同的效果。旧版撤销后第一份模型只剩 `none`。修复后，两轮撤销以及新进程重开 PMM 均恢复整件 FX、材质 0 的 FX 和材质 1 的隐藏标记。第一份模型缺席期间更改的第二份模型 FX 也保留。另一次测试在独立安装副本内阻止快照写入，确认操作保留模型、选区和效果，恢复可写后可正常删除。旧版对照（本地证据 `build/model-mme-history-20261128/before/mme-model-bt3fab5b/result.json`，未随本文发布） · DX9 普通窗口与失败重试（本地证据 `build/model-mme-history-20261128/verified/mme-model-tvhj23_d/result.json`，未随本文发布）

同一分发包在 D3D9On12 上通过上述双模型流程和快照失败后重试。两次启动均确认实际使用 D3D9On12，编辑进程和重新打开工程的进程均正常退出。在显式 DX9 上，原生插件调用 `mms.scene.edit.removeModel` 删除未选中的模型。此时关闭 MME 显示，撤销仍保留效果映射，重新打开显示及重开工程后分配正确。两份模型引用同一个 PMX 文件时，撤销也只恢复被删除的实例，保留另一实例在此期间修改的 FX。D3D9On12 窗口与重开（本地证据 `build/model-mme-history-20261128/release-on12/mme-model-dcjipqvv/result.json`，未随本文发布） · DX9 原生插件与显示开关（本地证据 `build/model-mme-history-20261128/native-disabled/mme-model-svya3l3k/result.json`，未随本文发布） · 同源双实例（本地证据 `build/model-mme-history-20261128/same-source/switch-xeb42gah/result.json`，未随本文发布）

同一包在 RTX 4070 Laptop 的原生 DX12 上加载蓝色 PMX。删除确认框打开期间、取消后及两次撤销后的场景采样均与初始画面逐像素一致，比较区域共 228803 个像素，含 5178 个模型像素。确认和重做后模型像素数均为零。附件在显式 DX9 及 D3D9On12 上也通过了两轮撤销和新进程重开。模型画面对比（本地证据 `build/model-mme-history-20261128/viewport-serial/delete-view-jcvawers/summary.json`，未随本文发布） · 附件 DX9（本地证据 `build/model-mme-history-20261128/mme-accessory-wa913vow/results.json`，未随本文发布） · 附件 D3D9On12（本地证据 `build/model-mme-history-20261128/mme-accessory-ax3zcw3u/results.json`，未随本文发布） · 分发包及六组运行报告（本地证据 `build/model-mme-history-20261128/verification.json`，未随本文发布）

另取共享 `build/modern/Release` 中的宿主 `f72e472d` 运行同样的删除确认及撤销像素测试，结果与冻结宿主 `78fed055` 一致。上述六组完整回归及 ZIP 文件校验对应冻结宿主。共享 Release 画面对比（本地证据 `build/model-mme-history-20261128/shared-release-viewport/delete-view-tmbtt5eo/summary.json`，未随本文发布）

UTF-16 分配表的定向测试覆盖混合模型和附件重新编号、模型材质拥有的同名离屏通道，以及缺席稳定 ID。文本回归（本地证据 `build/model-mme-history-20261128/assignment-text.log`，未随本文发布）

#### 模型材质拥有的嵌套离屏通道

原版 MMEffect 0.37 在模型 A 的材质 0 上创建第一层通道，后续每层由该通道里模型 B 的 FX 创建。旧分发版 `78fed055` 能恢复两层，并在新进程中重开。相同入口增加到十二层后，删除前最后一层实际保存了 `leaf.fx`，撤销后只出现九层。第九层里模型 B 的效果从 `branch10.fx` 变成 `none`，宿主记录第八轮重放后中止。旧版两层（本地证据 `build/model-mme-nested-20261128/model/nested-ms16_z6d/result.json`，未随本文发布） · 旧版十二层（本地证据 `build/model-mme-nested-20261128/model/nested-nyyic__r/result.json`，未随本文发布）

回归脚本在隔离桌面操作原版插件的“效果分配”窗口。`--depth 12` 逐层设置实际 FX，并通过 MMS 的“另存为”读取原版插件写出的每一级所有者和材质绑定。默认经模型面板删除，加上 `--remove-probe` 后由免清单的原生 DLL 删除未选模型。`--on12` 传入补丁 DLL，脚本核对设备确认日志后才继续。[运行脚本](../../tests/plugins/run_model_mme_nested_history.py)

分发宿主 `6d1fcb05` 在普通 DX9 模型面板通过了十二层测试。实际导出的通道数依次为删除前 12、删除后 0、撤销后 12、重做后 0、再次撤销后 12、新进程重开后 12。每次恢复时均逐层比对所有者和 FX，保留模型 B 在模型 A 缺席期间改用的 `changed.fx`。普通 DX9 报告（本地证据 `build/model-mme-nested-20261128/model/release-dx9/nested-irpxj1bs/result.json`，未随本文发布）

使用同一分发包和既有原生探针 DLL，`mms.scene.edit.removeModel` 删除未选模型，保留模型 B 的选区。编辑及重开进程均确认使用 D3D9On12；两个进程正常退出，十二层分配在同样的六个阶段通过核对。此修复位于两种删除入口共用的宿主历史实现，公开 ABI 版本保持不变。独立的原生 DX12 普通窗口回归也验证了删除确认框、取消及两次撤销时画面逐像素一致。原生插件与真实 MME（本地证据 `build/model-mme-nested-20261128/model/release-on12/nested-i883hj5w/result.json`，未随本文发布） · DX12 窗口（本地证据 `build/model-mme-nested-20261128/viewport/delete-view-vlnuhgq3/summary.json`，未随本文发布）

画面回归取普通 DX9 撤销后已重开的 PMM 和 EMM 副本，用诊断 FX 将每一层的采样传给上一层，再经原版 MMEffect 的实际绘制和 MMS 的图片导出得到两张 1920×1080 BMP。只改变第十二层的输出色，分别得到 RGB(49,123,201) 和 RGB(208,111,29)。两张图在同一 16×16 区域各有 256 个像素命中对应颜色，全图各有 123553 个命中，均无另一种标记色。这项画面验证对应 DX9。删除前对照（本地证据 `build/model-mme-nested-20261128/model/leaf-render-efdgxsqk/verification.json`，未随本文发布） · 撤销并重开后的图片验证（本地证据 `build/model-mme-nested-20261128/model/leaf-render-iglzuba5/verification.json`，未随本文发布） · 分发包与本轮验收（本地证据 `build/model-mme-nested-20261128/verification.json`，未随本文发布）

若在模型删除期间原地改写 `root.fx`，使其不再声明原通道，撤销仍能恢复模型和主表中的 FX 路径。宿主在有限轮次内结束等待，在状态栏提示“对象已恢复，MME 效果分配恢复失败。”此时保存的 EMM 无该通道及其叶节点分配。旧版同一情形下仍显示“保存完成”。旧版对照（本地证据 `build/model-mme-nested-20261128/unavailable/silent-g6a8bdk5/report.json`，未随本文发布） · 新版回归（本地证据 `build/model-mme-nested-20261128/unavailable/diagnose-rqprc_cn/report.json`，未随本文发布） · 新版状态栏（本地证据 `build/model-mme-nested-20261128/unavailable/diagnose-rqprc_cn/after-undo-status.png`，未随本文发布）

### 普通附件对象删除

附件面板的删除命令 473 使用普通宿主的共同历史。确认删除后保留附件本体、关键帧池和附件曲线，撤销恢复父骨骼挂接、绘制顺序和两处选区。撤销优先处理较新的旧式负帧编辑。重做重新派发移除事件，插件收到该次移除前的对象代次。DX9 和原生 DX12 的普通 Release 配合免清单原生 DLL 通过取消、删除、交错撤销、重做及 PMM 保存重开。[普通命令](../../src/plugins/native_object_commands.cpp) · DX9 验收（本地证据 `build/camera-cross-zero-accessory-remove-20261120/verified-accessory-dx9-v2/accessory-delete-0jq7m21b/verification.json`，未随本文发布） · 原生 DX12 验收（本地证据 `build/camera-cross-zero-accessory-remove-20261120/verified-accessory-dx12-v2/accessory-delete-8umxrb9p/verification.json`，未随本文发布）

`mms.scene.edit` 1.0 的 `removeAccessory` 共用该删除事务。免清单原生 DLL 经普通启动和 UI 任务提交，DX9 验证逐笔撤销相机登记与附件删除，原生 DX12 验证删除与同槽 OBJ 导入的撤销重做。两个配置均校验移除事件、旧来源快照存续、旧代次拒绝、附件作者数据恢复和 PMM 保存重开。旧删除探针的原始 DLL 在同一 Release 上通过窗口删除回归。C11 与 C++17 验证了新表和既有表的布局。[契约](../../sdk/mms/edit.md#附件删除) · DX9（本地证据 `build/scene-accessory-edit-abi-20261121/plugin-dx9/accessory-delete-rz437wvy/verification.json`，未随本文发布） · 原生 DX12（本地证据 `build/scene-accessory-edit-abi-20261121/plugin-dx12/accessory-delete-uejy6rmf/verification.json`，未随本文发布） · 原 DLL（本地证据 `build/scene-accessory-edit-abi-20261121/old-plugin-window/accessory-delete-ih4o3cgw/verification.json`，未随本文发布） · ABI 构建（本地证据 `build/scene-accessory-edit-abi-20261121/probe-build.log`，未随本文发布）

同一 Release 并行加载真实 MMEffect 0.37 和原生删除驱动。驱动按源路径找到未选中的第一件附件，删除后第二件仍在原选区。两次撤销后第二件继续选中。DX9 恢复同名离屏通道中的手工分配与隐藏状态，D3D9On12 同时恢复嵌套通道。新进程重开保存的 PMM 后分配继续生效，原工程 EMM 按字节保留。DX9（本地证据 `build/scene-accessory-edit-abi-20261121/mme-plugin-dx9-final/summary.json`，未随本文发布） · D3D9On12（本地证据 `build/scene-accessory-edit-abi-20261121/mme-plugin-on12-final/summary.json`，未随本文发布） · 窗口回归（本地证据 `build/scene-accessory-edit-abi-20261121/mme-window-regression/summary.json`，未随本文发布）

### 普通附件同槽导入与撤销

`mms.scene.edit` 1.1 开放同一附件导入事务。免清单原生 DLL 在普通启动中导入 X、VAC、中文文件名 OBJ、FBX 和 Alembic。各格式通过错误拒绝和输出不变、返回对象引用、同槽删除与导入的逐笔撤销、源输入失效后的重做，以及导入附件的 PMM 保存重开。Alembic 重开使用工程缓存，缓存与导入的归档字节一致，原路径文件仍无效。FBX 在重开前恢复源文件。[SDK](../../sdk/mms/edit.md#附件导入) · X／DX9（本地证据 `build/scene-accessory-import-abi-20261121/static-x/accessory-delete-o0eg26il/verification.json`，未随本文发布） · VAC／DX9（本地证据 `build/scene-accessory-import-abi-20261121/static-vac/accessory-delete-ipopow8k/verification.json`，未随本文发布） · OBJ／原生 DX12（本地证据 `build/scene-accessory-import-abi-20261121/static-obj/accessory-delete-5lxcjbf5/verification.json`，未随本文发布） · FBX／DX9（本地证据 `build/scene-accessory-import-abi-20261121/dynamic-fbx-restored/accessory-delete-9hqsnjs4/verification.json`，未随本文发布） · Alembic／原生 DX12（本地证据 `build/scene-accessory-import-abi-20261121/dynamic-abc/accessory-delete-rvg9q4lp/verification.json`，未随本文发布）

C11 和 C++17 核对了 1.0 的 24 字节前缀和 1.1 追加的入口，免清单 DLL 同时验证两版函数表协商。在本批 Release 上，上一批的原始 1.0 DLL 与真实 MMEffect 0.37 在 D3D9On12 继续通过附件删除、撤销及嵌套离屏通道恢复。布局构建（本地证据 `build/scene-accessory-import-abi-20261121/probe-build.log`，未随本文发布） · 原 1.0 DLL 和旧 MME（本地证据 `build/scene-accessory-import-abi-20261121/previous-v1-mme/summary.json`，未随本文发布）

普通窗口的附件删除是共同历史中的一个操作。撤销恢复原附件、绘制顺序、关键帧、外亲和时间轴选区，重做会再次移除附件。DX9 验证删除与相机登记按编辑顺序撤销，原生 DX12 验证同槽导入与删除各自撤销。两组均覆盖取消删除、重做和 PMM 重开。三个附件的回归验证了删除中间一项后，撤销恢复附件列表和时间轴列表的原顺序与选区，PMM 重开保留顺序。DX9（本地证据 `build/accessory-delete-current-release-20261121/candidate-dx9/accessory-delete-g1hjn4nn/verification.json`，未随本文发布） · 原生 DX12（本地证据 `build/accessory-delete-current-release-20261121/candidate-dx12/accessory-delete-m_z0cxbm/verification.json`，未随本文发布） · 三附件顺序（本地证据 `build/accessory-delete-current-release-20261121/three-accessories-26zhmney/verification.json`，未随本文发布）

普通窗口的附件载入按钮和拖放将 `.x`、`.vac`、`.obj`、`.fbx` 和 `.abc` 接入共同历史。导入事务准备独立关键帧池、纹理和对象身份，并保留对象供撤销与重做。删除 A 后在同一槽位载入 B，连续撤销先撤回 B 再恢复 A。重做使用保留的 B，移除通知包含移除当时的对象代次。启动默认地板沿用启动加载。使用内置 MMHack 时，真正的旧 MME 也走共同历史。受管原版外部 MMHack 的 X／VAC 建立记录、撤销及重做见[原版桥回归](#原版外部-mmhack-的-x-与-vac-导入历史)。[普通入口](../../src/render/accessory.cpp) · [共同历史](../../src/plugins/native_object_commands.cpp)

前一版在载入 B 后撤销时仍保留 B。新版通过三个格式的真实窗口验证。测试在重做前将隔离的 B 文件改为无效内容，重做仍能恢复原 B，恢复后的 A 通过正负帧数据、选区、挂接和 PMM 重开核对。旧版复现（本地证据 `build/accessory-slot-import-history-20261120/baseline-x-dx9/accessory-delete-b1sb7cay/verification.json`，未随本文发布） · X／DX9（本地证据 `build/accessory-slot-import-history-20261120/verified-x-dx9/accessory-delete-zbh4q9tf/verification.json`，未随本文发布） · VAC／DX9（本地证据 `build/accessory-slot-import-history-20261120/verified-vac-dx9/accessory-delete-z3ycjmcr/verification.json`，未随本文发布） · OBJ／原生 DX12（本地证据 `build/accessory-slot-import-history-20261120/verified-obj-dx12/accessory-delete-knykkrkg/verification.json`，未随本文发布）

三个格式也通过实际窗口拖放的连续撤销、重做及 PMM 重开。新版通过旧参考头 DLL 的四项免清单派发检查。X 拖放／原生 DX12（本地证据 `build/accessory-slot-import-history-20261120/verified-drop-x-dx12/accessory-delete-jspfgoo_/verification.json`，未随本文发布） · VAC 拖放／原生 DX12（本地证据 `build/accessory-slot-import-history-20261120/verified-drop-vac-dx12/accessory-delete-kn1uxhtq/verification.json`，未随本文发布） · OBJ 拖放／DX9（本地证据 `build/accessory-slot-import-history-20261120/verified-drop-obj-dx9/accessory-delete-5wtqxahl/verification.json`，未随本文发布） · 旧 DLL 派发（本地证据 `build/legacy-scene-dispatch-5klle088/summary.json`，未随本文发布）

动态 FBX 删除时将网格缓存从场景播放表转入历史，撤销时恢复同一个采样器及其变速设置。共同历史计入 ufbx 场景和最近一帧的几何缓冲。宿主窗口的删除、撤销及重做命令通过实测，源 FBX 已被替换成无效数据时仍可恢复可渲染的亚帧网格。普通 Release 同时通过 X／VAC 的 DX9 及 OBJ 的原生 DX12 同槽复用和 PMM 重开。FBX 回归（本地证据 `build/accessory-delete-20261121/fbx-test.log`，未随本文发布） · X／DX9（本地证据 `build/accessory-delete-20261121/verified-x-dx9/accessory-delete-hjrlyj54/verification.json`，未随本文发布） · VAC／DX9（本地证据 `build/accessory-delete-20261121/verified-vac-dx9/accessory-delete-c7l50ncn/verification.json`，未随本文发布） · OBJ／原生 DX12（本地证据 `build/accessory-delete-20261121/verified-obj-dx12/accessory-delete-24ucei2m/verification.json`，未随本文发布）

动态 Alembic 删除也进入共同历史。撤销保留同一对象、缓存采样时间和变速设置。最后一个引用缓存的场景对象被移除时，宿主释放 Alembic SDK 播放读取器，历史只保留文件、采样元数据及已计量的对象数据。同一缓存文件在场景或历史有引用期间允许多个实例读取。撤销后，宿主通过保留的文件句柄重新打开读取流。[对象历史](../../src/plugins/scene_object_history.cpp) · [缓存所有权](../../src/io/mesh_bake_cache.cpp) · [Windows 文件重开语义](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-reopenfile)

窗口测试核对了删除、撤销、重做、变速后四帧的拓扑和空网格，以及父变换和 UV。普通 DX9 Release 从文件选择器导入动画，在原 `.abc` 已失效的条件下从工程缓存启动并完成相同的删除往返，另存的缓存文件字节完全一致，再次启动可重开。独立缓存回归还覆盖模型和附件共享同一个 archive、两者都移入历史及最终释放各自绑定。普通 X 附件在最新原生 DX12 Release 通过免清单探针回归。动态网格窗口测试（本地证据 `build/alembic-delete-20261121/import-test.log`，未随本文发布） · 普通 Release（本地证据 `build/alembic-delete-20261121/verified-release-alembic/summary.json`，未随本文发布） · 共享缓存（本地证据 `build/alembic-delete-20261121/cache-test.log`，未随本文发布） · 原生 DX12 回归（本地证据 `build/alembic-delete-20261121/verified-x-dx12/accessory-delete-r7f9psah/verification.json`，未随本文发布）

动态附件导入在合并进共同历史前准备临时 Alembic 缓存或 FBX 采样器，发布时再将其接入场景。未发布的对象被释放时同时清理其缓存。撤销导入会移除对应时长，重做用保留的数据恢复原对象。默认播放、视频和图像序列范围从当前活动缓存计算。窗口回归覆盖连续导入、逆序撤销、在两份输入失效时按原顺序重做、原对象指针、变速采样及 PMM 重开。[事务准备](../../src/render/accessory.cpp) · [活动缓存范围](../../src/io/mesh_bake_cache.cpp) · 导入与变速回归（本地证据 `build/dynamic-accessory-import-20261121/import-test.log`，未随本文发布）

普通 Release 在 DX9 和 DX12 启动配置均通过真实文件对话框导入 Alembic、免清单 DLL 发送 `WM_DROPFILES` 导入 FBX、两次撤销及重做和重新启动。重做时两份输入均已失效。重开 PMM 时 Alembic 从保存的缓存读取，FBX 使用已恢复的原文件。无效 Alembic 拒绝及保留重做历史由宿主测试检查，最新原生 DX12 Release 的普通 OBJ 同槽导入也通过回归。DX9（本地证据 `build/dynamic-accessory-import-20261121/confirmed-dx9/summary.json`，未随本文发布） · DX12 启动（本地证据 `build/dynamic-accessory-import-20261121/confirmed-dx12/summary.json`，未随本文发布） · OBJ（本地证据 `build/dynamic-accessory-import-20261121/verified-static-obj/accessory-delete-6645ciy8/verification.json`，未随本文发布）

内置 MMHack 通过私有导出 `MMSSetMmeAccessoryPreparation`（序号 25）在当前线程的附件准备阶段暂停记录借用地址、纹理输出和文件通知。实际 D3DX 资源创建、包装和引用释放照常进行。共同历史提交后，`SceneRouter` 通过 `MMSLegacyObjectBacking` 枚举已发布附件，派发真实 MMEffect 的创建与删除回调。原版外部 MMHack 尚缺少该准备契约。[宿主作用域](../../src/render/accessory.cpp) · [私有导出](../../src/legacy_mmhack/MMHack.def) · [场景回调](../../src/legacy_mmhack/scene_router.cpp)

真实 MMEffect 0.37 在 DX9 和 D3D9On12 均通过 `.x` 导入撤销的像素读回，撤销后为零，重做后恢复对应的 286,146 和 286,524 个绿色像素。普通 D3D9On12 Release 使用载入对话框验证，真实 MME 保存的 EMM 在撤销后移除附件及默认 `.fx` 对应项，重做后恢复。FBX 和 Alembic 也通过普通 Release 导入、撤销、源文件失效后重做和保存。手工材质效果分配的历史恢复见[附件删除回归](#附件删除恢复旧-mme-手工分配)。DX9（本地证据 `build/mme-accessory-history-20261121/pixel-dx9/summary.json`，未随本文发布） · D3D9On12（本地证据 `build/mme-accessory-history-20261121/pixel-dx12/summary.json`，未随本文发布） · 实际 EMM（本地证据 `build/mme-accessory-history-20261121/ordinary-mme-on12/summary.json`，未随本文发布） · 动态附件（本地证据 `build/mme-accessory-history-20261121/ordinary-dynamic-on12/summary.json`，未随本文发布） · 桥接单测（本地证据 `build/mme-accessory-history-20261121/bridge-ctest.log`，未随本文发布）

### 附件删除恢复旧 MME 手工分配

普通删除先从内置 MMHack 与真实 MME 取得临时 EMM，把该附件的整件和逐材质分配及显示状态计入共同历史。撤销发布附件后，先让 MME 观察新的对象表，再按当前绘制顺序和源路径核对身份，把保留的条目合并到实时 EMM。临时通知保留原工程的效果路径上下文，也保留其他对象的现有分配。重做删除会按此时的分配重新取样。[历史入口](../../src/plugins/native_object_commands.cpp) · [MME 桥接](../../src/render/native_mesh.cpp)

真实 MMEffect 0.37 通过普通窗口的删除、撤销、重做和再次撤销。D3D9On12 覆盖整件、逐材质和材质隐藏，DX9 覆盖逐材质与隐藏。验证了自动保存开、关两种设置及原工程 EMM 保留。旧版复现（本地证据 `build/mme-manual-assignment-history-20261121/baseline-on12/summary.json`，未随本文发布） · 整件（本地证据 `build/mme-manual-assignment-history-20261121/object-final/summary.json`，未随本文发布） · 逐材质／D3D9On12（本地证据 `build/mme-manual-assignment-history-20261121/subset-final/summary.json`，未随本文发布） · 逐材质／DX9（本地证据 `build/mme-manual-assignment-history-20261121/subset-dx9-final/summary.json`，未随本文发布） · 文本合并定向检查（本地证据 `build/mme-manual-assignment-history-20261121/parser-test.log`，未随本文发布）

同一条历史也保留离屏通道分配。宿主先恢复主效果，再按资源裸名、所属对象稳定 ID、材质、父通道和定义 FX 对应实时通道。附件是通道目标时只恢复该附件的分配。附件创建通道时，恢复该通道及其子通道对仍存活对象的分配和显示状态。新对象即使复用槽位或源文件，也不继承旧分配。保存的快照计入历史预算。单份 EMM 上限 4 MiB，最多解析 4096 个离屏页面。原版 MME 保存分配表后才处理本轮的登记绘制，因此已恢复的 FX 明确声明的通道可能在下一份分配表才出现。宿主根据稳定对象 ID、材质、父通道及定义 FX 核对相关页面。每次匹配到更多页面，就重新计数；连续八轮没有新增匹配且仍有缺页或分配差异时，再核对一次并报告恢复失败。歧义、循环和定义 FX 已更换的通道保留实时分配。同路径 FX 的内容热更新在 EMM 中没有版本标识。[合并规则](../../src/render/legacy_mme_offscreen_history.hpp) · [宿主接线](../../src/render/native_mesh.cpp)

普通 Release 配合内置 MMHack 和真实 MMEffect 0.37，在 DX9 和 D3D9On12 都通过同名通道的删除、撤销、重做、再次撤销及新进程重开 PMM。D3D9On12 另覆盖由父通道手工 FX 动态注册的子通道。两次撤销均先重放父通道，再重放子通道并收敛。两种配置都核对了其他对象的现有分配以及原 EMM 字节。文本夹具另覆盖同名页换序、材质级嵌套、同槽新对象和同名资源换 FX。旧版复现（本地证据 `build/mme-offscreen-history-20261121/baseline/summary.json`，未随本文发布） · DX9（本地证据 `build/mme-offscreen-history-20261121/final-dx9/summary.json`，未随本文发布） · D3D9On12（本地证据 `build/mme-offscreen-history-20261121/final-on12/summary.json`，未随本文发布） · 定向回归（本地证据 `build/mme-offscreen-history-20261121/parser.log`，未随本文发布）

受管原版 MMHack 也用 PMM 文件通知对已发布对象取样和重放。旧版在撤销后重新列出附件，但主效果为 `none`，原离屏通道随之丢失。新版用原版 MMHack 和 MMEffect 0.37 在普通 DX9 窗口通过删除、撤销、重做、两层离屏通道和新进程保存重开。回归覆盖 EMM 自动保存开、关，原工程 EMM 和插件源文件逐字节保留。携带 `dx12mmepatch` 请求 D3D9On12 时，原版桥沿用宿主 DX9 回退。内置桥的 D3D9On12 独立回归通过。原版桥缺少私有附件准备契约，X／VAC 通过原版文件网格入口登记，见[原版桥回归](#原版外部-mmhack-的-x-与-vac-导入历史)。原版基线（本地证据 `build/mme-external-accessory-20261121/baseline-dx9/summary.json`，未随本文发布） · DX9 自动保存开（本地证据 `build/mme-external-accessory-20261121/candidate-dx9/summary.json`，未随本文发布） · DX9 自动保存关（本地证据 `build/mme-external-accessory-20261121/final-dx9-off/summary.json`，未随本文发布） · 原版请求 On12（本地证据 `build/mme-external-accessory-20261121/external-request-on12/summary.json`，未随本文发布） · 内置桥（本地证据 `build/mme-external-accessory-20261121/builtin-regression/summary.json`，未随本文发布）

### 原版外部 MMHack 的 X 与 VAC 导入历史

受管原版桥也可以通过普通入口撤销 `.x` 和引用 X 网格的 `.vac` 导入。私有准备把最终 `AccessoryRecord::mesh` 地址交给已加载的 `D3DXLoadMeshFromXW`，保留桥接返回的网格包装。共同历史提交同一个对象后，真实桥在 `BeginScene` 中登记它。准备失败的候选不进入场景枚举。VAC 先查描述文件所在目录，再使用项目与安装的 `UserFile` 路径，避开进程当前目录的同名文件。[附件导入](../../src/render/accessory.cpp) · [VAC 路径](../../src/model/path_resolve.cpp)

原版 MMHack 和 MMEffect 0.37 的普通 DX9 窗口测试覆盖 X 和迁移过的 VAC。纹理路径在创建网格后被拒绝，随后有效文件可占用同一槽位。撤销移除附件和真实 EMM 条目。重做在源网格和 VAC 临时失效时恢复原对象及其默认效果，恢复源文件后可在新进程重开 PMM。X 的定向夹具实际读回撤销时 0、重做时 286,146 个绿色效果像素。内置桥的普通 VAC 流程通过同版回归。旧版缺失撤销（本地证据 `build/mme-external-import-20261121/baseline-x-confirmed/summary.json`，未随本文发布） · X（本地证据 `build/mme-external-import-20261121/isolated-preferences-x/summary.json`，未随本文发布） · VAC（本地证据 `build/mme-external-import-20261121/isolated-preferences-vac/summary.json`，未随本文发布） · 像素读回（本地证据 `build/mme-external-import-20261121/pixel-final/summary.json`，未随本文发布） · 内置桥（本地证据 `build/mme-external-import-20261121/isolated-preferences-builtin/summary.json`，未随本文发布） · 路径检查（本地证据 `build/mme-external-import-20261121/path.log`，未随本文发布）

当自动保存处于关闭状态，历史取样的两次临时菜单切换只在当前线程访问快照目录中的偏好副本。普通窗口核对了操作前后的自动保存状态、持久 `MMEffect.ini` 字节与临时副本清理。定向真实插件夹具也保留了注入的附加配置项。原版外部桥对 OBJ、FBX 和 Alembic 的导入历史与创建回调继续验收。[偏好文件隔离](../../src/exports/effect_paths.cpp) · [快照作用域](../../src/render/native_mesh.cpp)

### 其余原生命令与生产mms.edit迁移

#### 单项表情登记与插件交错撤销

四个表情登记按钮（524–527）将选定表情的当前权重写入所在帧。宿主用同一份历史记录按钮登记和插件经 `mms.scene.evaluate` 写入的区间。撤销和重做保留操作时的播放头。重复登记同值只更新选区，并保留已有的重做分支。切帧时，模型面板从当前历史读取两个按钮的可用状态。

参考头中的对应数据是 `MMDModelData::morph_keyframe`。普通启动的 PMX 和 PMD 用四个实际按钮交错登记正负帧，再用免清单 DLL 的 `replaceSignedMorphMotionRange` 写入另一帧。插件从冻结快照逐笔读回目标、帧、权重和选区，保存后重开 PMM 并再次比对。旧版在播放头为 −2 时撤销第 13 帧的单项登记会跳回 13。[宿主入口](../../src/plugins/native_key_commands.cpp) · [SDK 接口](../../sdk/mms/include/mms/evaluation.h) · [隔离桌面回归](../../tests/plugins/run_single_morph_history.py) · 两种模型及渲染器的验收记录（本地证据 `build/single-morph-history-20261130/verification.json`，未随本文发布）

接入共同历史后，在同一合成 PMX 上用 DX9 各做两次 96 帧交叉测量。登记加前进一帧的中位数为 25.49、17.70 毫秒，上一构建为 25.88、22.98 毫秒。新版两组第 95 百分位为 41.92、36.42 毫秒，上一构建为 37.83、33.86 毫秒。录屏工程的偶发长停顿仍待原工程验证。逐帧耗时及选区重绘记录（本地证据 `build/single-morph-history-20261130/verification.json`，未随本文发布）

#### 时间轴删除与其余命令

普通启动的模型时间轴通过命令 423 和 Delete 入口将选中的正负关键帧合为一笔共同历史。命令先收集两侧选区，再一起准备和发布。较新的旧负帧操作通过其历史游标优先撤销。PMX／PMD 普通宿主通过实际范围选择、表情插件写回交错撤销重做、保留区间外关键帧及 PMM 保存重开。模型时间轴验收（本地证据 `build/ordinary-model-key-deletion-20261119/verification.json`，未随本文发布）

范围选择命令 415 使用下拉项记录的骨骼或表情索引，同一索引也用于匹配负帧。删除、撤销和重做在当前帧重新绘制关键帧及其命中图。原生 DX12 和 DX9 的隔离桌面对照使用带日文长表情名的 PMX，旧版按名选择无变化，删除五枚关键帧后仍保留 420 个旧画面像素。新版五枚关键帧均立即高亮和消失，播放头保持原帧，撤销和重做也立即更新。时间轴验收及分发包（本地证据 `build/timeline-edit-20261130/verification.json`，未随本文发布）

单项表情登记省去视图读数刷新，步进只向值变化的控制写入，时间轴标尺在同一次绘制内复用字体和画笔。每组通过同一普通登记和前进命令连续操作 96 帧。DX12 下同组两条命令的合计中位耗时从 11.21 毫秒降至 6.99 毫秒。DX9 的两组交叉测量分别记录旧版 12.25、8.95 毫秒和新版 8.26、7.88 毫秒。计时范围是合成 PMX 的同步控件命令，录屏工程的偶发长停顿仍需在原工程中核验。原始计时和像素截图（本地证据 `build/timeline-edit-20261130/verification.json`，未随本文发布）

普通启动的相机模式复用共同删除计划，覆盖相机、灯光、自阴影、重力和附件。真实 PMM 在 DX9 和原生 DX12 视口中通过按钮删除、负帧登记交错撤销、跨播放头重做及重新载入。旧 ABI 3 DLL 读回正帧记录、选区和保留关键帧，PMM 扩展验证负帧数据及选区逐字节恢复。相机时间轴验收（本地证据 `build/ordinary-global-key-deletion-20261119/verification.json`，未随本文发布）

普通初始化已将全部表情登记（229）、强制粘贴（250）及 VSQ 菜单（224）和拖放接入共同历史。提交前核对场景、目标和历史游标，成功后清理原有重做分支。模型或相机面板切换保留共同历史按钮的可用状态。PMX 和 PMD 通过普通 Release 启动，实际菜单和拖放验证正负表情登记、跨零 VSQ、交错撤销重做及 PMM 重开。DX9 和原生 DX12 下的 PMX 与 PMD 分别通过 16 步，同一模型在两种渲染路径保存的负帧关键帧记录逐字节一致。DX9 PMX（本地证据 `build/ordinary-morph-workflow-abi-20261120/verified-dx9/ordinary-morph-pmx-1du9xzed/verification.json`，未随本文发布） · DX9 PMD（本地证据 `build/ordinary-morph-workflow-abi-20261120/verified-dx9/ordinary-morph-pmd-y60vg36j/verification.json`，未随本文发布） · 原生 DX12 PMX（本地证据 `build/ordinary-morph-workflow-abi-20261120/verified-dx12/ordinary-morph-pmx-dq4ay9ax/verification.json`，未随本文发布） · 原生 DX12 PMD（本地证据 `build/ordinary-morph-workflow-abi-20261120/verified-dx12/ordinary-morph-pmd-w515c9xc/verification.json`，未随本文发布） · 普通强制粘贴夹具（本地证据 `build/ordinary-edit-history-20261120/force-paste-ordinary/report.json`，未随本文发布）

同一份 Release 用先前构建的 1.31 附件 DLL 在原生 DX12 中通过 23 步，13 项定向 CTest 通过。1.31 回归（本地证据 `build/ordinary-edit-history-20261120/compatibility-1.31/accessory-tail-m41674_e/verification.json`，未随本文发布） · 定向 CTest（本地证据 `build/ordinary-edit-history-20261120/ctest.log`，未随本文发布）

旧模型撤销环以模型生命周期、槽号和记录代次校验回放。建立新记录或改写旧槽会更新槽代次，正常撤销重做保留原代次。普通历史用它判定较早共同记录何时可以回放。原生本地编辑开启新分支时，共同历史丢弃旧重做并推进修订。旧撤销记录和模型的二进制布局维持既有契约。独立普通窗口用 PMX 与 PMD 触发 30 次本地编辑，槽号绕回后先撤销最新的本地编辑。同一测试验证回到原槽后恢复共同记录、本机撤销按钮状态、共同与本地重做顺序及新本地分支作废旧共同重做。定向检查另覆盖模型地址复用。普通窗口 PMX／PMD（本地证据 `build/legacy-undo-wrap-fixture-20261120/verified-fresh/report.json`，未随本文发布） · 槽代次定向检查（本地证据 `build/legacy-undo-chronology-20261120/receipt-check/verification.log`，未随本文发布） · 定向 CTest（本地证据 `build/legacy-undo-chronology-20261120/ctest.log`，未随本文发布）

冻结表情探针在同一 Release 上通过 PMX 与 PMD 的 DX9 和原生 DX12 回归。旧 1.31 附件探针通过原生 DX12 回归。DX9 PMX（本地证据 `build/legacy-undo-chronology-20261120/compatibility-ordinary-dx9/ordinary-morph-pmx-m1l0o586/verification.json`，未随本文发布） · DX9 PMD（本地证据 `build/legacy-undo-chronology-20261120/compatibility-ordinary-dx9/ordinary-morph-pmd-89n83pyn/verification.json`，未随本文发布） · 原生 DX12 PMX（本地证据 `build/legacy-undo-chronology-20261120/compatibility-ordinary-dx12/ordinary-morph-pmx-lb24vy6q/verification.json`，未随本文发布） · 原生 DX12 PMD（本地证据 `build/legacy-undo-chronology-20261120/compatibility-ordinary-dx12/ordinary-morph-pmd-_mrucymn/verification.json`，未随本文发布） · 1.31 附件回归（本地证据 `build/legacy-undo-chronology-20261120/compatibility-1.31/accessory-tail-c5xxd7sv/verification.json`，未随本文发布）

首轮窗口夹具在同一进程先重开 PMM，再用测试代码直接改模式，PMX 在面板绘制触发访问异常，PMD 在 NVIDIA 驱动退出时触发访问异常。拆成独立普通窗口验证后两例均正常退出，单独的普通 Release PMM 重开回归也正常退出。首轮夹具日志（本地证据 `build/legacy-undo-wrap-fixture-20261120/verification.log`，未随本文发布）

AttachEditHost 仍由 migrationTest 控制。其余本地和共同历史入口继续迁移。普通启动已有同名骨骼和表情跨模型粘贴、更换剪贴板后的撤销重做及真实 PMM 保存重开证据。

普通时间轴复制左臂第 10 帧和右臂第 14 帧，在第 40 帧反转粘贴。右臂已有第 40 帧被镜像覆盖，左臂插入第 44 帧，中心轨道和源帧保持。位置 X、四元数 Y/Z 按预期翻转，原生插值和物理标志保留。换掉剪贴板后，一次撤销恢复覆盖前的内容并移除插入帧，一次重做恢复整次操作。真实 PMM 保存重开后，两个镜像关键帧仍正确。 完整和原始兼容 x64 Release 的隐藏 Win32/D3D9 宿主，非活动私有桌面、合成 PMX、受控选区和真实时间轴命令。main 的普通左右匹配、镜像和登记源码相同，ABI 命令另有共同历史入口和分配保护。只对照 main 源码，指定 main 程序未运行。本轮仅覆盖标准左右名称、非负帧和默认编辑路径，前台鼠标操作、重复或复杂左右名称、共同历史及负帧另有范围。 反转粘贴与重开验收（本地证据，未随本文发布）

验收要求：清点生产入口并逐个绑定共同事务、对象保活、预算、保存/重开；全部依赖验证后才评估开放服务。

依赖：ABI-02。任务标识：ABI-03。

骨骼数值框持有原输入对应的工程、帧、模型和骨骼。输入后切换目标、切到相机、删除模型或替换同地址模型身份时，失焦或回车会丢弃旧值，新的骨骼、相机和撤销记录保持。重新输入后，传统撤销和共同历史均能提交新值。 骨骼数值输入目标切换验收（本地证据，未随本文发布）

## 相关专题

### 原生动作插件的读取与写回

以 [MMD-AINakawari v0.2.3](https://github.com/BeamManP/MMD-AINakawari/tree/v0.2.3) 为首个验收场景，分三步推进。此项属于 EDIT-02 的新增能力，不阻塞日常 main 等价里程碑。

1. 提供可版本化的只读动作快照。冻结当前编辑模型身份、播放帧和动作修订，以及实际登记的骨骼键、用户选区、原始插值和生成所需的 IK 状态。求值采样可以补充姿态，不能替代登记键与选区。
2. 提供可撤销的区间写回。按模型身份、动作修订、目标骨骼和帧区间验证后原子提交。区间外的键与曲线、无关骨骼、表情、IK 和外亲都保留；模型被替换、动作已修改、取消或提交失败时不改工程。整批一次撤销或重做。生产开放沿用 EDIT-02 的门禁。
3. 通过 MMS 原生菜单打开独立窗口，复用上游 Python 生成逻辑。验收选区读取、生成、范围写回、撤销重做、保存重开和过期拒绝。确定性夹具与真实推理分别留证。

第一阶段已接入普通启动的 `mms.scene.evaluate` 1.8。公开 SDK 插件在标准 Release 的四次真实 PMM 打开中读回 `-7`、`15` 和 `31` 帧、选中标记及原始控制点，在一份实际模型中读取 7 个 IK 开关，并在相机模式下通过显式模型身份取得快照。后台读取、模型代次拒绝及保留句柄跨工程验证通过。受控区间写回和原生动作生成仍按第二、第三阶段验收。[SDK 契约](../../sdk/mms/evaluation.md#18-已登记骨骼动作快照) · 运行记录（本地证据 `build/bone-motion-abi-20261119/verification.json`，未随本文发布）

第二阶段的非负帧区间通过 `mms.scene.evaluate` 1.9 接入普通模型编辑。公开 ABI 插件一次替换两条骨骼轨道，覆盖写入、删除、坏记录整批拒绝和过期快照拒绝。用原生撤销及重做按钮验证整笔还原及重放，随后通过普通 PMM 保存及重开读回插值、尺度和物理标记。独立曲线专项验证保留区间外没有登记为原生键的控制点。[SDK 契约](../../sdk/mms/evaluation.md#19-骨骼动作区间写回) · 标准 Release 验证（本地证据 `build/bone-motion-write-abi-20261119/verification.json`，未随本文发布）

1.10 将负帧和跨零编辑接入同一撤销事务，并在 PMM 扩展中保存负键的原生插值、尺度控制点和物理标记。独立 SDK 插件在普通 Release 启动中验证负播放头、正播放头、首次插入负帧和 1.9 接口回归。验收包含坏记录整批拒绝、过期快照拒绝、整笔撤销重做，以及 PMM 保存重开。通用编辑服务、全部原生命令混合历史、负帧自由曲线持久化和真实动作生成继续验收。[SDK 契约](../../sdk/mms/evaluation.md#110-有符号骨骼动作区间写回) · 标准 Release 验证（本地证据 `build/signed-bone-write-abi-20261119/verification.json`，未随本文发布）

已挂接共同历史的宿主支持 `mms.edit` 1.1。`stageBoneMotionRange` 复用 1.10 的键验证与候选计划，将有符号骨骼键和插件 serializer 状态纳入一次原子提交。独立 DLL 在 PMX 与 PMD 宿主验证准备失败、取消、相机模式下插件撤销及原生重做、PMM 保存重开。普通生产启动继续使用已开放的独立动作写回入口，`mms.edit` 的生产门禁仍待原生命令迁移。[SDK 契约](../../sdk/mms/edit.md#11-骨骼动作事务暂存) · 验证记录（本地证据 `build/motion-edit-transaction-20261119/verification.json`，未随本文发布）

`mms.edit` 1.2 将 1.12 表情动作写回纳入同一暂存通道。已挂接共同历史的 PMX／PMD 宿主通过独立 SDK DLL 验证首次负帧创建、跨零提交、取消、过期候选、插件拒绝恢复、跨模式撤销重做和 PMM 重开。普通启动的 1.12 独立表情写回通过回归。[SDK 契约](../../sdk/mms/edit.md#12-表情动作事务暂存) · 验证记录（本地证据 `build/morph-edit-transaction-20261119/verification.json`，未随本文发布）

跨模型骨骼区间走 `mms.scene.evaluate` 1.33 的 `replaceBoneMotionBatch` 或 1.34 的 `replaceSignedBoneMotionBatch`。`EvaluationStore` 核对整批快照归属，`ReplaceCapturedBoneMotionBatch` 校验身份、登记摘要和作者数据，`PlanModelBoneMotionBatch` 验证各模型存储互不重叠并准备单笔历史。1.34 联合准备非负键池、负帧作者数据和零帧姿态锚点，未改写的锚点只冻结相关登记轨道。场景最大登记帧由整批计算。已挂接共同历史的宿主可用 `mms.edit` 1.4 的 `stageSignedBoneMotionBatch` 暂存同一请求。[直接登记契约](../../sdk/mms/evaluation.md#134-跨模型有符号骨骼区间登记) · [暂存契约](../../sdk/mms/edit.md#14-跨模型有符号骨骼事务暂存) · 验证记录（本地证据 `build/signed-multi-model-bake-20261122/verification.json`，未随本文发布）

菜单 229「登记全部表情帧」已在普通宿主完成共同历史迁移。命令验证全部表情权重，私有准备正帧键池或负帧记录，并将原生键选区变化纳入同一历史节点。真实 PMX 和 PMD 工程的菜单测试覆盖插入、覆盖、重复登记、插件事务占用、输入拒绝、交错撤销重做和 PMM 保存重开。[命令入口](../../src/window/command_file_menu.cpp#L2708) · 登记验证（本地证据 `build/all-morph-registration-20261119/verification.json`，未随本文发布）

非负表情登记记录支持在负播放头撤销和重做。宿主对照当前和目标零帧，按已经登记的负帧轨道求值，只更新仍与当前登记数据一致的表情。已登记的负帧数据、当前播放头和未登记的表情草稿都保留。负帧来源在准备后新增或改动时，旧候选失效。PMX 和 PMD 的实际菜单及插件回调已验证零帧到负帧区间的插值、恰在负键上的值、草稿及 PMM 重开。生产开放依赖其余原生命令迁移。跨播放头验收（本地证据 `build/morph-cross-sign-history-20261119/verification.json`，未随本文发布）

命令 250「强制粘贴」的骨骼、表情和附件路径已接入普通宿主的共同历史。打开确认框前捕获原始剪贴板并准备目标，确认后核对对象身份、选区、播放帧和场景修订，整批加入一条历史记录。表达式强制粘贴保留骨骼及显示选区，附件按照选中的槽重定向。PMX 与 PMD 的菜单、工具栏及 Ctrl+F 实测覆盖取消、目标失效、剪贴板变化、末尾坏记录、清空剪贴板后的重做和 PMM 重开。最新核心库以普通初始化及受控初始化分别运行相同的 PMX／PMD 窗口夹具，验证非负播放头的提交、撤销重做和 PMM 重开。旧受控用例还确认了插件事务交错顺序。普通历史夹具（本地证据 `build/ordinary-edit-history-20261120/force-paste-ordinary/report.json`，未随本文发布） · 受控宿主回归（本地证据 `build/ordinary-edit-history-20261120/force-paste-controlled/report.json`，未随本文发布）

菜单 224 与 VSQ 拖放共用口型导入事务。宿主按原口型规则生成绝对帧表情键，将负帧预备键、零帧权重、正帧关键帧和选区变化一起提交。撤销与重做保留所在播放帧，按该帧的登记值重算表情并保留手动草稿。PMX 和 PMD 实测覆盖菜单文件选择取消、空输入、历史预算拒绝、与真实插件交错撤销、源文件移走后重做、受管窗口接收大写 `.VSQ` 拖放及 PMM 重开。普通 Release 已验收菜单及拖放入口，继续保留原有 `.txt` 分析输出。DX9 PMX（本地证据 `build/ordinary-morph-workflow-abi-20261120/verified-dx9/ordinary-morph-pmx-1du9xzed/verification.json`，未随本文发布） · DX9 PMD（本地证据 `build/ordinary-morph-workflow-abi-20261120/verified-dx9/ordinary-morph-pmd-y60vg36j/verification.json`，未随本文发布） · 此前的受控宿主验收（本地证据 `build/vsq-history-20261119/verification.json`，未随本文发布）

- [CPU 几何缓存与附件历史协调](../records/abi-geometry-history-2026-10-22.md)
- [MMS 相机修复同步到 ABI 分支](../records/abi-mms-camera-sync-2026-10-17.md)
- [Morph 文本共同历史验证](../records/abi-morph-text-input-2026-10-17.md)
- [五类全局轨道粘贴](../records/abi-global-paste-2026-10-17.md)
- [保留槽位按钮显隐验证](../records/abi-slot-visibility-2026-10-17.md)
- [全局关键帧粘贴的私有计划](../records/abi-global-paste-plan-2026-10-17.md)
- [全局删键与相机 HUD 共同历史](../records/abi-global-delete-hud-2026-10-19.md)
- [共享曲线写入与历史回调的会话保护](../records/abi-curve-write-lifetime-2026-10-21.md)
- [共享曲线来源回调的会话保护](../records/abi-curve-source-lifetime-2026-10-21.md)
- [共享曲线选择回调的会话保护](../records/abi-curve-selection-lifetime-2026-10-21.md)
- [共同历史的影响分类与延迟刷新](../records/abi-history-effects-2026-10-22.md)
- [冻结表情动作权重](../records/abi-frozen-morph-motion-2026-10-27.md)
- [冻结骨骼动作采样](../records/abi-frozen-bone-motion-2026-10-27.md)
- [历史记录模式与统一系统设置](../records/abi-history-settings-2026-10-17.md)
- [原生插帧的输入几何与写入边界](../records/abi-curve-insertion-geometry-2026-10-22.md)
- [原生相机曲线导入、导出与烘焙](../records/abi-native-camera-motion-2026-10-19.md)
- [原生菜单共同历史迁移](../records/abi-native-menu-history-2026-10-20.md)
- [口型、眨眼与模型关键帧乘加共同历史](../records/abi-morph-model-menu-history-2026-10-20.md)
- [同模型重名轨道粘贴同步](../records/abi-main-6facf91-2026-10-28.md)
- [同步模型模式导出的相机构图修复](../records/abi-camera-export-sync-2026-10-18.md)
- [同步配件列表拖拽排序](../records/abi-accessory-order-sync-2026-10-18.md)
- [坐标显示共同历史验证](../records/abi-grid-display-2026-10-17.md)
- [小窗口渲染边界与全部表情重置](../records/abi-small-viewport-morph-reset-2026-10-19.md)
- [小键盘视图预设与共同历史](../records/abi-numpad-views-2026-10-18.md)
- [工程地面开关共同历史验证](../records/abi-floor-history-2026-10-21.md)
- [布局撤销历史 C++17 封装](../records/abi-layout-history-sdk-2026-10-24.md)
- [布局撤销历史](../records/abi-layout-history-2026-10-24.md)
- [帧线插删与骨骼关键帧粘贴](../records/abi-frame-lines-paste-2026-10-17.md)
- [普通插件编辑服务开放前的原生写入核对](../records/abi-native-writer-audit-2026-10-20.md)
- [普通旋转重置与原撤销环](../records/abi-unbound-rotation-2026-10-23.md)
- [普通编辑历史与原生 MME 备份通知](../records/abi-ordinary-edit-history-2026-10-19.md)
- [曲线原始兼容配置的堆故障现场](../records/abi-curve-heap-observation-2026-10-21.md)
- [曲线原生控件回调寿命与捕获验收](../records/abi-curve-native-control-lifetime-2026-10-21.md)
- [曲线原生插帧回调寿命](../records/abi-curve-subdivision-lifetime-2026-10-21.md)
- [曲线对比与相邻控制柄回调的会话保护](../records/abi-curve-comparison-lifetime-2026-10-21.md)
- [曲线帧号与播放状态查询的会话保护](../records/abi-curve-transport-query-lifetime-2026-10-21.md)
- [曲线文件选择期间的会话保护](../records/abi-curve-modal-lifetime-2026-10-20.md)
- [曲线普通采样的会话保护](../records/abi-curve-sampler-lifetime-2026-10-21.md)
- [曲线测试按构建配置注册](../records/abi-profile-curve-tests-2026-10-21.md)
- [曲线编辑器导航、快捷键与速度图修复](../records/abi-curve-timeline-2026-10-18.md)
- [曲线编辑器接入宿主共同历史](../records/abi-curve-external-history-2026-10-18.md)
- [曲线编辑器的原生构造与插件回调边界](../records/abi-curve-native-construction-2026-10-21.md)
- [曲线跳帧与播放写回调的会话保护](../records/abi-curve-transport-write-lifetime-2026-10-21.md)
- [根骨骼在 IK 后继承阶段的越界修复](../records/abi-bone-root-inheritance-2026-10-27.md)
- [模型 Toon 文件表共同历史](../records/abi-model-toon-history-2026-10-21.md)
- [模型 VMD 缩放与滚轮共同历史迁移](../records/abi-scale-wheel-2026-10-17.md)
- [模型关键帧混合粘贴](../records/abi-mixed-model-paste-2026-10-17.md)
- [模型排序共同历史与容量边界](../records/abi-model-order-history-2026-10-20.md)
- [模型曲线共同历史独立审查](../records/abi-model-curve-history-review-2026-10-18.md)
- [模型英文名称与备注共同历史](../records/abi-model-names-history-2026-10-21.md)
- [模型视图拖拽与滚轮的共同历史](../records/abi-model-viewport-2026-10-18.md)
- [模型轮廓粗细共同历史](../records/abi-model-outline-history-2026-10-20.md)
- [灯光与 Morph 滑杆共同历史迁移](../records/abi-light-morph-sliders-2026-10-17.md)
- [独立骨架姿态准备](../records/abi-bone-pose-preparation-2026-10-27.md)
- [相机、灯光帧线与自由曲线](../records/abi-global-frame-retime-2026-10-18.md)
- [相机单字段归零共同历史验证](../records/abi-camera-axis-reset-2026-10-17.md)
- [相机插值共同历史验证](../records/abi-camera-interpolation-2026-10-17.md)
- [相机数值输入共同历史验证](../records/abi-camera-numeric-input-2026-10-17.md)
- [相机旋转归零共同历史验证](../records/abi-camera-rotation-reset-2026-10-17.md)
- [相机父模型共同历史实现与验收记录](../records/abi-camera-parent-model-history-2026-10-21.md)
- [相机父骨骼下拉框的共同历史迁移计划](../records/abi-camera-parent-bone-plan-2026-10-21.md)
- [相机父骨骼共同历史实现与验收记录](../records/abi-camera-parent-bone-history-2026-10-21.md)
- [相机跟随共同历史](../records/abi-camera-follow-2026-10-19.md)
- [相机跟随开关共同历史方案](../records/abi-follow-toggle-plan-2026-10-18.md)
- [相机透视切换共同历史验证](../records/abi-camera-projection-2026-10-17.md)
- [相机零帧合并负载](../records/abi-camera-root-payload-2026-10-19.md)
- [相机面板文本共同历史验证](../records/abi-camera-text-input-2026-10-17.md)
- [离线骨骼曲线复制修复](../records/abi-detached-curve-copy-2026-10-26.md)
- [稀疏通道显式登记与共同历史](../records/abi-sparse-registration-2026-10-18.md)
- [纹理重载的资源版本与共同历史](../records/abi-texture-reload-history-2026-10-22.md)
- [绑定旋转重置的草稿与派生角同步](../records/abi-rotation-drafts-2026-10-23.md)
- [绑定骨骼整体重置的局部零位与草稿](../records/abi-pose-reset-2026-10-23.md)
- [编辑回调内的序列化器保护](../records/abi-edit-provider-guard-2026-10-20.md)
- [表情与显示关键帧粘贴](../records/abi-model-paste-2026-10-17.md)
- [表情曲线测试的模型槽初始化](../records/abi-morph-fixture-slots-2026-10-21.md)
- [表情输入测试夹具修正](../records/abi-morph-input-fixture-2026-10-20.md)
- [负帧共同历史注册阶段](../records/abi-negative-registration-history-2026-10-30.md)
- [负帧共同历史：模型注册通道恢复](../records/abi-negative-model-pose-2026-10-30.md)
- [负帧删除、粘贴与选区共同历史](../records/abi-negative-bound-commands-2026-10-30.md)
- [负数关键帧核心与集成](../records/abi-negative-frames-2026-10-24.md)
- [轮廓颜色共同历史](../records/abi-outline-color-history-2026-10-20.md)
- [通道滚动条的取消与计时器身份](../records/abi-curve-repeat-timer-2026-10-21.md)
- [配件设置接入共同历史](../records/abi-accessory-settings-2026-10-18.md)
- [长变换数值的前缀显示](../records/abi-transform-prefix-2026-10-23.md)
- [附件开关共同历史验证](../records/abi-accessory-flags-2026-10-17.md)
- [附件文本共同历史验证](../records/abi-accessory-text-input-2026-10-17.md)
- [非骨骼保形插帧](../records/abi-camera-subdivision-2026-10-18.md)
- [骨骼与表情曲线共同历史](../records/abi-model-curve-history-2026-10-18.md)
- [骨骼数值输入共同历史验证](../records/abi-bone-numeric-input-2026-10-17.md)
- [骨骼旋转归零共同历史验证](../records/abi-bone-rotation-reset-2026-10-17.md)

## 实现与验收依据

以下保留原总览中的实现、失败和限制记录；其中日期、版本和“当前”均属于原记录上下文，不能替代上方的当前推进范围。旧执行方式与任务指令不适用于本轮工作。

[2026-10-27 独立骨架姿态准备](../records/abi-bone-pose-preparation-2026-10-27.md)：内部 `BonePreparePosePrivate` 与原 `SetPhysicsMode` 共用来源选择和骨骼表情合成循环，私有入口隔离全局数学表，保留原入口的 fallback 与层级调度。双配置各 385 项准备检查、2,777 项上下文回归通过；原生表情、场景烘焙及两产品构建通过。完整工作区和公开帧仍待装配；main 阴影继续暂缓，正式 release 未覆盖。

[2026-10-27 根骨骼 IK 后继承修复](../records/abi-bone-root-inheritance-2026-10-27.md)：修复合法根骨骼在继承阶段读取 `boneTable[-1]` 的问题，复用原世界变换规则，保留非根和物理复制语义。旧实现专项 123 项失败，修复后双配置各 374 项通过；拖拽回归、完整配置场景烘焙及两产品构建通过。原始配置烘焙测试目标的既有链接问题已单独记录，未计通过。尚未开放完整独立姿态，main 阴影继续暂缓，正式 release 未覆盖。

[2026-10-27 冻结表情权重](../records/abi-frozen-morph-motion-2026-10-27.md)：内部 `morph_curve::SamplingState` 持有原生键和私有协调的自由曲线，源删除后可并发、无分配采样。专项 922 项、现有曲线 211 项、历史写入 3,572 项、注册 2,178 项、VMD 曲线 13,970 项及真实 PMX/PMM 生命周期验证通过，两产品构建通过。尚未开放表情 C ABI，也不含组/翻转展开、显示、层级或最终形变；main 无新提交，阴影继续暂缓，正式 release 未覆盖。

[2026-10-27 冻结骨骼动作](../records/abi-frozen-bone-motion-2026-10-27.md)：内部快照拥有原生关键帧、尺度和自由曲线，源删除后仍可并发采样模拟前通道。动作专项 973 项、自由曲线 632 项、原历史求值 194 项、复制 5,941 项及现有曲线回归通过；两产品构建通过。场景租约、完整求值和公开 C ABI 尚待接入，main 新阴影继续暂缓。

[2026-10-26 离线曲线复制修复](../records/abi-detached-curve-copy-2026-10-26.md)：为独立求值修复源作者被同步和分配失败丢失目标的问题，补两侧范围编辑拒绝及私有副本构造失败清理。复制专项 5,941 项、现有曲线与实际烘焙回归通过，两产品配置构建通过。未新增公开求值接口；main 新阴影继续暂缓，正式 release 未覆盖。

[长变换数值前缀](../records/abi-transform-prefix-2026-10-23.md)已同步 main 的目标框左对齐与非聚焦回到开头行为，保留输入提交及原始兼容配置。两套专项各 12,153／11,843 项、相邻数值与旋转回归及两个旧行为反例通过。三档字体和宽度只模拟布局，真实多屏 DPI 未验收；其余 ABI 缺项继续待实现。

[普通未绑定旋转重置](../records/abi-unbound-rotation-2026-10-23.md)已接入单骨原撤销环的准备后发布，修复未选显示骨漏快照与草稿重新提交；成功后局部更新派生角和目标文本。新专项及恢复运行各 6,597 项通过，三个旧入口反例成立，两产品和相邻回归通过。该批不代表全部本体共同历史迁移完成，公共 `mms.edit` 仍关闭。

2026-12-03 卡 F 在修改生产代码前停卡。普通初始化后的单骨回归覆盖主窗口及分离窗口，要求旋转轴复位、菜单 302 和旋转值 `12.5` 失焦提交都使旧环前进一槽、共同撤销深度保持 0。卡 F 对这三个入口要求旧环槽位与代次保持原值、共同历史记录本次编辑。两处断言的处理口径待确认。本轮逐文件核验了 75 份 SDK 头文件，实机迁移验收尚未运行。[现行断言](../../tests/native_unbound_rotation_checks.inc#L385) · 停卡收据（本地证据 `build/bone-single-card-f-20261203/stop-01/receipt.json`，未随本文发布）

#### 2026-12-03 · 卡 F 续，单选骨骼共同历史停卡

获准更新 `OrdinaryRuntime` 的两处历史预期后，完整配置 x64 Release 已接入单骨姿态节点 `Edit bone pose`。候选 EXE 的 SHA-256 为 `2036306e848b4a2740d462f28819ec3aedbc2e62f392c7c2c7116b73095a963c`。普通 PMX 专项分别观测到位置、缩放、数值对话框、位置轴复位、旋转输入和未勾选显示骨的菜单 302 产生六个节点；旧环槽号／槽代次全程为 0／0，无效与相同输入保住 Redo。卡 E 的 26 拍、预算和多选登记重开、B3 的 19 拍、原生历史 66 项、PMX／PMD 命令 495 的 30 槽绕回均通过。普通旋转专项在非输入桌面完成全部 10 组、6,814 项，涵盖九组旧环回退和更新后的普通初始化撤销／重做，系统退出码 0。首次驱动在第 180 秒终止，完整复跑耗时 349.3 秒。首次专项（本地证据 `build/bone-single-card-f-20261203/resume-01/unbound-rotation-01/receipt.json`，未随本文发布） · 完整专项（本地证据 `build/bone-single-card-f-20261203/resume-01/unbound-rotation-02/receipt.json`，未随本文发布） · 单骨节点（本地证据 `build/bone-single-card-f-20261203/resume-01/single-fixture-01/receipt.json`，未随本文发布） · 续卡总收据（本地证据 `build/bone-single-card-f-20261203/resume-01/verification.json`，未随本文发布）

缩放 X 设为 1.5，旋转 X 设为 30°，双击旋转 X 后控件显示 0°。双击前后分别用普通产品进程实际登记，帧 11 的四元数都为 `[0.258818984, 0, 0, 0.965925813]`。内部 Z 轴用例也记录到作者四元数分量为 −0.300706 时，面板角缓存为零、缩放变换待应用；双击后四元数与 Undo 深度 5 均保持原值。当前共同历史读回遇到待应用缩放时跳过面板刷新，轴复位随后用旧角度判为无变化。双击前登记（本地证据 `build/bone-single-card-f-20261203/resume-01/ui/before-reset-01/receipt.json`，未随本文发布） · 双击后登记（本地证据 `build/bone-single-card-f-20261203/resume-01/ui/after-reset-01/receipt.json`，未随本文发布） · 数值、缓存与深度（本地证据 `build/bone-single-card-f-20261203/resume-01/single-fixture-axis-01/console.log`，未随本文发布）

进程 38196 输出上述轴复位失败断言后，系统句柄返回 `0xC0000374`（堆损坏），已停卡。故障位置和堆损坏来源未定位。真实单骨编辑整套流程、单骨预算提示及该流程的独立 PMM 重开尚待通过。本轮保留了异常进程对应的可执行文件、用例源码哈希及非输入桌面日志。75 份 SDK 头文件与基线逐文件一致。系统退出码（本地证据 `build/bone-single-card-f-20261203/resume-01/single-fixture-axis-01/receipt.json`，未随本文发布） · 异常二进制清单（本地证据 `build/bone-single-card-f-20261203/resume-01/single-fixture-axis-01/binary/manifest.json`，未随本文发布） · SDK 比对（本地证据 `build/bone-single-card-f-20261203/resume-01/sdk-after.json`，未随本文发布）

#### 2026-12-03 · 卡 F2 两项定向修复通过，普通产品第 26 拍停卡

候选为完整 x64 Release，宿主 SHA-256 为 `b78b5ca038a3cec5cffccd14de15fb8d24c52595cfeeeda4cb673c323ee3da6f`。宿主在正常关闭时按原顺序显式释放插件管理器和共同历史。持有活跃 `Edit bone pose` 节点并直接调用 `std::exit(1)` 的 PMX 专项 PID 26852，系统句柄实取退出码 1。含 `NativeSignedDeleteBudgetChecks` 的删除预算专项 139,662 项通过，退出码 0。定向退出（本地证据 `build/bone-single-card-f-20261203/final-01/live-node-exit/receipt.json`，未随本文发布） · 删除预算（本地证据 `build/bone-single-card-f-20261203/final-01/delete-budget/receipt.json`，未随本文发布）

普通模式下，缩放待应用时单骨姿态读数单独刷新。实测缩放 X 为 1.5、`transformsApplied=0` 时，Z 角缓存为 35°，双击后 `quatZ=0`，共同撤销深度从 5 增至 6，撤销精确恢复。输入 0 归零以及将 X 改为 20° 并保留 Z 的 35° 均通过，旧环槽号／代次保持 0／0。普通产品单骨编辑需 574 字节、试验预算为 256 字节时，编辑生效，撤销按钮禁用，并显示统一预算提示。角缓存与节点深度（本地证据 `build/bone-single-card-f-20261203/final-01/single-fixture/console.log`，未随本文发布） · 单骨预算收据（本地证据 `build/bone-single-card-f-20261203/final-01/single-budget/receipt.json`，未随本文发布） · 窗口截图（本地证据 `build/bone-single-card-f-20261203/final-01/single-budget/budget-client.png`，未随本文发布）

普通产品 PID 37620 的前 25 拍通过，包括双击旋转 X 及其撤销／重做。第 26 拍在零刚体模型上执行菜单 273，驱动期望位置 X/Y、旋转 X、缩放 X 仍显示 (7, 3, 30°, 1.5)，2,008 毫秒后四框均为 `-----`，撤销和重做均启用，宿主自然退出 0。命令 273 清空选择标记后调用 `PostLanguageSweep`，空选择令 `selectedBone` 变为 −1；该操作无法建立驱动所需的“显示骨仍有效、选择标记为空”状态。PMX 专项已在该状态下通过菜单 302，普通产品流程停在发送 302 之前。后续交错编辑、独立 PMM 重开以及卡 E、B3、原生历史 66 项、495 绕回、普通旋转和三个姿态专项均未在 F2 候选上复跑。75 份 SDK 头文件、两份历史证据目录全部 1,177 个文件逐文件一致。失败拍与对应源码（本地证据 `build/bone-single-card-f-20261203/final-01/single-edit/stop.json`，未随本文发布） · F2 总收据（本地证据 `build/bone-single-card-f-20261203/final-01/verification.json`，未随本文发布）

#### 2026-12-03 · 卡 F3 单骨共同历史实机验收通过

卡 F3 复用 F2 完整配置 x64 Release，宿主 SHA-256 为 `b78b5ca038a3cec5cffccd14de15fb8d24c52595cfeeeda4cb673c323ee3da6f`。普通产品通过 61 拍实测。模型 B 单选骨骼在缩放 X 为 1.5、旋转 X 为 30° 时执行菜单 302，旋转归零且缩放保留。一次撤销恢复 30°，再撤销即回到上一个旋转编辑；两次重做按原顺序恢复。菜单 273 清空选区后四框显示 `-----`，此时执行 302 为 NoOp，重选后原有 Redo 仍可重放。“显示骨有效但选择标记为空”的独立状态由 PMX 单骨专项和普通初始化旋转专项覆盖。普通产品逐拍收据（本地证据 `build/bone-single-card-f-20261203/final-02/single-edit/receipt.json`，未随本文发布） · PMX 专项（本地证据 `build/bone-single-card-f-20261203/final-02/single-fixture/receipt.json`，未随本文发布） · 普通旋转专项（本地证据 `build/bone-single-card-f-20261203/final-02/unbound-rotation/receipt.json`，未随本文发布）

单选面板提交、数值对话框、双击轴复位与多选编辑、骨骼登记交错时，两模型的按钮及登记轨道逐拍吻合。PID 38688 保存 PMM，独立进程 5720 重开至第 11 帧，B 的 X/Y 位移、X 旋转与 X 缩放分别为 7、3、30°、1.5，A 两根骨骼的 X/Y 位移均为 4、2；两模型重开时均不能撤销或重做。单骨编辑在 256 字节预算下需要 574 字节，编辑生效，窗口显示不可撤销提示。保存与重开（本地证据 `build/bone-single-card-f-20261203/final-02/single-edit/receipt.json`，未随本文发布） · 单骨预算（本地证据 `build/bone-single-card-f-20261203/final-02/single-budget/receipt.json`，未随本文发布） · 提示截图（本地证据 `build/bone-single-card-f-20261203/final-02/single-budget/budget-client.png`，未随本文发布）

同包通过删除预算 139,662 项、普通旋转 6,814 项、姿态轴 8,303 项、数值 450 项、命令 7,928 项、卡 E 26 拍及多选 PMX 专项、B3 19 拍、原生历史 66 项、PMX／PMD 命令 495 的 30 槽绕回。15 组验收共启动 17 个非输入桌面进程，16 个正向进程自然退出 0，持有活跃历史节点直接退出的专项按预期返回 1，均由系统进程句柄核验。原三份留档的 1,569 个文件及 75 份 SDK 头文件逐文件一致，冻结 27 头／15 服务哈希保持 `9f2ef8d221e3fb76066046f1d4256b0eaa45088d58b5203ace4d2c0b94ccc7fe`。F3 总收据（本地证据 `build/bone-single-card-f-20261203/final-02/verification.json`，未随本文发布） · 验收后哈希（本地证据 `build/bone-single-card-f-20261203/final-02/pin-after.json`，未随本文发布）

同批附件协调使用私有 `HistoryChange::PrepareInitial(SharedHistory&, bool record, ...)` 传递真实记录意图；默认委托原 `Prepare`，组合及 VMD 包装继续转发。它不改变公共 C ABI。父绑定、HUD、登记和粘贴区分逻辑历史值与可信求值后的实际值。模型及附件删除的方向快照与原保活、身份及资源证明共同准备，最终发布期间不分配。父绑定及删除 6,266 项、HUD 核心 5,711 项、相邻历史十组共 95,042 项通过；精确范围及保留的失败证据见[本轮记录](../records/abi-geometry-history-2026-10-22.md)。

[共同历史影响分类](../records/abi-history-effects-2026-10-22.md)已接入原历史及延迟 UI 队列，纯视口和 None 的本地、原 DLL 撤销重做不再建立场景 mutation、启停顶层窗或无条件通知曲线变化。随后[补齐排序夹具的有效父骨骼](../records/abi-model-order-fixture-2026-10-22.md)，原排序断言及 5,573 项通过，生产代码不变。[实际纹理重载 278](../records/abi-texture-reload-history-2026-10-22.md)现已接入前后资源保活、一次发布及同一轻量刷新；专项 16,276 项、相邻资源与历史检查及既有 21 组 ABI 回归通过。第三方 hook 私有登记、其他原生写入和完整 ABI 仍未完成，普通 `mms.edit` 保持关闭。

[模型轮廓粗细](../records/abi-model-outline-history-2026-10-20.md)已接入共同历史绑定宿主，覆盖实际 646 文本、647 滑杆、精确原位还原、窗口关闭、删除恢复及混合插件事务。最终底层和真实控件专项共 6,493 项通过；随后接入[轮廓颜色](../records/abi-outline-color-history-2026-10-20.md)的 PMD 资源恢复及实际菜单 286。普通公共 `mms.edit` 仍关闭，其他模型资源编辑继续列为未完成。

[模型英文名称及备注](../records/abi-model-names-history-2026-10-21.md)随后接入菜单 259 的私有草稿和一次显式事务，名称专项 9,514 项、保存专项 11,634 项及真实 PMX／PMD 工程保存重开通过。标准短字段保持，完整备注使用独立 MMS 记录；损坏原始备注和非零 Unicode 尾数据按语言保留源模型内容。已保留物理对象的[混合成员交换](../records/abi-physics-exchange-2026-10-21.md)及私有 ImportScene 的[首次替换候选](../records/abi-physics-first-replacement-2026-10-21.md)均已实现，随后整合到下述模型物理资源版本。准备阶段的实时数组扩容已按[存储修复记录](../records/abi-physics-transition-storage-2026-10-21.md)改为私有存储。

[模型 Toon 文件表](../records/abi-model-toon-history-2026-10-21.md)已接入菜单 261 的 Unicode 私有草稿、真实纹理保活与缓存原子发布。11,062 项、真实 D3DX 两种模式重放和满 100 字节 CP932 导入通过。DX9 纹理与效果颜色使用同一解析规则；可选 DX12 源文件启用编译通过，正式产物仍为 Win7 CPU 基线。全局 278 的宿主资源版本已按上述记录实现；261 缺失旧缓存及外部渲染器的资源版本仍有限制，普通 `mms.edit` 继续关闭。

[口型、眨眼和模型乘加](../records/abi-morph-model-menu-history-2026-10-20.md)补齐 225、227、251、252 的受控共同历史。新增两组专项共 3,567 项、相关既有历史六组 18,457 项通过。随机结果只生成一次，键、作者层、缩放和未登记姿态在同一事务中处理。普通编辑服务继续关闭。

[曲线模态生命周期](../records/abi-curve-modal-lifetime-2026-10-20.md)修复文件选择期间销毁或替换编辑器后的悬空访问。原批次完整编辑器 2,538 项、真实 PMX／PMD 原名／改名宿主及最终保存 419 项通过。随后[统一来源读取、历史查询及标签回调的会话保护](../records/abi-curve-source-lifetime-2026-10-21.md)：共享会话版本覆盖闭包复制、调用和释放中的重入，旧调用不写入新会话。完整配置来源专项 2,463 项、motion 专项 278 项和编辑器全集 5,001 项通过，两套产品构建通过。运行继承 `Default` 桌面，显示由夹具控制，不是隔离、IME 或多 DPI 验收。比较模式及相邻控制开关由[后续批次](../records/abi-curve-comparison-lifetime-2026-10-21.md)接入；帧与播放控制、`subdivide`、`Channel.sample` 仍待统一，正式 release 未更新。

普通 `mms.edit` 仍未开放。[原生写入审计](../records/abi-native-writer-audit-2026-10-20.md)确认部分旧命令既未迁移也未被统一拦截，早期“所有其余入口关闭”的描述不能作为保护保证。下一批继续迁移这些实际写入入口。

[小窗口边界与全部表情重置](../records/abi-small-viewport-morph-reset-2026-10-19.md)补齐一次表情重置调整、采样退出的真实布局恢复、设备恢复尾部再次失效及浮动窗口烘焙输入保护，视口缩放／捕获 411 项通过。该页和下列旧批摘要保留当时结果；滑杆的最新实现、人工复验范围及早期严格失败以本轮记录为准。

[普通编辑历史与 MME 备份通知](../records/abi-ordinary-edit-history-2026-10-19.md)补齐审查第 11、13、14、15 项；完整配置 15 组不同回归、原版兼容 11 组通过。MME 的通知与已有 EMM 清理已实现，真实保存消费和立即退出仍未完成。未扩大普通公共编辑 ABI。

[完整跟随开关](../records/abi-camera-follow-2026-10-19.md)现已接通主窗口、浮动窗口及菜单，保留复合采样、两种历史模式和实际对象保活计费。专项 10,918 项、完整原生历史 274,832 项、真实 PMX/PMD 宿主及两种配置最终整合通过；普通 `mms.edit` 继续关闭。

[原生相机导入、导出和烘焙](../records/abi-native-camera-motion-2026-10-19.md)修复审查第 9、10 项，保留合法交叉／端点 X、稀疏标准记录及原始控制字节，局部烘焙保持范围外和未选通道。专项 63,112 项、原生历史 274,832 项、完整配置 11 组及原始配置 7 组整合通过；真实 PMX／PMD 窗口入口和正式程序改名检查通过。公共动画 ABI 尚未开放。

[相机零帧合并](../records/abi-camera-root-payload-2026-10-19.md)补齐父模型、父骨骼及距离／FOV 的控制柄，普通和共同历史入口一致。完整帧线整合 37,820 项、两种配置的普通负载专项及原始配置读写通过；文件格式与原生采样保持。

随后同步[配件列表拖拽排序](../records/abi-accessory-order-sync-2026-10-18.md)。三语言拖拽、取消、失败回滚及 PMM 往返通过。该批暂时禁用共同历史下的排序；现已按下述配件设置迁移开放。

[配件设置](../records/abi-accessory-settings-2026-10-18.md)已将顺序、名称和绘制分界合为一次共同历史显式提交。专项 8,819 项及三语言真实宿主通过，补齐时间轴缓存、场景名称快照及元数据不重置物理。共同历史累计 208,941 项；普通公共 `mms.edit` 仍关闭。

[曲线编辑器](../records/abi-curve-timeline-2026-10-18.md)补齐顶部刻度同步主时间轴和视图、激活窗口快捷键及长区间速度图。[非骨骼保形插帧](../records/abi-camera-subdivision-2026-10-18.md)保留相机原生求值，独立 PMM 片段支持重载和时间域映射。[VMD 兼容检查](../records/abi-curve-vmd-compat-2026-10-18.md)补上旧 VMD1 相机记录分支，固定原生六通道读写结果。

随后将[五类全局曲线及窗口撤销](../records/abi-curve-external-history-2026-10-18.md)接入共同历史。曲线写入和窗口读取 VMD 都是一次显式提交，窗口撤销直接遍历宿主队列。原始作者数据、当前帧局部求值、后续选区和提交焦点均已验证；十一组整合通过，共同历史 212,918 项，原版兼容四组仍通过。[模型骨骼、表情及显示／IK 窗口](../records/abi-model-curve-history-2026-10-18.md)随后完成受控迁移。公共 `mms.edit` 继续关闭。

[工程地面开关 285](../records/abi-floor-history-2026-10-21.md)已把原始工程字节与实际 Bullet 碰撞标志作为同一 Adjustment 发布和恢复。来源先验证当前世界成员及独立 ray UID，短候选另冻结步进和成员顺序；发布不步进或重置物理。地面专项 1,370 项、物理模式 1,901 项和背景 1,463 项通过，含下一次实际 CPU 步与原生路径对照。原始兼容仍保留旧入口，公共编辑服务和正式 release 未更新。

[曲线写入及历史遍历](../records/abi-curve-write-lifetime-2026-10-21.md)随后统一到同一会话保护。稳定指针节点使本地撤销在回调拒绝、异常及分配失败时保留原栈；成功后先转交已准备节点，再读取规范数据，读取失败不重复提交。两套配置写入专项各 3,259 项、来源专项各 2,463 项、motion 各 278 项和编辑器全集各 8,222 项通过。其余帧与播放控制等回调仍需迁移，未开放普通公共编辑服务。

[选择读写回调](../records/abi-curve-selection-lifetime-2026-10-21.md)也已统一保护复制、调用和释放中的会话失效，参数由调用私有保留，返回后重新取得当前通道。local Undo/Redo 各发布一次选择。两套配置选择专项各 5,158 项、编辑器全集各 13,380 项通过；2 与 100,000 键各 8 次稳定空选择时钟的夹具分配均为 0，不能扩展为全部回调无分配或速度提升。帧与播放控制、subdivide 和采样仍待统一。

[比较模式与相邻控制开关](../records/abi-curve-comparison-lifetime-2026-10-21.md)已接入同一会话保护。区间筛选先准备私有显示集合，宿主接受后才一起发布模式与显示标记；拒绝或异常保持原状态及历史，成功后的界面故障不重复提交。相邻控制开关正常返回 false 仍提交一次不联动的编辑，异常则拒绝编辑。两套配置专项各 2,674 项、编辑器全集各 16,054 项通过。本批不改变 VMD 格式、原生控制点规则或普通编辑服务的开放范围。

[相机父骨骼下拉框 450](../records/abi-camera-parent-bone-history-2026-10-21.md)已按 Adjustment 接入共同历史，保留独立相机参数、模型姿态和原始字段。来源在草稿读取前固定，捕获只授权实际控件；列表按 item data 同步，稳定 4000 骨读回不分配、不写列表。父骨骼专项 2,367 项及相邻八组共 90,849 项通过，两套产品构建通过；标准 PMM prefix 只改变既有四字节字段。未新增完整工程重开或 GPU 验收，普通编辑服务及正式 release 未更新。

[相机父模型下拉框 449](../records/abi-camera-parent-model-history-2026-10-21.md)随后接入 Adjustment。父模型改变时，骨索引作为同一绑定对重放；解除附着结果只采样一次，其他未变姿态保留。最终专项 6,332 项、450 及相邻八组共 97,214 项通过，包含真实删除、登记交错及复审发现的两种列表恢复。普通读回与严格编辑授权分开，末次读取后重排也会重验实际选中身份。两套产品构建通过，普通编辑服务及正式 release 未更新。

[帧号和播放状态查询](../records/abi-curve-transport-query-lifetime-2026-10-21.md)已接入同一会话保护，缓存仅用于显示，失败查询不授权导航；先查询再借用轨道或绘制资源，非法帧号不进入整数转换。两套配置查询专项各 8,566 项、完整配置全集 24,620 项通过。原始兼容全集出现 `0xC0000374` 堆损坏，虽比较专项单独通过，根因及全集验收仍未完成。`seek`、`setPlaying` 写回调、`subdivide`、一般 `Channel.sample` 及真实播放停止的重复求值仍需处理，普通公共编辑服务与正式 release 未更新。

[原生构造边界](../records/abi-curve-native-construction-2026-10-21.md)现将全部初始 provider 推迟到外层 `CreateWindowExW` 返回后，构造期消息不再进入 provider，原生控件维护仍进入原窗口过程，来源通知保留并合并唤醒。真实创建返回钩子、126 组初始退役及必要子控件创建失败均通过；两套配置最终构造专项各 1,627 项、编辑器全集各 26,667 项通过。冻结产物的独立调试仍重现堆损坏；外部扩展限制的反向对照也失败，故障尚未归因，不能关闭。

[分段控件和通道滚动条](../records/abi-curve-native-control-lifetime-2026-10-21.md)进一步保护原生消息中同步销毁及同 HWND 更换 State，捕获转移后不再启动旧拖动。两套配置专项各 756 项、完整配置曲线全集 26,667 项通过；原始兼容全集仍退出 `0xC0000374`，整体堆故障继续诊断。数字拖动、主题辅助和同 State 跨 Session 的输入连续性不属于本批完成范围。

随后[跳帧与播放写回调](../records/abi-curve-transport-write-lifetime-2026-10-21.md)接入闭包复制、执行及最终释放的会话保护。关键帧点击重新取得轨道，同窗口重开先取消旧手势；异常及成功后显示失败均不重试可能已生效的写回调。两套配置专项各 2,628 项、最终曲线全集各 29,295 项通过，两套产品构建及 PE 基线核对通过。相邻查询曾有一次替换会话编辑断言失败，追加诊断后未重现，仍未归因；不能用后续通过关闭它或既有堆损坏。

[滚动条计时器身份](../records/abi-curve-repeat-timer-2026-10-21.md)再修正取消后重启计时、同 State 新手势被旧回调覆盖及旧消息跨手势执行。每手势独立 ID、精确取消和重复捕获保护保持 400/60 ms，最终两套配置专项各 1,705 项、控件全集各 2,459 项通过。`subdivide`、一般 `Channel.sample`、数字拖动、主题辅助及真实停止求值仍待迁移，普通公共编辑服务和正式 release 未更新。

[全局删键与相机 HUD](../records/abi-global-delete-hud-2026-10-19.md)补齐五族及多附件原子删除、六轴完整手势和取消所有权。完整配置 18 组、原始兼容配置 16 组通过，共同历史累计 283,180 项。原有 VMD/PMM 格式与普通重定时保持，公共编辑服务仍关闭。


2026-11-18 补充：[正负帧拖动 PMM 往返](../records/abi-legacy-timeline-history-gap-2026-11-18.md)在真实隐藏宿主覆盖七类轨道、正负播放头和两轮保存重开，并修复新载入 PMX 未激活骨骼游标导致的误拒绝。普通共同历史、跨零转换及更广工程场景仍未完成；详见对应证据归档。

### 相机原生曲线复制保留编辑数据

当原生关键帧已能表达相机播放时，宿主仍保留曲线编辑器的勾选状态、分组和集合。复制使用这份编辑数据，撤销重做可恢复它，原生轨道继续负责播放。额外编辑数据沿用现有的会话历史和 PMM 编码范围。

相同复制专项在改动前失败，修复后通过 62554 项检查。曲线宿主、旧插件场景历史和实际 MME 工程回归通过。负帧粘贴撤销及相机 PMM 恢复作者状态仍触发基线已有断言。见验证记录（本地证据 `build/legacy-memory-contract/camera-authoring-metadata/summary.json`，未随本文发布）。

### 相机原生曲线刷新与负帧粘贴历史验证

相机原生关键帧值改变时，只保存编辑状态的轨道同步读取新的原生斜率。保形插帧保留第 0 帧控制字节。专项覆盖原生曲线稀疏导出和真正的稀疏作者曲线写入 PMM 扩展、载入后保持数据。

负帧粘贴夹具接入命令所需的隐藏窗口，并单独选择同名骨骼的第二个匹配项。实际撤销、重做及跨模型粘贴共 622 项通过。完整历史套件在工作区临时目录下通过导入阶段，随后在原生历史命令中发生访问冲突。见验证记录（本地证据 `build/legacy-memory-contract/camera-native-reconcile/summary.json`，未随本文发布）。
