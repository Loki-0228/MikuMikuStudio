# 通过指针移动时间轴选区

在清单中声明 `ui.input`、`ui.timeline.edit`，在 UI 线程查询 [`mms.ui.input`](ui-input.md)、[`mms.ui.timeline`](ui-timeline.md) 和 [`mms.ui.timeline.edit`](include/mms/ui_timeline_edit.h) 的 1.0 函数表。注册区域还需要当前组件的几何修订。只想查询轨道和帧的插件可以单独使用 `mms.ui.timeline`。

当前 `mms.ui.timeline.edit` 1.0 在 x64 下为 80 字节。原生网格使用下面的完整流程。自绘时间轴将第 1、2 步换成[面板内按业务键选中并移动](selection.md#插件面板中的整组移动)，从第 3 步开始共用草稿和历史。

## 从按下到提交

1. 在注册区域的直接 `DOWN` 回调中，使用事件携带的目标、几何修订和局部 DIP 读取网格、命中单元。`readKey` 返回该格的**已提交**键标记。空格返回 `MMS_E_NOT_FOUND`，组、折叠单元和非网格区域不提供单键操作。`MMS_TIMELINE_SELECTED` 表示选中，`MMS_UI_TIMELINE_KEY_FIXED` 表示固定。根键即使被选中也不可移动。
2. 对可移动的已选键，依次请求 `capturePointer`、`bindPointer`、`beginDraft` 并返回 `HANDLED`。宿主使用实际按下点复核锚点和所属区域，捕获成功后冻结同一时间轴的选区。插件不能指定任意待修改的键。按下时放行会丢弃请求。
3. 在 `MOVE` 中将锚点的目标**绝对帧**传给 `updateDraft`。目标帧及它与原帧的差均须在 −2147483646 至 2147483646 之间。错误请求保留上一次成功请求。一次回调只采用最后一次有效请求。宿主根据邻键、零帧和轨道约束取共同位移。`readDraft` 读取最近一次已生效的锚点帧，回调内刚请求的位置尚未生效。绘制指针标记可用同一区域的 [`preview`](ui-paint.md)。
4. 在 `UP` 中再次调用 `updateDraft` 并请求 `commitDraft`。宿主在回调成功、捕获释放和来源复核后提交。实际移动形成一条共同历史，回到起点不新增历史。`MOVE` 或 `UP` 可显式调用 `cancelDraft`。遗漏最终位置或提交、放行、回调失败、滚动、重排、失焦、Esc、主窗口菜单或快捷命令、卸载都会终止手势。收到 `CANCEL` 时清除插件的临时状态。
5. 保留句柄，在后续 UI 调度中查询 `readResult`。调用返回 `MMS_E_BUSY` 时继续等待后续调度。调用返回 `MMS_OK` 时检查输出，`MMS_OK` 包括无变化，`MMS_E_CANCELLED` 表示丢弃，其他错误表示宿主拒绝。仅保留同插件最近一次时间轴草稿的结果。所有查询失败均保留原输出。
6. 仅在 `readResult` 调用成功且输出为 `MMS_OK` 后，用 `readCommittedFrame(context, draft, &frame)` 获取最终锚点。最后一次 `UP` 可能改变受约束的落点。无位移提交返回原帧，之后改选不改变该结果。新移动开始后旧句柄过期。活跃时返回 `MMS_E_BUSY`，取消或提交被拒时返回相应错误，均不改写输出。后端也可能以 `MMS_E_BUSY` 拒绝提交，因此要用 `readResult` 区分等待和失败。

## 组与附件

折叠组可通过 [显式选区](selection.md#折叠组移键) 发起移动。附件以业务槽和来源快照为准，滚出视区的选中轨道仍参与约束。能精确转换的原生附件键允许越过零帧。零帧固定，拖到零时预览停在来向一侧的可用位置。存在无法无损转换的旧线性插值、自定义曲线或附加字段时，移动限于当前存储侧。请以 `readDraft` 的有效帧和 `readResult` 的最终状态为准。

## 将目标吸附到偶数帧

启动时填入三个服务表，把对象作为输入区域的 `user`。示例允许返回奇数原帧，离开网格时保留上一次预览，若在外部松手则取消。落在其他行只取横向帧号，不改变原始轨道。

```cpp
#include <mms/ui_timeline_edit.h>
#include <mms/ui_input.h>

struct MoveSelection {
    MmsUiInputApiV1 input;
    MmsUiTimelineApiV1 grid;
    MmsUiTimelineEditApiV1 edit;
    MmsUiTimelineViewV1 view{};
    MmsHandle draft = 0;
    int32_t origin = 0;

    static MmsResult MMS_CALL Pointer(void* user, const MmsUiPointerEventV1* e, uint32_t* action) {
        auto& t = *static_cast<MoveSelection*>(user);
        *action = MMS_UI_INPUT_PASS;
        if (e->kind == MMS_UI_POINTER_CANCEL) return MMS_OK;
        const bool down = e->kind == MMS_UI_POINTER_DOWN;
        const bool up = e->kind == MMS_UI_POINTER_UP;
        if (down) {
            t.view = {{sizeof(t.view), 1, 0}};
            if (t.grid.readView(t.grid.context, &e->target, e->geometryRevision, &t.view) ||
                t.view.part != MMS_UI_TIMELINE_GRID) return MMS_OK;
        }
        MmsUiTimelineCellV1 cell{{sizeof(cell), 1, 0}};
        auto r = t.grid.hitTest(t.grid.context, &t.view, &e->localDip, &cell);
        if (down) {
            uint32_t flags = 0;
            if (r || t.edit.readKey(t.edit.context, &t.view, cell.frame, cell.row, &flags) ||
                !(flags & MMS_TIMELINE_SELECTED) || (flags & MMS_UI_TIMELINE_KEY_FIXED)) return MMS_OK;
            if ((r = t.input.capturePointer(t.input.context, e->region))) return r;
            if ((r = t.grid.bindPointer(t.grid.context, &t.view, e->region))) return r;
            if ((r = t.edit.beginDraft(t.edit.context, e->region, &t.draft))) return r;
            t.origin = cell.frame;
            *action = MMS_UI_INPUT_HANDLED;
            return MMS_OK;
        }
        *action = MMS_UI_INPUT_HANDLED;
        if (r == MMS_E_NOT_FOUND)
            return up ? t.edit.cancelDraft(t.edit.context, t.draft) : MMS_OK;
        if (r) return r;
        auto frame = cell.frame;
        if (frame != t.origin && frame % 2) frame += frame < 0 ? -1 : 1;
        if ((r = t.edit.updateDraft(t.edit.context, t.draft, frame))) return r;
        return up ? t.edit.commitDraft(t.edit.context, t.draft) : MMS_OK;
    }
};
```

手势失效后重新获取组件和网格视图。视图修订描述坐标映射，不能证明键数据或选区仍然有效。完整读回、建立选区及同一次按下中的选中与移动使用[选区服务](selection.md)。获取折叠组的成员或从空白区域开始选择时，使用[矩形查询和框选](timeline-marquee.md)。给替换面板发布完整轨道语义仍需单独验证。
