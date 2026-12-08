# ABI 剩余需求与目标清单

EVAL-02／VAL-01：完整配置下，宿主与独立 CPU 骨骼求值均支持显式开启 FK 驱动的 IK 极向量。匿名多节链、跳过中间骨、无父根骨、末端位置和物理约束的宿主级数值回归通过 2,824 项；设置窗口的默认关闭与显式启用经隔离桌面验证。详情见[求值记录](evaluation.md)。真实插件经 mms.scene.evaluate 1.4 分别捕获开、关两份快照，切换偏好后在工作线程复算，所测关节位置各自保持一致。证据见 build/modern/ik-frozen-addec4108a174a13ac185299809d3cdf/result.log。

VAL-01 关闭顺序实验：将更新协调器消息窗口延后到主循环退出时销毁，同一工程的原生插件关闭阶段改为耗时 28.753 秒，随后协调器窗口在同一毫秒内销毁，总关闭时间 28.867 秒。延后销毁没有消除等待，已恢复原关闭顺序。[实验日志](../../build/background-fatal-20261124/deferred-close-dx9/host.log) · [工程重载结果](../../build/background-fatal-20261124/deferred-close-dx9/verification.json)

VAL-01 消息窗口销毁对照：同一 DX9 Release 和 PMM 重载用例中，计时器已停止，`DestroyWindow(state.wake)` 单次调用耗时 27.745 秒。测试驱动另外分派已投递的窗口消息后，此调用仍耗时 39.499 秒。两次退出码均为 0。此实验未能消除延迟，保留原驱动行为。[原驱动日志](../../build/background-fatal-20261124/wake-close-dx9/host.log) · [对照日志](../../build/background-fatal-20261124/wake-message-pump-dx9/host.log)

VAL-01 退出诊断补测：DX9 普通宿主在独立桌面重载同一 PMM 后以代码 0 退出，关闭用时 28.835 秒。其中 28.634 秒位于旧插件停止之后、更新协调器关闭返回之前。原生插件和自动保存随后在 6 毫秒内完成关闭。仍需验证历史上超过 120 秒的情况是否同因。[关闭阶段日志](../../build/background-fatal-20261124/diagnose-close-dx9/host.log) · [运行记录](../../build/background-fatal-20261124/diagnose-close-dx9/verification.json)

执行顺序与44项默认优先级见[需求执行顺序与优先级](execution-priorities.md)；完成状态仍以本清单及最新证据为准。

[返回功能总览](README.md)

互不冲突的工作可并行，依赖先独立验收，共享构建及 GPU、桌面验证串行安排。以下不仅列回归修复，也保留尚未实现的服务和用户新增需求。未开放、未实现和缺设备证据均不计完成；已知使用 bug 不因降优先级豁免。

清单按当前证据分解；旧文档日期状态不自动成为事实。原有 1843 条关键词候选仍需逐条核对，DOC-01 保留此工作，不宣称已穷尽全部需求。

机器清单位于工作区 `本地验收记录（未随本文发布）`，父目标与证据位于 `plan.json`。

[日常可替代 main](main-parity.md#近期里程碑日常可替代-main)是近期独立里程碑。降低的是负帧新增登记、版本化保存、跨零粘贴等扩展的推进优先级，需求不删除；main已有能力与所有已开放功能的bug仍优先修复。父目标依赖不阻止独立界面、渲染、备份和导出步骤并行。

新目标的首个阶段核对 `bdf9e8f` 之后到 `1cc3ce8` 的六个 main 提交，并从最新视频导出改动中选一项实际缺口做两配置验收。同时准备同一 `Review.pmm` 的前台渲染与性能对照。旧 MMD 窗口观察插件已按版本验收。旧 MME 包的移动安装、效果重开和其余效果链验证仍由 MME-01 跟踪，两次历史异常退出归入单独的取证项。 本轮计划（本地证据，未随本文发布）

侧边会话「排查 MMD-AINakawari 兼容性」的结论已归入 [EDIT-02 原生动作插件验收](history.md#原生动作插件的读取与写回)。只读快照、受控写回、原生插件生成闭环分别验收。骨骼 HUD 与数值框权限的区分、撤销／重做间隙的对齐归入日常编辑与界面验收。

2026-12-05，**EDIT-02 普通启动 `mms.edit` 1.0 正式放行**。H1U 完成 DXFX12 双后端实际渲染，两个正式宿主均自然退出 0。编辑历史、全局登记、相机插值与两种布局的通过收据均已交叉核验。下列 H1C、H1B、H1 条目记录各卡当时的停卡原因。[H1U 总收据](../../build/edit02-prod-h1u-20261205/verification.json)

2026-12-05，**EDIT-02 H1C 停卡**。PMX 第 23 帧在真实槽 1 上通过 16 种帧行撤销／重做组合。后续命令 `423` 的全局删键节点名称与既有断言不同，PMX 测试退出 1。待核定该名称契约，再续跑 PMD、全局登记、相机插值、普通与绑定布局、DXFX12 双后端实机。普通启动 `mms.edit` 暂缓正式放行。[H1C 总收据](../../build/edit02-prod-h1c-20261205/verification.json)

2026-12-05，**EDIT-02 H1B 停卡，普通生产开放待放行**。当前工作树已实现按来源分派、普通启动挂接与跨模型混合事务。DX9／原生 DX12 的插件动作与独立重开、PMX／PMD 的 `495` 交错与绕回、卡 D/E/F 及 B3 均通过。PMX 在显式绑定后，切到模型槽 1、第 23 帧，从插件菜单撤销映射帧行时，精确恢复联合断言失败，PID 35248 退出 1。待分解曲线、键池、插件值、帧号和姿态各项差异，再重验该回归及停卡中断项。[范围与结果](history.md) · [总收据](../../build/edit02-prod-h1b-20261205/verification.json)

2026-12-05，**EDIT-02 H1 停卡**。普通 `400/401` 依宿主标签识别共同历史，自定义名称的插件事务会落到旧撤销路径。普通 `AttachEditHost` 仍关闭。下一步须统一节点来源、按钮与旧环先后顺序，再验收双后端混合事务、预算及 PMM 重开。[H1 停卡收据](../../build/edit02-prod-h1-20261205/verification.json)

2026-12-01 的 `FACADE-RETIRE-01` 已撤下旧 AIN 私有适配及三个旧包，保留可撤销归档与仅删两处日文指纹门禁的语言工具。通用测试独立验证真实 MME、公共快照及正常退出。原版 AIN 外部进程发现、固定主模块内存读取和菜单／UI 语义仍未闭环；宿主到 Facade 的原生 ABI 分层及其他专门配置继续核查，不计总目标完成。以下 v1.x 记录保留为已退役的历史事实。[范围和证据](facade-private-patch-retirement.md)

同日 `FACADE-NATIVE-FLAGS-01` 建立 Facade 原生客户端，已将 11 个只读编辑器开关迁移为公开 `mms.scene` 1.0 输入，并通过真实 MME 冷热运行的原生／旧 getter 对照。该结果只覆盖这 11 项，未完成其他旧镜像生产方迁移、外部客户端发现或原版 AIN 动作闭环；覆盖清单状态不因此上调。[实现与边界](facade-native-editor-flags.md)

`FACADE-NATIVE-ATTACHMENT-01` 将实时对象枚举与附件父关系直接合并进唯一 `mms.scene` 1.0，该批当时表大小为 88 字节。Facade 的 `GetAcsAttachedPmd` 改从公开原生服务读取当前草稿，现代宿主不再读取私有附件偏移。该批真实 MME 冷热与同工程重开通过只读验收，当时普通父绑定严格历史回归失败，原失败及只读范围均保留。[历史契约与证据](facade-native-attachments.md)。后续 `accessory-attachment-edit-20261201` 补齐普通 UI 共同历史，采用当时 56 字节的 `mms.scene.edit` 1.0 单项表开放稳定 ID 父关系写入；该批真实原生编辑冷暖各 48 步／94 条观测，以及 legacy＋原版 MME 的普通 400／401、同工程重载通过。公开父模型删除、两次恢复及跨删除的旧父绑定历史回放保留父稳定 ID、新 generation 和原附件引用；只在期望键副本中刷新已验证的精确父引用，其余载荷和原始 NoOp 比较保持精确。插件 ExplicitCommit 不受 recordAdjustments=false 影响，NoOp 保留 Redo，未注册父关系通过 Save As／Open；该批未验收跨保存完整键载荷比较或任意 legacy raw 写回。[单项批次历史与边界](accessory-attachment-edit.md)。枚举修订仍不是通道版本，完整 O(1) 底座和旧32位唯一别名发行仍未完成；暖缓存串对象及当前集合歧义校验已由[后续P0批次](facade-attachment-cohort.md)修复限定读取链，不提升整体兼容覆盖状态。

当前 `facade-parent-write-20261201` 将唯一 `mms.scene.edit` 1.0 表合并为 72 字节，新增 batch@56／readEditSource@64。受控旧命令经 Facade 自己的真实 UI command，以稳定引用一次提交双附件父关系；来源句柄不替代调用来源授权，非父字段和无来源写回仍拒绝。批次513、Manager375、Facade codec3,050、普通来源链932及既有父绑定6,690／普通128项通过，五类下游和随宿主构建的patch、PhysX／PPF smoke通过。最终 [positive-03](../../build/facade-parent-write-20261201/real-positive-03/report.json)的真实19步包含双附件单节点400／401、NoOp、Save As／Open、原版MME及同场景键／普通GetParent一致，并独立验证437删除→400恢复→400旧batch→401旧batch→401再删→400再恢复；父与骨稳定ID、完整child引用保留，model generation8→12→14。两附件5／1条原键只在期望副本中更新精确旧父引用，其余字节精确；不重checkpoint/K/seek，原NoOp仍全memcmp。八类负测分项来自 [negative-01](../../build/facade-parent-write-20261201/real-negative-01/report.json)的前五项（报告整体仍失败）与 [negative-03](../../build/facade-parent-write-20261201/real-negative-03/report.json)的后三项（整体通过）。普通来源链932项不等于实际普通最终admission失效注入；该注入与完整跨保存键载荷比较仍未验收。follow_model／follow_bone保持部分实现，不提升全部字段覆盖；[实现、分项证据与限制](facade-parent-write.md)，该批最终汇总与候选分发见 [verification.json](../../build/facade-parent-write-20261201/verification.json)。

`FACADE-OBJECT-IDENTITY-GUARD-01` 先补齐统一身份迁移的安全前置：现代 State 停止低 32 位地址猜测及未知 ID 转指针，Router 在帧入口拒绝零值、重复或非法枚举，并复用该次已核验 ID。CPU 负测和新 Facade 的真实 MME 冷热读取通过。该保护只拒绝歧义，尚未让发生碰撞的两个对象同时工作，当时未修复直接附件查询缓存的动态别名发现；该读取缺陷现由[完整集合复验批次](facade-attachment-cohort.md)修复，唯一 alias 仍未发行。名称入口已由下述原生名称批次迁移，统一 Facade 身份映射、完整虚拟投影及私有 backing／资源入口仍待完成。[安全边界和当时证据](facade-object-identity-guard.md)。其中先前列出的普通父绑定历史缺口已由[后续编辑批次](accessory-attachment-edit.md)补齐限定入口，不将该结果扩展为唯一身份迁移完成。

2026-12-02 的 `facade-native-names-20261202` 完成 `FACADE-RETIRE-01` 中的原生只读名称前置，关联 MME-01／EDIT-02／VAL-01：该批当时的唯一 scene1.0 表为96字节，readName@88、Query64／Info32，scene.edit仍为72字节。旧 EXE `MMSGetModelNameW` 已退休，Facade宽字符投影和DXFX12分配窗口改读稳定引用。CPU八项、fake公开服务名称桥230项、五项下游构建与两项smoke通过；[ordinary-names-06](../../build/facade-native-names-20261202/ordinary-names-06/report.json)在真实原版MME、免清单、非输入桌面正常退出，覆盖删除恢复和PMM重开，模型及7个具名元素ID保留、代次1→3→5→6→7。最终3210是含等待重试的累计断言；实际Ogawa旁车生成额外 `baked:3`，源MATERIAL3拒绝、RENDER3与Facade读取通过，不是fake代理。原父字段批次继续有效，本轮[普通父字段九例回归](../../build/facade-native-names-20261202/ordinary-parent-01/report.json)也全部通过，不提升raw字段、唯一alias、资源隔离或全部插件覆盖。[证据与限制](facade-native-names.md)

**路径P0的原始失败证据：旧MME的非ACP模型文件名历史capture。** [ordinary-names-05](../../build/facade-native-names-20261202/ordinary-names-05/report.json)名称读取通过，但对象路径mismatch使删除被拒绝，不是UI helper问题。06只改为ASCII文件名；[回执](../../build/facade-native-names-20261202/filename-scope-receipt.json)证明PMX全部Unicode／emoji、长名与空槽载荷字节不变，不能据此声称路径已修。窄路径转码仅为源码推断，旧scratch已回收，未观察当时实际空输出。02／03旧narrow guard、04旧MME导入Undo不可用和05路径失败全部保留；普通导入历史与自动翻译字典未由本批验收。该模型路径P0不推翻先前Unicode效果文件的独立保存证据。

当前 `legacy-unicode-path-20261202` 已取得原生来源读取与受管MME保存的限定闭环，SDK104／SourcePath@96／Info16及五下游门禁不变。当前Host fae2a189…／Facade3ec71290…的long16（287字节／191码元，累计3292）和short10（117／107，累计2845）均过来源、删除Undo/Redo、Save/Open、完整EMM路径／隐藏材质往返、真实生成材质和正常退出；Parent05九例、Unicode附件05十九步、同安装双读03及正常卸载也通过。冻结保存绕过SavedPMMFile的缺口由Facade私有同步capture固定映射、纯Rewrite owned字节并接回现有通用effects保存，未改原MME或SDK。模型／附件绝对编码失败的BOM相对保存、owner锚定与UNC共享根保护已验；媒体、Original、源路径和资源位置不扩展，0003不是原版兼容。20目标构建0／12组件全0。旧180秒超时和scene96证据保留。原37Filename／Effekseer、唯一alias／完整backing／资源、全部参考头和O(1)仍未完成，覆盖计数不提升；共享settings／INI不代表配置隔离或并发保存。[本批证据与边界](native-source-paths.md)。

完整 PMM host 在当前工作树通过 75,858 项检查，16 组 V1/V2 短读恢复全部执行，33.614 秒自然退出 0。核心 12 组件独立重跑均自然退出 0，本卡记录 `allProjectRegressionsPassed=true`。同一旧 EXE 两次重跑也正常结束。原 180 秒超时缺少当时的线程栈，原因仍未确定，历史收据保留 `false`。[当前回归汇总](../../build/pmm-host-timeout-card-20261202/verification.json) · [历史时间线与重跑线程栈](native-source-paths.md#完整-pmm-host-的历史超时与当前回归)

AINakawari 0.6.0 分发兼容性已用正式 v1.3 ZIP（SHA-256 c47020e9a237363a2718bdec8afa9ffb18c8530772a5215b26ce1530b7470468）在原版插件副本上复核。v1.2 升级后保留原清单，再次安装所得文件一致，恢复后比较的 118 个文件路径及 SHA-256 全部与安装前一致。此项覆盖安装与恢复，面板和 Python Hub 联动仍待端到端验收。 在非输入桌面复测时，原生面板已创建；v1.3 的 Python Hub 在处理 --attach 时找不到传入的 MMS HWND，随后调用 _finish 并退出。证据位于 build/ainakawari-v13-verified/diagnosis/hub-stderr.log。

候选启动器仅向 Python 传递复制的当前桌面句柄。隔离测试同时观测到宿主的原生面板、所属 Python 子进程的消息窗口，Python 已回写关键帧范围提示。使用真实 PMM 验证了免清单启动、读取 1 个模型和 1 根骨骼、拒绝范围外读取及释放快照。在该次运行中宿主与插件正常退出路径的宿主返回码为 0；UpdateCoordinator 的消息窗口销毁耗时 77.5 秒，退出延迟仍待修复。结果见 build/ainakawari-v13-verified/verification.json 和 host.log。同一宿主和 PMM 的无插件对照也在销毁该消息窗口时等待 29.25 秒，最终返回 0；见 build/ainakawari-v13-verified/control-host.log。v1.4 补丁独立发布了已验证的桌面继承修复，SHA-256 为 0cd84477392e8235a59334372dd031545a7ed62d9f9c21e9f75c3cc1dbbf82f0。 读端契约回归见 tests/plugins/test_ainakawari_snapshot_contract.py，覆盖扩展 V1 描述符、嵌套区间、跨相邻区间拒绝、释放后读取和拒绝不兼容描述符时归还快照。

AINakawari 0.6.0 补丁 v1.4.1 的安装器会在恢复中途遇到占用时撤回本次已完成的文件改动，保留安装清单供重试。正式 ZIP 的 21 项 SHA-256 校验通过。在原版插件文件副本上以 Windows 文件句柄锁住动作读取模块，恢复失败后各文件仍与补丁状态一致，解锁重试后恢复原始文件内容及路径。[已退役安装器的恢复清单](../../.local/recovery/ainakawari-private-20261201/originals.json) · [实际文件锁验收](../../build/verification/ainakawari-restore-lock-y__m0p8h/verification.json)。从同一 ZIP 安装到真实 0.6.0 副本后，隔离桌面的宿主免清单发现原生面板，所属 Python 子进程创建 Hub。卸载后宿主返回 0，恢复的两个宿主文件与四个插件文件逐字节匹配原件。此次未运行 AI 推理，宿主销毁唤醒窗口仍耗时约 29 秒。[分发包启动与恢复](../../build/verification/ainakawari-release-20261128/v1.4.1-verification.json) · [退出日志](../../build/verification/ainakawari-release-20261128/v1.4.1-ainakawari-launcher-trace.log)

v1.4.1 启动器的 Python Hub 已验证可在宿主退出后自行结束。[发布包退出复测](../../build/verification/ainakawari-release-20261128/v1.4.1-hub-exit-result.log)。无插件宿主也复现了隔离桌面的退出延迟，调用栈显示 Windows 输入法正在销毁文本服务并等待 COM 激活。隔离测试增加按需关闭宿主 UI 线程输入法的选项。启用后实测唤醒窗口销毁耗时 0 毫秒，带插件的宿主关闭耗时 0.053 秒，随后等待 2.607 秒确认 Hub 自行退出。[无插件等待栈](../../build/verification/wake-delay-20261128/control-020602-014836/stacks.txt) · [无插件复测](../../build/verification/wake-delay-20261128/control-020825-569462/trace.log) · [插件复测](../../build/verification/ainakawari-release-20261128/v1.4.1-ime-hub-exit-result.log)

## ABI-00 项目重置与PMM加载失败恢复

SAVE-01 已补齐暂存项被 NTFS 目录联接替换的拒绝及恢复证据。完整配置覆盖 PMM 和插件旁车；原始兼容配置覆盖实际保存硬中断、生产加载预检和跨进程重复恢复。此项纳入 SAVE-01，父目录联接、文件符号链接及其他恢复切点继续保留在剩余范围。[实现入口及验收](project.md#保存恢复与历史记录的边界)

来源与实现核对：[project.md](../../docs/abi/project.md)、[pmm_load_shell.cpp](../../src/io/pmm_load_shell.cpp)、[path_resolve.cpp](../../src/model/path_resolve.cpp)、[effect_paths.cpp](../../src/exports/effect_paths.cpp)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| REC-01 错误处理中的重置再次抛异常 | **本机已验收**。修复前真实回归失败，统一无异常重置入口后两档通过。 | 原错误、语言及输入所有权保留，重试有界，持续失败隔离，覆盖非标准异常。 依赖：无前置项。 |
| REC-02 V1附件替代文件失败恢复 | **本机双配置通过**。一次与持续拒绝、保存/重开隔离及解除注入后的真实恢复均已验证，证据见[工程专题](project.md)。 | 真实二次附件加载失败下，一次拒绝、持续拒绝和恢复分别有证据。 依赖：无前置项。 |
| REC-03 统一错误反馈及明确恢复入口 | **部分通过**。既有新建、预打开及最终恢复反馈保留。V1/V2 附件重选、跳过、中止、另存重开及持续拒绝后的隔离通过双配置。 V1 附件恢复证据（本地证据，未随本文发布） V2附件恢复证据（本地证据，未随本文发布） 持续拒绝验收（本地证据，未随本文发布） 插件旁车损坏或被独占时，完整配置可取消并保留当前工程，也可只打开有效 PMM。恢复后直接保存会保护源工程，另存的新 PMM、EMM 和插件旁车可在新进程重开。DX9、原生 DX12 均通过普通窗口与 DXFX12 的联测。[插件旁车恢复证据](../../build/plugin-sidecar-recovery-20261123/verification.json) 恢复对话框确认期间的场景编辑会使旧确认失效，编辑可另存重开。[确认期间编辑的前后对照](../../build/sidecar-modal-guard-20261123/verification.json) | V1 模型取消后清理及隔离恢复已通过双配置。 V1 模型取消证据（本地证据，未随本文发布） V1/V2 附件中止后重置入口持续抛异常已通过。 持续抛异常验收（本地证据，未随本文发布） V2 模型中止重置抛异常的误报与异常逸出已修复。 V2 模型取消异常验收（本地证据，未随本文发布） V2 模型取消后，在真实重置释放轨道时注入异常，常规与旧版入口均已验证隔离先于重绘，持续失败时拒绝保存，解除故障后可重开健康工程。 重置中途失败验收（本地证据，未随本文发布） V1/V2 重选的 X 附件在检查后、打开前消失时，直接返回恢复选项，重选、跳过与取消均通过双配置。 附件消失恢复证据（本地证据，未随本文发布） 其他资源与打开后变化、其他重置切点及产品前台操作仍待。原错误和恢复状态分开，健康未消费拒绝不清场景。依赖：无前置项。 |
| REC-04 根目录迁移后的模型及效果自动配对 | **V1、V2 模型配对已通过完整与原始兼容配置的真实宿主回归。** 手选成功后按目录结构找回后续模型。V1 模型取消后丢弃本次映射已验收，V2 模型到旧 MME 的绝对效果真实绑定、取消与后续工程隔离已通过。V2 的相对效果绑定和原 FX 恢复优先也通过双配置。V1/V2 手选效果反向找回模型已通过。模型均可用时，独立找回 FX、跳过及取消后的工程隔离已通过。V1/V2 不同根目录的同名 FX 各自恢复并实绘，其他复杂组合与前台待验。 同名 FX 恢复验收（本地证据，未随本文发布） 独立效果恢复验收（本地证据，未随本文发布） 真实 MME 相对路径及原效果优先证据（本地证据，未随本文发布） | 一次成功配对按共同父目录及保留层级批量找回；同名、多根、冲突、取消及跨工程清理有真实验证。 依赖：REC-01。 |
| SAVE-01 旧版本保留链的硬中断恢复 | **部分验收**。两配置中断、持续占用、只读新PMM及只读旧EMM恢复已通过；原始旧EMM被替换时保留文件和记录，找回原副本后恢复无重复轮转。 原始只读新PMM清理失败保留各代字节/属性与恢复记录，解除后两个新进程重复恢复通过。原始只读新PMM恢复证据（本地证据，未随本文发布） | 这一步只验收原始schema3的文件级预读恢复，不等于完整场景已打开。其他成员哈希冲突、重解析点、属性恢复再次失败、ACL/磁盘满、清理再中断、可见工程重开仍待；完整 schema2 旧 EMM 外部替换和原始 schema3 新 PMM 外部替换均已验收。 暂存外部替换证据（本地证据，未随本文发布） 常规暂存从校验到删除固定在同一文件句柄，完整配置的置换反例与原始兼容回归通过。 暂存文件身份验收（本地证据，未随本文发布） 回滚旧 EMM 的哈希核对、解除只读和删除使用同一文件句柄。完整配置的置换被实际共享拒绝，注入删除失败后原只读属性和恢复记录保留；原始兼容配置验证占用时在清除只读前拒绝，解除后恢复成功且不重复轮转。 旧 EMM 清理回归（本地证据，未随本文发布） 保存恢复最终清理使用同一文件句柄核对恢复记录的身份和内容，再标记删除。完整配置验证清理时外部置换被共享拒绝，预先换入字节相同的副本也被保留。找回原记录后可重复恢复，各代不重复轮转。原始兼容配置前滚和回滚的占用拒绝与解除后恢复均通过。 恢复记录清理回归（本地证据，未随本文发布） 恢复记录发布失败时，清理使用创建时记录的文件身份。新 PMM 和只读旧 EMM 换入同字节副本后，完整和原始保存路径均保留副本内容与属性，原工程各代保持原状。解除故障后重新保存成功，旧版本只轮转一次。 发布前清理回归（本地证据，未随本文发布） 两配置的实际后台保存进程在恢复记录改名前被终止。原工程与各代保持原字节，新进程重开后重新保存只轮转一次，未发布暂存保留原字节及属性。 发布前硬中断验收（本地证据，未随本文发布） 更新恢复决定时使用同一文件句柄核对身份、追加决定并刷盘。Windows 在更新中拒绝换入；在校验前已换入时，保存停止并保留两份记录，放回原记录后恢复原工程及各代。完整和原始兼容配置的后台保存进程在写入半条决定后被终止，新进程重开恢复原工程和 PMM1，重试保存只轮转一次，另一个新进程读回当前、1 和 11 代的相机数据。 恢复决定更新与重开（本地证据，未随本文发布） 原生提供者的同快照另存验收见 SAVE-02。 依赖：无前置项。 |
| SAVE-02 新 EMM 与工程快照一致的保存完成语义 | 通用序列化提供者的成功回执在活动工程接纳记录后发出，旧回执不覆盖重开工程的记录。[回执验证](project.md#第三方插件随工程保存) **常规保存、硬中断恢复及手动另存和定时备份的提供者失效已分项验收**。`mms.project-effects` 1.0 接入宿主冻结、多文件发布和完成确认。真实 DXFX12 在 DX9 和原生 DX12 下通过另存期间改动、原地及定时备份占用重试、增量避让、写入中断、前滚归档和回滚清理再中断、各代新进程重开、外层 PMM 暂存自动清理、过期或缺失回执。定时备份同时报告效果未确认和旧备份清理失败。单独占用旧 EMM 或旁车时整组保留，解锁后下一轮恢复数量上限。两种后端已验证崩溃备份、捕获前后拒绝与陈旧回执。轮转中断后可恢复未提交的旧组或完成已提交的清理。支持扩展关闭即删除操作的卷已验证发布恢复记录前的事务暂存清理及移交回滚。 [保存链与验收证据](project.md#新emm保存契约与实施顺序) | 兼容路径的发布前暂存及断电后的磁盘状态仍待验。旧 MME 0.37 仍使用路径通知，跨快照防错及旧版兼容继续按 MME-01 核对。 |

SAVE-02／MME-01 的内置 Facade 已在真实 MME 0.37 x64 的定时备份、普通保存、另存和增量保存中通过同快照文件验收。写入期间的实时改动继续保留，原地续存发布新分配并归档旧三成员。启用随工程保存效果时，普通 MME 分配窗口的「应用」及「确定」现在登记场景修订，通过单独修改效果、打开／退出提示和新进程重开验证。原生 `mms.project-effects` 的冻结和成对发布继续独立验收。崩溃备份、外置桥延迟领取、插件程序内部修改效果的通知及隐藏像素检查仍待。 [效果编辑提示](../../build/mme-effect-dirty-20261123/verification.json) · [普通保存](../../build/mme-manual-freeze-20261123/verification.json) · [定时备份](../../build/mme-freeze-20261123/verification.json)

SAVE-01／SAVE-02 已向任意原生插件开放通用工程记录的同步捕获及保存回执。两个 1.1 序列化器和一个 1.0 序列化器在真实后台宿主中完成原地保存、定时备份、重开及编号保存；注销后以相同插件 ID 重新注册时，旧请求不会发送给新注册。各插件数据随 PMM 保存在工程旁车。独立命名的外部文件仍按各文件发布协议核对。[同步保存契约](../../sdk/mms/storage.md) · [验收范围](project.md#第三方插件随工程保存)

## ABI-01 已改动代码验证闭环

来源与实现核对：[host.md](../../docs/abi/host.md)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| VAL-01 修改验证矩阵及初始化异常根因 | **部分实现**。局部两档专项已有，当前完整契约45142项通过。Release 已验证隐藏、任务栏和非输入桌面三种启动方式，包括插件新线程的模态框和取消回收。[独立桌面实测](../../build/isolated-ui-20261124/final-plugin-visible/verification.json) 默认 TEMP 异常及完整矩阵仍待验收。 | 每个结果对应当前源码、产物、配置和退出码，旧失败不掩盖。 依赖：ABI-00。 |
| DOC-01 全部需求候选逐条排重核证 | **进行中**。1843条关键词候选尚非完整逐行审读，不能等同缺陷数。 | 每项实质需求关联目标或完成证据，区分过期、提案和缺设备项。 依赖：无前置项。 |
| SYNC-01 main功能与修复完整性 | **完整验收未结束**。原49提交映射及bdf9e8f来源保留。H264双驱动、图片序列实际菜单的完成/取消/重试/关闭阶段通过；原始兼容图片序列原帧驱动通过。图片序列操作证据（本地证据，未随本文发布） 两配置的普通同名骨骼/表情跨模型粘贴、更换剪贴板后撤销重做、两次保存重开已通过。同名粘贴与保存重开证据（本地证据，未随本文发布） 普通多模型导入名称/实际目标错配已修，两配置相机重开到模型和排序后再重开通过。模型目标修复与重开证据（本地证据，未随本文发布） 详见[功能核对](main-parity.md)。 | 全部main等价要求、已知bug与真实视觉边界保留；严格DPI、旧恢复差异、其它导出模式仍待，不把源码同步等同验收。依赖：无前置项。 |

VAL-01 的独立桌面退出仍有间歇性超时。同一 Release 的 DX9 和原生 DX12 文件菜单测试均正常退出。加测同工程重载时，纹理断言通过，宿主收到 `WM_DESTROY` 后仍可能等待超过 120 秒；旧构建也观察到超过 300 秒。主线程调用栈停在 Windows 文本服务退出阶段。原版 MMEffect 在另一独立进程重开 PMM 后正确显示三行材质并正常退出。[重载与退出耗时](../../build/scene-texture-image-20261124/project-dx9/verification.json) · [旧构建](../../build/scene-texture-image-20261124/old-version/verification.json) · [关闭调用栈](../../build/scene-texture-image-20261124/shutdown-stack.log) · [MMEffect](../../build/scene-texture-image-20261124/legacy-command-line/verification.json)

同一宿主和最终探针通过启动参数打开工程后，DX9 和原生 DX12 均在同一进程内完成三次重开或重载验证。同工程的旧纹理快照返回 `MMS_E_STALE` 且保留输出哨兵，两次进程分别在关闭后 28.65 秒和 27.32 秒正常退出。公开隔离启动器搭配原版 MMEffect 时也取得了启动器和子进程各自的退出状态。[DX9](../../build/scene-texture-image-20261124/committed-project-dx9/verification.json) · [原生 DX12](../../build/scene-texture-image-20261124/committed-project-dx12/verification.json) · [隔离启动器与 MMEffect](../../build/scene-texture-image-20261124/direct-isolated-mme/verification.json)

REC-03／VAL-01／MME-01 的宿主后台错误报告已通过两种窗口模式的普通 Release 启动验证。设备创建失败保留 HRESULT 与退出码 1；MME 引导拒绝缺回调的效果时保留诊断及退出码 `0xE0000004`。运行时致命错误与异常的专项另外核对了恢复回调、日志和呈现策略。首帧效果初始化的旧桥回调范围见[旧 MME 记录](legacy.md#旧mme包装剩余验收)。[旧版弹框与退出码](../../build/background-fatal-20261124/baseline-close/verification.json) · [四项后台启动](../../build/background-fatal-20261124/verified/complete/verification.json) · [运行时诊断验收](../../build/background-fatal-20261124/diagnostics-inherited.json) · [隔离模式健康对照](../../build/background-fatal-20261124/healthy-mme/verification.json)

### main同步缺口与剩余审查（SYNC-01）

完整对照报告（本地证据，未随本文发布）保留main `3960481`、当时ABI HEAD与未提交工作树的49提交历史对照。A/B/C/D的当前范围以下表为准；原报告中的未实现判断不能覆盖后续修复。新增`bdf9e8f`的两项生产功能及四个测试增量已在当前工作树，源码已复核；普通超宽尺寸专项已通过，其他运行与发布说明仍待。本阶段操作证据（本地证据，未随本文发布）

| 步骤 | 缺口 | 实施与验收依赖 |
| --- | --- | --- |
| SYNC-01-A / P1 | **生产已修，两套采样器与键盘专项通过**。加入失焦资格及恢复焦点锁存，保留ABI编辑门禁。 | 真实桌面失焦、按住返回及松开再按仍待验收，不能用受控输入代替。 |
| SYNC-01-B / P1 | **生产已修复，专项通过**。三处弹框仅在Enter仍按下时消费；真实弹框回归先红后绿，保留后续新按键。 | 839项输入/模态保护、697项模型、7609项全局、519项附件专项通过；保留身份与修订复核。完整菜单/拖放手势和骨骼兼容警告动态分支未覆盖，不替代焦点保护；接入新资格门后夹具重验831项通过，成功采样仍检查但不累计Check，不能直接比较旧计数。 |
| SYNC-01-C / P2 | **生产已修，真实dialog-enter及sampler专项通过**。旧VMD弹框只消费仍按住Enter。 | 已保留松开后新按Enter实际注册正控制；真实桌面交互待。 |
| SYNC-01-D / P2 | **后备与前台夹具已补，专项通过**。TempFile正常/缺失目录与双候选失败已实测；UnicodePaths模型/相机各在正常及缺失TEMP下通过，日志确认候选来源。 | 真实ACL拒绝、强制碰撞耗尽及真机前台仍待，不称坏TEMP完整套件通过。 |
| SYNC-01 / P0 旧 MME 多采样预览 | **用户报错已在 ToonGrass 验证修复**。D3D9On12 以视口大小的零原点多采样目标承接 MME，并在解析后合成到窗口。 | [宿主入口与真实工程证据](render.md#d3d9on12-下-mme-预览的多重采样)。MME-01 提供真实插件运行条件，REN-02 仍跟踪其他呈现入口、导出和设备恢复。 |
| SYNC-01 / P0 旧 MME 初始化前的设备重置 | **本机已验证修复**。Facade 在 MME 完成初始化后才派发设备丢失及恢复回调。实际 ToonGrass 的 DX9 首帧与 D3D9On12 图片导出分别通过。 | D3D9On12 下四档设置在改变窗口大小前后共导出八张 1920×1080 BMP。无压缩 AVI 回调实测 2×、4×、8×，FXAA 的 H.264 也通过，8× 中途取消后可在同进程以新尺寸重试。继续按 REN-02 核对地面阴影差异、透明输出和其他设备。DX9 场景与 DX12 视口原生时钟的负帧环绕已修复，两种后端均通过免清单 SDK 插件核验。[原生与旧接口时间对照](../../build/signed-effect-clocks-20261123/verification.json) · 原生 DX9 视频首帧时钟已与编辑预览隔离。同一输出帧的 TAA 采样及材质回调共享时钟，两种尺寸的无压缩 AVI 经解码核验。 [导出时钟对照](../../build/output-effect-clocks-20261123/verification.json) · [图片](../../build/on12-still-20261123/verification.json) · [视频](../../build/on12-video-20261123/verification.json) |

B项证据：验收记录（本地证据，未随本文发布）。测试与生产改动均独立核对。

自定义PMX表情分组、完整模型表同名序号粘贴、NV12翻转等已有等价实现；`data/backups`与已移除独立修复工具属于有意差异，不盲目迁回。负帧拖动和散布基础行为已有，但共同历史仍按HIS目标追踪。

剩余重点：`5b55f9a`与`04ce98c`综合提交、`bdf9e8f`真实shell/桌面与发布说明、保存/EMM、真实效果/阴影/AA与导出边界、MMS标记全链路及ABI VMD选区。球面模式1/2/3已有阶段证据（本地证据，未随本文发布）；原生双模型排序范围/精度切换与恢复已有跨物体阶段证据（本地证据，未随本文发布），不重复列为未执行。阴影精度调节及恢复已有阴影精度阶段证据（本地证据，未随本文发布），高精度旧断言已归因并仅修正夹具；原始成对证据与失败（本地证据，未随本文发布）保留。原生最小场景的完整取景和控制柄差异已通过夹具修正闭合，完整画面对照证据（本地证据，未随本文发布）；真实MME/MMV、完整大场景及AA仍待。局部通过不代表SYNC-01完成；Codex原生按独占范围修改，保护既有工作树改动。 静态Review的增强滤波已完成开关画面对照，额外呈现待归因。 原生增强滤波证据（本地证据，未随本文发布）

## ABI-02 负帧与正负跨零共同历史

来源与实现核对：[abi-negative-bound-commands-2026-10-30.md](../../docs/records/abi-negative-bound-commands-2026-10-30.md)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| HIS-01 正负跨零删除粘贴及零帧基准 | **部分实现**。普通启动的模型和相机时间轴删除已接入共同历史。模型覆盖跨零选择、零帧重置及 PMX／PMD 重开。相机模式覆盖相机、灯光、自阴影、重力及附件，DX9 和原生 DX12 均通过撤销重做与 PMM 重开。[模型验收](../../build/ordinary-model-key-deletion-20261119/verification.json) · [相机验收](../../build/ordinary-global-key-deletion-20261119/verification.json) | 跨零粘贴 421/422、目标零帧作者和可见键盘验收继续。依赖：ABI-00、ABI-01。 |
| HIS-02 负帧和跨零拖动共同事务 | **部分实现**。普通宿主以 `PlanSignedGestureKeyMove` 聚合正负选区，同区目标使用私有预览和一次共同提交。原生相机、灯光、自阴影、重力共用跨零偏移和撤销重做。实际窗口覆盖两侧 PMM 重开，保留相机原生插值和父骨骼。[相机验收](history.md#普通相机与环境轨混选跨零拖动) · [环境轨验收](history.md#普通环境轨混选跨零拖动) | 继续附件、模型、参与轨自由曲线和旧式负键的跨零转换，保留插值、作者数据及零帧锚点。前台交互继续验收。依赖：ABI-00、ABI-01。 |
| HIS-03 负数据保活、稳定身份和历史预算 | **部分实现**。缺席附件不阻塞其他负键事务，槽位复用时求值按对象过滤。共同历史 3258 项、基础 407 项通过。普通附件删除、交错撤销重做、通知及 PMM 重开已验证，X／VAC／OBJ 同槽导入可依次撤销和重做。普通 FBX 和 Alembic 的导入、删除及撤销重做可恢复网格、变速及默认播放范围，PMM 重开已验证。内置 MMHack 配合真实旧 MME 已通过附件导入撤销重做、默认效果和动态附件回归。模型保活删除和恢复也已验证。[生命周期记录](history.md#负键生命周期与普通求值核对his-03) · [附件删除与同槽导入验收](history.md#普通附件同槽导入与撤销) | DX9 与 D3D9On12 真实 MME 已验证附件手工整件／逐材质分配、隐藏及同名离屏通道恢复和保存重开。D3D9On12 同时覆盖动态出现的嵌套通道，见[效果分配回归](history.md#附件删除恢复旧-mme-手工分配)。受管原版外部 MMHack 已在 DX9 通过附件删除、嵌套离屏、X／VAC 导入历史、默认 FX 与新进程重开，真实像素和持久偏好保护已通过定向回归。继续验收外部桥的 OBJ／FBX／Alembic 导入历史与创建回调、复杂工程中的离屏组合、同地址代次、全局预算和普通 seek。大量负键及 OOM 拒绝后场景应完整。依赖：ABI-00、ABI-01。 |

## ABI-03 其余原生命令与生产mms.edit迁移

EDIT-01 的单项表情登记（524–527）已接入普通宿主的共同历史。四个按钮和原生插件的区间写回可交错撤销和重做，PMM 保存重开后保留正负关键帧。此项覆盖表情登记，其他命令继续按下表跟踪。[接口、来源与验收](history.md#单项表情登记与插件交错撤销)

来源与实现核对：[edit.md](../../sdk/mms/edit.md)、[integration.cpp](../../src/plugins/integration.cpp)、内部设计参考（未随本文发布）。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| EDIT-01 全部原生命令共同历史迁移 | **部分实现**。普通启动的同名骨骼及表情粘贴已有撤销和保存重开证据。命令 423 已接入模型与相机时间轴。普通宿主已完成命令 229 表情登记、命令 250 强制粘贴及菜单 224 和拖放 VSQ 口型导入事务。命令 255–258 通过 `TryTimelineFrameLineCommand` 将非负帧位置的骨骼、表情、相机和灯光帧行接入共同历史。骨骼、表情、相机与灯光均已验证负播放头下逐笔撤销、重做、零帧合并后的负轨采样及 PMM 重开。旧模型撤销环通过了 30 槽绕回、同址生命周期失效及本地分支清除共同重做的回归。[拖动与帧行验收](history.md#普通时间轴拖动和帧行) · [模型删除验收](../../build/ordinary-model-key-deletion-20261119/verification.json) · [相机删除验收](../../build/ordinary-global-key-deletion-20261119/verification.json) · [普通入口验收](history.md#其余原生命令与生产mmsedit迁移) · [普通强制粘贴夹具](../../build/ordinary-edit-history-20261120/force-paste-ordinary/report.json) | 继续迁移其余入口，并验收需要刚体模式切换的负帧骨骼回放、跨播放头遍历、保活、提交撤销及保存重开。依赖：ABI-02。 |
| EDIT-02 生产 mms.edit 及受控写回 | **普通启动 `mms.edit` 1.0 正式放行。** `AttachEditHost` 接入生产共同历史，跨模型骨骼、表情与插件状态可原子提交，支持失败回滚、窗口撤销／重做及保存重开。[双后端混合事务及独立重开](../../build/edit02-prod-h1b-20261205/ordinary/run-03/receipt.json) · [H1U 总收据](../../build/edit02-prod-h1u-20261205/verification.json) | Facade 受控父绑定写回覆盖 `follow_model`、`follow_bone`。其他旧命令的历史迁移由 EDIT-01 跟踪。[受控父绑定](facade-parent-write.md) |
| ANI-01 动画轨道、层、片段及时间转换服务 | **部分实现**。`mms.scene.evaluate` 1.8–1.12 提供登记骨骼和表情快照、编辑上下文和有符号区间写回。1.13–1.18 提供相机登记键的有符号快照、区间写回、自由曲线采样和正负帧相机自由曲线写回。1.21–1.25 提供灯光、自阴影和重力的冻结采样、有符号登记区间写回，以及负帧登记键、非负帧和零帧前导区间的自由曲线写回。1.26–1.31 提供附件登记键读写、冻结世界变换及正负帧自由曲线写回，含末负帧到零帧。环境和附件曲线随 PMM 保存。 | 动作层、片段、参数动画及时间转换统一事务。依赖：ABI-02。 |
| SCN-01 生成拓扑身份及来源映射 | **待核对并完成**。导入对象稳定ID已有，插件生成拓扑接线仍未证明。 | 生成重排后mesh、bone、binding和material引用闭合，撤销身份一致。 依赖：ABI-02。 |

### 旧插件动作键池与原生 ABI 的需求映射

EVAL-02／REN-01／VAL-01 的纹理读取对照参考头的 `MMDTextureCacheEntry` 与 `MMDDirect3DData::cache`。原生 `mms.scene` 通过 `CaptureBindGeometry` 和 `DescribeTextureResource` 为具名文件纹理提供第 0 级尺寸、D3D9 格式和缓存修订。免清单插件在同一进程重开 PMM、更换同尺寸文件、通过菜单重载后分别读取材质和纹理通道，并持有原快照复核。旧兼容层缓存指针的生命周期和旧插件写回仍待验收。[SDK 契约](../../sdk/mms/README.md) · [旧宿主对照](../../build/texture-metadata-20261124/before-complete/verification.json) · [原生宿主验收](../../build/texture-metadata-20261124/final/verification.json)

原生 DX12 首帧呈现后也通过了这四项纹理验收。几何宿主夹具另行验证 PMD、PMX 和 X 附件的纹理引用及实际缺文件行为。PMD 和 X 保留路径与零描述，PMX 导入器清除缺失路径并返回空引用。[原生 DX12](../../build/texture-metadata-20261124/native-dx12/verification.json) · [几何宿主夹具](../../build/texture-metadata-20261124/geometry-host/report.json)

EVAL-02／VAL-01 的材质读取对照 `mmd_plugin.h` 中的 `MMDMaterialData::edge_enabled` 和 `material_flag`。旧兼容快照通过夹具分别保留两个字段。原生宿主在 `scene_geometry.cpp` 将 PMD 描边映射为 `MmsMaterialV1.flags` 的 `0x10`，PMX 则返回源标志字节。免清单插件在导入和新进程重开 PMM 时逐材质核对了这两种格式。两条线的读写状态分列在[逐字段覆盖表](mmd-plugin-coverage.json)。[旧快照夹具](../../build/pmd-material-flags-20261124/legacy-geometry.log) · [原生宿主修复前](../../build/pmd-material-flags-20261124/before/verification.json) · [修复后](../../build/pmd-material-flags-20261124/final/verification.json)

MME-01 的 PMD 材质名在两条接口上分别验收。2026-11-24 的历史原生插件通过 `MMS_CHANNEL_MATERIALS` 读取 UTF-8 快照，并通过当时的 `MMSGetModelNameW` 读取 UTF-16；旧插件使用内置 Facade 的 `GetMaterialName`，原版 MMEffect 0.37 的列表保留同名文本中的空槽。[原生快照与导入历史](../../build/pmd-plugin-names-20261124/native-final/verification.json)与[原版 MME 列表原文](../../build/pmd-plugin-names-20261124/mme-final/verification.json)继续作为历史证据。当前私有名称导出已退休，改用[scene96的稳定引用名称服务及Facade投影](facade-native-names.md)；这不升级参考头原始名称字段或完整UI兼容状态。来源和传统模型加载语义见[旧插件记录](legacy.md)。

| 需求 ID | 接口与生产入口 | 当前证据 | 本批关系 |
| --- | --- | --- | --- |
| EDIT-01 | 旧 `getMMDMainData` → 自有窗口命令 → `PlanOrdinaryBoneKeys` → 共同历史 | 旧 ABI3 插件通过键池移动和删除正帧，DX9 真实工程通过撤销重做、保存重开和双开隔离。原生命令迁移仍为部分实现。 [兼容验收](legacy.md#普通启动移动与删除骨骼关键帧2026-11-19) | 直接交付旧插件入口 |
| EDIT-01 | 多选骨骼面板及数值对话框 → `ApplyBoneBatch` → 姿态撤销与现有登记入口 | 普通启动的真实 PMX 验证批量输入、双击轴复位、拒绝无效回车、登记及 PMM 重开。共同历史另有绑定夹具覆盖。[操作与证据](history.md#骨骼多选数值输入与登记) | 普通启动沿用本体撤销环，生产共同历史迁移继续跟踪 |
| EDIT-01／ANI-01 | `BoneKeyFrameData::selected`、`physics_disabled` → `PlanBoneKeyPayload` → 共同历史及 PMM V2 | 旧 ABI3 插件在 DX9 和 D3D9On12 普通启动通过字段写回、原子拒绝、撤销重做、PMM 重开及 DX9 双开隔离。已验证动态刚体在模式 2 命中及模式 3 插值区间内的实时切换。 [字段验收](legacy.md#普通启动直接编辑骨骼键选择和物理标记2026-11-21) · [实时切换](legacy.md#旧插件修改当前物理区间的骨骼关键帧) | 跨轨、负帧键池及原生 ABI 的有状态编辑待跟踪 |
| EDIT-01 | 跨模型单键粘贴 → `Cmd400_FramePaste` | 已定位为未绑定夹具绕过 `DeleteModel` 后保留上一模拟模型的曲线历史，导致目标撤销快照拒绝。补齐夹具卸载清理后连续五次通过。普通宿主的真实 PMX 同名轨道粘贴、缺轨整批拒绝、撤销重做和两次 PMM 重开复验通过。[对照与回归](../../build/native-live-bone-motion-20261121/verification.json) | 同名轨道生产目标解析沿用现有实现 |
| EDIT-01／ANI-01 | [`MmsEvaluationApiV1_9`／`V1_10`](../../sdk/mms/evaluation.md#19-骨骼动作区间写回) → `PlanBoneMotionRange` → 共同历史及 PMM | 两个公开入口均通过普通启动、真实 MME、动态刚体 PMX、非法记录和旧快照拒绝、实时刚体切换、撤销重做与 PMM 重开。DX9 验证模式 2，D3D9On12 验证模式 3。[验收](../../build/native-live-bone-motion-20261121/verification.json) | 负播放头及跨零事务中的有状态刚体切换继续跟踪 |
| EDIT-01／ANI-01 | 旧 `getMMDMainData` → 自有窗口命令 → `PlanCameraPoseRegistration` → 共同历史及 PMM | 普通启动验证相机实时姿态和当前关键帧的原子写入、已有键更新、插入、拒绝、撤销重做及保存重开。 [相机验收](legacy.md#普通启动的相机姿态事务2026-11-19) | 已有键池字段由下列事务覆盖 |
| EDIT-01／ANI-01 | 旧 `CameraKeyFrameData` → `PlanOrdinaryCameraKeys` → `PlanSignedCameraMotionRange` → 共同历史及 PMM | 普通启动的参考头 ABI3 探针与真实 MME 在 DX9 和 D3D9On12 通过零帧及正帧同时写回、原子拒绝、实时求值、撤销重做与重开。DX9 双开验证隔离。 [旧插件验收](legacy.md#普通启动直接编辑已有相机关键帧) | 复用既有原生相机区间服务宿主事务。旧式负帧继续验收。键池结构和外亲见下列事务。 |
| EDIT-01／ANI-01 | 参考头 `CameraKeyFrameData::selected` → `CameraKeyMarks` → 共同历史及 PMM | 普通启动改写已有键的选择，负播放头下纯选择保持实时姿态。混合事务覆盖非法值原子拒绝、普通时间轴后续选择的保留、撤销重做、PMM 重开及 DX9 双开。 [选择验收](legacy.md#普通启动直接编辑相机键选择) | 原生 `replaceCameraMotion` 保留既有选择语义。 |
| EDIT-01／ANI-01 | 参考头 `CameraKeyFrameData` → `PlanLegacyCameraSlots` → 原生相机轨道准备与共同历史 | 免清单 ABI3 探针与真实 MME 验证指定空槽、同槽移动、释放、非法链整批拒绝、随后选择的保留、撤销重做及 PMM 重开。原生 SDK 插件复测有符号相机区间接口。 [结构验收](legacy.md#普通启动插入移动与删除相机键) | 旧式负帧和容量扩展继续验收。 |
| EDIT-01／ANI-01 | `MMDMainData::camera_watch_model`、`camera_watch_bone` 及 `CameraKeyFrameData` 外亲 → 原生相机登记／区间事务 | 免清单 ABI3 探针与真实 MME 验证双骨 PMX 的切换、解除、重绑、目标校验、视口焦点、控件同步、撤销重做及 PMM 重开。 [旧插件外亲验收](legacy.md#普通启动编辑相机外亲) | 原生 BIND 及 1.19 世界变换契约沿用既有服务。 |
| EDIT-01／ANI-01 | 旧根相机姿态 → `PlanNegativeCameraPoseRegistration` → 有符号相机历史与 PMM | 免清单 ABI3 与真实 MME 验证负播放头登记、撤销恢复临时姿态、真实 PMX 外亲、小数视角、PMM 重开及原生／自由曲线保留。 [负帧登记验收](legacy.md#普通启动的负帧相机登记) | 自由曲线内修改、负帧键池结构及跟随外亲继续验收。 |
| ANI-01／EVAL-02 | 参考头 `CameraKeyFrameData` → [`MmsCameraMotionKeyV1`](../../sdk/mms/include/mms/evaluation.h) → `CaptureCameraMotion` | 免清单原生 SDK 插件验证有符号登记键、原生控制点与选区、外亲 BIND 身份、预算及工程切换后的只读句柄。[原生相机快照验收](../../build/camera-motion-abi-20261120/verification.json) | 参见下列 1.15 采样；旧插件兼容状态不变 |
| EVAL-02 | 参考头 `CameraKeyFrameData` → [`MmsEvaluationApiV1_15`](../../sdk/mms/include/mms/evaluation.h) → `EvaluationStore::SampleCameraMotion` | 公开冻结轨道的本地连续通道和离散状态。有符号有理时间、后台调用、1.14 前缀、原生控制点及重载后快照结果通过普通启动独立插件验收。[验收](../../build/camera-motion-sample-abi-20261120/verification.json) | 自由曲线采样见 1.16，世界变换见 1.19 |
| EVAL-02 | MMS 相机自由曲线 → [`MmsEvaluationApiV1_16`](../../sdk/mms/include/mms/evaluation.h) → `CaptureCameraMotion`、`FrozenCameraAuthors::Sample` | 免清单插件普通启动验收隐藏键、阶跃、负帧到零、预算、后台读取及 PMM 重载后的快照存续。[验收](../../build/camera-authored-sample-abi-20261120/verification.json) | 自由曲线写回见 1.17 和 1.18 |
| ANI-01／EVAL-02 | [负帧相机 PMM 扩展](../reference/pmm-extensions.md#负数关键帧扩展记录) → `negative_frames::Capture`／`Load` → 1.16 采样 | 独立插件普通启动读取负帧隐藏键和投影阶跃，普通保存重开后新旧来源均保留曲线。负帧回归验证了坏记录整层回退和外亲骨骼重映射。[验收](../../build/camera-negative-author-pmm-20261120/verification.json) | 不新增插件写入负帧自由曲线的接口，其他负帧轨道作者格式继续跟踪 |
| ANI-01／EDIT-02 | [`MmsEvaluationApiV1_17`](../../sdk/mms/include/mms/evaluation.h) → `ReplaceCapturedNegativeCameraCurves` → `PlanSignedCameraAuthorEdit` | 独立插件普通启动批量写回两个负帧相机作者，验证原子拒绝、旧快照、普通撤销重做、移除及 PMM 保存重开。[曲线验收](../../build/camera-negative-curve-edit-abi-20261120/verification.json) · [真实双骨外亲验收](../../build/camera-curve-bind-abi-20261120/verification.json) | 外亲世界变换和与其他编辑类型混合提交仍待 |
| ANI-01／EDIT-02 | [`MmsEvaluationApiV1_18`](../../sdk/mms/include/mms/evaluation.h) → `ReplaceCapturedPositiveCameraCurves` → `PlanPositiveCameraCurveWrite` | 免清单探针在普通启动验证了从负播放头写入非负稀疏曲线、原样重放、原生登记镜像、菜单撤销重做、清除覆盖和 PMM 重开。[验收](../../build/camera-positive-curve-edit-abi-20261120/verification.json) | 输入使用 BIND；真实骨骼的非负自由曲线写入和跨服务混合提交仍待验收 |
| EVAL-02 | 参考头 `CameraKeyFrameData` 外亲 → [`MmsEvaluationApiV1_19`](../../sdk/mms/include/mms/evaluation.h) → `EvaluationStore::SampleCameraTransform` | 免清单独立插件普通启动验证真实 PMX 的平移、旋转、非均匀缩放外亲及正反矩阵，并验证无外亲负时间、后台调用、PMM 重开和跨代拒绝。[验收](../../build/camera-world-transform-abi-20261120/verification.json) | 负时间外亲见 1.20 |
| EVAL-02／ANI-01 | MMS 负帧模型轨道 → [`MmsEvaluationApiV1_20`](../../sdk/mms/include/mms/evaluation.h) → `ModelSamplingState` 与 `BoneSceneSource::EvaluateAt` | 免清单 DLL 普通启动通过四种来源、真实 PMX 骨骼和骨骼／顶点／材质表情、可见性阶跃、负帧相机外亲及 PMM 重开。双 PMX 实测跨模型外亲、真实 IK 的负帧边界、后台求值及重开。[场景验收](../../build/signed-scene-evaluation-abi-20261120/verification.json) · [双模型验收](../../build/signed-dependency-abi-20261120/verification.json) | 其他非模型对象见 EVAL-02 |
| EDIT-01／HIS-03 | 模型删除确认框 → `native_object_commands.cpp` → `CommitObjectRemoval` | 同宿主隔离桌面 D3D9 对照：旧实现弹窗时场景修改深度为一，656640 个标记像素全部未重绘。修复后取消和确定两次弹窗期间主窗口均禁用，场景修改深度均为零；视口重绘覆盖全部 656640 个标记像素。取消保留模型，确定删除后普通撤销恢复模型。[修复前](../../build/delete-modal-present/delete-confirm-xc65kwln/probe.log) · [修复后与撤销](../../build/delete-modal-present/delete-confirm-cnr3tobu/probe.log) | 当前构建的跨后端回归见下一行。 |
| EDIT-01／HIS-03 | 普通模型和附件删除命令 437／473 → `TryDelete`；模态视口刷新 → `PresentViewportPreview` | 隔离桌面验证取消、确认、撤销、重做及再次撤销。附件确认时清除下拉选区会终止删除。D3D9 五次弹窗均覆盖全部 656640 个测试像素。原生 DX12 在 WARP 上从交换链读回五次弹窗期间保留的画面，并逐次验证白→黑→白重绘。[D3D9 模型](../../build/verification/delete-viewport-20261128/delete-confirm-4d4cgtul/model/probe.log) · [D3D9 附件](../../build/verification/delete-viewport-20261128/delete-confirm-4d4cgtul/accessory/probe.log) · [DX12 模型](../../build/dx12-delete-viewport-20261128/delete-confirm-idsptddn/model/probe.log) · [DX12 附件](../../build/dx12-delete-viewport-20261128/delete-confirm-idsptddn/accessory/probe.log) | 硬件 DX12 在创建设备前启用验证层后，同样通过五次弹窗，每帧检查中心 180576 个像素。[硬件模型](../../build/dx12-delete-viewport-20261128/delete-confirm-4apg_gx0/model/probe.log) · [硬件附件](../../build/dx12-delete-viewport-20261128/delete-confirm-4apg_gx0/accessory/probe.log) |
| EDIT-01／HIS-03 | 删除确认框打开及视口再次暴露 → `RequestViewport`／`PresentViewportPreview` | 修复前，确认框内触发重绘后 10 秒仍停在第 1 帧。修复后，普通 Release 加载 PMX，真实点击删除按钮后两次停留时的场景截图均与点击前逐像素一致。取消保留模型及选区，确认移除模型。[普通启动](../../build/delete-modal-release-dx12-cwgxuhnm/summary.json) | 模型与附件在 D3D9、硬件 DX12 和 WARP 上都通过确认、取消、撤销、重做。DX12 模型的 5201 个蓝色像素在弹框前、框内及取消后均可见。测试让宿主响应真实窗口失效消息。[D3D9](../../build/modal-delete-exposure-20261128/verified-dx9/delete-confirm-rrtttdrz/model/probe.log) · [硬件 DX12](../../build/modal-delete-exposure-20261128/verified-hardware/delete-confirm-pbvul19u/model/probe.log) · [WARP](../../build/modal-delete-exposure-20261128/verified-warp/delete-confirm-b4l7yj1r/model/probe.log) |
| EDIT-01／HIS-03 | 分发版普通启动、模型删除确认与撤销 → `OrdinaryObjectMembership`／`RefreshUi` | 在 RTX 4070 Laptop 上用相同的 PMX 对比分发构建。旧版撤销后有 25323 个像素发生变化。新版在两次弹框、取消和两次撤销后，场景区 228803 个像素均与删除前一致。确认与重做均移除模型。[旧版](../../build/model-view-history-20261128/before/delete-view-1qrr9j2k/summary.json) · [新版](../../build/model-view-history-20261128/after/delete-view-qofgixjc/summary.json) | 已验证未跟随相机的模型编辑视角。隐藏宿主另测 52° 正交、68° 透视、重做前再次调整视角、相机键保留及两模型场景的当前帧。[投影与历史](../../build/model-view-history-20261128/matrix.log) · [D3D9 后缓冲](../../build/model-view-history-20261128/device-dx9/delete-confirm-yf5aih2l/model/probe.log) |
| EDIT-01／HIS-03 | `mms.scene.edit` 的 `removeModel` → `CommitObjectRemoval` → 普通窗口撤销与重做 | 从本批 ZIP 解压宿主，在非输入桌面加载原生测试插件。插件删除 PMX 后将 PMD 导入同槽，原始文件不可读时仍可撤销和重做。保存重开后核对逻辑 ID、代次及网格。15 个探针阶段通过，宿主以 0 退出。[原生 DLL 运行报告](../../build/model-view-history-20261128/native-abi/model-import-j0y32hrx/verification.json) | 窗口删除入口另有独立像素验收。插件用例一次超过原有的 20 秒退出时限，最终复测从关闭开始到正常退出耗时 27.6 秒。[解压版截图与差分](../../build/model-view-history-20261128/distribution/delete-view-6sq15t82/summary.json) · [退出日志](../../build/model-view-history-20261128/native-abi/model-import-j0y32hrx/host.log) |
| EDIT-01／HIS-03 | 普通删除和 `mms.scene.edit.removeModel` → 模型保活事务 → MMEffect 0.37 的 `PmdN` 材质分配 | 分发包在 D3D9On12 验证整模 FX、材质 FX 和隐藏状态经两轮撤销及新进程重开恢复，保留另一模型后改的 FX。快照失败时可安全重试。DX9 的原生插件另验证关闭 MME 显示时删除未选模型。同源双实例的 FX 独立恢复。[D3D9On12](../../build/model-mme-history-20261128/release-on12/mme-model-dcjipqvv/result.json) · [DX9 原生插件](../../build/model-mme-history-20261128/native-disabled/mme-model-svya3l3k/result.json) · [同源双实例](../../build/model-mme-history-20261128/same-source/switch-xeb42gah/result.json) | 原版 MMEffect 0.37 的十二层材质离屏链已在 DX9 普通按钮及 D3D9On12 原生插件删除入口通过。两次撤销和新进程重开均逐层保留 FX 及归属；原路径的 FX 取消声明时显示恢复失败。[十二层实测](history.md#模型材质拥有的嵌套离屏通道) |
| EVAL-02／EDIT-01／HIS-03 | `CaptureObjectsRemovalBindings`／普通模型删除 → `CaptureModelParentRemoval` | 普通启动删除真实 PMX 后，负帧相机和存活模型解除对应外亲，旧快照保留。双 PMX 工程通过目标删除、IK 保留、实际同槽复用和保存。定向回归覆盖共同历史恢复原作者及直接删除时清理私有历史中的失效引用。[相机验收](../../build/camera-curve-bind-abi-20261120/verification.json) · [双模型验收](../../build/signed-dependency-abi-20261120/verification.json) · [定向回归](../../build/signed-dependency-abi-20261120/negative-parent-removal.log) | 其他轨道的外亲清理继续跟踪 |
| EVAL-02／ANI-01 | 参考头的 `LightKeyFrameData`、`ShadowKeyFrameData`、`GravityKeyFrameData` → [`MmsEvaluationApiV1_21`](../../sdk/mms/include/mms/evaluation.h) → `CaptureEnvironmentMotion` | 普通启动的免清单 DLL 枚举正负帧登记键，验证原生与作者曲线、精确阶跃、后台读取及 PMM 重开。[验收](../../build/environment-motion-abi-20261120/verification.json) | 附件采样继续跟踪 |
| ANI-01／EDIT-01 | 三类环境登记键 → [`MmsEvaluationApiV1_22`](../../sdk/mms/include/mms/evaluation.h) → `ReplaceCapturedEnvironmentMotion`／`PlanSignedEnvironmentMotionRange` → 共同历史及 PMM | DX9 和原生 DX12 普通启动验证跨零写入、普通撤销重做、自阴影控件同步、目标轨道失效判断、自由曲线保留及 PMM 重开。[DX9](../../build/environment-motion-write-abi-20261120/verification.json) · [DX12](../../build/environment-motion-write-abi-20261120/verification-dx12.json) | 旧插件直接键池写回单独核对 |
| ANI-01／EVAL-02 | [负帧环境 PMM 扩展](../reference/pmm-extensions.md#负数关键帧扩展记录) → `negative_frames::Capture`／`Load` → 1.21 环境采样 | DX9 和原生 DX12 普通启动验证三轨原生与自由插值、隐藏阶跃、空闲态登记编辑后的行索引和 CRC 重绑定、保存重开、旧来源保持以及过期扩展回退。定向测试覆盖坏数据整条回退和选区。[DX9](../../build/environment-author-pmm-20261120/verification.json) · [DX12](../../build/environment-author-pmm-20261120/verification-dx12.json) · [定向测试](../../build/environment-author-pmm-20261120/ctest.log) | 零帧前导区间见 1.25 |
| ANI-01／EDIT-01 | 已登记负帧环境关键帧 → [`MmsEvaluationApiV1_23`](../../sdk/mms/include/mms/evaluation.h) → `ReplaceCapturedNegativeEnvironmentCurves`／`PlanSignedEnvironmentAuthorEdit` → 共同历史及 PMM | 独立插件经普通启动写入三轨的自由曲线与原生模式，验证原始端点、隐藏阶跃、贝塞尔采样、轨道失效、同轨道原子提交、普通撤销重做及保存重开。[DX9](../../build/environment-curve-write-abi-20261120/verification.json) · [DX12](../../build/environment-curve-write-abi-20261120/verification-dx12.json) | 零帧前导区间见 1.25 |
| ANI-01／EDIT-01 | 非负环境自由曲线 → [`MmsEvaluationApiV1_24`](../../sdk/mms/include/mms/evaluation.h) → `ReplaceCapturedPositiveEnvironmentCurves`／`PlanPositiveEnvironmentCurveWrite` → 共同历史及 PMM | DX9 和原生 DX12 普通启动验证三轨稀疏曲线的原生镜像、负帧播放头下的写回、清除覆盖、原生零帧续接、负帧记录原样保存及 PMM 重开。[DX9](../../build/environment-positive-curve-abi-20261120/verification.json) · [DX12](../../build/environment-positive-curve-abi-20261120/verification-dx12.json) | 零帧前导区间见 1.25 |
| ANI-01／EVAL-02／EDIT-01 | 末负帧到零帧的环境区间 → [`MmsEvaluationApiV1_25`](../../sdk/mms/include/mms/evaluation.h) → `PlanSignedEnvironmentTailEdit`／`negative_frames::sampling::Track`／`CaptureEnvironmentMotion` → 独立 PMM 扩展 | 验证独立冻结状态读取、三轨写回、精确阶跃和原生插值、末键变化及撤销、普通保存重开、损坏扩展回退和旧接口兼容。[DX9](../../build/environment-zero-tail-abi-20261120/verification.json) · [DX12](../../build/environment-zero-tail-abi-20261120/verification-dx12.json) | 其他非模型对象见 EVAL-02 |
| ANI-01／EVAL-02 | 参考头 `AccessoryKeyFrameData` → [`MmsEvaluationApiV1_26`](../../sdk/mms/include/mms/evaluation.h) → `CaptureAccessoryMotion`／`FrozenAccessoryMotion::Sample` | 免清单 DLL 普通启动验证真实附件登记键、隐藏采样点、离散边界、稳定的外亲模型和骨骼、后台读取、预算、1.25 表边界、普通保存重开、同槽复用和来源存续。[DX9](../../build/accessory-motion-abi-20261120/verification.json) · [原生 DX12](../../build/accessory-motion-abi-20261120/verification-dx12.json) · [定向测试](../../build/accessory-motion-abi-20261120/ctest.log) | 登记键写回见 1.28 |
| EVAL-02 | `AccessoryKeyFrameData` 的外亲和原生 `AccessoryPlacement` → [`MmsEvaluationApiV1_27`](../../sdk/mms/include/mms/evaluation.h) → `SampleAccessoryTransform` | 免清单 DLL 用真实骨架和附件验证有符号外亲世界矩阵、刚性与非均匀尺度的区别、后台调用、错时或跨代拒绝和保留快照。普通定位正负帧与实时渲染附件矩阵对照。[DX9](../../build/accessory-world-abi-20261120/verification.json) · [原生 DX12](../../build/accessory-world-abi-20261120/verification-dx12.json) · [1.26 兼容](../../build/accessory-world-abi-20261120/compatibility-1.26.json) | 独立有状态物理求值继续跟踪 |
| ANI-01／EDIT-01 | 参考头 `AccessoryKeyFrameData` → [`MmsEvaluationApiV1_28`](../../sdk/mms/include/mms/evaluation.h) → `PlanSignedAccessoryMotionRange` → 共同历史及 PMM | DX9 和原生 DX12 普通启动验证跨零替换、正负帧插入、区间删除、选区、BIND、过期源和无效请求、撤销重做、保存重开与已有正帧自由曲线保护。[DX9](../../build/accessory-range-abi-20261120/verification.json) · [原生 DX12](../../build/accessory-range-abi-20261120/verification-dx12.json) · [1.27 兼容](../../build/accessory-range-abi-20261120/compatibility-1.27.json) | 负帧附件自由曲线见 1.29 |
| ANI-01／EVAL-02／EDIT-01 | 附件负帧自由曲线 → [`MmsEvaluationApiV1_29`](../../sdk/mms/include/mms/evaluation.h) → `PlanAccessoryAuthorEdit`／`negative_frames::Capture` 和 `Load` | DX9 与原生 DX12 普通启动验证三种模式、隐藏贝塞尔和阶跃外亲、普通撤销重做、保存重开和损坏记录回退。定向回归覆盖 BIND 骨骼重映射、缺席槽、删除所绑模型、同槽复用及撤销恢复。[DX9](../../build/accessory-curve-abi-20261120/verification.json) · [原生 DX12](../../build/accessory-curve-abi-20261120/verification-dx12.json) · [定向 PMM](../../build/accessory-author-pmm-20261120/verification.log) · [外亲回归](../../build/accessory-author-history-20261120/verification.log) | 附件非负自由曲线见 1.30 |
| ANI-01／EVAL-02／EDIT-01 | 附件非负自由曲线 → [MmsEvaluationApiV1_30](../../sdk/mms/include/mms/evaluation.h) → ReplaceCapturedPositiveAccessoryCurves → PlanPositiveAccessoryCurveWrite → 共同历史及 PMM | 普通启动的免清单 DLL 在 DX9 和原生 DX12 各通过 14 步，覆盖稀疏通道、隐藏外亲、原生登记镜像、拒绝无效写入、撤销重做、PMM 重开和负帧记录保留。[DX9](../../build/accessory-positive-curve-abi-20261120/verified-dx9/accessory-positive-qpermrys/verification.json) · [原生 DX12](../../build/accessory-positive-curve-abi-20261120/verified-dx12/accessory-positive-68cff7mp/verification.json) · [定向 CTest](../../build/accessory-positive-curve-abi-20261120/ctest.log) · [1.29 附件回归](../../build/accessory-positive-curve-abi-20261120/verified-1.29/accessory-author-_tbkzytc/verification.json) · [1.24 环境回归](../../build/accessory-positive-curve-abi-20261120/verified-environment-1.24/positive-environment-curve-write-_paipri6/verification.json) · [外亲历史回归](../../build/positive-accessory-transaction-20261120/accessory-parent-regression.log) | 附件末负帧到零帧的自由曲线覆盖见 1.31 |
| ANI-01／EVAL-02／EDIT-01 | 附件末负帧到零帧的区间 → [MmsEvaluationApiV1_31](../../sdk/mms/include/mms/evaluation.h) → ReplaceCapturedAccessoryTail／PlanSignedAccessoryTailEdit → 共同历史及 PMM | DX9 和原生 DX12 的免清单 DLL 各通过 23 步，覆盖工作线程描述、开区间采样、撤销重做、PMM 重开和休眠锚点恢复。[SDK 契约](../../sdk/mms/evaluation.md#131-最后一个负帧键到零帧的附件曲线) · [DX9](../../build/accessory-tail-abi-20261120/verified-dx9/accessory-tail-672xts91/verification.json) · [原生 DX12](../../build/accessory-tail-abi-20261120/verified-dx12/accessory-tail-0abmu6hd/verification.json) · [PMM 回归](../../build/accessory-tail-pmm-20261120/verification.log) · [定向 CTest](../../build/accessory-tail-abi-20261120/ctest.log) · [1.30 附件回归](../../build/accessory-tail-abi-20261120/compatibility-1.30/accessory-positive-cv4kyjzx/verification.json) · [1.25 环境回归](../../build/accessory-tail-abi-20261120/compatibility-environment-1.25/environment-tail-curve-write-poa3p49z/verification.json) | 动作层与独立有状态物理仍继续跟踪 |
| EDIT-01／ANI-01 | [`MmsEvaluationApiV1_14`](../../sdk/mms/include/mms/evaluation.h) → `ReplaceCapturedCameraMotion` → `PlanSignedCameraMotionRange` → 共同历史及 PMM | 一个事务替换区间内登记键，保留零帧基准与区间外数据。负帧原生控制点随 PMM 扩展持久化。 | 逐通道自由曲线和 `mms.edit` 多参与者相机事务另行跟踪 |
| EDIT-02 | [`InitializeRuntime` 挂接编辑宿主](../../src/plugins/integration.cpp) → [公共 `mms.edit` 1.0](../../sdk/mms/edit.md) | 普通 DX9、原生 DX12 宿主可将 `stageMotionBatch` 与插件状态共同提交，独立进程重开后恢复。 | [双后端混合事务及独立重开](../../build/edit02-prod-h1b-20261205/ordinary/run-03/receipt.json) · [H1U 总收据](../../build/edit02-prod-h1u-20261205/verification.json) |
| BAKE-01／EDIT-02 | 独立刚体域烘焙骨骼键 → [`MmsEvaluationApiV1_33`](../../sdk/mms/include/mms/evaluation.h)／[`MmsEditApiV1_3`](../../sdk/mms/include/mms/edit.h) → `EvaluationStore::WriteMotionBatch` → `PlanModelBoneMotionBatch` | DX9、原生 DX12 普通启动及负帧播放头验收跨模型非负区间，受控宿主验收多模型候选共同暂存、取消及提交。 | [运行与二进制回归](../../build/multi-model-bake-20261122/verification.json) |
| BAKE-01／EDIT-02 | 独立仿真与 MMS 负帧作者数据 → [`MmsEvaluationApiV1_34`](../../sdk/mms/include/mms/evaluation.h)／[`MmsEditApiV1_4`](../../sdk/mms/include/mms/edit.h) → `PlanModelBoneMotionBatch`／`negative_frames::PlanBoneMotionBatch` | DX9、原生 DX12 普通启动验收跨零、纯负、正负分列及负帧播放头。受控宿主验收暂存取消和提交。保留 1.10 与 1.33 插件的现有入口。 | [契约](../../sdk/mms/evaluation.md#134-跨模型有符号骨骼区间登记) · [运行与二进制回归](../../build/signed-multi-model-bake-20261122/verification.json) |
| BAKE-01 | 关键帧烧录窗口 → `model_motion_bake::Run` → FBX 原曲线／逐帧导出 | 宿主专项 6296 项通过，独立 ufbx 读回原生和作者曲线、交叉手柄、裁剪、四元数回退、IK 旁支及父子旋转缩放。取消与目标替换保护、普通历史和三语言窗口已验证。该宿主功能未新增公共 SDK；第三方 DCC 的交互导入仍待验收。 | [实现与边界](compute.md#关键帧烧录中的骨骼-fbx-导出) · [验收](../../build/fbx-source-curves-20261130/verification.json) |
| BAKE-01 | 原生冻结网格与独立物理帧 → [`MmsMeshExportApiV1`](../../sdk/mms/include/mms/mesh_export.h) → `EvaluationStore::ExportAlembic`／`FrozenAlembicWriter` | DX9 与原生 DX12 普通启动验证插件工作线程写出实际 ABC，独立物理帧供给、分数帧、取消、目标冲突和读取几何均通过。 | [SDK 契约](../../sdk/mms/mesh-export.md) · [运行证据](../../build/mesh-export-abi-20261122/verification.json) |
| BAKE-01 | 原生冻结网格后台导出 → [`MmsMeshExportApiV1_1`](../../sdk/mms/include/mms/mesh_export.h) → `EvaluationStore::SubmitMeshJob`／`RunMeshJobs` | DX9 与原生 DX12 普通启动验证提交后释放来源、后台采样、取消、排队时的目标冲突、ABC 重读和退出回收。定向夹具验证排队与归属，同步 1.0 DLL 复测通过。 | [SDK 契约](../../sdk/mms/mesh-export.md#11-宿主网格导出作业) · [运行与夹具证据](../../build/mesh-export-jobs-20261122/verification.json) |
| BAKE-01 | 独立刚体域后台烘焙 → [`MmsPhysicsSimulationApiV1_6`](../../sdk/mms/include/mms/physics_simulation.h) → `Store::SubmitBake`／`BakeQueue::Solve` | DX9 与原生 DX12 验证跨零 60 Hz 子步、两模型八键、源域和快照释放、运行中取消及退出回收。与同步 1.5 求解逐字节比较，经既有有符号区间事务登记、撤销重做及 PMM 重开。双插件验证排队取消及归属隔离。 | [SDK 契约](../../sdk/mms/physics-simulation.md#16-宿主后台刚体烘焙) · [运行与二进制回归](../../build/physics-bake-jobs-20261122/verification.json) |
| BAKE-01 | 独立刚体网格后台导出 → [`MmsMeshExportApiV1_2`](../../sdk/mms/include/mms/mesh_export.h) → `Store::FreezeMeshSimulation`／`EvaluationStore::ExportAlembic` | DX9 与原生 DX12 普通启动验证两种起始状态、120 Hz 预滚、跨零 60 fps 双模型 ABC、释放源域及快照、预滚取消与退出回收。导出重读取样与同步独立域对照。 | [SDK 契约](../../sdk/mms/mesh-export.md#12-宿主后台仿真网格导出) · [运行与 ABI 回归](../../build/physics-mesh-export-20261122/verification.json) |
| BAKE-01 | 工程源层缓存候选与发布 → [`MmsMeshExportApiV1_3`](../../sdk/mms/include/mms/mesh_export.h) → `EvaluationStore::PublishProjectMeshCache`／`CacheHistory` | 普通启动的免清单插件验证候选、预滚取消、版本和线程拒绝、双模型批量发布、逐笔撤销重做、PMM 与相对旁文件重开。 | [SDK 契约](../../sdk/mms/mesh-export.md#13-工程网格缓存候选与发布) · [运行与 ABI 回归](../../build/project-mesh-cache-20261122/verification.json) |
| BAKE-01／REN-02 | 附件导入及工程网格旁文件 → `ReplayAccessoryMesh`／原生 DX12 → 视口及有序导出回调 | 普通启动的免清单插件回读真实 GPU 索引及顶点，覆盖局部 Alembic、实时 FBX、多材质、变化拓扑、父骨骼、世界缓存边界、导入撤销重做及重开。透明 MOV 验证逐帧双采样和解码。 | [运行与回归](../../build/dx12-accessory-cache-20261122/verification.json) |
| EVAL-02／BAKE-01 | 原始附件网格及附件运动 → [`MmsEvaluationApiV1_35`](../../sdk/mms/include/mms/evaluation.h) → `CaptureAccessoryGeometry`／`FreezeAccessoryPlayback` | DX9 和原生 DX12 普通启动验证 Alembic 变化拓扑及材质段、实时 FBX、带外亲的局部矩阵、世界缓存进入及离开区间，以及切换工程后重用冻结源和已保留网格帧。 | [SDK 契约](../../sdk/mms/evaluation.md#135-冻结附件网格帧) · [运行与 1.34 前缀回归](../../build/accessory-mesh-abi-20261122/verification.json) |
| BAKE-01 | 冻结附件几何 → [`MmsMeshExportApiV1_4`](../../sdk/mms/include/mms/mesh_export.h) → `ExportAccessoryProjectCache`／`CacheHistory` | 普通启动验证 Alembic 和 FBX 同批后台生成、取消、过期拒绝、撤销重做、旁文件和 PMM 重开。原生 DX12 有序导出回读确认区间内外几何、拓扑及双采样。 | [SDK 契约](../../sdk/mms/mesh-export.md#14-工程附件网格缓存候选) · [运行与 1.3 回归](../../build/accessory-cache-authoring-20261122/verification.json) |
| ANI-01 | [`evaluation.h`](../../sdk/mms/include/mms/evaluation.h) 的 `MmsEvaluationApiV1_8` 至 `MmsEvaluationApiV1_12` | 骨骼快照和区间写回覆盖原始插值、物理标记和选区。1.11 对应参考头 `MMDModelData::morph_keyframe`，公开有符号表情键、选择器和 BIND 身份。1.12 支持表情轨道有符号区间替换，PMX 和 PMD 均通过普通启动的撤销、重做和 PMM 重开。[表情读取验证](../../build/morph-motion-abi-20261119/verification.json) · [表情写回验证](../../build/morph-motion-write-abi-20261119/verification.json) | 负帧自由曲线写回、跨零拖动和动作层继续验收 |
| MME-01 | 旧 MME 0.37、MMDFacade 与工程重载 | ToonGrass 在真实 MME 下通过键池回归和版内共享缓存隔离。内置桥已合并到 `MMDFacade.dll`，实际通过双开、两套渲染路径和效果重开。原版外部桥通过 DX9 回归。内置桥在 DX9 私有桌面的 D3D9Ex 回退下通过了 PMD 导入、材质名显示和新进程重开。移动安装与其余效果链项继续验收。 [旧 MME](legacy.md#旧mme包装剩余验收) · [材质窗口实测](../../build/pmd-plugin-names-20261124/mme-final/verification.json) | 运行依赖及共存证据 |
| MME-01／EDIT-01 | 参考头 `getMMDMainData`／`HookEffectGetDesc` → `LegacyMainDataBinding::WorkerScope` → 冻结 CPU 投影 | 真实 D3DX 普通／迁移模式 18 项及编译停止／异常 36 项通过；并发、递归、旧代保活、同帧草稿、UI 提交后立即读取、跨包替换及卸载已验证。工作线程私有写入拒绝且不改宿主及历史。35 项免配置场景分发、40 项隐藏窗口加载、CPU 边界及真实 MME 普通启动分别记录。 | [源码和验收边界](legacy.md) · [本轮证据](../../build/legacy-effect-worker-20261130/verification.json)。mesh COM、任意线程实时写回、晚加载模块及其余方法仍未完成。本轮没有新增公共原生 SDK ABI。 |
| SAVE-02 | 工程保存入口 → [`mms.project-effects` 1.0](../../sdk/mms/include/mms/project_effects.h) → `ProjectSave::CaptureEffects`／`PublishFrozenProjectPair`／`ProjectSave::Complete` | DX9 和原生 DX12 的普通宿主与真实 DXFX12 验证另存双快照、原地保存失败重试、定时备份轮转、增量编号、写入硬中断、恢复再中断、外层暂存清理及各代重开。已验证过期回执、较新编辑、另存和定时备份中的状态失效和注销，以及定时备份缺失回执与旧备份清理失败并发时的提示。已验证旧 EMM 或旁车单独占用和解锁后重试。备用文件组按持久化决定恢复，覆盖改名回滚失败、提交后删除失败、外部文件替换及真实进程终止。普通启动进程的未处理异常通过备份轮转、捕获失败时保留旧组、回执失效后重开新组。 [保存语义](project.md#新emm保存契约与实施顺序) · [手动另存证据](../../build/save-provider-loss-20261123/verification.json) · [定时备份证据](../../build/autosave-provider-loss-20261123/verification.json) · [占用与轮转证据](../../build/autosave-companions-20261123/verification.json) · [崩溃备份证据](../../build/save-pair-native-20261122/fatal-backup-verification.json) · [旧备份清理恢复](../../build/backup-retirement-20261123/verification.json) · [发布前暂存与移交](../../build/guarded-stages-20261123/verification.json) | 兼容路径的发布前暂存及断电后的磁盘状态仍待验 |

## ABI-04 统一预算下的视频raw捕获与生产接线

来源与实现核对：[abi-cache-approved-initialization-2026-10-29.md](../../docs/records/abi-cache-approved-initialization-2026-10-29.md)、[abi-video-source-lifetime-2026-10-29.md](../../docs/records/abi-video-source-lifetime-2026-10-29.md)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| VID-01 统一预算raw捕获与取消 | **部分实现**。当前批准接口仅元数据；统一准入下raw捕获/取消尚未连接。 | 不重复计费，取消不发布半份来源并保留可恢复凭据。 依赖：ABI-03。 |
| VID-02 视频激活、帧租约和线程退休 | **部分实现**。子进程退休与原路径MF真实WinMain关闭证据保留；新增视频背景主帧/协调器、8倍MSAA/无MSAA下24/60 FPS非零起帧完成、取消及同源重试通过。视频背景操作证据（本地证据，未随本文发布） 同步join、打开等待和短期帧指针仍在。 | 统一来源保活、阻塞读取消、非阻塞线程退休、帧上传租约和FFmpeg生产退出仍待。导出成功不代表这些能力完成。依赖：ABI-03。 |
| VID-03 视频菜单、PMM和共同历史接线 | **未实现**。已核对菜单和V1/V2仍走路径OpenVideo；来源入口调用者仅专项测试。 | 导入重开、撤销重做、取消和独立进程恢复一致。 依赖：ABI-03。 |

## ABI-05 UI生产迁移、刷新及布局能力缺口

UI-06 的编辑器开关读取涉及两条接口。旧插件通过 `getMMDMainData` 读取参考头的 11 个布尔字段，其中角色半透明字段与宿主状态的偏移相差一字节。原生插件可通过 `mms.scene` 1.2 的 `readEditorFlags` 获取相同开关，`CreateSceneStore` 在 UI 线程读取宿主当前值。普通 Release 加载 MMEffect 0.37、旧插件探针和原生探针后，11 项各自的初始、切换和恢复读数均与界面一致。两项入口均提供只读观察，开关写入与历史仍需单独验收。[参考头映射](../../src/plugins/legacy_root_fields.inc) · [SDK 契约](../../sdk/mms/README.md#场景读取) · [两类插件与界面对照](../../build/view-flags/vf-83nfvk89/verification.json)

原生场景读取契约的 81 项检查通过，覆盖线程、停止与解绑、输出结构版本和失败时保留原值。旧接口另有拒绝混合修改的检查，验证把相机移动与任一只读开关同时提交时，宿主相机、开关和历史均保持原值。[原生场景契约](../../build/legacy-view-flags-20261128/scene-contract-host.log) · [旧接口与历史检查](../../build/legacy-view-flags-20261128/legacy-contract-host.log)

来源与实现核对：[PLUGIN_UI_PRESENTATION.md](../../docs/PLUGIN_UI_PRESENTATION.md)、[layout-session.md](../../sdk/mms/layout-session.md)、内部设计参考（未随本文发布）、内部设计参考（未随本文发布）。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| UI-01 本体全区域布局与绘制调度迁移 | **部分实现**。P0 子项 `UI-VIEWPORT-RESIZE-PREVIEW-01` 已完成：侧栏、底部分隔条和窗口尺寸拖动保留 GPU 静态画面并等比缩放。原生 DX12、经典 DX9、真实 MME-On12 共 21 组手势、126 个中间画面通过，未新增 CPU 图像读回；后台测试未取得前台。[实现与边界](../development/viewport-resize-preview.md) · [本批证据](../../build/viewport-resize-preview-20261130/verification.json)。其他区域调度和公开 UI 服务继续单独验收。 | 唯一布局所有者，同几何绘制命中；纯UI不新增场景帧，遮挡媒体模态导出正确。 依赖：ABI-01。 |
| UI-02 DOCK、跨挂载根及本体控件操作 | **生产未开放**。layout.session1.2只支持同根换组；DOCK及跨根仍未开放。 | 身份和草稿所有权稳定，取消不覆盖新操作，真实能力与几何一致。 依赖：ABI-01。 |
| UI-03 通用事件传播和受预算任务 | **未实现**。DATA和属性订阅已有，通用events/tasks仍无正式接线。 | 因果循环、预算、取消停止和修订语义有独立验证。 依赖：ABI-01。 |
| UI-04 几何、样式、CPU绘制、输入和呈现服务 | **未实现**。manager没有这些独立服务；layout.session已实现须排除旧提案状态。 | 复用同一身份和队列，输入捕获、动画取消、绘制命中一致。 依赖：ABI-01。 |
| UI-05 第二宿主复用及实时交互 | **待核对并完成**。native_ui包存在，独立宿主与真实视觉性能条件需逐项核证。 | 独立项目不依赖MMS私有结构；DPI三语IME拖动验证，默认松手模式保留。 依赖：ABI-01。 |
| UI-06 全部原生UI枚举与命令属性语义关联 | **部分实现**。现有目录只覆盖注册树、已物化主菜单及已登记主控件，仍声明原生覆盖不完整。 | 以菜单资源、WM_COMMAND分派、动态菜单生成位置及对话框登记表并集对账；隐藏和未创建元素保留语义描述，操作控件关联命令、属性或明确只读语义。查询无副作用，身份及快照可靠。枚举依赖ABI-01；可写业务接线依赖EDIT-01、EDIT-02。 |

本项依据：内部设计参考（未随本文发布）、[当前只读目录边界](../../sdk/mms/ui-catalog.md)、[原生发布实现](../../src/plugins/native_ui_catalog.cpp)。目录可读不授予布局写入或命令执行权限；尚未接入的业务属性不能用“受限”标记代替完成。

## ABI-06 独立场景求值剩余能力

来源与实现核对：[evaluation.md](../../sdk/mms/evaluation.md)、[pmx_load.cpp](../../src/model/pmx_load.cpp)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| EVAL-01 PMX2.1、QDEF、flip和impulse | **部分实现**。完整配置可加载 PMX 2.1。免清单插件通过普通启动打开由 PMX 2.1 与 VMD 保存的 PMM。1.5 网格接口验证 QDEF，1.4 骨架及 1.5 网格接口验证翻转权重，1.32 的有序冲量可按模型身份自动绑定到工程捕获的独立刚体域。物理服务 1.4 可读取模式 1 和 2 重组后的骨架及蒙皮网格。[QDEF](../../build/pmx21-gravity-20261121/native-qdef/summary.json) · [翻转](../../build/frozen-flip-20261121/verification.json) · [工程冲量](../../build/physics-project-capture-20261121/verification.json) · [物理骨骼网格帧](../../build/physics-pose-frame-20261122/verification.json) | 验收整段动作烘焙与导出。依赖：ABI-01。 |
| EVAL-02 非模型对象、动作层和独立物理求值 | **部分实现**。1.7 已有骨架网格材质，1.19 与 1.20 支持用同源骨架帧求值正负帧的外亲相机变换，1.21 提供灯光、自阴影和重力的冻结登记键及有符号采样，1.26 与 1.27 提供附件局部轨道、外亲身份和世界变换。1.35 开放冻结附件网格。物理服务 1.4 生成物理后的有符号骨架或蒙皮网格帧，支持同源校验、来源与域释放后继续读取。[物理场景](../../build/physics-pose-frame-20261122/verification.json) · [附件网格](../../build/accessory-mesh-abi-20261122/verification.json) | 继续动作层与完整有状态场景求值。验收完整依赖冻结、主播放头与历史稳定，以及取消和停止。依赖 ABI-01。 |

## ABI-07 计算、绑定、烘焙与MMV等价服务

来源与实现核对：内部设计参考（未随本文发布）、内部设计参考（未随本文发布）、[manager.cpp](../../src/plugins/manager.cpp)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| CMP-01 公共计算和CPU变形器 | **未实现**。正式SDK和manager无完整compute提供者服务；`mms.scene` 仅支持 `MMS_STAGE_BIND` 且 `scene_host.cpp` 将各对象修订号共用为全局值（`poseRevision=1`），DX12 缺少同设备有序 GPU 变形与输出覆盖口、DX9 缺少原生 VB/IB 借用与免二次拷贝注入。详见[减负与零搬运 ABI 完善方案](compute.md#减负与零搬运-abi-完善方案对照旧-mmv4mms-卡顿瓶颈)。 | CPU与DX12同设备示例真实变形；`mms.scene` 补齐真分对象/分通道修订号与 O(1) `queryRevisions`；DX12 在 `skin.Submit` 后、`SortTransparent`/`PrepareShadow` 前支持多插件有序 GPU 变形覆盖且零回读；DX9 支持原生 VB/IB 借用与单次写入注入；拒绝候选不推进状态，保留 Win7/CPU 路径。全部拍扁进 1.0 ABI。 依赖：ABI-03、ABI-06。 |
| CMP-02 绑定、参数轨道和层结果写回 | **未实现**。现有MMV内部能力不等于新binding公共服务。 | 骨骼绑定Morph生成结果写回，层顺序参数轨道统一版本事务和预算；与零搬运几何覆盖路径共用稳定对象/材质身份。 依赖：ABI-03、ABI-06。 |
| CMP-03 刚体关节形状及跨对象仿真域 | **部分实现**。[`mms.physics.backend` 1.0–1.2](../../sdk/mms/include/mms/physics_backend.h) 提供求解器生命周期、刚体／软体子步、结果写回和回退。[`mms.physics.simulation` 1.0–1.5](../../sdk/mms/include/mms/physics_simulation.h) 通过 CPU 求解器公开固定步长事务、工程刚体及关节捕获、同源冲量映射、冻结骨骼驱动以及物理后的骨架和蒙皮网格。`EvaluationStore::EvaluatePhysicsFrame` 使用场景额度及句柄寿命，由 `BoneSceneSource::EvaluateAt` 调用原生读回。1.5 通过 `ReadBakedBoneKey` 返回本地键，普通启动验证模式 1 和 2 对单模型登记有一致的采样姿态、保存重开和原 1.4 插件二进制兼容。[外部后端](compute.md#软体求解器世界生命周期) · [独立域](../../build/physics-simulation-20261121/verification.json) · [工程捕获](../../build/physics-project-capture-20261121/verification.json) · [冻结骨骼驱动](../../build/physics-frozen-kinematics-20261121/verification.json) · [物理骨骼网格帧](../../build/physics-pose-frame-20261122/verification.json) · [烘焙骨骼键](../../build/physics-bake-keys-20261122/verification.json) | 1.5 的工程播放网格缓存可从零帧重跑内置软体物理。继续独立域的任意状态软体步进、形变碰撞体及复杂跨模型约束。依赖：ABI-03、ABI-06。 |
| BAKE-01 层缓存、可取消烘焙和最终几何导出 | **部分实现**。独立刚体域 1.6 提供可取消的后台刚体烘焙，场景求值 1.33／1.34 发布跨模型非负及有符号骨骼区间。`mms.mesh.export` 1.0–1.5 提供同步与后台 ABC、独立物理网格、模型和附件工程缓存候选及可撤销发布。1.5 从工程零帧重建私有播放世界，生成含 PMX 软体的源顶点缓存。模型及附件缓存接入 DX12 视口和有序导出。[后台刚体烘焙](../../build/physics-bake-jobs-20261122/verification.json) · [后台刚体 ABC](../../build/physics-mesh-export-20261122/verification.json) · [模型回放](../../build/dx12-project-cache-20261122/verification.json) · [附件缓存生成和回放](../../build/accessory-cache-authoring-20261122/verification.json) · [软体缓存生成和回放](../../build/playback-mesh-cache-20261122/verification.json) | 继续渲染效果输出层、可取消的后台软体缓存及完整几何替换；向外部形变器开放 `mms.mesh.export` 自定义帧源接入与已烘焙缓存区间抑制标志（见[零搬运方案](compute.md#减负与零搬运-abi-完善方案对照旧-mmv4mms-卡顿瓶颈)）。依赖 ABI-03 和 ABI-06。 |

## ABI-08 完整渲染器、后期、多视口与设备扩展

来源与实现核对：[render.md](../../sdk/mms/render.md)、[PLUGIN_VIEWPORT_RENDERING.md](../../docs/PLUGIN_VIEWPORT_RENDERING.md)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| REN-01 完整渲染器和有序后期 | **部分实现**。`mms.render.dx12.postprocess` 1.0 已提供原生 DX12 编辑预览的优先级、独立命令列表、失败隔离、资源保留与设备代次退休。1.1 已接入导出最后一次采样后的有序后期，通过独立导出、双阶段次序、旧主录制者共存和失败重试。[预览](render.md#dx12-编辑预览有序后期接口) · [导出](render.md#dx12-导出有序后期接口) | 双插件验收覆盖原生预览和透明 MOV 后期设备移除、失效代次退休及同进程重试。完整渲染器、其他后端后期及相机灯光、材质 Toon 阴影描边、颜色空间与租约组合继续验收；补齐 DX9/DX12 纹理句柄（含共享 Toon）与贴图 `revision` 直供、同设备 GPU 纹理借用及与有序 GPU 变形管线的零拷衔接（见[零搬运方案](compute.md#减负与零搬运-abi-完善方案对照旧-mmv4mms-卡顿瓶颈)）。 依赖：ABI-06、ABI-07。 |
| REN-02 多视口、DX12及BakePreview呈现统一 | **部分实现**。DX9帧入口和恢复已有，其他呈现路径未统一。 | 尺寸代次租约检查及设备恢复，不同入口状态不串扰。 依赖：ABI-06、ABI-07。 |
| REN-03 DX12 独有 FX 与现代管线作者入口 | **未实现**。宿主 `MmsDx12ViewportFrameV1` 已提供 DX12 设备、命令列表、蒙皮顶点/索引、材质、对象、相机与时间轴，但 `DXFX12`（`MME-RE-Native/src/mmeffect/native_dx12/fx_source.hpp`）的 `FxPass` 仍仅开放旧 MME 的 VS/PS 语义，内部 Compute 仅限程序化纹理生成与快照读回，未向效果作者开放现代 DX12 能力。 | 需按阶段补齐：① **通用 Compute Pass 与 Dispatch**：`FxPass` 支持 `ComputeShader`（CS 5.0/6.x）、脚本 `Dispatch(x,y,z)` / `DispatchIndirect` 及自动 UAV/SRV 屏障；② **持久 GPU Buffer 与可写纹理 UAV**：向 `.fx` 开放 `RWStructuredBuffer` / `StructuredBuffer` / `RWByteAddressBuffer` / `AppendStructuredBuffer` 与跨帧持久 `RWTexture2D/3D`（含清零、时间轴重置/seek 策略与尺寸绑定）；③ **现代 HLSL SM 6.x / DXC 编译链与无绑定资源**：开放 DXC（SM 6.0–6.6）、Wave Ops、Bindless / Descriptor Indexing 与 16-bit/float16 优化；④ **GPU 驱动间接绘制与扩展着色器阶段**：支持 `DrawInstancedIndirect` / `DrawIndexedInstancedIndirect`（GPU 粒子/剔除）以及按需扩展 Geometry / Tessellation / Mesh & Amplification Shader；⑤ **宿主侧 DX12 独有数据补齐**：在 `MmsDx12ViewportFrameV1` 拍扁 1.0 中按需补充前帧运动矢量/历史深度、DXR 加速结构（BLAS/TLAS，供 `RayQuery` 实时阴影/反射/AO）与共享贴图 SRV/修订号直供。 依赖：REN-01、CMP-01。 |

用户追加优先项 **REN-02 DX12 视频导出接口**。原生 ABI 1.9 提供版本协商、录制者选入、视频帧与采样上下文、编码门控和设备代次退休。1.21 开放帧准备、预处理及录制中的视频采样信息。1.24 开放单视图透明 MOV 选入和当前导出模式查询。1.25 开放图片序列、单张图片选入及模式探测。两种图片入口均实测全部七种菜单格式、取消后重试及旧插件回退。单张导出另通过负帧和覆盖已有图片时的回调失败验收。普通视频的失败后重试和透明 MOV 的逐帧 Alpha、回调失败、取消与同进程重试均保留证据。原生 DX12 预览及透明 MOV 的设备移除已经验证同进程恢复，覆盖退休、保留原文件和重试。`mms.render.dx12.postprocess` 1.1 接入输出帧收敛后的后期，原生 DX12 普通菜单验证独立单样本导出及三样本主录制共存。[导出后期验收](render.md#dx12-导出有序后期接口) 立体、其他呈现入口的设备恢复及其他编码器继续验收。[SDK 契约](../../sdk/mms/dx12-viewport.md#视频导出) · [渲染验收](render.md#dx12-视频导出接口)

## ABI-09 格式与数据扩展提案落地

来源与实现核对：[PLUGIN_DATA_EXTENSIONS.md](../../docs/PLUGIN_DATA_EXTENSIONS.md)、[manager.cpp](../../src/plugins/manager.cpp)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| FMT-01 格式读取预览转换导出提供者 | **已纳入目标，接口待设计**。format服务仍为提案，当前提供者注册只接serializer。 | READ/INSPECT/EDIT/EXPORT/CONVERT分别声明；冻结导出和转换损失清晰。 依赖：ABI-03。 |
| DATA-01 公共schema、专有块与未知数据保留 | **已纳入目标，接口待设计**。serializer字节不自动成为data schema/read/edit公共对象。 | 缺插件不丢数据；原字节、可重写和依赖失效分明，诊断进入事务。 依赖：ABI-03。 |
| DATA-02 拓扑、面角UV、纹理内容和约束编辑 | **部分实现**。`mms.scene` 1.1 的 `acquireTextureImage` 通过 `SceneStore`、`CopySceneTextureImage` 和 `RenderImageStore` 复制具名四通道纹理的第 0 级，向同一插件发放受预算约束的 CPU 图像租约。普通插件验证后台读、保活、重载和缺文件返回值。[接口契约](../../sdk/mms/render-image.md#读取场景纹理) · [旧宿主协商](../../build/scene-texture-image-20261124/before/verification.json) · [DX9](../../build/scene-texture-image-20261124/final-dx9/verification.json) · [原生 DX12](../../build/scene-texture-image-20261124/final-dx12/verification.json) · [模型、附件与格式夹具](../../build/scene-texture-image-20261124/geometry-formats/scratch/report.json) | 继续拓扑、面角属性和约束编辑，以及其他纹理格式与多级 mip。验证稳定 ID 映射、未知节点保留及导出损失。依赖 ABI-03。 |
| CFG-01 旧MMV配置显式导入与无损失败恢复 | **未实现**。旧runtime通知和serializer未知字节保留均不等于新ABI配置迁移。 | VMM/VEM/EMM/EMD由对应导入器显式导入；对象预设、绑定、层和参数轨道同笔发布、保存重开。取消失败保留原文件及工程，不静默丢弃或自动加载。依赖：FMT-01、CMP-02、EDIT-02。 |

本项来源：内部设计参考（未随本文发布），详细边界见[格式与配置迁移](formats.md#旧mmv配置迁移)。

## ABI-10 旧MME包装剩余验收

MME-01 的普通旧插件缓存路径错误 206 已修复。旧构建在 254 个 UTF-16 单元的缓存路径装载 ABI3 探针失败。分发版使用原文件名、相同缓存布局及 DLL 字节，在 195、254、284 单元路径与 MME 0.37 同时加载，冷启动和原地重开均通过。独立查询进程模块核对了实际文件身份。原生插件的免清单、嵌入元数据及外部清单也通过长源路径和相邻依赖验证。[普通启动对照](../../build/vpath/release-comparison.json) · [旧插件与原生加载器](legacy.md#普通插件的长路径加载2026-11-28)

同一分发版上，原版 Effekseer 0.25 从 285 单元缓存路径加载，冷、热启动均验证了真实菜单、模型绘制回调与销毁。独立材质观察器在隔离桌面支持 D3D9Ex 辅助设备。余项包括具体粒子效果的渲染结果及网络共享路径。[Effekseer 运行记录](../../build/abi-loader-path-20261128/package/eff-ne28iatp/verification.json) · [四项加载与发现契约](../../build/abi-loader-path-20261128/verified-contracts.log)

来源与实现核对：[LEGACY_MME_PACKAGES.md](../../docs/LEGACY_MME_PACKAGES.md)、内部设计参考（未随本文发布）。

MME-01 的长路径设置启动缺陷和同一安装的发现缓存争用已修复。真实 MME 双开覆盖 270 字符 INI 和 260–263 字符的缓存 DLL 路径，包括冷启动、同缓存装载、D3D9On12、场景隔离及菜单修改后重启读回。短路径和长路径的双开均通过发现缓存完整性检查。其他移动安装和效果链按原项目继续验收。[并发与路径证据](legacy.md#同一安装并发加载2026-11-19)

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| MME-01 受管旧MME包完整运行及移动安装验收 | **部分通过**。已修复真实效果来源在保存时丢失的已复现缺陷。当前ACP936下，🧊及𠀀效果文件在原始/内置MMHack均通过加载、跨目录保存、自动保存开关、Unicode另存和不同PID再次打开；另以ჿ文件验证UTF8字节无法按ACP严格解码的路径。普通相对/绝对路径对照通过，原始DLL及源工程/效果未修改。 Unicode效果保存证据（本地证据，未随本文发布） | 本阶段已复现路径缺陷修复；其余移动安装、真实材质/Toon/阴影/离屏及效果保存流程继续验收。MME运动场取证已获准并实际运行，两驱动覆盖相同但约12.5%像素速度/深度数值不符，根因未定；运动场原始数据复核（本地证据，未随本文发布）。依赖：ABI-01。 |

## ABI-11 缓存生命周期、删除并发ADS与维护失败

来源与实现核对：[abi-cache-approved-initialization-2026-10-29.md](../../docs/records/abi-cache-approved-initialization-2026-10-29.md)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| CACHE-01 外部并发ADS与删除协议 | **未实现**。真实反例证明最终观察后附加ADS竞争仍存在。 | 明确删除保证，真实并发验证；不以循环重查或擅改ACL替代。 依赖：ABI-04。 |
| CACHE-02 长期维护失败及恢复闭环 | **历史失败未解决**。原现场完整生产读取通过；两配置已验证真实锁冲突、受控创建拒绝及解除故障重试，即时API诊断已校准。提交诊断与重试证据（本地证据，未随本文发布） 原始失败日志现已成功读取，只有checks8456失败行，无当时提交返回码或系统错误。 | 原8456失败未复现或归因；不以控制通过替代修复，不反复取绿。实际断电/磁盘耗尽/ADS与性能未覆盖。依赖：ABI-04。 |
| CACHE-03 工程归属与生产生命周期 | **加载、保存、重置及退出部分路径已验收，整项未完成**。保存失败关闭/重试482项和原成功关闭327项证据保留；原路径MF视频真实关闭169项及相邻正常退出137项通过（本地证据，未随本文发布），实际worker退出后缓存才释放纹理租约，编码文件保留。完整配置的同工程跨进程冷开、热开及另一工程共享通过，退出后索引归属可读回。原始兼容配置场景一致。 跨进程命中与工程归属证据（本地证据，未随本文发布） | 统一raw视频来源、FFmpeg、阻塞读取取消、真实可见模态/嵌套关闭及外部来源仍待；历史owner和未结算额度须保留。依赖：ABI-04。 |

## ABI-12 兼容平台、视觉交互与发布验收

来源与实现核对：内部设计参考（未随本文发布）、内部设计参考（未随本文发布）、[render.md](../../sdk/mms/render.md)。

| 目标 | 当前状态与证据 | 验收与依赖 |
| --- | --- | --- |
| PLAT-01 Win7、AMD、CPU和发布闭包 | **缺外部验收**。本机编译及静态导入不证明目标系统设备通过。 | 工具链、运行库、导入指令集清单可复现，目标机器实际启动编辑渲染。 依赖：ABI-03、ABI-04、ABI-05、ABI-08、ABI-10。 |
| PLAT-02 可见交互、真设备丢失和长时验收 | **缺外部验收**。隐藏宿主和注入失败不替代真实视觉驱动。 | 实际DPI遮挡鼠标IME和长期运行留存素材、设备、产物与结果。 依赖：ABI-03、ABI-04、ABI-05、ABI-08、ABI-10。 |

## 已排除的过期未实现记录

- 独立网格CPU蒙皮和材质尚未实现：evaluation SDK 1.5网格、1.6材质、1.7引用已有；剩余算法与非模型范围另列。
- layout.session仍全部为提案：layout-session SDK 1.0至1.2已公开，DOCK和跨根另列。
- 旧MME适配副本及稳定设置尚未实现：LEGACY_MME_PACKAGES已有缓存、加载锁及独立INI；真实运行验收另列。
- native_ui包尚未创建：本轮构建已生成layout/update/win32；完整迁移及第二宿主另列。

- 声明式INPUT和侧栏挂载仍未实现：该结论来自早期草案，当前SDK与本轮契约已有对应能力；DOCK和时间线等缺口仍独立追踪。

## UI-07 曲线绘制与功能同步补充

详见[按功能核对清单](main-parity.md)。真实表情编辑器内部MMD面板拖动和数值提交均按显示区间写入，含无选区与关闭重开3973项专项通过；默认0–1及选择适配53项、独立进程重开和局部重绘391项通过。主界面自由骨骼「全部」漏绘平移和缩放已修，实绘像素覆盖九轨叠加和单项回切。实际保存重开 PMM 后，主界面底栏插值窗在打开独立编辑器之前就画出所选表情关键帧对应的曲线，纵轴为 0–1。第 5、10、14 帧对应的绘制位置和跳帧表情值均符合保存前的曲线。表情预览只读，混选骨骼时原有骨骼插值控件仍可用。 底栏首绘与重开证据（本地证据，未随本文发布） 完整full5在比较模式回调关闭重建用例中发生访问异常，独立comparison及随后full6堆诊断、full7普通全套通过（各36365父进程+391子进程检查），但偶发异常原因未明，保持未完成。真实桌面验收仍待。所有带子界面的同步保持main布局并采用ABI新绘制方案。 最新真实 OpenMorph 专项 217 项通过，覆盖关闭重开首帧双画布弯曲、两侧拖柄局部重绘、默认 0–1 与所选关键帧适配。初始选区读取和点击 seek 的同步旧选区覆盖已修复。私有桌面改由父进程持有并在子进程退出后释放；完整选区回调矩阵5399项通过，桌面释放成功，最终退出0。完整选区日志（本地证据，未随本文发布）。专项日志（本地证据，未随本文发布）。 最新full9启用异常取证的完整序列36607项父检查+391项绘制子检查通过，私有桌面释放成功；full5根因仍未确定。日志（本地证据，未随本文发布）。

原版双成员恢复已通过修正后的夹具复现缺口。新进程实际执行两次加载前恢复，均接受但 PMM/EMM 仍分属不同历史代次，退出码 1。共用持久事务与原版加载接线随后通过两个中断点，真实替换错误码和外层均为5。修复后日志（本地证据，未随本文发布）。运行日志（本地证据，未随本文发布）。

原版回滚恢复自身再次中断后，新进程也已完整恢复并重复确认幂等。前滚恢复的二次中断及完整档对应故障矩阵仍待。恢复二次中断日志（本地证据，未随本文发布）。

CACHE-03 模型保存1854项、真实Reset/重开509项、正常退出及保存成功/失败重试证据保留；新增原路径MF视频关闭169项和相邻正常退出137项实际通过（本地证据，未随本文发布）。MF关闭和真实worker退出先于缓存释放纹理租约。该证据未覆盖统一视频来源、FFmpeg、阻塞读取取消或真实可见模态，不能据此完成CACHE-03/VID-02。
