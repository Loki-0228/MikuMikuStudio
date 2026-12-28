# 附件父绑定的普通历史与原生编辑接口

本批为 `accessory-attachment-edit-20261201`，接续 `FACADE-NATIVE-ATTACHMENT-01` 的只读迁移。普通窗口的父模型／骨骼选择现已接入共同历史；原生插件可以通过公开 `mms.scene.edit` 一次设置完整父关系，再由普通撤销／重做控件回放。普通启动、真实原版 MME 和两个独立读取探针的回归已取得通过证据，没有开启 `NativePoseTestBinding`。

这一步补齐父绑定编辑与读取之间的接线；唯一对象别名、其他旧私有入口和原版外部客户端的完整兼容仍按原目标跟踪。本页不代表整体 ABI 迁移或全部第三方插件验收完成。

## 唯一 1.0 布局

声明与布局断言位于 [scene.h](../../sdk/mms/include/mms/scene.h)。服务继续只接受 `major=1, minor=0`，不新增历史次版本或旧前缀降级。

| 结构／成员 | 字节数或偏移 | 用途 |
|---|---|---|
| `MmsSceneApiV1` | 88 字节 | 沿用实时枚举和当前附件父关系读取 |
| `MmsSceneEditApiV1` | 56 字节 | 完整查询当前编辑表 |
| `setAccessoryAttachment` | 表内偏移 48 | 设置或解除一个附件的完整父关系 |
| `MmsAccessoryAttachmentEditV1` | 72 字节 | 单次借用请求，宿主验证后复制 |
| `child` | 请求内偏移 8 | 附件的稳定 ID 与当前 generation |
| `parentObject` | 请求内偏移 32 | 父模型的稳定 ID 与当前 generation |
| `parentBone` | 请求内偏移 56 | 该模型公开的稳定骨骼 ID |

绑定需要同时提供父模型引用和该模型的骨骼 ID。解绑时将 `parentObject.id`、`parentObject.generation` 与 `parentBone` 全部置零。对象序号、槽位、指针和旧 alias 都不能代替这些身份；只填半个父关系会被拒绝。公开写入支持该父模型实际映射的骨骼 ID，不额外限制为普通 UI 下拉列表所展示的骨骼。

一次改变作为共同历史中的独立 `ExplicitCommit` 提交，`history.recordAdjustments=false` 时仍可撤销，不能并入尚未提交的 `mms.edit` 事务。相同的有效关系是 NoOp，保留已有 Redo 分支。设置父关系不注册或修改关键帧，不移动播放头或选择，也不改写附件局部姿态值、不烘入补偿变换；派生世界变换随新父关系求值。

## 普通窗口与授权入口

普通父模型／骨骼组合框 `0x1DA`、`0x1DB` 仍通过 [command_dispatch.cpp](../../src/window/command_dispatch.cpp) 中的 `TrySelectBoundAccessoryParentModel`／`TrySelectBoundAccessoryParentBone` 分派。[父绑定历史实现](../../src/plugins/native_accessory_parent_history.cpp)现在能取得普通 `NativeHistory`，并保留历史节点原有的 journal 路由、对象身份和父对象有效性检查。普通 UI 调整遵守调整记录偏好；插件显式提交使用上面的独立提交语义。

普通控件 400／401 经 [TryOrdinaryLegacySceneHistory](../../src/plugins/native_history_commands.cpp)识别父模型、父骨骼及完整附件关系的历史标签，回放两项父字段并刷新父关系读数和 UI。此路径不需要永久开启原生姿态测试绑定，也不依靠切帧重新采样来掩盖即时结果。

原生写入由 [Manager](../../src/plugins/manager.cpp) 的 `SceneEditCall` 检查调用来源，再交给 [SetAccessoryAttachmentFromPlugin](../../src/plugins/native_accessory_attachment_edit.cpp)。调用必须来自本插件在 UI 线程上的已注册 UI command 或受管 `enqueueUi` 任务。任意窗口消息回调、工作线程或 `getState` 回调均不获得写权限；受管任务中再调用 `getState` 也不把权限传入嵌套回调。渲染、停止、保存准备、已有编辑回调或暂存编辑等状态有相应拒绝检查。

| 拒绝条件 | 结果 | 本批真实探针证据 |
|---|---|---|
| 非授权直接调用、`getState` 与任务中的嵌套 `getState` | `MMS_E_BUSY` | 拒绝后关系、绑定快照内容及登记键未变 |
| 工作线程直接写入 | `MMS_E_THREAD` | 同上，读回在 UI 线程进行 |
| 空请求、短 header、错误 major／非零 minor、半空父关系 | `MMS_E_ARGUMENT` | 授权任务中逐项拒绝 |
| 模型作为 child、附件作为 parent | `MMS_E_UNSUPPORTED` | 有效类型之外不写入 |
| 未知对象 ID 或合法引用的旧 generation | `MMS_E_STALE` | 不转成槽位或地址猜测 |
| 骨骼 ID 不属于父模型已准备的 BONES 映射 | `MMS_E_NOT_FOUND` | 不回退骨骼序号 |

拒绝不发布半个父关系，也不消费现有历史或 Redo。旧 48 字节编辑表、64 字节场景表查询被拒绝，非零服务 minor 被拒绝，拒绝查询的输出保持原字节。这些服务查询门禁也由真实探针执行。

## 已核实的普通运行

最终原生编辑探针报告（本地证据 `build/accessory-attachment-edit-20261201/ordinary-edit-removal-mixed-03/report.json`，未随本文发布）的冷、暖两轮均为 `passed=true`。两轮各完成 48 个正式步骤、94 条原生观测，包含原有保存重开及追加的父模型删除／恢复混合历史。早期 37 步报告（本地证据 `build/accessory-attachment-edit-20261201/ordinary-edit-bind-recheck-03/report.json`，未随本文发布）仍保留，两轮分别记录 80／74 条观测；启动只读稳定检查次数不同，不计为额外编辑覆盖。

- `recordAdjustments=false` 下，UI command 与受管任务设置骨骼 0／1、解绑均可通过普通 400／401 撤销和重做，保持帧 0。
- 直接调用、工作线程、错误 header／类型／身份／骨骼、错误回调来源均按上表拒绝，并比较实际读回内容。
- 任务和 UI command 两种 NoOp 均保留已有 Redo；5 条登记附件关键帧在每次变更、拒绝及 NoOp 的前后逐字节比较，没有退化成只比较 key 数量或 revision。
- 未注册的骨骼 1 父关系经普通 Save As 208 写到新的 PMM，随后普通 Open 205 重开，在帧 0 仍保持该关系。未执行 K 或 seek 作为修复步骤。
- 在保存重开并重新取得基线后，先通过 UI command 建立骨骼 0／1 两条历史，再由受管任务调用公开 `scene.edit.removeModel`。模型删除后仅用公开实时枚举和父关系读取确认模型缺席、原附件仍在且已解绑。普通 400 恢复模型后，再执行 400 撤销旧父绑定、401 重做父绑定、401 重做删除及 400 再次恢复；各步都立即检查，没有再次执行 stage 0 重建基线。
- 原版 MME 映射、实际 EXE／Facade／probe 路径及输入哈希得到核对；原件与复制夹具未变，正常退出和探针窗口销毁均通过。

两次模型恢复保留原父模型稳定 ID，generation 从 3 依次刷新为 6、8；附件仍为原稳定 ID 和 generation 4，骨骼 0／1 的稳定 ID 不变。附件的骨骼 1 关系与五条登记键载荷均恢复，旧父绑定历史能够跨模型删除／恢复继续撤销与重做。

跨模型恢复的关键帧比较保留原始基线，只在期望键记录的副本中，将精确等于原父对象引用的字段替换为已独立验证的新父引用。实际发生引用代次变化的键位于帧 -8 和 10；其他全部字节仍须相同，实际键记录和原始基线都不改写。此结果不表述为跨 generation 的原始键字节全部相同；普通操作及 NoOp 的操作前后比较继续使用原始字节精确比较。报告明确记录 `removalHistoryBaselineRebuilt=false`、`removalRegisteredKeyPayloadsComparedExactly=true` 和 `removalExpectedParentRefGenerationRefreshed=true`。

探针中的场景快照明确请求 `MMS_STAGE_BIND`。该快照只能证明绑定空间的矩阵与 BONES 内容，不能作为实时求值姿态未变的证据；报告保留 `livePoseIndependentlyCompared=false`。关键帧比较通过公开 `mms.scene.evaluate` 1.0 完成，普通服务可以实际创建附件动作源、描述并读取登记键。

上述精确键比较覆盖同一场景中的操作前后。重开后会重新取得引用和键基线，尚未独立比较保存前后跨 generation 的完整键内容，报告保留 `keyContentAcrossSaveReloadIndependentlyCompared=false`。当前夹具只有一个附件，未选中的第二附件目标仍未验收。

真实 legacy＋原版 MME 严格报告（本地证据 `build/facade-native-attachment-20261201/run-91437037d05142738c3a085c16ec4dd8/report.json`，未随本文发布）的冷、暖两轮也已通过，每轮 10 次观测。普通父模型／骨骼 UI 调整、400／401 即时回放及同工程重载后，原生读者与参考头旧 getter 返回一致，正常退出。此报告使用本批宿主和 Facade，`readOnlyScope=false`，补上此前严格普通历史回归的缺口；它不证明所有旧插件的原始内存写回均已接入历史。

所有真实 GUI 运行均在非输入私有桌面进行，核对实际桌面归属与 `receivesInput=false`；没有把测试窗口放到用户前台。

## CPU 与下游门禁

普通父绑定 CPU 用例以 `native_edit_history_tests.exe --accessory-parent-ordinary-only` 执行，128 项通过，见日志（本地证据 `build/accessory-attachment-edit-20261201/parent-ordinary-fixed.log`，未随本文发布）与退出记录（本地证据 `build/accessory-attachment-edit-20261201/parent-ordinary-fixed.json`，未随本文发布）。完整父绑定套件 `--accessory-parent-only` 随后完成，parent-full.log（本地证据 `build/accessory-attachment-edit-20261201/parent-full.log`，未随本文发布）记录 6,690 项通过。

core-checks.json（本地证据 `build/accessory-attachment-edit-20261201/core-checks.json`，未随本文发布）的五项核心检查退出码均为 0：普通父绑定 128 项、完整父绑定 6,690 项、scene 契约 142 项、`scene_live_host_tests` 及 Facade 附件 689 项。这些是本批定向核心结果，不代表所有历史 probe 或全部仓库测试已通过。

本批新增编辑表字段后，五类外部／独立下游完成当前源码编译，patch4mms 随宿主构建。它们的编译成功不等于各插件都实际消费该 setter。

| 消费者 | 本批证据与范围 |
|---|---|
| patch4mms | 随宿主构建（本地证据 `build/accessory-attachment-edit-20261201/build.log`，未随本文发布）生成内置补丁 |
| path_tracing | 当前冻结源码重编（本地证据 `build/accessory-attachment-edit-20261201/downstream/logs/path-tracing-host-x64-result.json`，未随本文发布），使用冻结源码内 SDK |
| DXFX12 | 本批 SDK 重编（本地证据 `build/accessory-attachment-edit-20261201/downstream/logs/dxfx12-sdk-current-result.json`，未随本文发布） |
| PhysX-MMS | 本批 SDK 重编（本地证据 `build/accessory-attachment-edit-20261201/downstream/logs/physx-sdk-current-result.json`，未随本文发布）及独立 smoke（本地证据 `build/accessory-attachment-edit-20261201/downstream/logs/physx-sdk-current-smoke-result.json`，未随本文发布）；该配置未启用 PhysX SDK |
| PPF-Bone | C++ 适配层重编（本地证据 `build/accessory-attachment-edit-20261201/downstream/logs/ppf-sdk-current-result.json`，未随本文发布）及独立 smoke（本地证据 `build/accessory-attachment-edit-20261201/downstream/logs/ppf-sdk-current-smoke-result.json`，未随本文发布），未重编 Rust bridge |
| MMV4MMS | 当前产品重编（本地证据 `build/accessory-attachment-edit-20261201/downstream/logs/mmv-host-x64-result.json`，未随本文发布），继续使用独立 `MmvHostServices`，不消费该 scene/edit 表 |

这些结果不把并行物理实现、未启用的后端能力或外部稳定部署计入本批运行验收。

## 历史失败与剩余边界

此前 run-fbba（本地证据 `build/facade-native-attachment-20261201/run-fbba8da7a5cb4f7d923fce5bcf7e022f/report.json`，未随本文发布）和开启调整记录后的 run-43abb（本地证据 `build/facade-native-attachment-20261201/run-43abbcf172914fb8b6b625b212c724c6/report.json`，未随本文发布）仍保留失败结果；它们证明旧普通路径当时没有完成历史接线，不改写为通过。旧只读报告的限定范围也保留。

本批探针首次 stage 0 失败（本地证据 `build/accessory-attachment-edit-20261201/ordinary-edit-cold-warm/report.json`，未随本文发布）源于探针误请求未开放的 `ANIMATED`。修正后，另两份首次复测（本地证据 `build/accessory-attachment-edit-20261201/ordinary-edit-bind-recheck-01/report.json`，未随本文发布）与冷通过／暖失败记录（本地证据 `build/accessory-attachment-edit-20261201/ordinary-edit-bind-recheck-02/report.json`，未随本文发布）揭示延迟项目事件误清探针 discovery；最终改为每次读取精确核验 ID 和 generation。原失败证据全部保留，没有通过开启测试绑定或降低写后检查要求取得通过。

追加删除／恢复后，mixed-01（本地证据 `build/accessory-attachment-edit-20261201/ordinary-edit-removal-mixed-01/report.json`，未随本文发布）及mixed-02（本地证据 `build/accessory-attachment-edit-20261201/ordinary-edit-removal-mixed-02/report.json`，未随本文发布）保留了探针最初按跨 generation 原始键字节比较而失败的记录。诊断确认只有上述两条键的父引用 generation 合法刷新，其他字节、骨骼身份及当前父关系均恢复；最终 mixed-03 使用前述受限的期望引用刷新规则通过，不将这些早期报告改写为通过。

后续仍需完成 Facade 自有唯一 ID、旧 32 位 alias 暖缓存碰撞、完整虚拟投影及 `MMSLegacyObjectBacking`／`MMSGetModelNameW` 退休。本批不覆盖任意 legacy raw 父字段写回的历史，也不提升全部 MME／第三方兼容覆盖状态。

汇总与分发结果见本批 verification.json（本地证据 `build/accessory-attachment-edit-20261201/verification.json`，未随本文发布），范围以该记录为准。分发文件名为 MMS-ABI-20261201-attachment-edit-win64.zip（本地证据 `build/packages/MMS-ABI-20261201-attachment-edit-win64.zip`，未随本文发布）；包校验结果与哈希由最终汇总记录提供，本页不预填哈希。
