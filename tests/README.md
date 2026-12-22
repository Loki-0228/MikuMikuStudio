# 测试保留与清理说明

`pmx21_tests` 是完整档的 PMX 2.1 导入、QDEF、Flip／冲量、关节、软体及材质像素回归；使用自有隐藏 D3D9 设备和生成夹具。启用 `MIKUMIKUSTUDIO_BUILD_EFFECT_TESTS` 后显式构建，运行同名 CTest。`--topology-only` 比较稀疏拓扑与原始 Bullet；现代档还检查 x64 碰撞缓存唯一性。`--model <PMX绝对路径>` 只读诊断真实模型的初始化与三步物理，物理固定使用 CPU，不改写用户文件或设置。GPU 软体计算设备与 `cloth_compute_tests` 已随 GPU 物理路径移除；软体、簇迭代与接触全部在 CPU 求解。参考实现、生命周期和验收边界见 [PMX 2.1 原生支持](../docs/development/pmx21.md)。

`workspace_layout_preview_tests` 验证 UI-08 宿主临时让位的 CPU 核心：只把显式授权的面板移到同根预留空槽，整批替换或拒绝，空计划／取消／失效后以当前宿主布局为准；覆盖固定面板、旧代次、其他所有者和相交的宿主操作。运行 `make -C linux check`，或在 Windows 构建该独立目标后运行 CTest `workspace_layout_preview`。不加载 DLL、不写设置、不移动真实窗口，也不代表 UI-08 产品前台验收。

`workspace_layout_win32_fixture` 是 UI-08 的独立可见 Win32 夹具。它复用上述宿主核心，通过 `SetWindowPos` 将一个原生子控件移到同一父窗口内的预留空槽。原 HWND 和父窗口不变，旧位置不再命中该控件。移出预留槽、松手、Esc、捕获被接管、取消模式、失活及输入源销毁都能恢复原位。卸载按键仅模拟宿主收到拥有者卸载通知，再销毁夹具的输入源窗口；没有加载 DLL、连接 MMS 产品工作区或写入偏好、历史、工程文件。

在已配置的 Windows 工程中启用 `MIKUMIKUSTUDIO_BUILD_UI_TESTS` 并显式构建 `workspace_layout_win32_fixture`。例如，先运行 `cmake --preset win7-x64 -DMIKUMIKUSTUDIO_BUILD_UI_TESTS=ON`，再运行 `cmake --build --preset win7-x64-release --target workspace_layout_win32_fixture`，产物在 `build/cmake/tests/Release/`。也可从仓库根目录用 x64 Native Tools 命令提示符独立编译，无需 Conan、DirectX 或工程素材：

```bat
cl /nologo /std:c++17 /EHsc /W4 /utf-8 /D_WIN32_WINNT=0x0601 /DWINVER=0x0601 tests\workspace_layout_win32_fixture.cpp src\plugins\workspace_layout_preview.cpp /Feworkspace_layout_win32_fixture.exe user32.lib gdi32.lib
```

- **消息回归：** 在独立交互桌面的前台运行 `workspace_layout_win32_fixture.exe --self-test`。退出码为 0 时，窗口坐标、槽位命中、同一 HWND、捕获持有与转移、各撤回路径、旧消息无效和重复拖动均通过。鼠标和 Esc 由消息注入，捕获转移与窗口激活使用实际 Win32 API；不纳入默认 CTest，也不替代物理前台输入。
- **手动前台：** 无参数启动，按住 `Drag grip` 拖到 `Reserved spare slot`，检查控件移位且旧槽为空；拖出预留槽后返回原位，再拖入并松手，确认仍回原位。分别重新拖入，保持按住鼠标时按 Esc、按 C 让另一个 HWND 接管捕获、切换到其他应用、按 U 模拟卸载，每次应恢复且后续拖动不粘住。U 后返回夹具并按 R 重挂，确认新拖动正常。此流程只验收夹具；真实 MMS 面板、产品 DLL 生命周期与多屏 DPI 仍需单独验收。

`bone_inheritance_index_tests` 是长期保留的无窗口 CPU 回归，覆盖 A/B/E 继承索引边界和自身姿态保留，注册为 CTest `bone_inheritance_index`。`stage_inheritance_load_tests <工程.pmm> [轮数]` 是需要实际素材的隐藏窗口手动回归，启用 `MIKUMIKUSTUDIO_BUILD_UI_TESTS` 后显式构建，不注册到默认 CTest。工程必须含有非法继承源；先备份输入，在独立测试目录串行运行。它只载入、求值和退出，不保存工程；不能替代真实 MME 和视觉验收。只有继承功能或对应载入路径被移除时才评估删除这两个测试。记录见 [Stage 继承索引修复](../docs/records/stage-inheritance-index-2026-11-14.md)。

`stage_inheritance_runner.py --self-test` 验证原版兼容导入信息提示的精确匹配及拒绝规则。实际运行要求显式指定现有测试 EXE、隔离工程目录、新输出目录及二者预期 SHA-256；仅处理自身私有桌面上的指定中文信息通知，不处理导入拒绝或未知警告。当前 LOVE 的现有 Stage 宿主在真实私有桌面启动时出现 `0xC0000142`，因此该驱动尚未完成真实 Stage 物理回归；不要把匹配自测当成集成通过。仅保留为诊断与测试侧脚本，待进程内宿主处理取代后再评估删除。

`legacy_mmd_menu_commands` 验证旧版 MMDPlugin 菜单编号的分配上限、已有菜单项跳过、消息归属、退役编号不复用，以及清理时保留其他菜单项；同一 CPU 测试也由 Linux 的 `make -C linux check` 运行。它不加载 DLL、不运行 Win32 钩子。`abi_release_package_layout` 在有 Python 及 PowerShell 7 时注册，使用临时构建与发布目录验证兼容 DLL 的位置、哈希、无关文件隔离，以及缺失 DLL 时不会替换现有发布目录。它不代替 Windows x64 实际安装与观察者 DLL 验证。

`transparent_policy_tests` 在 `MIKUMIKUSTUDIO_BUILD_EFFECT_TESTS=ON` 时提供，显式构建该 `EXCLUDE_FROM_ALL` 目标后可运行 CTest `transparent_policy_regressions`。它是无窗口、无 GPU 的独立 CPU 专项，覆盖显式排序范围、桶、外侧面、来源字段和分配失败发布。旧 `transparent_geometry_tests` 继续保留原入口全集。两者不能替代真实渲染与工程保存验收；布局成本、四个反例和数值限制见[CPU 策略记录](../docs/records/abi-transparent-policy-2026-10-23.md)。

`menu_initial_paint_tests` 和 `menu_initial_paint_integration_tests` 是 `EXCLUDE_FROM_ALL` 的 UI 专项目标，不注册到默认 CTest。显式构建后复制到独立安装目录，继承 Default 桌面串行运行，无参数。核心测试使用真实子类、菜单句柄、计时器及分配失败；接入测试调用实际主窗口 WM_CREATE 和效果编辑器安装函数，只替换重型 UI 初始化。弹出窗口元数据和绘制通过私有接口模拟，不代表真实菜单像素验收。范围、三个反例和平台限制见[菜单验收记录](../docs/records/abi-menu-initial-paint-2026-10-23.md)。

`transform_edit_prefix_tests` 为 `EXCLUDE_FROM_ALL` 的 UI 专项目标，显式构建后在 Default 桌面的独立测试目录运行，不纳入默认 CTest。它使用生产控件工厂和子类，比较 17 个长变换输入框与原生 EDIT 的聚焦行为，检查非聚焦前缀、非目标、原始配置和回调重入。字体及宽度变化仅模拟三档布局，不等于真实多屏 DPI。真实提交由 `native_edit_history_tests --pose-numeric-only` 等相邻回归覆盖。失败记录及运行范围见[长数值验收](../docs/records/abi-transform-prefix-2026-10-23.md)。

`ui_refresh_subscription_store` 验证订阅注册失败、配额及来源邮箱；`ui_refresh_subscription_runtime` 验证原队列、SDK 和真实 DLL 的自动刷新、准确快照、只读限制及停止清理。实际预算回归通过自有窗口消息检查容量释放后的自动恢复，保留失败回调不空转断言。`ui_auto_refresh_sdk_example` 通过真实宿主命令运行原创示例。范围、测量及失败准备记录见[订阅记录](../docs/records/abi-refresh-subscription-2026-10-22.md)。

`ui_scoped_refresh_subscription_runtime` 或 `plugin_abi_tests --scoped-subscription-only <scoped_subscription_probe.dll>` 验证同一服务 1.1。队列夹具通过实际 64 票据预算延后已接受集合，再发布同源及异源版本；真实 DLL 在原 toolbar 与属性根注册控件，覆盖无 binding 的 GROUP、空图、增删边、后台发布、同版本缓存、阶段顺序、只读限制、租约和停止。实际树复制分配失败后，恢复必须自行唤醒订阅，不借其他布局或操作。首次订阅唤醒失败也有专项；本组不代表所有内部接受后唤醒失败、分配失败或真实输入组合均已验收。见[范围订阅记录](../docs/records/abi-scoped-subscription-2026-10-22.md)。

核对日期：2026-09-20。所有测试源文件均在首行用 `MAINTENANCE:` 标记。测试源码不进入发布目录，目标使用 `EXCLUDE_FROM_ALL`；编译后的测试程序位于 `build/tests/`。不要因为测试不随正式程序发布就删除源码。

## 校准缓存安装隔离

启用 `MIKUMIKUSTUDIO_BUILD_UI_TESTS` 并显式构建 `skinning_calibration_storage_tests`，然后运行 CTest `skinning_calibration_storage`。包装脚本自动创建独立安装、固定 LF 标记和隔离环境，保留输出，不复用已有 data。也可在同样的标记安装中执行 `--storage <尚不存在的绝对输出目录>`；不要直接在用户产品目录运行。

专项调用真实启动缓存选择和 CPU 蒙皮，受控 COM 设备拒绝首个校准缓冲申请，覆盖本地缺失、损坏、占位、有效命中和旧缓存不迁移。没有 GPU 枚举或硬件测速；不覆盖完整测量结果写盘失败、驱动重映射或 Win7／AMD 真机。它不替代 `hardware-manual` 的 `skinning_backend_tests`。运行范围及两次集成失败见[校准缓存记录](../docs/records/abi-calibration-data-2026-10-23.md)。

## 物理骨骼读数回归

`original_profile_ui_tests --bone-axis-reset-only` 检查 `mmd932` 主窗口和分离窗口 537–542 的原版回退行为。启用 `MIKUMIKUSTUDIO_BUILD_UI_TESTS` 后显式构建 `original_profile_ui_tests`，在有 D3DX9 的隔离 Windows Default 桌面运行 `tests/original-ui/Release/original_profile_ui_tests.exe --bone-axis-reset-only`（路径相对于构建目录）。专项只使用自有隐藏窗口和实际 EDIT 焦点，验证场景修改标记、重置后失焦不回填旧值、重复重置的原版行为，以及未选骨骼和相机分支不标记场景。完整档共同历史另运行 `native_edit_history_tests --pose-axis-only`。

`native_edit_history_tests --pose-command-only` 运行完整 `NativePoseCommandChecks`，包括绑定 495 整体重置、497／498 粘贴、镜像粘贴和失败回滚。该入口检查 Default 桌面，只操作自有隐藏控件。495 增加九框真实草稿、失焦、两历史模式、无变化保留 redo、上下文重入及独立禁用控件哨兵；普通启动未绑定入口不在其通过范围。旧目标和旧草稿反例见[整体重置记录](../docs/records/abi-pose-reset-2026-10-23.md)。

`native_edit_history_tests --legacy-pose-reset-only` 单独验证增强版未绑定 495、原 30 槽撤销环、九框真实失焦及普通 `plugins::Initialize`。运行前须将测试程序复制到独立安装目录，放置 `legacy-pose-reset-test-installation.txt`，内容须精确为 `MMS legacy pose reset test installation v1` 加 LF 换行；该目录的 `PLUGINS` 必须不存在或为空。入口继承 Default 桌面，只操作自有隐藏窗口，运行数据写入该安装的 `data`。真实数值提交使用 CPU/GDI 面板夹具，保留完整刷新路径。首次缩放状态的分配失败扫描上限为 512，覆盖 MSVC 空 map 的哨兵分配。结果、失败原因及旧实现反例见[普通重置记录](../docs/records/abi-legacy-pose-reset-2026-10-23.md)，不以此代替完整应用或真机验收。

旋转草稿专项接入 `--pose-axis-only` 和 `--rotation-reset-only`，使用真实 EDIT、焦点转移和非单位未应用缩放，检查重置取消草稿及派生角同步。包含无变化保留 redo、失败保留草稿、拒绝文本写入和同步上下文切换；仅操作自有隐藏窗口，必须继承 Default 桌面。原计算精度检查保留，新增 helper 的预期值来自旧公式独立副本。当前绑定运行及未绑定边界见[旋转草稿记录](../docs/records/abi-rotation-drafts-2026-10-23.md)，不得用默认历史全集代替这两个入口。

物理显式接管用例接入 `--pose-axis-only`、`--pose-command-only` 和 `--legacy-pose-reset-only`，覆盖零作者值下 dirty=0 到 1、混合选择、旧撤销环、共同历史、真实焦点及失败回滚。旋转对照现使用冻结的独立旧公式，不调用已迁移的普通路由。范围、旧实现反例和平台限制见[接管记录](../docs/records/abi-physics-takeover-2026-10-23.md)。

`--unbound-rotation-only` 验证普通主／分离旋转与菜单 302。独立安装目录中必须有 `unbound-rotation-test-installation.txt`，精确内容为 `MMS unbound rotation test installation v1` 加 LF 换行，且 `PLUGINS` 不存在或为空。入口要求 Default 桌面，覆盖原撤销环、未选显示骨、实际失焦、分配失败和独立上下文重入；数学失败检查仅修改自有测试进程的一处命名 IAT 槽并恢复。详见[普通旋转验收](../docs/records/abi-unbound-rotation-2026-10-23.md)。不要以默认历史全集替代此入口。

`native_edit_history_tests --pose-axis-only` 包含主／分离面板的实际位置与旋转读数、物理备份和作者姿态切换、两种历史模式的重置草稿、失焦及撤销重做。新增用例在非单位缩放尚未应用时验证真实刷新保护条件，确保后续刷新不能掩盖文本回填错误。该入口要求继承 Default 桌面，仅操作自有隐藏窗口；不要用默认历史全集代替专项。相邻数值编辑使用 `--pose-numeric-only`。实际失败反例及平台范围见[物理读数记录](../docs/records/abi-pose-physics-readout-2026-10-23.md)。

## 曲线、备份及崩溃日志回归

`native_edit_history_tests --signed-paste-command-only` 运行完整档实际 420／421 命令专项。跨零用例在全局与模型模式、两种共同历史记录模式中验证：当同一批复制的目标同时落在负帧和 0 或 1 帧时，当前实现拒绝整批，保留零帧、姿态、选区、剪贴板、播放头及已有重做。另用 `--signed-paste-frame-only` 检查共享偏移与曲线坐标，不执行窗口命令。跨零用例是现有限制的安全回归，不代表支持跨零粘贴。验证及实现边界见 [HIS-01 跨零粘贴记录](../docs/records/abi-signed-paste-cross-zero-2026-11-13.md)。

`--subdivision-geometry-safe` 与 `--subdivision-writer-copy-safe` 分别验证同会话尺寸变化和晚期写入复制。两项均使用自身窗口，先验证正常写入，再验证失败保留 redo，并检查正文开始后的尺寸变化不会重复写入；也已纳入默认全集。两配置各通过 36,281 项全集，范围和失败记录见[插帧几何记录](../docs/records/abi-curve-insertion-geometry-2026-10-22.md)。

`animation_curve_editor_tests` 全量测试包含插值和切线按钮立即生效、多选一次撤销、重复操作保留重做、手柄模式和一次性预设。可用 `--curve-modes` 单独运行按钮回归，用 `--curve-ui-compat` 运行手柄、布局、提示及键盘导航。`animation_curve_host_tests` 验证原生相机精确键值、单帧保持和阶跃，以及 PMM 往返。

`autosave_tests <独立输出目录>` 需要位于全新的独立 EXE 目录，避免误用已有 `backups`。它覆盖实际 PMM 备份、轮换、未登记姿态恢复和故障路径。追加 `--full-zh`、`--full-en`、`--full-ja`、`--full-rotate` 或 `--full-crash` 检查容量告警；每种模式在同一测试目录启动两次，核对重启后再次提示、进程内仅一次、两种备份目录、分配失败和弹窗创建失败后重试。测试窗口须隐藏或放在专用桌面。

`autosave_tests <独立输出目录> --partial-rotation` 检查同步和后台轮换按修改时间优先、同时间按文件名排序，以及旧备份被其他句柄占用时保留现有内容和后续重试。

`autosave_tests <独立输出目录> --pending-save-rotation` 检查同步和后台轮换保留有待恢复保存记录或仍被工程保存锁占用的备份。显式恢复前检查 PMM、旁车、暂存和日志不变；解除占用后，正常轮换并重开新备份。适用于完整与原始兼容配置。

Linux 的 `make -C linux check` 包含 `autosave_rotation_tests`。它使用生产轮换计划检查修改时间快照、同时间文件名排序、备份消失或读取权限故障时不覆盖，以及容量边界；也验证待恢复日志、目录及悬空链接均禁止删除备份。不运行 Windows 保存、文件锁或界面。

`runtime_log_tests <尚不存在的输出目录>` 只在独立子进程触发故障，拦截交互弹窗并核对退出码、UTF-8 日志及恢复结果。覆盖正常退出、SEH、Fatal、terminate、abort、关闭期异常、无法创建日志、多线程写入和持有日志槽位时故障。最后两类逐条核对日志内容；单槽竞争只能丢弃记录，不能等待故障线程。`MMS_RUNTIME_LOG_TESTS` 仅为此测试目标定义，不进入正式程序。

共同代码分别在 `full` 和 `mmd932` 构建档验证。静态导入检查和本机运行不能代替 Win7、AMD 真机验收。

### SAVE-02：Windows 真实 MME 保存与重开

在已具备 x64 Windows、D3D9 和本地原版 MME 0.37 的独立测试环境运行。先在对应的 `full` 或 `mmd932` 构建目录配置 `-DMIKUMIKUSTUDIO_BUILD_UI_TESTS=ON`，然后从仓库根目录执行（示例为完整档）：

```powershell
cmake --build build/cmake --config Release --target scene_lifecycle_mme_tests MMDFacade
python tests/run_mme_save_pair.py --profile full --host build/cmake/tests/mme/Release/MikuMikuDance.exe --adapter build/cmake/Release/MMDFacade.dll --originals C:\LocalMME037 --output C:\MMSVerify
```

另测 `mmd932` 时，用该档各自产物并指定 `--profile mmd932`。使用内置桥接时，另构建同一配置的 `MMSLegacyMMHack`，添加 `--bridge <同一构建的 MMHack.dll>`；此模式仍需本地真实 `MMEffect.dll`。输出目录须为本地盘上的短 ASCII 路径。每个用例新建隔离安装、独立设置和原创 PMX/FX 夹具，用生产旧插件包加载器启动改名的隐藏宿主，不写入原始 DLL、项目或安装目录。不注册默认 CTest；可以追加 `--case incremental`、`--case timer` 或 `--case overlap`。

常规用例检查增量编号、已有孤立 EMM 保留原样，以及定时备份锁冲突后重试。重叠用例保留一份可重开的旧备份，在定时器已捕获 PMM 后、完成前新增第二个模型并修改 FOV；在完成后、下一次效果渲染前再新增第三个模型并修改 FOV。只接受同一捕获的 PMM/EMM 在成功回报时已经一起存在，或明确失败且没有新成员、旧备份未变。另启进程核对真实 PMM 模型和镜头、EMM 对象与效果行、完整档侧车中的 PMM SHA-256，以及开关 MME 后的 D3D9 像素变化。`results.json` 和各阶段日志保留校验结果，`.ppm` 是实际后备缓冲区裁图，`-effect-off.ppm` 是禁用效果的对照。

`overlap` 是 SAVE-02 放行条件，不能将当前异步旧通知导致的失败标成通过。此用例不证明已实现冻结提供者、请求级回执或断电恢复。保存和另存的重叠、外部 EMM 在保留轮换期间出现的保护，以及真实中断恢复仍有各自独立的验收边界。

## PMM 附件路径容量

在 `full` 和 `mmd932` 构建档分别构建 `pmm_input_host_tests`。把测试程序放在各自全新的短 ASCII 路径测试目录，在有 D3D9／D3DX9 的 Windows 主机上运行 `pmm_input_host_tests.exe --accessory-path-capacity`。此专项在自身隐藏窗口里生成 V1/V2 PMM 和 X；实际加载器读取附件与轨道，恢复窗口及文件选择器使用受控回复。覆盖现有的 256 UTF-16 单元附件路径进入恢复而不调用导入器、选择 255 单元的附件后另存重开、跳过、取消、原始兼容档 CP932 提示以及源文件不改动。不代表实际桌面或文件选择器验收。

## 附件顺序与选中项回归

`scene_lifecycle_tests <输出目录> 1 --accessory-feedback all` 在隐藏的生产窗口生成并导入 X 文件，通过实际「附件编辑」和删除确认对话框检查中英日三种界面。也可将 `all` 换为 `split`、`selection` 或 `delete` 单独运行。

覆盖新增附件时保持绘制分界数值（含 0 和原最大值）、确认与重排后保留当前附件及登记范围、取消编辑与删除、删除后选中显示列表最后一项、复用空槽、删除全部后重新导入，以及 PMM 保存重开。检查下拉框、时间轴高亮和位置输入框指向同一附件。完整包与最小包共用此回归；移除对应附件编辑功能后再评估删除。

## 工程打开时的追踪镜头回归

`scene_lifecycle_tests <工程.pmm> 1 --pmm-camera-load [新建的输出目录]` 在隐藏窗口加载工程，检查首次镜头、当前镜头关键帧重算、关闭后重新开启追踪，以及当前帧的播放初始化是否产生相同的世界、视图和投影矩阵。夹具须开启相机追踪。无父骨骼绑定的镜头还检查三个预览帧后的矩阵；父骨骼的比较在同一姿势下完成，避免把首帧模型或物理更新误判为镜头偏移。不能只比较两次 `ReloadModels`，否则两侧都残留编辑视角偏移时也会通过。

将参数替换为 `--pmm-camera-startup`，可检查初始化窗口时直接打开工程的入口。设置 `MMS_PMM_CAMERA_CAPTURE_DIR` 为已有目录时，测试会保存各阶段的渲染目标 PNG；只用于画面诊断，不作为整套特效的像素一致性断言。

提供输出目录时，还会通过七份独立 PMM 副本检查第 0 帧、帧间插值、有无父骨骼、自由视角，以及相机面板中未登记的编辑。输出文件名必须尚不存在，测试不覆盖输入工程。`scene_lifecycle_mme_tests` 支持同一参数，须在测试程序目录安装本地 MME；该模式验证插件接入后的镜头矩阵，不执行整套特效画质对比。

2026-10-15 的 QSPEED 工程回归记录见 [PMM 启动追踪镜头修复](../docs/records/formats/projects.md#record-pmm-camera-load)。

## 长期回归：`regression-keep`

`curve_sync_tests` 验证密集曲线的双向选区同步、批量表情读取、无通知的原生改值与恢复、乱序及重复帧、循环链表拒绝，以及连续通知的合并。测试只创建隐藏窗口，不创建 D3D 设备。输出的毫秒数用于比较同机同配置的同步开销，不代表工程播放帧率。性能记录见[曲线同步开销](../docs/records/animation/editing.md#record-curve-sync-performance)。

这些文件覆盖真实行为或已发生的缺陷，应保留；仅在对应功能删除，或验证范围完整迁移到其他测试后再移除。

`native_edit_history_tests --accessory-parent-only` 使用自有隐藏控件及键池，覆盖父绑定与 HUD、登记、VMD、粘贴的共同历史，包含删除父模型后的动态绑定、附件槽位复用、准备取消、内存失败及资源预算。`--accessory-hud-core-only` 单独运行 HUD 核心回归。二者不注入全局输入；不要用旧 `--accessory-hud-only` 或整个默认原生套件替代本项验收。参与者及失败原子性应保留，直到等价生产宿主回归完整替代。

| 文件 | 用途 |
| --- | --- |
| `pmd_selection_render_tests.cpp`、`pmd_selection_fixtures.py` | 真实 PMD 加载与「选择」、模型、相机模式切换的贴图回读。生成器覆盖共享 toon 文件表重排、缺失 toon 回退、自定义与无 toon、背光面，并比较等价文件表的采样颜色。需 D3D9，显式运行；可放入隔离的 MME 或 MMV 插件。命令见下方「PMD 贴图选择模式回归」。 |
| `optional_graphics_imports.py` | 检查正式 EXE 的普通与延迟导入表，防止可选 DX12、DXGI、编译器 DLL 再次成为启动依赖。只用 Python 标准库，注册 CTest。 |
| `d3d12_skinning_signal_tests.cpp` | 私有 WARP 设备与调试层，注入蒙皮队列信号失败。检查未完成时禁止重用、跨槽旧票据、读回结果、延迟回收和适配器恢复。只拦截本进程的测试队列。启用 DX12 后运行 `d3d12_skinning_signal_checks`，标记为 hardware-manual。 |
| `graphics_runtime_tests.cpp` | 隐藏 DX9 设备上注入可选 DLL 或入口缺失，验证 CPU 蒙皮回退、描边、Present 和像素回读。标记为 hardware-manual，需 DX9、DX12 硬件，逐场景注册 CTest。 |
| `native_shadow_tests.cpp` | 隐藏 D3D9 设备上的原生 SM3 阴影回读，覆盖两种模式、接收面修正、斜边平滑、贴图边界与缩小采样。 |
| `native_shadow_receiver_tests.cpp` | 独立 CPU 检查可见阴影接收范围的反投影、AA 偏移、仿射参考变换、无效输入、单角溢出及近景覆盖。固定旧拟合结果并核对远处投影物体的深度。移除对应拟合或以等效反例替代后再移除。 |
| `pmm_identity_tests.cpp` | 独立 CPU 检查固定字段的完整身份和有界旧拼接，覆盖全部字节、终止位置、前后缀及本进程保护页边界。无应用窗口、文件或 locale 操作；移除对应 PMM 匹配或以等效反例替代后再移除。 |
| `native_shadow_receiver_host_tests.cpp` | 完整配置的隐藏 Win32／真实 D3D9 设备直接调用生产阴影更新，检查相机矩阵接线及失败回退。仅操作自身窗口及设备，不发送系统输入，不替代阴影图像或硬件验收。移除该生产路径或以等效宿主回归替代后再移除。 |
| `keyboard_input_tests.cpp` | 快捷键与输入分发。 |
| `mesh_bake_cache_tests.cpp` | Ogawa 采样、区间钳制、替换、清除、PMM 配套文件往返、畸形记录、提交前回调取消、不可变快照。独立 CPU/文件测试，CTest 每次复制到独立安装并保留证据。另有真实双进程安装隔离专项，见下文。 |
| `vertex_capture_tests.cpp` | 隐藏 D3D9 HAL 设备上重放 VS 1.1/2.0/3.0，检查 GPU 位置回读、分块、状态恢复与不支持路径拒绝。注册 CTest。 |
| `mesh_bake_bone_selection_tests.cpp` | 独立 CPU 回归：用生产 PMX 顶点解码器验证 BDEF1／BDEF2／SDEF 的隐式权重、陈旧未使用槽位、BDEF4／PMD 正权重及索引边界，排除本体未蒙皮的 QDEF／未知权重类型。由 Linux `make -C linux check` 和 CTest `mesh_bake_bone_selection_regressions` 运行；不渲染、不写 ABC。移除该筛选路径或有等效回归时再移除。 |
| `alembic_export_tests.cpp` | 隐藏生产窗口内生成 PMX，核对骨骼动画、MME/MMV 叠加、生成与消失的材质/拓扑、Unicode ABC、取消、三语条件警告、烧录回工程、PMM 保存重开和清除后恢复。需要按模式准备 Data/插件，显式运行。 |
| `sequential_file_reader_tests.cpp` | 顺序文件读取、绝对跳转、跳转失败后保留未消费窗口、EOF 及唯一关闭；完整与原始兼容配置共用。 |
| `native_menu_snapshot_tests.cpp` | 自有隐藏窗口及真实菜单验证只读树观察、UTF-16、重复命令位置、状态、预算、线程、文字变化和长文本分配失败。仅修改本测试进程的菜单查询导入并核验恢复；不得触发菜单填充、命令或全局输入。私有观察器接入正式目录服务后，保留这些反例；不等于完整 UI 目录已实现。 |
| `pmd_geometry_wire_tests.cpp` | Linux CPU 冒烟与 Windows 独立测试。校验 PMD 摘要输入逐字节等于原格式，包括负零和 NaN 位、计数、跨批次及空数组；排除宿主顶点与索引填充字节。移除该缓存路径或由等效反例替代后再移除。 |
| `model_geometry_cache_tests.cpp`、`model_geometry_reference.hpp` | 独立原字段解码验证 PMD／PMX 缓存副本、索引步长、预算、待发布和退役租约、清空代次、分配失败、源内容指纹与巨大尾部绕过；冷 PMD 不在查找及捕获时读取守护句柄，提交仅复核顶点计数与几何区间。参数为独占产物目录；仅保留自己的夹具，不清理其他文件。移除缓存或完整迁移这些反例后再移除。 |
| `model_geometry_cache_host_tests.cpp` | 参数为独占产物目录；自有隐藏 Win32 窗口及真实 D3D9 设备调用实际 PMD／PMX 加载器，比较冷／热／禁用路径的 CPU、GPU 内容及晚段失败不发布，并校验 PMD 可选段的合法缺省与部分写入不发布。追加 131,073 顶点、四种有效权重的实际 PMX 串行／并行／缓存对照，用调用线程的可选 Trace 见证真实工作线程分支。两配置共用，原始配置须保持生产缓存及并行禁用。设备不可用不算通过，不代替实际工程、人工呈现或 Win7／AMD 验收；移除加载优化或等效宿主回归完整替代后再移除。 |
| `pmx_vertex_parallel_tests.cpp` | 独立旧解码对照全部字段和未提供字节，覆盖追加 UV、骨索引宽度、未知权重、批次与阈值、短读、分配／启动失败、取消、Reader 异常及 MXCSR。仅观察本测试实际启动线程的终止句柄，不发送全局输入。移除并行准备或等效回归完整替代后再移除。 |
| `d3dx_import_tests.cpp` | D3DX 导入与 ABI；需要本机 DirectX 运行库。 |
| `effect_api_tests.cpp` | 效果接口、对象导出及材质名称双向回退；无 MME 时安全跳过。 |
| `bone_projection_tests.cpp` | 骨骼投影与命中坐标。 |
| `bone_overlay_tests.cpp` | 骨骼显示/覆盖绘制。 |
| `coordinate_axis_tests.cpp` | 视口操作轴与坐标系标识：读取内嵌 `axis.x`，校验 X 轴为红色、Z 轴为蓝色、Y 轴为绿色、原点为黄色；针对三种语言 × 模型/相机两个面板 × 三种坐标系状态，渲染共 18 组标识，并校验标识居中、白字黑描边、措辞首字母大写，以及各面板第三状态的格位；校验中英日字体映射（英文与日文共用 Times New Roman，中文使用 Microsoft YaHei UI）；校验标识描边在 HUD 缩放为 2.0 时仍为 1 设备像素（八个描边四边形加一张白字面，共 9 个）；校验标识按 HUD 缩放取用 30 或 60 像素两档图集副本，且两档绘制的宽度一致；校验在没有配件时选择器上限为 2、标识回落为 Local；并校验视图轴随相机偏航变化。 |
| `background_overlay_tests.cpp` | 实际载入图片及 AVI 后的 GPU 像素回读，覆盖完整背景、纹理坐标、移动缩放及视频换帧；素材临时生成并自动清理。 |
| `media_render_tests.cpp` | H.264 背景、透明导出和播放集成回归。`<输出目录> --video-playback <视频> [<模型> <动作>]` 单独检查空起止帧的按钮/P 键/循环播放、非法帧号拒绝，以及拖入视频前后的动画与物理推进，保存实际后备缓冲区截图。可在隔离目录放入 MME 三个 DLL；须核对日志 `PLAYBACK_HOST mme=1 mmhack=1`。移除对应媒体或播放功能后再评估删除。 |
| `model_alpha_tests.cpp` | 材质透明度与绘制行为。 |
| `model_alpha_occlusion_tests.cpp` | GPU 像素回读的透明叠层回归，覆盖固定管线与内置效果资源两条路径（效果路径含两个着色器变体）。场景含半透明双层叠加、两个模型与单模型内两种材质提交顺序互换、PMD 与 PMX 两种 ABI、PMX 双面材质、材质 Diffuse.a 由 1.0 变 0.5 的对照，以及几何交错模型的相机变换采样；并断言绘制后恢复调用方的 `D3DRS_ALPHAREF`。 |
| `transparent_material_order_tests.cpp` | 纯 CPU 的透明材质依赖排序与三角形分批，不建 D3D 设备、不启窗口。覆盖深度依赖排序与冲突循环的判定、退化与非法输入、三角形预算、以及用独立采样合成器对随机几何逐像素验证分批结果。 |
| `transparent_geometry_tests.cpp` | 纯 CPU 的透明几何排序，不建 D3D 设备、不启窗口。标准档按三角形中心深度稳定排序、以 ordinal 破同深度；低档用 64 个远到近计数桶，同桶保持输入顺序；两档都只重排，每个有效输入面恰好返回一次、顶点分量不变。分割回归在最高档运行，核对分片保留来源 draw/ordinal、分割顶点插值，以及同一屏幕点沿结果的深度不递增。 |
| `capture_downsample_tests.cpp` | 用独立面积重叠算法核验真实 D3D9 缩放像素；检查逐行水平相位、非整数比例及无效目标尺寸。 |
| `pmx_text_tests.cpp` | 缓冲与直接读取两种模式下的 98 个异常 PMX 文本样本；检查截断、奇数字节长度、过大前缀、贴图表清理、单字符及空名称回退，并覆盖完整／省略／截断的末尾 joint 计数。 |
| `model_edge_tests.cpp` | 轮廓宽度与镜头坐标空间、PMD/PMX 膨胀及 GPU 输入。 |
| `device_reset_tests.cpp` | 设备重置和资源恢复。 |
| `filename_encoding_tests.cpp` | 中文/日文路径与编码转换。 |
| `morph_import_tests.cpp` | 表情记录步长、Unicode 控件、VSQ 歌词/时间隔离；可另传 VMD 验证实际素材。 |
| `ui_language_tests.cpp` | 多语言字符串、控件语义、时间轴固定标题翻译、实际 PMX 导入后的 Unicode 绘制与中日文字号。 |
| `ui_message_tests.cpp` | 实际对话框资源和消息。 |
| `video_export_range_tests.cpp` | 由私有桌面 runner 显式运行；实际三语导出对话框的范围默认值、宽高比例初始化、重复打开、取消和确认读回。两档共用，编码器枚举用固定选项隔离；不创建设备、不编码视频、不注册普通 CTest。 |
| `panel_key_tests.cpp` | 时间轴登记、编辑与帧链。 |
| `bone_scale_tests.cpp` | 原生缩放的坐标变换、斜切保留、层级继承、全骨骼类型、关键帧插值、撤销重做与剪贴板。 |
| `bone_rotation_drag_tests.cpp` | CPU 回归，经真实拖拽与骨骼变换入口验证 PMD/PMX、视口与轴按钮、局部/全局/视角坐标各 10,000 次往返操作；检查旋转与矩阵不积累缩放、多选轨道与子骨半径、旧漂移和非法输入，以及完整档合法缩放保留。两档均注册。 |
| `bone_scale_hud_tests.cpp` | 隐藏窗口的真实 GPU 回读：四个缩放按钮、相机和配件禁用蒙版、透明边缘及三档 DPI；不读取桌面。 |
| `bone_scale_io_tests.cpp` | PMM 缩放记录和单文件 VMD 扩展的编解码、校验、未知版本、帧偏移及骨骼匹配。 |
| `affine_skinning_tests.cpp` | 非均匀缩放和斜切的独立数值参考；BDEF、PMD、SDEF 的位置和法线、极分解及单位缩放旧路径一致性。 |
| `physics_bake_tests.cpp` | 烧录事务、撤销重做与三语隐藏对话框。另传 PMM 和输出目录时验证离线模拟、取消隔离、参数生效、范围、选择、回放与 PMM/VMD 往返；不修改输入素材。 |
| `dense_keyframe_checks.hpp` | `physics_bake_tests --dense-playback`，完整档注册为 `dense_keyframe_playback`。验证 0–500 帧密集轨道的半帧姿势、非线性缩放、边界、重播、随机跳帧、末端骨骼及无效游标回退；打印轨道求值耗时，不换算为播放 FPS。 |
| `playback_bone_interpolation_checks.inc` | 由 `playback_timing_tests` 调用。检查 60、120、240 FPS 输出和模拟 480 FPS 实时调用中的最终骨骼矩阵；覆盖密集位置/旋转、物理到关键帧过渡、非线性曲线、精确端点、动态刚体缓存补间及缓存命中时不修改刚体。不代表实际渲染吞吐或真实工程视觉验收。 |
| `playback_complete_frame_tests.cpp` | 可选隐藏生产宿主回归，参数为 `<模型.pmx> <动作.vmd>`。以模拟 600 Hz 调用推进至 660 帧，检查完整物理采样区间、600–660 帧的中间姿态、有限矩阵和重复时间戳不提交／不计 FPS。使用外部资产，不打包或改写模型、动作；不作为渲染吞吐基准。 |
| `bake_playback_tests.cpp` | 隐藏生产宿主加载 PMX，实际烘焙 0–500 帧，比较总长 3845 帧工程的区间内外及边界。参数为 `<模型.pmx> <keyframes\|physics> [播放物理模式 0–2] [scale]`；`scale` 添加一条缩放测试轨道。记录 CPU/GPU 等待耗时和逐帧骨骼矩阵摘要；`MMS_BAKE_PROFILE_ONE_MODE=1` 只测模型编辑面板。原模型不改写。 |
| `physics_bake_settings_tests.cpp` | Bullet 默认值、严格 UTF-8 JSON、数值边界、Unicode、格式错误、原子保存及失败保护。 |
| `physics_engine_settings_tests.cpp` | 物理后端 1.4 引擎专属设置：schema 的四种控件与非法文档拒绝、默认值与非法值归一化、按引擎持久化往返及损坏文件保护、1.4 求解器表的表头/能力位/回调校验、`applySettings` 文本与 NULL 语义、回调重入 busy 保护，以及创建世界前的持久化下发。 |
| `mesh_hull_tests.cpp` | 物理后端 1.5 网格凸包采集：PMX/PMD 顶点按主导骨骼权重归属刚体、静止顶点到体坐标空间的逆变换、平面与重复身体的跳过、少于四点/重合/共线/非有限/奇异初始矩阵的退化剔除、每身体与整体点数上限的确定性采样，以及模型记录到发布描述符的收集。 |
| `bone_registration_tests.cpp` | 骨骼选择、重叠骨骼点击轮选、登记、首帧保护、移动、撤销/重做和跳帧。`--pick-cycle` 单独运行 PMD、PMX 在主视口与独立视口中的轮选回归。 |
| `window_interaction_tests.cpp` | 窗口消息、鼠标/选择行为。 |
| `pmm_reload_tests.cpp` | PMM 重载与状态恢复。 |
| `pmm_extension_tests.cpp` | PMM v2 尾部扩展的独立字节布局、CRC32、长度边界、重复键、未知记录与文件位置恢复；纯文件测试。 |
| `pmm_project_settings_tests.cpp` | 隐藏生产窗口中的实际 PMM 保存、加载、另存和新建，核对运算器类型、缺失类型回退自动、五档排序上限的菜单状态与单一档位字段、未知档位字节原样保留与显式替换、旧开关记录不参与档位判断及未知数据保留。显式传入测试产物目录，可附加 PMX 模型路径；需 D3D9 设备。 |
| `morph_runtime_tests.cpp` | 表情运行时计算和边界。 |
| `runtime_layout_tests.cpp` | 结构体布局相关行为、标准姿态骨骼遍历、稀疏轨道清理、配件、物理及全局帧。 |
| `mmdxshow_interface_tests.cpp` | 加载实际 DLL 验证 COM 子接口、推帧状态与析构。 |
| `physics_pose_tests.cpp` | 骨骼姿态与物理登记中的非有限数值防护：PMM v1/v2 读取与 `RegisterBonePoseAtFrame` 登记时把 NaN/Inf 位置与旋转修复为可用值且保留正常的非单位四元数，物理回写后异常刚体按跟随矩阵复位，超大关节距离用双精度算回并夹到半径界。含样例 PMM 的 23 条无效关键帧回归与修复前后对照入口。 |
| `pmx_joint_tests.cpp` | PMX joint 端点校验：刚体 A 缺失、刚体 B 缺失、双方缺失、索引越界、刚体表为空与刚体未创建时，该 joint 以约束号 `-1` 无效化并保留原始编号与名称；核对中日英三语警告标题与正文，以及关闭模型时只回收自己的约束、不误删其他模型的 0 号约束。 |

部分测试需要 Win32 窗口、D3D 设备或 DLL，不能将沙箱/硬件初始化失败视为功能通过。测试目标统一注册在仓库根目录的 `CMakeLists.txt`（`tests/` 下没有 CMakeLists.txt），部分目标受 `MIKUMIKUSTUDIO_BUILD_*` 选项控制。`ctest --test-dir build -C Release -N` 列出当前构建配置实际注册的项目，README 不代替该清单：注册数量随 CMake 选项与源码变化，以该命令的输出为准。

## 手动验证与性能：按用途保留

| 标记 | 文件 | 依赖与清理条件 |
| --- | --- | --- |
| `integration-manual` | `scene_lifecycle_tests.cpp` | 需要本地 PMM 与素材；普通目标与 MME 目标共用同一份源码，MME 目标还需外部插件。`--startup-view` 在仅执行过 `InitDefaults`、窗口初始化与 D3D 初始化的状态下核对启动视点（相机面板、cameraPos = (0, 10, 0)、距离 -45、两个视图偏移清零、地面原点落在 `atan(10/45)`），并断言一次帧求值（`ResetAppState` + `ReloadModels`）不会改变世界矩阵与视图矩阵。`--playback-view` 验证选择模型后按 P 播放与停止时均保持自由视角，播放过程中的旋转、平移、缩放有效，并隔离残留的镜头骨骼目标与延迟刷新。`--view-tools` 验证以模型首骨骼或选中骨骼为旋转中心、绑定相机的平移与缩放及登记回读、骨骼批量变换与撤销重做。设置环境变量 `MIKUMIKUSTUDIO_HUD_PREVIEW_DIR` 时，该模式另外把相机态与配件态的整帧写进该目录（`hud-camera-rows.png`、`hud-accessory-rows.png`），用于核对两块操作按钮行；不设置时不写文件。MME 目标的 `--material-names` 模式核对由插件实际导入的材质名查询结果。不得以“与单元测试重复”为由删除本测试；只有在替代测试覆盖真实加载、渲染、物理、编辑与重载之后，才可考虑合并。 |
| `benchmark` | `frame_benchmark.cpp` | 普通/MME 性能目标共用源码，结果依赖设备、模型、效果、配置。保留工具，过期结果可按清理清单 C07 归档。 |
| `hardware-manual` | `d3d12_interop_tests.cpp` | D3D9/D3D12 互操作验证，显式构建运行；当前不在 CTest 默认回归集。 |
| `hardware-manual` | `d3d12_skinning_tests.cpp` | D3D12 骨骼计算及正式 D3D9 缓冲桥接验证，需本地 PMD/PMX 素材及硬件设备；当前不在 CTest 默认回归集。 |
| `hardware-manual` | `skinning_backend_tests.cpp` | 隐藏窗口验证各硬件适配器、PMD/PMX 权重与附加 UV、缓冲对象身份、CPU 回退、运算器设置及三语言菜单。另核对自动测速排名、CPU 胜出、无效候选排除、校准复用，以及模型缓冲替换和删除后的失效。需 D3D9/D3D12 设备；显式构建运行，不在 CTest 默认回归集。证据见 [GPU 蒙皮记录](../docs/records/performance/devices.md#record-gpu-skinning) 与 [自动选择记录](../docs/records/performance/devices.md#record-skinning-autoselect)。 |
| `integration-manual` | `hidden_morph_tests.cpp` | 显式 `--model` 指定 Rou PMX 样本；隐藏生产窗口中验证时间轴隐藏表情的单击/双击/Shift、四栏隔离与普通权重/关键帧登记、组合动画的顶点/UV/材质结果。`--mode bounds` 独立验证内存面板值 0/5/255，不保存模型。需本机 D3D9 与 Data，不加入默认 CTest；仅在等效实际交互回归替代后移除。命令与证据见 [隐藏表情验收](../docs/records/animation/editing.md#record-hidden-morph-panel-safety)。 |
| `integration-manual` | `physics_scene_tests.cpp` | 传入现有 PMM 或 PMD 路径推进真实物理场景，逐帧断言全部骨骼姿态与刚体变换为有限值，覆盖跳帧与反复跳转；用于修复前后同条件对照，不注册进 CTest 默认回归集。 |

## 本地临时验证产物

### ABC 与网格烧录回归

构建 `alembic_export_tests`、`vertex_capture_tests`、`mesh_bake_cache_tests`、`mmv_fixture`、`mmv_dx12`、`mmv_compat` 和 `mmv_runtime_tests`。ABC 测试程序名保留为 `MikuMikuDance.exe`，位于 `build/tests/alembic/Release`；从各自独立运行目录执行：

```text
MikuMikuDance.exe <测试输出绝对路径> native
MikuMikuDance.exe <父目录已存在的全新测试输出绝对路径> bone-vertices
MikuMikuDance.exe <测试输出绝对路径> mme
MikuMikuDance.exe <测试输出绝对路径> combined
MikuMikuDance.exe <测试输出绝对路径> extra
MikuMikuDance.exe <测试输出绝对路径> varying
```

每个运行目录需要 `Data`。`native` 和 `bone-vertices` 不放插件。后者核对选中骨骼顶点、材质及显式编号交集实际写入 ABC 的源顶点映射，并读取安装后的工程缓存。数字列表与界面区间写出相同的映射，纯 ABC 输出仍拒绝顶点区间；`mme` 放 MME 的 `d3d9.dll`、`MMEffect.dll`、`MMHack.dll`；`combined` 再放正式 `MMV.dll` 与 `MMV` 资源目录。`extra`、`varying` 使用 `build/tests/mmv-fixture/Release/MMV.dll`，分别验证追加几何与逐帧拓扑出现/消失。夹具 DLL 只用于测试，不放入正式运行目录。测试自行隐藏窗口，不读取桌面画面。

2026-09-20 已在 Win32/x64 布局编译通过后删除临时 `build/layout-probe/`，同时清理 5 份旧 followup 日志，具体文件见清理清单 C08。正式布局约束保留在头文件断言中，测试源文件及现有测试构建目标全部保留（数量以实际文件与 CTest 清单为准，见上节）。之后产生的本地探针和迭代日志仍不应补加入 Git；清理前确认无需符号、失败日志和探针证据。

2026-09 全量审查复核（命令与结果见 [代码审查报告](../docs/records/development/audits.md#record-full-review)）：`ctest --test-dir build -C Release -N` 报 22 项注册测试，`ctest -C Release` 22/22 通过。`tests/*.cpp` 实际有 26 个文件，其中 22 个对应 CTest 注册目标，另 4 个是 `d3d12_interop_tests`、`d3d12_skinning_tests`、`frame_benchmark`、`scene_lifecycle_tests`（需设备或本地素材，不在默认回归集）。该轮同时发现 CTest 覆盖不到的两条相机/视图缺陷——`--playback-view` 与 `--view-tools` 在真实工程上失败，逐条见 [缺陷清单](../docs/records/development/audits.md#record-code-review-findings)。

全工程候选与条件见 [清理清单](../docs/records/development/workspace.md#record-cleanup-inventory)。新增测试时更新本表；不要把一次性调试输出留在测试断言之外。


## EMM 自动保存回归

`scene_lifecycle_mme_tests` 的输出仍名为 `MikuMikuDance.exe`。在独立运行目录放入同版本 `MMEffect.dll`、`MMHack.dll`、`d3d9.dll` 和 `Data` 后，执行：

```text
MikuMikuDance.exe <尚不存在的输出绝对路径前缀> 1 --emm-save-off [素材PMM绝对路径]
MikuMikuDance.exe <另一个新输出前缀> 1 --emm-save-on [素材PMM绝对路径]
MikuMikuDance.exe <另一个新输出前缀> 1 --emm-default-on [素材PMM绝对路径]
MikuMikuDance.exe <另一个新输出前缀> 1 --emm-default-off [素材PMM绝对路径]
```

前两种模式在隐藏窗口内用真实保存菜单测试初始开关、关闭状态下打开工程后再开启、关闭时保留旧 EMM、再次开启时更新，以及中日文路径另存为。提供素材时须包含模型及可加载的效果；测试核对效果分配内容在重复保存与另存为后保持一致。测试只向新输出前缀写文件，不保存输入素材。每次运行须更换输出前缀。详细证据见 [EMM 自动保存修复记录](../docs/records/effects/compatibility.md#record-emm-autosave)。

`--emm-default-on` 在切换菜单前检查启动时默认勾选，适用于隔离运行目录中没有 `MMEffect.ini` 或缺少 `[System] EMMAutoSave` 的情况。`--emm-default-off` 用于已有 `EMMAutoSave=false` 的运行目录，确认启动时保留用户关闭状态。两种模式随后执行同一套保存、重开、切换和另存为检查。

如果素材 PMM 仅供 MME 读取同名 EMM 映射，设置 `MMS_EMM_FIXTURE_MODEL` 为对应模型的绝对路径。测试先载入模型，再通知 MME 读取映射，不把这种占位文件交给 PMM 加载器。初始关闭自动保存时，首次保存没有 EMM；测试重开工程后显式恢复素材映射，再验证开启后的保存。

## 骨骼缩放物理回归

`affine_collision_shape_tests.cpp` 验证球、盒、胶囊在非均匀缩放和斜切下的解析支撑点、包围盒与源形状隔离。`physics_scale_tests.cpp` 验证三种刚体模式、继承偏移、joint 两端连接点和平移限位、复位、实际 GJK 碰撞及物理回写不重复缩放。`physics_bake_tests.cpp` 包含当前场景已缩放时的离线隔离和 PMM/VMD 往返。测试隐藏运行；仅在相关功能移除或完整迁移覆盖范围后删除。

## 密集透明累积专项

`model_alpha_occlusion_tests --low-alpha` 使用内置 SM3 资源 118，比较 256 层 alpha=1/255 和 512 层 alpha=2/255 的黑色面在白底上的结果与双精度解析式，容差 2，并核对最终 A=255。该模式明确选择最高档；`--peel-budget` 是保留的历史参数名，选择高档直接排序完整三角形，使用 1152 层检查最近的绿色层仍显示，不再表示固定的 1024 层预算。最高档以 `MIKUMIKUSTUDIO_TRACE_FILE` 的实际层数、`complete` 与 `committed` 核对完整剥离，不能仅凭最终像素把回退误报为剥离通过。背景窗口隐藏，像素来自目标读回。历史实现见[浮点合成修复](../docs/records/rendering/transparency.md#record-cloud-float-compositing)，当前夹具与档位复核见[透明排序回归复核](../docs/records/rendering/transparency.md#record-transparent-sort-validation)。

三个专项均支持附加 `--msaa`，使用实际 4x 目标和同尺寸 resolve 后读回；硬件不支持时明确失败。MSAA 三项也注册 CTest。`--intersections` 同时覆盖不透明表面夹在两个透明表面之间，保证后方颜色不会混进前方透明层。

普通遮挡场景默认显式选择标准档，`--precision low|standard|high|maximum` 可分别验证四档；不能与专项模式混用。产品默认仍为关闭，原始提交顺序由独立的 `--sort-off` 及 MME 模块存在用例验证。完整档注册上述开启排序的 GPU 用例；最小档仅注册此测试程序的两项关闭排序用例，并在创建窗口前拒绝开启排序的参数。测试直接发布纹理池条目时必须使查询缓存失效，并检查路径确实解析到预期槽位和纹理；清理时先清空条目、失效缓存，再释放纹理。


## 五档透明排序上限与 PMM v2

`pmm_project_settings_tests <新输出目录> [PMX绝对路径]` 使用隐藏的生产窗口，核对五档（低、标准、高、最高、关闭）、真实保存/重开/另存、单一档位字段、关闭覆盖旧档、菜单三语言、未知档位字节保留与显式替换、旧开关记录原样写回且不参与档位判断，以及 CRC 异常隔离。调用真实菜单、写入器和加载器；夹具直接通过扩展 codec 构造，不经新写入器预先迁移。

`pmm_project_settings_tests --metadata-only` 单独检查保存兼容判定。`--pmx-boundary <新输出目录>` 使用真实 PMX 加载器核对骨骼与表情名称的 19 字节 CP932 截断、半字符边界、别名与碰撞反例，并检查 PMM `0002`／`0003` 选择及相机保存重载。两个入口均保留 ABI 的文本所有权和原有保存边界检查；后者需要 D3D9 设备。

`negative_frame_tests` 验证完整配置的带符号解析与范围解释、负帧登记与到 0 帧的插值、独立扩展记录的捕获和载入、损坏载荷拒绝与状态清空。`negative_frame_host_tests` 在隐藏生产窗口运行 30 项检查，覆盖真实登记、0 帧左右移动、负帧 XYZ 重置与撤销、PMM 重开、带符号播放端点、范围选择、正负帧双向复制粘贴和从负帧开始播放。夹具在本进程的共同历史中启用调整记录，核对重置只新增一次撤销且撤销后保留已登记键。产品默认设置保持原值。表情路径由 `negative_frame_tests` 覆盖。

`plugin_abi_tests` 是 ABI 契约主套件：默认模式传 hello 探针目录、lifecycle DLL 与编辑探针路径，重建后 `PASS checks=44752`。过时的编号配对发布测试已删除（当前增量保存语义由 `project_save_export_tests --numbered-only` 和保留链测试覆盖）。

`business_event_tests` 在 Manager + NativeUi 上验证注册表/布局事件，并注册命令与工具栏按钮后调用命令改变状态，确认 `DetectCommandStateChanges` 回调、`COMMAND_STATE_CHANGED` 投递与插件负载校验（12 项）。

`plugin_abi_host_events` 通过生产 `InitMainWindowAndD3D` 创建隐藏主窗口与设备，再初始化插件运行时并加载 lifecycle 插件；验证工程关闭、语言切换、设备丢失/恢复、对象删除与 DPI 事件到达插件且负载合法，插件日志同时覆盖 UI 注册表事件与正常停止。同一二进制在插件注册 GUI 元素时也通过。探针同时触发属性变更事件，断言插件收到 `EVENT_PROPERTY_CHANGED` 且无属性负载失败。 在真实隐藏窗口上初始化生产插件运行时并加载 lifecycle 插件，验证工程关闭、语言切换、设备丢失与设备恢复四个宿主事件能经业务事件队列在安全边界到达插件并带合法负载；插件日志同时覆盖 UI 注册表事件与正常停止。

`business_event_tests` 加载真实 lifecycle 探针插件，验证 UI 注册表与布局提交在 `Drain` 中合并投递的 `UI_REGISTRY_CHANGED`／`LAYOUT_CHANGED`：负载版本、大小、非零修订号、每轮合并次数与插件正常停止，共 7 项检查。

`model_vertex_cache_tests` 覆盖顶点缓存与帧内阴影包围盒复用（611 个字节精确参照用例，PMD/PMX UV0-4）；`runtime_layout_tests` 在原始配置跳过曲线宿主读数用例并继续其余布局检查；`sidebar_resize_tests` 是完整配置专用宿主测试（原始配置不创建该目标），隔离运行约 40 秒。

`model_alpha_tests` 是 CPU 软件光栅的 alpha 分类回归，覆盖未知格式不默认透明、X8R8G8B8／R8G8B8 等直接不透明、A8R8G8B8／A8B8G8R8 与 DXT1／3／5 的像素 alpha 判定。

`texture_prepare_cache_tests`（完整配置，显式模式）需要新的输出目录与 `d3dx9_43.dll` 路径，可选真实纹理：它比较缓存的缩放像素/元数据/mip 渲染与原入口，覆盖并行 worker、去重、热复用、仅内存、损坏/mtime 保持的编辑/不可写/禁用/缺失回退；ABI 默认目录为 `cache/Textures`。

`effect_compile_cache_tests` 是完整配置的效果编译缓存回归：默认假 D3DX 套件 165 项（键与失效、内存/磁盘命中、损坏条目回退、限制与不可写目录、磁盘预算、异常安全、内存模式、非 ASCII 路径与 Unicode 效果名），`--small-stack` 9 项，`--integration` 使用真实 D3DX DLL 与 D3D9 设备比较缓存与原入口输出。ABI 默认目录为 `cache/MME`，测试在临时目录与工作目录不同卷时把夹具放到工作目录所在卷。

`cache_manager_tests`（完整配置）覆盖缓存管理业务 Store：设置持久化、内存模式、共享/独占记账、工程清理、当前租约保护、LRU 自动回收、固定工程、手动清理、外来文件与非缓存目录保护、重解析点拒绝、跨进程租约、并发发布配额、失败加载不发布工程关联、失效优先与损坏索引恢复；策略回归另见 `cache_manager_policy_tests --store` 与 `--installation`。

`cache_manager_ui_tests`（完整配置）在真实原生对话框上按三语运行缓存管理窗口：帮助菜单入口、默认值、工程列表与占用、紧凑几何与本地化文字宽度、悬浮提示、启用/自动清理开关、固定、清理所选/可回收/全部与设置保存，共 152 项检查；宿主拒绝私有桌面时退回默认桌面并隐藏所有窗口，位图证据由测试自身写出。

`pmm_project_settings_tests --reversible-encoding <绝对的新输出目录>` 在完整配置中实际加载 PMX、保存 PMM 并重开，独立解析标准标题、路径和骨骼／表情绑定表。覆盖 Unicode 编辑恢复、原镜像与关键帧、冲突及伪造别名、MMS 尾标正例与 MDS 负例，以及 255／256 字节和 UTF-8 BOM 容量。真实资源解析覆盖模型路径，配件及媒体保留兼容判定检查；环境不支持的 ACP 专有反例明确打印限制。目录须足够短，供用例构造最大可容纳路径。原始兼容配置的严格编码由 `original_profile_io_tests` 单独验证。

`pmm_project_settings_tests --pmd-identity <绝对且不存在的新目录>` 在完整配置中生成实际 ASCII20 及 CP93220 的完整 PMD，核对真实加载字段、PMM 标准名称表和关键帧归属。另检查旧拼接读取、错误后缀拒绝、按名重映射及实际重新选择模型，仅控制本进程两个明确的对话框适配接口，不发送系统输入。原始 PMD 保持字节相同；原始兼容配置明确跳过此入口。仅新增测试时，旧代码会在实际名称表的 34 字节反例处失败，见[修复记录](../docs/records/abi-pmm-identity-2026-10-23.md)。

`scene_lifecycle_tests <模型.pmx> unused --model-order` 在隐藏窗口加载三份模型，通过实际绘制／计算顺序对话框检查 Unicode 名称、同名对象、稀疏槽位、当前选择与父模型绑定，以及控件写入失败后的恢复。需要 D3D9 设备；不修改输入模型。测试范围及修复前后的证据见[模型顺序记录](../docs/records/abi-model-order-2026-10-20.md)。

`model_alpha_occlusion_tests --maximum-limit` 复用黑色低 alpha 面，1152 层和 4608 层均以 alpha=1/255 混合，对照双精度解析式及目标 A=255。支持 `--msaa`，两种模式均注册 CTest。该最高模式使用 16×16 目标和与生产云 build 一致的硬件顶点处理，并断言设备实际标志；层数、几何和九个解析式采样点保留。`--maximum-full-size` 可执行原 96×96 压力用例，不用于默认 CTest。其他旧模式保持原尺寸及软件顶点处理。它检查最终像素；诊断日志另核对是否完成全部层，不能仅把预算数值相等当作正确性证据。

`frame_benchmark_mme` 的 `--sort-precision` 接受存档值 0..4，与档位编号一致：0 低、1 标准、2 高、3 最高、4 关闭。JSON 同时记录请求值与实际生效值，旧 build 对未知命令的忽略不能被写成已选择最高。`--verify-view-toggles` 兼容旧开关和新的单一档位；私有排序几何不要求原始索引缓冲发生改变，排序正确性由像素用例验证。背景采样方法和原始结果见[五档上限与 PMM 保存](../docs/records/rendering/transparency.md#record-transparent-sort-five-tiers)。

## 烘焙通道与动态骨骼池

`bone_key_pool_tests` 和 `bone_registration_tests` 验证超过旧池边界的增长与登记。`physics_bake_tests --capacity` 验证大槽位、撤销和 VMD；`physics_bake_tests --capacity-scene <PMM或PMX> <新输出目录>` 运行真实场景和 PMM/VMD 往返，输出目录须为新的测试位置。

`channel_bake_tests` 不依赖 MMV，覆盖场景/模型通道选择、附件子参数、范围外曲线和中途提交失败恢复。`mmv_binding_animation_tests` 覆盖独立原生效果启停轨道；`mmv_ui_integration <PMX> <FX> <新输出目录>` 通过实际 DLL 和隐藏窗口核对三语、缩放、拖动和连续帧下拉框。`alembic_export_tests <新输出目录> native|mme|combined` 验证对应运行目录下的源网格与渲染缓存。实际执行结果及失败记录见 [验收说明](../docs/records/animation/baking.md#record-baking-channels-validation)。

## MMDModern 查找优化验证

`lookup_cache_tests.cpp` 是保留的回归测试，覆盖纹理重载、资源销毁后地址复用、同名纹理、大小写、满池和稀疏绘制顺序。`effect_api_tests.cpp` 同时检查当前对象缓存的注册、重排和重复渲染失效。

`playback_benchmark.hpp` 由 `frame_benchmark.cpp` 引用，仅用于后台测评。`--playback-seconds 15 --json <路径>` 启动正常播放并记录逐帧 Present、绘制提交和播放游标。此计数方式只在 MME 设备代理上验证通过；系统原生 D3D9 会切换调用表，该路径返回无效结果，不进入 FPS 汇总。删除后台播放模式时一并删除该头文件。

`tools/run_lookup_compare.py` 对封存的前后 EXE 交替采样。所有性能结果保留原始日志、JSON、CSV、资源哈希及失败样本。具体测评范围与结果见 `docs/records/performance/cpu.md`。

低 CPU 预算对照同时传入 `--cpu-percent 2 --logical-cpus 4,6`。百分比按全机 CPU 预算计算；逻辑核心编号须先核对当前机器。`tools/limited_process.py` 挂起创建测试进程，设置并回读 Job Object 硬上限和亲和性后恢复执行。它只管理新建的测试子进程，记录进程及全系统 CPU 时间；显卡共享负载另存 `*-gpu.csv`。限制不预留核心，不限制 GPU，也不改变正式程序的运行设置。该辅助模块随资源限制测试入口保留或一并删除。

本轮后续按用户要求固定 `--cpu-percent 2 --seconds 45 --logical-cpus 4,6`。长采样统一排除前 5 秒，并要求余下首末帧区间达到目标区间的 90%，即至少 36 秒。原始 15 秒短采样保留，不与长采样混算。资源限制工具在退出或超时时清理自身作业中的子进程，不留下后台构建进程。

用户要求同时比较两个 MMS 版本时，使用 `tools/run_lookup_simultaneous.py`。此脚本仅用于该并行测评：前后版本分别限为 1% CPU，合计预算为 2%；分别使用逻辑处理器 4、6，并在四轮中交换核心。两进程都完成限制回读后由同一启动屏障放行。每轮采样 90 秒，排除前 5 秒后逐版本计算帧率；保留各自绘制计数、CPU 记录和全显卡共享负载。采样重叠区间根据结果文件完成时间估算，不能视为逐帧同步。删除并行测评入口时一并删除此脚本。

用户要求直接用正式程序载入工程时，使用 `tools/run_actual_project_compare.py`。传入 `--before`、`--after` 两个已校验的正式 EXE，`--runtime` 正式运行文件目录，`--mme-runtime` 相同 MME 文件目录，及 `--scene`、`--output`。默认两侧各限 1% CPU；用户明确取消上限后传入 `--uncapped`，同时取消固定核心。默认四轮，每轮在两侧开始正常播放并预热 10 秒后，共同采样 90 秒。

该入口限定本报告的两份 EXE 哈希，只读状态偏移也与这两份程序绑定。它通过程序原有的工程命令行与播放处理函数运行隐藏窗口，不修改 EXE、不注入 DLL、不写进程内存。正常帧循环日志提供完成 `FrameDriver` 的次数，约每 100 毫秒读取一次，按首末完整日志批次的观察时间计算频率。该指标不能声称是成功 Present 数、桌面显示 FPS 或逐帧耗时分位数。需要这些指标时应另行验证可用的 Present 采集器。

每轮保留相同运行资源哈希、加载模块、播放游标、视口、场景设置、CPU 记录和 GPU 共享负载。测试结束仅关闭自身作业中的进程，不保存输入 PMM。`limited_process.run` 的可选 `stop_event` 用于这种外部观测结束后的清理；传入 `None, None` 作为 CPU 和核心参数时，回读确认作业没有 CPU 速率控制，并保留继承的处理器亲和性。删除正式程序对照入口时一并删除该脚本。

## 日区名称边界

`ui_language_tests --name-gaps` 验证旧式名称解码失败回退、双字节截断、UTF-8 标记、模型选择框首次显示和真实 PMX 控件显示；`--model-selectors` 单独验证点击前的名称、绑定项和已有选择保留；`--name-lookup-benchmark` 单独测量 40 万次有效名称查询的 CPU 耗时。

`installation_settings_tests.exe <新输出目录> --settings-window-locale` 在 C 和使用小数逗号的数字区域设置下，检查窗口配置 JSON 的六位小数写入和读取、溢出回退、非有限值默认标记，以及统一配置文件对未知字段和其他配置分节的保留。需要能切换到使用小数逗号的 CRT 区域设置，不改变系统设置。

在 Windows 11 和已安装 Windows SDK 的环境中，运行 `python tests/windows_locale_runner.py <ui_language_tests.exe> <新输出目录>`，为测试副本设置日区、中文、西文和 UTF-8 进程编码。脚本核对实际代码页并保存哈希与结果；不改变系统设置或正式程序清单。若系统不支持指定代码页，检查失败，不记为通过。保留这组回归，移除旧式名称兼容时再评估删除。记录见[日区名称边界修复](../docs/records/interface/languages.md#record-japanese-name-gaps)。

在命令末尾加 `selectors` 可单独运行模型选择框测试。使用 `python tests/windows_locale_runner.py <menu_language_tests.exe> <新输出目录> menu` 验证真实菜单资源，检查翻译项从灰色恢复可用且不改变勾选值。

## PMD 贴图选择模式回归

构建 `pmd_selection_render_tests` 目标。测试程序位于 `<build>/tests/pmd-selection/Release/MikuMikuDance.exe`，支持完整包与最小包。通过 `python tests/pmd_selection_fixtures.py <样例目录>` 生成原创 PMD。

参数依次为 PMD 的绝对路径、已存在的输出目录，以及可选的 `--hidden-default`、`--fixture`。`--fixture` 对生成器提供的模型启用双色像素断言；测试第三方素材时不传此参数。默认要求 `MMS_REPAIR_*` 私有桌面；`--hidden-default` 显式允许在默认桌面创建隐藏、不激活窗口。每次运行使用独立输出目录，程序保存 8 张 PNG 并输出 `SAMPLES` 行。

将输出保存为日志后，运行 `python tests/pmd_selection_fixtures.py --compare <参考日志> <重映射日志>`，可检查 8 个状态下的采样颜色完全一致。等价组为 `ordered` 与 `remapped`、`fallback-reference` 与 `missing` 或 `last`、`reverse-reference` 与 `reverse`、`shadow-ordered` 与 `shadow-remapped`。

MME 测试需在独立目录放入三个 MME DLL，日志必须显示 `PLUGINS mme=1 mmhack=1`。MMV 测试使用另一独立目录，日志必须显示 `mmv=1`。相关复现、验收及尚未确认的原报告范围见 [PMD toon 修复记录](../docs/records/rendering/materials.md#record-pmd-toon-selection-fix)。

## 阴影、录制预览和 MME 分配显示

`effect_file_watch_tests` 检查真实 Windows 目录通知，覆盖普通保存、原子替换、删除、重建及无关文件修改。它在传入路径后附加进程号生成临时目录，仅清理自己的夹具。CTest 名称为 `effect_file_watch_changes`。MME 固定阴影的专用缩放和 ray 源码改写已移除，相关源码适配测试也已删除。

`python tests/mme_emd_runner.py <mme_display_tests 的 MikuMikuDance.exe> <MME目录> <输出目录> --file-watch` 在四种语言路径下保存测试 FX，验证原生自动重载开关、实际重新编译和屏幕输出颜色。完整包与最小包均运行该模式。`viewport_scale_performance_runner.py --trace-targets --project-settings` 记录实际 StageNoRay、ray 在 100%、25%、25%、100% 预览下的绘制目标，检查 MME 固定阴影保持原尺寸、默认阴影随比例调整。`--no-file-watch` 仅用于关闭通知缓存的对照。实施范围和验证记录见 [MME 预览与自动重载](../docs/records/performance/preview.md#record-mme-preview-optimization)。

`display_compatibility_tests` 与 `display_compatibility_runner.py` 保留为回归测试。它们使用隐藏生产窗口和真实 MOV 录制，验证阴影精度滑条与数值同步、动态精度开关及偏好往返、菜单开关可双向操作、预览拖动和尺寸切换，以及导出分辨率和 PNG 帧内容。各轮写入新的输出目录。

`mme_display_tests` 是需本地 MME DLL 的隐藏集成测试，输出名为 `MikuMikuDance.exe`。将它和同一版本的 `d3d9.dll`、`MMEffect.dll`、`MMHack.dll` 放入独立测试目录。先运行 `python tests/mme_display_fixtures.py <输出目录>` 生成原创小模型，再分别传入 `bilingual.pmx --bilingual` 和 `alpha-order.pmx --alpha-order` 的绝对路径。前者验证实际列表像素、翻译开关和未改变的绑定文本；后者观测真正的 D3D 材质绘制顺序。测试不会保存输入模型，也不显示或激活窗口。保留这组测试；移除相应兼容行为时再评估删除。

`frame_benchmark` 和 `frame_benchmark_mme` 新增 `--adaptive-shadow 0|1` 与 `--dynamic-precision 0..9999`，JSON 记录实际贴图尺寸、精度值和阴影投影矩阵。后者通过真实滑条消息输入，检查面板刷新不会复位精度，也不会改变光源或阴影范围。验收数据与限制见 [阴影、预览与 MME 修复](../docs/records/rendering/shadows.md#record-shadow-preview-mme)。

阴影精度数值越小，采样越精细。近处细节层与远处覆盖层按深度连续混合，各精度档共用投影、比较阈值和过渡距离。默认关闭动态精度时，覆盖层回到 9.32 原版阴影范围盒：以相机目标为中心、边长 2/NativeShadowLateralScale(阴影范围,1)（默认 88.889 世界单位），场景更小时收窄到场景包围盒。一个盒子覆盖整幅画面，不随场景大小或大物体扩张，因此同数值滑条下人物大小场景的精度不变，大场景的覆盖精度等于原版人物尺度范围盒的精度。细节层的覆盖区取自当前摄像机画面：焦点深度经最终 view 变换得到，深度区间的厚度等于焦点平面上画面的世界对角线，因此拉近镜头或收窄视场会按比例缩小覆盖范围。

「动态精度」默认关闭。开启时取消范围限制，覆盖层按场景包围盒拟合，并以这个「去除范围限制」方案的需求作为调优基准：需求超过选定覆盖尺寸 2.5 倍时升一档，回落到 1.6 倍以下才回到选定档位，每帧最多移动一档，且尺寸永不低于滑条档位。需求与焦点深度成反比，因此最近处和远景都不会低于滑块位置精度。`native_shadow_tests` 验证全部 10000 个数值的分辨率顺序、斜面采样、层间混合、相机画面覆盖、范围盒上限，以及动态精度的反比需求、只升不降、迟滞和镜头往返收敛。`frame_benchmark` 的 JSON 记录 `detail_coverage_width`、`detail_texels_per_world_unit` 和实际 `resolution` 尺寸，可用于核对覆盖宽度和动态档位；`--adaptive-shadow 0|1` 控制该开关。

`frame_benchmark --verify-shadow-cycle` 可用于指定的 PMX 模型，需同时提供 `--throughput`、`--viewport`、`--self-shadow 1|2` 和 PNG 输出路径。它保存固定、禁用投影、动态低精度、动态高精度及恢复后的画面和深度贴图；禁用投影仅临时修改内存中的材质标志，不写入模型。真实模型验证记录见 [自阴影修复](../docs/records/rendering/shadows.md#record-native-shadow-coverage)。


## 普通编辑历史和备份通知回归

`legacy_pose_match_tests`、`legacy_model_paste_tests`、`legacy_bone_curve_history_tests` 使用真实未绑定入口，分别验证姿态／VPD 唯一匹配及准备故障、模型三族七种粘贴组合、自动插值邻键与 Free 范围伸缩。两个构建配置均保留；Free 和 Scale 仅在完整配置验收。内存预算扫描保留 before-image 失败不变及范围收尾失败标脏、Undo 恢复断言，不将普通登记当作整体原子事务。

`legacy_mme_save_checks` 由 `project_open_identity_runner.py` 复制到独立 EXE／data 目录，真实执行 PMM 保存和轮换，通过原创队列 mock 检查通知和同名 EMM 清理。它不加载第三方 MME，也不证明其效果分配或落盘完成。详细范围及后续关闭需求见[本批记录](../docs/records/abi-ordinary-edit-history-2026-10-19.md)。这些测试保留为回归；相关行为移除后再评估清理。

## 左右插件侧栏和布局恢复

`plugin_abi_tests --side-mount-only` 使用真实 Registry、NativeUi、INPUT 和小型共同历史夹具，验证左右列布局、命令调用、草稿、滚动、跨根实例失效及失败后直接重试。`--recovery-only` 使用真实 STATE 显隐发布失败构造单子控件暂停，检查 SUBTREE、DEPENDENTS 的接收和执行门禁。两项均加入默认 ABI 契约及 CTest，完整和原始兼容配置都可运行。

完整配置另提供 `side_mount_host_tests` 目标，并依赖原创 `mms_side_mount_host_probe` DLL。先将该 EXE 复制到全新目录，再运行 `side_mount_host_tests <probe DLL绝对路径> ordinary`；共同历史模式将末尾改为 `bound`，每次使用新的 EXE 目录。程序只在自己的目录创建 PLUGINS 包，遇到已有目录即拒绝，不覆盖或删除旧夹具。该目标不直接加入 CTest，避免默认执行向固定 EXE 目录反复写入。

实际宿主专项检查 Present 参数、覆盖层及控件边界、分隔线、两档 resize、浮动／全屏和移除恢复，并核对实际场景、键池及历史。它按同一 DPI 坐标系的 max-track 边界选择尺寸，仍要求精确客户区尺寸和最低拖拽余量。运行继承当前桌面，隐藏保护仅作用于自有顶层窗口，不发送全局鼠标或键盘输入；不作为私有桌面、肉眼无闪烁或真实 IME 验收。结果与边界见[本批记录](../docs/records/abi-side-mounts-2026-10-22.md)。

## 原属性自动刷新和历史发布信号

`plugin_abi_tests --property-refresh-only <property_refresh_probe.dll绝对路径>` 检查原属性 C ABI、分层 SDK、真实 NativeUi 和单独 DLL 的 Manager 消息派发。它覆盖后台通知合并、显式绑定优先、容量停泊、引用失效、只读因果、草稿及停止保活，不开放普通 `mms.edit`。省略 DLL 参数时只运行 SDK 与队列、NativeUi 夹具；默认 ABI 契约包含这些模块，真实 DLL 另有 CTest `ui_property_refresh_runtime`。

`--property-refresh-recovery-only` 单独验证运行中目标变为零宽后的自动恢复，并区别提供者自身的 `NOT_READY`，不会触发整个默认套件。完整配置的 `native_edit_history_tests --property-history-signal-only` 只运行真实共同历史信号及无分配发布专项，不进入默认鼠标路径；CTest 名称为 `native_property_history_publication`。

所有窗口消息只发送给夹具自身。原属性服务参考见 [SDK](../sdk/mms/property-refresh.md)，实际验证及失败记录见[本批记录](../docs/records/abi-property-refresh-2026-10-22.md)。

## 烘焙安装目录专项

`mesh_bake_cache_tests.exe` 的默认参数必须是绝对且不存在的夹具目录，不能再覆盖旧证据。CTest 使用 `run_mesh_bake_cache.cmake` 自动复制 EXE 到新的安装目录，并将临时环境和输出留在该次证据目录。

新增完整专项使用 `--installation-storage <全新绝对输出目录> <第二复制EXE绝对路径>`。两份复制 EXE 必须位于不同目录，目录中均有 `mesh-cache-test-installation.txt`，内容精确为 ASCII `MMS mesh cache test installation v1` 加 LF。第一份安装运行前不能已有 `data`。专项自行启动隐藏子进程，核对同安装私有会话、跨安装根目录、文件占位失败、源文件删除、保存快照和外来文件保护。`--storage-peer` 仅由专项父进程调用。

`alembic_export_tests` 使用 `<全新绝对输出目录> storage` 运行真实 D3D 专项。复制安装运行前不能已有 `data`，输出的父目录必须存在，运行继承 `Default` 桌面。该模式独立检查生产 `.partial` 的实际位置、成功与取消清理、内部目录阻塞、旧缓存保留及显式 ABC 输出，不进入默认对话框或视觉检查。

专项及运行限制见[烘焙目录验收记录](../docs/records/abi-mesh-data-2026-10-23.md)。移除这些存储入口或用等效的真实文件生命周期回归替代后，才能移除本组测试。

## 编码器探测安装目录专项

`mf_h264_startup_tests.exe --probe-storage <绝对新输出目录>` 验证真实探测路径、目录失败、普通清理及 SEH 安全放弃。先将 EXE 复制到无 `data` 的独立安装目录，并创建 `encoder-probe-test-installation.txt`，内容必须为 UTF-8 无 BOM、LF 结尾的 `MMS encoder probe test installation v1\n`。输出目录必须尚不存在、父目录存在且与安装目录分离。不要直接在用户安装中运行。

专项仅替换当前进程的 Writer 工厂，不实例化厂商编码器。正常关闭使用受控 COM 对象，异常采用注入 SEH，不代表真实 AMD 或编码成功。默认无参数入口仍运行原启动回归。本组为保留型回归；移除生产探测入口或已有等效的实际路径及清理验证后才能删除。实际证据及限制见[验收记录](../docs/records/abi-encoder-data-2026-10-23.md)。

## MME 快照安装目录专项

完整配置隐藏宿主 `MikuMikuDance.exe <绝对新输出目录> mme-storage` 必须从无 `data` 的独立复制安装运行。安装内需有 `mme-snapshot-test-installation.txt`，精确无 BOM、LF 内容为 `MMS MME snapshot test installation v1\n`。不得复制或加载 MME、MMHack、MMV；输出目录必须不存在且父目录存在。运行继承 Default 桌面，只隐藏和控制自身窗口。

该模式执行生产快照目录和文件流程、INI 编辑与注册绘制，通知接收边界由测试控制。只伪装当前线程最初两次模块门禁，之后全部恢复真实查询结果。覆盖原自动保存状态、独立快照、旧文件保留及三类失败，不证明第三方插件消费、相对路径或视觉效果。测试保留证据文件，不递归清理。本组为保留型回归；生产入口移除或有等效真实文件与通知顺序回归后才能删除。详见[验收记录](../docs/records/abi-mme-data-2026-10-23.md)。

## 手动编号保存专项

`plugin_abi_tests --version-storage-only` 检查串 1 和数字轮转、三成员配对、锁与恢复；仅操作进程专属临时目录，保留文件供复查。恢复入口同时检查空记录路径、目录和独占句柄，以及活动和历史工程拒绝悬空或有效的恢复日志链接；原始兼容发布不得绕过悬空日志。测试机无文件符号链接权限时只跳过链接子项。`project_save_export_tests <独立输出目录> --numbered-only` 使用自有隐藏窗口实际保存并重开编号工程，适合原始配置，避免运行该配置禁用的最近工程断言。两者仍需复制 EXE 到独立安装、空 PLUGINS、受控 TEMP 和 Default 桌面。中央设置和三语言对话框沿用 autosave 专项。证据和未覆盖范围见[编号保存记录](../docs/records/abi-numbered-save-2026-10-23.md)。

`plugin_abi_tests --version-original-cleanup-crash-only` 单独验证无 EMM、无插件旁车的原始 schema3 前滚恢复。实际发布者在新 PMM 改名后被终止，随后实际恢复进程在删除重复暂存且关闭文件句柄后被终止。恢复日志原字节须保留；两个新进程各恢复两次，检查当前、1、11 代 PMM 字节不变、111 代不存在，且暂存与日志均清理。该专项也包含在 `--version-storage-crash-only` 中；只验证文件级进程中断，不替代可见工程重开或断电验收。
