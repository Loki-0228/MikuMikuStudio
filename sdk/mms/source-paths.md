# 稳定引用原始来源路径

`readSourcePath` 属于当前唯一的 `mms.scene` 1.0，定义见 [scene.h](include/mms/scene.h)。Windows x64、pack(8) 下完整 `MmsSceneApiV1` 为 112 字节，`readName` 保持偏移 88，`readSourcePath` 位于偏移 96。查询使用 `major=1`、`minor=0` 和 `sizeof(MmsSceneApiV1)`；拒绝旧 104 字节及更小前缀，不通过历史 minor 或旧布局回退。接口是独立可选的函数指针，调用前检查 `api.readSourcePath`，不要求名称或三个实时枚举／附件函数同时存在。

该服务复制宿主保留的对象原始来源路径，适用于当前模型和附件。它使用原生稳定对象引用，不接收旧插件 alias、宿主槽位、地址或 raw backing。这里的规范来源是宿主记录的来源文本，不是对文件系统执行 `canonical` 得出的路径，也不是对象显示名、纹理路径或效果分配路径。

## 请求与输出

```c
MmsResult readSourcePath(void* context, MmsObjectRef object,
                         MmsSceneSourcePathInfoV1* info,
                         char* utf8, uint64_t capacity);
```

| 记录 | 大小 | 字段及偏移 |
| --- | --- | --- |
| `MmsSceneSourcePathInfoV1` | 16 | `h:0`、`utf8Bytes:8` |

将 `info.h` 精确初始化为 `{16,1,0}`。`object` 按值传递，必须包含非零的 128 位 `id` 和非零运行时 `generation`。已知旧代次、对象替换或删除后的引用不会因本次查询而复活。工程重开或撤销恢复可能保留 ID 并更新 generation，调用者必须取得当前完整引用，不能持有旧引用并只改序号。

单次成功调用返回调用当时的完整来源文本和对应字节数。路径读取不保活对象，不创建来源租约、快照或编辑事务，也不锁定下一次调用的路径。`info` 没有内容 revision，不能把两次相同长度当成路径未变的证明。

## 文本所有权、容量与失败原子性

公共文本是严格 UTF-8，不含内嵌 NUL。`utf8Bytes` 不包括末尾 NUL，最大为 `MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES`，即 1 MiB；完整缓冲区还需一个 NUL 字节。调用者负责分配、保留和释放自己的动态缓冲区，接口不返回借用字符指针或跨 DLL 分配器对象。提供者先形成自己拥有的候选字符串，由 Store 完整验证后发布文本与描述；描述中的字节数由 Store 计算。

| `utf8`／`capacity` | 结果 |
| --- | --- |
| `NULL`／0 | 仅查询描述，成功写入 `info` |
| 非空／至少 `utf8Bytes+1` | 完整复制文本、末尾 NUL 和 `info` |
| 非空／0 或不足容量 | `MMS_E_MEMORY`，描述和文本均保持原样 |
| `NULL`／正容量 | `MMS_E_ARGUMENT`，输出保持原样 |

空文本是公共复制层允许的成功结果，所需文本容量为 1；具体消费者可要求非空来源。ABI 的 1 MiB 上限不扩大导入器、宿主原始记录或操作系统本身的路径上限，不能据此推定任意长路径都能导入。

描述记录与实际要写入的文本区间不能重叠；区间地址加法溢出或重叠返回 `MMS_E_ARGUMENT`。检查使用实际文本字节数及末尾 NUL，不把调用者声明但本次不写入的剩余容量计为输出。调用者仍须提供有效可写内存。所有失败都不修改完整 `info` 或文本缓冲区，包括坏头、无效引用、容量不足、分配失败、提供者失败／异常、非法 UTF-8、内嵌 NUL、停止或解绑。

常用步骤是先用 `NULL,0` 查询，再按 `utf8Bytes+1` 分配并复制。同一对象的来源可以在两次调用之间变化；复制返回容量不足时重新查询，引用失效时重新取得引用，重试次数应有界。单次成功复制不会截断，也不会用 ACP、SJIS 或替代字符损失原文本。

## 线程、生命周期与读取边界

调用必须位于服务所属 UI 线程。Store 在调用提供者前和准备输出后检查停止、解绑；宿主同时执行布局就绪、场景修改／恢复及当前引用检查。停止或解绑后不得继续使用保存的服务上下文。名称和路径读取共用重入保护：路径递归路径、路径读取名称或名称读取路径均返回 `MMS_E_BUSY`，不修改内层调用的输出。

常规读取要求布局就绪、没有进行中的场景修改。宿主另有私有 `ScopedSceneMetadataRead`，仅在 `DrainEffectRegistration` 的同步窗口内，由宿主确认已发布源对象及身份成员保持稳定后建立。`SceneLiveIndex` 只在作用域属于同一个 app、调用仍在服务所属 UI 线程且没有待恢复场景时，允许在常规布局／修改暂停期间读取这些来源元数据。作用域不改写布局或 mutation 标记，也不解除几何、scene snapshot 或编辑门禁；退出同步窗口即恢复原规则。它不是 SDK 权限、测试环境开关或插件可开启的能力，不能由插件自行建立来绕过读取／写入限制。

已有从原生服务取得的当前对象引用时，无须先调用 `describeLiveObjects`。宿主可按需准备或刷新对象身份元数据，并为完整路径及 UTF-8 转码分配内存。它不获取 scene snapshot、不捕获或读取几何、不采样动作，也不修改当前帧、选区、场景或历史。

接口不查询文件是否存在、不打开源文件、不进行编码猜测或文件名替换，也不规范化分隔符、相对段、大小写或路径文本。读取成功不能证明磁盘文件仍存在或可以访问。需要打开文件的插件应在取得自有字符串后，另行使用适当的文件 API；来源读取本身不承担该操作。

元数据缓存失效时仍可能扫描和准备索引，暖缓存查询仍有身份查找、字符串复制和转码成本。本接口不承诺完整 O(1)、零分配或每帧固定耗时，不代替统一身份与逐通道内容版本底座。

| 结果 | 主要含义 |
| --- | --- |
| `MMS_E_ARGUMENT` | 输出头不是精确 16 字节／1.0、对象 ID 为空或 generation 为零、指针／容量组合或输出区间无效 |
| `MMS_E_THREAD` | 不在服务所属 UI 线程 |
| `MMS_E_NOT_READY` | 停止、解绑、场景门禁关闭，或宿主当前来源记录不能安全读取／转码 |
| `MMS_E_BUSY` | 身份准备或名称／路径读取重入 |
| `MMS_E_NOT_FOUND` | 当前没有对应对象 |
| `MMS_E_STALE` | 对象代次、当前身份或场景状态已失效 |
| `MMS_E_UNSUPPORTED` | 提供者不支持所请求对象的来源读取；未接入功能时函数本身也可为 NULL |
| `MMS_E_MEMORY` | 分配失败、载荷超过 1 MiB 或调用者文本容量不足 |
| `MMS_E_FAILED` | 提供者返回非法 UTF-8、内嵌 NUL 或其他未分类内部失败 |

## MME 兼容消费边界

本批 MME 对象注册从公开 `readSourcePath` 取得规范来源；Facade 保存自有宽路径及兼容字节字符串，可精确往返当前 ACP 时使用 ACP，否则使用带 BOM 的 UTF-8。该编码属于 Facade 内部的旧 MME 传输，不进入公共 SDK 的路径语义，也不借用 raw backing 中的路径指针。不能把带 BOM 的兼容字节当作 SDK 路径输出格式。

MME派生 `.emd` 的旧路径拼接容量另有260字节限制。受管兼容路径只在验证成功时投影为8.3父目录，完整leaf保留以防同名效果／EMD错指；公共 `readSourcePath` 仍返回完整规范来源。目录验证和保存通知的owned映射属于私有兼容实现，不给公开读取增加文件系统查询、alias或编辑权限，也不保证任意文件系统及长leaf可用。受管保存完成时按实际EMM目标（包括 `.emm11`）恢复规范对象路径；备份／恢复仍受文件身份和不覆盖目标的规则约束。

原有 37 项导出表中的 Filename 入口，包括 `ExpGetPmdFilename`／`ExpGetAcsFilename`，以及 Effekseer 路由保持原样。原 EXE getter 对不可编码路径仍可能产生空文本；本次 MME 注册消费迁移不能当成所有旧 Filename 消费者已经迁移。也不据此改变未登记普通 ANSI 路径的 ACP 解释或放宽 MME 历史中的完整对象路径匹配。

Facade 内部的按帧／密集位置入口不是公开路径服务的新参数；完整身份校验、索引准备和文本复制仍有成本。当前[实证报告](../../docs/abi/native-source-paths.md)包含287 UTF-8字节／191 UTF-16码元和117／107两种路径的普通删除恢复、保存重开、完整EMM路径及隐藏材质往返、实际生成材质和正常退出。下游五构建门禁及相关12组件通过，不等于所有旧Filename消费者迁移。

冻结保存直接调用旧MME同步writer，曾绕过通知式还原。私有`MMSCaptureMmeAssignments`现先固定来源映射，再把writer输出纯Rewrite为owned字节，交给现有通用effects CaptureAdmission／哈希／发布；不修改原MME DLL或临时EMM文件，不增加公共表。空场景同样拒worker，writer只有S_OK才提交，失败不改宿主调用者输出。

PMM显式BOM相对资源只使用冻结LoadScope owner的绝对目录，缺失不借CWD错名，保留人工root mapping。绝对编码失败时，仅非Original模型／附件可相对实际saveTarget形成BOM UTF-8字段，仍受255载荷加NUL约束；媒体、Original及内存源路径不扩展，0003不构成原版MMD兼容承诺。真实资源及上述普通MME门禁通过；完整host suite在原paint六项通过后于更多短读恢复用例180秒超时，仍记allProjectRegressionsPassed=false。

同安装双实例读取和正常卸载已通过，settings／INI仍为共享可变输出，没有配置隔离或并发保存保证。8.3依赖、任意长leaf、其他文件系统、全部插件、完整虚拟backing／资源和O(1)版本底座仍未完成。此前[scene96名称批次](../../docs/abi/facade-native-names.md)按原冻结身份保留；当前SDK大小仍为104。
