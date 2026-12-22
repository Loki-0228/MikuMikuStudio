# 组件输入和指针捕获

在清单声明 `ui.input` 后，在 UI 线程查询 [`mms.ui.input` 1.0](include/mms/ui_input.h)。缺少权限时查询返回 `MMS_E_UNSUPPORTED`。支持主窗口左键和双击，宿主开放的区域包括[时间轴标尺、网格、轨道名称列和插值曲线](ui-geometry.md)，以及调用插件自己挂载的工作区面板。只读几何、绘制和输入分别授权。

请求捕获和焦点须在所属区域的直接 `DOWN` 回调内进行。嵌套回调不能沿用外层回调的权限，也不能代替所属区域释放捕获。[时间轴框选示例](timeline-marquee.md)展示了如何绑定网格、绘制临时矩形和提交一次选择。

## 触屏、笔和触控板

[现代 Windows x64 完整档](../../docs/abi/windows-gestures.md#如何运行正式版)默认开启 `MMS_ENABLE_UI_GESTURES`。Win7 和精简档关闭。主视口、时间轴和[原生曲线编辑器](../../docs/guides/animation-curves.md#移动和缩放视野)均支持双指平移和捏合。插件用 [`mms.ui.hud` 1.0](ui-hud.md) 绑定主视口或自有独立透明窗、桌宠窗，按需查询主视口模型与顶点投影。原生时间轴、曲线浮窗和主窗口插值小图尚未开放插件手势接管。

插件自己的工作区根面板使用 [`mms.ui.gesture` 1.0](include/mms/ui_gesture.h)。原有 `onPointer` 和 `mms.ui.pointer` 的布局及权限保持不变。

Windows 11 精确触控板使用独立来源位 `MMS_UI_GESTURE_SOURCE_TOUCHPAD`。在 `caps.sources` 包含该位时，按系统启用的能力订阅 `PAN`、`PINCH`。触屏接触数上限与触控板无关。只有触控板时不提供点按、拖动、旋转、压力和倾角。与笔共用一个绑定时可额外订阅笔的 `DRAG`，按事件的 `source` 区分。

两指触控板手势中，触点位置和 `centerDip` 都指向光标锚点。用 `translationDip` 和 `scale` 相对于开始时的视图计算预览，不能相邻帧重复累加，也不能从屏幕坐标差推算位移或缩放。等距平移时 `scale` 保持 1。只有鼠标或滚轮消息的驱动沿用原有鼠标处理。

1. 在清单同时声明 `ui.input`、`ui.gesture`，创建面板时另需 `ui.panel`。用完整表大小、主版本 1 和次版本 0 查询服务。未编入服务返回 `MMS_E_NOT_FOUND`，未声明权限返回 `MMS_E_UNSUPPORTED`。手势可选的插件保留键鼠操作。
2. 等面板可见且几何已发布后，在 UI 线程的回调外调用 `registerRegion`，按该区域的 `queryCaps` 结果选择来源、动作和可选字段。无可用设备时保留鼠标区域。仅单笔或单点触摸时不绑定双指手势。
3. 每区域调用一次 `bind`，保存返回的绑定句柄。只有 `BEGIN` 直接回调返回 `MMS_OK` 且设置 `MMS_UI_INPUT_HANDLED` 才成为所有者。`PASS` 交给下一普通区域。接管后以 `UPDATE` 预览，以 `END` 或 `CANCEL` 结束。接触数组仅在回调中有效。原生子窗口保持自己的输入路径。
4. 在非终态直接回调中可用绑定句柄和当前 `sequenceId` 请求 `cancel`。回调外才能 `unbind` 或改变区域。改变局部映射前调用 `invalidatePanelMapping`，重新取得几何，再 `updateRegion` 并重新绑定。注销区域自动清除绑定。禁止从手势回调伪造编辑所需的指针按下事件。

[曲线示例 DLL](examples/gesture_panel/README.md)演示如何合并 UI 任务、冻结手势开始时的坐标映射、取消回滚和重排后重新绑定。示例只用于插件回归，不随正式版部署，不改动工程数据。

## 编辑器鼠标采样

需要在输入回调之外读回编辑器的保留位置时，UI 线程可直接查询 [`mms.ui.pointer` 1.0](include/mms/ui_pointer.h)。这项只读服务不要求 `ui.input`，不注册事件、不查询系统光标，也不授予输入或编辑权。

```cpp
MmsUiPointerApiV1 pointer{};
MmsString id{MMS_UI_POINTER_SERVICE, sizeof(MMS_UI_POINTER_SERVICE) - 1};
MmsResult result = host->queryService(host->context, id, 1, 0, sizeof(pointer), &pointer);
if (result != MMS_OK) return result;
MmsUiPointerStateV1 sample{{sizeof(sample), 1, 0}};
result = pointer.readState(pointer.context, &sample);
if (result != MMS_OK) return result;
```

`xPx, yPx` 是编辑器保留的采样，`previousXPx, previousYPx` 是计算位移时使用的基准。四项均为有符号的 32 位客户区像素，允许负坐标，首次输入前可能为零。停稳后两组可以相同。原生手柄预览期间两组都可能停留在按下点，切换输入窗口时可能重新设置基准。读数没有绑定组件、窗口身份或几何修订，不能据此命中、取得捕获或提交操作。实时手势用本页的 `MmsUiPointerEventV1`，Win32 滚轮用消息携带的屏幕点。

服务表仅供取得它的实例在有效期内使用。后台读取返回 `MMS_E_THREAD`，关闭或工程加载期间返回 `MMS_E_NOT_READY`，失败时保留调用方的输出。后台任务只能使用先前成功取得的值副本。

## 自有工作区面板

1. 用 `mms.ui.surface` 注册窗口工厂，用 `mms.ui` 在 `mms.workspace.tabs.extensions` 下注册 `MMS_UI_PANEL`。工厂为每个实例创建独立的子窗口，父窗口来自本次挂载。窗口自己绘制其内容。
2. 等待视图挂载和几何发布，通过面板元素 ID 调用 `mms.ui.geometry.resolve` 和 `acquire`。用下面的 `Attach` 注册局部矩形。只有注册工厂的同一插件实例可操作该面板的输入区域。其他插件即使知道目标和修订号也无法接管。
3. 只有面板根窗口收到、并且落在各层可见客户区内的按下才参与命中。子控件保留自己的点击。捕获后主窗口接收移动与释放，回调仍使用面板坐标。不要将按下转发给主窗口，也无需自己调用 `SetCapture`。
4. 捕获期间，即使面板根窗口仍有键盘焦点，宿主也会拦截发给该根窗口的横向和纵向滚轮，避免自绘滑块在拖动时重复改值。手势结束后恢复普通滚轮处理。其他面板和子控件保留各自的窗口过程。自建原生滑块可用 [Win32 辅助函数](README.md)绑定滚轮保护。
5. 滚动、调整大小或切换页签后复核几何。窗口重建后重新解析目标并更新区域。窗口销毁时旧区域失效，未注销的句柄仍占配额。卸载前注销区域并释放回调数据。

面板可用自己的命中规则选定模型和键，通过[显示键手势](ui-display-edit.md)申请业务草稿。注册面板输入不授予原生时间轴或曲线的坐标语义，也不开放宿主绘制层。

面板也可根据[插值手柄业务参数](ui-curve-edit.md)自行绘制并命中当前选区的手柄。以面板内的 `DOWN` 绑定来源，重用宿主草稿和共同历史，不必合成原生窗口消息。

[工作区画布](ui-workspace.md)成功挂载时会返回覆盖整块画布的专属区域。它独占当前画布的按下，返回 `PASS` 也不会把点击交给下层或原生手柄。使用 `releaseCanvas` 归还，普通区域的注销与更新接口不能拆开这组绘制和输入。

## 面板内部滚动与重排

宿主会跟踪面板根窗口与工作区容器的移动、大小和隐藏变化。即使新旧客户区最终相同，期间发生的移动也会使旧区域失效。正常布局未改变有效几何时可继续使用原修订。

在同一工作区切换页签时，宿主先取消原面板的捕获和业务草稿，再把焦点交给新面板。面板重建或切换后，上一手势迟到的左键移动与释放在原挂载容器内被拦截。新的按下独立命中。其他容器的捕获不受影响。切换失败时，宿主尝试恢复仍然有效的原实例。先前取消的手势不会恢复，面板应按当前修订重新注册区域。

插件自己的滚动、行重排、缩放和折叠可能只改变业务坐标。请先在 UI 线程调用 `input.invalidatePanelMapping(input.context, &snapshot.target, snapshot.geometryRevision)`。只在调用成功后替换自己的绘制与命中映射。

1. 仅挂载此视图的同一客户端可调用。允许在回调外或所属面板的直接指针回调中作废，取消回调除外。在嵌套回调、其他读操作或宿主最终发布期间，遇到 `MMS_E_BUSY` 应推迟重排。旧工程、实例或修订失效时重新解析目标，丢弃针对旧目标排队的操作。
2. 成功时该面板的几何修订立即更新，所有旧租约的坐标转换与旧区域更新返回 `MMS_E_STALE`。原租约仍须释放。其他组件保持原有授权。此调用不修改工程、几何外框、布局偏好或历史。
3. 活动手势收到 `MMS_UI_CANCEL_STALE`。在指针分派中，取消可延迟到直接回调返回后。松手时申请的提交仍可能撤回，须读取对应业务服务的终态。捕获已转给其他窗口时，旧草稿无法继续读写。
4. 在回调外以原目标和修订参数 `0` 调用 `geometry.acquire`，按新映射逐个 `updateRegion`，刷新自己的画面。仍在等待更新的旧区域不会命中。若面板已经重建，先重新解析目标。

## 用同一版几何注册

通过 `mms.ui.geometry` 获取当前目标，复制 `target`、`geometryRevision` 和组件局部 DIP 矩形。矩形须非空、有限且完全落在组件内，左上边界计入，右下边界排除。区域注册会复制描述，几何租约可以独立释放。`user` 和回调由插件保活，注销返回后可以释放。每个客户端最多注册 64 个区域，宿主共 256 个。

下例由插件持有 `Drag`，传入刚获取的几何快照。示例只记录起点、当前位置和结束状态。`UP` 记录的结果仍可能因回调失败或重入失效而被 `CANCEL` 撤回。

```cpp
#include <mms/ui_input.h>

struct Drag {
    MmsUiInputApiV1 input{};
    MmsHandle region{};
    MmsUiGeometryPointV1 start{}, point{};
    bool moving{}, ready{};

    static MmsResult MMS_CALL OnPointer(void* user, const MmsUiPointerEventV1* e,
                                        uint32_t* result) {
        auto& d = *static_cast<Drag*>(user);
        *result = MMS_UI_INPUT_HANDLED;
        switch (e->kind) {
        case MMS_UI_POINTER_DOWN:
            if (auto r = d.input.capturePointer(d.input.context, e->region)) return r;
            d.start = d.point = e->localDip;
            d.moving = true;
            d.ready = false;
            break;
        case MMS_UI_POINTER_MOVE:
            d.point = e->localDip;
            break;
        case MMS_UI_POINTER_UP:
            d.point = e->localDip;
            d.moving = false;
            d.ready = true;
            break;
        case MMS_UI_POINTER_CANCEL:
            d.point = d.start;
            d.moving = d.ready = false;
            break;
        }
        return MMS_OK;
    }

    MmsResult Attach(const MmsHostV1& host, const MmsUiGeometrySnapshotV1& view) {
        if (!input.context) {
            constexpr char id[] = MMS_UI_INPUT_SERVICE;
            if (auto r = host.queryService(host.context, {id, sizeof(id)-1},
                                           1, 0, sizeof(input), &input)) return r;
        }
        MmsUiInputRegionV1 desc{{sizeof(desc), 1, 0}, view.target, view.geometryRevision,
                                0, 0, view.widthDip, view.heightDip, this, OnPointer};
        if (region) return input.updateRegion(input.context, region, &desc);
        return input.registerRegion(input.context, &desc, &region);
    }

    MmsResult Detach() {
        if (!region) return MMS_OK;
        if (auto r = input.unregisterRegion(input.context, region)) return r;
        region = 0;
        return MMS_OK;
    }
};
```

## 事件顺序

1. 宿主保留原生分隔线等已有手势。其余按下事件按区域注册顺序尝试。`MMS_UI_INPUT_PASS` 放行，之前暂存的捕获、焦点请求一并丢弃。所有区域放行后继续原生处理。
2. 仅在本区域 `DOWN` 回调内调用 `capturePointer` 或 `requestFocus`。成功返回 `MMS_OK` 和 `MMS_UI_INPUT_HANDLED` 后，宿主才应用请求。焦点指向当前活动的主窗口。只消费点击且未请求捕获时，不再发送拖动或松手回调。
3. 捕获后 `MOVE`、`UP` 使用同一目标及修订号。`localDip` 以组件左上角为原点，`clientPx` 属于主窗口客户区。移出后保留负值和越界位置。`modifiers` 可含 Shift、Ctrl 和双击标记。成功松手自动释放。
4. `CANCEL` 携带原坐标系中最后一点和 `cancelReason`。Esc、失焦、捕获丢失、隐藏、几何过期、宿主中断、停用、显式释放及回调错误均可能触发。`releasePointer` 可在移动回调或回调外取消自己的捕获。注销正在捕获的区域时，取消先于注销完成。收到取消应丢弃预览和待提交结果。

回调内的事件和处置指针仅当次有效。回调内不得注册、更新、注销或直接修改场景。开放绘制的组件可在 `DOWN` 和 `MOVE` 中向 [`mms.ui.paint`](ui-paint.md) 提交临时图形。已获相应编辑权限的插件可在回调内调用允许该阶段使用的草稿操作。提交请求由宿主在回调返回后复核并执行。

## 失效和重试

| 结果 | 插件处理 |
| --- | --- |
| `MMS_E_STALE` | 重新解析稳定 ID，重新获取几何。确认仍是同一业务目标后更新区域。 |
| `MMS_E_NOT_READY` | 检查可见、启用、发布和手势状态。等状态恢复后再查询。 |
| `MMS_E_UNSUPPORTED` | 该目标未开放输入，保留宿主行为。 |
| `MMS_E_BUSY` | 回调退出或手势结束后再修改注册。 |
| `MMS_E_THREAD` | 切回宿主 UI 线程。 |
| `MMS_E_ARGUMENT` / `MMS_E_NOT_FOUND` | 检查字段、局部矩形及句柄归属和有效期。 |
| `MMS_E_MEMORY` | 检查区域配额及资源，避免逐帧重复注册。 |

布局修订改变后，旧区域不再命中。重复调用 `Attach` 会以新描述更新原句柄，保留注册顺序。几何发布失败时暂停路由，直至宿主再次成功发布。浮窗、替换组件、视口以及旧版插件坐标转发仍需分别验证。
