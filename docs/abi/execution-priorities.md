# ABI 需求执行顺序与优先级

[功能总览](README.md) · [完整需求清单](remaining.md) · [实现与验收记录](../PLUGIN_ABI_IMPLEMENTATION.md) · [main 日常操作](main-parity.md)

本页将用户要求的“对照需求实现目录推进”落到每个需求。现有44项、13个父目标和全部历史证据保留。优先级是执行顺序，不改变需求范围、验收标准或已知错误的阻塞性质。

## 从目录到代码

每轮依次核对：功能总览 → 所属功能页 → remaining.md / requirements.json 的需求ID → PLUGIN_ABI_IMPLEMENTATION.md 与正式SDK → 当前生产代码入口 → 最新验收证据。历史记录和文档中的旧指令仅作证据。状态冲突时核对源码、实际构建和运行记录，记录冲突，不凭文件更新时间选择“通过”。

机器索引为 requirement-priorities.json（本地证据，未随本文发布）。它只维护优先级和映射；完成状态、依赖和验收标准继续读取 requirements.json，避免两份状态互相漂移。sources 是定位线索，不代表每条路径均为代码或已完成验证。新发现需求先排重，明确挂到既有ID或经范围核对新增ID，并同步本索引。

## 优先级和就绪规则

在 [mmd_plugin.h 目标](mmd-plugin-goal.md)下同步审查现有原生 ABI。每轮从所涉操作检查普通插件能否只用公开服务完成，核实已有组合和宿主行为。发现的缺口按下列风险等级并入相应需求，允许本窗口自主补齐和验证。首轮复核曲线手柄与独立参数编辑，随后核对时间轴选区建立及移动。见[进度清单](mmd-plugin-work-status.json)的“主动审查 ABI 能力”。

旧 MMD 插件的坐标写入按[全量映射目标](mmd-plugin-goal.md)执行。将 ABI-05 中 UI-01 至 UI-07 与该操作直接相关的能力作为转发前置，先验证通用组件、几何、输入和事务，再接入对应旧版操作。先用时间轴和插值编辑区做端到端验证，保留其他映射和原版对照要求。

- **P0**：已开放功能的崩溃、数据丢失、错误编辑、加载保存恢复失败、用户已报告的渲染/交互错误及明显性能退步；严重历史失败优先取证，但不虚构已确认根因。
- **P1**：main日常替代完整操作、用户明确新增的近期插件闭环、必要兼容/可见/性能验收，以及随实现进行的文档映射。
- **P2**：其余ABI新增能力、公共服务和设计提案。按真实依赖分阶段实施，不因近期候选版通过而从总目标删除。

已验收项不因P0标签重新执行。任何需求出现已开放功能缺陷，都拆P0子步骤；父项是P2也不降低缺陷优先级。SYNC-01中的阴影、AA、透明排序和性能问题单列P0，不能藏在P1父项下。

选择顺序为：最高优先级且依赖满足的未验收步骤 → 同级优先数据安全/崩溃、错误编辑与恢复、渲染交互和性能 → 真实影响与最早进入队列时间。同级独立线可并行；文件、共享构建、GPU和桌面资源必须协调。父目标的整体发布依赖不自动锁住所有子步骤。

P0外部阻塞时记录阻塞证据和解除条件，继续其他就绪任务；不自动关闭用户程序、代答审批或等待无关新服务。P2若是P0/P1的必要前置，只提升实际所需的最小步骤并记录因果，不能借此扩展整个模块。

## 候选版推进顺序

1. **P0 数据与稳定性。** 先处理真实 MME 复现的 PMM／EMM 跨快照保存。分别追踪普通后台保存、另存、增量与定时备份的风险和证据。需要提供者或用户决策时写明解除条件。
2. **P0 画面和实时性能。** 固定版本、场景、相机、GPU 与设置。分别验收前台 AA／排序／阴影画面及交错采样性能。静态阴影恢复复用原证据，前台不可用时推进独立就绪项。
   - **渲染提交与物理步进双线程化（定向通过，联动 REN-02 / CMP-03）：** DXFX12 重渲染或 GPU 忙推迟呈现时，不再阻断固定步物理推进；将渲染耗时/Fence 等待与物理追赶债务（`budgetDebtSeconds`）分离；DX12 `ExecuteCommandLists` / `Signal` / `Present` 交由专用提交线程与 UI 主线程固定步物理并行执行，零 SDK ABI 改动，保留 `MMS_ASYNC_RENDER_SUBMIT=0` 同步对照开关。已通过 `output_time`、`hybrid_physics_backend`、`playback_timing_tests`（含 `ShouldSkipForDebt` 与 `Dx12RenderSubmitWorker` 单测）及 `dx12_four_view_step` 双模式（异步 4/4、同步 2/2）定向回归。
3. **P1 固定候选并跑完整操作。** 从当前源码构建 ABI Release 并与指定 main 一起冻结，完成打开、编辑、保存、重开和导出。以[候选版验收表](candidate-acceptance.md)的剩余动作组织十组验收。固定候选可与 P0 保存工作并行。
4. **P1 插件与平台。** EDIT-02 的普通启动编辑事务已放行。后续插件专项与真实设备按各自的验收范围跟踪。H1U 总收据（本地证据 `build/edit02-prod-h1u-20261205/verification.json`，未随本文发布）
5. **P2 ABI扩展**：按求值/编辑基础、动画/UI/数据、计算/绑定/仿真、渲染/烘焙等实际依赖推进。具体顺序以子步骤就绪为准，不以整个父模块完成为前提。

这是下一安全边界的选题规则，不撤销正在进行的文件所有权、审批或有效验证。完成一个有界阶段后回到全局队列，不自动续做同模块下一依赖。连续两轮无新增证据时，必须说明假设、证据缺口并改换方法或登记阻塞；不能计为完成。

## 每个执行步骤必须明确

2026-12-01 的有界 P0 批次为 `UI-01 / UI-VIEWPORT-RESIZE-PREVIEW-01`：拖动布局时保留 GPU 画面。三个后端的实际窗口像素、正常退出与不抢前台检查通过，真实 MME 普通启动的模型删除、撤销重做、保存重开通过。公开 SDK 头和版本未因本批调整，UI-01 父项仍为部分实现。默认侧栏整套回归另在表情强制粘贴断言停止，未将它计为通过。见[本批记录](../development/viewport-resize-preview.md)和完整验证结果（本地证据 `build/viewport-resize-preview-20261130/verification.json`，未随本文发布）。

按用户本次更新的目标，下一就绪批次优先清理旧插件私有特判及旧特判分发包，仅保留语言解限的最小补丁；兼容能力继续收口为原生 ABI 与 MMDFacade 通用投影。清理须可撤销，不修改外部稳定部署目录，旧特判包不再作为通用兼容的验收参照。

`FACADE-RETIRE-01` 已完成其中的 AIN 私有补丁退役：撤下三个旧包和专用注入器，保留仅两处指纹门禁修改的语言工具。9 项文件事务、3 项通用快照契约、真实 MME 冷热运行及原件恢复验证通过。[本批范围及证据](facade-private-patch-retirement.md)。下一阶段核对 Facade 镜像生产方与原生业务 ABI 的边界，并处理原版外部客户端发现、根地址和 UI 语义的通用缺口；其他专门配置也须审计。完整架构和原版 AIN 动作闭环尚未完成，不能用旧补丁的成功记录代替。

`FACADE-NATIVE-FLAGS-01` 随后建立了同一 Facade DLL 的标准原生客户端生命周期，并把 11 个只读开关改为消费 `mms.scene` 1.0。普通宿主、原版 MME、独立原生读者及参考头旧 getter 的冷热比较通过，服务不可用时不回退宿主字段。公开 SDK 未改，完整镜像和外部发现仍未完成。[范围及证据](facade-native-editor-flags.md)。下一就绪批次选择有真实消费者的场景／对象读取及事务通路，不能把此小范围迁移计为完整分层完成。

`FACADE-NATIVE-ATTACHMENT-01` 已完成实时枚举、当前附件父关系的公开 1.0 读取和 Facade 转译；该批只读对照通过、普通历史失败的记录均保留。[历史实现与边界](facade-native-attachments.md)。后续 `accessory-attachment-edit-20261201` 已将普通父模型／骨骼 UI 接入共同历史，并在唯一 `mms.scene.edit` 1.0 开放稳定 ID 完整父关系写入。最终真实原生编辑冷暖各 48 步／94 条观测、原版 MME＋legacy 读者的普通 400／401 和同工程重载通过；原生报告追加了公开父模型删除、两次恢复及旧父绑定历史跨删除回放。父稳定 ID 不变、generation 3→6→8、原附件 generation 4 保留；只对期望副本中的精确父引用刷新代次，其余键载荷与原始 NoOp 比较保持精确。未注册父关系经 Save As／Open 保留，该单项批次未验收跨保存完整键载荷，后续卡 D 的双附件实测见下；NoOp 和 ExplicitCommit 在 recordAdjustments=false 下的语义有独立证据。[当前编辑闭环](accessory-attachment-edit.md)。此后卡 C 已完成内置桥的别名碰撞消解；完整虚拟投影继续单列，不得以测试绑定替代生产接线，不得将 BIND 快照冒充 live pose 或将枚举 revision 冒充全通道版本；任意 legacy raw 写回及整体兼容覆盖均未因此完成。

`FACADE-OBJECT-IDENTITY-GUARD-01` 的 12 月 1 日守卫先阻断地址猜测，再检查每帧的别名集合。12 月 3 日卡 C 已接通现代 Facade 的唯一 32 位对象别名。两个模型和一个附件的旧号相同时，内置桥可以在同帧登记、绘制与反查三者；同槽重建会换号。classic 和显式外部原版 MMHack 仍用原有编号。8 项 CPU 契约及普通宿主／原版 MME 的增删、保存、独立重开实跑通过。受控父绑定写回正例 19 步及 8 类拒绝用例也通过，13 个正式宿主均由系统句柄读到自然退出码 0。外部原 MMHack 的完整虚拟资源替代继续单列。卡 C 独立收据（本地证据 `build/facade-alias-card-c-20261203/verification.json`，未随本文发布） · [卡 C 范围与实测](facade-object-identity-guard.md) · [附件完整集合守卫](facade-attachment-cohort.md)

2026-12-01 的 `facade-parent-write-20261201` 已验证受控旧命令父字段写回：唯一 `mms.scene.edit` 1.0 为72字节，batch@56／readEditSource@64；借用来源不放宽真实命令／任务的Origin门禁。批次513、Manager375、Facade codec3,050、普通初始化来源链932及既有父绑定6,690／普通128项通过，五类下游及patch随宿主构建、PhysX／PPF smoke通过。最终positive-03的真实19步覆盖双附件owned回调单节点、普通400／401、NoOp、保存重开、原版MME，以及437删除和两次恢复／旧batch回放；父与骨稳定ID、完整child引用保留，model generation8→12→14，5／1条原键仅在期望副本中替换精确旧父ref，其余字节和原NoOp全memcmp不变，不重checkpoint/K/seek。八类负测分别取negative-01前五项与negative-03后三项，negative-01整体失败保留。前述56字节单项批次继续作为历史；当日仍待实际普通最终admission失效注入和完整跨保存键载荷比较，513组件机制与932普通接线不可代替该注入。follow_model／follow_bone维持部分实现，其他raw字段和完整身份迁移继续排队，不上调全部coverage或整个goal完成状态。[当前范围及证据](facade-parent-write.md)，该批最终汇总与候选分发见 verification.json（本地证据 `build/facade-parent-write-20261201/verification.json`，未随本文发布）。

**2026-12-03 · EDIT-02 卡 D 的两项后台验收已通过。** 普通宿主在最终发布前分别使来源许可、场景代次、当前帧、历史基线和投影视图失效，五项均整批返回 `MMS_E_STALE`。两个附件、6 条登记键、dirty 与历史均保留，原有 Redo 实际重放成功。普通 Save As 后用独立进程 Open，6 条键共 672 字节按精确父身份与代次契约全量比对通过，两条未注册的当前父关系均恢复，`crossReloadKeyBytesCompared=true`。卡 C 的 8 项 CPU 契约、普通宿主与原版 MME 的对象增删和重开、既有父绑定 19 步正例及 8 类拒绝用例均通过。20 个正式宿主的系统句柄退出码均为 0。75 份 SDK 头文件逐文件核对一致。受控写回仍限于 `follow_model`、`follow_bone`。[实测范围](facade-parent-write.md) · 独立总收据（本地证据 `build/facade-parent-card-d-20261203/verification.json`，未随本文发布）

需求ID及所属功能页、优先级及理由、当前生产入口/符号与文件、证据缺口、真实前置条件、允许改动范围、可验收操作、成功与失败分支、配置/设备要求、停止条件、负责人及文件占用、结果证据和下一步。

每次只承诺一个有界成果，如“错误恢复后可重开原工程”，不能用“继续优化某模块”代替。测试围绕行为和风险选择；已有有效结果在代码/配置/假设未变时复用。检查数量仅作证据，不作功能完成率。

## 44项默认优先级

表中的默认级别与上面的P0缺陷覆盖规则共同生效。当前状态实时查完整需求清单，不在本表重复。

| ID | 默认 | 需求与功能入口 | 排序理由 |
| --- | --- | --- | --- |
| REC-01 | P0 | [错误处理中的重置再次抛异常](project.md) | 重置异常涉及场景安全；已有验收仅在新回归时重开 |
| REC-02 | P0 | [V1附件替代文件失败恢复](project.md) | 附件失败恢复涉及保存安全；已有验收仅在新回归时重开 |
| REC-03 | P0 | [统一错误反馈及明确恢复入口](project.md) | 已开放加载流程的错误反馈和恢复安全 |
| REC-04 | P1 | [根目录迁移后的模型及效果自动配对](project.md) | 用户要求的资源迁移完整操作；具体效果提供者依赖单列 |
| SAVE-01 | P0 | [旧版本保留链的硬中断恢复](project.md) | 持久数据与中断恢复安全；按未验收边界逐步收口 |
| SAVE-02 | P2 | [新EMM与工程快照一致的保存完成语义](project.md) | 新增同快照保证；现有保存错误另按P0处理 |
| VAL-01 | P1 | [修改验证矩阵及初始化异常根因](host.md) | 随每个实现步骤配套验收；历史严重失败按P0取证 |
| DOC-01 | P1 | [全部需求候选逐条排重核证](host.md) | 与实现并行排重映射，不等待全文穷尽才开发 |
| HIS-01 | P2 | [正负跨零删除粘贴及零帧基准](history.md) | 跨零扩展；已开放删除或撤销错误升P0 |
| HIS-02 | P2 | [负帧和跨零拖动共同事务](history.md#普通相机与环境轨混选跨零拖动) | 普通窗口已验收原生相机和环境轨双向跨零，以及其他轨道同区拖动。继续附件、模型、自由曲线、旧式负键及前台交互验收 |
| HIS-03 | P1 | [负数据保活、稳定身份和历史预算](history.md#普通附件同槽导入与撤销) | 普通窗口和原生插件的[模型导入](history.md#普通模型对象导入)、[模型删除](history.md#普通模型对象删除)及[附件删除](history.md#普通附件对象删除)均已通过撤销重做和 PMM 重开。[原生插件的附件导入](history.md#普通附件同槽导入与撤销)已验证 X／VAC／OBJ／FBX／Alembic、同槽复用、源文件失效后的重做及 PMM 重开。动画 FBX 和 Alembic 导入、删除已通过撤销重做、恢复变速采样及 PMM 重开。内置 MMHack 配合真实旧 MME 通过附件导入历史与默认效果验证。真实 MME 手工整件／逐材质分配、隐藏及离屏通道已通过删除历史和保存重开回归。受管原版外部 MMHack 已通过 DX9 删除与 X／VAC 导入历史、真实默认 FX、持久偏好保护及保存重开。继续外部桥 OBJ／FBX／Alembic 导入及创建回调、复杂工程中的离屏组合、稳定身份及全局预算。已复现串对象或损坏升 P0 |
| EDIT-01 | P1 | [全部原生命令共同历史迁移](history.md) | **I10 通过**。普通启动模型绘制/计算顺序（`Scene`）、轮廓线粗细弹窗（`Scene`）、骨骼/表情关键帧倍增 `251/252`（`ModelKeys`）均已迁入共同历史，SDK 零变动；4 组定向回归共 15,482 项检查全部退出 0（除 H1B 旧环探针 `native_vpd_import.cpp` 外 `src/plugins/native_*.cpp` 已全部完成普通启动共同历史迁移）。I10 总收据（本地证据 `build/edit01-card-i10-20261207/verification.json`，未随本文发布） **I9 通过**。普通启动动画曲线写回（全局 `GlobalKeys`、表情/骨骼 `ModelKeys`）、VMD 动作导入（`ModelKeys`/`GlobalKeys`）、附件 HUD 轴拖动（`Global`）、视口拖动/滚轮/预设（`Global`/`Model`）与骨骼关键帧登记（`ModelKeys`）均已迁入共同历史，SDK 零变动；5 组完整定向回归共 19,463 项检查及视口/骨骼登记全部普通启动子用例通过。I9 总收据（本地证据 `build/edit01-card-i9-20261207/verification.json`，未随本文发布） **I8 通过**。普通启动模型物理资源（`Scene`）、清除表情分类关键帧（`ModelKeys`）、随机眨眼/嘴型帧偏移（`ModelKeys`）、背景图片导入/移除/显示/拖动（`Scene`）均已迁入共同历史，SDK 零变动；6 组编辑历史回归共 18,038 项检查与 2 组真实隐藏 D3D 宿主背景图回归全部退出 0。I8 总收据（本地证据 `build/edit01-card-i8-20261207/verification.json`，未随本文发布） **I7 通过**。普通启动地面碰撞（`Scene`）、模型英文名（`Scene`）、模型 Toon 列表 `261`（`Scene`）、贴图重载 `278`（`Scene`）、模型中心偏移 `243`（`ModelKeys`）均已迁入共同历史，SDK 零变动；5 组定向回归共 39,793 项检查全部退出 0。I7 总收据（本地证据 `build/edit01-card-i7-20261207/verification.json`，未随本文发布） **I6 通过**。普通启动模型轮廓色 `286`（`Scene`）、物理开关关键帧标记（`ModelKeys`）、相机关键帧倍增 `242`（`GlobalKeys`）、背景音频导入/清除（`Scene`）均已迁入共同历史，SDK 零变动；4 组定向回归共 16,146 项检查（含真实 GPU 蒙皮）全部退出 0。I6 总收据（本地证据 `build/edit01-card-i6-20261207/verification.json`，未随本文发布） **I5 通过**。普通启动表情权重文本/滑块与全部复位 `230`（`Model`）、相机跟随（`Global`）、物理播放模式 `265/269/270/272`（`Scene`）均已迁入共同历史，SDK 零变动；5 组定向 CPU 回归共 30,256 项检查全部退出 0。I5 总收据（本地证据 `build/edit01-card-i5-20261206/verification.json`，未随本文发布） **I4 通过**。普通启动灯光 6 轴数值/滑块（`Environment`）、网格/投影阴影/透明阴影/黑背景与阴影环境光对话框（`Scene`，模型/相机双模式可用）已迁入共同历史，SDK 零变动；6 组定向 CPU 回归共 9,113 项检查全部退出 0。I4 总收据（本地证据 `build/edit01-card-i4-20261206/verification.json`，未随本文发布） **I3 通过**。普通启动相机旋转复位 `302` / 7 轴数值与双击复位 / FOV 与透视 `446`、自阴影模式与范围、附件 8 项数值编辑均已迁入共同历史 `HistoryKind::Global`，SDK 零变动；8 组定向 CPU 回归共 4,030 项检查全部退出 0。I3 总收据（本地证据 `build/edit01-card-i3-20261206/verification.json`，未随本文发布） **I2 通过**。普通启动相机整机复位 `451` 与附件开关 `476/477/486` 已迁入共同历史 `HistoryKind::Global`，普通 `400/401` 回放同步刷新全局读数与复选框，SDK 零变动；5 组定向 CPU 回归共 2,172 项检查全部退出 0。I2 总收据（本地证据 `build/edit01-card-i2-20261206/verification.json`，未随本文发布） **I1C 通过**。普通启动 `495/497/498` 已迁入共同历史，负帧骨骼刚体切换回放已接通，H1B 旧环探针已切换为 VPD 导入，SDK 零变动；20,754 项 CPU 回归与 4 组本机桌面宿主回归均退出 0。I1C 总收据（本地证据 `build/edit01-card-i1c-20261205/verification.json`，未随本文发布） · 桌面回归收据（本地证据 `build/edit01-card-i1c-20261205/desktop-regressions/desktop-regressions.json`，未随本文发布） **I1B 历史记录**。已核对 VPD 导入可驱动 H1B 旧环夹具。独立的 `--legacy-pose-reset-only` 仍要求普通初始化后 `495` 只推进旧环，等待调整该分项的验收口径。I1B 停卡收据（本地证据 `build/edit01-card-i1b-20261205/verification.json`，未随本文发布） **I1 历史记录**。普通 `495` 迁入共同历史与 H1B 对同一操作的旧环深度、槽代次断言冲突。负帧刚体切换与 `495/497/498` 迁移均待续验。I1 停卡收据（本地证据 `build/edit01-card-i1-20261205/verification.json`，未随本文发布） 普通宿主的表情全量登记、强制粘贴、VSQ 菜单和拖放及非负帧行 255–258 已接入共同历史。骨骼、表情、相机和灯光已通过负播放头帧行回放。继续核对需要刚体模式切换的负帧骨骼回放。卡 E 已将普通多选骨骼数值及双击复位接入共同历史。26 拍 PMX 交错编辑、超预算降级提示、B3 双模型按钮与 PMX／PMD 旧环槽代次回归通过。独立收据（本地证据 `build/bone-batch-card-e-20261203/verification.json`，未随本文发布）。卡 F 已完成普通单骨数值、双击轴复位和菜单 302 的共同历史迁移。F3 在同一 F2 候选上通过 61 拍实机、独立 PMM 重开、单骨预算提示和全部兼容回归；空选区执行 302 保留原有 Redo。F3 总收据（本地证据 `build/bone-single-card-f-20261203/final-02/verification.json`，未随本文发布） · 首次停卡（本地证据 `build/bone-single-card-f-20261203/stop-01/receipt.json`，未随本文发布） · 续卡收据（本地证据 `build/bone-single-card-f-20261203/resume-01/verification.json`，未随本文发布） · F2 第 26 拍（本地证据 `build/bone-single-card-f-20261203/final-01/single-edit/stop.json`，未随本文发布）。继续迁移其余命令及跨模型历史。旧插件的[相机姿态](legacy.md#普通启动的相机姿态事务)复用原生登记，继续核对直接键池及其他字段 |
| EDIT-02 | P1 | [普通启动 mms.edit 1.0 与受控写回](history.md) | **正式放行。** H1P／H1Q 编辑历史、H1S 全局登记、H1T 相机插值与布局、H1U DXFX12 双后端实拍均通过。普通启动跨模型混合事务、旧环次序及下游契约由 H1B 收据覆盖。H1U 总收据（本地证据 `build/edit02-prod-h1u-20261205/verification.json`，未随本文发布） |
| ANI-01 | P2 | [动画轨道、层、片段及时间转换服务](history.md) | 相机与环境轨道已接通有符号登记键写回，1.23–1.25 开放环境自由曲线写回并随 PMM 保存，1.26–1.31 开放附件登记键读写、冻结世界变换及正负帧自由曲线；**单线 SDK 第二批已开放 `mms.animation.time` 1.0**（帧率/帧范围查询、有理数 `MmsTime` ↔ 正负帧互转、边界裁剪与量化），**第五批已开放 `mms.animation.layers` 1.0**（动画层注册/更新/按目标有序枚举与租赁释放、正负帧片段管理及静音/片段权重求值）。[原生接口验收](evaluation.md#独立场景求值剩余能力) |
| SCN-01 | P2 | [生成拓扑身份及来源映射](history.md) | **单线 SDK 第三批已开放 `mms.scene.topology` 1.0**（确定性 128 位 `deriveId` 派生、生成拓扑映射表注册与双向反查、租约防注销守卫与卸载清理） |
| VID-01 | P2 | [统一预算raw捕获与取消](media.md) | **ABI-B2 通过**。已完成统一预算 raw 捕获（无重复扣额、超限拒绝）与预取消/拷贝中取消零残留清理（零 SDK 改动）；`media_video_vid01_03_tests` 65 项、`media_video_vid02_tests` 122 项、`native_video_source_tests` 182 项及 modern/original `media_process_retirement_tests` 各 127 项均退出 0 |
| VID-02 | P1 | [视频激活、帧租约和线程退休](media.md) | **ABI-B1 通过**。已完成可准备激活、打开/读取取消、非阻塞线程/FFmpeg 退休及 `VideoFrameLease` 确定性帧租约（零 SDK 改动）；`media_video_vid02_tests` 122 项、`native_video_source_tests` 182 项、`native_media_tests` 及 full/original `media_process_retirement_tests` 各 127 项均退出 0 |
| VID-03 | P2 | [视频菜单、PMM和共同历史接线](media.md) | **ABI-B2 通过**。已完成生产背景视频加载→删除源文件→`SharedHistory` 撤销重做及独立子进程 PMM 重开闭环（零 SDK 改动）；`media_video_vid01_03_tests` 65 项（含独立子进程重开 11 项）全部通过 |
| UI-01 | P1 | [本体全区域布局与绘制调度迁移](ui.md) | **ABI-C1/C2-a 通过（零 SDK 批次）**。`NativeUi::Layout/Relayout/SelectPanel` 与滚动后同步 `ObserveCatalog()`，保持零场景修订增量与元素身份不重建；`ordinary`/`bound` 布局回归与 51,350 项宿主目录检查均退出 0 |
| UI-02 | P2 | [DOCK、跨挂载根及本体控件操作](ui.md) | **ABI-C2-b 通过（单线 SDK 1.0 拍扁）**。正式开放 `MMS_UI_DOCK` / `MMS_LAYOUT_DOCK`（拍扁入 `MmsUiLayoutItemV1` 1.0，支持持久化与撤销/重做）及 `mms.ui.layout.session` 1.0 跨挂载根临时换组 |
| UI-03 | P2 | [通用事件传播和受预算任务](ui.md) | **ABI-C2-b 通过（单线 SDK 1.0 拍扁）**。新增 `mms.events` 1.0（按事件位掩码订阅/派发/查询/卸载清理）与 `mms.tasks` 1.0（UI 安全点与受限后台线程、字节预算限流、coalesceKey 合并、取消与卸载清理） |
| UI-04 | P2 | [几何、样式、CPU绘制、输入和呈现服务](ui.md) | 已开放 `mms.ui.style` 和 `mms.ui.canvas` 1.0，覆盖 DPI、缩放、系统调色板、DIP 与像素换算、受预算的 CPU BGRA32 绘制、裁剪栈、命中测试、只读像素租约和卸载回收。[UI-TOUCH-01](windows-gestures.md#执行顺序与验收门槛) 现代 Windows x64 完整档默认启用面板、主视口、时间轴和原生曲线编辑器的手势，支持双指平移与捏合。[HUD](../../sdk/mms/ui-hud.md) 已提供鼠标与手势路由、主视口只读拾取和透明窗交互。主视口和 SDK 示例面板的触控板双指平移已实测。下一步验证原生曲线编辑器和时间轴的实机操作、编辑联动、Win7 隔离、性能与体积。已有操作出现重复提交或错误写入时拆为 P0。 |
| UI-05 | P2 | [第二宿主复用及实时交互](ui.md) | 第二宿主复用扩展 |
| UI-06 | P1 | [全部原生UI枚举与命令属性语义关联](ui.md) | **ABI-C1/C2-a + C2-ext 通过**。主窗口 7 大核心区域 170+ 控件与 90+ 菜单命令语义关联补齐，C2-ext 已将目录观测扩展至浮窗、对话框与 HUD 根节点（零 SDK 改动）；6 项目录/宿主/布局回归全部自然退出 0 |
| EVAL-01 | P2 | [PMX2.1、QDEF、flip和impulse](evaluation.md) | 新格式和求值种类支持 |
| EVAL-02 | P2 | [非模型对象、动作层和独立物理求值](evaluation.md) | 1.19 与 1.20 接通正负帧外亲相机世界姿态，1.21 提供冻结灯光、自阴影和重力，1.26 与 1.27 提供附件冻结局部轨道、外亲身份与同源世界变换，1.35 提供冻结附件网格。独立刚体域 1.4 可生成物理后的骨骼和网格。继续动作层与完整有状态求值 |
| CMP-01 | P2 | [公共计算和CPU变形器](compute.md) | **单线 SDK 第四批已开放 `mms.compute.deformer` 1.0**（计算策略与线程能力查询、分阶段有序 CPU 变形器链 `evaluateStage`、暂存缓冲与 NaN/Inf 原子拒绝保护及卸载清理）。[同拓扑 DX12 变形和透明排序](compute.md#同拓扑变形与透明排序)已支持按需借用[蒙皮输入](compute.md#按模型借用蒙皮输入)和[材质区间](compute.md#按模型借用材质区间)。按已开放功能缺陷优先处理，其他扩展保留原优先级。 |
| CMP-02 | P2 | [绑定、参数轨道和层结果写回](compute.md) | **单线 SDK 第五批已开放 `mms.compute.parameters` 1.0**（1..4 分量正负帧参数轨道注册、严格递增键表原子替换、阶跃/线性插值采样、层结果正负帧回写 `writeLayerResult` 与版本号查询及卸载清理） |
| CMP-03 | P2 | [刚体关节形状及跨对象仿真域](compute.md) | CPU 刚体域已公开固定步长事务、工程捕获、同源冲量、冻结骨骼驱动、物理后的骨骼及蒙皮网格和可登记的烘焙骨骼键。网格缓存已有从零帧开始的私有软体播放世界。继续独立域的软体步进和复杂跨模型约束 |
| BAKE-01 | P2 | [层缓存、可取消烘焙和最终几何导出](compute.md) | 已验收后台刚体烘焙、仿真 ABC、模型和附件的工程缓存候选、私有播放世界的软体缓存、撤销与保存，以及原生 DX12 的视口和有序导出回放。宿主 FBX 原曲线模式已通过 6296 项及独立读回，覆盖裁剪、交叉手柄、旋转缩放及 IK 依赖；未增加公共 SDK。继续第三方 DCC 导入验收、渲染效果输出层及可取消的后台软体缓存作业 |
| REN-01 | P2 | [完整渲染器和有序后期](render.md#dx12-编辑预览有序后期接口) | DX12 编辑预览和导出的公共有序后期已通过普通启动和多插件 GPU 验收。双插件验证设备移除后停止派发，预览和透明 MOV 可在同一进程恢复。完整渲染器与其他后端继续跟踪。现有渲染缺陷归 SYNC-01 的 P0 子项 |
| REN-02 | P2 | [多视口、DX12及BakePreview呈现统一](render.md) | 多视口与设备呈现统一；现有呈现错误升P0 |
| REN-02 DX12 视频 | P1 | [可协商的视频导出与逐帧采样接口](render.md#dx12-视频导出接口) | 用户优先指定的公共接口。独立 SDK 插件验证预览与透明 MOV 设备移除恢复。有序后期 1.1 已通过帧收敛、独立导出和失败重试。立体和其他呈现入口继续验收 |
| FMT-01 | P2 | [格式读取预览转换导出提供者](formats.md) | **单线 SDK 第四批已开放 `mms.formats` 1.0**（格式提供者注册/注销、读/预览/转换/导出能力声明、优先级枚举租约、`probePath` 损益报告与卸载清理） |
| DATA-01 | P2 | [公共schema、专有块与未知数据保留](formats.md) | **单线 SDK 第三批已开放 `mms.data.schema` 1.0**（公共 Schema 注册、按对象挂载版本化数据块、32 MiB 预算限流、`exportBlocks`/`importBlocks` 无损往返保留未知专有块 `MMS_DATA_BLOCK_UNKNOWN` 与校验和原子拒绝） |
| DATA-02 | P2 | [拓扑、面角UV、纹理内容和约束编辑](formats.md) | 具名四通道纹理可用 [1.1 图像租约](../../sdk/mms/render-image.md#读取场景纹理) 读取第 0 级。继续拓扑、纹理编辑及其他纹理格式。 |
| CFG-01 | P2 | [旧MMV配置显式导入与无损失败恢复](formats.md) | 旧配置转换新ABI服务；保留真实前置依赖 |
| MME-01 | P1 | [受管旧MME包完整运行及移动安装验收](legacy.md#旧mme包装剩余验收) | 内置桥单 DLL 已通过真实 MME DX9／D3D9On12、同一安装双开、285 字符设置路径、偏好重启读回及发现缓存检查。原版外部桥保留且通过 DX9 回归。普通旧插件从长路径缓存装载已通过冷启动和重开，含原版 Effekseer 模型材质绘制回调。继续验收其他移动安装、真实材质、Toon 和阴影。已开放效果错误升 P0。[普通插件长路径验收](legacy.md#普通插件的长路径加载) |
| CACHE-01 | P1 | [外部并发ADS与删除协议](cache.md) | 并发删除和数据保留正确性；实际误删或损坏升P0 |
| CACHE-02 | P0 | [长期维护失败及恢复闭环](cache.md) | 严重历史维护失败取证；尚非已确认当前普通操作缺陷 |
| PLAT-01 | P1 | [Win7、AMD、CPU和发布闭包](host.md) | 发布平台验证；缺设备记录外部阻塞，不锁住独立工作 |
| PLAT-02 | P1 | [可见交互、真设备丢失和长时验收](host.md) | 产品可见操作、设备及长时验收 |
| SYNC-01 | P1 | [main功能与修复完整性核对及遗漏迁移](main-parity.md) | main功能逐项等价；已报告渲染和性能回归建立P0子项 |
| UI-07 | P0 | [曲线编辑与插值预览恢复、局部重绘及选区适配](main-parity.md) | 已报告曲线显示问题与历史崩溃；无新假设不重复绿色矩阵 |
| CACHE-03 | P1 | [缓存工程使用归属与生产生命周期闭环](cache.md) | 缓存加载保存退出完整流程；实际数据安全错误升P0 |

## 基线、证据和结束条件

SAVE-01 的暂存项目录联接恢复已通过完整配置和原始兼容配置。原始档验证真实硬中断、生产加载预检拒绝以及两个新进程的重复恢复。父目录联接与文件符号链接仍按独立范围跟踪。[操作与验收边界](project.md#保存恢复与历史记录的边界)

MME-01 的 Effect 工作线程门禁失败已修复并保留旧反例。D3D9Ex 普通／迁移模式共 18 项验证了回调进入、冻结 CPU 场景读取、UI 提交后立即读取、旧代保活、拒绝写入、跨包替换及停止／关闭；其余编译边界 36 项通过。此轮不代表实时根任意线程写回、mesh COM、晚加载模块或全部 79 个方法的真实语义完成，复杂场景捕获成本仍待测。[工作线程边界与证据](legacy.md) · 本轮汇总（本地证据 `build/legacy-effect-worker-20261130/verification.json`，未随本文发布）

EDIT-01 已覆盖[单项表情登记与插件交错撤销](history.md#单项表情登记与插件交错撤销)。普通窗口的按钮、表情读写接口和正负帧已一同验收。跨模型的旧命令历史及负帧骨骼的刚体切换仍列在 EDIT-01。

HIS-03 已验证原版 MME 主效果通道，以及两份 PMX 之间十二级材质离屏分配的删除、撤销、重做和重开。普通 DX9 和原生插件 D3D9On12 均已通过；复杂第三方工程中的更多跨对象组合继续跟踪。[范围及证据](history.md#模型删除恢复旧-mme-手工分配)

本轮main基线从 plan.json 的 currentAcceptanceGoal.mainDelta 读取，源码提交、未提交变更及用户EXE哈希分别记录。每个有界操作开始时固定比较快照；后续main增量登记后在阶段边界排队，不能静默改变正在测试的基线。严重新增缺陷优先处理，不无限追逐新功能而延期已约定操作。

main近期里程碑和全部ABI完成分别统计。SAVE-02等新增保证保留在全量目标；不把main不具备的新接口误记为同步缺口，现有保存错误仍属P0。缺设备、缺用户决策、缺视觉或历史失败未归因都不算完成。

每次报告列出需求ID、已完成操作、仍失败操作、阻塞、下一优先步骤及固定产物版本。候选包必须能追溯源码/构建配置/EXE与DLL及资源，性能对照必须明确场景、预热、有效负载、样本和限制。运行证据回填所属功能页和机器清单；旧流水只保留追溯。

`facade-attachment-cohort-20261201`按EDIT-02 P0修复暖缓存父关系串对象：旧实现有独立红例，966项及普通MME九用例回归通过。该批当时SDK88/72和宿主不变，只重编Facade。完整集合验证仍扫描metadata／alias，不宣称O(1)或提速；生产getter须为UI线程纯读，不保证任意主动写入provider的有限复读原子性。随后名称前置迁移已由下述批次接入；统一Facade alias发行、restore/backing及其他私有宿主依赖仍待，不能把当前集合拒绝歧义算作两个碰撞对象已兼容。[本批证据与边界](facade-attachment-cohort.md)。

`facade-native-names-20261202`完成FACADE-RETIRE-01的原生只读名称前置，关联MME-01／EDIT-02／VAL-01。该批冻结scene1.0表96/readName@88，Query64／Info32，edit72不变；Facade和DXFX12不再经低32位私有名称入口。CPU八项、名称fake桥230项、五项下游与两smoke通过；ordinary-names-06（本地证据 `build/facade-native-names-20261202/ordinary-names-06/report.json`，未随本文发布）正常退出，真实原版MME下验证名称、删除／两次恢复、PMM重开及实际Ogawa旁车产生的额外 `baked:3`。模型及7个具名元素ID保留、代次1→3→5→6→7，3210为含等待重试的累计断言，不是独立功能数；普通父字段九例回归（本地证据 `build/facade-native-names-20261202/ordinary-parent-01/report.json`，未随本文发布）亦通过，旧父字段证据与部分实现状态保持。raw字段、唯一alias、backing／资源隔离、O(1)及全部插件继续未完成。[限定范围与全部旧失败](facade-native-names.md)

**当前路径P0的起点：旧MME非ACP模型文件名导致的历史capture对象路径mismatch。** 05已在名称通过后真实拒绝删除，不归因为UI helper。06仅把文件名改成ASCII，PMX逐字节同一回执（本地证据 `build/facade-native-names-20261202/filename-scope-receipt.json`，未随本文发布）证明名称载荷未削弱；不计路径修复。窄转码解释仅来自源码推断，旧scratch已回收、实际空输出未观测。后续须在原非ACP文件名重验；不能用ASCII通过或唯一alias前置掩盖该P0，也不回退先前Unicode效果文件及父字段的独立证据。

### 当前P0：原生来源路径与旧MME登记

当前 `legacy-unicode-path-20261202` 已取得原生来源读取与受管MME保存的限定闭环，SDK104／SourcePath@96／Info16及五下游门禁不变。当前Host fae2a189…／Facade3ec71290…的long16（287字节／191码元，累计3292）和short10（117／107，累计2845）均过来源、删除Undo/Redo、Save/Open、完整EMM路径／隐藏材质往返、真实生成材质和正常退出；Parent05九例、Unicode附件05十九步、同安装双读03及正常卸载也通过。冻结保存绕过SavedPMMFile的缺口由Facade私有同步capture固定映射、纯Rewrite owned字节并接回现有通用effects保存，未改原MME或SDK。模型／附件绝对编码失败的BOM相对保存、owner锚定与UNC共享根保护已验；媒体、Original、源路径和资源位置不扩展，0003不是原版兼容。20目标构建0／12组件全0；完整PMM host在私有重绘六断言通过后于后段短读恢复180秒超时，allProjectRegressionsPassed=false。旧false和scene96证据保留。原37Filename／Effekseer、唯一alias／完整backing／资源、全部参考头和O(1)仍未完成，覆盖计数不提升；共享settings／INI不代表配置隔离或并发保存。[本批证据与边界](native-source-paths.md)。
