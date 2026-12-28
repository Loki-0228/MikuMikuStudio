# Facade 受控附件父绑定写回

本批为 `facade-parent-write-20261201`。受控旧命令的双附件父绑定批量写回已取得独立 CPU、真实 Manager 和普通宿主正例／分项负例证据；本批限定验收与候选分发已收口。以下通过范围只覆盖指定受控父字段，不代表全部旧字段、原版插件或整个目标完成。

前一批[单项原生编辑与普通 UI 历史](accessory-attachment-edit.md)使用当时的 56 字节编辑表，其原生删除／恢复证据继续保留为历史。本批当前统一表为 72 字节，不把旧批结果转记为当前 legacy 来源路径的删除／恢复验收。

目标是把受控旧命令在其拥有的兼容投影中修改的附件父关系，转译为公开原生稳定引用事务。旧槽位、原始指针和兼容 object alias 均不进入 SDK。Facade 仍需使用自己的正式 UI command，不能仅凭位于 UI 线程或持有宿主来源就越过 Manager 门禁。

## 原生接口

[scene.h](../../sdk/mms/include/mms/scene.h)仍只保留唯一 1.0。完整 `MmsSceneEditApiV1` 为 72 字节；原单项 setter 位于 48，新增 `setAccessoryAttachments` 位于 56，`readEditSource` 位于 64。旧 48／56 字节前缀及历史 minor 不作为降级路径。

| 记录 | 大小 | 主要字段偏移 |
|---|---|---|
| 单行 `MmsAccessoryAttachmentEditV1` | 72 字节 | child 8、parentObject 32、parentBone 56 |
| `MmsAccessoryAttachmentBatchEditV1` | 32 字节 | count 8、reserved 12、edits 16、source 24 |
| `MmsSceneEditSourceV1` | 24 字节 | source 8、kind 16、flags 20 |

批头和全部行在来源证明或提供者回调之前复制，行数组最多 1 MiB。重复 child、任一坏行或失效引用均拒绝整批，不循环提交单项 setter。空批及有效全 NoOp 不增加历史、dirty或清空 redo；实际变化作为单个 `ExplicitCommit` 发布，`recordAdjustments=false` 时仍可一次撤销整批。不注册关键帧，不改局部姿态，也不写保持世界位置的补偿变换。详细字段、错误及调用约束见 [SDK 编辑契约](../../sdk/mms/edit.md#附件父绑定批量编辑)。

预算按行保守累加，可能重复计量共享父模型、相同资源域及其恢复数据。这里没有整批资源去重或零拷贝保证；输入行数组的 1 MiB 限额不能替代历史预算核算。

## 来源与授权分开验证

普通原生插件通过自己的 UI command／受管 UI task 调用批量服务时使用 `source=0`。宿主内部桥可以调用 `readEditSource`，取得当前受控旧命令的非零不透明借用句柄，kind 为 `HOST_COMMAND`。普通第三方客户端无权读取此来源，不能把内部桥标记当成可由清单请求的公开能力。

READABLE 仅允许捕获当前来源拥有的兼容投影，WRITABLE表示命令到了可提交阶段，且必须同时可读。读到来源不等于得到写回调授权。外部调用、observer 无有效来源时，不能借 Facade 自己的命令名提权；回调来源、借用句柄和最终候选都要通过各自检查。

宿主范围结束、取消、退休或关闭使来源失效，没有供插件释放或持久化此借用句柄的 API。初次发布的最终候选重新核验场景、当前帧、历史基线、许可和 `view.IsCurrent` 等来源证明。发布后的原生撤销／重做不再查询旧插件命令或旧来源，仍遵守对象和共同历史的正常有效性条件。

来源封装及调用门禁位于 [Manager](../../src/plugins/manager.cpp)，原生整批计划位于[附件编辑提供者](../../src/plugins/native_accessory_attachment_edit.cpp)和[共同父绑定历史](../../src/plugins/native_accessory_parent_history.cpp)。运行证据按下列实际报告区分，不由源码存在推断通过。

## 私有投影到稳定引用

[parent_projection.hpp](../../src/legacy_adapter/parent_projection.hpp)是 Facade 内部 transport。旧模型／附件槽号、区块种类及 1216 字节旧附件图像只在这个兼容边界存在，不新增到公开 scene ABI，也不是 SDK 的固定对象数量或布局要求。

捕获流程按拥有的旧虚拟布局中 occupied 槽号排序，匹配公开实时枚举的同类型 dense 顺序，并保存完整稳定引用及 generation。重复槽位、数量不符、重复原生身份或无效记录均拒绝。它不通过旧 opaque alias 反解宿主地址。

一次 `MMS_STAGE_BIND`／`MMS_CHANNEL_BONES` 快照取得各模型的稳定骨 ID，结束捕获前释放快照，只保留身份元数据。BIND 矩阵和骨骼数据不代表实时求值姿态，不能据此宣称 live pose 保真已经验收。

每个旧附件完整 beforeimage 必须与捕获的原生父关系一致：`0x240`／`0x244` 是旧布局中的父模型和父骨骼两个 int32。模型 -1 表示解绑，其骨字段未启用；骨序号 0 是合法骨骼，绑定时必须转为该模型的稳定骨 ID。Apply 还要匹配完整 1216 字节 beforeimage，包括已重定位的私有投影指针字节。

Apply 先检查全部区块，再调用任何原生 setter。仅允许附件区块且槽位唯一、before／after 均完整；差异只能落在两个父字段。root、模型、mesh、其他字段、指针修改或混合改动均不能部分提交。解绑时擅自修改未启用骨字段也拒绝，不能静默丢弃后报告成功。

[ParentProjectionStore](../../src/legacy_adapter/parent_projection.cpp)拥有捕获元数据、完整 beforeimage、稳定引用、骨 ID 与来源句柄，限制为 16 MiB／16 个 token，token 不复用。这是当前适配器的预算和实现限额，不写成 SDK 固定槽数或原生对象上限。

## 同步提交与生命周期

[native_scene.cpp](../../src/legacy_adapter/native_scene.cpp)保留原只读 Start 行为。第一次 Capture 才查询完整 edit／ui 表并注册 Facade 自己的 `INVOKE_ONLY` command；没有有效插件 ID 的实例仍可执行原只读服务，不能启用 writer。

Apply 重新核对捕获的全部引用、代次和旧父关系，并要求同一个来源仍为 WRITABLE。随后同步调用自己的 UI command，由命令回调一次调用公开批量 setter。Manager仍验证真实 `InvokingClient` 等调用来源，没有清空 active、伪造任务或直调私有宿主提供者的分支。

候选和请求行由 Facade 拥有，读取、捕获和写入阶段拒绝重入及错误线程。写入期间可以标记取消；active token 的 Release 返回 BUSY，结束后才清理。Stop注销命令并清理 token；正在使用的实例不能由重入 Destroy释放。

Facade单独记录原生 setter 的成功回执。若原生提交已经成功，随后 UI 完成或刷新报错不能把它报告为未提交，也不能自动重试 setter。私有 changed 输出仅在成功时写为 0／1，表示是否存在实际父关系变化。

## 已核实的 CPU 与构建证据

| 检查 | 本批结果与范围 |
|---|---|
| 原生附件父关系批次 | 513 项通过（本地证据 `build/facade-parent-write-20261201/batch-component.log`，未随本文发布），覆盖整批计划、原子发布及来源证明等边界 |
| 真实 Manager 来源夹具 | 375 项通过（本地证据 `build/facade-parent-write-20261201/source-manager.log`，未随本文发布），内部桥、原生命令／任务与来源失效分开核验 |
| 普通初始化的实际来源链单元 | 932 项、退出码0（本地证据 `build/facade-parent-write-20261201/host-source.json`，未随本文发布），经 Initialize／AttachInternalPlugin／LegacySession→Facade→Manager→core；执行日志（本地证据 `build/facade-parent-write-20261201/host-source.log`，未随本文发布），未使用 NativePoseTestBinding |
| Facade 编解码／生命周期 | 3,050 项通过（本地证据 `build/facade-parent-write-20261201/parent-codec.log`，未随本文发布），使用 fake 公开服务；不代替真实 Manager 来源或普通旧插件运行 |
| 既有完整父绑定历史 | 6,690 项通过（本地证据 `build/facade-parent-write-20261201/parent-full.log`，未随本文发布） |
| 既有普通父绑定历史 | 128 项通过（本地证据 `build/facade-parent-write-20261201/parent-ordinary.log`，未随本文发布） |

宿主及 patch4mms 见最终构建日志（本地证据 `build/facade-parent-write-20261201/build-final.log`，未随本文发布）。五类独立下游完成本批 SDK 构建：path_tracing（本地证据 `build/facade-parent-write-20261201/downstream/logs/path-tracing-host-x64-result.json`，未随本文发布）、DXFX12（本地证据 `build/facade-parent-write-20261201/downstream/logs/dxfx12-sdk-current-result.json`，未随本文发布）、PhysX-MMS（本地证据 `build/facade-parent-write-20261201/downstream/logs/physx-sdk-current-result.json`，未随本文发布）、PPF-Bone（本地证据 `build/facade-parent-write-20261201/downstream/logs/ppf-sdk-current-result.json`，未随本文发布）、MMV4MMS（本地证据 `build/facade-parent-write-20261201/downstream/logs/mmv-host-x64-result.json`，未随本文发布）。PhysX smoke（本地证据 `build/facade-parent-write-20261201/downstream/logs/physx-sdk-current-smoke-result.json`，未随本文发布）与PPF smoke（本地证据 `build/facade-parent-write-20261201/downstream/logs/ppf-sdk-current-smoke-result.json`，未随本文发布）也通过。MMV 不消费该 scene/edit 表；编译与 smoke 不等于各下游已实际调用本批 setter或所有物理后端运行通过。

## 普通宿主真实正例

早期 real-positive-02（本地证据 `build/facade-parent-write-20261201/real-positive-02/report.json`，未随本文发布）为 `passed=true`，保留其未包含模型删除扩展的范围。最终 real-positive-03（本地证据 `build/facade-parent-write-20261201/real-positive-03/report.json`，未随本文发布）的 `passed`、`allRequestedCasesPassed`、`modelDeletionHistoryTested`和 `sourceFilesUnchanged`均为 true；bootstrap实际运行记录（本地证据 `build/facade-parent-write-20261201/real-positive-03/bootstrap/report.json`，未随本文发布）包含19个观测步骤并正常以0退出。旧插件在一次拥有来源的回调中修改两个附件的父关系，通过 Facade 自己的受管命令进入一次原生 batch；一次普通 400／401 分别撤销／重做整批，NoOp保留 Redo，`recordAdjustments=false` 下显式提交仍可撤销。

该报告同时核对原版 MME 映射、同帧原生读取与普通旧 GetParent结果一致、同场景登记键字节精确比较及普通 Save As／Open保留未注册父关系。宿主正常退出，输入文件不变，运行桌面 `receivesInput=false`，没有开启 `NativePoseTestBinding`或用 K／seek修复结果。报告保留 `crossReloadKeyBytesCompared=false`，不据此宣称保存前后完整键载荷已独立比较。

扩展还通过实际普通命令437删除父模型，再依次执行400恢复模型、400撤销旧父绑定batch、401重做旧batch、401重做删除、400再次恢复。父模型稳定ID和骨ID保留，generation从8刷新到12、14；两个child的完整对象引用保持不变。两附件各5／1条原键证据保持原始副本，只把精确等于原父引用的字段替换为已独立验证的新父引用，其余全部字节相等。删除／恢复阶段没有重新建checkpoint或用K／seek补偿；原NoOp比较仍为完整原始字节比较，不能把这种有严格引用刷新规则的恢复比较写成跨generation原始键字节完全不变。

## 真实负例按报告逐项取证

八类负测的逐项通过证据来自两份报告，不能把第一份报告整体写成通过：

| 用例 | 可采用证据 | 报告整体状态 |
|---|---|---|
| `invalid_bone`、`invalid_parent`、`mixed_camera`、`mixed_pose`、`mixed_pointer` | real-negative-01（本地证据 `build/facade-parent-write-20261201/real-negative-01/report.json`，未随本文发布）内对应五项 `passed=true`，整批拒绝且前面的有效行未发布 | `passed=false`；该轮后续 `unowned`失败，后面的用例未完成，不改写原报告 |
| `unowned`、`throw`、`unhandled` | real-negative-03（本地证据 `build/facade-parent-write-20261201/real-negative-03/report.json`，未随本文发布）内对应三项 `passed=true`，整批拒绝且前面的有效行未发布 | `passed=true`，只覆盖这三项及其准备步骤 |

本表只映射已核实分项，最终精确用例矩阵由本批汇总补齐。无来源、异常或未处理回调不能凭 Facade命令名取得写权限；混合相机、附件姿态和指针修改没有因开放父字段而获准。

## 2026-12-01 验收时仍未计为通过的范围

普通初始化来源链的932项单元已通过，但实际普通宿主最终 admission位置的失效注入尚未完成。批次513项中的发布前来源重验属于组件机制验证，不能与932项普通接线证据合并称为真实最终注入已经通过。当前 legacy来源的模型删除／恢复交错由上述 real-positive-03独立证明，不再借用前一单项批次的证据。

`mmp::MMDAccessoryData.follow_model`／`follow_bone`仍保持“部分实现”：本批覆盖受控拥有回调中的这两个父字段，不开放任意 raw写入，也不提高全部字段、完整头文件或第三方插件兼容覆盖状态。唯一 alias／完整虚拟投影及其他旧接口仍按原目标跟踪。

最终汇总见 verification.json（本地证据 `build/facade-parent-write-20261201/verification.json`，未随本文发布）；候选包为 MMS-ABI-20261201-facade-parent-write-win64.zip（本地证据 `build/packages/MMS-ABI-20261201-facade-parent-write-win64.zip`，未随本文发布），旁置 `.sha256`，包内有逐文件 `MANIFEST.sha256`。完整目标仍未完成。

补充的旧消息路由回归（本地证据 `build/facade-parent-write-20261201/legacy-scene-dispatch-j2tcsdwh/summary.json`，未随本文发布）通过12项，包含普通／显式／嵌套／缓存／重载、取消、异常与设备回调。旧 `legacy_scene_history_tests` 运行到网格夹具时在私有桌面创建 D3D9 HAL 设备失败，原日志（本地证据 `build/facade-parent-write-20261201/legacy-history.log`，未随本文发布）保留，整套测试不计通过；没有为此切换输入桌面。

## 2026-12-03 卡 D · 普通宿主最终核验与跨进程键载荷

两项后台验收均通过。完整 x64 Release 宿主 SHA-256 为 `8b4e8d3cd0eb5fab71f2b9187eb3661bddf98de3930fba93881b96fadc04784d`。20 个正式宿主均在非输入桌面运行，由保留的系统进程句柄确认自然退出码 0。SDK 全部 75 份头文件逐文件核对一致，冻结切面为 27 个头文件、15 个服务，`sdk_consumed_sha256 = 9f2ef8d221e3fb76066046f1d4256b0eaa45088d58b5203ace4d2c0b94ccc7fe`。总收据与逐进程记录（本地证据 `build/facade-parent-card-d-20261203/verification.json`，未随本文发布） · 构建与分发文件哈希（本地证据 `build/facade-parent-card-d-20261203/release.json`，未随本文发布） · SDK 逐文件核验（本地证据 `build/facade-parent-card-d-20261203/sdk-after.json`，未随本文发布）

### 普通宿主的最终 admission

五个宿主各自通过普通初始化和 `AttachInternalPlugin` 接入内置 Facade，并在其兼容路径加载原版 MME 0.37。拥有回调的旧命令先经 `LegacySceneSession`、MMDFacade 和 Manager 提交两行有效修改。普通 Undo 撤回后再另存，得到干净工程和一个确实可重做的双行历史节点。随后用另一个合法双行修改触发失效。宿主私有注入点只在已验证的非输入桌面上显式武装一次，在 `PrepareNative` 成功后进入 `CommitNative` 的最终候选核验。所用路由要求普通共同历史且无 `NativePoseTestBinding`。[注入接线](../../src/plugins/native_accessory_parent_history.cpp) · [实际来源核验](../../src/plugins/legacy_scene_session.cpp) · 五项原始观测（本地证据 `build/facade-parent-card-d-20261203/matrix-01/receipt.json`，未随本文发布）

| 失效条件 | 最终核验时的观测 | 宿主 PID 与收据 |
|---|---|---|
| 来源许可 | 本次借用的 permit 退役，其余基线及视图仍有效 | 27376（本地证据 `build/facade-parent-card-d-20261203/matrix-01/source/receipt.json`，未随本文发布） |
| 场景代次 | 命令捕获代次为 2，当前场景为 3 | 36808（本地证据 `build/facade-parent-card-d-20261203/matrix-01/scene/receipt.json`，未随本文发布） |
| 当前帧 | 命令捕获帧为 1，当前帧为 0 | 10472（本地证据 `build/facade-parent-card-d-20261203/matrix-01/frame/receipt.json`，未随本文发布） |
| 历史基线 | 捕获的历史修订为 7，实际修订为 6 | 25312（本地证据 `build/facade-parent-card-d-20261203/matrix-01/history/receipt.json`，未随本文发布） |
| 投影视图 | 丢弃本次私有投影的修改后，活动视图的 `IsCurrent` 返回 false，许可与场景等基线仍有效 | 36580（本地证据 `build/facade-parent-card-d-20261203/matrix-01/view/receipt.json`，未随本文发布） |

每次来源证明都从 `MMS_OK` 变为 `MMS_E_STALE`（−5），最终提交返回 −5。前后两个附件均保持解绑，6 条已登记键逐字节一致。场景修订 8、历史修订 6、dirty 0、Undo 深度 0 和 Redo 深度 1 均保留。实际执行普通 Redo 后，两个附件一同恢复原先的正向绑定，再次 Undo 一同恢复解绑。

### Save As 与独立进程 Open

保存宿主 PID 37108 在反向绑定两附件后、打开另存对话框前导出原始键。该宿主自然退出后，PID 29584 经普通 File/Open 重开保存的工程。两次分别通过实时对象枚举和 BIND 骨骼通道取得模型、附件和骨骼身份。帧 0 的两条登记键仍为解绑，两个附件的实时未注册父关系分别绑定骨 1、骨 0。两份 56 字节当前父关系均按对应进程的模型引用和稳定骨 ID 完整核对。重开前后 PMM、EMM 和插件旁车哈希相同。保存前原始记录（本地证据 `build/facade-parent-card-d-20261203/reload-02/result/bootstrap/keys.bin`，未随本文发布） · 重开后原始记录（本地证据 `build/facade-parent-card-d-20261203/reload-02/result/independent-reopen/keys.bin`，未随本文发布）

两个附件分别有 5 条和 1 条登记键，每条 112 字节，共比较 672 字节。父模型稳定 ID 相同，代次由 5 变为 6。帧 −8 和 10 的已绑定键各只有原始偏移 88 的一个字节发生变化，其余四条原始记录完全相同。比较器仅在期望副本中对已解析到同一模型和骨的绑定键替换父引用的代次，再比较整条记录，六条差异均为零。`crossReloadKeyBytesCompared=true`。首次准备使用的 Python 缺少 `win32job`，在创建宿主前结束。正式复测使用已安装该模块的 Python。逐键偏移及哈希（本地证据 `build/facade-parent-card-d-20261203/reload-02/result/cross-reload-comparison.json`，未随本文发布） · 两进程实跑（本地证据 `build/facade-parent-card-d-20261203/reload-02/result/report.json`，未随本文发布） · 首次准备记录（本地证据 `build/facade-parent-card-d-20261203/reload-01/result/report.json`，未随本文发布）

### 兼容回归与覆盖范围

卡 C 的 8 项 CPU 契约全部通过，含低 32 位碰撞、跨类去重、同槽重建、classic 回退及现有路由。普通宿主与原版 MME 两条对象增删、保存及独立重开流程的 RGBA 差异像素均为 0。既有受控父绑定正例 19 步和 8 类拒绝用例全部通过，包括模型删除、两次恢复和旧批次重放。CPU 明细（本地证据 `build/facade-parent-card-d-20261203/cpu.xml`，未随本文发布） · 普通宿主（本地证据 `build/facade-parent-card-d-20261203/plain/receipt.json`，未随本文发布） · 原版 MME（本地证据 `build/facade-parent-card-d-20261203/stock/receipt.json`，未随本文发布） · 既有父绑定九例（本地证据 `build/facade-parent-card-d-20261203/parent-regression/result/report.json`，未随本文发布）

本卡写回范围限于拥有回调中的 `mmp::MMDAccessoryData.follow_model` 和 `follow_bone`。其余 raw 字段、完整虚拟投影与第三方插件全覆盖继续按各自验收项跟踪。
