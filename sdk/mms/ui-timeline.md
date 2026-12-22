# 时间轴坐标与轨道身份

通过 [`mms.ui.timeline` 1.0](include/mms/ui_timeline.h) 在 UI 线程查询时间轴。点和矩形使用[组件局部 DIP](ui-geometry.md)，与[指针事件](ui-input.md)和[绘制图层](ui-paint.md)一致。分隔线归右侧或下方单元。返回的矩形包含左上边界，不包含右下边界。第一格和最后一格可能只露出一部分。

| 组件目录 ID | `part` | `locate` 参数 |
| --- | --- | --- |
| `mms.catalog.main.hotspot.timeline.ruler` | `MMS_UI_TIMELINE_RULER` | 有符号帧号、`UINT32_MAX` |
| `mms.catalog.main.hotspot.timeline.grid` | `MMS_UI_TIMELINE_GRID` | 有符号帧号、可视行 |
| `mms.catalog.main.hotspot.timeline.tracks` | `MMS_UI_TIMELINE_TRACKS` | `0`、可视行 |

`readView` 接收目标和精确的非零几何修订。返回的值可以复制，无需释放。用同一份视图调用 `hitTest` 或 `locate`。单元用 `kind` 区分相机、灯光、自阴影、重力、附件、骨骼、表情、显示、组头和空行。横向滚动后，`frame` 仍是工程中的实际帧号。轨道列只有行，标尺只有列。

- 全局视图的前四行固定，随后是附件。`ownerSlot` 表示模型或附件槽，`index` 表示骨骼、表情或展示组编号。没有对应编号时返回 `UINT32_MAX`。同一表情可以出现在多个可视行。可视行已经计入纵向滚动，无需再加 `listScroll`。
- `MMS_UI_TIMELINE_GROUP` 可能代表多条轨道。`MMS_UI_TIMELINE_COLLAPSED` 表示折叠。`MMS_UI_TIMELINE_EMPTY` 用于没有轨道的行或标尺。即使没有关键帧，网格中有轨道的单元仍有轨道身份。不能根据行号推断关键帧槽位。
- `scrollRevision` 跟踪横向首帧，`rowsRevision` 跟踪轨道排列、归属与纵向滚动。窗口重排和内部边界变化由 `geometryRevision` 跟踪。查询不锁定场景、关键帧或选区。业务写入仍需单独核对源对象和编辑权限。

## 拖动时高亮网格单元

在插件启动时通过 `queryService` 取得下面三个服务的 1.0 函数表。把对象作为区域的 `user`，`Pointer` 作为 `onPointer`，保活到区域注销。此例只接管有单一轨道的起点，移出组件时清除临时图形。松手或取消后由宿主回收临时层。

```cpp
#include <mms/ui_timeline.h>
#include <mms/ui_input.h>
#include <mms/ui_paint.h>

struct GridMarker {
    MmsUiTimelineApiV1 timeline;
    MmsUiInputApiV1 input;
    MmsUiPaintApiV1 paint;
    MmsUiTimelineViewV1 view{};

    static MmsResult MMS_CALL Pointer(void* user, const MmsUiPointerEventV1* e, uint32_t* action) {
        auto& m = *static_cast<GridMarker*>(user);
        *action = MMS_UI_INPUT_PASS;
        if (e->kind == MMS_UI_POINTER_UP || e->kind == MMS_UI_POINTER_CANCEL) {
            m.view = {};
            return MMS_OK;
        }
        const bool down = e->kind == MMS_UI_POINTER_DOWN;
        if (down) {
            m.view = {{sizeof(m.view), 1, 0}};
            if (auto r = m.timeline.readView(m.timeline.context, &e->target, e->geometryRevision, &m.view))
                return r;
            if (m.view.part != MMS_UI_TIMELINE_GRID) return MMS_OK;
        }
        MmsUiTimelineCellV1 cell{{sizeof(cell), 1, 0}};
        const auto result = m.timeline.hitTest(m.timeline.context, &m.view, &e->localDip, &cell);
        if (result != MMS_OK && result != MMS_E_NOT_FOUND) return result;
        const bool single = result == MMS_OK && cell.kind <= MMS_TIMELINE_DISPLAY;
        if (down) {
            if (!single) return MMS_OK;
            if (auto r = m.timeline.bindPointer(m.timeline.context, &m.view, e->region)) return r;
            if (auto r = m.input.capturePointer(m.input.context, e->region)) return r;
        }
        *action = MMS_UI_INPUT_HANDLED;
        MmsUiPaintCommandV1 fill{MMS_UI_PAINT_FILL_RECT, 0x8066ccff,
            cell.left, cell.top, cell.right, cell.bottom};
        MmsUiPaintListV1 list{{sizeof(list), 1, 0}, e->target, e->geometryRevision,
            single ? &fill : nullptr, single ? 1u : 0u, 0};
        return m.paint.preview(m.paint.context, e->region, &list);
    }
};
```

`bindPointer` 只允许当前区域的直接按下回调绑定一次。重复绑定返回 `MMS_E_CONFLICT`。绑定后若滚动或重排使视图过期，重绘跳过旧预览，宿主在后续输入或验证时发送一次 `MMS_UI_CANCEL_STALE` 并释放捕获。持久绘制层由插件自行按新视图更新。

## 受控视口滚动与播放头跳转

`mms.ui.timeline` 1.0 函数表在 x64 下为 80 字节，偏移 48 提供 `applyScroll`，偏移 56 提供 `seekFrame`，偏移 64 提供 `setEditMode`，偏移 72 提供 `selectActiveModel`。只读查询无需额外能力；`applyScroll` 需 `ui.timeline.scroll` + `ui.command`，`seekFrame` 需 `ui.timeline.seek` + `ui.command`，`setEditMode` / `selectActiveModel` 需 `ui.timeline.mode` + `ui.command`，且均只能在当前插件的直接命令回调内执行。

- 传入当前未过期的 `MmsUiTimelineViewV1` 与 24 字节 `MmsUiTimelineScrollV1`（`mask` 为 `MMS_UI_TIMELINE_SCROLL_FRAME` / `MMS_UI_TIMELINE_SCROLL_ROW` 的非空子集，`reserved` 必须为 `0`）。
- 部件轴向受限：`MMS_UI_TIMELINE_RULER` 仅允许 `FRAME`，`MMS_UI_TIMELINE_TRACKS` 仅允许 `ROW`（跨轴返回 `MMS_E_UNSUPPORTED`），`MMS_UI_TIMELINE_GRID` 支持单轴或双轴原子提交。
- 目标坐标按原生滚动条边界钳制（横向 `[frame_limits::minimum, frame_limits::maximum - max(1, page)]`；纵向相机模式 `[0, max(0, accessoryCount - 1)]`，模型模式 `[0, max(0, boneListRows - 2)]`）。钳制后无变化时保留 `scrollRevision` 与 `rowsRevision` 并跳过重绘。
- 与选择和曲线直接命令共用单一待提交槽位；回调失败或发布前撤权会自动恢复原帧号、原 `scrollRevision` 与原行偏移。提交不触发场景求值、工程脏标记、播放头或共同撤销历史。
- `seekFrame` 接收未过期的 `MmsUiTimelineViewV1`、有符号 `targetFrame`（按 `[frame_limits::minimum, frame_limits::maximum]` 钳制）及 `flags`（`MMS_UI_TIMELINE_SEEK_REVEAL` 的子集）。自动播放期间返回 `MMS_E_BUSY`；未传 `SEEK_REVEAL` 时保持原 `firstFrame` 与 `scrollRevision`；幂等无变化时跳过求值与重绘；提交后刷新当前帧编辑框与场景姿态，不产生撤销/重做历史。
- `setEditMode` 接收 `MMS_EDIT_MODE_*`（定义于 `timeline.h`），拒绝未知值与 `MMS_EDIT_MODE_TOOL_DRAG`（`MMS_E_ARGUMENT`）、当前配置禁用模式（`MMS_E_UNSUPPORTED`）及相机模式下的非 `MMS_EDIT_MODE_NONE`（`MMS_E_CONFLICT`）；提交后刷新骨骼模式面板，不产生撤销历史。
- `selectActiveModel` 传入 `NULL` 或全零 `MmsObjectRef` 切换至相机模式，传入已加载模型的 `MmsObjectRef` 激活该模型（代次过期返回 `MMS_E_STALE`，未找到返回 `MMS_E_NOT_FOUND`，部分为零返回 `MMS_E_ARGUMENT`）；重复选择当前活动目标为幂等无操作并保留当前 `editMode`；不产生撤销历史。

## 查询失败

`locate` 和 `hitTest` 只确定单元。要检查已提交键、区分固定根键和普通选中键，或拖动选区，请使用[时间轴编辑服务](ui-timeline-edit.md)。

输出结构先填 `h`。失败时原值保留。范围外返回 `MMS_E_NOT_FOUND`，过期返回 `MMS_E_STALE`，对象列表待刷新时返回 `MMS_E_BUSY`，几何或行表尚不可用时返回 `MMS_E_NOT_READY`。工作线程收到 `MMS_E_THREAD`。遇到过期或暂不可用的映射，结束当前操作，在 UI 就绪后重新解析组件。不要把旧行号直接用于新视图。
