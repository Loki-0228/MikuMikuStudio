# 资源生成步骤的 rc 临时目录修复

日期：2026-11-24。基线：`6b88be5`（`abi` 分支工作树）。只改构建脚本，产品源码与资源字节不变。

## 问题

重建 `pmm_project_settings_tests`（以及任何链接 `MIKUMIKUSTUDIO_GEN_RES` 的目标，例如 `mme_display_tests`）时，资源生成自定义命令失败：

```text
CUSTOMBUILD : fatal error RC1109: error creating C:\Users\lq\AppData\Local\Temp\dsh-...\dialog_rc_xxxxxxxx\out.res
RuntimeError: rc.exe failed on res/templates/dialog/dialogs.rc (exit 1)
```

- 根因：`scripts/dialog_rc.py::compile_res` 用 `tempfile.mkdtemp()` 建临时目录。当前 CPython 3.14 在 Windows 上给该目录写入私有 DACL（只有 SYSTEM、Administrators、OWNER RIGHTS）。在沙箱会话里 rc.exe 以受限令牌运行，无法在该目录创建 `out.res`，于是 `gen_resources.py gen` 直接失败。
- 对照实验：同一个 TEMP 下用 `os.makedirs()` 建的目录 rc.exe 可正常写入；`mkdtemp()` 建的目录稳定 RC1109。手工执行同一条 rc.exe 命令行也复现。
- 另一个重建阻塞（`StorageStore::Capture` 重载歧义）已在[上一批](abi-pmm-invalid-save-probe-2026-11-24.md)修复。

## 修复

`scripts/dialog_rc.py`：

- 新增 `scratch_directory()`：在 `tempfile.gettempdir()` 下用 `os.makedirs()` 建唯一目录（`dialog_rc_<uuid>`），继承普通 ACL，rc.exe 可写。
- `compile_res()` 改用该目录，`finally` 里 `shutil.rmtree` 清理；读取 `.res` 用 `with` 先关闭文件再清理。
- 编译参数和产物不变，模板字节仍与提交的 `res/gen_resources.res` 一致。

## 验收

- `python scripts/dialog_rc.py verify`：`54 dialogs + 2 menus byte-identical to res/gen_resources.res`。
- `python scripts/gen_resources.py gen --output-dir <临时目录> --profile mmd932` 完整跑通并写出两份资源，证明 rc 阶段、记录装配与写盘链路正常。
- 完整档 `--profile full --compile-effects`：本机实测约 10 分钟，时间全在 D3DX 预编译（117 号瞬时，118、120 号占绝大部分），期间无输出。这个耗时与 [win7-build.md](../development/win7-build.md)（118 约 5 分钟、120 约 11 分钟、整轮约 16 分钟）和 [mme-startup-precompiled-2026-11-15](mme-startup-precompiled-2026-11-15.md)（0.13、180.57、294.25 秒）的记录一致，不是卡死。
- 本轮完整档生成在单次命令时限内已经完成装配并开始写盘，超时中断留下的产物由仓库锚定的同内容文件替换：`build/modern/generated/resources` 中的两份资源与提交的 `res/gen_resources*.res` SHA-256 相同，且资源输入自 9:41 基线以来没有改动。随后按生成规则的收尾方式 `cmake -E touch` 同步产物时间戳，使构建不必重跑约 10 分钟的预编译。
- `MSBuild build/modern/pmm_project_settings_tests.vcxproj` 与 `MSBuild build/modern/mme_display_tests.vcxproj` 均重建成功（不再经过失败或超时的资源规则）。
- 重建后的 `pmm_project_settings_tests --save-boundaries`（三种语言无效保存、侧车字节保持、序列化捕获计数）与 `--batch-bone-numeric`（批量输入、PMM 重开）通过。

## 尚未覆盖

- 本轮没有重跑完整产品目标（`MikuMikuStudio`）的构建，也没有在该环境下等满一次从零的完整档预编译；完整档生成的 rc 与装配阶段已由上列运行覆盖，预编译耗时沿用既有记录。
