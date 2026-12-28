# 原始 MMD 模型流与工程重开

2026-12-14，Windows x64 Release。测试使用[原包清单及样本](facade-original-plugins.md)中的两个 EffekseerForMMD 版本和 MMEffect 0.37。v0.21 取自[作者发布包](https://github.com/oigami/EffekseerForMMD/releases/tag/v0.21)，v0.25 使用工作区已有的原版副本。两个版本分别装入独立目录，未同时加载。下列结果限于这两个文件版本、这套样本和测试入口。

## 本轮修复

| 入口 | 修复前的问题 | 现在的处理 |
| --- | --- | --- |
| 拖放后打开模型 | v0.21 将拖放路径转换成模型引用，CRT 找不到同名文件 | 已登记的 CRT 回调优先。没有此类登记、存在活动旧插件且常规只读打开报找不到文件时，尝试宿主自身的 Win32 文件入口 |
| 独立准备模型 | 磁盘上没有同名文件时，准备阶段直接返回 `NotFound` | 仅对文件或目录不存在的情况探测模型流。目录、权限错误和无效路径仍拒绝。原有 MME 在场时的准备限制不变 |
| 原路径含 `UserFile` | 两个原包都能为错误目录下的候选别名返回模板，导致模型记录错误路径 | 对不存在的绝对模型路径，先检查原始逻辑引用。保留普通物理文件原有的搜索顺序 |
| PMM V2 带标记的相对路径 | 只探测物理文件，未能打开有效的模型流 | 先按加载时冻结的项目目录解析。只有唯一、可确定缺失且符合容量限制的完整路径可请求流。保留对已失效目录、当前工作目录和多种解码结果的约束 |

### 对照原始接口

参考 `refs/mmd_plugin.h` 的 `IFuncBinderImpl` 和 `FuncBinderImpl`。v0.25 的实际登记包含 CRT 文件与 Shell 拖放入口。v0.21 从 `MMDPlugin.dll` 仅导入 `getHWND`，运行时未登记上述 SDK 入口。[v0.21 构建清单](https://github.com/oigami/EffekseerForMMD/blob/v0.21/EffekseerForMMD/EffekseerForMMD.vcxproj#L81-L84)、[生命周期](https://github.com/oigami/EffekseerForMMD/blob/v0.21/EffekseerForMMD/effekseer_dll.cpp#L600-L633)和[文件处理代码](https://github.com/oigami/EffekseerForMMD/blob/v0.21/EffekseerForMMD/hook_api.h#L68-L182)解释了这个区别。用实包单独测试了它通过 Shell 返回的逻辑路径、Win32 打开以及按 3、4、20 字节读取 PMD 标记、版本和模型名称。

- [模型输入](../../src/plugins/legacy_file_callbacks.cpp)在探测时只取得打开和关闭操作的执行权。正式读取继续保留整条流的回调。登记入口返回错误时不再尝试另一套接口。
- 原生流由同一 Win32 句柄读取和关闭。PMX 解析器仍需要有效的 CRT 文件位置和长度，因此为该流保留一个共享文件位置的描述符。普通物理文件继续使用既有读取和几何缓存。此次原包返回的是 PMD，未用原版客户端证实 Win32 虚拟 PMX。
- 原生拖放和读入可能重入窗口消息。[会话管理](../../src/plugins/legacy_mmd_plugin.cpp)在操作结束前保留插件。嵌套停止测试覆盖内层退出后仍在场、外层退出后只销毁一次。失败的读取或取消的关闭不会被当作完整输入。
- [工程定位](../../src/model/path_resolve.cpp)在 V1 预检和 V2 模型入口启用流探测。配件仍沿用原路径策略。产品代码不按插件名称、摘要、样本后缀或模板进行分派。未调整公开 MMS ABI 1.0。

## 实包验收

[测试驱动](../../tests/plugins/run_original_legacy_plugins.py)在非输入桌面启动链接当前宿主核心的 [D3D9Ex 专项程序](../../tests/mmdfacade_real_checks.inc)。通过真实主窗口的 `WM_DROPFILES` 送入原始样本。测试对话框由同一线程处理，不发送全局键鼠事件。工程测试沿用正式启动时的场景标识初始化，对比前统一编辑器语言与坐标标签贴图。

| 两版各自运行的场景 | v0.21 | v0.25 |
| --- | --- | --- |
| 异目录 `UserFile`，保留真实绝对路径 | 通过 | 通过 |
| 无 MME 时独立准备模型，不发布到场景 | 通过 | 通过 |
| 手动保存 PMM，在新进程重开 | 通过 | 通过 |
| 带 BOM 的相对模型路径，在新进程重开 | 通过 | 通过 |
| 与 MME 共存，保存 PMM 和 EMM，并在新进程重开 | 通过 | 通过 |
| 与 MME 共存，重开相对路径副本 | 通过 | 通过 |
| 直接交给加载器或通过“加载模型”对话框选择原始样本 | 格式错误，模型槽为空 | 插入模型后绘制报读取失败 |

8 组工程测试分别启动两个进程，核对源包文件、样本、模型引用、播放头第 20 帧、未修改状态和插件的实际卸载。绝对路径使用手动保存的原件。相对路径使用独立副本，只改唯一的 256 字节模型引用字段，保留原件及必要的 EMM 副本。未覆盖因长路径而触发的自动相对编码。较长非 ASCII 路径的探索用例已保存工程，但发出原版格式兼容提示且未得到有效的粒子画面，不能认定长路径可用。

每组均比较启用、重置后、停用和重启后的整幅 RGB 画面。重开后重新按相同时间步驱动第 0 至 20 帧，并设置相同的播放变形值。这验证了相同输入的重新绘制，未验证对粒子模拟中间态的序列化。4 组共存用例还检查了 EMM 中的模型引用和重开后文件摘要，未测试复杂自定义 FX 链。

模型选择器通过真实窗口命令 435 提交原始样本，结果与直接调用加载器一致。没有人为补后缀或把文件选择器改造成拖放。此表记录首轮结果。后续[原版选择器对照](#原版-932-模型入口复核)已定位并修正 v0.21 的导入阶段差异。

## 原版 9.32 模型入口复核

使用 `refs/MikuMikuDance_v932x64/MikuMikuDance.exe`，SHA-256 为 `07516fd3bf1e6b1339836b6773a156f61bdd6f848eeb621fdda012375df313a1`。每个入口和样本均使用独立安装副本，两个插件版本各运行四次。未安装 MME。原版在非输入桌面不能稳定创建设备，改为在当前图形桌面隐藏启动，使用按 `refs/mmd_plugin.h` 编译的测试组件在自身线程定位对话框并统计绘制。驱动只操作本次子进程的控件，未发全局输入。实体 PMD 使用同包模板的副本。原始文件和依赖放在测试安装根目录，未在磁盘创建逻辑别名。

| 原版入口 | 实体 PMD | 原始样本 v0.21 | 原始样本 v0.25 |
| --- | --- | --- | --- |
| 模型选择器，命令 435 | 两版均导入 1 个模型，定位后有绘制 | 加入 1 个模型，随后报读取失败 | 加入 1 个模型，随后报读取失败 |
| 命令行传一个文件 | 两版均导入 1 个模型，定位后有绘制 | 列表仍为空，未见导入提示 | 列表仍为空，未见导入提示 |

原版计数来自控件 436，去掉相机项。八次实测（本地证据 `build/modern/fixed-budget-01a26bf5/stock.json`，未随本文发布）保留 SDK 观察日志和原始错误文本。命令行的零模型结果只覆盖该文件、参数形式与观察期。MMS 专项中直接调用加载器绕开了启动参数解析，不能用它证明两个产品的命令行等价。

### 输入来源选择

v0.21 的[原始文件处理](https://github.com/oigami/EffekseerForMMD/blob/v0.21/EffekseerForMMD/hook_api.h#L68-L132)可以在已有磁盘路径上提供另一条模型流。此前文件存在时，普通 CRT 打开成功，模型解析器直接拒绝其内容。试过根据 Windows 导入函数地址判断有无原生流，实际客户端能提供模型流时地址对照仍报告相同，已移除该判断。

[模型解析器](../../src/model/pmd_load.cpp)先判别普通磁盘文件的三字节 PMD 或 PMX 标记。读到完整未知标记时，在更改工作目录前关闭原描述符，由[统一模型输入](../../src/plugins/legacy_file_callbacks.cpp)按同一路径尝试一次原生来源。原生读取仍由活跃旧插件会话保护。缺失路径继续走已有流程。短头、I/O 错误、已接受格式后的解析失败、已有 SDK 读取器及已进入的原生流不会换源。常规 PMD 和 PMX 保留几何缓存资格。没有为任何插件、文件后缀或安装目录增加分支，也不伪造拖放。

MMS 选择器与直接调用加载器共四项均先导入一个模型，随后由各自的原包报告读取错误，测试进程返回 7。选择器与原版在已观察阶段一致。四项均保留为功能失败，不计入可播放用例。拖放和 PMM 重开使用插件返回的模型引用，独立验收。最终选择器和拖放记录（本地证据 `build/modern/fixed-budget-01a26bf5/evidence/mms-fb-final/report.json`，未随本文发布）中，两个版本的普通拖放和独立准备均通过，两个选择器结果仍为失败。另用 0、1、2 字节的磁盘样本各打开一次，均只提示一次，模型槽为空。以项目指定解析器重新生成的 2,114 项声明清单与现有清单逐字节一致。此轮未提升 `RewriteFunction` 的声明覆盖状态。

## 最终构建与播放对照

最终构建的原包正向用例 13 项通过，8 组重开共计 32 对画面逐字节一致。20 个绘制进程中，启用、设备重置后和插件重启后相对停用状态均有 1,010 个像素发生变化。另行复验了 MME 配件效果与撤销重做、原版相机键盘操作及 9.26 布局的鼠标操作。原生输入与路径解析的两项 CTest、PMM 冻结目录专项、SDK 和原生输入的六项隔离桌面测试均通过。

在非输入桌面按旧版、新版、新版、旧版运行 DX12 AllStar 工程。11 个模型、1,097 根骨骼、60 Hz 限制、CPU 掩码 `0xff0`，取动画第 30 帧至第 510 帧之前的相邻提交记录。原版相机及 v0.25 均实际装载，场景中没有粒子模型。两边的 MMV、DXFX12、Facade 和资产摘要一致。共享投影深度关闭。全程使用实时播放，物理丢步为零。Present 均返回遮挡状态，以下时间只说明提交和 GPU 工作量，无法确认前台帧率。

| 快照 | 间隔数 | 中位数 ms | P95 ms | P99 ms | 最大 ms | 超过 25 ms | GPU 均值 ms | 蒙皮均值 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 旧 | 1,916 | 16.611 | 20.257 | 22.740 | 40.137 | 6 | 3.2799 | 0.3647 |
| 最终 | 1,918 | 16.674 | 19.274 | 21.539 | 26.214 | 1 | 2.5304 | 0.2925 |

时钟分布差异很大。按最近一次图形和显存频率的共同组合加权，每组有效权重为 499。平均间隔从 16.7085 变为 16.6714 ms，GPU 从 2.8287 增至 2.9427 ms，蒙皮从 0.3130 增至 0.3251 ms。两侧时钟采样相同且间隔不超过 200 ms 的子集权重为 308，GPU 从 2.7247 增至 2.8596 ms。其中显存频率为 6,001 MHz 的子集权重为 134，GPU 从 3.6895 增至 3.8908 ms，蒙皮从 0.3969 增至 0.4071 ms。再按相同播放秒分组，所有频率总权重只剩 49，蒙皮变化方向反转。时钟分组数据（本地证据 `build/modern/facade-roundtrip-01a26bf5/signoff/clock-sensitivity.json`，未随本文发布）

在加入嵌套停止保护和路径修正之前，另一次旧版与中间版本对照（本地证据 `build/modern/facade-roundtrip-01a26bf5/measurement.json`，未随本文发布）的同频 GPU 均值为 2.9823 和 2.9808 ms。它使用的是不同的候选构建，不合并统计。当前不能把慢帧减少归因于模型输入改动，也不能排除低频 GPU 回退。性能复测优先增加同一动画区间、图形频率及显存频率下的重复观察，分开记录蒙皮和后续绘制间隔。

Release 主程序从 14,938,112 增至 14,942,720 字节，增加 4,608 字节。两份 `MMDFacade.dll` 均为 617,472 字节，摘要相同。性能优先，保留普通模型的缓存和逻辑流的生命周期保护。

## 复测

从 `MMS-ABI` 目录运行。包目录与样本准备见[原包说明](facade-original-plugins.md)。`eff` 表示下载的 v0.21，`ef25` 表示本地 v0.25。

```powershell
$r = 'build/modern/facade-original-01a26bf5'
$probe = @(
    '-B', 'tests/plugins/run_original_legacy_plugins.py',
    '--packages', "$r/packages",
    '--host', 'build/modern/Release/MikuMikuStudio.exe',
    '--facade', 'build/modern/Release/MMDFacade.dll',
    '--functional', 'build/modern/tests/mme/Release/MikuMikuDance.exe',
    '--sample', "$r/sample",
    '--effekseer25', '../tests/EffekseerForMMD_v0.25_x64/plugin/EffekseerForMMD',
    '--out', "$env:TEMP/mms-model-streams", '--cases'
)
python.exe @probe eff-stream eff-userfile eff-prepare eff-project eff-relative eff-project-mme eff-relative-mme
python.exe @probe ef25-userfile ef25-prepare ef25-project ef25-relative ef25-project-mme ef25-relative-mme
ctest --test-dir build/modern -C Release -R '^(legacy_file_callbacks|path_resolve_regressions)$' --output-on-failure
& ./build/modern/tests/Release/pmm_input_host_tests.exe --relative-anchor-only
python.exe -B tests/plugins/run_legacy_scene_dispatch.py --build build/modern --private-desktop --mode file-native-stop --mode file-sdk --mode file-throw --mode file-stop --mode drop --mode normal
```

单独运行 `python.exe @probe eff-picker ef25-picker eff ef25` 复测已知失败。四个进程均返回 7，驱动返回非零。没有将失败转成通过。

针对 `refs/mmd_plugin.h` 重生成声明清单并通过 6 项工具测试。2,114 项中待核查 1,475 项，部分实现 518 项，仅布局核对 119 项，已验证 2 项。两个 `RewriteFunction` 声明维持部分实现。Win32 的成功不计作 SDK 登记覆盖。

后续[双模型搬迁验收](facade-project-relocation.md)已覆盖两个原包与原版 MME 的共存、单独删除和新目录另存。同一绑定对象重挂已按参考头核对，[启动文件参数](facade-file-dispatch.md#启动文件参数)已通过宿主和两版原包测试。

## PMM V1 模型预检与重开

V1 省略骨骼、表情和 IK 的轨道计数。旧版预检只映射磁盘文件，即使同一路径能由回调打开，也会在替换场景前弹出找不到模型的对话框。现在[预检](../../src/io/pmm_v1_preflight.inc)按工程打开时的目录定位，复用 V2 对唯一缺失候选和已确认搬迁目录的规则。预检完成后再次确认场景没有被回调替换。[正式加载](../../src/io/pmm_load_v1.cpp)直接使用已经选定的路径，正常成功时省去第二次定位。

- [模型结构读取](../../src/io/pmm_v1_model_shape.hpp)对实体文件使用只读映射，读完计数后释放视图，保留拒绝写入的描述符至正式加载完成。回调流只在本次操作持有客户端。
- PMD 按正式加载器的字段边界读取，从标记、版本、名称和注释的 3、4、20、256 字节直到最后一条声明的关节记录。只合并写入快照的操作，不持续读到任意尾部。PMX 使用 64 KiB 窗口，按描述符位置与长度限制输入，校验编码、索引宽度和 UTF-16 字节数。无可用长度或未读满声明长度的回调 PMX 在预检阶段失败。
- [文件回调](../../src/plugins/legacy_file_callbacks.cpp)逐层校验返回的字节数。双客户端测试先复现了内层超量导致外层被撤销的错误。修复后故障读者撤回，转发者仍能参与下一次打开。已有操作只关闭一次。对应 `refs/mmd_plugin.h` 第 835 至 936 行的前驱调用和撤销行为，同一绑定对象的重挂结果见下节。
- 正式加载在读取轨道前仍复核三项计数。人工另选的替代模型也要通过检查。预检不保证材质、纹理、物理或渲染资源能够创建。

### V1 逻辑模型流快照

V1 轨道按索引绑定。旧路径在预检和正式加载各读一次客户端提供的流。两次打开之间若两根骨骼互换位置，骨骼、IK 和表情数都不变，计数核对无法发现。现按[参考头](../../../refs/mmd_plugin.h)的前驱调用和撤销语义，在预检结束前关闭这次输入，保存已读取的模型字节。正式加载复用同一份内容，沿用原始逻辑路径，不再为这一步重新打开客户端。路径定位和文件存在性探测仍可能先行打开来源。没有根据插件标识、摘要、路径或样本名称选择分支。

[临时文件](../../src/model/model_input_snapshot.hpp)以独占方式创建，关闭最后一个句柄时删除。只有关闭原流且快照回卷成功后才交给模型块。取消、预检失败和未消费的槽位由作用域释放。快照保持严格短读检查，跳过实体几何缓存。PMD 在正式加载时用现有顺序读取器，PMX 继续用自己的读取器。临时目录不可写、空间不足或描述符不足时可能拒绝预检。预检阶段的临时容量取决于所有待加载逻辑模型的总字节数。未走回调的实体模型没有该成本。

用同一份 [mmd_plugin.h](../../../refs/mmd_plugin.h) 和状态表重新生成声明清单（本地证据 `build/modern/viewport-depth-01a26bf5/coverage.json`，未随本文发布），与[仓库清单](mmd-plugin-coverage.json)逐项一致。2,114 项中待核查 1,475、部分实现 518、仅布局核对 119、已验证 2。两处 `RewriteFunction` 仍属部分实现。原始头约束前驱调用和撤销，字段读取大小来自宿主加载器，快照属于宿主内部实现。公开 MMS ABI 保持 1.0。

[回调专项](../../tests/plugins/legacy_file_callbacks_tests.cpp)覆盖客户端撤销、同数量骨骼换序、PMD 字段和可选尾、PMX 声明长度超过实际内容、短读、关闭失败和描述符单次移交。原始配置编译测试（本地证据 `build/modern/viewport-depth-01a26bf5/original/original.log`，未随本文发布）与现代构建专项（本地证据 `build/modern/viewport-depth-01a26bf5/final-ctest.log`，未随本文发布）均通过。无有效槽位的临时模型在成功、提前返回及布局不匹配异常时由同一所有者清理。实体工程专项（本地证据 `build/modern/viewport-depth-01a26bf5/buffered-split-root-relocation.log`，未随本文发布）覆盖直接和缓冲读取。

PMD 回放微测（本地证据 `build/modern/viewport-depth-01a26bf5/replay/replay.log`，未随本文发布）按正式字段请求顺序对同一快照交替读取，预热 8 对后保留 32 对，每次比较完整字节。3,690 字节模板的 229 次读取中位数由 301.55 降至 20.60 微秒。1,057,664 字节实体样本作为回放输入，111,330 次读取由 132.96 降至 0.58 毫秒。计时包含读取器创建与关闭，排除预检捕获、插件执行、解析和资源创建。不能据此推算整份工程的加载加速比。

最终串行记录（本地证据 `build/modern/viewport-depth-01a26bf5/buffered.json`，未随本文发布）中，两个原包各自以 V1、V1 与 MME 共存、V2 相对路径与 MME 共存三种组合保存并在新进程重开。6 组通过，24 张启用、重置、停用和重启图像完全一致。单独再测一次 v0.21 V1 也通过。原包运行在 MMS 功能宿主。V1 由单模型工程转换，虚拟 PMX 仍只有合成输入覆盖。

并行首测（本地证据 `build/modern/viewport-depth-01a26bf5/buffered21/report.json`，未随本文发布）中，v0.21 独立 V1 有一组只在保存侧的四张图出现同一处 120 像素差异（本地证据 `build/modern/viewport-depth-01a26bf5/diff21.json`，未随本文发布），范围为 x=1346…1404、y=447…449。停用和启用效果的误差矩阵相同，重开侧与串行基线逐字节一致。保留失败记录，原因尚未确定，没有忽略像素或调整通过阈值。

### 同一对象重挂与新建绑定

按 [原始参考头](../../../refs/mmd_plugin.h) 第 884 至 936 行，`WinAPIHookerImpl::reset` 先移除登记并恢复入口，仍保留 `impl_`。同一对象再次 `hook` 时，赋值先构造新绑定，随后释放旧绑定。若旧绑定此时没有其他强引用，析构会再请求一次恢复。

[参考头测试宿主](../../tests/plugins/legacy_winapi_hook_tests.cpp)中，首次绑定后两个测试模块的调用结果都从 11 变为 111。同一对象重挂产生登记和恢复共两次请求，两个模块的调用结果都返回 11。销毁旧对象再新建后都为 111。[Facade 实际拖放](../../tests/plugins/legacy_scene_dispatch_tests.cpp)得到同样的顺序。两次路径读取最初都经过客户端，显式重置和同一对象重挂后均由宿主直接读取，销毁后新建可重新接管。每次释放拖放句柄一次，停止后没有残留回调。

保留参考头的恢复行为，没有添加按插件或路径选择的例外。这次覆盖单个包装对象独占旧绑定的情况，未验证旧绑定被其他强引用延寿时的析构顺序。证据见参考请求（本地证据 `build/modern/projected-clear-01a26bf5/binder-ctest.log`，未随本文发布）和宿主分发（本地证据 `build/modern/projected-clear-01a26bf5/dispatch.log`，未随本文发布）。该对照使用项目隔离的参考头宿主，未在原始 MMD 进程中执行。

### 原包对照与范围

[测试驱动](../../tests/plugins/run_original_legacy_plugins.py)将单模型 V2 实际保存结果转换为带相对模型引用的 V1 必需区段。两个样本各有 3 根骨骼、12 或 13 个表情、0 条 IK，没有稀疏键和配件。原包运行于 MMS 功能测试宿主。没有使用原始 MMD 写出这两个 V1 文件。

| 组合 | 原构建重开 | 当前构建重开 | 图像摘要一致 |
| --- | --- | --- | --- |
| V1，两版各自单独运行 | 2 组均退出 7 | 2/2 | 8/8 |
| V1，两版分别与 MME 共存 | 未测 | 2/2 | 8/8 |
| V2 相对路径，两版分别与 MME 共存 | 本轮未测 | 2/2 | 8/8 |

每组用新进程重开，核对模型路径、工程状态、第 20 帧和启用、重置、停用、重启四张图像。两版各自生成的 V1 输入在新旧构建中哈希一致。实体 PMM 宿主另测预检拒绝、V1/V2 直接及缓冲读取下的分目录搬迁与重复路径、相对路径锚点。PMX 逻辑流用合成回调验证，实包提供的是 PMD。读取专项另用 MMD_ORIGINAL_PROFILE=1（本地证据 `build/modern/v1-stream-01a26bf5/original/original.log`，未随本文发布） 单独编译并通过。见构建哈希与结果（本地证据 `build/modern/v1-stream-01a26bf5/review.json`，未随本文发布）。

### 实体文件预检开销

交错微测（本地证据 `build/modern/v1-stream-01a26bf5/bench/bench.cpp`，未随本文发布）从同一进程交替运行新旧读取器，每个文件预热 16 对再保留 128 对。计时包含打开、读取计数和释放，逐次核对三项计数。没有加载回调客户端。首个共用运行时分支的候选使两份 PMX 的配对中位数增加 144.1 和 783.6 微秒。改为编译期区分映射与回调，并合并权重和边缘缩放跳读后，最终复测（本地证据 `build/modern/v1-stream-01a26bf5/bench/checked-wire.log`，未随本文发布）中 KAITO PMD、White PMX、YYB PMX 的配对中位数分别变化 +0.6、−3.1、−147.6 微秒。两个 PMX 的 P95 仍有波动，不能据此推断整个工程的加载加速比。

复用上面的 `$probe` 配置运行 `python.exe @probe eff-v1 ef25-v1 eff-v1-mme ef25-v1-mme eff-relative-mme ef25-relative-mme`。

本地记录包括构建和结果摘要（本地证据 `build/modern/facade-roundtrip-01a26bf5/signoff/review.json`，未随本文发布）、v0.21（本地证据 `build/modern/facade-roundtrip-01a26bf5/signoff/evidence/check21/report.json`，未随本文发布）、v0.25（本地证据 `build/modern/facade-roundtrip-01a26bf5/signoff/evidence/check25/report.json`，未随本文发布）、直接打开失败（本地证据 `build/modern/facade-roundtrip-01a26bf5/signoff/evidence/negative/report.json`，未随本文发布）、嵌套停止和文件回调（本地证据 `build/modern/facade-roundtrip-01a26bf5/signoff/sdk/summary.json`，未随本文发布）及播放数据（本地证据 `build/modern/facade-roundtrip-01a26bf5/signoff/measurement.json`，未随本文发布）。
