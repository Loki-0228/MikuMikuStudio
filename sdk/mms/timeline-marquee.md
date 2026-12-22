# 矩形查询和框选

在 UI 线程使用 [`mms.selection` 1.0](include/mms/selection.h)。[完整选区](selection.md)包含视区外已选键。矩形查询列出当前网格矩形内的全部键，包含未选键和固定零帧。框选草稿保存按下时的成员和当前矩形，插件可以在松手前显示预览。

需要观察原生编辑器时，使用 [`mms.timeline` 1.0](include/mms/timeline.h) 的 `readView`。传入带完整 56 字节头大小的 `MmsTimelineViewV1` 和 `nullptr, 0` 只读元数据（偏移 48 为有符号当前播放头 `currentFrame`，偏移 52 为 `editMode`；内嵌它的 `MmsModelTracksV1` 为 112 字节）。`marqueeAnchorX`、`marqueeAnchorY` 是原生时间轴画布模板中的起点，含轨道列表与标尺区域，释放后仍会保留。活动状态由 `MMS_TIMELINE_MARQUEE` 判断。绘制和输入应按当前组件的 `mms.ui.timeline` 几何转换，避免将这些模板坐标当成屏幕像素或本插件的草稿。

## 全局行名选择

`readView` 返回的 `globalRowMask` 在 `MmsTimelineViewV1` 中偏移 36，使用原先的预留空间。`readModelTracks` 内嵌的 `view` 也包含它。两者均为 1.0。只要行标志时，调用 `readView(context, &view, nullptr, 0)`，成功后用 `view.globalRowMask & (1u << kind)` 查询。`kind` 只允许 `MMS_TIMELINE_CAMERA`、`MMS_TIMELINE_LIGHT`、`MMS_TIMELINE_SHADOW`、`MMS_TIMELINE_GRAVITY`，依次为位 0 至 3。允许全空或多行，高位为零。

即使处在模型模式、没有可见键或选择修订不变，仍应以本次成功采样为准。`mms.selection.readTimeline` 读取关键帧选区，`readAccessoryTracks` 分别报告附件的行标志和当前槽。请勿从这些状态推算全局行，或将行名高亮当成选中了该轨的所有键。获取行名几何时，用 `mms.ui.timeline` 的 `TRACKS` 视图按当前模式解析。此字段只读。

## 自有面板的框选

插件绘制的行可与原生时间轴完全不同。按活动工程和对象读取轨道，交给 [`mms.selection` 1.0](selection.md) 的是业务身份和面板自己的行号。以下三个入口的 x64 偏移依次为 128、136 和 144，完整函数表为 176 字节。

1. `readPanelRange` 需要 `selection.timeline.read` 或 `selection.timeline.edit`。取得 `readTimeline` 的完整选区头，给出可见帧与行的闭区间 `bounds`，以及 `MmsTimelinePanelTrackV1` 数组。每项含 `kind, ownerSlot, index, row`，前三项沿用[业务键身份](selection.md)。空行省略，多个成员共用一个行号即可表示汇总行，同一轨道可出现多次。所有给出的行号都要在区间内。空映射用 `nullptr, 0`。返回的每个键只出现一次，含未选键与零帧，标志为零。短缓冲只回填数量，其他失败保留输出。
2. `beginPanelMarquee` 需要 `selection.timeline.edit` 和 `ui.input`。按本插件工作区面板的几何修订注册区域。在直接 `DOWN` 回调中请求捕获，用绘制时相同的局部 DIP 变换确定起始帧和行，传入面板映射和操作。无需绑定原生网格。成功后返回 `MMS_UI_INPUT_HANDLED`。宿主复制映射和边界，冻结实际存在的键。后续调用无需持有原数组。
3. 每次直接 `MOVE` 或 `UP` 调用 `updatePanelMarquee(context, draft, frame, row)`。面板应把越界指针限制到自己显示的边缘单元，越界帧或行会返回 `MMS_E_NOT_FOUND`。可立即调用 `readMarquee` 取得规范化的矩形和候选键。结果是框内成员，`ADD` 和 `REMOVE` 须结合原选区绘制最终效果。选区尚未发布。
4. `UP` 必须重新采样成功，随后调用 `commitMarquee`。回调成功退出、释放捕获并复核工程、选区、成员及实际面板后才发布。空框 `REPLACE` 清除选区。取消用 `cancelMarquee`，终态用 `readMarqueeResult`。这些操作不创建编辑历史。宿主会识别面板几何或捕获变化。若插件自己改变内部行序、缩放或滚动，应先调用 [invalidatePanelMapping](ui-input.md#面板内部滚动与重排)，成功后以新几何重建绘制和输入区域。

例如把相机和灯光折叠到第 0 行，同时在第 2 行显示相机，保留第 1 行空白。

```cpp
const MmsTimelinePanelTrackV1 rows[] = {
    {MMS_TIMELINE_CAMERA, UINT32_MAX, UINT32_MAX, 0},
    {MMS_TIMELINE_LIGHT,  UINT32_MAX, UINT32_MAX, 0},
    {MMS_TIMELINE_CAMERA, UINT32_MAX, UINT32_MAX, 2}
};
const MmsTimelineRangeV1 bounds{-20, 120, 0, 2};
auto r = input.capturePointer(input.context, event.region);
if (r == MMS_OK)
    r = selection.beginPanelMarquee(selection.context, event.region, &source,
        rows, 3, &bounds, frame, row, MMS_SELECTION_REPLACE, &draft);
```

对同一手势反复查询请使用 `readMarquee`。独立查询 `readPanelRange` 需要重新采样，适用于按下前或重建面板后的数据准备。参考[普通 DLL 用例](../../tests/plugins/ui_panel_marquee_probe.inc)。

## 模型的完整行和业务键

在所有者线程查询 [`mms.timeline` 1.0](include/mms/timeline.h)。x64 函数表为 48 字节。`readView`、`readAccessoryTracks`、`readModelTracks` 和 `readModelTrackLabels` 的偏移依次为 16、24、32 和 40。宿主和插件须用同一份头文件重编。模型轨道的读取本身不授予选区或编辑权限。

1. 初始化 `MmsModelTracksV1.h`，调用 `readModelTracks(context, &out, tracks, capacity, keys, keyCapacity)`。两组缓冲互相独立，均由调用方持有，不能与对方或输出头重叠。轨道数组传 `nullptr, 0` 时仍能读到总条数 `count`。键数组传 `nullptr, 0` 时跳过键扫描，`view.keyCount` 为零。需要探测键数量时传非空键缓冲和零容量。
2. 短缓冲返回 `MMS_E_MEMORY`，仅发布 `count` 与 `view.keyCount`。按对应数组需求增容并重新采样，使用最后一次成功调用的完整结果。没有更大需求时不要反复重试。无活动模型返回 `MMS_E_NOT_FOUND`。跨线程、重入、过期、卸载和其他失败均不发布半份结果。
3. 记录 `object` 的 ID 和代次、`view.modelSlot` 与 `rowsRevision`。首批 `groupCount` 个元素按组号排列，第 0 项为固定根骨，第 1 项为显示轨，余下组头的 `index` 和 `group` 都是当前组号。`MMS_TIMELINE_TRACK_FACIAL` 表示导入时创建的固定表情组。后续元素按表情、骨骼两类的各自源顺序列出成员，保留重复引用、滚出成员和空组。原生折叠成员带 `MMS_TIMELINE_COLLAPSED`，行号等于组头。`UINT32_MAX` 表示该行在已映射的 200 行之外。可点击范围另受实际网格和裁剪限制。
4. 以 `kind, index, frame` 匹配业务键。显示轨的索引为 `UINT32_MAX`。本次视口列内的键包含滚出和未列出的轨道，每个业务键只返回一次。拖动时另含选中键。非负帧槽号仅在这次采样中有效，负帧没有原生槽。`MMS_TIMELINE_KEY_PARTIAL` 表示同一负帧显示键的多个子记录选中状态不同。提交帧和移动预览分开，零帧固定。
5. 在真实按下时先与 `mms.ui.timeline` 的活动模型、行修订、首帧、纵向滚动及当前几何核对。未发布网格时 `rowsRevision` 为零，只能用作数据读取。命中折叠格时，按业务身份对同一帧的成员去重，用 [显式组选区](selection.md#折叠组移键) 发起移动。拖动后续使用 `readDraft`，不需要每次移动都重新枚举。可参考[普通插件用例](../../tests/plugins/ui_catalog_probe.cpp)中的 `FoldedMembers`。

## 分组标题与逐行标记

用 `mms.scene.readName` 按稳定对象及元素身份查询业务名称。要绘制模型列表，使用 `readModelTrackLabels` 取得每一次引用的两列文字和状态。重复表情可以有不同的行标记。不能按名称合并，也不能把关键帧的选中位当成行标记。

1. 初始化 `MmsModelTrackLabelsV1` 的完整 1.0 头，填入最近一次成功读取模型轨道的 `object`、`rowsRevision` 和所需 `format`。只读当前活动模型。对象或行修订失效返回 `MMS_E_STALE`。未发布网格时只能用零修订读取数据。
2. 两个缓冲都传空指针和零容量时，成功返回记录数 `count`、头部记录数 `groupCount` 和文本总长度 `byteCount`。取数据时传入两个互不重叠的缓冲。若有一侧过短，返回 `MMS_E_MEMORY` 并只写回 `count` 和 `byteCount`。任一失败都不会改写数组。文本为空时也可传一个有效地址和零字节容量。
3. 同一次成功返回的记录按轨道顺序排列。先核对 `kind, index, group`，然后从 `offset` 依次读取 `primaryBytes` 和 `alternateBytes` 字节，不含终止符。`MMS_TIMELINE_TEXT_UTF8` 取得 Unicode 名称。`MMS_TIMELINE_TEXT_STORED` 取得显示记录中实际保存的窄字节，不含尾部填充，通常为 CP932。每个头的单列最多 50 字节，成员最多 20 字节。两种模式均保留空列。
4. `fallbackOrdinal` 非零表示 PMX 导入时缺少备用名且仍在使用主名。序号从 1 开始，显式写入的同名不占此序号。原版兼容层将序号减一后生成 `Null_00` 等名称。原生面板可以直接使用 UTF-8 内容。
5. 头的 `EXPANDED` 保留存储的展开位，包括根骨和显示轨。成员的 `MARKED` 表示该条引用的标记，`SELECTED` 表示编辑器选择状态，按骨骼目标或表情引用确定。改名和选择不一定改变几何修订，面板刷新时重新读取。只需键或拓扑时无需取文字。缓冲始终由调用方持有。

## 附件轨道和滚动

视图结构 `MmsTimelineViewV1` 为 56 字节。以下步骤适合需要跨滚动保持选择的附件面板。

1. 在所有者线程用初始化过头部的 `MmsAccessoryTracksV1` 调用 `readAccessoryTracks(context, &info, nullptr, 0)`，读取总数、首行索引和当前附件槽。没有当前附件时 `selectedSlot` 是 `UINT32_MAX`。可复用至多 255 条的缓冲区直接一次读取。
2. 用调用方数组接收按 `order` 和 `ownerSlot` 排序的全部已加载附件。列区不含键或附件滚出视区时仍有记录。短缓冲返回 `MMS_E_MEMORY`，只写入 `info.count`，重试会重新取样。其他错误保持两个输出不变。跨调用保存 `object` 的 ID 和代次。槽、序号、游标和行号均可复用。
3. 名称列选中由 `MMS_TIMELINE_ACCESSORY_SELECTED` 表示，与当前附件和单键选中分别读取。`mms.ui.readProperty` 的只读属性 `mms.property.accessory.selected` 返回零基下拉框行号。没有当前附件时返回 `MMS_E_NOT_READY`，等待对象界面刷新时返回 `MMS_E_BUSY`。`MMS_TIMELINE_ACCESSORY_ACTIVE` 表示原生播放游标活动，`cursor` 是原生非负帧池的键槽。游标不授予写入权限，也不代表插件可以通过槽号重放一次历史编辑。
4. 第一条可见附件的稠密序号为 `info.listScroll`。先用 `mms.ui.timeline` 的几何视图解析网格行，再与该次列表的槽和稳定身份核对。相机模式前四行是固定轨道，稀疏键的附件行从零开始。映射过期或对象失效时重新解析。选区、移键和撤销仍走对应的事务服务。

## 枚举成员

1. 用 `mms.ui.timeline.readView` 取得当前 `GRID` 视图，用 `readTimeline` 取得同一活动时间轴的选区头。查询需要 `selection.timeline.read` 或 `selection.timeline.edit`。
2. `MmsTimelineRangeV1` 依次填写起帧、止帧、首行、末行。帧号有符号，行号从当前可见网格的 0 开始。两端均计入。倒置的区间返回 `MMS_E_ARGUMENT`，超出网格返回 `MMS_E_NOT_FOUND`。网格修订或来源失效后重新读取，不能借用旧行号。
3. 调用 `readTimelineRange(context, &source, &view, &box, nullptr, 0, &count)` 获取数量，或直接传入键数组。只要缓冲区足够，一次调用即可取得数量与全部结果。空间不足时返回 `MMS_E_MEMORY`，只改 `count`。其他错误保持输出原值。两次调用之间数据可能变化，以最后一次成功读取为准。

折叠组行包含所有成员轨道。展开的组标题和空行不贡献键。同一骨骼、表情或显示键在多行或多个子记录中出现时只返回一次。结果顺序未指定，`flags` 为零。判断是否已选和显示键的混合标记需读取完整选区。对该显示键的显式增减作用于整组。

## 从按下点拖动

在清单声明 `ui.input` 和 `selection.timeline.edit`。下面的工具接管一个网格区域，按住 Ctrl 增选，默认替换。将它接到[指针回调](ui-input.md)中，按区域保留工具对象及服务表。若还需要按键移动，可在请求捕获前用 [`readKey`](ui-timeline-edit.md) 决定采用哪种手势。

```cpp
#include <mms/selection.h>
#include <mms/ui_input.h>
#include <mms/ui_paint.h>

struct MarqueeTool {
    const MmsUiInputApiV1& input;
    const MmsUiTimelineApiV1& grid;
    const MmsSelectionApiV1& selection;
    const MmsUiPaintApiV1& paint;
    MmsUiTimelineViewV1 view{};
    MmsHandle token{};

    MmsResult Pointer(const MmsUiPointerEventV1& e, uint32_t& action) {
        action = MMS_UI_INPUT_HANDLED;
        if (e.kind == MMS_UI_POINTER_CANCEL) return MMS_OK;
        if (e.kind == MMS_UI_POINTER_DOWN) {
            view = {{sizeof(view), 1, 0}};
            MmsTimelineSelectionV1 source{{sizeof(source), 1, 0}};
            auto r = grid.readView(grid.context, &e.target, e.geometryRevision, &view);
            if (r) return r;
            if (view.part != MMS_UI_TIMELINE_GRID) {
                action = MMS_UI_INPUT_PASS;
                return MMS_OK;
            }
            if ((r = selection.readTimeline(selection.context, &source, nullptr, 0))) return r;
            if ((r = input.capturePointer(input.context, e.region))) return r;
            if ((r = grid.bindPointer(grid.context, &view, e.region))) return r;
            const auto op = (e.modifiers & MMS_UI_POINTER_CONTROL)
                ? MMS_SELECTION_ADD : MMS_SELECTION_REPLACE;
            return selection.beginMarquee(selection.context, e.region, &source, op, &token);
        }
        if (e.kind == MMS_UI_POINTER_UP)
            return selection.commitMarquee(selection.context, token);
        if (e.kind != MMS_UI_POINTER_MOVE) return MMS_E_ARGUMENT;
        MmsTimelineRangeV1 box{};
        uint32_t count = 0;
        auto r = selection.readMarquee(selection.context, token, &box, nullptr, 0, &count);
        if (r) return r;
        MmsUiTimelineCellV1 a{{sizeof(a), 1, 0}}, b{{sizeof(b), 1, 0}};
        if ((r = grid.locate(grid.context, &view, box.firstFrame, box.firstRow, &a))) return r;
        if ((r = grid.locate(grid.context, &view, box.lastFrame, box.lastRow, &b))) return r;
        const MmsUiPaintCommandV1 rect{MMS_UI_PAINT_FILL_RECT, 0x55ffa040u,
                                        a.left, a.top, b.right, b.bottom};
        const MmsUiPaintListV1 list{{sizeof(list), 1, 0}, e.target, e.geometryRevision, &rect, 1, 0};
        return paint.preview(paint.context, e.region, &list);
    }
};
```

宿主以真实按下格和当前指针格生成闭区间。捕获后移出网格时取裁剪后的边缘格，最终范围使用实际松手点。`readMarquee` 只列矩形内的候选键，增减模式下要结合原选区显示最终效果。计数与缓冲规则同矩形查询，成功才返回矩形。连续拖动应使用草稿，避免每次移动重新枚举工程。

`REPLACE` 空矩形结果清空当前选区，`ADD` 和 `REMOVE` 分别增选和减选。只有本区域的直接 `UP` 能申请提交。回调成功退出、捕获释放、网格与选区及可见成员复核通过后才应用，不改变时间或历史。可以在直接 `MOVE` 或 `UP` 回调里调用 `cancelMarquee`。Esc、失焦、回调失败、停用或省略提交会丢弃草稿。

离开回调后用 `readMarqueeResult(context, token, &outcome)` 检查本插件最近一次框选。进行中返回 `MMS_E_BUSY`。返回 `MMS_OK` 时再检查 `outcome`，其中 `MMS_OK` 表示提交成功，`MMS_E_CANCELLED` 表示取消，`MMS_E_STALE` 表示来源已变化。下一次成功开始框选会使旧令牌过期。
