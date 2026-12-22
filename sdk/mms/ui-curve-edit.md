# 通过指针编辑插值曲线

同一 1.0 表还提供[独立参数操作](ui-curve-parameters.md)和[模式与通道设置](ui-curve-settings.md)。设置权限可以单独授予，不能开启手柄草稿。以下说明针对真实指针手势。

插件清单中声明 `ui.curve.edit` 能力，按需将 `mms.ui.curve.edit` 1.0 加入 `requiresServices`。在 UI 线程使用 `queryService` 获取[函数表](include/mms/ui_curve_edit.h)。读取曲线、输入区域和曲线编辑分别使用 `mms.ui.curve`、`mms.ui.input`、`mms.ui.curve.edit`。查询和绘制插件无需申请编辑服务。

## 绑定手势起点

原生插值区和[插件自己的面板](ui-input.md)可共用一套手柄草稿。选择哪条路径取决于本次按下事件中的目标元素。

| 起点 | 在当前区域的直接 `DOWN` 回调中 |
| --- | --- |
| 原生插值区 | 读取[当前曲线](ui-curve.md)，命中一个手柄，依次调用 `capturePointer`、`bindPointer`、`beginDraft`。宿主检查命中的手柄。 |
| 插件自有工作区面板 | 另声明 `ui.curve.parameters`，调用 `readParameters` 取得当前业务选区。使用绘制手柄时的同一变换和 `event.localDip` 命中。调用 `capturePointer` 和 `beginDraft`，直接传入本区域及手柄编号。 |

面板应在绘制时读取一份参数，在按下时重新读取，核对工程、场景、曲线修订、目标和控件状态。若旧画面与当前目标不一致，放弃本次手势并刷新。宿主把当次读取的副本与本区域绑定。画面准备期间的读取、上一个放行的区域以及其他插件的读取均不授予本区域编辑权。命中规则由面板所有者定义，不必查找原生画布，不能借此操作其他面板。

## 手势的生命周期

1. 绑定起点后返回 `HANDLED`。宿主接受按下后才创建业务草稿。区域放行会撤销请求。
2. 在 `MOVE` 中把曲线坐标传给 `updateDraft`。速率使用 0 到 127 的整数，Y 向上。数值使用区间内的绝对帧和通道值，支持小数和超出原显示范围的纵向拖动。一次回调中的多次成功更新只采用最后一次。`readDraft` 查询上一次生效的位置，可能受邻柄约束。原生插值区由宿主绘制预览。自有面板在直接回调中用按下时的参数、同一手柄和本次请求调用 `previewParameter`，以返回的有效落点绘制。始终把原请求传给 `updateDraft`，避免二次拟合损失精度。
3. 在 `UP` 中用最终落点再次调用 `updateDraft`，再调用 `commitDraft`。这一步只请求提交。待回调成功返回、捕获释放、目标和选区复核通过后，宿主才提交共同历史。拖回原值不新增历史。遗漏最终位置、遗漏提交、放行、取消和回调错误都不会提交。
4. 在后续 UI 调度中查询 `readResult`。调用返回 `MMS_E_BUSY` 表示仍在处理，返回 `MMS_OK` 时再判断 `outcome`。成功包括无变化，`MMS_E_CANCELLED` 表示丢弃，其他错误表示宿主拒绝。只保留本插件最近一次成功开启的草稿结果，新草稿使旧句柄失效。

插件可在 `MOVE` 或 `UP` 中调用 `cancelDraft`。Esc、焦点或捕获丢失、通道变化、几何过期、区域注销与停用也会取消。在 `CANCEL` 中只清除插件的临时状态。保留句柄即可查询终态，无需释放。不要在回调中等待结果或写工程。服务没有通用场景写权限，区域、目标、工程和手柄都不能在拖动途中换绑。

自有面板应在取消时清除临时绘制，在提交完成后重新调用 `readParameters` 刷新。数值命令的 `applyParameter` 仍只允许在直接命令回调中调用。自有面板可参考[真实 DLL 示例](../../tests/plugins/ui_panel_curve_probe.inc)。

## 在原生插值区保留手柄相对按下点的偏移

示例将三个服务表在启动时填入，将对象作为区域的 `user`。数值模式按四分之一帧吸附，速率模式按原始整数格移动。在手柄边缘按下并原地松开，保留原始精确值。移出有效区域时保留最后一次预览，若在区域外松手则取消。

```cpp
#include <mms/ui_curve_edit.h>
#include <mms/ui_input.h>
#include <algorithm>
#include <cmath>

struct CurveTool {
    MmsUiCurveApiV1 curve;
    MmsUiInputApiV1 input;
    MmsUiCurveEditApiV1 edit;
    MmsUiCurveViewV1 view{};
    MmsUiGeometryPointV1 press{}, original{};
    MmsHandle draft = 0;

    static MmsResult MMS_CALL Pointer(void* user, const MmsUiPointerEventV1* e, uint32_t* action) {
        auto& t = *static_cast<CurveTool*>(user);
        *action = MMS_UI_INPUT_PASS;
        if (e->kind == MMS_UI_POINTER_CANCEL) return MMS_OK;
        const bool down = e->kind == MMS_UI_POINTER_DOWN;
        const bool up = e->kind == MMS_UI_POINTER_UP;
        if (down) {
            t.view = {{sizeof(t.view), 1, 0}};
            if (t.curve.readView(t.curve.context, &e->target, e->geometryRevision, &t.view) ||
                !(t.view.flags & MMS_UI_CURVE_EDITABLE)) return MMS_OK;
        }
        MmsUiCurveHitV1 hit{{sizeof(hit), 1, 0}};
        auto r = t.curve.hitTest(t.curve.context, &t.view, &e->localDip, &hit);
        if (down) {
            if (r || !hit.handle) return MMS_OK;
            const auto blocked = hit.handle == MMS_UI_CURVE_FIRST ?
                MMS_UI_CURVE_FIRST_BLOCKED : MMS_UI_CURVE_SECOND_BLOCKED;
            if (t.view.flags & blocked) return MMS_OK;
            if ((r = t.input.capturePointer(t.input.context, e->region))) return r;
            if ((r = t.curve.bindPointer(t.curve.context, &t.view, e->region))) return r;
            if ((r = t.edit.beginDraft(t.edit.context, e->region, hit.handle, &t.draft))) return r;
            t.press = hit.value;
            t.original = t.view.controls[hit.handle - 1].value;
            *action = MMS_UI_INPUT_HANDLED;
            return MMS_OK;
        }
        *action = MMS_UI_INPUT_HANDLED;
        if (r == MMS_E_NOT_FOUND)
            return up ? t.edit.cancelDraft(t.edit.context, t.draft) : MMS_OK;
        if (r) return r;
        auto p = t.original;
        const double dx = hit.value.x - t.press.x;
        p.x += dx;
        p.y += hit.value.y - t.press.y;
        if (t.view.mode == MMS_UI_CURVE_VALUE && dx != 0) p.x = std::round(p.x * 4) / 4;
        p.x = std::clamp(p.x, t.view.xMin, t.view.xMax);
        if (t.view.mode == MMS_UI_CURVE_RATE) p.y = std::clamp(p.y, 0., 127.);
        if ((r = t.edit.updateDraft(t.edit.context, t.draft, &p))) return r;
        return up ? t.edit.commitDraft(t.edit.context, t.draft) : MMS_OK;
    }
};
```

接口拒绝跨线程访问、其他插件的句柄、合成的命中手柄以及回调外的更新。错误不覆盖输出。重新布局或切换曲线后应重新取得目标与视图。不要靠重复提交、发送窗口消息或直接改键池处理失败。

速率编辑可以同时修改正负帧。若当前联动会覆盖缺少原生控制点的相邻键，`beginDraft` 对[受限方向](ui-curve-parameters.md)返回 `MMS_E_UNSUPPORTED`。命中测试仍报告手柄，插件可在按下前显示原因，避免请求捕获。
