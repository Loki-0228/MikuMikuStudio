# 私有补丁退役与语言解限包

2026-12-01 完成有界步骤 `FACADE-RETIRE-01`，关联旧插件主线 MME-01 与动作读取 EDIT-02。此步骤撤下 AINakawari 私有适配，保留最小语言解限工具。原生 ABI、Facade 的完整分层和原版 AINakawari 动作闭环继续验收。

## 当前实现

`tools/ainakawari_patch/install.py` 只删除原版安装器和 `BoneMemory.__init__` 中两处日版 EXE 指纹拒绝语句。先用 AST 核对唯一原始结构，逐字节保留其他内容，包括 BOM、换行、进程身份和主模块检查。MMM、依赖包、下载和备份的校验不变。工具不再安装宿主、替换 DLL、INI、清单、内存读取器或窗口与轨道函数。

新包为 MMD-AINakawari-language-only-20261201.zip（本地证据 `build/packages/MMD-AINakawari-language-only-20261201.zip`，未随本文发布），SHA-256 为 `58e8bdb1c65757b7a73702ebb0f374216023c4a9acaeb93e5c7a2a4e00b522f0`。包内仅有工具、说明、上游许可和校验清单。[使用及范围](../../tools/ainakawari_patch/README.md)。

已从当前源码与分发路径移除：

- `mms_compat.py`、`mms_memory.py`、重编启动器脚本，以及四个依赖该私有部署的专门测试入口。
- 三个旧 ZIP、三个配套 SHA 文件；另有三份相关旧 Python 字节码。
- 通用 Effect 产品回归中的 AIN 应用依赖、动作写回分支和独立 `MMHack.dll` 依赖。

保留宿主的通用镜像和回调实现。审计中，宿主、Facade 与 SDK 没有按 AINakawari 名称或哈希选择的生产分支。本批不调整公共 SDK 结构、版本或虚拟内存字段覆盖状态，也没有把正在并行修改的物理 ABI 编入新包。

## 测试与证据

| 范围 | 结果与边界 |
| --- | --- |
| 文件事务 | 9 项通过，包含真实文件占用、目录联接拒绝、并发互斥、篡改拒绝、中断和回滚。日文上游与中文发行源码均在副本安装、精确还原。 |
| 实际分发包 | 从 ZIP 解包的工具，以原发行 Python 执行检查、外层／内层目录安装、重复安装和恢复。仅两处 Python 文件变化，原 DLL 及其他采样文件字节不变，外部原件未变。 |
| 通用快照测试 | 三项契约通过。测试辅助移至 `tests/plugins/legacy_memory_client.py`，只在测试中消费公共只读快照；不再部署进第三方插件。 |
| 真实 MME | 原版 MME 0.37 与免清单 ABI 4 观察器，在同一独立安装目录冷、热启动均通过。每轮 3 对编译回调、6 次 `GetDesc`，读取 2 个模型、309 个发布区间，快照获宿主确认释放，观察器销毁、宿主正常退出 0。父线程和宿主窗口位于同一非输入桌面。 |
| 撤销清理 | 原件先归档并逐项校验后才删除。另在 `build` 副本恢复 21 份原件，逐字节一致；用户文件已改时全量预检拒绝，未写入任何其他文件；重复恢复幂等。 |

真实 MME 和公共快照通过，证明通用测试无需旧 AIN 私有桥。它们不证明原版 AINakawari 已消费该协议，也不包含动作写回或 AI 推理验收。本批复用上一轮已验收的宿主二进制，未改宿主实现，因而不宣称重新构建了整套宿主和下游插件。

汇总与校验（本地证据 `build/ainakawari-retirement-20261201/verification.json`，未随本文发布） · MME 冷热运行（本地证据 `build/legacy-effect-product-ws9irmb1/summary.json`，未随本文发布） · 包内工具验收（本地证据 `build/ainakawari-retirement-20261201/language-kit-verification.json`，未随本文发布） · 撤销验证（本地证据 `build/ainakawari-retirement-20261201/recovery-verification.json`，未随本文发布）

## 可撤销恢复

本地 `.local/recovery/ainakawari-private-20261201/` 保存原始文件清单、三个校验过的归档和恢复工具。原分发包存于恢复归档中，不再作为可安装的现行特判包发布。历史报告、冻结源码与运行夹具均保留，现址不可访问的旧证据目录也未改动。

恢复工具默认只读检查。显式 `--apply` 才按原路径恢复归档原件；文件已被修改或路径被重解析时拒绝写入。它恢复归档的原文件，保留本批新增的通用测试辅助，不承诺回滚整个工作树。

```powershell
python .local/recovery/ainakawari-private-20261201/restore_originals.py
python .local/recovery/ainakawari-private-20261201/restore_originals.py --apply
```

恢复归档仅供撤销清理，不是新的兼容性参照或分发包。

## 尚未闭环

1. 原版外部 Python 按 `MikuMikuDance.exe` 枚举进程，并按主模块 RVA 寻找根。进程内插件的 `getMMDMainData()` 绑定不会自动改变外部进程的发现和内存读取。原版客户端不主动请求公共快照；这些缺口必须通过通用 Facade 契约解决。
2. 原版启动器以日文／英文“帮助”文字定位菜单，外部 UI 自动化也依赖原菜单和控件。解除指纹不会建立其他语言的 UI 语义映射。
3. 公开旧布局快照仍是兼容协议；本批没有证明镜像生产方已全部改为消费原生业务 ABI。原生场景服务不得因此吸收旧 RVA、固定数组或 Shift-JIS 限制。
4. MME、Effekseer、FirstPersonCamera、MMDUtility 等现有专门识别或配置仍需按新架构逐项核查。本步骤只完成 AIN 私有补丁退役，不能表述为“全部旧插件特判已清除”。
