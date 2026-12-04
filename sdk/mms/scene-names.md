# 稳定身份名称服务

名称读取属于当前唯一的 `mms.scene` 1.0，定义见 [scene.h](include/mms/scene.h)。完整 `MmsSceneApiV1` 在 Windows x64、pack(8) 下为 104 字节，`readName` 仍位于偏移 88；新增的[原始来源路径 `readSourcePath`](source-paths.md) 位于偏移 96，没有改变名称请求或输出布局。通过 `queryService("mms.scene", 1, 0, sizeof(MmsSceneApiV1), &api)` 获取完整表；拒绝旧 96 字节及更小前缀，不查询历史 minor。调用前检查 `api.readName`；它独立可选，不要求三个实时枚举／附件回调或 `readSourcePath` 同时存在。

接口只使用原生稳定身份、明确布局记录及调用者缓冲区，不接收旧插件 alias、宿主指针、固定 SJIS 数组或固定 wchar 数组。`display_names.h` 现在仅包含 `scene.h`；原 `MMSGetModelNameW` EXE 导出及其旧 typedef／alias 枚举已退休，使用该接口的插件需要迁移并重编。

## 请求与输出

```c
MmsResult readName(void* context, const MmsSceneNameQueryV1* query,
                   MmsSceneNameInfoV1* info, char* utf8, uint64_t capacity);
```

| 记录 | 大小 | 字段及偏移 |
| --- | --- | --- |
| `MmsSceneNameQueryV1` | 64 | `h:0`、`object:8`、`expectedElement:32`、`kind:48`、`index:52`、`language:56`、`form:60` |
| `MmsSceneNameInfoV1` | 32 | `h:0`、`element:8`、`utf8Bytes:24` |

两个记录的 `h` 必须分别精确为 `{64,1,0}` 和 `{32,1,0}`。`object` 使用当前非零 128 位 ID 和非零 generation；未知对象、旧代次和已删除对象不会因读取名称而复活。`index` 是所选名称域的当前顺序，不是宿主槽位。

| `kind` | 名称域 | 成功的 `info.element` |
| --- | --- | --- |
| `MMS_SCENE_NAME_OBJECT`（0） | 对象名称，`index` 必须为 0 | `object.id` |
| `MMS_SCENE_NAME_BONE`（1） | 源骨骼顺序 | 非零稳定骨 ID |
| `MMS_SCENE_NAME_MORPH`（2） | 源表情顺序 | 非零稳定表情 ID |
| `MMS_SCENE_NAME_MATERIAL`（3） | 源材质顺序 | 非零稳定材质 ID |
| `MMS_SCENE_NAME_RENDER_MATERIAL`（4） | 当前渲染材质顺序，包括宿主已登记的派生／代理名称 | 空 ID |

对对象和源元素，非零 `expectedElement` 与当前元素不符时返回 `MMS_E_STALE`。这可防止第二次按相同序号读取时悄悄接受不同元素。当前渲染材质不保证与源材质一一对应，不能把渲染索引、生成名称、派生序号或自行计算的 ID 当成规范源材质 ID；该域始终返回空 `element`，传入非零 `expectedElement` 返回 `MMS_E_UNSUPPORTED`。

源元素 ID 的有效性依赖宿主受控的身份、结构及重排维护路径。不得仅凭序号相同假定结构变化前后仍是同一元素，也不承诺未登记的原始数组重排能自动保存元素语义。遇到受控替换、身份退休或重排，应重新取得当前对象／元素映射并检查预期 ID。

## 语言与文本用途

`language` 使用 `MMS_SCENE_NAME_PRIMARY`（0，主语言元数据）、`MMS_SCENE_NAME_ALTERNATE`（1，备用／英文元数据）或 `MMS_SCENE_NAME_UI`（2，宿主当前名称语言偏好）。没有对应语言时使用该名称域的宿主回退规则，不表示自动翻译字典已提供。

`form` 为 `MMS_SCENE_NAME_RAW`（0）时读取身份名称；为 `MMS_SCENE_NAME_DISPLAY`（1）时应用宿主显示标签及回退规则。业务匹配使用 RAW，界面呈现按需使用 DISPLAY。不要把显示标签反写为骨骼、表情或效果控制对象的身份名。成功的空字符串合法，材质列表不能据此删除空槽或补造名称。

## 缓冲区与原子输出

`info.utf8Bytes` 是 UTF-8 载荷字节数，不含末尾 NUL。载荷上限为 `MMS_SCENE_NAME_MAX_UTF8_BYTES`，即 1 MiB；完整文本缓冲区还需一个 NUL 字节。由调用者分配和释放缓冲区，服务不返回借用字符串或跨 DLL 分配器对象。

| `utf8`／`capacity` | 行为 |
| --- | --- |
| `nullptr`／0 | 仅查询描述；成功更新 `info` |
| 非空／至少 `utf8Bytes+1` | 完整复制文本、末尾 NUL 及 `info` |
| 非空／0 或不足容量 | `MMS_E_MEMORY`，两个输出均不改 |
| `nullptr`／非零 | `MMS_E_ARGUMENT`，输出不改 |

所有失败均保留完整 `info` 和文本缓冲区，包括坏头、失效身份、提供者失败、异常、额度不足、停止或线程错误。信息输出和实际要写入的文本区间不能重叠；重叠或地址区间加法溢出返回 `MMS_E_ARGUMENT`。请求会先复制，因此请求可以与输出重叠。服务拒绝内嵌 NUL、非法 UTF-8 及不一致的提供者描述，不截断文本。

调用者可先查询描述，按 `utf8Bytes+1` 分配，再复制文本；源域可将描述返回的 `element` 用作第二次读取的 `expectedElement`。两次调用不构成字符串租约：期间名称可能变化。容量不足时重新查询所需长度，元素变化时处理 STALE，不能无界重试或拿上一次长度当作永久有效的大小。

## 线程、准备与成本

在服务所属 UI 线程调用。服务停止、解绑、场景修改或恢复门禁关闭时拒绝；名称提供者或身份准备期间重入返回 BUSY。名称与来源路径读取共享重入保护，因此两种读取相互递归也返回 BUSY。持有从其他原生服务取得的当前对象引用即可调用名称读取，无须预先调用 `describeLiveObjects`。宿主可按需准备对象／元素身份元数据，准备或转码可分配内存，但不获取 scene snapshot、不捕获几何、不采样动作，也不修改场景或历史。

准备后的有效引用查询可复用索引；缓存缺失、场景更换或结构失效时仍可能扫描元数据并准备身份。字符串构造、语言回退和 UTF-8 转码亦有成本。本接口不保证全路径 O(1) 或零分配，不替代逐对象／逐通道脏版本底座。

| 结果 | 主要含义 |
| --- | --- |
| `MMS_E_ARGUMENT` | 请求／输出头不精确、对象引用为空、非法枚举或 OBJECT 索引、指针／容量组合或输出区间无效 |
| `MMS_E_THREAD` | 非服务所属 UI 线程 |
| `MMS_E_NOT_READY` | 停止、解绑、场景门禁或当前名称元数据不可用 |
| `MMS_E_BUSY` | 名称读取／身份准备重入 |
| `MMS_E_NOT_FOUND` | 未知对象或超出当前名称域的元素索引 |
| `MMS_E_STALE` | 对象代次或预期元素身份失效 |
| `MMS_E_UNSUPPORTED` | 名称域不适用于该对象，或为 RENDER_MATERIAL 指定预期源元素 |
| `MMS_E_MEMORY` | 分配失败、超过 1 MiB 或文本容量不足 |
| `MMS_E_FAILED` | 提供者成功结果的头、字节数、元素或 UTF-8 不合法，或未分类的内部失败 |

名称批次的实现、CPU 门禁、下游编译及普通运行范围保留在[名称批次说明](../../docs/abi/facade-native-names.md)。其中 scene96 是当时冻结构建的历史布局；当前 SDK 必须按上述完整 scene104 表查询。该批真实普通 MME 下的名称、删除恢复／重开及实际 Ogawa 旁车生成的额外材质已限定验收；该批未修复的非 ACP 模型文件路径问题由后续[来源路径服务](source-paths.md)接线处理，本文不预先登记该后续批次的 CPU 或普通路径验收。自动翻译字典、完整原始字段与插件兼容不计为通过，也不得把名称结果扩展为任意派生拓扑稳定 ID 或唯一 alias 发行已经完成。
