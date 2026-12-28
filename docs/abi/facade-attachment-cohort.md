# 附件关系暖缓存的完整身份集合校验

本批 `facade-attachment-cohort-20261201` 修复 `EDIT-02 / FACADE-NATIVE-ATTACHMENT-01` 中已经开放的旧插件附件父关系读取错误。完整唯一 ID 发行、虚拟资源替代和全部头文件兼容继续保留，未把碰撞拒绝计作这些目标完成。

## 问题与修复

旧缓存仅核对查询附件及其父模型在旧 ordinal 上的 alias。A、B 都仍存活时，如果原生稠密顺序交换而 ordinal alias 保持，查询当前属于 B 的 alias 仍可能读取缓存中的 A。其他未查询对象出现同类／跨类碰撞或零 alias 时，也可能漏检。旧实现失败记录（本地证据 `build/facade-attachment-cohort-20261201/red.log`，未随本文发布）准确停止于新反例的错误父关系断言。

现在每次读取先验证整个当前 descriptor、数量和两类 alias 集合。缓存同时记录原生 live-list revision、数量和全序列；任一变化都通过完整原生行重新准备双向映射，并在完整复验后一起发布。读取父关系后再次复验，输出先留在局部变量；漂移只允许两轮尝试，不发布半个结果。查询期间重入返回 BUSY，并保留可复用 scratch。

SDK 未变：`mms.scene` 仍为唯一 1.0 的88字节表，`mms.scene.edit` 仍为72字节表。alias 只存在 Facade 边界，原生服务继续只接收完整稳定引用；不新增 legacyAlias、裸指针、槽位或旧版前缀回退。

## 纯读与复杂度边界

生产回调由同一 Facade 模块的 Exp 转发取得，最终进入宿主 UI 线程的纯读 ordinal 扫描和 RenderModel／RenderAccessory 查找。源码核对（本地证据 `build/facade-attachment-cohort-20261201/alias-source-audit.json`，未随本文发布）确认这些冻结实现没有状态写入、插件回调、代理构建或消息泵。有限复读不能保证任意主动在最后一个 getter 返回后改动先前 alias 的恶意回调原子性，也不能保证观测点之间改后恢复的 ABA 可见；这些没有计为已验收。后续 Facade 自有 alias 发行与退休仍须补齐。

稳态适配器复用 scratch，不获取场景快照、不重新枚举全部原生对象，也不新增堆分配。当前成功稳态路径仍有4次 Describe、8次 count、2N次 alias getter和排序；Describe 每次扫描510槽，旧 ordinal getter 自身又扫描槽，整体可能包含 O(N*S) 成本。966项测试中100次稳态读取和递归回调禁止新分配；这不等于整个 DLL 或宿主零分配，也没有帧耗提速证据。真正的按对象／通道脏版本和轻量 O(1) 探测仍按 compute.md 推进。

MmsResult 私有适配器失败时保留调用者输出；既有旧 BOOL 导出的失败归零语义保持原契约，没有改成输出 canary 保留。

## 已取得证据

| 范围 | 结果 |
|---|---|
| 旧实现、新反例 | red.json（本地证据 `build/facade-attachment-cohort-20261201/red.json`，未随本文发布）：确实失败，两个 native 对象都存活 |
| 当前投影与旧入口边界 | green-final.log（本地证据 `build/facade-attachment-cohort-20261201/green-final.log`，未随本文发布）：966项通过；原19个OOM恢复点和新增15个alias-only OOM点均通过 |
| 刷新原子性 | alias-only变化且原生revision不变，第二类枚举失败／逐点OOM后，仅恢复原alias；禁止新分配和重新枚举仍读到旧映射，不能靠重建掩盖半发布 |
| 生命周期／真实原生接线／父关系编解码 | related.json（本地证据 `build/facade-attachment-cohort-20261201/related.json`，未随本文发布）：273／149／3050项通过；3050项使用fake公开服务 |
| 普通宿主、原版MME与参考头插件 | ordinary-real-01（本地证据 `build/facade-attachment-cohort-20261201/ordinary-real-01/report.json`，未随本文发布）：整份9用例通过、全部正常退出，19步正例与8类负例；每个实际加载Facade均匹配本批DLL |

普通正例包含未K父关系、一次双附件提交和一次Undo／Redo、NoOp保留Redo、SaveAs／Open，以及删除父模型、两次恢复与旧批次交错。父与骨稳定ID保留、完整child引用不变，模型generation 8→12→14；恢复键只允许精确已验证的父引用刷新，其余字节精确比较。没有把该规则写成跨重开完整键载荷相等，`crossReloadKeyBytesCompared=false`。模拟碰撞反例属于CPU夹具；普通运行不声称实际分配了相隔4GiB的对象。

本批只重编Facade、其内部组件和相关测试；宿主、内置插件、SDK及下游沿用前批已验收字节，没有公共ABI变更，因此没有重跑所有下游构建或所有物理后端运行。构建保留了并行物理改动之前的冻结基线，没有改外部稳定部署。所有运行使用非输入私有桌面。

## 继续保留的目标

ExpGetPmdID／ExpGetAcsID仍发行地址低32位；本批校验当前alias含义，不保证旧数值alias终身不复用，也尚未使发生碰撞的两个对象同时兼容工作。Adapter转发、HostApi的EXE绑定、restore/backing与名称解析必须一起迁移。MMSLegacyObjectBacking和MMSGetModelNameW私有宿主依赖尚未退休；原始布局字段和全部外部插件兼容状态不提升。classic原版MMD恢复分支未改。

最终汇总见 verification.json（本地证据 `build/facade-attachment-cohort-20261201/verification.json`，未随本文发布），候选为 MMS-ABI-20261201-attachment-cohort-win64.zip（本地证据 `build/packages/MMS-ABI-20261201-attachment-cohort-win64.zip`，未随本文发布），旁置SHA256、包内逐文件清单。完整目标未完成。
