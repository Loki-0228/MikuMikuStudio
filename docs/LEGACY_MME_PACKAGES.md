# 旧 MME 插件包

**MMDFacade.dll** 合并了宿主导出转发、内置 MME 桥和 MMDPlugin 提供者。成套更新与旧安装迁移见 [MMDFacade](MMDFACADE.md)。

ABI 分支通过 `MMDFacade.dll` 转接旧宿主的 37 个 `Exp*` 导出，保留其名称、序号和调用参数。启动加载器在 `cache` 中生成导入重定向副本，用户的源 DLL 保持不变。宿主可以使用任意 EXE 文件名。

省略清单的 `hack` 字段即可使用 Facade 内置桥接。显式填写 `hack` 时使用用户包内的原版 MMHack。新原生插件使用 `MMSPluginGetApi` 和宿主函数表。

## 安装

将同一构建的 `MMDFacade.dll` 和主程序放在同一个目录。MMS 兼容层由 Facade 单独提供。第三方插件自带的 `MMDPlugin.dll` 可以留在原处，供原版 MMD 使用。详见[窗口观察插件包](abi/legacy.md#mms-窗口观察插件包)。

将可信来源的 x64 `MMEffect.dll` 放入 `plugins/legacy932/MME/`（或 9.26 对应的 `plugins/legacy926/MME/`）并重启。每进程只启用一套 MME，其布局随所在目录确定；旧版 `MMDPlugin` 支持同进程按目录隔离并行，详见[可选插件安装](MMDFACADE.md#可选插件安装)。内置桥可识别具有兼容回调的第三方构建，允许附加导出。无需为默认安装另放启动代理或改主程序名。自动发现的 MME ID 为 `org.mikumikustudio.legacy.mme`，启禁状态保留。

自动发现使用[内置桥的回调清单](../src/legacy_mmhack/effect_callbacks.inc)。需要直接导出 `Initialize`、`Cleanup`、`OnCreateModel`、`OnDeleteModel`、`OnBeginScene`、`OnEndScene`、`OnDrawPrimitive`、`OnDrawIndexedPrimitive`、`OnLostDevice`、`OnResetDevice`、`OnClear`。函数原型须与[桥接声明](../src/legacy_mmhack/callbacks.hpp)匹配。扫描只检查 PE 文件，无法根据导出名验证参数和调用语义。加载后的 DLL 在 MMS 进程内执行。

需要自定义插件 ID 或外部桥时，在独立包目录使用下面的清单。扫描到 `plugin.json` 会停止递归发现该目录的其他插件。

```text
MikuMikuStudio.exe
MMDFacade.dll
plugins/
  config.json
  legacy932/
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

有静态宿主导入的 DLL 使用普通未绑定的 `MikuMikuDance.exe` 和 `MMHack.dll` 导入。使用内置桥时，缓存副本中两者均指向 `MMDFacade.dll`。宿主序号保持原值，MMHack 支持的序号 1 至 22、24、25 加 100，未定义的 23 会被拒绝。绑定导入、延迟导入、越界或含糊节映射仍会拒绝。新增回调需要桥接端另行实现，第三方私有依赖也不会自动放宽搜索范围。

### 包装版 MME 与子插件

如果 `MMEffect.dll` 负责再加载内层效果和子插件，请将整套文件放在同一个专用包目录，保留相对路径。只选择 `legacy926` 或 `legacy932` 之一。使用内置桥时，程序根目录无需另放原版 MMHack 和内层效果。包装器自己负责调用子插件的私有查询和启动接口。

无静态旧宿主或提供者导入的包装入口会暂存同级和四层以内的 DLL，最多 256 个。带 DLL 的子目录可携带初始 INI（最多检查 256 个非根目录 INI，单个非空且不超过 1 MiB）。缓存键包含相对路径和初始内容。子插件可以修改自己的缓存 INI，宿主不会覆盖同一代缓存已有的副本，也不会将副本写回源包。它们不使用下述主效果的跨版本偏好存储。

即使没有独立的 MMDPlugin 工厂，宿主也会保持场景绑定至关闭。入口和在宿主线程经受管 `LoadLibrary` 或 `LoadLibraryEx` 加载的子 DLL 共享安装目录选定的布局。已识别的 A/W 版本与主数据查询可在首帧初始化时使用。MME 独立读取按需获得隔离视图，不能借其他插件的命令写回。提供完整 MME 回调的内层效果保留到进程结束，普通子插件按加载引用释放。

在宿主线程，MME 和子插件可以用同一次 `GetModuleHandleA/W` 的结果先读版本（`+0x132EA8`），再读主数据指针（`+0x1445F8`）。支持已识别的 x64 直接读取、保存返回值后判空和主数据指针判空。窗口插件可从主数据取得 `hMainModule` 和 `hwnd_main`，分别用于创建窗口和指定所有者。普通 MMDPlugin 或工作线程单查版本不会触发场景读取。没有首个 PMM、只有待导入文件时，已加载旧 MME 的宿主会在同步导入前尝试绘制首帧，让包装器有机会先于模型信息框初始化。视口无法绘制时继续导入。

MME 目录中的模块还可分步读取 DOS 签名、比较 `MZ` 并从同一映像读取 `e_lfanew`。如果编译器将版本或主数据读取保留为独立函数，识别范围只包括同一代码节内、直接接收模块句柄并返回已知字段的简单函数。普通窗口资源查询保留真实模块句柄。

排查时查看 `cache/e/startup.log` 中本次启动的 `Facade 9.26` 或 `Facade 9.32` 记录。该文件按启动追加。先找模块相对路径，再对照该模块的查询记录和包装器自己的启动日志。

| 记录 | 含义 |
| --- | --- |
| `legacy scene queries bound` | 场景查询已接入，尚不能据此判断插件是否读取了场景。 |
| `no GetModuleHandleA/W import` | 模块不直接使用这两个导入。 |
| `ordinary host module query forwarded` | 调用未匹配已支持的旧版读取形式，按普通模块查询转发。 |
| `version query`、`header query`、`root query` | 分别识别到版本、映像头或主数据读取。`scene available` 表示该次返回的基址提供场景根，`scene unavailable` 表示根为空。使用同一基址继续读根不会再产生一次模块查询。 |
| `GetProcAddress failed` | 在主程序、Facade 或内置 MMHack 别名上查找导出失败。`target` 为查询目标，`name` 或 `ordinal` 为请求的名称或原序号，`error` 为 Win32 错误码。可选导出也可能查找失败。 |

`api` 和 `request` 区分 A/W、空参数和两个旧主程序名。`callerRva` 是返回位置相对于调用 DLL 的偏移，`external` 表示位置在模块外。`native` 是系统或已有转发链的查询结果，`returned` 是插件最终收到的结果。二者均为 `EXE` 时，插件拿到真实主程序句柄。`reason=split-mz-check` 表示分步校验映像头，`sdk-leaf` 表示独立函数读取，`direct` 表示直接读取。未识别的用法保留普通查询结果。查询成功时 `error=0`。

诊断覆盖受管模块在宿主线程经已接入导入表发起的查询。按调用位置和结果去重，每次绑定最多记录 32 条主模块查询，每个模块路径在一次宿主会话中最多记录 16 条不同的宿主导出失败。达到上限会另记提示。日志不包含插件指令和绝对内存地址。子插件的私有 ABI、启动返回值和菜单仍需看包装器日志及实际操作。

### 主效果缓存与偏好

DLL 缓存位于当前 EXE 所在目录的 `cache/e/<内容哈希>/`。哈希来自 Facade、适配后的 MMEffect 及显式指定的外部桥。复用缓存前逐字节比较，加载时保持 DLL 只读锁。自动发现会检查扫描时的摘要与待加载文件是否一致。依赖原版内部布局的专有处理继续受原版摘要保护。MMEffect 的 `MMEffect.ini` 文件访问重定向到 `data/plugins/legacy_mme/settings/<插件身份哈希>/MMEffect.ini`。身份哈希取自稳定插件 ID。首次生成偏好时使用插件包里的 INI，缺省时写默认设置。多个 MMS 进程共用 DLL 缓存，偏好初始化以文件锁串行执行。

旧版 DLL 缓存中的 INI 没有插件身份标记。稳定偏好缺失但检测到此类文件时，加载器保留它并报告准确目标路径；用户确认要沿用哪一份后，在 MMS 退出时将该 INI 复制到报告的稳定路径，再启动。加载器不按修改时间或 DLL 相同就替用户选择；已有稳定偏好后，升级适配器或旧 DLL 不再改变偏好路径。

加载不改变进程的全局 DLL 搜索目录。系统依赖使用明确的系统路径，保留 Windows 为 GDI+ 等组件选择的 WinSxS 绑定。已经开始安装旧钩子的初始化若失败，停止图形初始化；成功模块保留到进程结束，不提供热卸载。

## 验证边界

[普通主程序和 DX9 探针](../tests/plugins/run_mme_callback_discovery.py)覆盖本地重编版与原版 MME 0.37 x64 的回调识别。适用的真实效果结果见[原版实测](abi/facade-original-plugins.md)。

构建 `MikuMikuStudio` 和 `legacy_mme_wrapper_fixture` 后，在仓库根目录运行 [双布局包装器测试](../tests/plugins/run_legacy_mme_wrapper.py)。命令为 `python -B tests/plugins/run_legacy_mme_wrapper.py --build build/modern --output build/mme-wrapper-check`，输出需使用新目录。测试验证入口与子 DLL 的版本、场景根、普通模块查询、子 DLL 引用计数、清理和正常退出。第二个 DLL 分步检查映像头、通过独立函数读取版本，再从同一基址读版本和根，核对主模块、主窗口和 `0x1A1` 帧编辑框，创建真实的顶层窗口。测试有意重复查询不存在的导出，检查名称、序号、错误码和去重。隔离桌面独立检查窗口归属、线程和可见性。

可追加 `--original <原版 x64 MMEffect.dll 路径>` 转发真实效果回调，`--panel-only` 单独加载窗口扩展，或 `--model <会显示模型信息框的 PMX 或 PMD 路径>` 检查初始化顺序和模型导入。测试使用自有扩展，第三方私有插件的启动和窗口仍需原包验证。

Win7 SP1 x64、CPU 基础路径和 AMD 仍是兼容要求；本机运行结果不替代 Win7、AMD 真机验收，也不证明所有历史插件和全部 MME 效果均已覆盖。

## 内置 MMHack 桥接

`src/legacy_mmhack` 移植 MME-RE 的状态查询、IAT 接管、D3D9/设备/mesh 包装、场景回调和材质解析实现；构建不依赖相邻 MME-RE 目录。D3DX 头文件及许可保存在 `third_party/dxsdk-d3dx`，链接复用宿主生成的 d3dx9_43 导入库。

使用内置桥接时，用户的插件包只需提供 MMEffect.dll 及可选 INI。加载器将适配后的 MMEffect 与 Facade 发布到内容缓存。原版 MMEffect 由用户提供。

宿主私有的 `MMSLegacyObjectBacking` 和 `MMSLegacyAccessoryAttachment` 提供完整对象地址、宽字符路径、借用资源及经过校验的附件父模型/骨骼。37 个 Exp 导出的原型与序号不变，ID 继续使用无符号低 32 位；桥接不再把该 ID 当作完整地址。标准效果同时跟踪资源创建与预编译二进制创建入口；设备销毁时清空其借用效果、技术与纹理状态。

内置桥的真实 MME 单进程、双进程及 D3D9On12 验证记录见[旧插件兼容](abi/legacy.md#旧mme包装剩余验收)。
