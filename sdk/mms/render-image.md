# CPU 图像租约

通过 `queryService("mms.render.image", 1, 0, sizeof(MmsRenderImageApiV1), &api)` 获取 [C 表](include/mms/render_image.h)。在 UI 线程查询一次；表内七个入口均可在后台线程调用。

完整配置的生产插件运行时提供此服务；原始兼容配置不启动生产插件运行时，其专项测试用于核对构建和接口行为。清单需要非空 `capabilities`，图像插件可声明 `render.image`，并将本服务列入 `requiresServices`。

此服务保存插件提供的不可变 CPU 像素，也管理从场景纹理捕获的 CPU 图像。两种来源共享句柄、映射和内存限额。

在插件面板中显示这些图像可使用 [C++ ImagePanel](image-panel.md)，它组合本服务与原 surface 表，不增加另一套底层接口。

## 读取场景纹理

在 UI 线程查询 `mms.scene` 1.1（`MmsSceneApiV1_1`）和 `mms.render.image` 1.0。获取包含 `MMS_CHANNEL_TEXTURES` 的绑定阶段快照，然后将同一对象的引用和 `MmsTextureV1.id` 传给 `scene.acquireTextureImage(scene.base.context, snapshot.handle, object, texture.id, &image)`。成功后，工作线程可用 `mapRead` 读取图像、用 `unmap` 释放映射。用 `release` 释放图像句柄。映射、图像和场景快照各自独立持有数据。

宿主在调用 `acquireTextureImage` 时复制具名缓存资源第 0 级像素。磁盘文件即使已被替换，尚未重载的资源仍提供原像素。此前取得的图像跨重载和工程切换保持有效。若工程代次或缓存修订已经改变，从旧场景快照再次获取图像会收到 `MMS_E_STALE`。旧插件在原 COM 对象上直接覆写像素时可能保留缓存修订号，此时新取得的图像包含覆写后的内容。

支持 `A8R8G8B8`、`X8R8G8B8`、`A8B8G8R8` 和 `X8B8G8R8` 四种 D3D9 格式。映射按从上到下的紧排行保存 BGRA8 或 RGBA8，X8 的第四个字节设为 255，alpha 标为 OPAQUE。捕获不会转换色彩空间。不可从资源确定的色彩空间和 A8 的 alpha 语义分别报告 `MMS_IMAGE_COLOR_UNKNOWN` 和 `MMS_IMAGE_ALPHA_UNKNOWN`。消费方须根据材质及采样用途解释这些像素。

未请求纹理通道时返回 `MMS_E_NOT_READY`。缓存缺少引用的资源时返回 `MMS_E_NOT_FOUND`。附件的虚拟屏幕或不支持的格式返回 `MMS_E_UNSUPPORTED`，设备读取失败返回 `MMS_E_FAILED`，超过图像预算返回 `MMS_E_MEMORY`。失败时输出句柄保留原值。

## 创建与读取

`createCpu` 同步复制有效像素，返回本插件的图像句柄。输入缓冲区在调用返回前必须可读且不可被其他线程修改，返回后可以立即释放或改写。

| 字段 | 1.0 支持范围 |
| --- | --- |
| `format` | `MMS_IMAGE_RGBA8` 或 `MMS_IMAGE_BGRA8`，每像素四个字节 |
| `colorSpace` | `MMS_IMAGE_COLOR_SRGB` |
| `alphaMode` | OPAQUE、STRAIGHT、PREMULTIPLIED；只是描述，宿主不转换像素 |
| 行方向 | 自上而下；`rowStride` 为非负字节跨度，至少 `width * 4` |
| `flags` | 必须为零 |
| 输入字节范围 | 至少 `(height - 1) * rowStride + width * 4`；不读取行尾填充 |

输出采用紧密行，`rowStride = width * 4`、`byteCount = rowStride * height`。`deviceGeneration` 为零，设备丢失或恢复不使 CPU 图像失效。输出颜色、通道和 alpha 字节保持原样；OPAQUE 不会自动将 alpha 改为 255，PREMULTIPLIED 也不会自动预乘。

`describe` 读取描述。`retain` 返回新的独立图像句柄，与原句柄共享像素；对新旧句柄分别调用 `release`。`mapRead` 返回只读指针和独立 `mapping` 句柄，即使全部图像句柄已经释放，映射仍然有效。最后一个使用者结束读取后调用 `unmap`，此后不得再访问指针。每次 `mapRead` 都须对应一次 `unmap`。

```c
MmsRenderImageDescV1 desc = {0};
desc.h = (MmsHeader){sizeof(desc), 1, 0};
desc.width = 1; desc.height = 1;
desc.format = MMS_IMAGE_RGBA8;
desc.colorSpace = MMS_IMAGE_COLOR_SRGB;
desc.alphaMode = MMS_IMAGE_ALPHA_STRAIGHT;
desc.rowStride = 4;
const unsigned char pixel[4] = {255, 80, 20, 128};
MmsHandle image = 0;
if (api.createCpu(api.context, &desc, (MmsBytes){pixel, sizeof(pixel)}, &image) == MMS_OK) {
    MmsRenderImageMapV1 mapped = {0};
    if (api.mapRead(api.context, image, &mapped) == MMS_OK) {
        /* 在这里读取 mapped.pixels；不允许写入。 */
        api.unmap(api.context, mapped.mapping);
    }
    api.release(api.context, image);
}
```

这是 C11 示例；C++ 使用相同函数表和句柄即可，不存在第二套图像存储。

## 内存与句柄上限

先调用 `getCapabilities` 取得实际限制，插件应保留更小的自身预算。1.0 默认限制：

| 范围 | 上限 |
| --- | --- |
| 单边尺寸 | 16,384 像素；同时满足字节限制 |
| 单张紧密像素数据 | 64 MiB |
| 单插件存活像素数据 | 128 MiB |
| 一个宿主图像服务内全部像素数据 | 256 MiB |
| 单插件图像句柄，包括 retain | 4,096 |
| 单插件读取映射 | 1,024 |

相同图像的 retain 和 mapping 不重复计算像素字节。只有最后一个图像句柄或映射释放后才归还字节额度，不能先释放图像、继续保留映射来绕过限制。这些额度不包含插件输入缓冲区、容器元数据或进程其他内存，因此不是整个 MMS 的内存上限。

复制与分配在调用期间完成，并由同一锁保护。服务不提供无锁或异步上传承诺；较大的图像宜在插件工作线程准备。调用返回前输入缓冲区的所有权不转交宿主。

## 错误与停止

失败不修改输出参数，也不发布部分图像。输出结构不要求预填 `h`，成功时由宿主填写；输入描述必须具有有效版本头。超过版本大小的输入尾部不读取。

| 结果 | 含义 |
| --- | --- |
| `ARGUMENT` | 空输出、无效头或 flags、零尺寸、行跨度或输入长度不足、地址及跨度运算溢出 |
| `UNSUPPORTED` | 不支持的像素格式、颜色空间或 alpha 模式 |
| `MEMORY` | 尺寸、字节或句柄额度不足，或者分配失败 |
| `NOT_FOUND` | 已释放、未知、其他插件的句柄，或图像和映射类型混用 |
| `NOT_READY` | 插件已进入停止阶段，不能再查询能力、创建、描述、retain 或 map |

多个条件同时无效时只保证返回失败，不保证错误码优先级。服务检查长度和地址运算，不替调用方验证任意内存地址是否可读。同进程插件仍需遵循指针契约。

停止时宿主回收该插件所有图像句柄，保留尚未释放的映射。缓存表的 `unmap` 仍可调用；已回收的图像再 `release` 返回 `NOT_FOUND`。未完成映射会阻止 DLL 和宿主上下文卸载，包含创建失败且未返回实例的情况。因依赖关系暂缓调用 `stop` 的插件也立即进入此状态。

插件的 `stop` 仍必须停止并等待全部后台工作，释放映射后才返回成功；宿主保活不能代替线程退出。不得在另一个线程尚读取时 `unmap`，也不得在插件最终卸载后调用缓存表。

句柄只在当前服务、当前插件实例内使用，不持久化、不跨插件传递。独立求值、多视口挂载、渲染器提供者、GPU 互操作和跨插件图像授权仍未开放。设计见[视口方案](../../docs/PLUGIN_VIEWPORT_RENDERING.md)。本实现不要求新系统图形接口、特定显卡或 GPU。
