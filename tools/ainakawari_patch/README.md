# AINakawari 语言解限最小补丁

本工具解除原版发行包两处对日文 MMD 可执行文件的指纹限制，供使用相同内存布局的本地化版本安装和读取。插件 DLL、模型数据布局、窗口枚举、Hub 命名、轨道选择和宿主程序均保持原样。其他版本或宿主的兼容性仍需分别验证。

## 使用

在原版发行目录运行，可传包含 `MMD-AINakawari` 的外层目录，或该内层目录。工具检查两处原始源码的结构，先保存精确字节备份，再原子修改。未知源码和仍装有旧 MMS 私有适配器的目录会被拒绝。

```powershell
python install.py "D:\插件\MMD-AINakawari-0.6.0" --check
python install.py "D:\插件\MMD-AINakawari-0.6.0"
python install.py "D:\插件\MMD-AINakawari-0.6.0" --restore
```

处理的两个文件为：

- `app/tools/install_plugin.py`：MMD 安装资格的日文版指纹门禁。
- `python/Lib/site-packages/mmd_mcp/bone_state.py`：骨骼读取初始化的同一指纹门禁。

MMM、依赖包、下载和备份的完整性校验继续生效。重复安装幂等；恢复前会校验全部已安装文件和备份，遇到用户修改或文件占用时停止并保留可重试状态。备份保留在插件目录，具体名称与校验记录由工具输出。

补丁完成后，原版 MMD 的插件安装仍按原发行流程操作。MMS 使用其普通旧插件发现入口；不应把原版 MMD 安装器指向 MMS 目录，因为原安装器还会布置 MMDPlugin 代理及搬动 MME。

## MMS 通用兼容的验收边界

原版外部 Python 会按进程名查找 MMD，并按主模块的固定布局读取内存。语言门禁解除不会为它增加对 MMS 公共快照协议的消费。菜单文字和 UI 自动化也需通用契约支持。因此本工具的安装、恢复或导入成功，不代表原版 AINakawari 的完整 MMS 动作流程已通过。

旧版 v1.x 私有补丁曾注入 Python 适配器、修改动作读取并替换启动 DLL；这些工具和旧分发包已退役。历史证据及可撤销恢复归档另行保留，不能作为本最小补丁或 Facade 通用兼容的通过证据。

## 构建分发包

```powershell
python tools/ainakawari_patch/build_package.py --output build/packages/MMD-AINakawari-language-only.zip
```

包内只有本工具、说明、上游许可和 SHA-256 清单。它不携带宿主二进制、替换插件 DLL、私有 Python 内存桥或 `plugin.json`。分发时应同时提供生成的 `.sha256` 文件。
