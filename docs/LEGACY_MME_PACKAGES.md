# 旧 MME 插件包

**MMDFacade.dll** 合并了宿主导出转发、内置 MME 桥和 MMDPlugin 提供者。成套更新与旧安装迁移见 [MMDFacade](MMDFACADE.md)。

ABI 分支通过原创 `MMDFacade.dll` 转接旧宿主的 37 个 `Exp*` 导出，保留其名称、序号和调用参数。用户本地的 MMHack、MMEffect 由启动加载器适配：只在 `data` 中生成导入重定向副本，原文件保持不变。宿主可以使用任意 EXE 文件名。

省略清单的 `hack` 字段即可使用 Facade 内置桥接。显式填写 `hack` 时使用用户包内的原版 MMHack。新原生插件使用 `MMSPluginGetApi` 和宿主函数表。

## 安装

将同一构建的 `MMDFacade.dll` 和主程序放在同一个目录。MMS 兼容层由 Facade 单独提供。第三方插件自带的 `MMDPlugin.dll` 可以留在原处，供原版 MMD 使用。详见[窗口观察插件包](abi/legacy.md#mms-窗口观察插件包)。

受支持的 MME 0.37 x64 可以自动发现。下面的显式清单示例用于指定插件 ID 或外部桥。

```text
MMS.exe
MMDFacade.dll
PLUGINS/
  config.json
  effects/
    legacy-mme/
      plugin.json
      MMEffect.dll    # 由用户提供
      MMEffect.ini       # 可选：首次使用时复制初始偏好
data/
```

`PLUGINS/config.json` 与原生插件共用扫描规则：根目录深度为 0，默认最多扫描 3 层，允许配置 0–64。遇到插件包后不再向包内继续发现其他包。

```json
{"schemaVersion":1,"maxDepth":3,"disabledPlugins":[]}
```

`plugin.json`：

```json
{
  "schemaVersion": 1,
  "id": "user.legacy.mme",
  "name": "MME",
  "version": "0.37.0",
  "kind": "legacy_mme",
  "entry": "MMEffect.dll",
  "architecture": "x64",
  "minWindows": "6.1.7601",
  "reloadPolicy": "restart"
}
```

`entry` 是包内相对路径。若使用包内原版外部桥，可添加 `"hack": "MMHack.dll"`。启停通过 `disabledPlugins` 控制，修改后重启。同一进程只启用一套旧 MME。

宿主在创建 D3D9 设备前初始化桥接。使用受管插件包时，启动目录应使用系统 D3D9 运行库路径。

## 适配与存储

加载器验证 x64 PE 导入表，把其中的 `MikuMikuDance.exe` 模块名替换为 `MMDFacade.dll`；函数名、函数序号、资源和其他内容不变。当前处理普通未绑定导入；绑定导入、延迟导入、越界或含糊节映射会明确拒绝。

DLL 缓存位于当前 EXE 所在目录的 `cache/plugins/legacy_mme/<内容哈希>/`。哈希来自 Facade、适配后的 MMEffect 及显式指定的外部桥。复用缓存前逐字节比较，加载时保持 DLL 只读锁。MMEffect 的 `MMEffect.ini` 文件访问重定向到 `data/plugins/legacy_mme/settings/<插件身份哈希>/MMEffect.ini`。身份哈希取自稳定插件 ID。首次生成偏好时使用插件包里的 INI，缺省时写默认设置。多个 MMS 进程共用 DLL 缓存，偏好初始化以文件锁串行执行。

旧版 DLL 缓存中的 INI 没有插件身份标记。稳定偏好缺失但检测到此类文件时，加载器保留它并报告准确目标路径；用户确认要沿用哪一份后，在 MMS 退出时将该 INI 复制到报告的稳定路径，再启动。加载器不按修改时间或 DLL 相同就替用户选择；已有稳定偏好后，升级适配器或旧 DLL 不再改变偏好路径。

加载不改变进程的全局 DLL 搜索目录。系统依赖使用明确的系统路径，保留 Windows 为 GDI+ 等组件选择的 WinSxS 绑定。已经开始安装旧钩子的初始化若失败，停止图形初始化；成功模块保留到进程结束，不提供热卸载。

## 验证边界

验收使用本地原版 MME 0.37 x64，以改名宿主、三级插件目录、实际 D3D9 设备和可切换的测试 FX 检查加载、像素变化、删除与退出。具体运行结果及文件哈希见本轮验证记录。

Win7 SP1 x64、CPU 基础路径和 AMD 仍是兼容要求；本机运行结果不替代 Win7、AMD 真机验收，也不证明所有历史插件和全部 MME 效果均已覆盖。

## 内置 MMHack 桥接

`src/legacy_mmhack` 移植 MME-RE 的状态查询、IAT 接管、D3D9/设备/mesh 包装、场景回调和材质解析实现；构建不依赖相邻 MME-RE 目录。D3DX 头文件及许可保存在 `third_party/dxsdk-d3dx`，链接复用宿主生成的 d3dx9_43 导入库。

使用内置桥接时，用户的插件包只需提供 MMEffect.dll 及可选 INI。加载器将适配后的 MMEffect 与 Facade 发布到内容缓存。原版 MMEffect 由用户提供。

宿主私有的 `MMSLegacyObjectBacking` 和 `MMSLegacyAccessoryAttachment` 提供完整对象地址、宽字符路径、借用资源及经过校验的附件父模型/骨骼。37 个 Exp 导出的原型与序号不变，ID 继续使用无符号低 32 位；桥接不再把该 ID 当作完整地址。标准效果同时跟踪资源创建与预编译二进制创建入口；设备销毁时清空其借用效果、技术与纹理状态。

内置桥的真实 MME 单进程、双进程及 D3D9On12 验证记录见[旧插件兼容](abi/legacy.md#旧mme包装剩余验收)。
