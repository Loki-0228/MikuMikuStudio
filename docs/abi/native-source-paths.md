# 原生来源路径与受管 MME 兼容

本批 `legacy-unicode-path-20261202` 对应 `FACADE-RETIRE-01`，关联 MME-01、EDIT-02、VAL-01。原生来源读取、Facade 文件名投影、PMM 相对资源和冻结效果保存现已取得下述限定验收。整个原生 ABI／旧插件通用兼容目标仍在进行，覆盖状态和计数不提升。

## 当前产品与两条接口线

冻结输入为 ordinary-frozen-input（本地证据 `build/legacy-unicode-path-20261202/ordinary-frozen-input/manifest.json`，未随本文发布）：

- Host：`fae2a189bcd012b2031f0a85eb369b3b1e6991a6961662a54c5499871adcc667`。
- Facade：`3ec71290823ffe8e769df71e9778a0622619f25d7e4e82008990dae6512677f1`。

| 需求 | 原生公开接口／宿主 | Facade 与实证范围 |
| --- | --- | --- |
| 完整来源文本 | 唯一 `mms.scene` 1.0，表112字节，`readSourcePath` 位于偏移96，描述16字节。拒绝旧104字节及更小前缀 | 按完整稳定引用取得自有UTF-8，再投影为自有宽文本／兼容字节；不从raw backing借路径 |
| 来源读取原子性 | UI owner、停止／解绑／重入、严格UTF-8、1MiB预算、完整引用及输出区间检查 | 676项fake服务投影含name230、path229、受信点读取217；不等于全部插件运行 |
| 暂停期间的稳定来源 | `DrainEffectRegistration`建立同app/UI线程且无recovery的私有metadata作用域 | 仅源对象和身份成员稳定的同步窗口；geometry、snapshot、edit门禁保持 |
| 旧MME文件名容量 | 原生仍返回宿主完整来源，不做文件系统规范化 | 必要时仅使用可验证的8.3父目录，完整leaf保留；不能投影就预检拒绝 |
| 工程资源保存 | 模型／附件绝对字段失败才尝试实际saveTarget父目录的BOM UTF-8相对字段 | 载荷≤255加NUL；保留源路径／资源位置；严格同卷及UNC共享根；使用0003，不承诺原版MMD可读 |
| 冻结效果保存 | 现有通用effects CaptureAdmission／哈希／成对发布保留 | 私有同步capture在writer前固定Paths，纯Rewrite字节后单次opaque sink；不改原MME DLL或raw临时EMM |
| 通知式效果保存 | 实际EMM目标随通知传递，包括编号旁车的目标规则 | 原回调消费时固定映射，回调返回后严格文件身份验证及受控替换；失败保留恢复证据 |

公开路径契约详见 [SDK说明](../../sdk/mms/source-paths.md)。`MmsObjectRef`的ID和generation不可用alias、槽位或地址替代；允许空文本不代表消费者必须接受空来源。读取不取得几何或场景快照、不查文件、不规范化路径、不产生编辑，也不保证完整O(1)或零分配。

原37项Filename转发及Effekseer路由保持，旧EXE getter对不可编码路径仍可能返回空文本；本批迁移的是受管MME消费链，不能据此宣称所有旧Filename入口已迁移。完整唯一alias、自有虚拟backing和资源桥仍未完成。

## 为什么需要冻结保存接线

旧MME派生`.emd`的260字节拼接链已由 机器字节记录（本地证据 `build/legacy-unicode-path-20261202/mme-filename-capacity-01/findings.json`，未随本文发布）和 真实终止参数（本地证据 `build/legacy-unicode-path-20261202/ordinary-long-07-control/debug-events.json`，未随本文发布）定位。原始栈扫描只作返回地址候选；深度REA provider当时不可用，没有宣称已恢复完整调用栈。

8.3父目录投影避免旧容量终止，但不是工程中应持久化的来源。通知式保存已有还原收尾；long14（本地证据 `build/legacy-unicode-path-20261202/ordinary-long-14/report.json`，未随本文发布）和 long15（本地证据 `build/legacy-unicode-path-20261202/ordinary-long-15/report.json`，未随本文发布）进一步证明真实冻结保存直接调用同步writer，绕过`SavedPMMFile`通知，仍将投影目录写入EMM。long15已经确认完整文件保存通知，故不把该失败归为仅脚本提前读盘。

`MMSCaptureMmeAssignments`在Facade内部执行：先验证owner线程和当前注册表并持有不可变路径映射，再调用宿主writer，宽API只读其新产生的regular/no-reparse临时EMM，核对句柄、路径身份、长度和EOF，上限16MiB，然后纯文本还原到owned字节并同步调用sink。原生通用CaptureAdmission仍在返回后核对场景／历史身份。空场景同样拒绝worker；同线程重入、OOM、writer失败或S_FALSE、sink失败不发布宿主输出。上下文只作opaque回传，没有C++对象或宿主模型裸内存跨界。该入口不增加SDK表，也不为原MME写私有特判补丁。

保存通知的磁盘恢复仍要求备份身份一致、目标缺失且不覆盖新目标；1176／1177恢复复核（本地证据 `build/legacy-unicode-path-20261202/saved-path-static-review-02/review.json`，未随本文发布）与组件注入证据保留，不承诺任意文件系统的并发事务。8.3仍依赖文件系统支持；任意长leaf、已有短名祖先组合或媒体路径不因此扩容。

## 编译、组件与必要资源门禁

| 证据 | 结果与边界 |
| --- | --- |
| 20目标构建（本地证据 `build/legacy-unicode-path-20261202/build-frozen-capture-owner-01.json`，未随本文发布） | Host、Facade、受影响组件／探针及PMM测试构建退出0；on12-output只编译，不计硬件呈现 |
| 12组件（本地证据 `build/legacy-unicode-path-20261202/checks-frozen-owner-01/report.json`，未随本文发布） | 全部exit0；Scene418、effect-path1177、fake名称／路径／点读取676；host-live无数值计数 |
| 五下游（本地证据 `build/legacy-unicode-path-20261202/downstream/downstream-gate-summary.json`，未随本文发布） | configure/build全过，PhysX／PPF smoke各1/1；PPF复用Rust桥，MMV独立ABI不消费scene表；不是全部插件路径或物理运行验收 |
| 相对解析（本地证据 `build/legacy-unicode-path-20261202/checks-relative-load-01/report.json`，未随本文发布） | path_resolve121/0；同报告完整host子项失败，不能称整报告通过 |
| owner门禁（本地证据 `build/legacy-unicode-path-20261202/checks-relative-anchor-only-01/report.json`，未随本文发布） | 独立app、嵌套／过期ticket、只读线程及CWD变化不借用别的项目目录 |
| 保存资源门禁（本地证据 `build/legacy-unicode-path-20261202/checks-relative-save-02/report.json`，未随本文发布） | 前四项符合预期：codec、Default拒87、owner、真实长模型与X附件SaveCopy／CWD重开及旧PMM旁车保护 |
| 历史完整 host 超时（本地证据 `build/legacy-unicode-path-20261202/checks-relative-save-02/pmm-host-timeout.json`，未随本文发布） | 私有重绘 GetUpdate 1→0、六项 SCROLLINFO 通过。该轮达到全套 180 秒时限，原收据保留 `allProjectRegressionsPassed=false`。 |

BOM相对资源只锚定解析前冻结的`LoadScope` owner绝对工程目录，显式缺失不借CWD中的同名文件，人工确认的root mapping仍可用。Original、音频、视频和其他路径字段维持原路线。四项有界门禁不能替代完整项目回归或所有平台验收。

### 完整 PMM host 的历史超时与当前回归

当前工作树的完整 PMM host 套件在原 180 秒时限内用时 33.614 秒，自然退出 0。短读恢复的 16 种组合全部按顺序执行，随后完成恢复保存、V2 重开和余下用例。共通过 75,858 项检查，包含 201 次原生加载成功收尾、67 次预期错误和 6 次预期缺失模型中止。本卡仅给测试增加阶段日志。完整 host 收据（本地证据 `build/pmm-host-timeout-card-20261202/current-01/receipt.json`，未随本文发布）

同一工作树的 `legacy-unicode-path` 核心 12 个组件各自在独立非输入桌面自然退出 0。本卡汇总为 `allProjectRegressionsPassed=true`，覆盖完整 PMM host 和这 12 个组件。逐文件校验确认原冻结的 26 头文件／14 服务（`c8bc8856905d8770…`）完整包含在当前 27 头文件／15 服务（`9f2ef8d221e3fb76…`）中。12 组件收据（本地证据 `build/pmm-host-timeout-card-20261202/core/current-worktree-02/report.json`，未随本文发布） · 本卡汇总（本地证据 `build/pmm-host-timeout-card-20261202/verification.json`，未随本文发布）

旧轮从日志创建到生成 V2 短读夹具已经过 155.011 秒。第 182.324 秒写出的旁车记录了同目录 PMM 的实际 SHA-256。这个保存点位于 16 组 V1/V2 错误恢复、隔离时拒绝保存和成功重开 V1 之后。原运行器从验证私有桌面后才开始等 180 秒。文件时序说明整套运行接近截止时仍在推进。现场缺少线程栈、等待起点和系统负载记录，无法确定最后停在哪个调用或当时变慢的原因。旧文件及源码位置（本地证据 `build/pmm-host-timeout-card-20261202/repro-02/archived-timeout-timeline.json`，未随本文发布）

使用当时超时的同一 EXE（`5f8c9772…`）重跑两次。单独运行在 103.836 秒自然退出 0，按原顺序运行四个前序检查、使用与原路径等长的新目录后，完整套件在 95.314 秒自然退出 0。两次均保留私有桌面和 180 秒等待。短读阶段各采到 65 个线程。两轮主线程分别在 `NtUserEnableWindow` 和 `TextOutA`，工作线程中可见线程池及图形驱动等待。采样未见等待环或模态对话框。第二轮退出阶段主线程在 `Thread32Next`，随后正常结束。两轮均未复现短读死锁、弹框或 IME/TSF 退出阻塞。单独重跑（本地证据 `build/pmm-host-timeout-card-20261202/repro-01/receipt.json`，未随本文发布） · 原顺序重放（本地证据 `build/pmm-host-timeout-card-20261202/repro-02/receipt.json`，未随本文发布） · 短读线程栈（本地证据 `build/pmm-host-timeout-card-20261202/repro-02/stack-short-read.txt`，未随本文发布） · 退出线程栈（本地证据 `build/pmm-host-timeout-card-20261202/repro-02/stack-host-teardown.txt`，未随本文发布）

## 普通入口与真实旧MME

以下全部使用当前产品、原版MME副本和普通UI命令，在非输入私有桌面执行；原MME只保留既有可核对的导入名重写，没有改其求解或序列化逻辑。

| 报告 | 已验证范围 |
| --- | --- |
| long16（本地证据 `build/legacy-unicode-path-20261202/ordinary-long-16/report.json`，未随本文发布） | 287 UTF-8字节／191 UTF-16码元；8阶段，累计3292（含等待重试）；来源／名称、删除Undo/Redo/Undo、Save/Open、EMM完整规范路径及`Pmd1[0].show=false`往返、真实`baked:3`、正常退出0、源文件不变 |
| short10（本地证据 `build/legacy-unicode-path-20261202/ordinary-short-10/report.json`，未随本文发布） | 117／107；同8阶段及严格隐藏材质往返、生成材质、正常退出0；累计2845，不与旧short07的2834混用 |
| Parent05（本地证据 `build/legacy-unicode-path-20261202/ordinary-parent-05/report.json`，未随本文发布） | 正例19步＋八负例共9/9，各host正常0、源不变；只代表既定受控父字段 |
| Unicode附件05（本地证据 `build/legacy-unicode-path-20261202/ordinary-unicode-accessory-05/report.json`，未随本文发布） | `附件_日本🙂.x`正例19步、完整EMM来源及正常退出；未计附件自身删除历史 |
| 同安装双读03（本地证据 `build/legacy-unicode-path-20261202/same-install-readonly-03/report.json`，未随本文发布） | 同一安装／同一个缓存MME DLL，两个PID在不同非输入桌面重叠3.670711秒；各stage0/1累计5／905，正常退出0、窗口销毁、固定输入／141 helper未变 |

同安装测试不计配置隔离或并发保存：settings／mmconfig／MME INI是同一自有安装中的共享可变输出。两个不同临时安装的long／short并行报告也不替代同安装证据。

Parent04在旧fixture generator的无消息泵等待中60秒超时，未进入Parent宿主。共享生成器现在使用私有桌面、明确`--test-desktop`和能服务同步消息的等待，原60秒不延长；4项fake边界（本地证据 `build/legacy-unicode-path-20261202/fixture-private-dispatch-check-01/report.json`，未随本文发布）及 实际生成（本地证据 `build/legacy-unicode-path-20261202/generator-private-01/report.json`，未随本文发布）通过。Parent05使用该已核五文件fixture目录，不覆盖旧失败。

long12／13的完成通知观察边界和long14／15的真实路径失败均保留。脚本只确认同PID/TID、归属主窗口、精确已保存信息、唯一确定按钮1或2、且实际0003字段重构为原fixture的通知；10项fake（本地证据 `build/legacy-unicode-path-20261202/completed-save-notice-check-02/report.json`，未随本文发布）只说明助手接受／拒绝范围，不单独充当产品通过。长路径当前还要求实际通知被确认后才进入读回验证。

## 保留证据与未完成范围

所有旧报告和旧交付包保留：scene96名称批次、早期red、short01–09、long01–15、各次机器退出／工具／GUI观察失败，以及旧父字段和双实例记录均按当时产品身份解释，不用当前通过改写旧false。验证归档列出相关报告及SHA。

当前通过不扩展为：全部`mmd_plugin.h`字段／固定入口／资源、唯一alias、完整backing、原37Filename／Effekseer迁移、原版AIN推理、普通MME导入Undo、翻译字典、附件自身删除历史、配置隔离／并发保存、Win7 SP1实际运行或完整CPU／GPU降级验收。逐对象／通道脏版本、完整O(1)、零分配和性能提速仍未取得，本批不作速度承诺。

网格烘焙页的中英日“包含软体物理”说明已移除，页面和烘焙功能保留。源码与已编译冻结版本核对一致；本轮没有前台或像素视觉验收。

完整目标保持进行中。交付产品、SDK、清单与包校验见该分发批次的 `verification.json` 和发布目录中的 `verification-summary.json`。完整 PMM host 与核心 12 组件的最新回归结果见本卡汇总（本地证据 `build/pmm-host-timeout-card-20261202/verification.json`，未随本文发布）。
