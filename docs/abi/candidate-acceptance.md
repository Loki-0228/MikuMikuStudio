# 候选版验收表

[开发与验收目标](goal.md) · [功能总览](README.md) · [优先级](execution-priorities.md) · 十组日常流程记录（本地证据，未随本文发布）

### 2026-12-05　F1-R3 日常替代验收

**F1-R3 正式达到「日常可替代 main」的放行条件。** 验收表中的十组日常流程均已闭合。同工程前台对照覆盖两版共有的渲染设置。FXAA／TAA 加标准排序仍列为 11-30 main 的功能限制，双版基线使用双 MEIKO。十组放行收据（本地证据 `build/candidate-f1-r3-20261205/daily-replacement-assessment.json`，未随本文发布） · 冻结候选包（本地证据 `build/candidate-f1-r3-20261205/verification.json`，未随本文发布）

最后一项是原版 MMD 9.32 → F1-R3 的 VMD 回导。冻结宿主在非输入私有桌面通过文件选择器，将原版重导出的两份 VMD 分别载入两个 MEIKO 槽位。两份均载入后，逐槽定位第 12 帧并重导。槽 1 的中心骨骼位移为 `(2, 0, 0)`、眨眼权重为 `0.2`，槽 2 为 `(7, 0, 0)`、`0.7`。两槽同名轨道各自保留，宿主 PID 13008 经系统句柄 `GetExitCodeProcess` 确认自然退出 0。此前两次审批超时均发生在创建进程前，原记录保留。原版导入与重导（本地证据 `build/candidate-f1-r3-20261205/MAIN-FORMAT/receipt.json`，未随本文发布） · R3 实机回导（本地证据 `build/candidate-f1-r3-20261205/MAIN-FORMAT/reverse-return-02/receipt.json`，未随本文发布） · 独立文件核验（本地证据 `build/candidate-f1-r3-20261205/MAIN-FORMAT/reverse-return-02/audit.json`，未随本文发布） · 此前启动记录（本地证据 `build/candidate-f1-r3-20261205/MAIN-FORMAT/reverse-return-01/receipt.json`，未随本文发布）

双 MEIKO 同工程前台画面对照通过。11-30 main 与 F1-R3 分别在独占前台连续切换自阴影 1 → 关 → 2 → 1，再关闭并恢复原版 AA，共取得 6 对原始画面。两版使用同一份 PMM 与模型贴图，均为 D3D9、CPU 蒙皮、增强排序关闭。固定第 0 帧、相机距离 45、FOV 30，可见场景 2300×1292。两个模型槽均显示且第 0 帧姿态重合。每张画面均有同一宿主截图前后的成功 Present 及前台归属记录。main PID 24400、R3 PID 14388 均经系统句柄核验自然退出 0。逐拍收据（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/meiko-pair-01/receipt.json`，未随本文发布） · 六组画面及差分图（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/meiko-pair-01/analysis-01/pair-overview.png`，未随本文发布）

| 操作 | 11-30 main | F1-R3 |
| --- | ---: | ---: |
| 自阴影 1 → 关，场景变化像素 | 160,821 | 160,484 |
| 自阴影模式 1 与 2，场景变化像素 | 9,565 | 10,550 |
| 自阴影恢复至 1，与起始图的差异像素 | 61 | 59 |
| 原版 AA 开 → 关，场景变化像素 | 158,173 | 161,146 |
| 原版 AA 恢复，与关闭前的差异像素 | 69 | 128 |

阴影恢复的 61／59 个像素，全部落在各版本此前 8 张同设置实拍图对应像素的通道范围内。AA 恢复的最大单通道差为 6／36（满量程 255）。跨版六组中，人物与地面投影构图一致，最明显的差别是右下局部变换控件在 main 场景内、在 R3 下方黑边；面部与轮廓也有局部像素差。未遮罩的整个场景有 35,235–44,554 个差异像素，平均每通道绝对差为 0.958–0.983／255。原始尺寸逐像素统计（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/meiko-pair-01/analysis-01/comparison.json`，未随本文发布） · 恢复时的静帧波动（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/meiko-pair-01/analysis-01/restore-stability.json`，未随本文发布）

R3 合入时间轴缩放重绘和曲线配色修复，发行包 SHA-256 为 `af9952c708bfd6b08768bc8342f1d979f11527bc6a02e53f20d0c6ae42c50a12`。候选侧已补齐八种 AA、三种透明排序和效果自阴影 1 → 0 → 2 → 1 的画面与读回。候选导出的两份模型 VMD 也已经原版 MMD 9.32 分别导入并重新导出核对。候选冻结（本地证据 `build/candidate-f1-r3-20261205/verification.json`，未随本文发布） · 渲染设置与画面（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/receipt.json`，未随本文发布） · 原版互导（本地证据 `build/candidate-f1-r3-20261205/MAIN-FORMAT/receipt.json`，未随本文发布）

实时性能沿用 11-30 精简版 main。Stage 副本缩短映射名后，有 46 个带非零权重的条目无法与模型原名等价匹配。按卡 D 允许使用其他共同工程的口径，两版改用同一份双 MEIKO 工程，PMM SHA-256 为 `1685582ff430b897734f8c12e6f2bf74eb39ff42b7d2aab0aceb212f7faf20bc`。实测 main 的原版 AA 可用，增强排序固定关闭。按用户确认，FXAA＋标准排序、TAA＋标准排序两组记录为基线功能阻塞。Stage 映射核验（本地证据 `build/candidate-f1-r3-20261205/ABBA/inputs/receipt.json`，未随本文发布） · 双 MEIKO 输入（本地证据 `build/candidate-f1-r3-20261205/ABBA/fallback/receipt.json`，未随本文发布） · 两侧菜单实测（本地证据 `build/candidate-f1-r3-20261205/ABBA/menu-admission/receipt.json`，未随本文发布）

首次全屏正式采样时，阴影关闭的两个 main 样本因失焦作废，均记录到 1,561 次成功 Present。第二次退出全屏时帧号从 0 变为 −1，自阴影单选从关闭变为模式 1，相机七项读数和 FOV 均保持原值。两次预热均为 15 秒、计时均为 25 秒，两个进程经系统句柄确认自然退出 0。本轮完整有效 ABBA 为 0 块。全屏尺寸与单交换链预检（本地证据 `build/candidate-f1-r3-20261205/ABBA/fullscreen-preflight-02/receipt.json`，未随本文发布） · 正式采样（本地证据 `build/candidate-f1-r3-20261205/ABBA/fullscreen-session05.json`，未随本文发布） · 失焦记录与原始 ETL 复算（本地证据 `build/candidate-f1-r3-20261205/ABBA/invalid-leg-diagnostics/receipt.json`，未随本文发布）

**两项可比性能场景均通过。** 双 MEIKO、D3D9、CPU 蒙皮、原版 AA、排序关闭的共同负载完成 4 个有效 ABBA 块，共 16/16 腿。阴影关闭和开启各有两块有效样本；四块的 R3 中位帧间隔比 main 高 7.7%–8.1%，p95 低 14.7%–34.3%。两种阴影状态均未触发预登记的持续退步阈值。11-30 main 的两项 AA／排序功能阻塞仍按前述口径登记。正式性能总收据（本地证据 `build/candidate-f1-r3-20261205/ABBA/receipt.json`，未随本文发布） · 原始帧间隔独立复算（本地证据 `build/candidate-f1-r3-20261205/ABBA/fullscreen-shadow-complete.json`，未随本文发布） · 前次 12 腿收据（本地证据 `build/candidate-f1-r3-20261205/ABBA/receipt-through-session08.json`，未随本文发布）

下表每格按 11-30 main／F1-R3 排列。成功 Present 为该块同版本两腿之和，帧间隔为各腿独立计算后取均值。两版都是 RTX 4070 Laptop GPU、全屏可见场景 2300×1292、固定第 0 帧与 FOV 30，每腿预热 15 秒、计时 25 秒。

| 自阴影 | ABBA 块 | 成功 Present | 中位（ms） | p95（ms） | p99（ms） | R3 中位变化 | R3 p95 变化 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 关 | 1 | 3,122／3,002 | 15.46／16.70 | 30.05／25.01 | 31.27／27.37 | +8.0% | −16.8% |
| 关 | 2 | 3,120／3,003 | 15.45／16.69 | 30.10／25.68 | 31.27／27.29 | +8.1% | −14.7% |
| 开（模式 1） | 1 | 3,118／3,003 | 15.44／16.69 | 30.00／24.70 | 31.22／26.85 | +8.1% | −17.7% |
| 开（模式 1） | 2 | 3,123／3,004 | 15.47／16.66 | 30.20／19.85 | 31.21／25.08 | +7.7% | −34.3% |

阴影开启的第二块有两次未通过采样检查。第一次在计时开始后 0.34 ms 收到一条缺少调用起点的 Present 返回。重采时按授权在预热最后一秒开启 ETW，第三腿的 1,502 次成功 Present 配对完整，但 Windows 前台转到其他进程，300 次轮询记录到失焦。时段结束前的下一次尝试只完成一腿，未拼入其他块。此次三个采样会话共启动 25 个宿主，全部经系统进程句柄确认自然退出 0。首次失配（本地证据 `build/candidate-f1-r3-20261205/ABBA/session-07/native-msaa-shadow-on-b2-r1-3B/sample/leg.json`，未随本文发布） · ETW 提前开启的登记（本地证据 `build/candidate-f1-r3-20261205/ABBA/session08-collection-registration.json`，未随本文发布） · 重采失焦轨迹（本地证据 `build/candidate-f1-r3-20261205/ABBA/session-08/native-msaa-shadow-on-b2-r1-3B/sample/leg.json`，未随本文发布） · 最后一次尝试（本地证据 `build/candidate-f1-r3-20261205/ABBA/session-08/receipt.json`，未随本文发布）

最终续测保留了因失焦作废的首轮记录，随后在新会话连续完成 A、B、B、A。预热末秒开启 ETW，四腿计时段各使用一条交换链，共记录 6,127 次成功 Present。此次续测的 6 个性能宿主均经系统进程句柄确认自然退出 0。阴影开启两块之间，R3 的中位帧间隔相差 0.031 ms，p95 相差 4.854 ms。main 的对应块间差为 0.026 ms 和 0.196 ms。最后四腿与进程收据（本地证据 `build/candidate-f1-r3-20261205/ABBA/session-10/receipt.json`，未随本文发布） · 首轮失焦留档（本地证据 `build/candidate-f1-r3-20261205/ABBA/session-09/receipt.json`，未随本文发布）

**Stage 作为双版基线已退役，此处保留其加载限制与原始现场。** 11-30 main 打开原始 Stage 和仅将 69 项资源路径重定位为 ASCII 的副本时，都在加载阶段报告 CP932 字符或字段长度超限。错误窗出现时模型与附件计数均为 0。首个超限字段为第二个模型 `ray_controller.pmx` 的 PMM 表情映射 `DispersionRadius`，长度为 16 字节，成品读取上限为 15 字节。候选侧已有 61 个模型、8 个附件的 Stage 画面，卡 B 收据逐项标明 R2 和 R3 的采集来源。两次初试的诊断窗控件枚举遇到 Win32 1421，修正驱动后已分别复核，两种输入得到相同错误。四个 Stage 宿主均经系统句柄确认自然退出 0。双输入复核与候选画面来源（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/stage-pair-01/receipt.json`，未随本文发布） · 原始工程错误窗（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/stage-pair-01/main-original-02/stage-dialog.png`，未随本文发布） · 短路径副本错误窗（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/stage-pair-01/main-mapped-02/stage-dialog.png`，未随本文发布）

### 2026-12-05　F1-R2 部署复测

**R2 已按用户要求停测，尚未放行。** 原生 AA 八项和透明排序标准已取得同设置前台截图及 1920×1080 静帧。排序最高因失焦作废，排序关闭尚未运行。效果模式 2 导出后相机距离从 57.10 变为 51.10，该拍排除，效果恢复模式 1 尚未运行。渲染关口七个宿主均经句柄确认自然退出 0。R2 格式互导完成受控样品准备，三个前台进程尚未启动。停测收据（本地证据 `build/candidate-f1-r2-20261205/STOPPED.json`，未随本文发布）

R2 从 F1 原包仅移除发行根目录的 `d3dx9_43.dll` 和 `d3dcompiler_43.dll`，两件仍随 `redist/` 发行。78 个其余载荷逐件与 F1 相同。宿主和 DXFX12 的 SHA-256 仍为 `accf9f5004c5ea79c246a7d0786011d6ec053c5d74b4643375a7a23c78b7b243` 和 `13879a21624cba4282902544c0b079645c54618dd450931a619d2dd070f21bdb`。R2 压缩包 SHA-256 为 `e41c340197b2acfd532fab5ba456c29faef3ce90156fd877a7794980b6831880`。新包（本地证据 `build/candidate-f1-r2-20261205/MikuMikuStudio-F1-R2-full-x64-ffc3d06-91b526f.zip`，未随本文发布） · 发行清单（本地证据 `build/candidate-f1-r2-20261205/MANIFEST.sha256`，未随本文发布） · 部署差异（本地证据 `build/candidate-f1-r2-20261205/package-diff.json`，未随本文发布）

| 前台流程 | R2 实测 |
| --- | --- |
| MAIN-CURVE | 通过。PID 46264 完成骨骼和表情键与手柄的前台拖动、适配选区和保存。PID 40180 独立重开验证。16 张屏幕取图，两条曲线均恢复，两进程退出 0。曲线收据（本地证据 `build/candidate-f1-r2-20261205/MAIN-CURVE/receipt.json`，未随本文发布） |
| MAIN-DIALOG | 未通过。缩放弹窗、分隔栏、长名及插值框通过。Windows 100% 下应用从 200% 降至 150% 后，客户区第 371、372 列各有 330 行随缩放方向变化，完整重绘后仍然存在。100% 和 200% 的正式宿主退出 0。布局与像素收据（本地证据 `build/candidate-f1-r2-20261205/MAIN-DIALOG/receipt.json`，未随本文发布） |
| MAIN-RENDER | 已验证 R2 的真实 DXFX12 加载与阴影关闭时的效果保活。原生模式 1 的起止两份 1920×1080 静帧逐字节相同。固定键相机距离 57.10、FOV 48 时，关闭原生自阴影，MME 画面仍保留窗光、地面纹理等效果，与同设置的原生图有 2,038,031 个像素至少一通道差值大于 2。指定 11-30 main 无法加载同一 Stage，ABBA 仍无有效腿。系统模块路径及哈希（本地证据 `build/candidate-f1-r2-20261205/MAIN-RENDER/effect-02/module-observations.json`，未随本文发布） · 关闭阴影的 MME 实图（本地证据 `build/candidate-f1-r2-20261205/MAIN-RENDER/effect-02/02-shadow-0-1920.png`，未随本文发布） · 同设置原生实图（本地证据 `build/candidate-f1-r2-20261205/MAIN-RENDER/native-shadow-01/02-shadow-0-1920.png`，未随本文发布） |

时间轴绘制与曲线配色各自从 `ffc3d06` 建立独立验证版本。时间轴修复将分隔条的填充范围对齐到按应用比例缩放的标尺边缘。在 Windows 100% 和 200% 的真实前台逐像素验证升、降至相同应用比例，原残影列及相邻列差异均为零，末帧键和滚动条操作通过。配色版本使用相邻的五帧竖线色与当前帧线色绘制插值窗连接线和手柄，真实宿主深浅两套配色均可区分。F1 和 R2 的宿主均使用原冻结成品。时间轴修复与进程收据（本地证据 `build/timeline-scale-20261205/verification.json`，未随本文发布） · 真实宿主配色收据（本地证据 `build/palette-proof/verification.json`，未随本文发布）

### 2026-12-05　F1 冻结候选与前台验收

F1 使用宿主 `ffc3d06` 与 DXFX12 `91b526f` 已验收的 x64 Release 成品组包。包内 80 个发行文件已按清单复核，ZIP SHA-256 为 `36042d29682028db860aa545bd9f467dcef3143bb6c0136df27c61c4dacf684b`。宿主为 `accf9f5004c5ea79c246a7d0786011d6ec053c5d74b4643375a7a23c78b7b243`，插件为 `13879a21624cba4282902544c0b079645c54618dd450931a619d2dd070f21bdb`。11-30 main 压缩包与包内 EXE 均已复核。当前工作树的 11 个未验收改动未参与构建。候选包（本地证据 `build/candidate-f1-20261205/MikuMikuStudio-F1-full-x64-ffc3d06-91b526f.zip`，未随本文发布） · 发行清单（本地证据 `build/candidate-f1-20261205/MANIFEST.sha256`，未随本文发布） · 冻结输入（本地证据 `build/candidate-f1-20261205/freeze.json`，未随本文发布）

本轮起按用户指定，MAIN-RENDER 的视觉与性能基线改用 Stage 的 `s1.pmm`，SHA-256 为 `92ae89c55e78558e42cee5f232a238b7d09ff00c4ace211391c98601c8002de7`。两侧工程副本字节一致，固定资源清单含 515 件，显式效果配置为 `Stage.emm`。下文旧 `Review.pmm` 的哈希和实测属于历史记录。两块有效 ABBA 均达到同一阈值时判持续退步：中位帧间隔相对增长至少 10% 且绝对增长至少 1 ms，或 p95 相对增长至少 20% 且绝对增长至少 3 ms。失焦和遮挡样本留存并作废，重采整块。Stage 输入与相机（本地证据 `build/candidate-f1-20261205/fixtures/stage/receipt.json`，未随本文发布） · 采样前登记的规则（本地证据 `build/candidate-f1-20261205/MAIN-RENDER/protocol.json`，未随本文发布）

G1D 登记的 24 个输入有 23 个与宿主提交相符。唯一差异 `tests/mme_display_tests.cpp` 用于独立测试 EXE。75 份 SDK 头文件、卡 7 的 8 个登记输入及此次发行的宿主与插件哈希均匹配。提交与归档输入逐项对照（本地证据 `build/candidate-f1-20261205/evidence/commit-inputs.json`，未随本文发布）

Stage 原件引用外部绝对路径。运行副本只把 PMM 中 69 个对象路径及 EMM 里的对应路径换到冻结的资源镜像。替换可逐字节逆转，61 个模型、8 个附件、相机和键数据一致。两侧实际使用相同的 PMM `fb848885b1bc02b5fec04a772190033f3a6afe7650831a3b1c0d75863aba500f` 及 EMM `d2e2c5d506635c2fbc5192670bae328583366275d34b685bbb178f84c22457cc`。运行副本、重定位及还原校验（本地证据 `build/candidate-f1-20261205/fixtures/stage/runtime/receipt.json`，未随本文发布）

**F1 原包未达到「日常可替代 main」的放行条件。** 原版 MMD 9.32 在加载第一个受控 PMX 时以 `0xC0000374` 退出，按停卡条件结束前台验收。53 条宿主进程记录中有 51 次退出 0，另有一次启动诊断由驱动终止并返回 1，以及上述原版崩溃。本机 WER 和 CrashDumps 未留下匹配的故障模块或调用栈。四项总收据（本地证据 `build/candidate-f1-20261205/verification.json`，未随本文发布） · 原版停卡与日志查询（本地证据 `build/candidate-f1-20261205/MAIN-FORMAT/stop-evidence.json`，未随本文发布）

来源复核中，开始时记录的 11 个工作树文件逐一匹配原哈希，75 个 SDK 头文件与 G1D 一致。验收期间工作树另出现 5 个已修改文件，均未用于构建或组包，路径见总收据的 `workingTreeAudit`。

| 前台流程 | F1 实测 |
| --- | --- |
| MAIN-CURVE | 通过。骨骼和表情键均从第 12 帧拖到第 9 帧，所得控制点分别为 `32/45/107/107` 和 `54/67/85/85`。适配两键选区、关闭再打开编辑器以及独立进程重开 PMM 后，各曲线的 10 个采样位置均一致。写入和重开宿主的系统退出码均为 0。原包深色主题下的小窗黑色连接线难以辨识，另立配色修复。逐轨读回与截图（本地证据 `build/candidate-f1-20261205/MAIN-CURVE/receipt.json`，未随本文发布） · 原包插值窗局部（本地证据 `build/candidate-f1-20261205/evidence/bezier-before-crop.png`，未随本文发布） |
| MAIN-DIALOG | **未通过。** 两档 Windows 缩放下均完成分隔栏往返、应用内缩放确认和取消。发现可复现的时间轴右缘残影。Windows 100% 时，应用从 125% 升至 150% 和从 200% 降至 150% 得到相同的控件位置。全重绘后，客户区第 371、372 列在顶部 600 行中各有 495 个像素随先前比例改变。末帧按钮完整，细带位于按钮和灰色分隔条之间。在 Windows 200% 下从 150% 降到 125% 也有残影。8 个正式宿主自然退出码均为 0，Windows 显示缩放已恢复 175%。完整收据（本地证据 `build/candidate-f1-20261205/MAIN-DIALOG/receipt.json`，未随本文发布） · 同倍率两次全重绘对照（本地证据 `build/candidate-f1-20261205/MAIN-DIALOG/overflow-report/same-scale-different-history.png`，未随本文发布） · 原屏和像素计数（本地证据 `build/candidate-f1-20261205/MAIN-DIALOG/overflow-report/same-scale-different-history.json`，未随本文发布） |
| MAIN-RENDER | **未通过。** 停止物理并固定到键相机后，原生阴影 1 → 关闭 → 2 → 1 恢复时，场景比较区与起始帧像素一致。14 项设置有同相机读回，多项整窗截图完全相同，逐模式画面生效仍待验证。原包未能加载 DXFX12。ABBA 有效腿数为 0。16 个宿主均经句柄确认退出 0。逐模式画面、设置与进程（本地证据 `build/candidate-f1-20261205/MAIN-RENDER/receipt.json`，未随本文发布） |
| MAIN-FORMAT | **崩溃停卡。** 冻结候选完成两个模型的独立 VMD 导出及轨道核对，PID 38276 退出 0。原版 MMD 9.32 已进入真实前台，加载第一个 PMX 时 PID 39516 退出 `0xC0000374`（堆损坏），尚未导入 VMD。没有启动最后一轮候选回读。格式关口收据（本地证据 `build/candidate-f1-20261205/MAIN-FORMAT/receipt.json`，未随本文发布） · 原版进程句柄（本地证据 `build/candidate-f1-20261205/MAIN-FORMAT/r03/original932-import-export/process.json`，未随本文发布） |

MAIN-RENDER 使用同一个 Stage 运行副本时，11-30 main 在第二个模型 `ray_controller.pmx` 的第 29 个表情处给出导入错误。工程内的映射名 `DispersionRadius` 占 16 个 ASCII 字节，指定 main 成品的骨骼和表情映射读取上限均为 15 字节。原始 PMM 和运行副本保存的名称相同，69 条运行路径全部为 ASCII，最长 155 字节，位于 255 字节路径上限内。冻结候选读到了 61 个模型、8 个附件。由此阻断两侧同负载画面对照及 ABBA，成功 Present 和帧间隔均无可比统计。main 的实际错误窗（本地证据 `build/candidate-f1-20261205/MAIN-RENDER/shadow-04/A/loading-dialog.json`，未随本文发布） · 二进制字段上限与实际 PMM 字节（本地证据 `build/candidate-f1-20261205/MAIN-RENDER/stage-cp932-attribution/receipt.json`，未随本文发布）

12-05 F1 原包的真实 DXFX12 加载失败。组包时沿用了 G1D 原生部署根目录的 `d3dx9_43.dll` 和 `d3dcompiler_43.dll`。卡 7 的 DXFX12 部署将这两件放在 `redist/`，运行时绑定 System32。F1 的失败安装与发行清单 80 项全匹配。宿主先装入了根目录的 `d3dx9_43.dll`，插件装载器发现其路径与 Windows 绑定不同，拒绝装载。两处 DLL 内容的哈希相同。原包的 MME 效果保活验收失败。真实进程与装载错误（本地证据 `build/candidate-f1-20261205/MAIN-RENDER/effect-01/B/process/host.log`，未随本文发布） · 部署、二进制导入与系统文件对照（本地证据 `build/candidate-f1-20261205/MAIN-RENDER/effect-01/package-attribution/receipt.json`，未随本文发布）

**2026-12-03，B3 完整配置 x64 Release 已重建。** 同一宿主通过默认 D3D9Ex 缓存、AVI 精确 30/1 与双模型撤销按钮复测。D07 在网格关闭时三路零差，开启时仍有两个差异像素。SAVE-02 的 B3 复测见下表。后续完整配置宿主已通过初始化回归及普通原地覆写中的编辑，前台验收关口见下表。本卡收据（本地证据 `build/host-tail-20261203/verification.json`，未随本文发布） · 原 B-Fix 六组收据（本地证据 `build/candidate-20261203-bfix/acceptance-result.json`，未随本文发布）

## 候选包与试用关口

| 对象 | 当前记录 | 冻结时要交付 |
| --- | --- | --- |
| 当前 F1-R3 候选 | 完整配置 x64 Release，宿主 `e65e28bae05301e299551d54edef49799ed9ff8112c827541cf5151d9f79ade4`，DXFX12 `67d5c2abb21c2f07b9cad3217effce772f74f83ff28023b8e6bd4ea27af34d40`。 | 78 个发行文件。冻结包（本地证据 `build/candidate-f1-r3-20261205/MikuMikuStudio-F1-R3-full-x64-14a8a2f-91b526f.zip`，未随本文发布） · 发行清单（本地证据 `build/candidate-f1-r3-20261205/MANIFEST.sha256`，未随本文发布） |
| 现行 main 参考 | 11-30 的 `MMS-main-minimal-win64-20261130.zip`，ZIP SHA-256 为 `5e46b7f38cf52495463248948222df5e2b8abd11c95f75bf1d4a1032770921fb`，包内 `MikuMikuDance.exe` 为 `68d4d582a7f35f8806dceac9d9cf0fa51035e10f93153bb63b0de6808117b665`。后续涉及 main 的对照采用此包。 | 11-13 指定参考 EXE 哈希 `ee0866e8b1b1bcbb2035460845c997695099cc7c0003076a5e00dff4ce48e9da` 作为历史标识；用户已确认旧包退役。11-13 当时记录的源码 HEAD 为 `2381bafc40ed`，与旧 EXE 的关系未核实。新基线文件清单（本地证据 `build/host-tail-20261203/main-reference.json`，未随本文发布） |
| SAVE-02 收口宿主 | 完整配置 x64 Release，EXE SHA-256 为 `6748ec1c872056eb0f1cfcfaf8175e50b31879cd05cdfeb0bae712be9d50be88`。共 77 个发行文件。相对 B3，宿主 EXE 与重新封装的界面模板 ZIP 哈希有变，ZIP 内 22 个文件逐字节相同。 | 75 个 SDK 头文件逐份核对通过，27 头文件、15 服务的指纹为 `9f2ef8d221e3fb76066046f1d4256b0eaa45088d58b5203ace4d2c0b94ccc7fe`。发行清单（本地证据 `build/save02-final-20261203/release-files.json`，未随本文发布） · SDK 核验（本地证据 `build/save02-final-20261203/sdk-verified.json`，未随本文发布） · 收口收据（本地证据 `build/save02-final-20261203/verification.json`，未随本文发布） |
| B3 复验宿主 | 完整配置 x64 Release，EXE SHA-256 为 `f339c5f725380f36653d4f818509ed90032a1a929eec23b0269efe9255634050`。77 个发行文件中仅宿主 EXE 与 B-Fix 包不同。 | 核对全部 75 份 SDK 头文件，冻结消费切面 27 头文件、15 服务的指纹为 `9f2ef8d221e3fb76066046f1d4256b0eaa45088d58b5203ace4d2c0b94ccc7fe`。构建与安装（本地证据 `build/host-tail-20261203/build.json`，未随本文发布） · SDK 字节核验（本地证据 `build/host-tail-20261203/sdk-verified.json`，未随本文发布） |
| 12-03 B-Fix 冻结候选 | `candidate-20261203-bfix`，完整配置 x64 Release。源码 HEAD 为 `ad1a18741ca8d08465a8d9741922a8485891dd05`，冻结前后 3,510 条工作树记录逐一相同，B-Fix 生产源码与修复收据相符。宿主 SHA-256 为 `0f0cf183caa532aea951cfbe8194dd18feb4bec5e685be2bbbf39425d661a660`。 | 77 个发行文件，清单 SHA-256 为 `78f27f23dfea867c71743595a58ecfb5c1d6afb3e2387441c22a2377e24fe3ae`。原 27 头文件指纹核验通过，并保留构建缓存、依赖记录、工作树差异与发行包。冻结收据（本地证据 `build/candidate-20261203-bfix/freeze.json`，未随本文发布） · 发行清单（本地证据 `build/candidate-20261203-bfix/release-files.json`，未随本文发布） · 输入对照（本地证据 `build/candidate-20261203-bfix/source-comparison.json`，未随本文发布） |
| 12-02 失败留档 | `candidate-20261202-214655`，完整配置 x64 Release，工作树 HEAD `ad1a18741ca8d08465a8d9741922a8485891dd05`。EXE SHA-256 为 `eacf8df5529e2b73bd1a772b5d0f3cb11021d1e59d710470ec7fc47b2a6420fa`。11-13 独立留档 `candidate-20261113-141533` 的 EXE SHA-256 为 `0f7d875b8ae6799f47752d95832916c3a3f4a44d0bf1f8ec879dffc8056bd797`。 | 构建前后 3,511 条工作树记录逐项相同。77 个发行文件已逐一核验，文件清单 SHA-256 为 `a566ad34241fada62d89c4154109e040f289ffdd117b65f7d1e72f727ffee3ac`。源码与未跟踪输入（本地证据 `build/candidate-20261202-214655/source-before.json`，未随本文发布） · 前后核对（本地证据 `build/candidate-20261202-214655/source-comparison.json`，未随本文发布） · 全部产物哈希（本地证据 `build/candidate-20261202-214655/release-files.json`，未随本文发布） |
| 共用工程 | F1-R3 双版前台画面及性能使用双 MEIKO，PMM SHA-256 为 `1685582ff430b897734f8c12e6f2bf74eb39ff42b7d2aab0aceb212f7faf20bc`。Stage 留作候选侧效果工程，旧 Review 夹具保留为历史记录。 | 两侧读取同一 PMM 和逐件核对的 PMD、贴图。编辑、保存及导出使用单独的可写副本，真实 MME 保存使用专项夹具。双 MEIKO 输入（本地证据 `build/candidate-f1-r3-20261205/ABBA/fallback/receipt.json`，未随本文发布） |

12-02 留档沿用当时工作树的 x64 Release 增量构建，单独部署发行包。三个内嵌着色器均核对了 PE 资源字节，原冻结 26 头文件指纹仍为 `c8bc8856905d8770cbe7708bb9f83a2e91b2dbda911c51b3557fde4d06cdec5d`。打包后原构建目录已不可用，完整的 `CMakeCache.txt` 和 MSBuild `.tlog` 未归档。收据保留了构建时读取的配置、工具链及依赖哈希、构建与安装日志。冻结总收据（本地证据 `build/candidate-20261202-214655/freeze.json`，未随本文发布） · 工具链与配置（本地证据 `build/candidate-20261202-214655/toolchain-inputs.json`，未随本文发布） · 头文件核验（本地证据 `build/candidate-20261202-214655/acceptance-input-check.json`，未随本文发布）

| 使用范围 | 放行条件 |
| --- | --- |
| 隔离验证 | 固定版本和工程副本后即可执行「打开 → 编辑 → 保存 → 重开 → 导出」。包含 P0 反例时，使用隔离副本。 |
| 候选试用 | 当前候选的完整操作通过，试用范围内的 P0 已关闭。若需临时排除真实 MME 的「随 PMM 保存」或其他日常流程，先由用户明确试用范围。 |
| 日常替代 main | 当前候选完成受支持保存方式的完整操作和一致性验收，同工程前台画面与实时性能对照完成，十组范围内的阻塞都有关闭证据。 |
| 全量 ABI | 继续按原清单完成公共服务、负帧扩展、平台与真机等剩余范围。 |

## 十组日常流程

### 2026-12-03　B3 宿主尾项复测

| 项目 | 本轮实测 |
| --- | --- |
| D07 网格 | 仅将网格 PSO 的深度写入设为 ALL。五种模式及重定向与模板缓冲分支均继承网格描述，后续模型绘制单独绑定材质管线。沿用卡 5 的 twin.pmx、FX、插件和抗锯齿设置。原版 MME 与原生 DX9 全图相同；原生 DX12 在网格关时零差，网格开及再次开启时均剩 **2/2,073,600 像素**。原反例 180 点中的 178 点已消除。三路退出码均为 0。九张输出与全图比对（本地证据 `build/host-tail-20261203/D07/result.json`，未随本文发布） |
| MAIN-CACHE | 默认 D3D9Ex 的动态纹理现按原始池和用法写入、恢复。经最近菜单冷开、热开、清理后重开分别记录 store/hit/store，耗时 297.50/282.39/363.30 ms，进程读量 2,611,940/3,390,936/2,612,831 B。两工程共享同一物理条目，清理跳过 1 个有租约的文件，释放后回收 260 KB。源文件及全部恢复像素匹配。默认与经典 DX9 对照各 5 个宿主退出 0。缓存和设备证据（本地证据 `build/host-tail-20261203/MAIN-CACHE/result.json`，未随本文发布） |
| MAIN-EXPORT | 旧 AVI 的视频流头为 `dwScale=333332, dwRate=10000000`。修复后，完成的整数帧率无压缩 AVI 在图关闭后回写请求比例。真实 Shell 导出文件为 `dwScale=1, dwRate=30`，独立解码为 30/1。H.264、AVI、PNG 均为五帧，画面方向、48 kHz 视频音轨、覆盖拒绝后改选及未保存提醒通过。四个宿主退出 0。原始字节、导出和解码（本地证据 `build/host-tail-20261203/MAIN-EXPORT/result.json`，未随本文发布） |
| MAIN-EDIT | 未编辑的模型 B 的撤销与重做均已禁用；切回 A 后按当前可操作历史恢复按钮状态。19 次快照逐步核对了两个按钮与两模型同名轨道，包含骨骼、表情、撤销重做、保存与重开。旧包复现、新包复测均自然退出 0。旧包反例（本地证据 `build/host-tail-20261203/MAIN-EDIT/baseline/receipt.json`，未随本文发布） · 新包逐步读回（本地证据 `build/host-tail-20261203/MAIN-EDIT/attempt-01/receipt.json`，未随本文发布） |

本轮四项正式流程及经典缓存对照共启动 **18 个重建宿主**，均在非输入桌面从系统进程句柄确认自然退出 0。编辑旧包负对照也自然退出 0。原生共享历史命令的 66 项断言及现有视频导出范围回归均通过。导出范围测试复用了与正式 EXE 逐项核验相同的资源载荷。范围回归（本地证据 `build/host-tail-20261203/regressions/video_export_range_tests/receipt.json`，未随本文发布） · 资源对照（本地证据 `build/host-tail-20261203/test-resource-reuse.json`，未随本文发布） 独立的经典缓存单元程序在该桌面创建普通 D3D9 HAL 设备时退出 1，尚未进入缓存代码。11-30 main 参考也在 D3D9 初始化时退出 1，未生成 AVI。本卡 AVI 使用用户确认的精确 30/1 验收。正式宿主清单（本地证据 `build/host-tail-20261203/verification.json`，未随本文发布） · 历史命令回归（本地证据 `build/host-tail-20261203/MAIN-EDIT/native-history/receipt.json`，未随本文发布） · 经典单元程序（本地证据 `build/host-tail-20261203/regressions/classic-texture/receipt.json`，未随本文发布） · main 初始化收据（本地证据 `build/host-tail-20261203/MAIN-EXPORT/main-20261130-supplement/r01/verification.json`，未随本文发布）

D07 单因子对照沿用相同矩阵、线表与画面尺寸。单采样网格以不透明轴色或灰色写入。改为 LESS 或先画灰线各得到 3 个全图差异，改用 8× 并启用多采样线光栅化得到 45,181 个。原版在 (1184, 983) 显示 `(247,68,68,255)`，DX12 显示 `(255,0,0,255)`；在 (960, 1039) 分别为 `(95,95,239,255)` 和 `(0,0,255,255)`。两处位于原 180 点内，无新增差异像素。逐点 RGBA（本地证据 `build/host-tail-20261203/D07/remaining-pixels.json`，未随本文发布） · 全图单因子矩阵（本地证据 `build/host-tail-20261203/D07/analysis-cache/full-frame-matrix.json`，未随本文发布）

经典设备同一 draw 的单样本读出表明，单画轴线或灰线时两者分别覆盖全部 8 样本；按原顺序合绘后，红轴交点仅样本 6、蓝轴交点仅样本 3 和 7 通过后绘灰线的深度测试。其余样本保留轴色，解析后的颜色与这两个像素精确吻合。原版 draw 使用 8× 颜色与 D24S8 深度、线抗锯齿关闭；同配置下原生 DX12 场景为 1× D32。仅换 D24/D32 未改变判断。两次逐样本诊断宿主均自然退出 0，合计本卡 20 个重建宿主有系统退出码 0。D07 按批准的停止条件保留两点，三路零差仍未通过。经典设备样本与恢复对照（本地证据 `build/host-tail-20261203/D07/classic-samples/sample-readout.json`，未随本文发布） · 离屏颜色与深度读回（本地证据 `build/host-tail-20261203/D07/analysis-cache/pixel-analysis.json`，未随本文发布）

### 2026-12-03　B-Fix 候选同包隔离复测

所有候选操作均在命名的非输入桌面和独立工程副本上执行。下表按实际执行顺序排列。毫秒数和字节数来自一次打开操作，读量采用 Windows 的进程 I/O 计数；系统页缓存未清空，这些样本不能用来判定性能提升。

| 流程 | 本轮结论 | 操作与证据 |
| --- | --- | --- |
| MAIN-LOAD | 通过 | 同一候选确认一次；坏头、V1 尾字段及两处 V2 中段拒绝后，原场景和未保存编辑均保留。随后完成迁移、冲突、取消和另开。实际文件选择器（本地证据 `build/candidate-20261203-bfix/MAIN-LOAD/attempt-01/receipt.json`，未随本文发布） |
| MAIN-EDIT | 通过，有按钮状态瑕疵 | A/B 同名轨道分别登记、撤销、重做并保存重开。B 无历史时“撤消”按钮仍可用，实按后两模型都没有变化。19 次轨道读回（本地证据 `build/candidate-20261203-bfix/MAIN-EDIT/attempt-03/receipt.json`，未随本文发布） |
| MAIN-CACHE | 默认布局未通过持久缓存验收，经典 DX9 补测通过 | 默认私有 D3D9Ex 冷、热、清理后重开耗时 260、248、220 ms，进程各读 6,004 B，均无持久纹理条目。经典 DX9 的对应值为 417、1,639、500 ms 和 2,611,970、3,391,032、2,611,756 B，产品依次记录写入、命中、重建。两个工程共用同一物理条目，持有租约时跳过 1 件，释放后清理 1 件。补测副本增加原版 MME，两个 DirectX 依赖由系统加载同字节版本。源工程哈希一致。默认结果（本地证据 `build/candidate-20261203-bfix/MAIN-CACHE/attempt-02/receipt.json`，未随本文发布） · 经典结果（本地证据 `build/candidate-20261203-bfix/MAIN-CACHE/classic-03/receipt.json`，未随本文发布） |
| MAIN-BACKUP | 通过，无 MME 组合 | 通过真实设置窗选择新目录，约 60 秒后产生自动备份。直接打开 PMM11、PMM1、当前 PMM、自动备份及手动增量，四个模型、各代四帧的可见性、工程哈希及对应旁车均匹配。备份与重开（本地证据 `build/candidate-20261203-bfix/MAIN-BACKUP/attempt-02/receipt.json`，未随本文发布） |
| MAIN-EXPORT | AVI 精确帧率断言失败，H.264 和 PNG 通过 | 保留覆盖拒绝、改选重试、未保存提醒和按选项关闭的记录。三种输出均取得五帧且方向相符。H.264 为 30/1、AAC；AVI 为 2500000/83333、PCM，两者均为 48 kHz 并解码出源 440 Hz 音调。AVI 的五帧时长比精确 30 fps 短 0.667 µs，原断言保持失败。失败轮（本地证据 `build/candidate-20261203-bfix/MAIN-EXPORT/a04/verification.json`，未随本文发布） · PNG 收据（本地证据 `build/candidate-20261203-bfix/MAIN-EXPORT/png03/verification.json`，未随本文发布） · 独立解码（本地证据 `build/candidate-20261203-bfix/MAIN-EXPORT/decoded.json`，未随本文发布） |
| MAIN-FORMAT | 候选侧通过，原版互导外部阻塞 | 中文路径中，两模型的同名骨骼和表情在第 12 帧分别保持 2 / 0.2 和 7 / 0.7；新进程重开后重导 VMD 一致，相机仍指向第二模型的 CameraParent，实际看到了旧格式限制提示。原版 9.32 两次在导入前报告 Direct3D::Init / CreateDevice Failed!，退出码均为 1。解除条件为可在独立受控桌面初始化原版 D3D9 的 Windows 环境。候选读回（本地证据 `build/candidate-20261203-bfix/MAIN-FORMAT/a02/verification.json`，未随本文发布） · 原版错误框与进程（本地证据 `build/candidate-20261203-bfix/MAIN-FORMAT/reference-runtime/receipt.json`，未随本文发布） |

22 轮共启动 41 个宿主进程。38 个候选进程有系统句柄退出码 0；首次经典缓存诊断在主窗建立前失败，夹具清理进程时没有落盘退出码。另两次原版 9.32 的系统退出码均为 1。各正式候选运行及各次失败诊断在审计中逐一列出。进程退出审计（本地证据 `build/candidate-20261203-bfix/process-exits.json`，未随本文发布） · 缺失退出码的诊断轮（本地证据 `build/candidate-20261203-bfix/MAIN-CACHE/classic-01/launcher-observation.json`，未随本文发布）

### 2026-12-02 隔离复测

六组按下列顺序排队。冻结包与复现驱动各用独立目录，现场另存了生成 PMM 所用的七个夹具输入。六组结果索引（本地证据 `build/candidate-20261202-214655/acceptance-result.json`，未随本文发布） · 复现夹具哈希（本地证据 `build/candidate-20261202-214655/MAIN-LOAD/attempt-02/source-fixtures/sha256.json`，未随本文发布）

| 顺序 | 流程 | 本候选结果 |
| --- | --- | --- |
| 1 | MAIN-LOAD 工程加载 | **P0 失败。** 健康工程打开、坏文件头报错并返回旧场景通过。必读尾字段短读后原场景被清空。资源根迁移、消歧、取消和另存重开在此处停测。失败收据（本地证据 `build/candidate-20261202-214655/MAIN-LOAD/attempt-02/receipt.json`，未随本文发布） |
| 2 | MAIN-EDIT 日常编辑 | 未启动，前一组触发停测。 |
| 3 | MAIN-CACHE 缓存 | 未启动，同一停测点。 |
| 4 | MAIN-BACKUP 备份 | 未启动，同一停测点。 |
| 5 | MAIN-EXPORT 导出 | 未启动，同一停测点。 |
| 6 | MAIN-FORMAT 格式与对象身份 | 未启动，同一停测点。 |

**复现。** 在非输入桌面启动完整发行包的副本，以真实「文件 → 打开」载入含四个 PMD 模型的 V1 工程，定位第 37 帧。打开坏文件头并确认提示后，标题、四个模型和第 37 帧都保留。随后打开同一健康 PMM 的截短副本（2,853 → 2,852 字节）。宿主在偏移 2,849 报告应读 4 字节、实读 3 字节。确认后，标题仅剩 `MikuMikuDance`，模型数变为 0，当前帧变为 0；半秒后再次读取结果相同。原夹具及运行副本的 PMM、PMD 哈希均保留。收据含文件选择顺序、逐项状态、错误框原文、输入哈希和可复现脚本。复现索引（本地证据 `build/candidate-20261202-214655/MAIN-LOAD/attempt-02/result-index.json`，未随本文发布）

首轮驱动未能识别错误框的本地化「确定」按钮。第二轮识别按钮后记录了上述失败，驱动退出码为 1；宿主日志末行记录 `NORMAL_EXIT code=0`，驱动在关闭窗口期间未取得系统进程退出码。首轮收据（本地证据 `build/candidate-20261202-214655/MAIN-LOAD/attempt-01/receipt.json`，未随本文发布） · 第二轮宿主日志（本地证据 `build/candidate-20261202-214655/MAIN-LOAD/attempt-02/trace.log`，未随本文发布）

### 2026-12-03　B-Fix 定向复验

12-02 反例的根因是 V1 在读取屏幕捕获模式前已经替换场景，末字段少一个字节便触发了对新场景的重置。修复版先定位 V1 模型、读取结构计数并检查 V1/V2 全部必读记录，通过后才提交替换。V1 模型选择器中的取消也发生在替换前。[工程加载契约](project.md)

两个配置都在非输入桌面打开同一四模型工程，选中模型后在第 37 帧登记可见性关键帧。分别打开坏头、V1 末字段短读、V2 首模型路径短读及第四模型路径短读的副本，确认错误框后，标题、四个模型、选中项和当前帧与打开前一致；回到第 0 帧再到第 37 帧，仍可读回未保存的编辑。两配置均完成混合资源移根后的单次手选、同名路径消歧、另存重开及取消后打开另一工程，已核对四个 PMD 和一个 X 的路径。两次运行均从系统进程句柄取得退出码 0。完整配置（本地证据 `build/bfix-20261202/full-replay-02/receipt.json`，未随本文发布） · 原始兼容配置（本地证据 `build/bfix-20261202/original-replay-04/receipt.json`，未随本文发布）

完整配置通过 73,858 项宿主断言，原始兼容配置通过 34,876 项，两个进程均自然退出 0。每个配置覆盖 8 种输入在直接读取和缓冲读取下的拒绝，以及 16 个替换后读取故障恢复组合。V1 缺失模型取消时保住原编辑和路径记录；替换后连续两次清理失败仍会隔离场景、拒绝保存，重开后可恢复保存。两个配置也验证了普通和旧版入口拒绝重复附件槽位。收据绑定产品 EXE、测试 EXE、输入、日志及冻结的 27 个头文件。B-Fix 验收总收据（本地证据 `build/bfix-20261202/verification.json`，未随本文发布）

下表按十组流程列出验收所用版本与证据。早期反例和后续定向补验均保留。

| 流程与需求 | 已通过的操作 | 剩余动作与通过条件 |
| --- | --- | --- |
| **工程加载** · MAIN-LOAD · REC-01/02/03/04、SYNC-01 | 本候选复现原 REC-03 尾字段短读，并核验坏头和两处 V2 中段短读。四次均保住四模型、选中项、第 37 帧和未保存的关键帧；混合资源消歧、取消及重开通过。 | 通过。真实 MME 保存归 SAVE-02。本包文件选择器收据（本地证据 `build/candidate-20261203-bfix/MAIN-LOAD/attempt-01/receipt.json`，未随本文发布） |
| **曲线** · MAIN-CURVE · UI-07、UI-01、SYNC-01 | R2 的两个真实前台宿主完成原生、表情关键帧与手柄拖动、适配选区、保存及独立重开。 | 已通过。R3 另核验明暗主题的手柄和连线配色。前台操作（本地证据 `build/candidate-f1-r2-20261205/MAIN-CURVE/receipt.json`，未随本文发布） · R3 配色复核（本地证据 `build/candidate-f1-r3-20261205/ui-check/verification.json`，未随本文发布） |
| **日常编辑** · MAIN-EDIT · SYNC-01、HIS-01/02/03、EDIT-01 | B3 完整宿主，19 次双模型骨骼与表情轨道快照及撤销/重做按钮状态通过。 | 空历史、切换模型、撤销重做、保存与重开均已实测。逐步收据（本地证据 `build/host-tail-20261203/MAIN-EDIT/attempt-01/receipt.json`，未随本文发布） |
| **渲染** · MAIN-RENDER · SYNC-01、PLAT-02 | 双 MEIKO 的 6 对前台画面、自阴影开关两组同负载 ABBA，以及候选侧 Stage 模式矩阵已有收据。 | 共有模式通过。FXAA／TAA 加标准排序受 11-30 基线限制。详见下方画面与性能表。双版画面（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/meiko-pair-01/receipt.json`，未随本文发布） · 同负载性能（本地证据 `build/candidate-f1-r3-20261205/ABBA/receipt.json`，未随本文发布） |
| **缓存** · MAIN-CACHE · CACHE-02/03、SYNC-01 | B3 默认 D3D9Ex 及经典 DX9 均完成冷开、热命中、双工程共享、租约跳过、释放清理与重建。 | 两种设备的命中、耗时、进程读量和原文件校验独立留存。完整收据（本地证据 `build/host-tail-20261203/MAIN-CACHE/result.json`，未随本文发布） |
| **备份** · MAIN-BACKUP · SAVE-01、SYNC-01 | 通过真实设置窗与 Shell 选新目录，一分钟定时备份、普通保存两次轮转及手动增量均成功。直接重开 PMM11、PMM1、当前文件、自动备份及增量，逐份核对四模型、四个采样帧、工程与旁车哈希。 | 无 MME 组合通过。真实 MME 随 PMM 保存仍归 SAVE-02。五代文件收据（本地证据 `build/candidate-20261203-bfix/MAIN-BACKUP/attempt-02/receipt.json`，未随本文发布） |
| **保存** · MAIN-SAVE · SAVE-01/02、CACHE-03、MME-01、SYNC-01 | 后台保存失败后另存并实际重开，旧工程各代保留。 失败后另存（本地证据，未随本文发布） | **后台保存通过**。B3 完成另存、手动增量、定时和同步崩溃备份。修复版以真实 DXFX12 双后端和原版 MME 0.37 完成普通原地覆写并发编辑。本次收据（本地证据 `build/save02-final-20261203/verification.json`，未随本文发布） |
| **导出** · MAIN-EXPORT · SYNC-01、VID-02 | B3 真实 Shell 的 H.264、AVI 和 PNG 五帧输出、覆盖拒绝后重试、方向、音轨及未保存提醒均通过。 | 无压缩 AVI 写入并解码为精确 30/1。流头及解码（本地证据 `build/host-tail-20261203/MAIN-EXPORT/result.json`，未随本文发布） |
| **子界面** · MAIN-DIALOG · UI-01/06/07、SYNC-01 | R2 在 Windows 100%／200% 前台通过弹窗确认与取消、分界栏拖动、滑块和长名称等检查，并复现时间轴边缘残影。 | 已关闭残影。修复版的两档物理屏幕留档与 R3 的分隔区域逐像素一致。R3 自身在私有桌面复核，沿用已留档的物理屏幕取图。R2 操作与反例（本地证据 `build/candidate-f1-r2-20261205/MAIN-DIALOG/receipt.json`，未随本文发布） · 修复及 R3 对照（本地证据 `build/candidate-f1-r3-20261205/ui-check/verification.json`，未随本文发布） |
| **格式与对象身份** · MAIN-FORMAT · SYNC-01、REC-04 | 已核验中文路径、同名轨道按模型归属、独立重开、相机目标及旧格式提示。原版 9.32 在真实前台导入 R3 输出的两份 VMD 并逐槽重导，PID 16152 自然退出 0。 | **双向互导通过。** R3 在非输入私有桌面回导原版输出并重导核对，第 12 帧两槽中心骨骼 X 为 2／7，眨眼权重为 0.2／0.7，PID 13008 自然退出 0。原版导入（本地证据 `build/candidate-f1-r3-20261205/MAIN-FORMAT/receipt.json`，未随本文发布） · R3 回导（本地证据 `build/candidate-f1-r3-20261205/MAIN-FORMAT/reverse-return-02/receipt.json`，未随本文发布） · 重导文件读回（本地证据 `build/candidate-f1-r3-20261205/MAIN-FORMAT/reverse-return-02/audit.json`，未随本文发布） |

## P0 保存一致性 · SAVE-02

| 保存方式 | 当前证据与风险 | 关闭条件 |
| --- | --- | --- |
| 普通后台保存 | **通过**。从文件菜单执行普通保存。目标锁会阻塞已捕获快照的写入线程。此时磁盘旧三件套仍为 1 模型、61°、绿，捕获态为 1 模型、55°、蓝，现场新增模型并改为 71°、红。解锁后，同名 PMM、EMM、旁车的摘要全部更换，旁车匹配新 PMM。三个写入进程关闭时均有未保存提醒。 | DXFX12 的 DX9、原生 DX12 与原版 MME 0.37 均在独立进程读回首模型和 55°，480×270 蓝色图与捕获时逐像素相同。原生两路显式载入配套 EMM，原版自动载入。六个正式宿主经系统句柄核验自然退出 0。DX9（本地证据 `build/save02-final-20261203/native/dx9-02/receipt.json`，未随本文发布） · 原生 DX12（本地证据 `build/save02-final-20261203/native/dx12-01/receipt.json`，未随本文发布） · 原版 MME（本地证据 `build/save02-final-20261203/stock/attempt-01/receipt.json`，未随本文发布） |
| 另存与手动增量 | **B3 通过**。两次均在快照冻结后将 1 个模型、45°、绿效果改为 2 个模型、67°、红效果。占用时报错，解锁后分别发布同名三件套。增量保住已有的 `manual_001.emm` 并发布 `manual_002`。两次退出均提示有未保存编辑。 | 独立进程打开 PMM 并显式载入对应 EMM，均读回 1 个模型与 45°，640×360 画面与冻结前逐像素相同。四个正式进程的句柄退出码均为 0。另存（本地证据 `build/save02-b3-20261203/manual/as08/receipt.json`，未随本文发布） · 手动增量（本地证据 `build/save02-b3-20261203/manual/inc01/receipt.json`，未随本文发布） |
| 定时备份 | **B3 通过**。DXFX12 的 DX9、原生 DX12 和原版 MME 0.37 分别在真实定时器上读回三种状态。旧代为 1 模型、61°、绿，下一代捕获 1 模型、55°、蓝，写入期间界面变为 2 模型、71°、红。旧代、活动工程文件与最近工程记录保留。 | 三个独立进程重开的新代均为 1 模型、55°，480×270 画面逐像素匹配捕获时的蓝色。关闭随存的对照中，两代均只发布 PMM 和旁车，重开显示普通材质。DX9（本地证据 `build/save02-b3-20261203/backup/dx905/receipt.json`，未随本文发布） · 原生 DX12（本地证据 `build/save02-b3-20261203/backup/dx1203/receipt.json`，未随本文发布） · 原版 0.37（本地证据 `build/save02-b3-20261203/backup/stock07/receipt.json`，未随本文发布） · 原版关闭（本地证据 `build/save02-b3-20261203/backup/stockoff04/receipt.json`，未随本文发布） · DX9 关闭（本地证据 `build/save02-b3-20261203/backup/off02/receipt.json`，未随本文发布） · 原生 DX12 关闭（本地证据 `build/save02-b3-20261203/backup/off1201/receipt.json`，未随本文发布） |
| 崩溃备份 | **B3 同步入口通过**。在正式 DX9 和原生 DX12 宿主主线程调用生产 `TryCrashBackup`，两个后端均发布同名 PMM、EMM 与绑定其摘要的旁车，活动工程三文件哈希保持。 | 两个独立重开进程均显式载入对应 EMM，画面与写入前逐像素一致，与无效果对照各差 42,602 像素。四个正式进程自然退出 0。此次调用同步入口，真实致命异常另有历史收据。本次双后端（本地证据 `build/save02-b3-20261203/crash/result.json`，未随本文发布） · 历史异常路径（本地证据 `build/save-pair-native-20261122/fatal-backup-verification.json`，未随本文发布） |

B3 使用真实 DXFX12 的 `mms.project-effects` 1.0，以及原版 MME 0.37 经宿主 Facade 加载的映像。原版 DLL 输入 SHA-256 为 `74b3f5882a3bad28131cbc57994e2f960938e6ca850fc7139018ce4822bd87dc`，运行缓存映像为 `fc174c50e8e3394bc77635c4d788b18051775c32a67a0346e8627fede7851fdc`。冻结的 27 个消费头文件及其余 SDK 头文件均与 B3 逐字节相符。输入与指纹（本地证据 `build/save02-b3-20261203/inputs.json`，未随本文发布） · 全部实测成员（本地证据 `build/save02-b3-20261203/verification.json`，未随本文发布）

13 组正式复测共 26 个宿主，系统进程句柄核验自然退出码全部为 0。包含前期调试在内共启动 52 个宿主，其中 41 个句柄返回 0，10 个已收尾但退出码缺失，另有 1 个在窗口与 Direct3D 初始化阶段发生访问冲突，系统退出码为 `0xC000041D`。该次尚未进入保存流程。全程退出情况与专项通过结果分别留存。全部进程（本地证据 `build/save02-b3-20261203/attempts.json`，未随本文发布） · 初始化故障日志（本地证据 `build/save02-b3-20261203/backup/dx1201/host/cache/logs/error-20261203-033628-277-16760-0.log`，未随本文发布）

**初始化崩溃已修复。** B3 日志及同一映像的链接映射、反汇编均指向 `WM_CREATE` 正常创建物理世界时的 Bullet 2.75 句柄表。144,000,096 字节的对齐分配返回空，`SetNextFree` 随后写入 `m_pHandles[1].m_minEdges[0]`。修复版将这次失败交给原有启动失败处理，并在 D3D 和物理世界构造期间拦截依赖现场的编辑消息。自动回归定向拒绝真实 Bullet 分配，核对初始化受控返回、早到的保存命令被拦截，以及退出构造作用域后同一命令能分派。原始崩溃日志（本地证据 `build/save02-b3-20261203/backup/dx1201/host/cache/logs/error-20261203-033628-277-16760-0.log`，未随本文发布） · 符号映射（本地证据 `build/save02-final-20261203/baseline/identity.json`，未随本文发布） · 回归收据（本地证据 `build/save02-final-20261203/startup/receipt.json`，未随本文发布）

本卡 6 个正式覆写宿主及 1 个初始化回归进程均自然退出 0。首次 DX9 驱动把合法相对 EMM 引用判错，在覆写前结束，系统句柄退出码也为 0。随后按 EMM 所在目录解析并验证目标文件。全部进程和磁盘复核（本地证据 `build/save02-final-20261203/verification.json`，未随本文发布） · 初次驱动收据（本地证据 `build/save02-final-20261203/native/dx9-01/receipt.json`，未随本文发布）

本卡已关闭普通原地覆写的后台试用门槛。后续前台验收见本页 F1-R3 记录。旧版提供者单独变更效果或在路径通知后才变更效果，沿用既有验收范围。[工程保存契约](project.md)

## P0 画面一致性与性能 · MAIN-RENDER

| 关口 | 当前状态 | 剩余动作与证据 |
| --- | --- | --- |
| 静态原生阴影恢复 | **通过。** 双 MEIKO 固定相机，第 0 帧，两版均完成 1 → 关 → 2 → 1。 | 模式 1 与 2 的图像变化、回到 1 的逐像素波动均已量化。逐拍原图（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/meiko-pair-01/receipt.json`，未随本文发布） · 恢复复核（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/meiko-pair-01/analysis-01/restore-stability.json`，未随本文发布） |
| 前台画面 | **共有模式通过。** 两版均有自阴影四拍、原版 AA 关闭及恢复的独占前台实拍。 | 候选侧八种 AA、三种排序、MME 自阴影关闭时效果保活及恢复已有逐拍归属。11-30 main 增强排序固定关闭，FXAA／TAA 加标准排序保留功能阻塞。双 MEIKO 配对画面（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/meiko-pair-01/analysis-01/pair-overview.png`，未随本文发布） · 候选侧设置与效果（本地证据 `build/candidate-f1-r3-20261205/MAIN-RENDER/receipt.json`，未随本文发布） |
| 同负载实时性能 | **两个共有场景通过。** 双 MEIKO 工程下，R3 对 11-30 main 的原版 AA、自阴影关／开各完成两块有效 ABBA，16 腿全部核验，两组均未达持续退步阈值。 | FXAA／TAA 加标准排序因指定 main 缺少这些设置继续登记阻塞。各腿原始帧间隔、中位、p95、p99 及块间波动见正式总收据（本地证据 `build/candidate-f1-r3-20261205/ABBA/receipt.json`，未随本文发布）。 |

## 执行与汇报

1. 按风险选下一项。优先处理数据一致性与崩溃，再处理用户已报告的画面、性能及其他候选阻塞。固定候选与保存方案可并行，构建、GPU 和桌面操作串行协调。
2. 验收前写明操作、预期结果、失败分支和证据。执行时引用候选包标识。每个新问题记录实际候选、配置、复现和证据；修改后只重跑受影响操作及必要相邻回归。
3. 外部阻塞写明解除条件，继续独立就绪项。若前台不可用，先做包与输入冻结、保存代码和可运行回归。隔离测试完成后继续保留必需的前台或真机验收。
4. 每轮只汇报三件事：**哪个用户操作通过了、什么还挡着候选版、下一轮关闭哪一项**。最新记录以此表和链接证据为准，整体完成率只在需求清单维护。
