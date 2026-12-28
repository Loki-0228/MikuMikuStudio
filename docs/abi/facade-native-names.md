# 稳定身份名称与 Facade 迁移

本批实现按稳定原生引用读取名称的 `mms.scene` 服务，并将 Facade 的宽字符材质名称和 DXFX12 分配窗口迁到该服务。**CPU 门禁、五项下游编译和普通宿主的限定名称／生命周期／真实烘焙材质验收通过**；非 ACP 模型文件名触发的旧 MME 删除历史拒绝仍是未修复的 P0。此批归入 `FACADE-RETIRE-01` 的原生名称前置，关联 MME-01、EDIT-02 与 VAL-01，不代表唯一 alias、完整虚拟 backing、全部旧 getter 或整个兼容目标完成。

## 当前契约

当前唯一 `mms.scene` 1.0 表为 96 字节，新增 `readName` 位于偏移 88；不保留旧 88 字节表前缀或历史 minor 回退。请求 `MmsSceneNameQueryV1` 为 64 字节，描述 `MmsSceneNameInfoV1` 为 32 字节。对象和源骨骼／表情／材质使用稳定对象引用及元素 ID；可通过 `expectedElement` 拒绝同序号的元素替换。

`RENDER_MATERIAL` 读取当前渲染材质顺序名称，不承诺该顺序与源材质一一对应，也不制造稳定的派生材质 ID。该域返回空元素 ID；非零 expectedElement 返回 UNSUPPORTED。源元素身份仍依赖宿主受控重排与替换的维护路径，不能扩展为任意 raw 数组重排已兼容。

RAW／DISPLAY 区分身份文本与界面标签；PRIMARY／ALTERNATE／UI 区分主、备用及宿主当前名称语言。文本以调用者拥有的动态 UTF-8 缓冲区复制，1 MiB 载荷上限不含末尾 NUL。`nullptr+0` 查询描述，非空缓冲区＋0 返回 MEMORY；不足容量、重叠或任何其他失败都保持原描述和缓冲区不变。请求先复制，允许与输出重叠；描述与实际文本写区重叠及地址区间溢出拒绝。

名称读取按需准备身份元数据，无须调用者先 describe，不捕获场景快照、几何或动作帧。提供者先生成 owned UTF-8 候选，SceneStore 检查精确头、字节数、UTF-8／内嵌 NUL、预算及元素后才发布。准备、字符串构造和转码允许分配；不宣称全路径 O(1)、零分配或已改善帧耗。完整参数和错误约束见 [SDK 名称契约](../../sdk/mms/scene-names.md)。

## 消费者迁移与保留边界

[display_names.h](../../sdk/mms/include/mms/display_names.h)仅包含 scene.h，旧 EXE `MMSGetModelNameW` 与旧 typedef／alias 枚举已退休。Facade 使用原生 `readName` 读取文本，再持有并投影为旧 `GetMaterialName` 需要的宽字符串；名称查找不再依赖旧 EXE 私有名称入口。它仍在兼容边界解析旧 alias，本批没有发行 Facade 自有唯一 alias，也没有退休 `MMSLegacyObjectBacking`、旧资源／地址恢复链或完成全部旧内存字段虚拟化。

DXFX12 的 `assignment_window.cpp` 原先通过 Exp 低 32 位对象号调用旧名称入口。本批改为使用已有 `LiveObject.id` 与源 `material.id` 调用 `readName(MATERIAL)`，保留非日文语言选择、快照回退和成功空槽，不再通过 low32 寻址名称。首次编译发现的遗漏与修复后全新目录复编均保留在下游汇总（本地证据 `build/facade-native-names-20261202/downstream/downstream-gate-summary.json`，未随本文发布），不能把首次失败改写为通过。

`mms.scene.edit` 仍是上一父字段批次已验证的唯一 72 字节表，本轮没有扩大其写入范围。此前[受控双附件批量父绑定](facade-parent-write.md)的普通来源、单节点历史、撤销／重做、删除恢复和保存重开证据继续有效；本轮 ordinary-parent-01（本地证据 `build/facade-native-names-20261202/ordinary-parent-01/report.json`，未随本文发布）的 9 个正负用例全部通过，各宿主正常以 0 退出，含删除恢复交错。follow_model／follow_bone 继续保持部分实现，不能因此上调所有旧字段覆盖。

## 已核实的单位与模拟服务证据

checks-01/report.json（本地证据 `build/facade-native-names-20261202/checks-01/report.json`，未随本文发布）的 8 项全部退出 0。它们是独立测试可执行文件，不等于普通宿主端到端验收。

| 检查 | 结果与范围 |
| --- | --- |
| SceneStore／SDK 场景契约 | 326 项通过（本地证据 `build/facade-native-names-20261202/checks-01/scene-contract.log`，未随本文发布），包括名称头、UTF-8、容量、输出原子、身份、线程与重入等边界 |
| 实际宿主对象的 live index 单测 | host-live 通过（本地证据 `build/facade-native-names-20261202/checks-01/host-live.log`，未随本文发布），日志没有数值计数；不是普通 UI 加载工程回放 |
| Effect API 与 SceneRouter | effect-api（本地证据 `build/facade-native-names-20261202/checks-01/effect-api.log`，未随本文发布）及 scene-router（本地证据 `build/facade-native-names-20261202/checks-01/scene-router.log`，未随本文发布）通过，保留原名称／生命周期相关边界 |
| Facade 生命周期与实际宿主桥夹具 | 273 项（本地证据 `build/facade-native-names-20261202/checks-01/facade-lifecycle.log`，未随本文发布）及 149 项（本地证据 `build/facade-native-names-20261202/checks-01/facade-host.log`，未随本文发布）通过 |
| 附件完整集合读回回归 | 966 项通过（本地证据 `build/facade-native-names-20261202/checks-01/facade-attachment.log`，未随本文发布），不代表两个 low32 碰撞对象已经能以唯一 alias 同时工作 |
| 父字段编解码／生命周期 | 3,050 项通过（本地证据 `build/facade-native-names-20261202/checks-01/facade-parent.log`，未随本文发布），使用 fake 公开服务 |
| 新名称桥 | 230 项通过（本地证据 `build/facade-native-names-20261202/facade-name-01/facade-name.log`，未随本文发布），退出码记录（本地证据 `build/facade-native-names-20261202/facade-name-01/report.json`，未随本文发布）为 0；使用 fake 公开服务，不替代真实 Manager／普通 MME 运行 |

## 下游构建

下游汇总（本地证据 `build/facade-native-names-20261202/downstream/downstream-gate-summary.json`，未随本文发布）记录 path_tracing、PhysX-MMS、PPF-Bone、DXFX12 和 MMV4MMS 最终构建均通过；PhysX、PPF 原 smoke 也通过，实际 include 路径、命令、退出码、SDK 头哈希与编译警告均保留。DXFX12 首次失败目录未重跑覆盖，迁移后在 `sdk-current-02` 完成新构建。

四个原生 SDK 消费者使用本批 scene96／edit72；MMV 使用独立宿主接口，没有这张 scene 表依赖，未添加无消费者 vendor 头冒充同步。PPF 只重编 C++ 插件并复用既有 Rust 桥，没有重建 Rust。SDK 镜像与冻结源头之间的物理头差异仅为 bit 11 能力声明，不包含并行物理运行时验收。上述构建及 smoke 不能作为下游实际调用新名称服务、所有物理后端或最终渲染行为通过的依据。

## 普通宿主真实名称与生命周期

最终 ordinary-names-06（本地证据 `build/facade-native-names-20261202/ordinary-names-06/report.json`，未随本文发布）为 `passed=true`、`normalHostExit=true`、`exitCode=0`，使用真实原版 MMEffect、免清单插件和非输入桌面，安装中没有独立 MMHack／MMDPlugin DLL。输入产物与报告哈希一致，原始输入文件未改；未启用 NativePoseTestBinding，名称探针不获取 scene snapshot。

实际步骤为 0／1／2／3／2／3／4／5：空场景启动和旧 88 字节表拒绝、普通导入后的主／备／UI 与 RAW／DISPLAY 名称、删除后的旧引用拒绝、两次普通删除撤销／重做恢复、PMM 重开、真实生成材质读取。最终 Checks 为 3,210，是包含等待重试的累计断言计数，不能表述为 3,210 个互相独立的功能。模型稳定 ID 和 7 个具名元素 ID 保留，generation 依次为 1→3→5→6→7，旧代引用在删除／恢复后按期拒绝。

真实生成分支通过公开工程 codec 产生新的 PMM 与实际 Ogawa 网格旁车，再走普通 File Open。源模型只有 3 个材质；烘焙代理额外产生 `baked:3`，源 `MATERIAL` 索引 3 被拒绝，`RENDER_MATERIAL` 索引 3 的主／备／UI×RAW／DISPLAY 及 Facade `GetMaterialName` 都通过。此证据使用真实加载和代理生成，不是 fake proxy，也不把额外渲染材质伪装成源元素 ID。

## 保留失败与未修复的路径 P0

| 记录 | 实际边界 |
| --- | --- |
| ordinary-names-02（本地证据 `build/facade-native-names-20261202/ordinary-names-02/report.json`，未随本文发布）、03（本地证据 `build/facade-native-names-20261202/ordinary-names-03/report.json`，未随本文发布） | 旧 narrow guard 导致名称阶段失败，均为整体失败且未正常退出；诊断重试不覆盖旧报告 |
| ordinary-names-04（本地证据 `build/facade-native-names-20261202/ordinary-names-04/report.json`，未随本文发布） | 名称已读过，但传统旧 MME 导入没有可用的 Undo import，整体失败；不是本批已修复导入历史 |
| ordinary-names-05（本地证据 `build/facade-native-names-20261202/ordinary-names-05/report.json`，未随本文发布） | 非 ACP 中文／emoji 模型文件名下，名称阶段通过，但真实旧 MME 历史 capture 的对象路径 mismatch 拒绝删除；不是 UI helper 未点中 |

06 仅将模型文件名改为 ASCII `names-fixture.pmx`，PMX 内全部 Unicode、emoji、长名及空名称载荷没有删减。独立文件名范围回执（本地证据 `build/facade-native-names-20261202/filename-scope-receipt.json`，未随本文发布）确认 05／06 的完整 PMX 字节相同。06 的通过不代表修复或支持旧 MME 非 ACP 文件名；该 P0 继续排在后续修复队列。

窄路径转码是结合源码提出的机制解释，尚非已捕获的具体运行时输出。旧 scratch 已回收，未观察到当时实际返回空字符串的字节，不据此断言“运行时一定返回空路径”。传统旧 MME 导入 Undo 也未由本批修复；06 改用真实 Delete／Undo 生命周期验证名称代次，未把导入历史绕成通过。旧 target 选项、错误 probe 路径等失败日志继续保留。

自动翻译字典、受控身份维护之外的重排、原始名称字段／指针布局、完整 MMD 头文件兼容、唯一 alias、资源隔离／虚拟 backing 及 O(1) 版本底座仍未完成或未普通验收。既有 coverage/status 的状态和数量保持不变。

候选计划为 MMS-ABI-20261202-native-names-win64.zip（本地证据 `build/packages/MMS-ABI-20261202-native-names-win64.zip`，未随本文发布），汇总计划写入 verification.json（本地证据 `build/facade-native-names-20261202/verification.json`，未随本文发布）。生成及最终分发以实际记录为准，本说明不预填 SHA-256，也不标记整个目标完成。
