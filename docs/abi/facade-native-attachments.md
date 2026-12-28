# Facade 附件关系的原生只读迁移

需求：`FACADE-NATIVE-ATTACHMENT-01`。

本批将现代 MMS 中 `GetAcsAttachedPmd` 的附件父模型、父骨骼读取接入公开 `mms.scene` 服务。Facade 消费公开 SDK 中的稳定对象及骨骼身份，再转换为旧插件所需的返回值。宿主不再提供 `MMSLegacyAccessoryAttachment` 私有导出，现代分支移除了读取旧镜像 `raw + 0x240` 的回退；原版 MMD standalone 的旧分支保留。

本页记录已经核实的实现和证据，不提升现有兼容覆盖状态。本批汇总验证记录（本地证据 `build/facade-native-attachment-20261201/verification.json`，未随本文发布）包含最终二进制对应的运行报告；下文同时保留构建过程中的原始证据。

## 公开接口

`mms.scene` 仍只有统一的 `1.0`。`MmsSceneApiV1` 从 64 字节扩为 88 字节，直接合并进当前表，不新增历史次版本、嵌套 `.base` 或旧尺寸前缀回退。

| 表成员 | x64 偏移 | 用途 |
|---|---:|---|
| `describeLiveObjects` | 64 | 准备当前对象身份与枚举元数据，返回枚举 revision 和数量 |
| `readLiveObjects` | 72 | 按 revision、对象种类和稠密序号复制已准备的对象记录 |
| `readAccessoryAttachment` | 80 | 读取当前附件的父对象、父骨骼稳定身份及骨骼顺序 |

三个 live 回调同时提供或同时为空。数据结构使用明确布局，大小分别为：

| 结构 | 字节数 |
|---|---:|
| `MmsSceneObjectListV1` | 24 |
| `MmsSceneLiveObjectV1` | 40 |
| `MmsSceneAttachmentV1` | 56 |

布局断言位于[公开 scene.h](../../sdk/mms/include/mms/scene.h)，契约测试同步检查当前表。调用者必须使用当前完整布局并查询 `major=1, minor=0`。

这些读取在 UI 线程执行。附件接口读取当前编辑状态，包括尚未注册的 draft 和播放状态，不执行动作轨道采样。合法的无父对象附件返回空关系；失效对象、未准备好的映射或非法父关系按契约返回错误，不把失败转换为“未绑定”。失败不修改调用者的输出。

## 枚举、身份与成本边界

live list 的 `revision` 只描述枚举内容的变化，不代表姿态、几何、材质或所有通道的统一版本。附件父关系可以在同一枚举 revision 内变化，不能据此缓存其编辑状态。

`Describe` 扫描模型和附件的合计 510 个槽。检测到结构变化时准备骨骼身份；骨骼 ID 向量受 64 MiB 预算约束，超限或准备失败时不发布半成品缓存。准备完成后的单次附件元数据读取不分配内存，也不获取全场景快照或执行全场景 capture。

这不等于整条旧 getter 通路为常数复杂度。当前基于 map 的身份查询为 `O(log N)`，旧 Exp ordinal 解析仍扫描槽；枚举准备和缓存构建也有各自的工作量。本批没有给出整条路径 `O(1)` 或帧耗提升的结论。

## 已执行的契约与回归

| 验证 | 已核实结果 | 原始证据 |
|---|---|---|
| Facade 附件投影与 modern MMHack 边界 | 689 项通过；包含 22 个分配失败恢复点 | attachment-unit.log（本地证据 `build/facade-native-attachment-20261201/attachment-unit.log`，未随本文发布） |
| Facade 原生客户端生命周期与字节投影 | 273 项通过 | module-unit.log（本地证据 `build/facade-native-attachment-20261201/module-unit.log`，未随本文发布） |
| 真实 Manager 与服务集成 | 149 项通过；没有全场景 capture 或可见测试窗口 | native-host-unit.log（本地证据 `build/facade-native-attachment-20261201/native-host-unit.log`，未随本文发布） |
| 宿主 live 对象索引 | 通过 | live-host-unit.log（本地证据 `build/facade-native-attachment-20261201/live-host-unit.log`，未随本文发布） |
| 原生场景读取契约 | 142 项通过 | scene-contract.log（本地证据 `build/facade-native-attachment-20261201/scene-contract.log`，未随本文发布） |

原有 11 项编辑器开关读取也用本批宿主与 Facade、受管原版 MME 0.37 做了冷、热运行回归，合计 44 次切换／还原通过。报告（本地证据 `build/facade-native-flags-20261201/run-8afaebe2410a4a0ca2ed8c636848f9a9/report.json`，未随本文发布）位于上一批证据目录，但其中输入路径指向本批候选；不能仅凭目录名称推断其输入版本。

免清单旧探针的五项分发回归通过：正常读取（本地证据 `build/facade-native-attachment-20261201/legacy-scene-dispatch-evw8e831/normal/result.log`，未随本文发布）、显式提交（本地证据 `build/facade-native-attachment-20261201/legacy-scene-dispatch-evw8e831/explicit/result.log`，未随本文发布）、重载（本地证据 `build/facade-native-attachment-20261201/legacy-scene-dispatch-evw8e831/reload/result.log`，未随本文发布）、Effect 工作线程（本地证据 `build/facade-native-attachment-20261201/legacy-scene-dispatch-evw8e831/effect-worker/result.log`，未随本文发布）和非法修改拒绝（本地证据 `build/facade-native-attachment-20261201/legacy-scene-dispatch-evw8e831/unsupported/result.log`，未随本文发布）。这些夹具本身不代替下面普通宿主的限定只读复测，也不代表真实 MME 的所有操作。

## 普通宿主附件探针的当前结果

限定只读范围的run-7b9d 报告（本地证据 `build/facade-native-attachment-20261201/run-7b9d7c4055504efbabccf784e7067e7c/report.json`，未随本文发布）已通过。普通 `MikuMikuStudio.exe` 同时装载受管原版 MME 0.37 和两个独立读取探针，冷、热运行各完成包含 baseline 的 8 个观测，合计 16 次原生服务与旧 getter 对比，均正常退出。

观测包含同一帧内解绑、绑定第 0 个骨骼、切换至第 1 个骨骼和再次解绑；即时结果相同，帧号保持不变，未先执行注册。同进程重新打开同一 PMM 后，两侧都恢复已保存的空关系，之前的 draft 父关系没有残留。报告未观测运行期引用 generation，不能据此扩充引用代次的验收覆盖。

该报告明确限定 `acceptanceScope="read-only mms.scene + Facade attachment migration"`、`readOnlyScope=true`、`ordinaryHistoryComplete=false`；只读读取／冷暖／同工程重开通过，不包含完整编辑历史验收。

严格 Undo／Redo 验收仍未通过。run-fbba 报告（本地证据 `build/facade-native-attachment-20261201/run-fbba8da7a5cb4f7d923fce5bcf7e022f/report.json`，未随本文发布）的总体结果为 `passed=false`，不能把前面的 draft 步骤通过写成整轮通过。启用 history 偏好后的复测报告（本地证据 `build/facade-native-attachment-20261201/run-43abbcf172914fb8b6b625b212c724c6/report.json`，未随本文发布）也为 `passed=false`；当前结果在等待普通控件 400 可用时失败，没有获得满足严格 Undo／Redo 期望的恢复证据。原始失败记录保留，后续复测结果须单独补充。

## 下游编译门禁

本批宿主候选基于上一轮冻结源码叠加受控文件构建。工作区中并行开发的物理实现，不因下列编译成功被计入本批功能验收。

| 消费者 | 本批编译范围 | 证据 |
|---|---|---|
| patch4mms | 冻结宿主内的 `mms_patch4mms`，输出 `dx12mmepatch.dll` | 最终构建（本地证据 `build/facade-native-attachment-20261201/final-build.log`，未随本文发布） |
| path_tracing | 冻结 `source/src/plugins/path_tracing`；SDK 为其相对指向的 `source/sdk/mms` | 最终命令和退出码（本地证据 `build/facade-native-attachment-20261201/downstream/logs/path-tracing-ehsc-result.json`，未随本文发布） |
| PhysX-MMS | 当前 C++ 插件针对本批 SDK 镜像重编；未启用 PhysX SDK 分支的 guard 修复后构建通过 | 重编日志（本地证据 `build/facade-native-attachment-20261201/physx-build-recheck.log`，未随本文发布） |
| PPF-Bone | C++ 适配层及其 C++ 依赖重编，未重新编译 Rust bridge | ppf-build.log（本地证据 `build/facade-native-attachment-20261201/ppf-build.log`，未随本文发布） |
| DXFX12／原 MME-DX12-Patch4MMS | `mme_mms_native` 与 mapping 生命周期契约目标构建；该契约复测通过 | 构建（本地证据 `build/facade-native-attachment-20261201/dxfx12-build.log`，未随本文发布）、契约（本地证据 `build/facade-native-attachment-20261201/dxfx12-mapping-test-recheck.log`，未随本文发布） |
| MMV4MMS | 当前产品重编，继续使用独立 `MmvHostServices`；不消费 `MmsSceneApiV1`，没有新增无消费者的 vendor SDK 头 | 最终命令和退出码（本地证据 `build/facade-native-attachment-20261201/downstream/logs/mmv-ehsc-result.json`，未随本文发布） |

path_tracing 与 MMV 的最终 configure/build 退出码均为 0，日志有实际 C++ 编译。两者恢复标准 MSVC `/EHsc` 后的记录作为最终证据，首次诊断配置及日志留存。path_tracing 最终无警告，MMV 仅有未使用 `d3d12.dll`、`dxgi.dll` delay-load 的 LNK4199。两项汇总（本地证据 `build/facade-native-attachment-20261201/downstream/path-mmv-gate-summary.json`，未随本文发布）不代替宿主 SDK 契约或运行验证。

PhysX 的 disabled-SDK guard 修复只恢复该配置的源码可编译性；没有据此验收启用 PhysX SDK 后的求解功能。PhysX、PPF 使用本批锁定 SDK 快照中的 offline-bake 能力位，也不代表该物理能力或宿主物理实现已获本批运行验收。并行开发后来新增的 `OFFLINE_BAKE_ONLY` 能力位与物理实现未纳入此冻结候选。PPF 的 C++ 构建通过不代表 Rust CPU／CUDA bridge 重新构建或全部平台通过。

## 已确认但尚未补齐的边界

1. 普通 `Initialize(false)` 路径没有 `NativePoseTestBinding`，父对象 UI 修改仍走旧写回。当前迁移是读取来源的迁移，不能据此宣称父关系编辑事务已原生化。
2. 旧 alias 将身份截断为 32 位；暖缓存后新增碰撞时，尚未保证拒绝歧义。下一批需要统一的唯一 alias 身份底座，不能把本批缓存或单元夹具当作所有动态碰撞均已安全处理的证据。

上述缺口和未通过的普通历史验收继续保留。合成服务、单元夹具及下游编译结果均不扩展为真实 MME 全部兼容结论，也不提高整体验收覆盖状态。

## 最终候选与后台测试

最终构建退出码为 0。最终定向检查（本地证据 `build/facade-native-attachment-20261201/final-checks.json`，未随本文发布）保留五项无窗口契约、真实 MME 开关冷暖、附件只读冷暖及五项旧插件分发结果，分别对应最终 EXE／DLL 的实际哈希。附件的最终只读报告为 run-b780（本地证据 `build/facade-native-attachment-20261201/run-b7801e087fb145f295d96c8c4d8ddb90/report.json`，未随本文发布），开关报告为 run-bf348（本地证据 `build/facade-native-flags-20261201/run-bf34814694d3461db855c433dc20494d/report.json`，未随本文发布）。

最终回归首次在正常关闭等待处超时，保留原始报告（本地证据 `build/facade-native-flags-20261201/run-ddcd5b41edc34f86a733c2e8ea6fb10d/report.json`，未随本文发布）。两个私有桌面运行器的关闭循环随后改用 `PrivateProcess.wait(.02)` 服务同步 USER32 消息；45 秒期限、确认框识别及正常退出断言不变。相同最终二进制复测通过，没有改为前台测试或放宽退出条件。

分发候选为 MMS-ABI-20261201-scene-live-sdk-win64.zip（本地证据 `build/packages/MMS-ABI-20261201-scene-live-sdk-win64.zip`，未随本文发布），SHA-256 为 `ac2abdde20cf6f9cf1899355a0dd6660bdbb45636a4cb4175693619a79cbe1c9`。随包保留 `sdk/mms` 结构和本体许可证；使用旧 64 字节场景表的原生插件必须按新头重编。包包含已实测宿主与内置插件，其他下游 DLL 仅作为编译门禁产物记录，没有打入运行包。此包保留用户要求删除的网格烘焙静态说明；普通父绑定历史与别名碰撞仍未完成，完整目标不因此收口。
