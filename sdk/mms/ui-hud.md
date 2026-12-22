# 视口 HUD、模型拾取与透明窗输入

[现代 Windows x64 完整档](../../docs/abi/windows-gestures.md#如何运行正式版)默认提供 [`mms.ui.hud` 1.0](include/mms/ui_hud.h)。用它给渲染器画出的工具、模型上的热点或自绘桌宠加交互。视口渲染仍走[图形接口](../../docs/PLUGIN_VIEWPORT_RENDERING.md)，独立窗仍走 [`mms.ui.overlay`](include/mms/ui_overlay.h)。输入服务不提供渲染设备、全局鼠标钩子、场景编辑权限或原生窗口句柄。

**要用箭头找一个已知模型？** `pick` 从屏幕点查模型，只能返回命中三角形的投影。反过来从指定模型求屏内位置或屏外方向，再让引擎绘制箭头，见[原生 DX12 现有路径与跨后端 HUD 接口提案](../../docs/abi/viewport-hud.md)。仅显示箭头无需绑定鼠标或手势。

## 入口选择

| 需要的操作 | 调用 |
| --- | --- |
| 只查询鼠标下的模型和三角形 | 在 UI 线程调用 `pick(context, x, y, &hit)`，无需绑定输入。坐标是主窗口客户区有符号像素。 |
| 在模型上放置可拖动的标记 | 绑定 `overlay=0` 并设置 `MMS_UI_HUD_PICK_MODEL`。按下时检查 `event.model`，需要精确落点时在该回调内调用 `pick`。 |
| 自绘工具、罗盘或菜单 | 绑定 `overlay=0`，按自己的图形和 `localDip` 命中，无需遍历模型。空白处返回 `MMS_UI_INPUT_PASS`。 |
| 透明独立窗或桌宠 | 绑定自己的 `DETACHED_WINDOW` 或 `DESKTOP_PET` 句柄，`flags=0`。宿主先检查像素透明度，插件再按自己的绘制内容命中。 |
| 工作区面板或时间轴 | 自有根面板走 [`mms.ui.gesture`](ui-input.md#触屏笔和触控板)。原生时间轴手势由宿主处理，HUD 不能取得时间轴和独占画布的输入。 |

在插件清单的 `capabilities` 声明 `ui.input`、`ui.hud`。需要触屏、笔或触控板时再声明 `ui.gesture`。只有必须依赖此服务的插件才把 `{"id":"mms.ui.hud","major":1,"minMinor":0}` 放进 `requiresServices`。查询完整 1.0 表。未编入返回 `MMS_E_NOT_FOUND`，缺权限返回 `MMS_E_UNSUPPORTED`。Win7 和精简档不提供该服务。

## 从 Alt 拾取复用几何

宿主的 [`VisitViewportHits`](../../src/plugins/model_duplicate.cpp) 共用当前观察矩阵、射线、姿态网格和可见材质筛选。原生 Alt 吸附路径排除当前模型，可以让用户在多处命中间选择，随后执行骨骼编辑。插件的 `pick` 在所有可拾取模型中取最近三角形，包含当前模型。仅查询不弹菜单、不改选择、不吸附骨骼、不写历史。

- `model` 是带代次的 `MmsObjectRef`。不要保存宿主槽号或原生指针。按下时未申请自动拾取或没有命中，事件的模型身份为零。拖动沿用起始身份，离开模型也不会自动换目标。
- `triangle` 为模型三角形序号。`vertex[i]`、`barycentric[i]`、`projectedPx[i]` 按同一角点顺序排列。按 `projectedMask & (1u << i)` 检查每个顶点的投影，有效投影可以落在视口外。用三项权重插值网格属性，寻找屏幕最近的角点则比较有效投影到鼠标的像素距离。
- `position` 和 `normal` 为场景空间命中点与表面法线，`distance` 为沿射线的距离。`revision` 是查询时的场景修订。动画、变形或观察视角变化后应重新查询投影，不能把修订号当作持久的图像标识。
- 输出报头填写 `{sizeof(hit), 1, 0}`。背景、视口外或无可用三角形返回 `MMS_E_NOT_FOUND`，不改输出。主视口不可用时返回 `MMS_E_NOT_READY`。独立窗的客户区坐标不能直接传给主视口查询。
- 自动拾取只发生在鼠标 DOWN 和手势 BEGIN。一次派发内，首次采样的同一点会在放行、重叠绑定及回调内查询间复用，包含未命中。悬停、滚轮和后续移动不会自动扫描。需要连续跟踪时由插件按需查询。
- 这是 CPU 姿态网格的结果，不读取 GPU 帧缓冲。仅着色器产生的顶点位移、纹理透明孔洞和后处理轮廓可能与它不同。使用自定义变形的插件可以按自身几何决定是否接管。

下面的 C 片段演示怎样在按下时取得命中快照。调用者提供已查询的表，在绑定期间保持 `Tool` 有效。示例只接受命中模型的 Alt 加右键或触屏、笔序列。实际工具可在 MOVE 或 UPDATE 用起始快照绘制预览，在取消时撤销预览。

```c
#include <mms/ui_hud.h>

typedef struct Tool {
    MmsUiHudApiV1 api;
    MmsHandle binding;
    MmsUiHudHitV1 start;
} Tool;

static MmsResult MMS_CALL input(void *user, const MmsUiHudEventV1 *e, uint32_t *out) {
    Tool *t = (Tool *)user;
    const int begin = e->gesture ? e->gesture->phase == MMS_UI_GESTURE_BEGIN
                                 : e->kind == MMS_UI_POINTER_DOWN;
    *out = MMS_UI_INPUT_PASS;
    if (begin) {
        if (!e->gesture && !(e->modifiers & MMS_UI_HUD_ALT)) return MMS_OK;
        if (!e->model.id.lo && !e->model.id.hi) return MMS_OK;
        MmsUiHudHitV1 hit = {{sizeof(hit), 1, 0}};
        if (t->api.pick(t->api.context, (int32_t)e->clientPx.x,
                        (int32_t)e->clientPx.y, &hit) != MMS_OK) return MMS_OK;
        t->start = hit;
    }
    *out = MMS_UI_INPUT_HANDLED;
    return MMS_OK;
}

static MmsResult attach(Tool *t) {
    MmsUiGestureCapsV1 caps = {{sizeof(caps), 1, 0}};
    MmsResult r = t->api.queryCaps(t->api.context, 0, &caps);
    if (r != MMS_OK) return r;
    MmsUiHudBindingV1 d = {{sizeof(d), 1, 0}};
    d.mouse = MMS_UI_HUD_RIGHT;
    d.sources = caps.sources;
    d.gestures = caps.gestures & (MMS_UI_GESTURE_TAP | MMS_UI_GESTURE_DRAG |
                                 MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH);
    d.flags = MMS_UI_HUD_PICK_MODEL;
    d.user = t;
    d.onInput = input;
    return t->api.bind(t->api.context, &d, &t->binding);
}
```

## 接管、取消和归还

1. 在 UI 线程调用 `queryCaps`。只有鼠标时仍返回成功，触点来源、手势和触点上限为零。鼠标位可组合左、中、右、悬停和滚轮。仅用鼠标时把 `sources` 与 `gestures` 同时置零。
2. `bind` 复制描述。按 `priority` 从高到低尝试，同优先级按注册顺序。按下或 BEGIN 时返回 `MMS_OK` 并写 `MMS_UI_INPUT_HANDLED` 才接管。视口全部放行后，宿主可继续原生处理。独立窗的 PASS 仅放弃本窗口内的处理权。
3. 鼠标的 `kind` 使用 `MMS_UI_POINTER_DOWN/MOVE/UP/CANCEL` 或 `MMS_UI_HUD_MOUSE_HOVER/WHEEL`。滚轮的 `wheelX/Y` 为有符号 Windows 原始增量。双击、Shift、Ctrl 沿用指针修饰位，Alt 使用 `MMS_UI_HUD_ALT`。悬停和滚轮为独立通知，不取得捕获。
4. 触屏、笔与精确触控板的 `kind`、`button` 均为零，读取借用的 `gesture` 及触点数组。`clientPx` 相对承载窗口，`localDip` 相对交互表面。双指使用中心点。BEGIN 的手势位可能为零，等 UPDATE 或 END 再识别。平移与缩放可以同时触发，按位判断。等距双指移动应按 `translationDip` 更新，不能以 `scale != 1` 为前提。触控板事件用 `MMS_UI_GESTURE_SOURCE_TOUCHPAD` 标识。两个触点的屏幕位置始终是初始光标锚点，可直接用于 HUD 命中和模型查询。
5. 接管后独占序列。处理中放行或报错会取消，不能把半段拖动交给下层。失焦、捕获转移、Esc、几何失效、隐藏或卸载时丢弃临时结果。绑定和解绑、主动 `cancel(context, binding, sequenceId)` 放在直接回调外。跨插件句柄返回 `MMS_E_NOT_FOUND`，序列失效返回 `MMS_E_STALE`。
6. 直接回调只读。不得保存事件指针、重入修改绑定或在其中提交帧和场景编辑。复制必要值后通过 `enqueueUi` 等 UI 调度入口刷新内容。停用前调用 `unbind(context, binding)`，在解绑结束前保留回调与用户数据。

## 透明桌宠的呈现边界

独立窗和桌宠由宿主创建不抢焦点的分层窗口。插件提交与窗口尺寸一致的预乘 BGRA8888，按 `strideBytes` 取行。首帧有效且开启 `VISIBLE` 后才显示。透明度为零的像素不开始输入，非零像素可接收事件。需要整体穿透时设置 `CLICK_THROUGH`。不能依赖在不透明像素上返回 PASS 将点击送给其他进程。

同尺寸换帧和移动窗口保留捕获。改尺寸后重新提交画面。隐藏、开启整窗穿透、跨 DPI 或销毁会撤销活动输入。桌宠必须提供 `onRestoreEditor`，用户关闭桌宠时走恢复入口。支持 `TOPMOST`，不保证多个窗口间固定的全局排序。桌宠不会自动进入导出。`CLIENT` 覆盖层、弹出式编辑视口与完整界面壳未接入此 HUD 表。

x64 下 `MmsUiHudApiV1`、`MmsUiHudBindingV1`、`MmsUiHudEventV1`、`MmsUiHudHitV1` 分别为 56、56、128、152 字节。参见 [C 布局断言](../../tests/ui_catalog_c_layout.c)、[插件输入回放](../../tests/plugins/editor_hud_checks.inc)、[透明窗回放](../../tests/plugins/overlay_hud_checks.inc)和[真实主窗口回放](../../tests/ui_gesture_editor_tests.cpp)。
