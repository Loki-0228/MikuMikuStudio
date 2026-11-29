# MMS / AI Nakawari 兼容补丁 v1.4.1

适用于 Windows x64、MMD-AINakawari 0.6.0 和 MMS ABI 集成版。
本包包含 MMS 程序更新、适配后的插件启动 DLL、Python 兼容模块及安装/恢复脚本，不包含 AI 模型、Python 运行库或完整插件。

v1.4.1 修复恢复原版时遇到文件占用导致部分文件已恢复的问题。恢复失败时，安装器会回滚本次已处理的文件，解除占用后可再次执行 `--restore`。

v1.4 的原生启动器让 Python Hub 继承 MMS 窗口线程所在的桌面，支持非输入桌面上的面板与宿主通信。

## 安装

1. 准备完整的 MMD-AINakawari 0.6.0 插件。插件目录内应有 `app/mmd_ainakawari`、`python/pythonw.exe` 和 `MMD-AINakawari.dll`。放到 MMS 的 `PLUGINS/LEGACY/MMD-AINakawari` 下。
2. 关闭 MMS 和 AI Nakawari 后台窗口，将补丁解压到独立目录。不要解压覆盖插件原目录。
3. 在补丁解压目录打开终端，分别执行以下命令。把尖括号及其中内容替换为实际路径：

```bat
"<插件目录>\python\python.exe" install.py "<MMS程序目录>" --host
"<插件目录>\python\python.exe" install.py "<插件目录>"
```

主程序更新和插件更新是两个独立步骤，两条命令均成功后再启动 MMS。不需要另装 Python。

v1.3 全新安装时由 MMS 发现启动 DLL，无需创建 `plugin.json`。从旧补丁升级时沿用已有清单和插件标识。安装器备份原文件，使用相对于插件目录的启动路径。重复安装或升级保留首次备份；检测到已安装文件被手动修改时会停止升级。

Python 端继续通过版本 1 的只读快照读取动作，按描述符声明的长度读取已知字段。读取骨骼和关键帧时通过地址索引查找已发布的内存范围。已安装配套宿主或更新兼容构建的用户，只需执行插件安装命令。随包宿主供需要更新的旧版 MMS 使用。

v1.1 修复 Kimodo 生成进程导入 `text_keys` 时因缺少 `mmd_mcp` 而退出的问题。没有该 UI 依赖的生成进程跳过 MMS 桥初始化；带有依赖的窗口进程仍安装完整兼容桥。如果依赖存在但已损坏，继续显示实际异常，不会隐藏错误。本修复验证导入边界，不代表已运行完整 AI 推理。

v1.2 随包提供合并版 `MMDFacade.dll` 和配套的 `MikuMikuStudio.exe`。MMDPlugin 导出和内置 MME 桥都位于 `MMDFacade.dll`。安装器只更新这两个宿主文件，原版 MMD 插件目录里的 DLL 可原样保留。已经使用合并版宿主的用户可以只执行第二条插件安装命令。

## 验证

打开 PMM，选择人物模型，在 AI Nakawari 中读取动作并应用生成结果。补丁已用真实 PMM 验证以下流程：

- 读取 6 个模型，包含 344 根骨骼的人物；读取骨骼、表情、显示/IK 关键帧与选中帧。
- 通过 AINakawari 原有 `MMDLink` 写入新增关键帧；MMS 原生撤销和重做。
- 保存 PMM，重新打开后核对新增帧与位置值。
- 原始 0.6.0 Python 源码和现有中文版本均通过上述流程。
- 适配 DLL 创建原生操作面板并启动独立的 Python 后台。

上述动作写回测试使用确定性 VMD 测试数据；AI 推理模型的下载、显存占用和生成质量仍由原插件决定。

## 兼容方式

MMS 不再需要冒充特定哈希的 MikuMikuDance.exe。Python 通过版本化兼容接口获取独立的 MMD x64 布局快照；对象、关键帧和选区数据在读取期间保持有效，读取范围受快照边界限制。原版 MMD 的原有连接方式保留。

写入继续经过 MMS 的原生命令及 VMD 导入，不使用跨进程直接修改宿主内存。补丁还修正了把关键帧的物理禁用字节误当作选中标记的问题，保留动作备份中的物理禁用标记，并适配 MMS 的中文菜单、范围选择项和文件对话框。

兼容后台使用 `AINakawari.Hub.mms`，与未打补丁的原版后台分开；多开 MMS 仍由同一个兼容后台按窗口区分。

本包针对 AINakawari 所需的主状态、模型、骨骼、关键帧和选区访问。不代表任意旧 DLL 的硬编码地址、任意 MMD 私有字段或渲染回调都已兼容；未实现的几何、渲染器和 UI 指针不在快照中公开。

## 恢复

先关闭 MMS 和 AI Nakawari，再在补丁目录执行：

```bat
"<插件目录>\python\python.exe" install.py "<插件目录>" --restore
"<插件目录>\python\python.exe" install.py "<MMS程序目录>" --host --restore
```

插件备份在 `.mms-compat-backup`，主程序备份在 `.mms-host-compat-backup`。恢复前会核对文件；如果安装后又升级或修改过文件，脚本会停止，保留这些后续修改。

## 分发内容与源码

可转发整个 ZIP。`SHA256.json` 记录包内文件校验值。`AINakawari-LICENSE.txt` 为上游许可。`source` 包含兼容接口及验证代码，`prepare_launcher.py` 可在 AINakawari 0.6.0 源码上重现启动器改动。
