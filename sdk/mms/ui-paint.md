# 组件绘制层与拖动预览

[`mms.ui.paint` 1.0](include/mms/ui_paint.h) 在主窗口的时间轴标尺、关键帧网格、轨道名称列和插值曲线上叠加二维图形。插件只提交值，不接收窗口、设备上下文或宿主位图地址。所有入口都在 UI 线程调用。宿主分别授予读取几何、绘制和输入权限。绘制不吞掉点击，也不修改布局、场景或撤销栈。

先在[组件几何](ui-geometry.md)中取得 `target` 和 `geometryRevision`。绘制与[输入区域](ui-input.md)使用同一版组件局部 DIP，原点是组件左上角。无需再次乘以应用缩放比例。控件未开放绘制时返回 `MMS_E_UNSUPPORTED`，隐藏、布局未发布或不可用时返回 `MMS_E_NOT_READY`。

[工作区接管](ui-workspace.md)生效时，原生曲线底图和该画布上的普通持久层暂停显示。只有接管帧与其捕获中的临时图形参与回放。释放后，仍有效的持久层按原顺序恢复。带自定义命中的预览使用 `previewCanvas`，以便同时发布像素和命中范围。普通非空 `preview` 期间只读几何服务返回空手柄列表。

## 持久图层

1. 在回调外调用 `createLayer`，传入当前目标和修订号。图层绑定插件实例、元素、组件实例和工程代次。后创建的层显示在较早的层上方。
2. 调用 `submit` 整批替换内容。宿主在返回前校验并复制绘制结果，调用后可释放命令数组和独立的几何租约。所有命令都会裁剪到目标范围。若任一命令无效或分配失败，同一版几何下的上一份有效画面保留。空列表清除内容。
3. 几何修订变化后，旧画面失效。若目标实例与工程未变，可以用新修订向原句柄提交。遇到重建、工程切换或目标消失时，销毁原句柄，按稳定 ID 重新解析组件并核对业务对象。
4. 用 `destroyLayer` 移除图层。即使目标已过期，持有者也可以回收句柄。停止插件会自动回收剩余图层。

## 拖动中的临时图形

`preview` 仅在本插件当前区域的 `DOWN`、`MOVE` 直接回调内可用。使用事件携带的区域、目标和几何修订提交。回调内不能创建、修改或销毁持久层。宿主先暂存结果，确认插件成功接管并捕获指针后才显示。事件放行或失败时丢弃暂存内容。捕获期间只有一个临时顶层，成功松手、取消、失焦、重排失效或卸载都会撤掉它。

下面的 `Marker` 可作为输入区域的 `user`，`Marker::Point` 作为 `onPointer`。在注册之前执行 `Connect`，并保活对象直到注销。`DrawBand` 示例在已有持久层上绘制半透明选区及一条基准线。业务提交需另行授权。

```cpp
#include <mms/ui_input.h>
#include <mms/ui_paint.h>

struct Marker {
    MmsUiPaintApiV1 paint{};
    MmsUiInputApiV1 input{};

    MmsResult Connect(const MmsHostV1& host) {
        constexpr char draw[] = MMS_UI_PAINT_SERVICE, events[] = MMS_UI_INPUT_SERVICE;
        if (auto r = host.queryService(host.context, {draw, sizeof(draw)-1},
                                       1, 0, sizeof(paint), &paint)) return r;
        return host.queryService(host.context, {events, sizeof(events)-1},
                                 1, 0, sizeof(input), &input);
    }

    MmsResult DrawBand(MmsHandle layer, const MmsUiGeometrySnapshotV1& v) {
        const MmsUiPaintCommandV1 cmds[] = {
            {MMS_UI_PAINT_PUSH_CLIP, 0, 0, 0, v.widthDip, v.heightDip},
            {MMS_UI_PAINT_FILL_RECT, 0x60964520u, 3, 0, 20, v.heightDip},
            {MMS_UI_PAINT_LINE, 0xff964520u, 3, 0, 3, v.heightDip},
            {MMS_UI_PAINT_POP_CLIP}
        };
        const MmsUiPaintListV1 list{{sizeof(list), 1, 0}, v.target, v.geometryRevision,
                                    cmds, 4, 0};
        return paint.submit(paint.context, layer, &list);
    }

    static MmsResult MMS_CALL Point(void* user, const MmsUiPointerEventV1* e,
                                    uint32_t* disposition) {
        auto& m = *static_cast<Marker*>(user);
        *disposition = MMS_UI_INPUT_HANDLED;
        if (e->kind == MMS_UI_POINTER_DOWN) {
            if (auto r = m.input.capturePointer(m.input.context, e->region)) return r;
        } else if (e->kind != MMS_UI_POINTER_MOVE) return MMS_OK;
        const auto p = e->localDip;
        const MmsUiPaintCommandV1 dot{MMS_UI_PAINT_FILL_RECT, 0xff964520u,
                                      p.x-2, p.y-2, p.x+2, p.y+2};
        const MmsUiPaintListV1 list{{sizeof(list), 1, 0}, e->target, e->geometryRevision,
                                    &dot, 1, 0};
        return m.paint.preview(m.paint.context, e->region, &list);
    }
};
```

## 指令与预算

颜色沿用画布的 `0xAABBGGRR`，输入为非预乘透明度。矩形和裁剪都用两个角表示，左上包含、右下排除。线段包含两端，线宽为一个设备像素。裁剪范围可以嵌套，弹栈命令的其余字段须为零。禁止非有限坐标、反向或空矩形、未知指令和未闭合的裁剪栈。

| 限制 | 当前上限 |
| --- | --- |
| 每插件与全局持久层 | 16 和 64 |
| 每次提交的指令数与裁剪深度 | 4,096 和 32 |
| 单层可见内容外接矩形 | 4,194,304 像素 |
| 每插件与全局已发布图层像素 | 16,777,216 和 33,554,432 |
| 单批裁剪后累计填充面积与线段步数 | 16,777,216 |
| 组件局部坐标转像素后的绝对值 | 16,777,216 |

线程不符返回 `MMS_E_THREAD`，持久层操作在只读回调中返回 `MMS_E_BUSY`。跨插件使用句柄、坏描述、越界指令数或裁剪深度返回 `MMS_E_ARGUMENT`。已销毁的句柄返回 `MMS_E_NOT_FOUND`。旧代次和修订返回 `MMS_E_STALE`。超出图层、像素或工作量预算以及分配失败返回 `MMS_E_MEMORY`。建议只更新变化的图形，并把相距较远的内容放入不同层。
