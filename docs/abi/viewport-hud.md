# 主视口实时 HUD 与模型定位

**状态：接口设计，尚未实现。** 当前可以为原生 DX12 写一个用骨骼定位的箭头插件。要让同一个插件在 DX9（含旧 MME）和原生 DX12 上稳定叠加，还缺两项通用能力：按模型身份取得本次显示帧的投影，以及在最终预览画面上提交图元。下文拟议的 `mms.render.hud` 没有 SDK 头文件或宿主函数表，不能写入现有插件的 `requiresServices`。

## 现有插件能做到哪一步

| 任务 | 现有入口与边界 |
| --- | --- |
| 在摄像机模式下指定某个模型 | 在 UI 线程用 [`mms.scene`](../../sdk/mms/include/mms/scene.h) 的 `describeLiveObjects` 和 `readLiveObjects` 枚举 `MMS_OBJECT_MODEL`，保存完整 `MmsObjectRef`（ID 和代次）。用 [`readName`](../../sdk/mms/scene-names.md) 显示名称、取得指定源骨骼的稳定 `MmsId`。相机模式可以没有活动模型，定位不切换选择或编辑模式。 |
| 从画面点选目标 | 现代 Windows x64 完整档的 [`mms.ui.hud.pick`](../../sdk/mms/ui-hud.md) 可以从客户区像素取得最近命中的模型和三角形。已知目标在屏外或被挡住时，不能靠该点的命中反查目标位置。绘制箭头也无需先点中模型。 |
| 读到当前实际位置 | [绑定快照](../../sdk/mms/README.md)中的模型矩阵、绑定骨骼和网格包围盒不能代表当前姿态。[独立求值](../../sdk/mms/evaluation.md)能按时间采样关节和相机，但不能保证与本次预览的物理、编辑草稿、相机附着和临时观察偏移一致。 |
| 通过引擎画到预览 | 原生 DX12 可发布具名图层，详见下节。DX9 的[场景材质录制](../../sdk/mms/include/mms/dx9_material.h)依赖当前录制者，结束阶段仍在抗锯齿和预览缩放解析之前。无法靠它另挂一个与现有录制者并存的最终 HUD。 |
| 接收帧通知 | [`mms.render`](../../sdk/mms/render.md) 的 BEGIN / END 和成功 Present 后的回调只供观察，没有绘图上下文。`mms.ui.hud` 负责输入和拾取，UI 画布或透明独立窗也没有引擎内最终合成的保证。 |

### 现有原生 DX12 路径

前提是主视口正在使用原生 DX12。旧 MME 效果启用时[宿主保留 DX9 视口](../../src/render/d3d12_native.cpp)，D3D9On12 也走这条路径。查询到 DX12 函数表或单独登记图层生产者都不能保证主视口切换到原生 DX12。

1. 在渲染回调外通过 `mms.scene.acquire` 请求 `MMS_STAGE_BIND` 的 `MMS_CHANNEL_DRAW_ORDER | MMS_CHANNEL_BONES`，把目标身份映射到模型 `slot` 和骨骼序号。用 `queryRevisions` 复核身份及绑定数据，结构变化时重新解析。只把槽号当作临时索引。帧的 `objects` 没有完整 `MmsObjectRef`，不能用同名、同路径或复用的槽号替代原目标。映射无法确认时跳过。
2. 用 [`mms.render.dx12.viewport.setLayerProducer`](../../sdk/mms/dx12-viewport.md) 注册图层生产者。仅处理预览，跳过 `isVideoExport != 0` 的输出采样。确认本帧 `objects` 中有对应的可显示模型。在同一回调内调用 `readObject(frame->offscreen, MMS_DX12_OBJECT_MODEL, slot, NULL, boneIndex, &value)`，使用非负源骨骼序号并按 1.0 初始化输出头。成功且有 `MMS_DX12_OBJECT_MATRIX` 时，`values[12..14]` 为当前关节位置。**空名称加骨骼序号 −1 得到模型单位矩阵，不能用作模型中心。**
3. 按行向量将场景点乘一次 `unjitteredWorldViewProjection`，用当前渲染目标大小换算图层坐标。要判断镜头前后，另看变换到相机空间的深度。把箭头画进自己的透明纹理，使用独立名称、`MMS_DX12_LAYER_BLEND_NORMAL`、`opacity=1` 和 `MMS_DX12_LAYER_FLAG_HAS_ALPHA | MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE` 调用 [`publishLayer(context, frame, &layer)`](../../sdk/mms/include/mms/dx12_viewport.h)。空白处 Alpha 清零，省略 `HAS_ALPHA` 会让整张纹理覆盖画面。无需接管主视口录制。
4. [具名图层合成](../../src/render/d3d12_native_aa.inc)后仍有[有序后处理、显示缩放与内置 HUD](../../src/render/d3d12_native.cpp)，箭头仍可能被滤镜改变或覆盖。[`mms.render.dx12.postprocess.setPass`](../../sdk/mms/include/mms/dx12_postprocess.h) 能在预览后处理阶段画，但该帧没有 `readObject`，视口帧也没有可与其 `frameSerial` 配对的同帧保证。后处理的 `view` 已含 WORLD × VIEW。不要靠相同时间、帧槽或 `sceneRevision` 拼接两份数据。

## 拟议服务 mms.render.hud 1.0

插件决定跟踪谁、箭头样式和显示条件。宿主从正在呈现的帧解析目标、投影、裁剪和绘制。定位器、骨骼标签与自绘工具共用这些入口，不提供专用的“找模型”命令。该服务独立于 `MMS_ENABLE_UI_GESTURES` 开关，只有需要鼠标、触屏、笔或触控板交互时才另查 `mms.ui.hud`。

**定位箭头的最短流程**。在回调外选定模型并登记图层。在每次 `onDraw` 中对该模型调用一次 `projectAnchors`。目标失效或隐藏时不提交图元，入镜时可在 `pointDip` 标记，屏外或背后且 `EDGE_VALID` 时再按 `edgeDip` 和 `direction` 提交箭杆、箭头。停用工具时注销图层。

### 函数表与回调

沿用 [C ABI](../../sdk/mms/include/mms/plugin.h) 的 `MMS_CALL`、8 字节对齐和完整 1.0 表。拟申请能力 `render.hud`。`MmsRenderHudApiV1` 以 `MmsHeader h`、`void* context` 开头。下表省略首参 `context`，返回值均为 `MmsResult`。带头结构使用精确的 `{sizeof(结构), 1, 0}`。`view=0` 只表示主视口，其他视图返回 `MMS_E_UNSUPPORTED`。

| 函数 | 约定 |
| --- | --- |
| `queryCaps(MmsHandle view, MmsRenderHudCapsV1* out)` | 返回 `projectEpoch`、`viewGeneration`、当前后端、预览与播放支持位、锚点种类、图元种类及每层每帧的查询和图元上限。切换后端后重新检查。 |
| `registerLayer(const MmsRenderHudLayerV1* desc, MmsHandle* layer)` | 描述含 `view`、`int32_t order`、`onDraw`、`user`。允许多插件共存，按 order 从小到大叠加，同序按注册顺序。绘制次序不决定输入优先级。 |
| `unregisterLayer(MmsHandle layer)` | 仅所有者可注销。成功后不再调用，停止插件时自动移除。注销和失效都使旧图形在下一次呈现时消失。 |
| `requestRedraw(MmsHandle layer)` | 切换目标或样式时请求一次预览刷新，静止时也可用。宿主合并请求，不推进播放头、物理或编辑历史。 |
| `projectAnchors(MmsHandle ticket, MmsSpan requests, MmsRenderHudProjectionV1* out, uint64_t capacity)` | 批量只读投影，按请求顺序输出等量记录。仅当前绘制回调可用。 |
| `submit(MmsHandle ticket, MmsSpan primitives)` | 仅当前绘制回调可用。同步复制图元，按提交顺序叠加。插件无需创建设备、纹理或持有交换链。 |

`MmsResult MMS_CALL onDraw(void* user, const MmsRenderHudFrameV1* frame)` 在 UI 线程同步调用。注册、注销、能力查询和重绘请求在回调外的 UI 线程执行。回调内只允许本服务的投影和提交，禁止等待 GPU、重入呈现、改场景或触发求值。`ticket` 是宿主发给本插件本层本次回调的临时 `MmsHandle`。帧指针和票据随回调返回失效，跨层、跨帧或跨插件不可复用。

### 显示帧与坐标

- `frame` 给出 `ticket`、`view`、`projectEpoch`、`viewGeneration`、`deviceGeneration`、`frameSerial`、`MmsTime time`（秒）、`dpi`、后端、播放状态和本帧能力。一个视口的一次显示使用同一份相机、姿态和显示矩形。设备或视口重建、DPI 或布局变化使相应代次更新。同一时间也会因手势和编辑产生新显示帧，禁止按时间缓存投影。
- `surfacePx` 是与主视口输入相同的客户区矩形，`contentPx` 是相机图像在客户区的实际显示矩形，排除黑边。两者均为有符号客户区像素。`clipDip` 是可见画面与裁剪区的交集，`safeDip` 为其内避开宿主固定控件的可用矩形。两者及所有图元均以 `surfacePx` 左上为原点，向右、向下为正。矩形使用左上、右下边界。
- `clientPx = surfacePx.origin + localDip × dpi / 96`，与 `mms.ui.hud` 的 `localDip` 对齐。宿主处理预览倍率、分辨率缩放和裁剪。插件不再乘一次 UI 缩放，不使用交换链或内部渲染尺寸推断可见区域。若需点击箭头，应以最近一次成功呈现且布局仍有效的图形命中，空白处放行原生双指平移和捏合。现有输入事件的 `revision` 是按下时的场景修订，不能当作 `frameSerial`。

### 锚点与投影结果

`MmsRenderHudAnchorV1` 包含 `projectEpoch`、`MmsObjectRef model`、`kind`、`MmsId bone`、`float insetDip`。内缩量非负，用于给箭头留出绘制空间。换工程后重新选定目标。查询不得切换选择、移动相机、弹出菜单或吸附骨骼。

| kind | 宿主取点规则 |
| --- | --- |
| `BONE_JOINT` | 取该实例中指定稳定骨骼 ID 的显示关节原点。缺失时明确失败，不自动换骨骼。 |
| `MODEL_ANCHOR` | 只传模型身份，骨骼 ID 置零。取本帧有效源骨骼关节原点的场景轴对齐包围盒中心，结果注明 `JOINT_BOUNDS`。这是定位参考点，可能受远处辅助骨影响。有明确部位要求时选上项。无有效关节则返回不支持，禁止退回绑定包围盒或世界原点。 |

`MmsRenderHudProjectionV1` 逐项给出 `status`、原模型身份、实际锚点来源、`scenePosition`、`viewZ`、`flags`、`pointDip`、`direction` 和 `edgeDip`。无效字段置零，插件只读有效位对应的字段。宿主共享[当前姿态和骨骼投影](../../src/render/sprite_overlay.cpp)的计算，保留透视除法之前的数据。不得把内部的无效坐标哨兵暴露给插件。

| 情况 | 输出与箭头规则 |
| --- | --- |
| 镜头前方 | 用本帧未加时域抖动的相机变换，包括附着、观察平移和缩放。透视除法安全时返回未钳制的 `pointDip` 并置 `POINT_VALID`。横纵范围按 `clipDip`，近远裁剪按实际投影判断。独立返回 `OUTSIDE_XY`、`BEFORE_NEAR`、`BEYOND_FAR`。仅全部通过才置 `IN_FRAME`。 |
| 屏外或镜头背后 | 输出适配显示宽高比、Y 向下的单位 `direction`。以相机空间 +Z 为前方，`viewZ <= 0` 置 `BEHIND`，不提供正常屏幕落点。正交投影也按深度判断。透视背后禁止除以负 w 把左右翻转。视轴上没有横向分量时，背后约定向下并置 `DIRECTION_FALLBACK`，前方居中只画标记。 |
| 锚点在画面里 | 可在 `pointDip` 画小标记或隐藏箭头。`IN_FRAME` 只描述锚点的位置，不代表整个网格入镜，也不保证未被遮挡。模型显示关闭另置 `HIDDEN`，默认不画。初版不承诺深度遮挡、透明孔洞、GPU 特效形变或镜头扭曲后的像素命中。 |

**屏边定位由宿主统一计算。** 对常规居中投影，令 `(x,y,z,w)` 为裁剪空间坐标，`W,H` 为 `contentPx` 宽高，归一化 `(x × W, −y × H)` 得到方向。正前方有有效落点时等价于从画面中心朝落点的方向。对非居中投影，前方直接取落点相对画面中心的方向，背后按相机横纵分量和投影尺度计算。无穷值和近零向量不得参与归一化。

从 `contentPx` 中心换算的局部 DIP 点出发，沿 `direction` 与内缩 `insetDip` 后的 `safeDip` 求交。中心在内时取沿射线最近的出口，在外时取射线进入矩形后的出口。交点为 `edgeDip` 并置 `EDGE_VALID`。内缩后为空、方向无效或射线无交点则清除此位。插件只需以交点为箭头尖端，沿反方向布置箭杆，用垂线展开箭头两翼。背后目标可加第二个箭头区分。镜头前仅被近远面裁掉且位于视轴上时没有屏边方向，可显示距离提示。

### 提交与失败处理

- `MmsRenderHudPrimitiveV1` 包含 `kind`、局部 DIP 的 `p0/p1/p2`、`widthDip` 和直通 Alpha 的 sRGB `rgba8`。`LINE` 使用两点和正线宽，`TRIANGLE_FILL` 使用三点。宿主按输出颜色空间转换、裁剪到 `clipDip` 并按源覆盖混合。不读写场景深度。一个箭杆和一个实心三角形即可画箭头。
- 两个输入数组均用 `MmsSpan`，`recordVersion=1`，`stride` 为对应记录大小。数组长度、字节范围、输出容量、有限坐标和每层累计限额先校验再处理。非法参数返回 `MMS_E_ARGUMENT`，容量不足或超限返回 `MMS_E_MEMORY`。批量查询整体失败时不写输出。批次成功时逐项检查 `status`。旧工程或代次返回 `MMS_E_STALE`，缺失目标返回 `MMS_E_NOT_FOUND`，当前姿态不可用返回 `MMS_E_NOT_READY`，不影响其他项。
- 错线程返回 `MMS_E_THREAD`，过期票据返回 `MMS_E_STALE`，非所有者句柄返回 `MMS_E_NOT_FOUND`。提交校验失败或回调失败时丢弃该层本帧全部图元，不沿用上帧箭头，不中断其他层或场景呈现。
- 在场景、MME、抗锯齿、后处理和显示缩放完成后，宿主在最终显示分辨率绘制插件 HUD，随后绘制原生交互控件并 Present。只在主窗口预览和播放中调用，每个显示帧一次。禁止写入时域历史、反射、离屏材质、烘焙、图片、序列帧和视频。设备丢失期间暂停，恢复后使用新代次。
- 后端接入点参考 [DX9 呈现叠加](../../src/render/frame_scene.cpp) 与 [DX12 DrawHud](../../src/render/d3d12_native_hud.inc)。不占用材质、主录制者或后处理名额。无注册层时不计算锚点、不分配图层纹理、不增加绘制。只计算被请求的目标，同帧同目标复用结果，不扫描全场网格、不回读 GPU、不重跑蒙皮或物理。

## 验收条件（待实现后验证）

1. 摄像机模式下加载两个同名同源模型，指定其中一个。删除、复用槽位、重开工程后不指向另一个实例，选择和历史保持原状。
2. 透视与正交下分别覆盖四边、四角、正后方、近远裁剪、部分入镜和被遮挡。箭头方向无左右翻转，无无效浮点数，定位点与指定关节一致。
3. 播放、暂停拖动、同帧编辑、相机附着、双指平移与捏合、TAA、高 DPI、黑边和预览倍率变化时核对落点，箭头不抖动、不滞后一帧、不侵入黑边。
4. DX9 加旧 MME、D3D9On12 和原生 DX12 分别验证多插件顺序、后处理隔离、失败层丢弃、设备恢复及插件卸载。比较关闭与开启 HUD 的输出，图片、序列帧和视频无箭头。核实无插件时的帧开销及物理步数。
