# 测试与验收

## 后台窗口测试

普通 MMS 可通过命令行参数选择测试窗口模式。可与 `--dx9`、`--dx12` 和工程路径一起使用。

| 模式 | 启动行为 | 适用场景 |
| --- | --- | --- |
| `--test-ui=hidden` | 隐藏主窗口，主 UI 线程拒绝激活和键盘焦点请求 | 使用窗口消息或插件 API 的自动化测试 |
| `--test-ui=taskbar` | 最小化到任务栏，主 UI 线程拒绝激活和键盘焦点请求 | 本机允许保留任务栏窗口的测试 |
| `--test-ui=isolated` | 在独立的非输入桌面运行完整界面，主窗口与插件工作线程共享该桌面 | 文件选择、模态对话框、第三方插件界面和窗口布局 |

直接运行 `MikuMikuStudio.exe --test-ui=isolated` 即可。启动进程创建独立桌面，等待实际 MMS 子进程并传回退出码。终止启动进程时，Windows 作业对象会回收其子进程。已有独立桌面的自动化运行器可通过 `tests/private_ui_desktop.py` 取得实际窗口的进程 ID、主线程 ID 和桌面名，并传入 `--test-desktop=<桌面名>` 核对归属。宿主在创建界面前同时核对主线程和新线程；桌面不符时返回 87。测试始终通过指定桌面上的窗口句柄发送消息。

测试只涉及插件启动、窗口或退出时，可在启动宿主的环境中设置 `MMS_TEST_DISABLE_IME=1`。宿主核实 `--test-ui=isolated` 的桌面后，在创建首个窗口前关闭当前 UI 线程的输入法。Windows 文本服务仍可能在销毁窗口或释放 COM 时等待。验证正常退出时，需等到实际宿主进程返回退出码 0。若已超时，请保留 trace 和等待栈。验证输入法组合文本时请使用默认环境。

在 Windows 10 及以上，使用 `tests/private_ui_desktop.py` 的 Python 测试可在运行器环境中将 `MMS_TEST_TEXT_SERVICE_DIR` 设为本次取证目录（需安装 `pywin32`）。每个非输入桌面会先启动专用文本服务助手，核对其进程、线程、桌面及初始化回执，再启动被测程序。原有用例仍需通过 `WM_CLOSE` 关闭 MMS 并核实其实际退出码。

每次会话的 `session.json` 记录助手退出方式 `graceful` 或 `job_termination`。助手收到停止请求后若仍在等待系统文本服务，运行器通过助手专属的 Windows 作业对象回收它，并检查作业活动进程归零、独立桌面已释放。`helper_exit` 是助手退出码，MMS 的退出回执见各用例报告。

在独立桌面验证原版 MME 的静止图像导出时，可在该次测试的环境中设置 `MMS_TEST_CLASSIC_DX9_EXPORT=1`，以 `--test-ui=isolated --dx9` 启动。宿主优先走常规设备创建。WDDM 拒绝创建且原版 MME 已加载时，MMDFacade 才启用经典 D3D9 备用设备。效果回调和窗口均在私有桌面，设备创建线程在输入桌面上禁止创建和激活窗口。渲染与读回使用私有桌面的隐藏交换链。查看 trace 中的 `lastPresent`、`presents` 及资源释放计数；驱动报告遮挡时，静止图像只验证 GPU 渲染和导出。

构建 `isolated_classic_device_probe` 后，运行 `python tests/plugins/run_isolated_classic_device_probe.py <探针.exe> <输出目录>` 可验证两次经典设备创建与释放、Reset 前后的 MANAGED 纹理和像素，并核查输入桌面窗口。

即使调用进程已经在非输入桌面，单独传入 `--test-ui=isolated` 也会创建新的私有桌面和受作业对象管理的子进程。要在运行器创建的桌面上直接执行 MMS，须显式传入 `--test-desktop=<桌面名>`。嵌套启动的[旧版对照](../../build/background-fatal-20261124/nested-main-final-old/verification.json)和[新版回归](../../build/background-fatal-20261124/nested-main-final-new/verification.json)按 EXE 路径核对主窗口的进程与桌面。

自建桌面的运行器通过 `GetUserObjectInformationW(UOI_IO)` 确认桌面未接收输入后，启动隔离宿主时应省略 `STARTF_USESHOWWINDOW`。传入 `SW_HIDE` 会使先于主窗口创建的插件对话框也被隐藏。

在隔离桌面验证 `dx12mmepatch` 时，常规 D3D9On12 创建失败后，宿主会尝试系统的 `Direct3DCreate9On12Ex`。测试应检查启动日志中的 `MME_BACKEND D3D12 active via D3D9On12`，该记录表示宿主已从实际设备取得底层 D3D12 设备。[设备创建](../../src/render/d3d_init.cpp) · [真实 MMEffect 双模型回归](../../build/model-mme-history-20261128/release-on12/mme-model-dcjipqvv/result.json)

在 `hidden` 和 `taskbar` 模式下，宿主将启动错误及致命错误写入诊断日志。窗口控件或 D3D 创建设备失败返回 1，进入 `runtime_log::Fatal` 的启动失败返回 `0xE0000004`。日志默认位于程序旁的 `cache/logs/error-*.log`，也支持设置中的诊断目录。需要观察错误框、文件选择器或第三方插件界面时使用 `isolated`。

`tests/plugins/run_background_fatal_probe.py` 在非输入桌面启动这两种本地模式，检查错误框、进程退出码及实际写出的报告。缺回调的测试 DLL 走真实的 MME 引导失败路径。普通 D3D9 设备能否在非输入桌面创建取决于设备和驱动。错误早于窗口创建时，报告的 `observedDesktop` 为 `null`，`requestedDesktop` 记录已核验并传给进程的私有桌面。

`tests/plugins/run_project_sync_probe.py` 默认在独立桌面验证插件同步保存。指定 `--background-project <工程.pmm>` 后，运行器在当前桌面用工程副本执行无模态测试，全程隐藏主窗口。允许显示任务栏按钮的机器可为本次运行额外指定 `--local-window taskbar`。测试记录包含实际桌面和运行模式。使用 `--host-checks` 时需传入隐藏测试宿主 `sidebar_resize_tests.exe`，可验证复制、捕获失败和崩溃备份入口。

`tests/plugins/run_isolated_ui_probe.py` 验证从当前输入桌面直接启动、插件新线程的模态窗口、子进程退出码、取消回收和桌面名不匹配。可用 `--exe <Release/MikuMikuStudio.exe> --data <Release/data> --plugin <lifecycle 测试 DLL> --output <新目录>` 运行。

运行器在输出目录生成 `verification.json`。`completed` 表示整次验收通过，`passed` 列出已通过的步骤。正常关闭必须取得启动器和窗口子进程各自的退出码 0；取消用例记录两个进程各自的实际退出码。运行期间发生超时或错误时，`current` 保留失败步骤、所处阶段和已知进程 ID，进程以非零状态结束。

独立桌面上的传统 D3D9 设备创建失败时，宿主会尝试同一适配器的 D3D9Ex，并在 trace 中记录结果。使用内置 MMDFacade 加载原版 MME 时，回退设备也通过 Facade 创建，以便 MME 获取场景和设备回调。外置旧桥需要提供对应工厂入口才能使用这条回退路径。

给 `run_isolated_ui_probe.py` 追加 `--mme <原版 MMEffect.dll>` 可验证加载真实 MME 时的主窗口、插件工作线程对话框、取消回收及错误桌面退出码。运行器从 `--exe` 同目录复制 `MMDFacade.dll`。`tests/plugins/run_pmd_material_names_probe.py` 可在私有桌面导入 PMD，查看原版 MMEffect 效果分配窗口的材质行，并在新进程重开 PMM 后复核。

`tests/plugins/run_geometry_probe.py <sidebar_resize_tests.exe> <新目录>` 为每个模型及附件用例创建私有桌面。夹具在创建窗口和设备前核对桌面名与输入状态，报告记录实际窗口所属的桌面。`tests/plugins/run_texture_metadata_probe.py` 通过普通 MMS 入口验证纹理重载和快照租约。追加 `--texture-images` 可检验 1.1 读取的每个像素及映射生命周期，追加 `--native-dx12` 可同时核对原生 DX12 的首帧呈现。

按改动涉及的功能选择测试目标。完整清单、构建选项和运行器用法以 [tests/README.md](../../tests/README.md) 为准。

纹理运行器的 `--project-fixture <texture.pmm>` 使用本探针之前保存的单模型 PMM 副本，重定位其中的模型路径，通过启动参数打开并通过文件拖放消息重开。`--local-window hidden` 只接受这条路径与 `--texture-images` 组合，检查各阶段本进程的可见窗口、激活窗口和焦点。含第三方界面或模态框的用例使用默认的独立桌面。报告分别记录内容断言和正常退出耗时，`--shutdown-timeout <秒>` 默认为 120，超过限时会使整次运行失败。

1. 确认构建档、编译配置与所需测试开关。
2. 显式构建相关测试目标。部分测试使用 `EXCLUDE_FROM_ALL`，普通构建不会生成它们。
3. 使用测试说明中的运行器或 CTest 名称执行检查。
4. 保存命令、退出码、日志和实际测试程序的哈希。

可先列出当前构建配置已登记的测试：

```powershell
ctest --test-dir build -C Release -N
```

`full` 与 `mmd932` 的功能范围不同。共同实现的改动分别验证两档；最小包不包含的功能不能直接套用完整包测试结论。MME 检查还须确认实际载入的 DLL、效果分配和输出画面。

性能测量与正确性测试分别记录。后台或隐藏窗口运行仍需完成正常渲染工作，不能把最小化节流算作提速。方法见[帧基准](benchmarks.md)，结果查阅[专题记录](../records/README.md)。

原版行为的静态核验见[原版二进制核验记录](../records/development/reference-audit.md)。其中的地址、哈希和临时探针只适用于注明的版本，不作为通用运行命令。

原生 DX12 的 GPU 诊断可在启动进程前显式设置 `MMS_DX12_GPU_TIMING=1` 和 `MMS_DX12_GPU_CAPTURE=<本轮输出目录>`，读取完成栅栏后的场景颜色。需要核对含 HUD 的最终显示时，再设置 `MMS_DX12_GPU_CAPTURE_DISPLAY=1`。原场景文件保持原样，额外输出同一序号的 `.display.bmp` 与 `.display.json`。未设置该开关时不额外复制或保存最终显示。

显示元数据的 `windowFrame`、`windowScene`、`sceneInDisplay` 与复制尺寸均保存自对应帧，不能用调整窗口后的当前矩形解释旧帧。与 DX9 的当前目标比较时，应按 `sceneInDisplay` 取同范围视口并保留完整原图。场景颜色与含 HUD 的最终目标分别验收；启用逐帧回读和写盘的结果不能用作正常渲染性能数据。此入口仍配合非输入独立桌面运行。
