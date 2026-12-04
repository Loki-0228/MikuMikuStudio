# 旧 MME 与特效兼容

2026-12-01 已撤下 AINakawari v1.x 私有适配与旧分发包，当前仅保留[语言解限最小工具](../../tools/ainakawari_patch/README.md)。下文含 AIN 适配版的记录均为历史专用补丁证据，不再作为 Facade 通用兼容的验收依据。通用 MME／快照回归已脱离该补丁，在非输入桌面完成冷、热两次真实运行。[退役范围、恢复与未闭环项](facade-private-patch-retirement.md)

2026-11-30 修复 Effect 工作线程未进入替换回调的缺口。旧版在 D3D9Ex 用例的生命周期模式 4 得到 `entered=0`，失败记录继续保留。新版由 UI 捕获冻结 CPU 场景，获准的工作线程回调按插件包和线程获得独立投影；递归调用保留同一代，同线程同代子指针保持稳定，换代后重新获取子指针。已进入的回调持有旧代，UI 提交后的新回调立即看到新值。普通与迁移模式的真实 D3DX `GetDesc` 并发读取、场景替换、跨包替换、停止及关闭共 18 项通过，另 36 项编译前后停止和异常用例通过。35 项免配置场景分发、40 项隐藏窗口免配置加载、两项 CPU 回归及原版配置编译通过。[旧失败](../../build/mmdfacade-callbacks-nmnunkdu/0/private-process.log) · [Effect 18 项](../../build/mmdfacade-callbacks-df1llx7c/summary.json) · [编译边界 36 项](../../build/mmdfacade-callbacks-sy7tvbqg/summary.json) · [本轮汇总](../../build/legacy-effect-worker-20261130/verification.json)

工作线程投影改写会被检测、丢弃并退役相关安装者／代码所有者，保留实际 COM 方法返回值，宿主场景、脏标记和历史不变。投影不提供 mesh COM；无合法回调的异线程 getter 仍返回空，已暴露的缓存根无法刷新时转发原生方法。快照与页级投影按共享 1 GiB 预算准入，线程退出或包退役时释放。任意时刻访问实时根、工作线程写回事务、晚加载依赖及编译器、其他 Effect 槽位的完整真实语义和复杂场景捕获成本仍待验收。原版 MMEffect 0.37 的普通冷启动与缓存重开另行通过，它不证明真实 MME 使用了本轮所有 worker 分支。[真实 MME 启动](../../build/legacy-effect-worker-20261130/legacy-mme/vf-bye6zrmp/verification.json)

交付核查发现先前记录的 v1.4 AINakawari 补丁 ZIP 在原路径缺失，保留较早的现存包，并从干净的上游 `v0.6.0`（`62b074c`）与现有适配源码重新生成 v1.4.1；这不是对旧 ZIP 的逐字节恢复。新启动器仅从合并 Facade 导入所需入口。安装／恢复 11 项、快照契约 2 项和真实 0.6.0 Python 导入 4 项通过，解包安装后，原生面板及本次子进程的 Python Hub 在同一非输入桌面实际启动，正常关闭后均自行以 0 退出。启动用独立 Python 副本阻止网络，未修改发布包的启动器、应用或桥，也未运行 AI 推理；联网模型和完整推理流程不由该结果证明。[已退役原包清单](../../.local/recovery/ainakawari-private-20261201/originals.json) · [安装与启动验收](../../build/legacy-effect-worker-20261130/ainakawari-verification.json)

2026-11-18 灯光受控写回进展：已有迁移共同历史绑定下，`light_direction` 与 `MMDLight9` 的平行光浮点字段可与相机、骨骼、表情权重合并为一笔事务。按变动分量发布，不把用户方向强制复制到设备方向，也不改写未触及的高光色等字段；环境色 RGB 额外同步 PMM 使用的独立 x64 颜色存储，撤销恢复提交前的实际值。准备时核验不可变捕获源、独立灯光对象、关键帧池身份和隐藏颜色值，提交不分配内存；拒绝未知字段、非有限值、非平行光类型和过期输入。26 项实际加载器用例及 7 项内存/历史测试通过，light-ui 验证设备 SetLight、控件、撤销重做和编辑文本保留。证据见 `build/legacy-memory-contract/mms-light-history-20261118/summary.json`。这批用例走迁移绑定。普通 Release 随后也接入了共同历史，灯光方向和环境色的自有菜单写回、撤销重做与 PMM 重开见下文《普通启动的灯光事务》。方向光忽略的设备字段验证存储与传递，不代表新增灯型或渲染效果。

> 当前原版 FirstPersonCamera、LEGACY 递归识别和内存支持范围见[原版闭环记录](../records/mmdfacade-original-camera-2026-11-15.md)。下文保留既有接口背景与开发者显式清单示例；普通用户安装已支持的原版 DLL 无需手写这些清单。

[返回功能总览](README.md)

兼容产品名为 **MMDFacade**，宿主导出桥为 `MMDFacade.dll`。ABI 1/2 提供有限的 `device_reset_v1` / `device_reset_v2` 配置；ABI 3 的 `window_observer_v3` 与 ABI 4 的 `window_observer_v4` 提供生命周期和 UI 回调，支持单对象及数组工厂。设备 Reset/PostReset 已覆盖所加载的 ABI 2/3/4 包及数组中的各对象，回调异常或停止请求会撤销后续派发；每个对象收到真实设备结果，插件不能用修改 HRESULT 隐藏设备丢失；保留 Effekseer 在重置失败时不执行资源重建回调的专用处理。ABI 1 的 create1/destroy1、版本核验与 Reset 已接入显式配置，并避免调用不存在的后置/UI槽；标准 ABI 1–4 的未知 DLL 已接入免清单发现，完整 D3D 行为仍须逐项验证。 BeginScene、EndScene 和宿主索引绘制已向普通插件及数组派发前后回调，ABI 1 仅前置；异常或停止后延迟到设备调用结束再销毁。Effekseer 保留原生材质绘制通知位置，DX9 与启用 dx12mmepatch 的 D3D9On12 实测通过。普通插件的直接设备调用、其余方法、原生 D3D12 绕行路径及完整后置结果语义仍待补齐。ABI 4 的两个 D3DX 文件编译回调已接入 MME 的文件编译与缓存外层，支持参数及结果修改；启动阶段已加载编译器的 W/ExW 导出也会拦截（已验证 D3DX32/43 的静态导入及函数指针）。79 个 HookEffect 导出已接入共享虚表派发、首次原函数返回和插件退役管理；当前支持已加载的兼容包、可保留的映像虚表及模块内回调，真实 D3DX32/43 已覆盖24个重点方法，含 CloneEffect、最终 Release、参数块和设备 Reset，完整边界见[实现记录](effect-hook-implementation.json)。启动后新加载的编译器、完整重入语义及其余 Hook 边界仍未覆盖，不能视为完整 ABI 4 兼容。插件 UI 与自定义 include 的 Open/Close 已允许独立嵌套派发，同时保留编译器内部转发去重；同一 D3DX43 子 include 内的递归编译在无宿主基线亦访问异常，尚未解决。原版相机使用独立的 `first_person_camera_v4` 内存/输入适配。当前逐项状态见[头文件覆盖清单](mmd-plugin-coverage.json)，下方历史真实插件结果不自动成为本轮重跑结果。

119 个 D3D9 方法及其 238 个前后回调已通过 SDK/参考头签名校验，以及直接主体和包装主体两种类型派发测试。内置 MMHack 现将全部 119 个包装方法接入可选宿主入口，保留既有 MME 路由和 COM 生命周期；六类显式宿主入口进入包装层时会避免重复通知。真实工程已验证新增视口/渲染状态回调，COM 测试覆盖资源身份、引用计数和最后 Release；这不代表每个方法的全部真实行为均已验证。裸设备、原版 MMHack、底层设备内部调用、非宿主线程和原生 D3D12 绕行仍待补齐。详见 [逐项覆盖清单](mmd-plugin-coverage.json) 和 [推进记录](mmd-plugin-work-status.json)。

标准旧插件无需 `plugin.json`：把 x64 DLL 及相邻依赖放入 `PLUGINS/<目录>/` 或 `PLUGINS/LEGACY/<目录>/` 即可自动发现。DLL 必须导出 `version`，并有至少一组配对的 `create1`–`create4` / `destroy1`–`destroy4`，或 ABI 3/4 的数组工厂；实际采用加载后 `version()` 返回的 ABI。未知 DLL 不要求哈希登记，内置摘要用于防止检查与加载之间文件变化。已有显式清单优先；启用/禁用配置继续使用自动生成的插件 ID。40 个免清单用例覆盖版本、数组、相邻依赖、内容更新、旧缓存迁移和错误入口；真实工程的无清单 ABI4 回调及保存重开通过。这是通用加载能力，不能替代完整旧 MMD 内存和行为适配。

旧插件的私有场景视图已映射 61 项标量，覆盖相机、面板、播放游标、重力、自阴影及编辑器开关，并复制 x64 宿主独立保存的完整灯光对象。目的字段严格使用参考头偏移；相机位置等字段不能按 MMS 主数据块整体复制。参考头读回测试覆盖四种布尔源字节、源数据释放和写入隔离；真实 PMM 回归覆盖既有 MME、AINakawari 和保存重开。普通 Release 中，兼容的旧插件可以在宿主线程的回调内调用 `getMMDMainData()`，按需读取私有 CPU 场景视图。普通回调对私有视图的改动会被丢弃。有原生共同历史时，插件处理自己保留的菜单命令可提交获支持的字段，包括相机模式的灯光、相机姿态和相机键，以及模型模式的骨骼姿态和骨骼键。具体字段与验证范围见下文各项普通启动记录。

普通 Release 同时加载 MMEffect 0.37 和免清单 ABI3 参考头探针。探针对 11 个编辑器开关分别读取初值、切换值和恢复值，33 次结果均与宿主界面一致。这些开关的旧接口当前支持读取。最终构建在同一进程加载原生 ABI 探针，逐项核对界面、旧 getter 和原生快照的对应标志位。两次运行的构建哈希与逐次取值见[旧接口验证](../../build/view-flags/vf-rpg7gych/verification.json)和[最终 Release 联合验证](../../build/view-flags/vf-83nfvk89/verification.json)。四种源字节模式的读回见[参考头夹具记录](../../build/legacy-view-flags-20261128/root-read.log)。

配件读取链已补入只读快照：255 槽对象表、内置配件引用、列表状态、变换及挂接信息、CPU 材质、贴图类型和路径数据均由快照持有，别名保留同一对象指针。参考头验证覆盖稀疏槽、源释放与数组边界；真实工程读回 11 个配件并完成既有功能回归。网格 `ID3DXMesh` 尚未桥接，明确为空；贴图路径保留宿主实际的两条 UTF-16[512] 存储，参考头注释所写 [256] 的差异尚待核实。上述内容不代表通用原生 getter 或配件写回已经完成。

固定地址 getter 绑定新增按需取数接口：主线程的有效调用才请求场景数据，持有返回对象的所有权；递归取数、异常、取数期间的替换或退役返回空。取数函数和对象析构均在注册表锁外运行，退役须等本次 getter 返回后再完成导入还原。参考头 /O2、/Od 与 12 组原版相机回归已通过。此接口仍未接入任意旧插件的完整主数据生命周期；缓存子指针的稳定性和受控写回事务仍需完成。

持久场景视图已在真实参考头 getter 夹具中接通：同一来源和代际的骨骼、关键帧、文本及配件指针在预留容量内刷新时保持稳定，关键帧收缩清零旧槽。私有写入或指针篡改阻止刷新，显式丢弃只恢复副本；原址容量扩大目前拒绝，工程换代会退役子指针。6 项内存测试和既有真实 PMM 回归通过。这仍是通用宿主接入前的基础设施，插件生命周期、宿主事务写回与共同历史尚未完成。

私有视图修改现可冻结为独立准备记录，保存改动块的前后镜像、来源身份、ABI 存储类型、字节差异及已登记指针槽的变化（含空指针和关键帧池空闲槽）。捕获不跟随修改后的指针，也不写入宿主；视图刷新、丢弃或任何当前字节差异均使旧记录失效。捕获有内存预算，失败保留原修改。它只证明私有图像仍匹配；字段白名单、原生偏移转换、宿主场景一致性、受控事务和撤销重做仍待接入，不能把这些字节直接复制回源地址。

相机位置、Euler 旋转和距离的七个标量现可把私有视图改动转换为现有共同历史的准备事务。支持按字段撤销重做、保留未触及值和当前帧；未知字段或其他块混入时整次拒绝。初次提交验证私有镜像、宿主值、场景及历史版本；回放继续验证相机池和挂接对象，发布不分配内存。相机挂接模型/骨骼索引也已加入快照，使标量读回总数增至 50。该入口仍要求已有迁移绑定，只在隔离宿主测试中验证，未启用正式宿主的共同历史或任意旧插件写回；父模型资源继续使用宿主场景资源预算。

骨骼局部位置、四元数和显式 `bone_edited` 修改已新增迁移模式共同历史参与者，可与相机七个标量及其他模型骨骼合并为一笔事务。位置按分量记录，四元数整体记录，不擅自归一化或补写编辑标记；未支持的矩阵、物理参数、关键帧或指针修改使整笔拒绝。初次提交核对快照原生来源、池身份、骨骼数据、私有镜像及帧/版本；回放核对模型生命周期和结构，只写入本笔差量。所有子候选先完成准备及预算检查，再无分配发布。真实参考头 /O2、/Od DLL、多模型原子提交、撤销重做、预算/故障及过期校验通过；既有真实 PMM/MME/AINakawari 回归独立验证，不能代替新事务的产品接入。通用 getter 生命周期、自动提交及提交后的 UI/物理/视图协调已在迁移绑定下接入分发器，普通启动仍未启用，完整目标保持未完成。见 [本轮证据](../../build/legacy-memory-contract/mms-bone-pose-history-20261118/summary.json)。

新增 `LegacySceneSession` 回调事务协调器：两个真实参考头 DLL 共用持久视图，首次 getter 按需捕获，后续外层回调前刷新；嵌套调用只在最外层结束时提交，任一内层失败会丢弃本次私有修改。初始源/历史版本变化或退役请求拒绝发布，包括在共同历史最终准入检查里触发的退役。提交后的刷新失败单独报告，保留已提交事实，下一次回调重试刷新，不重复写入；插件退役后共同历史仍可撤销重做。外层调用决定显式提交或调整的记录策略，回调外缓存指针写入不会被静默接纳。此协调器随后已装入 `legacy_mmd_plugin` 分发器，要求已有共同历史迁移绑定；正式普通启动仍未启用该绑定。回调内重入的独立原生命令未合并到本笔私有内存事务，已有版本变化会使私有修改失效；全几何捕获的实际回调性能尚未验证。见 [回调协调验证](../../build/legacy-memory-contract/mms-scene-session-20261118/summary.json)。

在已有共同历史迁移绑定下，正式旧插件加载器现为入口 DLL 和启动时相邻私有依赖绑定 getter；没有该导入的依赖正常跳过。版本/工厂、启动、窗口、输入、设备、效果文件编译和标题查询均进入共享场景事务边界。修改提交后延迟至外部插件调用栈退出再发布 UI/物理/视图效果；停止或异常取消未提交修改，正常卸载后历史仍可回放。停止/析构异常则保留模块、对象和私有视图至进程退出，避免缓存指针悬空。14 个真实无 JSON 加载器用例通过，覆盖工厂写入/失败、嵌套、缓存骨骼指针、场景代际替换、设备回调、停止异常及标题提交后的同步 UI 重入保护；ABI 3/4 各 243、效果 54、免清单发现 40 项既有回归及真实 PMM 保存重开通过。此接线并未打开普通启动的共同历史绑定；HookEffect 虚表替换回调、晚加载 DLL、非场景回调参数的失败回滚和全几何捕获性能仍有缺口，原版相机专用路径也尚未迁移。真实 PMM 回归验证现有产品功能，不代表新内存事务已默认启用。见 [分发器接入证据](../../build/legacy-memory-contract/mms-scene-dispatch-20261118/summary.json)。

HookEffect 虚表替换回调现已接入迁移模式的场景事务边界。安装者和回调代码所属包分别进入、逆序退出，调用计数保护到提交与 UI 刷新结束；嵌套窗口及递归 Effect 调用只在最外层提交。忙碌、异线程或提交后的 UI 刷新期间转发原生 Effect 方法，避免无合法场景边界时运行替换回调；临时拒绝不退役插件。异常或停止取消私有场景改动，实际方法已经产生的 COM/GPU/输出参数副作用不回滚，返回值保持。新增 10 项实际无 JSON 加载器场景通过，套件共 24 项；79 方法边界、跨包顺序/拒绝及真实 D3DX32/43 最终 Release 验证通过。普通启动仍未启用共同历史；不能把这一补齐视为全部头文件适配完成。见 [Effect 场景接线证据](../../build/legacy-memory-contract/mms-effect-scene-20261118/summary.json)。

表情当前权重已加入迁移模式的混合场景事务，可与相机和多个模型骨骼一次提交、撤销及重做。初次提交检查快照来源、表结构、已登记指针身份、关键帧池身份及原生权重；回放只写本笔变动权重，保留其他表情与当前播放头，允许有限的负值和大于 1 的值。只改权重不额外请求物理重置，与现有原生表情编辑保持一致。参考头的 `morph_data` 是 `void*`，仅注明 `0xC0` 步长；本次使用宿主已建立的 x64 `0x38` 权重位置，不能扩展为全部内部布局已验证。25 项实际加载器场景、7 项内存/历史 CTest 和真实 PMM 既有回归通过；通用历史刷新同步表情数值框和滑块，0.53 对应精确第 53 格，保留尚未提交的输入文本。普通启动仍未启用共同历史，表情定义、材质、关键帧及其他字段写回保持未完成。见 [表情权重证据](../../build/legacy-memory-contract/mms-morph-history-20261118/summary.json)。

## 当前推进范围

### ABI 发布目录与免清单相机

ABI 发布脚本读取当前完整档 x64 构建，打包 `MikuMikuStudio.exe`、兼容 DLL `MMDFacade.dll` 和第一人称相机。相机带原许可及说明，宿主通过 DLL 的适配标记自动发现。发布检查覆盖文件校验、混入用户文件时拒绝覆盖以及失败恢复。[打包说明](../development/win7-build.md)

合并 MMDPlugin 提供者后的 ZIP 已通过 DX9 和原生 DX12 解包启动测试。DX9 验证了无兼容 DLL 时启动自带相机，以及同一安装双开时 MME 与 Effekseer 同时加载、正常退出。AINakawari 适配版通过了原生面板和从插件目录读取相对 Python 工作目录的启动测试。[DX9 发布包](../../build/combined-facade-20261123/dx9-zip-o0g120sv/verification.json) · [DX12 发布包](../../build/combined-facade-20261123/dx12-zip-pb_128qo/verification.json) · [双开](../../build/combined-facade-20261123/dx9-dual-p7z846ey/verification.json) · [AINakawari](../../build/combined-facade-20261123/dx9-ain-3wci9i0y/verification.json)

候选预检现在核对 `MMDFacade.dll` 的内置兼容导出与导入表，发行和 CMake 安装布局均拒绝独立的 `MMDPlugin.dll` 与 `MMHack.dll`。新版 ZIP 在没有独立兼容 DLL 时完成 DX9 双开并加载 MME 与 Effekseer，也通过了原生 DX12 首帧和 AINakawari 面板启动。另用原版 `MMDPlugin.dll` 随旧插件放在 `PLUGINS/LEGACY` 下，确认 Effekseer 正常启动，原版 DLL 未加载且字节未变。 [发布包摘要与运行证据](../../build/combined-facade-20261123/latest-package-verification.json)

专用 ABI 打包脚本在发布前核对待发布字节。Facade 必须直接导出 MMDPlugin 和内置 MME 的关键入口，EXE 和 Facade 的普通及延迟导入均不得依赖独立桥。用同一 ZIP 重跑正常启动，在两个 DX9 进程的已加载模块中均只看到合并版 Facade。放回原版 `MMDPlugin.dll` 的测试也核对了进程模块和原文件字节。 [当前发布包验证](../../build/combined-facade-current-20261123/verification.json)

MMDPlugin 兼容导出与 Effect 钩子由 `MMDFacade.dll` 目标直接构建。单独构建 Facade 也会提供这组导出，完整 MMS 发布包同时包含内置 MME 桥。新版发布包保留现有导出及序号，通过无 Facade 的启动、DX9 双开加载 MME 与 Effekseer、保留原版 DLL 的加载、原生 DX12 首帧和 AINakawari 面板及 Python 启动。单独构建的 Facade 也通过原版 Effekseer 启动。 [发布包清单与运行记录](../../build/facade-provider-20261123/verification.json)

AINakawari 0.6.0 补丁 v1.2 的宿主更新只包含 `MikuMikuStudio.exe` 与 `MMDFacade.dll`。打包时检查 Facade 导出和两个宿主文件的导入表。实测完整插件的原生面板与 Python 后台在无独立兼容 DLL 时正常启动，放回原版 `MMDPlugin.dll` 后仍通过，原文件字节保持一致。v1.1 到 v1.2 的升级保留首次安装备份并通过恢复验证。 [补丁运行记录](../../build/ainakawari-combined-v12-liolb7e4/verification.json)

### 旧MME包装剩余验收

MME-01／REC-03 的后台启动验收覆盖缺回调的效果 DLL。真实引导器拒绝初始化时，隐藏与任务栏模式均将原因写入诊断日志并返回原致命退出码。首帧初始化失败时，内置 Facade 可通过宿主私有导出 `MMSReportLegacyMmeInitializationFailure` 记录缺少默认效果或一般初始化错误；独立路由夹具验证同一错误连续重试只报告一次。用原版 MMEffect 0.37 实测了成功启动、模态测试窗口隔离、正常关闭、取消回收和错误桌面名。该变更属于旧桥和宿主测试模式，原生插件 ABI 版本保持不变。[启动失败](../../build/background-fatal-20261124/verified/complete/verification.json) · [首帧路由夹具](../../build/background-fatal-20261124/facade-router-private.json) · [原版 MMEffect](../../build/background-fatal-20261124/healthy-mme/verification.json)

随 MMS 构建和分发的 `MMDFacade.dll` 已包含宿主转发与内置 MME 钩子。37 个 `Exp*` 的名称和序号保留，内置桥的原序号 1～25 映射到 101～125。加载时解析宿主转发导出；业务读取已通过同一DLL的标准原生客户端接入编辑器开关、父关系及名称服务，不把装载解析等同于所有业务仍读取私有宿主字段。MMS 在启用内置 MME 时，等 facade 初始化结束后才安装 D3D9／D3DX 钩子并加载 MMEffect。显式选择原版外部 `MMHack.dll` 的受管包继续使用原有加载方式。[构建](../../src/legacy_adapter/CMakeLists.txt) · [加载顺序](../../src/plugins/legacy_runtime.cpp)

实际检查 MMEffect 0.37 x64 的 PE 导入表，原 DLL 从 `MMHack.dll` 按名称导入 22 个函数，从 `MikuMikuDance.exe` 按名称导入 27 个函数。内置模式缓存中的两组导入均指向同一个 `MMDFacade.dll`；序号映射另有 PE 夹具覆盖。真实旧 MME 在 DX9、D3D9On12 和原版外部桥 DX9 三组验证了同名／嵌套离屏通道、删除历史及新进程保存重开。同一安装双开，以 285 字符偏好路径及 277～278 字符缓存 DLL 验证并发、缓存一致和重启读回；安装与内置缓存均无单独的 `MMHack.dll`。[内置 DX9](../../build/facade-single-20261121/builtin-dx9/summary.json) · [内置 D3D9On12](../../build/facade-single-20261121/builtin-on12/summary.json) · [外部 DX9](../../build/facade-single-20261121/external-dx9/summary.json) · [同一安装双开](../../build/facade-single-20261121/instances/legacy-mme-instances-4rioadni/summary.json)

真实 MMEffect 0.37 的模型分配依赖绘制顺序及 MME 已登记的对象表。已验证普通删除后撤销、重做、另存和重开时的整模 FX、逐材质 FX 和隐藏状态，以及删除期间修改存活模型的分配。真实 MMEffect 0.37 也已验证模型材质拥有的十二层离屏链，经普通按钮或原生插件删除后仍可撤销并重开。[模型效果历史与验收边界](history.md#模型删除恢复旧-mme-手工分配)

适配器/包路径/改名支持已有最新实现记录；旧表里全部未实现已过期。需核实剩余兼容范围而非重建。

旧材质名称文件回读的解析专项能跳过 PMX 2.1 的 QDEF 权重记录，并验证把同一文件标成 2.0 时整次拒绝、先前结果保留。此历史解析证据及classic范围继续保留，真实 MMEffect 该文件回退路径仍未据此完成验收。现代Facade名称读取现走公开readName，服务拒绝时不借此旧文件路径冒充实时名称。[历史解析验证](../../build/pmx21-gravity-20261121/material-probe.log) · [当前名称服务](facade-native-names.md)

PMD 的同名 `.txt` 按材质顺序提供显示名。宿主加载模型时保留空行对应的材质槽，带 UTF-8 BOM 的文件按 UTF-8 解码，其他文件按 Windows 当前 ANSI 代码页解码。2026-11-24 的历史验收包含 `mms.scene` 材质快照、当时的 `MMSGetModelNameW` 和 Facade 的 `GetMaterialName`，原版 MMEffect 0.37 x64 的效果分配窗口完成了导入和新进程重开。原生路径另验证修改文本后撤销、重做仍还原导入时名称。旧 MME 路径使用传统导入，模型导入历史的验收范围仍限于原生路径；本轮普通名称验证使用Delete／Undo而非导入Undo，不把此旧限制改成已修。[原生验证](../../build/pmd-plugin-names-20261124/native-final/verification.json) · [真实 MME 控件](../../build/pmd-plugin-names-20261124/mme-final/verification.json)

当前[原生名称批次](facade-native-names.md)使用唯一scene1.0表96字节的readName，旧EXE名称导出已退休。Facade将稳定引用名称投影为宽字符串，DXFX12材质窗口也不再通过低32位对象号找名称。[ordinary-names-06](../../build/facade-native-names-20261202/ordinary-names-06/report.json)在真实原版MME、免清单及非输入桌面通过主／备／UI×RAW／DISPLAY、删除与两次恢复、PMM重开和实际Ogawa旁车生成的额外 `baked:3`，正常退出。模型与7个具名元素ID保留、代次1→3→5→6→7；3210是含重试的累计断言。该通过不等于自动翻译字典、完整原始名称字段、唯一alias或虚拟backing已完成。

**旧MME非ACP模型文件名的删除历史P0仍未修复。** [05](../../build/facade-native-names-20261202/ordinary-names-05/report.json)名称阶段通过，但历史capture对象路径mismatch拒绝删除，不是UI helper问题；06仅改ASCII文件名，[回执](../../build/facade-native-names-20261202/filename-scope-receipt.json)证明PMX所有Unicode／emoji长名及空槽字节完全相同。窄转码机制仅为源码推断，旧scratch已回收，未观察到当时实际空字符串输出。02／03旧narrow guard失败及04传统导入Undo不可用也保留；不能以06通过宣布这些路径已修复。该模型路径问题与先前Unicode效果文件保存的独立验收分开记录。

验收要求：改名EXE/子目录/移动安装、EMM保存重开、材质/Toon/阴影/离屏/重载；只声明实际已验证版本；未知版本不得冒充支持。

依赖：ABI-01。任务标识：ABI-10。

### 旧插件接口兼容目标

以 `{MMDPLUGIN_REFERENCE_HEADER}` 为只读参考实现 MMS 的 MMDPlugin 兼容层。按插件实际需要核对 `MMDPlugin.dll` 导入、`createN`／`destroyN` 工厂和 D3D9 前后回调的版本、顺序与对象寿命。参考头中依赖原版 EXE 固定偏移的辅助函数单独列为兼容限制。适配工作以公开接口行为为范围，保留插件原有的配套运行时要求，不重制 oigami 的原始发布。对照 [MMDPlugin 0.41 x64 开发者包发布页](https://bowlroll.net/file/135503)。

感谢 oigami（おいがみ）创建 MMDPlugin，为 MMD 插件开发拓展了可能性。其 MMDPlugin 回调接口与舞力介入 P 的 MikuMikuEffect 随包提供的 MMHack 桥接各有独立的加载入口。见 [oigami 的开发自述](https://forum.tcu-ctrl.jp/wp-content/uploads/2017/03/ctrljournal_vol.7_C91.pdf#page=28)、[MMDPlugin 安装器仓库](https://github.com/oigami/MMDPluginInstallManager)及[舞力介入 P 的 MME 安装说明](https://codezine.jp/article/detail/5997?p=2)。

| 插件或接口 | 实际依赖 | MMS 验证状态 |
| --- | --- | --- |
| MikuMikuEffect 0.37 x64 | 原版 `MMEffect.dll` 导入 `MMHack.dll`。可用用户提供的原版 MMHack 或 MMS 内置桥接。 | 已有实际加载、FX 像素变化、对象删除与退出证据，见[桥接验证记录](../records/abi-mmhack-bridge-2026-11-04.md)。 |
| MMDUtility 核心，ABI 3，源码 `0bff277` | `MMDPlugin.dll` 的 `getHWND` 和 `createWM_APP_ID`。 | 原样源码构建在 MMS 产品中创建自己的菜单，与另外两个观察包同时加载并正常退出。此行覆盖核心 DLL，子插件和相互查询对象接口另行验证。见[固定版本的源码](https://github.com/oigami/MMDUtility/tree/0bff27755a5d86dbb8a5be3f264101ee4bf52f86/MMDUtility)。 |
| ExamplePlugin，源码适配 `242115c` | 同一提供者的两个导出，以及归属于该包的 `WM_COMMAND`。 | 适配了 ABI 3 版本声明、菜单消息和 INI 路径的所有权。实测菜单勾选开关、其他包同时运行及退出。保留版本 1 的对照 DLL 被拒绝，有效包继续启动。见[固定版本的源码](https://github.com/PTOM76/mmdplugin-ExamplePlugin/tree/242115c99faabf2bc195e1a24a82bd63f5e4718d)。 |
| DispPlayingFrame，ABI 3，源码适配 `64d7305` | 兼容提供者的 `getHWND` 和 MMS 宿主的 `MMSAcquireLegacyPlaybackMap`。 | 隔离 Release 程序自动发现并启用包。控件随相机距离控件移动，覆盖负帧跳转、播放推进、停播跳帧及退出。和真实 MME 0.37 x64 共存时，Release 离屏回归实测显示 `-18 → 124 → 125 → 42` 并正常退出。见[固定版本的上游源码](https://github.com/Soul-chan/MMDPluginDLL/blob/64d73053739dac0dc126a2c712f5adb72bcd2e78/DispPlayingFrame/DispPlayingFrame.cpp)。 |
| EffekseerForMMD，源码 `c55b2f4` | ABI 2 工厂、设备重置和绘制回调、模型查询及文件 hook。 | 新增 `device_reset_v2` 只覆盖合成插件的重置契约；原插件整体未支持，粒子绘制未验证。见[固定版本的项目源码](https://github.com/oigami/EffekseerForMMD/tree/c55b2f4e0e26cee473931624f0180eec84c297e2)。 |
| FirstPersonCamera，源码 `f71c300` | 使用 ABI 4 工厂和鼠标回调。 | 已核对源码。此候选需要单独适配和实测。 |
| MMDDiscordRPC，源码 `61ce9b9` | 使用 ABI 3 工厂，另加载 Discord SDK、安装线程定时器并替换主窗窗口过程。该提交未找到 `destroy3` 实现。 | 已核对源码。此候选需要明确移除定时器和还原窗口过程的生命周期，尚未执行。 |
| CameraModeUndo、OutsideParentReaderWriter、SetCameraFollowBone、SwapOutsideParent，源码 `64d7305` | 原样代码读取原版 `MMDMainData`，并检查 MMD 版本。 | 已核对源码依赖，核心操作需要映射到 MMS 的相机、外亲或历史接口，尚无原样运行通过的证据。见[固定版本的项目源码](https://github.com/Soul-chan/MMDPluginDLL/tree/64d73053739dac0dc126a2c712f5adb72bcd2e78)。 |
| MMS 原生插件 | `MMSPluginGetApi` 和 MMS 宿主函数表。 | 沿用[原生 SDK 的接口与验收](../../sdk/mms/README.md)。 |

三个已验证的窗口观察包与 MME 0.37 x64 同时加载时，菜单操作正常，包按启动的逆序停止和销毁。另用真实 D3D9 探针分别对比内置与原版 MMHack，设备重置前后保留同一设备和视口，FX 像素对照一致。设备重置对照覆盖观察包与 MME 共存，其他旧插件的图形回调需要各自验收。MMS 原生 ABI 和旧插件导出检查均通过独立 CTest。

DispPlayingFrame 的上游版本检查 MMD 9.31 并读取 `MMDMainData`。源码适配版通过映射入口识别宿主能力并读取播放帧。oigami 的 AutoSave 还直接调用原版宿主固定偏移处的保存函数，其保存操作需要另行适配。见 [AutoSave 源码](https://github.com/oigami/MMDUtility/blob/0bff27755a5d86dbb8a5be3f264101ee4bf52f86/AutoSave/AutoSave.cpp)。

本地 MMD 9.32 x64 的 `ExpGetFrameTime` 静态核对显示，主数据指针槽仍位于 EXE 的 RVA `0x1445F8`。它读取的播放标志、停播帧号和播放秒数偏移与样本 9.31 头文件相同，但宿主对播放标志只读取一个字节，样本声明为四字节整数。旧样本读取版本号的 RVA `0x132EA8` 也仍有效，读到的值为 `9.32`，会被上游的 `== 9.31` 检查拒绝。此核对仅覆盖版本读取及播放字段。MMS 适配版继续从宿主自身的状态访问器填充公开映射，MME 的内置桥接通过命名导出取得帧时间。

### MMS 窗口观察插件包

适配插件可放在 MMS 安装目录的 `PLUGINS/<包目录>/`，由 `maxDepth` 配置控制递归深度。普通旧插件沿用原版 SDK 的链接方式。MMS 使用 EXE 同目录的 `MMDFacade.dll` 提供 `getHWND`、`createWM_APP_ID` 等导出，缓存副本中的 `MMDPlugin.dll` 和 `MikuMikuDance.exe` 名称导入及 RVA 延迟导入会指向该 facade。此路径支持名称导入，导入序号必须有对应的映射才可使用。宿主保留原插件文件，在工厂和回调阶段为改写映像的常用模块路径查询返回原安装路径。扫描会忽略原版插件目录内的 `MMDPlugin.dll`。独立的 `MMDPlugin.dll` 仅在测试构建中生成，用于复现旧插件链接方式。

提供者不从工作目录或各插件包里搜索。请勿把第三方 DLL 放入上述提供者位置。其他插件所需的原版 MMDPlugin 运行时依各自文档配置。MMDPlugin 与 MME 所需的 MMHack 分别配置；两条兼容路径都不要求 MMS 主程序使用固定文件名。

```json
{
  "schemaVersion": 1,
  "id": "example.dispplayingframe",
  "name": "DispPlayingFrame",
  "version": "1.0.0",
  "kind": "legacy_mmdplugin",
  "profile": "window_observer_v3",
  "entry": "DispPlayingFrame.dll",
  "sha256": "<替换为实际 DLL 的 SHA-256，共 64 个小写十六进制字符>",
  "architecture": "x64",
  "minWindows": "6.1.7601",
  "reloadPolicy": "restart"
}
```

使用 `Get-FileHash -Algorithm SHA256` 取得 DLL 摘要并转为小写。宿主按解析后的包顺序逐个启动，每个包独立处理加载错误，同一 DLL 只启用一次。将包 ID 加入 `PLUGINS/config.json` 的 `disabledPlugins` 并重启即可停用。宿主加载前检查 x64、摘要和依赖，允许 MMS 提供者及系统依赖。清单代表使用者选择运行该 DLL，SHA-256 用于确认文件与清单相符。DLL 在 MMS 进程内执行，应采用可信源码及构建产物。

窗口与设备就绪后，宿主调用 `version` 和对应版本的工厂，在全部对象创建后调用 `start`。工厂收到借用的宿主 D3D9 设备。ABI 3/4 的 UI 配置支持线程 CWP 观察、主窗口结果回调、消息过滤、取消息及键鼠钩子；CWP 来自实际 `WH_CALLWNDPROC`，不按消息 ID 或窗口归属筛选，也不为 posted dispatch 合成观察回调。`getDLL3Object` 在宿主线程按标题查询已创建对象。物理键鼠输入到钩子的完整链路仍需验收。

嵌套 UI 消息可以继续调用插件；内层失败时先撤销该包的新回调，等最外层返回再销毁。退出时先停止派发，再调用各对象的 `stop` 及 DLL 配对的销毁函数，清理菜单后卸载。消息 ID 在进程生命周期内不复用。完整 D3D/D3DX 回调和原版固定地址内存读写仍在适配，不可由这些 UI 验证推定完成。

窗口观察包必须直接导出 `version`，并提供配对的 `create3`/`destroy3` 或 `create4`/`destroy4`。没有对应单对象工厂时，选择 `createArray3`/`destroyArray3` 或 `createArray4`/`destroyArray4`。数组对象逐个启动、停止，整组只调用一次数组销毁函数。开发者显式清单中，ABI 4 使用 `"profile": "window_observer_v4"`；这不会自动放行未识别旧插件或声明 D3DX 兼容。宿主先读取 PE 直接导出表，再加载 DLL 并调用 `version()` 核对版本。原有 ABI 3 缺失/转发导出夹具在 `DllMain` 之前被拒绝；ABI 4 工厂和回调的运行矩阵独立记录在覆盖清单中。

仓库中的 `legacy_observer_export_preflight` CTest 用例覆盖直接导出、缺失导出、转发导出、两个提供者位置的优先顺序以及改名宿主调用。构建目标 `legacy_observer_export_tests` 后即可运行，测试程序和合成 DLL 随目标编译并输出到构建目录的 `tests/` 下，无需第三方插件或 GPU。

复现样本时，使用表中固定提交的 DispPlayingFrame 源码。将原来的 MMD 版本检查替换为映射导出的能力检查，将定时器的数据读取改为下方的只读快照。在 `start` 创建显示控件，保留窗口位置观察回调，并在 `stop` 停止定时器后销毁控件。用 x64 MSVC 构建，包含 MMS 的 `sdk/mms/include`，并使用本构建生成的 `MMDPlugin.lib` 解析 `getHWND`。测试所用的样本 DLL、宿主和提供者的摘要均保存在隔离验收记录中。

样本准备脚本（历史测试脚本，未随当前分支发布）从本地上游仓库读取固定提交，只向新建目录写入适配源码和原 MIT 许可。以下示例从 MMS 根目录运行，使用已经准备好的 x64 MSVC 环境与 Release 构建。替换上游仓库路径及构建目录。

```powershell
$mms = (Get-Location).Path
$sample = Join-Path $mms 'build/legacy-frame-sample'
python tests/plugins/prepare_legacy_dispplayingframe.py '{LEGACY_PLUGIN_PATH}' $sample
Copy-Item 'build/cmake/lib/Release/MMDPlugin.lib' "$sample/MMDPlugin/MMDPlugin.lib"
Push-Location $sample
cl /nologo /EHsc /std:c++17 /LD /MT /O2 /utf-8 /DUNICODE /D_UNICODE /I"$mms/sdk/mms/include" DispPlayingFrame/DispPlayingFrame.cpp /link /out:DispPlayingFrame.dll user32.lib gdi32.lib
Pop-Location
```

按此流程重建的 DLL 已在隐藏 Win32 控件上实测。探针写入停播帧、播放游标及停止后的帧号，控件依次显示 `-18 → 123 → 42`。停用后控件销毁，DLL 卸载。该探针使用真实映射与生产加载代码，未创建 D3D9 设备。

同一重建 DLL 在隔离 Release 正常入口完成离屏播放，实测显示 `-18 → 125 → 126 → 42`。用同一宿主和样本分别停用、填写错误的 SHA-256、移除兼容提供者时，均未加载样本，程序仍正常退出。

用仓库中的 离屏播放回归脚本（历史测试脚本，未随当前分支发布） 复跑正向用例。等其他构建和验证进程结束后，从 MMS 根目录执行。普通 MMS 会话可以留在独立安装目录。脚本将宿主、提供者和样本复制到新的输出目录，每个 Windows 会话同时只运行一个该脚本的用例。输出目录保留帧号与退出结果 `result.json` 和日志 `runtime.log`。

```powershell
python -B tests/plugins/run_legacy_observer_smoke.py `
    --exe 'build/cmake/Release/MikuMikuDance.exe' `
    --provider 'build/cmake/Release/PLUGINS/LEGACY/MMDPlugin.dll' `
    --sample "$sample/DispPlayingFrame.dll" `
    --output 'build/legacy-observer-smoke'
```

排查异常退出时，请保留这两个文件。`result.json` 记录清理前的退出码、关闭或终止请求、Windows 进程创建和退出时间。时间以 Windows FILETIME 的 100 纳秒计数记录，写为字符串以保留整数精度。可以结合 `runtime.log` 的宿主关闭标记，确认退出发生在测试清理之前还是之后。

需要排查包被拒绝的原因时，可在启动前将 `MIKUMIKUSTUDIO_TRACE_FILE` 设为可写日志文件，查看 `LEGACY_MMD` 记录。未放置有效清单的 DLL 不会作为窗口观察包启动。

同一可选日志还记录 `SHUTDOWN begin`、`WM_DESTROY begin` 和 `NORMAL_EXIT code=...`，可与进程退出码和插件停止记录对照。启用或停用 DispPlayingFrame 的隔离用例都按此顺序记录并以 0 退出。启用用例在窗口销毁开始后记录插件停止。

### 公开播放状态映射

优先面向可从源码适配的插件。通过 `GetProcAddress` 从宿主 EXE 查询 `MMSAcquireLegacyPlaybackMap`，在编辑器线程请求版本 1。返回的是只读 Windows 文件映射句柄。记录含字节长度、版本、播放标志、有符号时间轴帧、快照序号和时间轴秒数，使用固定宽度字段并且不含宿主指针。见 [C 接口头文件](../../sdk/mms/include/mms/legacy_playback_map.h)。

一次请求获得一份不可变快照。消费者用 `FILE_MAP_READ` 映射后验证版本和长度，用完解除映射并关闭句柄。需要新状态时重新请求。停播读取有符号编辑帧，播放读取宿主的实际播放游标，以 30 帧/秒换算为帧。请求失败返回空句柄。启动前、退出后、非编辑器线程和工程恢复隔离期均返回 `ERROR_NOT_READY`，未知版本返回 `ERROR_REVISION_MISMATCH`。

隐藏编辑器验证了输入负帧、开始播放、停止后重新跳帧、拒绝写映射，以及保留快照跨编辑器退出仍可读。早期使用独立测试提供者验证只读映射及控件移除。随后的隔离 Release 验证使用正式清单和提供者，确认自动加载、位置观察回调及退出。停用清单、摘要不匹配、缺少提供者和不支持的导入均实测保留编辑器的正常退出。完全隐藏的窗口会暂停播放更新，连续播放用显示器范围之外且未激活的窗口验证。

关闭效果预编译的隔离构建在默认效果初始化时超时。两组阶段日志均显示 MME 加载和 D3D9 设备创建已返回，停点在 MME 所需的同步效果创建。以既有完整构建的三个预编译效果资源重链同一 Release 核心后，受保护的隐藏场景探针通过仅 MME 和双插件对照。两组真实 MME 0.37 x64 的特效开启、关闭和恢复均读回 `286146 → 0 → 286146` 个绿色像素。双插件用例中，真实播放命令和受控时钟推进使 DispPlayingFrame 从 123 更新到 153，停播跳转后显示 42，关闭时控件、插件和提供者均已释放。另用相同资源重链正常产品入口，双插件用例记录了真实播放循环的 126 到 127 帧和正常退出。绘制像素来自合成场景探针，正常产品测试使用未激活的离屏窗口。

新版 Release 的原生 `plugin_abi_contract` 通过。暂存插件侧车被外部替换的用例已核对回滚、保留异常内容及恢复日志，以及移除异常测试文件后的恢复重试。

当前工作树也在新目录完成了全量 x64 Release 构建，从源码生成预编译效果资源。用该构建的导入库重建 DispPlayingFrame 后，普通离屏播放与真实 MME 0.37 x64 共存的正式入口测试均通过。同一构建中的 `plugin_abi_contract` 和 `legacy_observer_export_preflight` 也通过。

使用全量构建的核心、提供者和 MME 适配器再次运行 D3D9 重置探针。内置桥接与原版 MMHack 各跑仅 MME、加三个窗口观察插件两组，四组在重置前后的效果启停读回均为 `126087 → 169 → 126087` 个绿色像素，均正常退出。含插件的两组在重置后继续读到 `-9` 和 `42`，关闭时释放插件和提供者。

仅启用观察插件的隐藏 Release 基线通过。换用预编译资源的无 MME 对照有两次正常完成离屏播放及退出。另两次在沙箱外等待帧号控件时超时，最终记录到退出码 `0xFFFFFFFF`。两份记录均无脚本强制终止标记，也缺少清理前的进程状态或插件初始化日志，无法区分等待期间退出和收到清理关闭请求后退出。新版产品通过 MMDUtility 单独加载，以及三个窗口观察包同时加载的测试。与真实 MME 0.37 x64 同时加载时，ExamplePlugin 的勾选和 DispPlayingFrame 的负帧读回均正常，程序以退出码 0 结束。

带启动阶段日志的冷启动对照中，空插件与多插件各两次均正常退出。主窗控件就绪后，自动蒙皮校准还用时约 5.1–6.0 秒，随后才开始观察包加载。后续测试会等待插件就绪并记录测试清理前的进程状态。历史的 `0xFFFFFFFF` 退出原因仍未确认。

合成 ABI 3 插件在 `start` 和菜单回调内同步请求关闭时，旧兼容层会在回调返回前销毁窗口。兼容层现沿用 MMS 的关闭延迟机制。隐藏 Win32 探针通过两条路径，均在回调返回后回放一次关闭请求，再停止和卸载插件。同一版加载器也通过 MMDUtility、ExamplePlugin 和 DispPlayingFrame 的隐藏窗口回归，覆盖独立菜单、勾选开关、帧读回和退出清理。新版 Release 的正常产品入口同时加载三个插件和真实 MME 0.37 x64，勾选开关、负帧读回和正常退出均通过。

启用包标识日志后，用正常产品入口实测启动顺序为 ExamplePlugin、DispPlayingFrame、MMDUtility。关闭时按相反顺序调用 `stop` 和 `destroy3`，三个包均完成对象销毁。

使用同一版加载器的 D3D9 探针串行对照仅启用 MME 与 MME 加上述三个插件。相同合成场景在开启、关闭和恢复效果时，两组均读回 `286146 → 0 → 286146` 个绿色像素。两组都完成场景对象删除并以退出码 0 结束，三插件组还验证了帧号随播放推进及窗口关闭时卸载插件和提供者。

设备重置对照先按编辑器布局刷新视口，再调用实际的 `PostDeviceReset`。仅启用 MME 与加装三个观察插件两组均保留原 D3D9 设备对象，重置前后的视口均为 `(313,25)–(1393,633)`。两组在重置前后均读回 `126087 → 169 → 126087` 个绿色像素。三插件组的原有帧号控件在重置后仍能更新至 `-9` 和 `42`，随后正常卸载。这项证据覆盖原设备上的重置及上述插件的窗口观察行为。

上述重置对照已用与最新隔离 Release 相同的旧插件加载和 PE 检查对象文件补跑，结果一致。

MME 清单显式指定随原包提供的 `MMHack.dll` 后，使用同一探针再次测试，仅 MME 与加三个旧插件两组均通过效果启停、设备重置和退出。两组的绿色像素读回与内置桥接用例一致。独立核对加载的缓存 DLL，确认其字节等于原版 DLL 仅改写一处宿主导入名称后的结果，原始文件摘要一致。

使用发生过异常的同一二进制延长就绪等待后，离屏播放实测显示 `-18 → 125 → 126 → 42`，退出码为 0。将观测故意缩短为两秒时，探针在自动蒙皮校准期间超时，进程仍存活并在关闭请求后以 0 退出。短等待能造成就绪误判，历史退出码尚未复现。

另用同一历史二进制和样本复跑八秒就绪对照，帧号控件在主窗就绪后约 4.8 秒出现，离屏播放和退出通过。故意缩短至一秒时，旧脚本只等待四秒就强制终止仍存活的进程，退出码为 1。清理等待改为十五秒后，已排队的关闭请求完成，插件正常停止并卸载，进程以 0 退出。脚本分别记录就绪等待、清理前状态和发送关闭后的退出码。

另一次八秒对照在同一二进制上超时。Windows 进程时间显示，收到清理关闭请求约 4 秒后程序以 0 退出，日志显示插件在此期间启动并正常停止。随后串行对照中，明确选择 CPU 顶点模式时控件在主窗就绪后约 0.37 秒出现，自动模式约 10.73 秒。两次均通过离屏播放与退出。这组证据解释了八秒就绪检查可能超时，历史 `0xFFFFFFFF` 的退出来源仍未确定。

带阶段日志的同一隔离构建完成冷、热启动对照。冷启动的自动蒙皮阶段用时 19.114 秒，观察插件启动阶段用时 0.070 秒。热启动只复用了该冷启动生成的测试缓存，对应阶段用时 0.525 秒和 0.073 秒。两次均完成离屏播放并正常退出。另一次刻意缩短等待的冷启动在蒙皮校准内超时，测试脚本最终结束自有子进程，退出码为 1。

独立隐藏窗口的生命周期探针使用相同生产加载代码，验证同一 DLL 的第二个包被拒绝。关闭插件时窗口仍存活，两个插件菜单已移除，宿主自己的菜单仍在，样本和提供者 DLL 均已卸载。该探针没有创建设备，产品窗口及绘制结果分别以上述对照为准。

## 相关专题

- [旧 MME 插件包与兼容范围](../LEGACY_MME_PACKAGES.md)
- [MME 分配快照的安装目录隔离](../records/abi-mme-data-2026-10-23.md)
- [MME 相对效果与偏好持续性](../records/abi-mme-relative-and-settings-2026-10-30.md)
- [legacy MME 改名与子目录检测](../records/abi-legacy-mme-detection-2026-10-24.md)
- [普通骨骼整体重置与草稿取消](../records/abi-legacy-pose-reset-2026-10-23.md)

## 实现与验收依据

以下保留原总览中的实现、失败和限制记录；其中日期、版本和“当前”均属于原记录上下文，不能替代上方的当前推进范围。旧执行方式与任务指令不适用于本轮工作。

尚无从旧总览归入本页的记录。


### 2026-11-18：提供者版本查询

`MMDPlugin.dll` 补齐参考头第49行的 `getMMDPluginVersion` C 导出。原版 0.41 x64 发行包的查询值为 **40**，并非41或工厂ABI版本4：导出RVA `0x1E680` 的完整函数字节为 `B8 28 00 00 00 C3`。样本从 [AINakawari v0.6.0公开发行包](https://github.com/BeamManP/MMD-AINakawari/releases/tag/v0.6.0)中提取，DLL SHA256为 `28154f11e24191fff6d1c014f2a9c6f83e771b0b5bedf4c94d1ca3f5ea0801ea`；官方原发布页为 [MMDPlugin 0.41](https://bowlroll.net/file/121761)。REA成功识别样本，但原生后端不可用，结论来自现有MSVC dumpbin的静态导出和机器码，不是运行原版DLL的结果。

提供者实现无场景或宿主依赖。`legacy_observer_export_preflight`验证不同安装目录与更名宿主下查询和卸载；参考头编译的真实DLL静态初始化、start均直接导入调用，35项免JSON插件矩阵通过。更新Release提供者后的既有MME/AIN工程回归通过，含345键保存重开。证据归档：`build/legacy-memory-contract/provider-version-20261118/summary.json`。

这一项改为已验证，不提升其他字段状态：当前2114条声明中1492待核查、3未实现、2已验证、470部分实现、147仅布局核对。函数返回值不作为MMS完整兼容承诺；跨零移动、普通共同历史和剩余契约继续推进。

### 2026-11-18：通用 WinAPI Hook 的导入表层

原版 `RewriteFunction` 的静态证据已记录在 `reference-import-rewrite-contract.json`。原版遍历当前进程模块，逐模块查找普通导入表中首个匹配项，替换后返回最后一个非空原函数地址；模块名使用 `lstrcmpiA`，函数名精确比较，也接受序号导入。证据来自同一原版 DLL 的 MSVC 反汇编及导入表，未执行原版 DLL。

新增 `LegacyImportRewrite` 底层组件，已纳入 `mms_plugin_runtime`：先验证并保存各模块的原导入地址，再用比较交换发布，恢复时保留后来安装的 Hook。模块引用与恢复记录在失败时保留，临时不可读的 IAT 可恢复访问后重试。真实 EXE、两个 DLL 和含 NONAME 序号导出的依赖 DLL 验证了 77 项检查，以及并发调用期间的 1,000 次安装/恢复；证据为 `build/legacy-memory-contract/import-rewrite-20261118/summary.json`。

这是底层阶段，**公开 `RewriteFunction` 仍未接入**，对应两项契约仍标为未实现。保留模块映射不等于保留插件对象，也不能证明在途回调已经退出；继续完成任意签名调用的生命周期保护、进程模块枚举、调用者归属、参考头链式 reset 和真实插件验证后，才能启用通用 Hook。当前不支持没有模块归属的动态生成函数。Release 宿主与提供者及冻结的 AIN 补丁没有因此变为完整 Hook 发行包。

### 2026-11-18：Hook 注册表重入与异常回滚

提供者的 `IFuncBinderImpl::addPrev` 原先在注册表锁内执行插件虚函数；`deleteFunc`、清空和替换注册项也可能在锁内调用插件分配的弱控制块释放器。插件回调等待另一个访问注册表的线程时会死锁。新实现只在锁内发布、查找或移除记录，虚函数、强引用析构、弱控制块释放都在锁外完成。外部回调抛异常时，仅回滚仍属于本次发布的注册项；重入删除或更新，包括重新注册同一个 binder，都不会被外层操作覆盖。

`legacy_hook_binder_tests.cpp` 直接包含参考头并调用实际提供者，验证38项检查、2,000次独立并行注册链。相同跨线程重入用例使用先前SHA256为 `99d65f37bd35bcfcd8f2786d9c5444ed866921baa00f1bdbc7601e53daa35c21` 的提供者会在5秒观察期限内卡住，测试子进程随后被清理；新提供者正常完成。4项既有提供者/Effect回归、35项参考头插件场景矩阵及实际MME/AIN保存重开流程均通过。Release提供者更新为 `a802207d607c64f2244b628d77cd3a3156491e44813272bd5b7c595a551577ba`，冻结AIN补丁保持不变。归档：`build/legacy-memory-contract/hook-binder-20261118/summary.json`。

这三项注册/回调契约由待核查改为部分实现，未标为完整验证。测试没有证明同一外部binder对象的并发回调安全，也未验证实际WinAPI函数替换的所有者、任意签名调用、在途回调排空或插件卸载链；公开 `RewriteFunction` 仍返回空指针。当前清单为1489待核查、3未实现、2已验证、473部分实现、147仅布局核对，完整目标继续进行。

### 2026-11-18：进程模块快照与参考头 Hook 调用链

`LegacyImportRewrite::PrepareProcess` 已实现当前进程的 Toolhelp 模块快照、短期模块引用和有限次数的 `ERROR_BAD_LENGTH` 重试。准备阶段保护被检查的映像，最终批次只保留匹配的导入模块及原/替换函数所在模块，不再把无关插件一并留住。已恢复为原函数的槽位也接受重复请求，匹配参考头在显式 `reset` 后析构仍再次恢复原函数的行为。

新增隔离宿主 `legacy_winapi_hook_tests`：直接包含未修改的参考头，其 `WinAPIHooker` 经实际 Release 提供者的 `RewriteFunction` 导出，转入测试宿主的进程替换入口。250项检查通过，包含18次提供者导出请求、双Hook调用原函数、两种重置顺序、重复恢复、无关模块释放、快照后加载新模块不被旧请求自动Hook，以及并发加载/释放模块引用期间100次快照安装与恢复。本次运行工作线程完成15,238次加载引用获取及释放；这个数字不等于实际解除映射的次数。原77项导入表检查及38项binder检查也通过。

未修改的参考头在此隔离宿主中先重置下层Hook时，会把IAT恢复为原函数，并更新后续binder记录的原函数；上层替换不会继续通过IAT触发。先重置上层Hook则恢复下层替换。测试按这个实际行为验收，没有把两种顺序都假定成“剩余Hook继续执行”。

证据：`build/legacy-memory-contract/winapi-snapshot-20261118/summary.json`。**生产MMS入口仍未接入**，测试宿主不管理真实插件会话和任意签名在途调用，因此不作为通用Hook完成或安全卸载的证明；还需处理会话归属、对象/场景有效期、内部WinAPI被Hook时的重入，以及完整异常/卸载链。Release运行库静态库已重编，宿主EXE、提供者DLL和冻结AIN补丁保持上轮版本；本轮不提升对应两项未实现契约。

### 2026-11-18：引擎直接系统调用隔离与保护失败回滚

导入表引擎改为在第一次发布前解析并缓存13个直接使用的系统导出地址，覆盖页查询/保护、模块获取/释放、进程查询、模块快照、句柄关闭、错误码和模块名比较。引擎调用这些地址，不再通过正在被自己替换的IAT进入插件。普通调用者的IAT仍会进入Hook；这不绕过系统函数的inline detour，也不证明CRT等依赖内部的间接调用已隔离。

同一参考头隔离测试分别Hook这13个API，普通调用与原函数转发正确，安装、恢复及清理时的提前回调均为0。总计342项检查、57次实际提供者导出请求通过。用上一轮归档引擎重编同一测试，首个 `VirtualProtect` 用例得到10次回调，其中8次发生在安装/撤回期间，按预期失败；新测试并非只检查成功返回值。对照构建与输出保存在 `build/legacy-memory-contract/winapi-system-api-20261118/`。

导入表底层另以MinHook在独立测试进程中注入真实 `VirtualProtect` 失败，仅作用于指定IAT槽位：后续模块写保护失败会回滚前面模块；写入后一次保护恢复失败能回滚指针与页权限；持续失败保留待恢复记录，解除故障后可重试；保护失败时另一层Hook接管槽位不会被回滚覆盖。故障注入器禁用入口后保留其跳板和状态至测试进程退出，不把禁用当作线程排空证明。扩充后的100项检查与1,000次并发安装/恢复通过，既有38项binder与2,000次独立并行注册链也通过。

证据汇总：`build/legacy-memory-contract/winapi-system-api-20261118/summary.json`。本轮仍为隔离宿主和底层组件验证；生产 `RewriteFunction` 不启用。提供者查找宿主入口所用API、间接依赖重入、任意签名调用的会话/对象所有权及在途排空仍需继续解决。Release运行库静态库重编通过，宿主EXE、提供者DLL及冻结AIN补丁保持不变，完整适配目标继续进行。


### 2026-11-18：提供者入口重入修复与getter组合缺口

提供者在第一次Hook发布前一次解析宿主导出地址，后续 `getHWND`、插件查询、消息ID申请/保留及 `RewriteFunction` 转发不再通过自身被替换的 `GetProcAddress` / `GetModuleHandleW` IAT查询入口。只缓存地址与借用的自身模块句柄，不缓存宿主窗口、插件对象或消息结果；消息接口保留原调用者地址，初始化保留调用前的Win32错误码，缺少可选导出仍使用原有回退路径。

实际Release提供者经过未修改参考头隔离宿主370项检查、66次导出请求，新增3类API Hook内的SDK查询没有递归，安装/撤回没有提前回调。相同测试对旧A802提供者得到1次提前回调和4次SDK递归，按预期失败。6项提供者/Effect/binder测试通过，包含缺少导出、改名宿主和卸载回归。35项插件场景矩阵与实际MME/AIN工程通过：58对编译回调、236个Effect回调、4个设备回调、11个附件内存视图，344→345键写入、撤销、重做及保存重开均通过。Release提供者SHA256为 `12636da935e9ea9175a0a5c0ab6569c305c280a34f40db03bd8c2af0d35b6492`；宿主EXE、MMHack和冻结AIN v1.1补丁未改变。

另用实际 `LegacyMainDataBinding` 和 `LegacyImportRewrite` 检查组合，确认仍存在功能缺口：仅在参考DLL的 `GetModuleHandleW` 导入增加一层原函数转发，便改变shim看到的返回地址，使固定RVA getter失去原始调用者身份。优化与未优化参考DLL均触发头文件的指针读取错误提示并返回空，撤回后恢复正确根指针。探针仅截获该DLL的 `MessageBoxW` 记录诊断，不改动参考getter，也不把失败改写为通过。前两次诊断运行因原头文件模态对话框达到15秒超时，测试子进程已由启动脚本清理；加入对话框记录后两例正常退出1，证据完整保留。

证据：`build/legacy-memory-contract/provider-bridge-20261118/summary.json`，组合失败细节见同目录 `getter-hook-conflict.json`。生产 `RewriteFunction` 仍未接入。必须补齐getter与Hook组合协议、真实插件会话归属、任意签名在途调用和对象/场景寿命；冷初始化前已有外部Hook以及依赖内部间接调用也未证明兼容。完整适配目标继续进行，两项导出契约保持未实现。


### 2026-11-18：场景getter与模块查询Hook的组合修复

新增 `LegacyImportRoute`，让宿主场景适配入口留在物理IAT，通用替换引擎以比较交换更新其转发目标。准备和安装会核对路由身份、物理入口及退役状态；目标恢复后才允许撤除绑定，旧计划不能接入重新创建的绑定。

共享静态入口无法识别普通查询的优化尾调用，因此每个导入项使用独立、只读可执行的AMD64叶入口，传递该项上下文和原返回地址到类型明确的转发函数。叶入口不改动栈或非易失寄存器，也不伪造返回地址。准备批次持有生成代码和上下文；上下文弱引用场景绑定，已退役且仍由批次保留的入口回退到原生查询。Hook照常收到getter和普通查询，只有识别出的getter取得真实宿主基址时才转换为场景锚点；自定义模块结果与Win32错误码保留。插件转发及resolver调用均在场景注册锁外执行，转发中的重入退役延迟到恢复/重试。

`legacy_getter_hook` 直接使用参考头Hook及实际提供者，83项检查、12次提供者请求通过，覆盖优化/未优化DLL、两个独立根、普通尾调用、缓存入口、两层Hook与两种重置顺序、自定义返回、异线程门禁、resolver递归/跨绑定、异常、重入退役及失效计划。使用相同探针与上轮归档的两个参考DLL对照：旧源各出现一次指针错误并返回空，新源均返回正确根且无错误提示。既有100项导入表及1000次并发恢复、370项WinAPI Hook、38项binder及2000次独立链、原getter回归均通过。

Release运行库、宿主及场景分发测试宿主已重编/重链接。新场景分发宿主35项通过，实际MME/AIN工程58对编译回调、236个Effect回调、4个设备回调、11个附件内存检查与344→345键写入/撤销/重做/保存重开通过。宿主SHA256为 `6f416e65349225eebbf6c66c10c2e4df05b662c6d6bc94f692a88208d904cbf6`；提供者DLL、MMHack与冻结AIN补丁保持不变。

证据：`build/legacy-memory-contract/getter-hook-routing-20261118/summary.json`。此处只实现类型明确的模块查询入口，**不能替代通用任意签名调用门或插件对象在途排空**。正式 `RewriteFunction` 仍未接入；解绑仍要求调用者外部排空，不能保证所有者全部释放后的任意缓存入口仍有效。绑定前已有第三方Hook、延迟导入、强制CFG/CET策略配置与完整会话卸载尚待验证。两项导出契约继续保持未实现，完整适配目标未完成。


### 2026-11-18：Hook请求调用者与会话登记生命周期

提供者原有C++ `RewriteFunction` 导出现在将原调用地址传给 `MMSLegacyMmdRequestRewriteFunction`。新宿主入口优先；只有宿主缺少它才使用旧导出，新入口返回空时不会绕过归属检查回退。窗口、菜单及先前入口缓存行为保持原契约。

新增 `LegacyRewriteOwner`，依据登记的私有模块定位会话，而不依据替换地址判断归属（参考头reset/析构会传系统函数地址）。唯一模块可从工作线程取得登记租约；共享模块要求显式匹配的活动上下文，不能把另一个活动回调当作任意调用者的授权。共享模块还有存活会话时保留已退役身份，避免迟到的歧义线程被默认为剩余插件；所有登记都解除后清理该代记录。登记事务发布，异常不留下半条记录。

实际加载器Session已接入登记及退役等待。退役立即拒绝新请求，已有登记租约退出前保留会话；最后一项请求在锁外投递现有退役消息，宿主据此重试。Context销毁前必须取得Retire成功。这个计数只覆盖SDK登记请求，**不覆盖替换函数执行期间的插件对象或场景寿命**；生产入口仍返回空，未启用通用IAT替换。

新测试使用两个实际参考头DLL，检查构造、reset、析构及工作线程调用的原模块身份。32项通过，包含25次接受、11次拒绝、共享依赖上下文、退役后不错误归属、移动租约、旧代清理、一个阻塞登记请求及最后退出时的单次窗口唤醒。相同测试用上轮提供者在调用身份断言失败。既有370项WinAPI Hook、83项getter组合、38项binder和Effect/导出布局等8项CTest通过；35项场景检查使用重新链接的测试宿主。实际新Release宿主/提供者通过MME/AIN工程回归，包含58对编译回调、236个Effect回调、4个设备回调、11个附件内存检查，以及344→345键写入、撤销、重做与保存重开。

证据：`build/legacy-memory-contract/rewrite-owner-20261118/summary.json`。宿主SHA256为 `29010f98fdbca176486daae3f007ced03472fcd3457a5126c1d54c1469ed2f5c`，提供者为 `89f14c3289ba93e7dda9f77fbdc4bea018517be531846219a9b12fcdf6940d14`。MMHack和冻结AIN补丁不变。会话拥有的替换批次、任意签名执行门和完整卸载仍待接入；静态初始化/DllMain中的未登记请求、缺少身份的共享依赖工作线程，以及动态代码调用者仍是兼容缺口，不能把拒绝这些请求视为头文件已完整适配。两项RewriteFunction契约保持未实现，目标继续进行。

### 替换函数执行租约（2026-11-18）

`LegacyRewriteOwner::Target` 现在保存安装会话、替换函数代码所属会话及 DLL 引用。每次显式 `Enter` 同时计入两者的执行数量，相同会话只计一次；退役拒绝新执行，并等待请求和执行共同排空。工作线程、C++ 异常、回调内退役、旧会话地址复用和最后模块引用释放共38项检查通过。对照用例故意不调用 `Enter`，实际DLL函数尚在阻塞时两个会话均可退役，说明模块引用本身不能保护插件对象。

本阶段只验证显式租约，尚未把任意签名的真实函数入口、前驱/原函数和场景事务接入。生产 `RewriteFunction` 仍返回空，两项对应契约继续为未实现。重新链接后的35项场景用例及实际MME/AIN工程回归通过；完整头文件兼容目标未完成。见[执行租约证据](../../build/legacy-memory-contract/rewrite-execution-20261118/summary.json)。

执行清理另补充了 Win32 错误状态保护：实际DLL留下的错误码在宿主窗口已关闭时曾被退役通知失败覆盖，同一用例修复前得到1400、修复后保留1752099。原生错误码函数在Hook发布前缓存，执行/请求释放及目标DLL释放保留调用结果的错误状态；目前执行检查43项通过。这仍是显式租约的验证，不能替代通用调用入口。见[错误状态回归](../../build/legacy-memory-contract/rewrite-error-state-20261118/summary.json)。

### 配件网格副本基础（2026-11-18）

新增独立网格组件，按预算捕获顶点、索引、面属性、顶点声明与属性表；通过真实D3DX克隆保留内容并取消VB共享。COM封装把实现模块寿命绑定到网格和优化重映射缓冲的引用计数，覆盖宿主句柄释放后的插件AddRef和子网格引用。真实D3DX32/43共32组、1224项断言通过；加上ikParticle、M4LayerSPA和CheapLens2三个实际配件的两版本检查共1242项。

验证确认：嵌套只读锁并不提供互斥；可写属性锁会清空缓存属性表；按材质排序可能增加顶点数量。完整内容比对包含声明和属性表变化，不能只比顶点数据。组件目前尚未接入场景投影，`mesh`字段仍为空，状态保持未实现。稳定COM身份、资源变更与事务接线、撤销重做/保存重开、设备重置和实际绘制仍待实现或验证。见[网格组件范围](accessory-mesh-implementation.json)及[验证记录](../../build/legacy-memory-contract/accessory-mesh-copy-20261118/summary.json)。

### 进程内配件网格场景视图（2026-11-18）

显式绑定共享历史的 `LegacySceneSession` 现在向旧插件发布独立的附件网格。相同源网格的多处引用共用包装对象，同场景刷新和丢弃修改保留其 COM 身份；更换场景后，旧插件保留的网格引用仍属于旧场景副本。完整顶点、索引、属性、声明和属性表变化进入不可变编辑证据。伪造 `mesh` 指针作为字段修改处理，不跟随该地址。

刷新在发布前复核输入基线、可写副本和原生源；新增回归曾在修复前将捕获后篡改的副本发布为基线，修复后拒绝且不改变旧视图。恢复先准备全部替换，随后统一发布 CPU 和网格内容；直接网格锁未释放时拒绝存储替换。网格写回尚未实现，含网格变化的混合事务整笔返回 `MMS_E_UNSUPPORTED`，随后恢复副本，避免只提交镜头等普通字段。

真实 D3DX32/43 共32组1310项检查通过，加入 ikParticle、M4LayerSPA 和 CheapLens2 共1328项。参考头优化及未优化DLL通过真实会话 getter 验证读取、回调外门禁、混合修改整笔拒绝、恢复、相机提交/撤销和取消。重新链接的35项场景回归和当前Release实际MME/AIN工程回归通过，后者包含58对编译回调、236个Effect回调、4个设备回调、11个附件读取以及关键帧写入/撤销/重做/保存重开。

普通启动仍使用 `InitializeRuntime(app, false)`，尚未启用共享历史场景会话；外部CPU快照仍不发布COM指针。已经缓存的原生VB/IB在底层替换后指向旧缓冲，跨回调持锁、设备重置、MMHack/D3D9On12网格和实际绘制语义仍待补齐。网格受控写回、历史和保存重开也未完成，字段只提升为部分实现；实际工程回归不能替代这些缺口。完整头文件目标保持进行中。见[范围及限制](accessory-mesh-implementation.json)和[本轮证据](../../build/legacy-memory-contract/accessory-mesh-view-20261118/summary.json)。

### 冻结网格镜像重建（2026-11-18）

`RestoreLegacyAccessoryMesh` 从不可变CPU镜像、指定设备和创建工厂重建独立网格，不再需要存活的源网格或插件可写副本。该组件允许面数和顶点数变化，保留声明、索引宽度、面属性及属性表；恢复前验证存储长度、声明范围、索引/材质编号和属性表边界，恢复后再次比对完整内容。属性表在缓冲写入结束后设置，避免被可写属性锁失效。

两版D3DX共32组1706项检查通过；加上三个实际附件共1730项。故障注入验证失败工厂输出、空输出、错误尺寸、各缓冲锁、解锁及最终读回失败均清理临时对象。真实D3D9离屏回读验证原网格和重建网格像素相同，编辑颜色后改变像素，用旧镜像重建后恢复原像素。此绘制夹具最初使用预变换XYZRHW声明时在原生网格创建处失败，改为普通XYZ与显式单位矩阵后执行全部绘制验证；不把夹具构建失败称为产品缺陷。

本阶段仅完成恢复组件，未接入宿主网格提交/撤销命令，普通启动入口、渲染资源注册、缓存更新、工程持久化和设备重置仍待完成。属性表只验证数值边界，不代表分组/材质语义、有限值或所有着色路径已经验证。顶点/索引缓冲仍保留原生D3D接口，跨刷新旧引用问题也未解决。正式EXE、提供者、MMHack和冻结AIN补丁未改变，完整目标及mesh字段的部分实现状态保持不变。见[本轮证据](../../build/legacy-memory-contract/accessory-mesh-restore-20261118/summary.json)。

### 附件网格私有副本与设备重置（2026-11-19）

旧插件可持有附件网格私有副本及其原生 VB／IB。标准 D3D9 的可读静态默认池资源在副本中使用托管池。D3D9Ex 的副本继续使用默认池。D3DX9_32 和 43 的专项先复现源释放后由副本阻塞 `Reset`，修复后两个版本均通过普通 `Reset` 和 `ResetEx`，覆盖三个实际 `.x` 附件。宿主原网格释放、D3D9On12、动态和只写资源、网格写回和 PMM 持久化仍待验收。[实现](../../src/plugins/legacy_accessory_mesh.cpp) · [专项记录](../../build/legacy-mesh-reset-20261119/verification.json)

### 普通启动的场景读取（2026-11-19）

普通 Release 通过旧插件既有生命周期提供按需私有 CPU 视图。免清单 ABI3 参考头探针在窗口回调调用原 `getMMDMainData`，读到六个模型和骨骼及 CPU 索引指针。异线程 getter 返回空，回调中的私有修改在后续读取前恢复。真实 PMM 保存重开后，根保持稳定，模型指针指向新的视图。

无共同历史时，场景不可读仍允许普通插件接收通知。读取模式在再次调用 getter 时刷新，普通启动的事务写回、网格 COM 和只缓存裸指针的刷新保证仍待补齐。MME 回调及 AIN 关键帧写入、撤销重做和 PMM 保存重开在同一普通启动验证通过。实际第三方插件通过原始 getter 的行为和多实例隔离还需专项证据。见[验证记录](../../build/ordinary-scene-getter-20261119/summary.json)。

### 普通插件的长路径加载（2026-11-28）

修复前，旧 ABI3 插件的缓存 DLL 全路径为 254 个 UTF-16 单元时，系统加载器返回错误 206。修复前后使用同一个源 DLL，生成的缓存副本哈希也保持相同。宿主现在先按普通路径加载，遇到 206 后用同一个绝对路径的扩展长度形式重试。重试保留原 DLL 搜索标志，宿主继续核对映射模块的完整路径和内容哈希。分发版在 195、254 和 284 单元路径各冷启动一次并原地重开；6 个进程的实际模块映射、插件读数与正常退出均通过验证。[加载器](../../src/plugins/loader_win32.cpp) · [分发版与旧构建对照](../../build/vpath/release-comparison.json)

无界面加载测试核对了 286 单元的原生入口和 302 单元的依赖，验证同名同内容的外部预加载依赖会被拒绝，已从正确文件加载的依赖可复用。插件卸载后可以再次载入。旧 ABI3 的后备搜索和系统程序集绑定也通过了专项回归。[模块身份与卸载](../../build/abi-loader-path-20261128/verified-loader.log) · [原生插件发现、命令和卸载](../../build/abi-loader-path-20261128/native-discovery-host.log)

源安装目录和发现缓存也单独验证。原生插件使用长度为 362 和 371 单元的入口及相邻依赖，无清单、嵌入元数据、外部清单三种形式均可调用插件命令并卸载。旧 ABI3 插件使用长度为 391 和 384 单元的源入口及依赖，首次扫描识别两份文件，重开后从 366 单元路径的发现缓存命中这两项。[原生源路径](../../build/abi-loader-path-20261128/native-discovery-host.log) · [旧插件源路径与冷、热扫描](../../build/abi-loader-path-20261128/legacy-deep-discovery-host.log)

原版 EffekseerForMMD 0.25 在非输入桌面的普通 Release 进程中通过冷启动和重开。宿主从 285 单元缓存路径装载插件，两个进程均出现 Effekseer 菜单，各触发 121 次场景开始和 121 次模型材质绘制回调，随后销毁插件并正常退出。插件源 DLL 和 `efk.pmd` 的哈希保持不变。在这台机器的隔离桌面，系统 D3D9 未能为几何观察器创建辅助设备，返回 `0x8876086c`。宿主用同一系统运行库的 D3D9Ex 和原创建参数重试成功。本项验证覆盖加载、模型绘制回调和卸载，具体粒子素材的画面另行验收。[普通宿主验收](../../build/abi-loader-path-20261128/package/eff-ne28iatp/verification.json) · [隔离设备初始化](../../src/render/deformed_mesh_capture.cpp)

### 同一安装并发加载（2026-11-19）

两个普通 Release 进程从同一个冷缓存目录并发启动。真实 MME 和 DX12 补丁在两个进程均启用。免清单 ABI3 参考头探针读到空场景和六模型工程各自的数据，工程进程中的私有相机写入在后续读取前撤回，空场景进程退出后工程进程仍可读取，双方退出码均为 0。当前证据覆盖共享 DLL 缓存和私有读取，普通事务写回及第三方插件通过原 getter 的隔离仍需验证。见[双开记录](../../build/mme-instances-20261119/legacy-mme-instances-am3qgixx/summary.json)。

2026-11-20 的 Release 以相同真实 MME、DX12 补丁和六模型工程复测。较深安装目录中的两个进程都在写入各自的设置临时文件时得到 Win32 错误 3，完整路径为 261 和 262 个字符。同一组二进制在较短路径通过 5 项双开检查。[旧版路径失败](../../build/accessory-slot-import-history-20261120/verified-real-mme-instances/legacy-mme-instances-npnqjski/summary.json) · [旧版较短路径对照](../../build/mme-20261120/legacy-mme-instances-adq1l6av/summary.json)

托管 MME 的缓存发布、设置初始化和设置读写使用扩展 Unicode 路径。DLL 加载器在普通路径返回长度错误时，用扩展路径重试，并按同一磁盘路径校验模块来源。相同真实 DLL 在 INI 路径 261 字符的冷缓存中通过双开、DX12 桥接、场景隔离和正常退出。真实 MME 菜单将 `EMMAutoSave` 从开启改为关闭，第三个进程重开工程后读回关闭状态。Win32 效果路径测试通过 934 项，包含 ANSI 读和宽字符写。[启动实现](../../src/plugins/legacy_runtime.cpp) · [长路径验收](../../build/mme-long-path-20261120/verified-deep/legacy-mme-instances-ivw9wddb/summary.json)

将缓存 DLL 路径增加到 260–263 字符后，外部 MME 的 ANSI 路径缓冲区也达到上限，进程在加载 DLL 后报 CRT 参数错误。MME 查询模块路径的缓冲区不足时，宿主提供真实的原始包路径。由该路径推导的 INI 名仍映射到托管设置。最终 Release 在 INI 路径 270 字符时通过冷缓存双开、同一缓存来源、D3D9On12、设置修改和重启读回，三个进程均正常退出。冷启动出现一次发现缓存发布告警，两个进程均完成插件发现与装载。[CRT 失败对照](../../build/mme-long-path-20261120/verified-deep/legacy-mme-instances-w4wnsz22/summary.json) · [270 字符验收](../../build/mme-long-path-20261120/verified-deep/legacy-mme-instances-tam0d978/summary.json)

同一安装的旧插件发现缓存使用同一个文件锁协调读取和原子发布。两个进程仍分别扫描并校验当前 DLL 指纹。两项 Windows 定向测试通过，覆盖读取和发布方等待同一把锁。真实 MME 0.37 的普通路径和 270 字符设置路径均通过冷双开，四条发现缓存记录完整，各进程均未报告发现缓存告警。长路径下第三个进程重启读回设置并正常退出，最新附件历史 Release 复测通过。[缓存锁测试](../../build/mme-discovery-lock-20261120/cache-contention.log) · [普通路径](../../build/mme-20261120/legacy-mme-instances-c4v_xynl/summary.json) · [最新 Release 长路径](../../build/accessory-delete-20261121/verified-mme-deep/legacy-mme-instances-qlb0tesb/summary.json)

### 普通启动的灯光事务（2026-11-19）

旧插件在相机模式处理自身保留的主窗口菜单命令时，可以通过原始 `getMMDMainData` 修改灯光方向与环境色 RGB。宿主将变动分量和当前帧已有的灯光键一并写入共同历史。当前帧没有键、存在独立灯光曲线、回调未处理命令或混入其他字段时，私有改动整批丢弃。

普通 Release 使用真实 MME、`StageNoRay.pmm` 和免清单 ABI3 参考头探针，验证了方向 X、环境色 R 的提交、失败拒绝、撤销重做和 PMM 保存重开。重开后撤销没有跨场景回放。早期构建只改了实时灯光，重开时由原关键帧覆盖。修复后重新运行通过。见[验证记录](../../build/ordinary-light-history-20261119/ordinary-light-8c87arth/summary.json)。

后续补测在撤销前等待一帧真实绘制。回放检查工程灯光和本笔改动的关键帧分量，避免把视图旋转后的设备方向和附件渲染改动判为编辑冲突。

### 普通启动的骨骼姿态事务（2026-11-19）

模型模式下，旧插件可以在自身保留的主窗口菜单命令中通过原始 `getMMDMainData` 修改骨骼位移分量和四元数。宿主将实时姿态与当前帧已有关键帧的对应分量一起提交。撤销重做校验同一场景、帧、模型和对应分量。当前帧无键、存在独立骨骼曲线、命令未处理或含其他字段时，整笔改动丢弃。

真实 MME 和免清单 ABI3 探针在 `StageNoRay.pmm` 验证了位移 X 和非恒等旋转，覆盖提交、混合拒绝、撤销重做、保存重开与双开隔离。两次最终构建前的测试遇到 D3D9On12 阴影合成访问冲突；改用单采样颜色和深度缓冲区启动后，双开测试及阴影缩放回归通过。见[验收汇总](../../build/ordinary-bone-history-20261119/verification.json)。

### 普通启动直接编辑已有骨骼关键帧（2026-11-19）

模型模式下的自有菜单回调可以通过原始 `getMMDMainData` 改写 `bone_keyframe_pool` 中已有关键帧的位移、旋转和插值。宿主验证私有视图、原槽的链表归属与源值，并使用原生骨骼事务一并准备时间轴、曲线协调和当前姿态求值。非法链接、空槽改动和键表以外的混合改动会使本次事务整批拒绝。

使用 AINakawari 保存的 ToonGrass 回归工程，ABI3 探针在第 0 帧直接修改第 30 帧的键。旧宿主接收命令后保留原值。新版读回位移 X 2.75、四元数 Y 0.6 和插值控制点 96，当前帧姿态保持原值，撤销重做及 PMM 保存重开通过。DX9 的双实例验证通过，两个进程共享 MME 缓存。D3D9On12 单实例通过，后续运行仍在写入前遇到阴影合成访问冲突。已有关键帧之外的拓扑编辑仍待接通。见[验收汇总](../../build/ordinary-bone-key-history-20261119/verification.json)。

### 普通启动插入骨骼关键帧（2026-11-19）

旧插件可在模型模式的自有菜单回调中从键池空槽写入正帧节点，同时更新前后链接。宿主验证最终链的顺序、唯一归属和双向链接，以及已有节点的轨道和帧号。插件也可以把新槽的占用位设为 1，宿主按最终有效链重建 getter 的占用表。模型帧上限、空槽游标及全局帧上限由事务发布，新增键的缩放从原轨道采样。

DX9 和真实 MME 下，ABI3 探针在第 0 与第 30 帧之间插入第 15 帧，读回位移 X 2.25、四元数 Y 0.6、插值控制点 94 和已占用状态。播放头保持第 0 帧。错误的前驱链接和未处理的命令均整批丢弃，撤销移除节点，重做及保存重开恢复它。DX9 双开隔离和已有键修改回归通过。超出当前键池容量的插入仍待接通。见[验收汇总](../../build/ordinary-bone-key-insert-20261119/verification.json)。

### 普通启动移动与删除骨骼关键帧（2026-11-19）

模型模式的自有菜单命令现在接受同一骨骼轨道上的正帧重排与节点释放。宿主校验前后链接和最终槽位归属，按最终链生成占用位。释放的槽位清除选择与缩放数据，并重新进入分配游标。移动的槽位保留缩放，曲线协调按原槽关联新旧帧。发布与回放沿用共同历史。移动到更晚的帧会扩展已登记帧上限，向前移动与删除后的上限收缩仍待核对。

使用真实 MME 和 ToonGrass 工程，免清单 ABI3 探针在一次回调删除第 15 帧、将第 30 帧移到第 20 帧，并设置位移 X 4.75。错误前驱及未处理命令整批丢弃。最终构建通过 DX9 单开、同安装双开隔离和 D3D9On12 单开的撤销重做及另存重开。单元测试验证跨过同轨后继、释放槽位、撤销恢复选择及空槽游标。跨轨道迁移、负帧和独立改写选择或物理开关仍待实现。见[验收汇总](../../build/ordinary-bone-key-restructure-20261119/verification.json)。

### 普通启动直接编辑骨骼键选择和物理标记（2026-11-21）

免清单旧插件可通过原 `getMMDMainData` 在自有菜单回调中写入现存骨骼键的 `selected` 和 `physics_disabled`。源槽、原值及链归属由骨骼关键帧事务验证，两个字段只接受 0 或 1。纯选择编辑只回放明确写入的选中位，保留其他选择且不触发物理重置。物理标记编辑沿用骨骼轨道求值、共同历史及原 PMM V2 记录。

对照版收到相同命令后保留两个标记。普通启动以真实 MME 和参考头 ABI3 探针对第 30 帧已有键修改两个标记，播放头保持第 0 帧。DX9 与 D3D9On12 验证非法值或未处理回调的整笔拒绝、撤销重做与 PMM 另存重开，DX9 双开验证另一实例的值独立。历史定向测试验证纯选择不依赖模型物理模式、受影响槽原值检查及单独物理写回。[验收汇总](../../build/ordinary-key-flags-20261121/verification.json)

### 旧插件修改当前物理区间的骨骼关键帧

普通时间轴跳帧和旧插件事务共用刚体切换判定。模式 2 在命中关键帧时更新对应刚体。模式 3 进入从物理开启到停用的区间时，以当前物理备份建立插值起点。关键帧、受影响骨骼的姿态和刚体切换在同一次共同历史发布中生效。准备阶段核对刚体绑定及需要使用的物理备份，已有未登记姿态继续保留。旧 ABI 和原生公共表的布局保持原样。

普通启动加载带动态刚体的 PMX、原版 MME 0.37 和免清单 ABI3 探针。DX9 在第 30 帧验证模式 2，D3D9On12 在第 15 帧验证模式 3。从旧 getter 同时读回键的 `physics_disabled` 和骨骼实时 `kf_flag`，两条路径均通过撤销重做、失败整笔拒绝和 PMM 重开。定向测试通过实际刚体标志、备份姿态和求值检查，并核对了骨骼求值及物理烘焙。原生区间写入的非负路径见 [SDK 验收](remaining.md#旧插件动作键池与原生-abi-的需求映射)。负播放头下的有状态切换继续跟踪。[验收汇总](../../build/legacy-live-bone-physics-20261121/verification.json)

### 普通启动的相机姿态事务（2026-11-19）

在相机模式中，旧插件可以在处理自己保留的窗口命令时通过 `getMMDMainData` 提交相机位置、旋转、距离、整数视角及正交模式。宿主用共同历史登记当前帧。已有键仅改动涉及的字段，保留插值及选择。当前帧无键时按原生相机登记规则插入。混入其他字段、回调未处理、视角不能写入 PMM 相机键或正交投影距离为零时整批丢弃。

使用真实 MME 的 ToonGrass 工程和免清单 ABI3 参考头探针，验证 DX9 的第 0 帧更新和第 17 帧插入，以及 D3D9On12 的第 0 帧更新。提交、拒绝、撤销、重做和 PMM 保存重开均读取相机实时值和登记键。同一安装下的两个 DX9 进程共享 MME 缓存，另一进程的已登记相机键及投影设置在提交和重做后保留原值。零帧和正帧已有相机键的直接写回见下节。负帧键池以及混合灯光写入继续跟踪。[验收记录](../../build/ordinary-camera-history-20261119/verification.json)

### 普通启动直接编辑已有相机关键帧

旧插件可在处理自有菜单命令时，通过 `getMMDMainData` 修改 `camera_key_frame` 的零帧和正帧已有键。宿主核对私有镜像与原键池，使用 `PlanSignedCameraMotionRange` 原子提交位置、旋转、距离、投影、视角与插值。相机外亲的写回和运行验收见下文。非法链接、未登记槽写入、保留字节和跨分配写入会使整批拒绝。历史包装转发首次提交与回放两种入口，并在最终发布时继续核对插件是否存活。

用参考头编译的免清单 ABI3 探针与原版 MME 0.37 普通启动。对照构建接收菜单消息后保留原键值。新版在 DX9 和 D3D9On12 一次修改第 0 帧和第 15 帧，验证两处实时求值、插值、正交投影、非法链接／视角／空槽、未处理回调、撤销重做及两次 PMM 重开。同安装 DX9 双开期间，另一进程保留原键值。35 项既有实际旧插件分发回归通过。选择和键池结构写回见下文。旧式负帧键池仍在跟踪。 [发布包、前后对照和运行记录](../../build/legacy-camera-keys-20261123/verification.json)

### 普通启动直接编辑相机键选择

旧插件可在同一事务中写入已有相机关键帧的 `selected` 与位置等字段。选择值只接受 0 或 1，与轨道字段或链接一起校验。首次发布和回放只覆盖插件明确修改的选择位，保留其余槽位的实时选择。纯选择事务刷新时间轴和保存标记，可随 PMM 保存，不重新求值相机或请求物理重置。

免清单 ABI3 参考头探针与真实 MME 从第 −5 帧改变第 0、15 帧的选择。随后通过普通时间轴点击第 31 帧，撤销和重做均保留该帧选择。位置和选择混合事务通过原子拒绝、撤销重做、PMM 重开及 DX9 双开隔离。原生区间写入沿用既有 SDK 行为。 [运行记录和发布包](../../build/legacy-camera-marks-20261123/verification.json)

### 普通启动插入、移动与删除相机键

旧插件可在同一次自有菜单回调中改写 `CameraKeyFrameData` 的帧号与双向链接。宿主验证零帧根、槽位归属、帧序和全部可达性，在现有容量内采用插件指定的槽位。释放槽位清零，移动时保留原槽，并随该槽保留插件未修改的后续选择。选择和轨道数据通过同一共同历史事务发布。运行中的槽号在撤销重做时保留，PMM 重开依文件格式重新映射槽号。

参考头 ABI3 探针与真实 MME 验证在槽 7 插入第 9 帧、保留原槽把第 31 帧移到第 38 帧、删除第 15 帧、非法环路／孤立键／重复帧拒绝和未处理命令。实测保留随后在时间轴点击的选择，撤销重做恢复登记帧上限，保存重开恢复完整轨道。原生插件复测已有有符号相机区间接口。容量扩展与旧式负帧键池仍待独立验收。 [运行记录和发布包](../../build/legacy-camera-slots-20261123/verification.json)

### 普通启动编辑相机外亲

旧插件的自有菜单回调可写入 `MMDMainData::camera_watch_model` 和 `camera_watch_bone`。这两个索引和相机局部姿态共同登记到当前非负帧，绑定由原生相机轨道校验模型和骨骼身份。已有相机键的 `watch_model` 与 `watch_bone` 也走原生轨道事务。绑定变化后，普通宿主使用已有的模型及骨骼读回逻辑同步下拉列表。

参考头 ABI3 探针与原版 MME 在真实双骨 PMX 上验证第 15 帧插入含外亲的相机键、切换、解除、重新绑定、零帧已登记外亲写回和 PMM 重开。视口焦点从带平移的第二根骨骼切换至第一根，撤销重做同时更新模型及骨骼控件。缺失模型、越界骨骼与未处理命令均保留原轨道。负播放头登记见下节。跟随状态中的根字段写回仍待。 [构建与运行记录](../../build/legacy-camera-parent-20261123/verification.json)

### 普通启动的负帧相机登记

旧插件自有菜单回调可以在负播放头写入相机局部姿态、投影、视角和外亲。宿主通过有符号相机事务插入或修改当前键，保留现有键上未修改的通道和原生插值。撤销回到登记前的实时姿态，包括尚未登记的输入。编辑落在自由曲线区间或其端点时整批拒绝，以保留原有作者数据。相机跟随状态下的外亲写回和直接负帧键池结构编辑继续跟踪。

免清单 ABI3 探针与原版 MME 在真实双骨 PMX 工程中写入第 −5 帧，验证小数视角、实时外亲和无效对象的原子拒绝。测试从普通数值输入创建相机临时姿态，撤销恢复该姿态，重做恢复登记键。PMM 重开恢复新键并保留零帧及相邻自由曲线，保存记录核对了作者负载与新基表 CRC。已有第 −7 帧的原生插值另经实际加载、写回和 PMM 重开核对。 [发布包与验收记录](../../build/legacy-negative-camera-20261123/verification.json)
旧插件附件网格新增可读动态顶点与索引缓冲区回归。D3DX9_32 和 43 分别覆盖 16 与 32 位索引、FVF 与显式顶点声明、有无属性表；验证快照恢复、克隆独立性及编辑。严格 D3D9On12 运行合计通过 3458 项检查，动态资源组合在标准 D3D9 设备执行。只写源缓冲区、动态缓冲区跨 Reset 和普通宿主中的插件写回仍待验证。[测试输出](../../build/background-fatal-20261124/mesh-dynamic.log)
动态附件网格重置补测：对 D3DX9_32、43，标准 D3D9 在插件持有默认池动态副本和原生 VB／IB 时返回 `D3DERR_INVALIDCALL`。释放这些引用后，同一设备成功 Reset，并从原快照恢复网格内容。D3D9Ex 在保留这些引用时成功 ResetEx，已对比原生缓冲区字节。此项验证使用真实设备的专项夹具，普通宿主协调插件释放资源仍待验证。[3524 项检查输出](../../build/background-fatal-20261124/mesh-dynamic-reset.log)
设备重置的宿主入口补测：实际 D3D9 设备上分别保留动态 VB 和 IB，调用生产 `PostDeviceReset`。两者均被持有时返回失败，单独释放 VB 后重试仍失败，两次均未向宿主效果发送恢复回调。释放最后的 IB 后重试成功，效果收到一次恢复回调。此处使用外部 COM 引用和宿主效果探针，原版 MME 的通知与第三方资源退休仍需普通启动验证。[宿主测试](../../tests/device_reset_tests.cpp) · [运行结果](../../build/background-fatal-20261124/host-dynamic-reset.log)
普通 Release 通过 `--test-ui=isolated --dx9` 加载原版 MMEffect 和原生插件，向主窗发送视图命令 290。原生插件先释放渲染资源租约，宿主设备重置返回 S_OK，随后插件依次收到设备丢失和恢复事件并重新取得租约；主进程和启动器正常退出。本次未单独观测 MMEffect 两个导出回调的调用次数或插件私有网格引用。[运行报告](../../build/background-fatal-20261124/mme-native-reset-order/verification.json) · [宿主日志](../../build/background-fatal-20261124/mme-native-reset-order/close-trace.log)
MME-01 重置回调实测：内置 MMDFacade 在原版 MMEffect 的 `OnLostDevice` 返回、实际设备 Reset 和 `OnResetDevice` 返回后记录结果。视图命令 290 对应一对回调，设备和效果的返回值均为 S_OK，原生插件随后收到恢复事件。该诊断通过可选宿主入口接入，旧版宿主仍按原路径分派。MMEffect 内部私有网格的引用数尚无直接证据。[带断言的运行报告](../../build/background-fatal-20261124/verified-reset-callbacks/verification.json)
MME-01 变更分辨率：在普通宿主设置画面尺寸并导出 BMP，设备缓冲区由 1463×914 增至 1479×930，再恢复至 1463×914。免清单 ABI 4 插件的 Reset 和 PostReset 在两次转换均收到与宿主一致的尺寸，原版 MMEffect 的丢失和恢复回调均完成，导出文件尺寸与请求一致。[运行报告](../../build/export-reset-dimensions-20261124/verified/verification.json)
