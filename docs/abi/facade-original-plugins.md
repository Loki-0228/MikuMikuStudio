# MMDFacade 原版插件实测

Windows x64 Release 的兼容范围按插件、布局和功能分别判断。安装使用[独立布局目录](../MMDFACADE.md#可选插件安装)。原版 DLL、专用适配器和新原生插件分别验收。

| 作者发布物 | 当前宿主结果 | 可验证的功能边界 |
| --- | --- | --- |
| [MMEffect 0.37 x64](https://github.com/oigami/EffekseerForMMD/releases/tag/v0.21) | 内置桥修复后，实际加载并通过首帧 | 22 个查询导出名称和序号一致。配件绿色 FX 的启用、关闭、恢复分别得到 286,146、0、286,146 个绿色像素。撤销为 0，重做为 286,146，删除后正常退出 |
| [FirstPersonCamera v0.01](https://github.com/MikuMikuShaders/FirstPersonCamera/releases/tag/v0.01) | 9.26 布局下键盘、鼠标与历史通过 | 9.32 默认布局下键盘位移通过。鼠标写到输出宽度，整个姿态调整被拒绝，宿主宽度和历史不变 |
| [EffekseerForMMD v0.21 x64](https://github.com/oigami/EffekseerForMMD/releases/tag/v0.21) | ABI 2 启动、停止和销毁成功 | [Win32 模型输入](facade-model-streams.md)通过拖放、绘制、重置、重启、删除和跨进程重开。与原版 MME 共存通过。直接打开原始样本仍报格式错误 |
| [EffekseerForMMD v0.25 x64](https://bowlroll.net/file/121167) | 工作区原版副本通过 DX9 拖放、绘制、设备重置、插件重启和模型删除 | [SDK 模型输入](facade-model-streams.md)通过绝对及相对路径重开和 MME 共存。直接打开原始样本仍在绘制时失败。该版本未计入下载数 |
| [qCameraModeUndo 1.0.0.0](https://github.com/Soul-chan/MMDPluginDLL/releases/tag/1.0.0.0) | 已运行工厂，插件拒绝创建 | 原包提示要求 [MMD 9.31 x64](https://github.com/Soul-chan/MMDPluginDLL)，工厂返回空后模块卸载 |
| [mm_jd r5](https://github.com/hebiiro/mm_jd/releases/tag/r5) | 冷、暖启动及退出通过 | 没有 `destroy3`，停用后模块留到进程退出。未验证具体界面效果 |
| [MMDUtility v0.12.1 x64](https://github.com/PTOM76/MMDUtility/releases/tag/v0.12.1) | 核心与 qHideModel、qInterpolationCurvePalette 分别及同时启停通过 | 两个子插件没有 `destroy3`。核心先启动、最后销毁。未验证模型显示修改和插值编辑结果 |

## 证据和范围

实测使用作者发布物及独立安装目录，验证原件与加载副本分离。旧测试夹具采用的目录和配置不作为现行安装说明。测试中未安装上游 d3d9 代理、独立 `MMDPlugin.dll`、外部 `MMHack.dll` 或第三方清单。

- 产品验证使用 `MikuMikuStudio.exe --dx9`。基础组合为五份 DLL，附加 MMDUtility 后为八份。非输入桌面下实测冷启动和缓存重开，核对模块、原版 MME 缓存字节、工厂拒绝、启停顺序与正常退出。
- 独立功能验证使用链接当前宿主核心的 `scene_lifecycle_mme_tests`。非输入桌面走 D3D9Ex。测试在 UI 线程调用宿主实际注册的键鼠回调，未发送全局输入。首轮直接导入未装 MME，9.32 下的鼠标与两个粒子直接导入用例均保留进程退出码 7 和清理日志。后续分别验证了拖放与 MME 共存。直接打开仍单列为失败对照。
- [内置桥](../../src/legacy_mmhack/d3dx_hooks.cpp)在第一帧前同步处理宿主的压缩效果资源。旧路径直接向 D3DX 提交 `LFX1`，原版 MME 初始化失败。新路径只对主程序的 117、118 号压缩资源解压，并复用原有的技术表与设备登记。普通资源仍走原 D3DX 接口。本机按设备能力自动选择资源，未分别强制两个着色器版本，未验收可见窗口、独立外部 MMHack 或原生 DX12。
- 修复前后使用相同的功能测试 EXE 和 MMEffect DLL。旧桥退出码 8，日志包含 `default effect file could not be loaded`。新桥退出码 0，`MMDFacade.dll` 从 615,424 增至 617,472 字节，公开 MMS ABI 未变。5 项 Facade 和 MMHack 契约测试及 6 项清单工具测试通过。
- 使用 `refs/mmd_plugin.h` 和仓库状态表重新生成的[声明清单](mmd-plugin-coverage.json)与仓库版本逐项一致。共 2,114 项，其中待核查 1,475、部分实现 518、仅布局核对 119、已验证 2。两处文件回调登记声明已部分接入。该统计覆盖头文件中的各预处理分支，状态来自既有证据表，不能据此计算兼容率。

本机证据包括原包和构建摘要（本地证据 `build/modern/facade-original-01a26bf5/review.json`，未随本文发布）、旧桥对照（本地证据 `build/modern/facade-original-01a26bf5/baseline-matrix/real-bgr8fftx/report.json`，未随本文发布）、键盘修复前（本地证据 `build/modern/facade-original-01a26bf5/final-matrix/real-7nea2_4p/report.json`，未随本文发布）、键盘修复后完整矩阵（本地证据 `build/modern/camera-input-01a26bf5/mouse-real/real-2ib4j4k1/report.json`，未随本文发布）和桥接专项测试（本地证据 `build/modern/facade-original-01a26bf5/bridge-tests.log`，未随本文发布）。原包与实测日志保存在忽略的构建目录，不随发布包分发。

## 原始 MMD x64 布局与输入

布局对照覆盖本地 MMD 9.26 CHS、9.26 Bridge、9.32 三个主程序。版本值来自原始 EXE 的 RVA `0x132EA8`。三份程序在 RVA `0xC597` 把相机距离写成 −45，在 `0xC797` 初始化 60 FPS。9.26 两份程序的目标偏移相同。见原件摘要和字段引用（本地证据 `build/modern/camera-drag-01a26bf5/reference-camera.json`，未随本文发布）。

| 字段 | MMD 9.26 | MMD 9.32 |
| --- | --- | --- |
| 输出宽、高 | `0xA18F0`、`0xA18F4` | `0xA18F8`、`0xA18FC` |
| 相机距离、帧率 | `0xA18F8`、`0xA18FC` | `0xA1900`、`0xA1904` |
| 英语模式 | `0xA1B88` | `0xA1B90` |
| 重力噪声开关 | `0xA1D60` | `0xA1D68` |
| 自阴影参数、模式 | `0xA1DC4`、`0xA1DC8` | `0xA1DCC`、`0xA1DD0` |

### 选择宿主版本

宿主按插件所在目录为每个模块绑定独立[布局](../../src/plugins/legacy_mmd_layout.hpp)（9.26 或 9.32）。仅 `plugins/legacy926/` 有旧包时只启用 9.26；仅 `plugins/legacy932/` 或均无旧包时默认 9.32；两个目录均有旧包时同时启用双布局（`9.26 + 9.32`），两套投影视图、版本/EXE 哈希转发桩与工作线程快照按模块隔离，写回统一经由宿主权威场景与共同历史仲裁。选择来自[目录扫描](../../src/plugins/manifest.cpp#L345)，更换目录后重启。公开 MMS ABI 保持 1.0。

### 输入、取消和共同历史

- 原版插件在构造时缓存 `getMMDMainData()`。每次输入借用原根地址，更新相机模式和七个姿态值。W 按下与松开后 Z 分别为 4、8。重做与撤销沿用主窗命令 401 和 400。默认设置不记录调整。预读、快捷键、帧号框输入以及失焦后迟到的松键不提交。
- 9.26 下，测试用进程内的 `GetCursorPos` 替身提供起点，先调用实际注册的 `WH_MOUSE` 回调，再把客户区消息交给主窗口。前后两次移动的坐标增量为 (20, 10) 和 (30, 15)。预览偏航依次为 −0.04、−0.10，俯仰为 −0.02、−0.05，Z 从 0 变为 −30，距离从 −30 变为 0。光标显示计数从 0 降到 −1，松开后恢复 0。主窗实际取得并释放鼠标捕获。启用调整记录时整段拖动只生成一项，撤销与重做恢复两端姿态。默认设置生成零项。失焦后预览回滚，下一次拖动仍有效。两组输出宽度均为 1920，相机关键帧池身份和内容不变。未验证交互桌面的硬件输入。
- 9.32 下，原版样本把距离写到 `0xA18F8`，该地址属于输出宽度。主数据校验拒绝混写并恢复光标，日志记录 `-3 (committed=0)`。这一负向对照保留原版功能用例的退出码 7。单个安装不能同时满足这两种解释。
- 四项内存与历史测试（本地证据 `build/modern/camera-drag-01a26bf5/final-unit.log`，未随本文发布）覆盖原始字段、跨版本刷新拒绝、命令与输入使用同一距离、多观察者再次取数、过期帧、分配失败和混写回滚。发现测试（本地证据 `build/modern/camera-drag-01a26bf5/layout-discovery.log`，未随本文发布）覆盖冷启动和缓存命中时切换版本。场景分发（本地证据 `build/legacy-scene-dispatch-v3d649gs/summary.json`，未随本文发布）通过 8 项。ABI 3（本地证据 `build/mmdfacade-callbacks-7_byuyay/summary.json`，未随本文发布） 和 ABI 4（本地证据 `build/mmdfacade-callbacks-cbbl3d0g/summary.json`，未随本文发布） 各通过 45 项回调回归。见原版功能矩阵（本地证据 `build/modern/camera-drag-01a26bf5/final-real/real-_diue548/report.json`，未随本文发布）。

### 大容量场景的输入耗时

普通私有视图对根以外、容量至少 256 KiB 的大块申请 Windows 写入跟踪。仅在输入检查时跳过发布后没有写入的块。根字段、新写入的块及查询失败的块继续逐字节验证。重置跟踪仅发生在重新发布或丢弃私有修改之后。[Windows 写入跟踪接口](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-getwritewatch)

在预留 262,144 个相机键、仅有头键的合成场景中，每轮连续移动 100 次，计时包含旧场景会话的准备、写入、校验及预览。三轮均值的中位数从每次 4,614.71 微秒（本地证据 `build/modern/camera-drag-01a26bf5/baseline-input.log`，未随本文发布）降至34.032 微秒（本地证据 `build/modern/camera-drag-01a26bf5/final-input.log`，未随本文发布）。向有效键首字节或空闲尾部最后一字节写入均被拒绝。此结果仅覆盖 21 MiB 稀疏键池，未测硬件输入到显示的延迟。

### 播放对照与体积

使用默认 9.32 布局、同一原版相机、MMV、DXFX12 和 `sample(AllStar).pmm`。11 个模型，1,097 根骨骼，60 Hz 上限，CPU 掩码 `0xff0`，地面投影共享深度关闭。每轮取动画第 30 至 510 帧的左闭右开区间，按 QPC 统计相邻帧间隔并匹配 GPU 时间戳。第一组依次测修改前、修改后、修改后、修改前，第二组反转顺序。播放期间未输入键鼠。所有 Present 返回 `DXGI_STATUS_OCCLUDED`，无法据此推断可见窗口帧率。

| 构建 | 帧间隔数 | 中位数 ms | P95 ms | P99 ms | 超过 25 ms | GPU 均值 ms | 蒙皮均值 ms | 物理丢步 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 第一组修改前 | 1,918 | 16.657 | 19.443 | 20.900 | 1 | 4.3659 | 0.4730 | 0 |
| 第一组修改后 | 1,862 | 16.707 | 20.247 | 27.986 | 25 | 4.4799 | 0.4866 | 7 |
| 反向组修改前 | 1,918 | 16.617 | 19.100 | 20.725 | 1 | 3.6412 | 0.3152 | 0 |
| 反向组修改后 | 1,918 | 16.565 | 19.626 | 21.728 | 3 | 2.7445 | 0.3089 | 0 |
| 合计修改前 | 3,836 | 16.635 | 19.285 | 20.803 | 2 | 4.0036 | 0.3941 | 0 |
| 合计修改后 | 3,780 | 16.640 | 19.903 | 23.687 | 28 | 3.5994 | 0.3964 | 7 |

两组修改后的 P95 都较高。第一组修改后有两次长停顿分别达到 215.51 和 128.32 毫秒，其中从上一帧结束到本帧首次进入帧驱动分别占 196.69 和 107.52 毫秒，GPU 计时分别为 5.71 和 5.15 毫秒。该组共丢 7 个物理步。反向组没有超过 50 毫秒的帧或物理丢步，但 P95 仍从 19.10 升至 19.63 毫秒。两组 GPU 均值变化方向相反。尚无证据将长停顿单独归因于 Facade 或显存频率，保留播放回归风险。

Release 宿主从 14,895,104 增至 14,905,344 字节，包含其他宿主源文件的增量重编。两组 `MMDFacade.dll` 均为 617,472 字节，摘要相同。参见构建、校验和慢帧（本地证据 `build/modern/camera-drag-01a26bf5/review.json`，未随本文发布）与八轮明细（本地证据 `build/modern/camera-drag-01a26bf5/play-results8.json`，未随本文发布）。

### 键盘修复阶段的播放对照与体积

在非输入桌面用同一份 `sample(AllStar).pmm`、原版相机 DLL、MMV 和 DXFX12 做四轮播放，顺序为修改后、修改前、修改前、修改后。每轮使用 11 个模型、1,097 根骨骼、60 Hz 上限、CPU 掩码 `0xff0`，统计动画第 30 至 510 帧的左闭右开区间。关闭地面投影共享深度，按 QPC 计算相邻提交时间间隔，并逐帧匹配 GPU 时间戳。

| 构建 | 帧间隔数 | 中位数 ms | P95 ms | P99 ms | 超过 25 ms | GPU 均值 ms | 蒙皮均值 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 修改前 | 1,918 | 16.700 | 19.684 | 21.090 | 1 | 4.4669 | 0.4827 |
| 修改后 | 1,918 | 16.733 | 20.022 | 21.327 | 2 | 4.3656 | 0.4733 |

两组均无物理丢步。所有 Present 返回 `DXGI_STATUS_OCCLUDED`，此处不能推断可见显示帧率。帧间隔尾部略升，GPU 均值略降，样本不足以归因。播放期间未操作键盘。该表保留键盘阶段的数据。

两次 Release 快照中的 `MikuMikuStudio.exe` 从 14,891,008 增至 14,895,104 字节。增量构建还包含其他宿主源文件的变更，4,096 字节差值不能单独归因于键盘修复。`MMDFacade.dll` 保持 617,472 字节，摘要一致。见构建与专项汇总（本地证据 `build/modern/camera-input-01a26bf5/review.json`，未随本文发布）和每轮播放结果（本地证据 `build/modern/camera-input-01a26bf5/focus-results.json`，未随本文发布）。

## 复跑

原包操作结果见上表。[原包验证脚本](../../tests/plugins/run_original_legacy_plugins.py)的 9.26 夹具仍使用已失效的配置字段，不能作为当前目录选择的验收依据。复测时按 [Facade 安装规则](../MMDFACADE.md)准备两套独立目录，先核对宿主实际选择的布局，再比较相机键鼠、调整历史、Esc 取消、绘制和设备重置。目录选择本身见[自动发现测试](../../tests/plugins/legacy_auto_discovery_tests.cpp#L132)。

## ABI 3 单对象生命周期

使用同一份 `refs/mmd_plugin.h` 编译两份观察 DLL，仅改变是否提供 `destroy3`。原版 MMD 9.32 x64 与 MMDPlugin 0.41 使用空工程，MMS 使用独立非输入桌面。两边都收到 `version → create3 → start → Present`。

| 工厂 | 原版正常关闭时实测事件 | MMS 正常关闭时实测事件 |
| --- | --- | --- |
| 只有 create3 | 进程退出通知，没有析构或释放 | stop，进程退出通知，没有析构或释放 |
| 配对 destroy3 | 进程退出通知，destroy3，析构，释放 | stop，destroy3，析构，释放，卸载 |

原版两次正常关闭均未观察到 `stop`。MMS 支持进程内停用，保留参考头声明的停用通知和回调排空。没有释放入口时只保留一份实例。数组及其他 ABI 的销毁要求不变，转发或损坏的销毁导出不能视作省略。

多包共享同一插件 DLL 时，加载器先核对内容和原始完整路径，按原始依赖顺序启动、反序退役。作为独立入口的共享库自行拥有回调登记。MMDUtility 的核心在 `start` 才建立菜单，先启动使用该菜单的子插件曾导致访问冲突。两份子插件分别加载、三者一起冷暖启动以及八份 DLL 混合测试均通过。使用上述产品测试命令时加 `--utility <MMDUtility_v0.12.1_x64.zip> --cases product` 复测。混合测试将 9.31 版本拒绝保留为负例，核对其未进入启动且没有残留映射。

另测 [MMDPluginDLL 1.0.0.1](https://github.com/PTOM76/MMDPluginDLL/releases/tag/1.0.0.1) 中 qCameraModeUndo、qDispPlayingFrame、qSetCameraFollowBone。三者分别通过宿主预检，均显示 9.31 版本提示并由工厂拒绝。未更改宿主版本或插件代码。上述实测只覆盖加载、停用和退出。本地对照结果（本地证据 `build/modern/legacy-abi3-lifetime-01a270bd/review.json`，未随本文发布）及原包报告（本地证据 `build/modern/legacy-abi3-lifetime-01a270bd/product.json`，未随本文发布）。

## 按原始回调接口安装观察钩子

已对照 `refs/mmd_plugin.h` 的四层接口，复核 250 个虚函数声明，并用直接包含参考头的 DLL 测试同步和队列拖放。设备回调单独运行时不安装五类消息钩子。新宿主加载原版相机时，空闲分发平均每帧 6.59 微秒。八轮对照中，有无相机都曾出现前一帧蒙皮结束至绘制开始的长间隔。详见[回调生命周期、拖放与分段计时](facade-idle-dispatch.md)。

## 文件接口与绘制顺序

[文件回调实测](facade-file-dispatch.md)核对了原始 SDK 登记、一次拖放的查询顺序、读取与关闭、在途回收和绘制对象顺序。后续[模型流与工程重开测试](facade-model-streams.md)覆盖两个原包及 MME 共存，记录模型选择器的独立结果。

## 参考头的几何快照与工作线程副本

[原始 MMD 头文件](../../../refs/mmd_plugin.h)中 `MMDModelData::index_array` 是 `unsigned int[index_count]`。宿主[加载 PMD](../../src/model/pmd_load.cpp)时，每条 CPU 记录占 4 字节，有效索引在低 16 位。旧快照连续读取 16 位，误取了高半字，也漏掉后半段索引。[快照](../../src/plugins/legacy_scene_memory.cpp)现在按 4 字节步长展开并逐项校验，PMX 仍读取完整 32 位索引。没有修改公开结构、SDK 版本或插件识别规则。

[几何专项](../../tests/legacy_scene_geometry_tests.cpp)直接包含参考头。用非零高半字替换原先紧密排列的测试数组，旧实现会在合法模型上报索引越界。修正后核对三个输出、最后一项越界拒绝以及源模型释放后的数据。快照仅在整块复制时省去预先清零。逐字段投影的模型、根结构和稀疏关键帧保留零初始化。

本地几何基准（本地证据 `build/modern/facade-present-01a26bf5/micro/pair.json`，未随本文发布）使用 AllStar 的 11 个 PMD 槽、91,053 个顶点和 457,455 个索引，逐一比对源索引及顶点并检查副本指针隔离。对照双方都已修正步长。每次进程预热 8 轮后采 80 轮，按 ABBA 顺序重复两次，每版共 320 次，含析构。几何快照中位数从 3.990 降至 3.700 ms，`CloneDetached` 从 4.139 降至 3.523 ms。该基准不包含骨骼、材质、物理和界面，不能直接换算为播放帧率。

## 工程重开与输入边界

[原包双模型搬迁](facade-project-relocation.md)已通过单个实体模型定位、两个逻辑模型重开、删除其中一个和另存 PMM / EMM。两种原包均通过整模型、首材质和第二材质的实际绑定测试。[原版 9.32 对照](facade-project-relocation.md#原版-932-对照与嵌套绘制)定位并修复了回调提交的绘制误用当前模型 FX 的问题。[原版模型入口对照](facade-model-streams.md#原版-932-模型入口复核)已区分选择器、命令行、加载器和拖放。两版插件直接选择原始样本均会报读取错误。
