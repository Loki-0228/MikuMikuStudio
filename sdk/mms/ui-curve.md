# 插值曲线坐标与控制点

在 UI 线程用 `queryService` 取得 [`mms.ui.curve` 1.0](include/mms/ui_curve.h)。当前宿主为 `mms.catalog.main.hotspot.interpolation.curve` 发布视图。按[组件几何](ui-geometry.md)取得目标、实例代次、工程代次和非零几何修订，再调用 `readView`。函数表只支持查询和手势绑定。快照是值拷贝，无需释放。

| 模式 | `value.x` 和 `value.y` | 命中规则 |
| --- | --- | --- |
| `MMS_UI_CURVE_RATE` | 两轴均为 0 到 127，Y 向上。画布纵坐标为 `127 - y` | 在 128 格设计画布中分别检查距横纵中心不超过 4 格的范围。重叠时取第一柄 |
| `MMS_UI_CURVE_VALUE` | 绝对帧号和通道值，允许小数。纵轴范围包含绘制留白 | 取设计画布上半径 8 格内最近的柄，等距取第一柄。边距内会返回范围外的外推值 |

`kind` 区分相机与骨骼。`channel` 是面板选项序号，前四项是位置 XYZ 和旋转，随后相机为距离、视角、全部，骨骼为缩放、全部。数值模式的 `axis` 进一步区分位置 XYZ、旋转 XYZ 及距离和视角或缩放 XYZ。未指定的槽位、骨骼及轴均为 `UINT32_MAX`。速率曲线可能对应多根骨骼。`selectedCount` 只说明选中数量。

仅在 `CONTROLS` 置位时读取两个手柄，顺序为出柄和入柄。`controls[i].value` 是精确值，`localDip` 是对应的绘制中心。`hitTest` 返回指针位置经像素取整后的值。`locate` 把范围内的数据换回组件局部 DIP，域外或被裁剪返回 `MMS_E_NOT_FOUND`。`STEP` 无手柄，`LINEAR` 标识线性数值段。原生 `PREVIEW` 只读，数值预览可超出冻结的纵轴。

速率视图可包含有原生控制点的负帧。`EDITABLE` 描述整个视图，开始手势前还应分别检查 `MMS_UI_CURVE_FIRST_BLOCKED`、`MMS_UI_CURVE_SECOND_BLOCKED`。受限侧仍可命中，见[联动方向](ui-curve-parameters.md)。

数值视图中的帧坐标可以为负数。位置、相机旋转、距离和视角手柄的命中及绘制使用同一份几何和曲线修订。隐藏点会划分子段。支持范围见[负帧数值手柄](ui-curve-parameters.md#负帧数值手柄)。

## 读取当前速率缓存与复制缓冲

`mms.ui.curve` 1.0 的 x64 表为 56 字节。初始化 `MmsUiCurveRateStateV1.h` 并从 UI 线程调用 `readRateState`。无需活动画布或输入权限。返回值是本次调用时的独立副本，读取不会改变选区、绘制或历史。调用失败时保留输出。

- `MMS_UI_RATE_UNIFORM` 表示面板当前具有共同的速率曲线。未置位时 `controls` 可能保留最后一组字节。混合或空选区时不能从这组数推断可操作的手柄。
- `controls` 使用 `x1, y1, x2, y2` 顺序，Y 轴向上。有效原生拖动时提供当前预览，已登记关键帧仍保留提交前的值。原生速率按下、移动和释放对应的 `dragHandle` 为第一柄、第二柄或无。独立插件的草稿、数值曲线及自绘位置分别按其业务与呈现服务查询。
- `clipboard[6]` 保留每列的四个字节。只复制一条相机通道时可在多列读到相同内容。`MMS_UI_RATE_HAS_COPY` 表明第一列已有可用副本，未使用列仍可能包含历史值或初始化标志。检查当前选区和[编辑服务](ui-curve-edit.md)的授权后再操作。
- 要取得可点击的位置，先查当前视图与[接管画布](ui-workspace.md)。缓存不携带几何或编辑授权，不能替代该步骤。

## 用指针预览手柄位置

将示例对象作为[输入区域](ui-input.md)的 `user`，把 `Pointer` 设为 `onPointer`。在插件启动时填入三个 1.0 服务，保活至区域注销。示例只接管手柄，移动时在指针对应的曲线位置绘制方块。移出有效范围后清除方块，终止时由宿主回收[预览层](ui-paint.md)。

```cpp
#include <mms/ui_curve.h>
#include <mms/ui_input.h>
#include <mms/ui_paint.h>

struct CurveMarker {
    MmsUiCurveApiV1 curve;
    MmsUiInputApiV1 input;
    MmsUiPaintApiV1 paint;
    MmsUiCurveViewV1 view{};

    static MmsResult MMS_CALL Pointer(void* user, const MmsUiPointerEventV1* e, uint32_t* action) {
        auto& m = *static_cast<CurveMarker*>(user);
        *action = MMS_UI_INPUT_PASS;
        if (e->kind == MMS_UI_POINTER_UP || e->kind == MMS_UI_POINTER_CANCEL) {
            m.view = {};
            return MMS_OK;
        }
        const bool down = e->kind == MMS_UI_POINTER_DOWN;
        if (down) {
            m.view = {{sizeof(m.view), 1, 0}};
            auto r = m.curve.readView(m.curve.context, &e->target, e->geometryRevision, &m.view);
            if (r == MMS_E_NOT_READY || r == MMS_E_STALE) return MMS_OK;
            if (r) return r;
            if (!(m.view.flags & MMS_UI_CURVE_EDITABLE)) return MMS_OK;
        }
        MmsUiCurveHitV1 hit{{sizeof(hit), 1, 0}};
        auto result = m.curve.hitTest(m.curve.context, &m.view, &e->localDip, &hit);
        if (result && result != MMS_E_NOT_FOUND) return result;
        if (down) {
            if (result || !hit.handle) return MMS_OK;
            if (auto r = m.curve.bindPointer(m.curve.context, &m.view, e->region)) return r;
            if (auto r = m.input.capturePointer(m.input.context, e->region)) return r;
        }
        *action = MMS_UI_INPUT_HANDLED;
        MmsUiGeometryPointV1 p{};
        if (!result) result = m.curve.locate(m.curve.context, &m.view, &hit.value, &p);
        if (result && result != MMS_E_NOT_FOUND) return result;
        MmsUiPaintCommandV1 mark{MMS_UI_PAINT_FILL_RECT, 0xb0ff9900, p.x-2, p.y-2, p.x+2, p.y+2};
        MmsUiPaintListV1 list{{sizeof(list), 1, 0}, e->target, e->geometryRevision,
            result ? nullptr : &mark, result ? 0u : 1u, 0};
        return m.paint.preview(m.paint.context, e->region, &list);
    }
};
```

`bindPointer` 只能用于本区域的按下回调，只绑定一次，与时间轴绑定互斥。捕获还需 `capturePointer` 和 `HANDLED`。`EDITABLE` 表示可以绑定手势，不授予工程写权限。需要更新实际曲线时，另行声明编辑能力并使用[曲线草稿](ui-curve-edit.md)。

窗口重排会改变 `geometryRevision`。选区、通道、区间或手柄改变可单独更新 `curveRevision`。每次传回完整的原始视图。遇到 `MMS_E_STALE` 时丢弃旧值，重新查询目标和视图。混合速率曲线或缺失区间会返回 `MMS_E_NOT_READY`。查询失败时输出保持不变。
