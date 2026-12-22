# 读取时间轴选区并从按下点开始移动

[`mms.selection` 1.0](include/mms/selection.h) 分别提供全局与附件行选择、模型列表选择、模型显示分组折叠与展开，以及时间轴关键帧选区。插件可以在没有网格画面时读取和修改选区，也可以在原生网格或自有面板上[框选关键帧](timeline-marquee.md)，或让一次真实按下同时建立选区和移动草稿。操作在 UI 线程执行，x64 函数表为 176 字节，宿主和插件须同时重编。

| 操作 | 清单权限与前提 |
| --- | --- |
| `readRows`、`readModelMembers`、`readModelMarks`、`readBoneEdits` | `selection.members.read` 或 `selection.members.edit` |
| `applyRows`、`applyModelMembers`、`applyModelGroups` | `selection.members.edit` 和 `ui.command`，在本插件直接命令中调用 |
| `readTimeline` | `selection.timeline.read` 或 `selection.timeline.edit` |
| `applyTimeline` | `selection.timeline.edit` 和 `ui.command`，在本插件直接命令中调用 |
| `beginTimelineMove` | `selection.timeline.edit`、`ui.timeline.edit` 和 `ui.input`，在已绑定网格的直接按下回调中调用 |
| `readTimelineRange` | `selection.timeline.read` 或 `selection.timeline.edit`，需要当前选区头和已发布的网格 |
| `beginMarquee`、`readMarquee`、`commitMarquee`、`cancelMarquee`、`readMarqueeResult` | `selection.timeline.edit`，手势来自本插件用 `ui.input` 取得捕获的网格区域。无需 `ui.timeline.edit` |

## 全局行与附件行选择

替换时间轴可用 `mms.timeline.readAccessoryTracks` 取得附件对象和完整顺序，再用 `readRows` 读当前标记。相机、灯光、自阴影、重力按顺序对应 `globalRowMask` 的低四位。附件使用对象 ID 和代次。活动附件、已标记附件和行名锚点是独立状态。仅需画固定行时也可直接读 `mms.timeline.readView`。

1. 初始化 `MmsRowSelectionV1.h`，传 `NULL,0` 获取头。按 `selectedCount` 分配 `MmsObjectRef` 数组，再读一次得到按显示顺序排列的已选附件。以第二次读到的头为准。缓冲区过小返回 `MMS_E_MEMORY`，只更新所需数量。其他失败不写输出。
2. 在直接命令中向 `applyRows` 传入完整头和目标数组。全局行使用相应 `MMS_TIMELINE_*` 类型和空对象。附件用 `MMS_TIMELINE_ACCESSORY` 和有效对象。保留字段填零。重复目标、非法类型与操作不匹配均返回 `MMS_E_ARGUMENT`。工程、场景、行布局、选择或目标身份过期时返回 `MMS_E_STALE`，重新查询后再操作。
3. 命令成功返回后才写入，回调中读取仍见原值。同一次命令只接受一次提交。取消、失败或最终校验拒绝均保留原选择。活动附件数值框存在未提交的输入时，切换活动附件返回 `MMS_E_BUSY`。模型模式可读保留标记，写入需要相机模式和已发布的行布局。

| 操作 | 选择结果 | 锚点和活动附件 |
| --- | --- | --- |
| `REPLACE`、`ADD` | 替换或并入目标 | 单行设锚，附件成为活动项。多行清锚，保留活动项 |
| `REMOVE`、`CLEAR` | 移除目标或以 `NULL,0` 清空 | 清锚，保留活动项 |
| `TOGGLE_ROW` | 翻转一个目标 | 即使取消选择也设锚。选中附件时激活它 |
| `EXTEND_ROWS`、`ADD_ROW_RANGE` | 用锚点和单个目标间的闭区间替换或扩充选择，含屏外附件 | 保留锚点与活动项。无锚时返回 `MMS_E_NOT_READY` |

表中操作名均带 `MMS_SELECTION_` 前缀。行名锚点只保留在原生行表可表示的范围内，滚出后或单选表外附件时返回空对象和 `kind == UINT32_MAX`。范围先按四个固定行、再按完整附件顺序计算。纯行名操作不改键、不建撤销记录。通过[独立事件](selection-events.md#全局行与附件行变化)刷新显示。x64 上两个入口的偏移为 152 和 160，行目标和快照头分别为 32 和 112 字节。

## 按模型读取编辑标记

`readModelMarks` 也支持非活动模型和相机模式。初始化 88 字节的 `MmsModelMarksV1`，填写 `h`、有代次的 `object` 和 `modelSlot`。知道槽号时直接指定，未知时填 `UINT32_MAX`，宿主查找唯一匹配对象。对象或指定槽过期返回 `MMS_E_STALE`，自动查找有歧义返回 `MMS_E_CONFLICT`。

先传 `nullptr, 0` 可取得头和 `boneCount`。已有空间时直接传独立的字节数组及容量，一次取得最新头和每根骨骼的原始勾选字节。容量不足返回 `MMS_E_MEMORY`，只改写所需数量。输出缓冲不能与头重叠。场景切换、恢复、烘焙锁定或重入时可能返回 `MMS_E_BUSY`。工作线程只使用自行保存的副本。

- `activeBone` 是当前活动骨骼。清空勾选后可为 −1。`focusedBone` 可保留上一次聚焦的骨骼，不能据此发起编辑。
- `displayMark` 保留显示轨标记字节。`morphPanel[4]` 按眉、眼、口、其他的顺序记录数值面板目标，使用前按 `morphCount` 检查范围。表情多选明细由 `readModelMembers` 提供。
- 选择可在场景修订不变时改变。此头仅供读取，写操作须另取当前的成员选择头。

## 读取未注册的骨骼编辑

`readBoneEdits` 位于 x64 函数表偏移 112。使用 64 字节的 `MmsBoneEditsV1`，按上节的 `h`、`object` 和 `modelSlot` 规则指定模型。返回工程代次、场景修订、槽位、骨骼总数、当前有符号帧号和 `available`。传 `nullptr, 0` 只查头，有足够的独立缓冲区时可一次取得头和逐骨骼的原始字节。源数组缺失时 `available == 0`，不写任何字节，不能把缓冲中的旧内容当作本次结果。可用时短缓冲只返回所需的 `boneCount` 和 `MMS_E_MEMORY`。其他错误保留头和缓冲区。

非零字节表示编辑标记，可能来自 PMM 保存的未注册姿态。标记与勾选、关键帧是否存在及物理开关相互独立。原生调整、撤销、注册或切帧后应重新读取。仅标记变化不保证场景修订变化，也不触发列表成员事件。读取不触发求值、不记录历史。`mms.selection` 不授权写标记。设置或清除时须另行申请 `pose.flags.edit` 和 `ui.command`，用[姿态服务](pose.md)读取完整原值并提交。

## 模型列表选择

替换面板可以按成员而非屏幕行号操作。列表选择与关键帧选区使用独立权限和修订。可同时订阅[列表成员与关键帧变化](selection-events.md#模型成员变化)。常规集合操作保留表情面板目标。

1. 初始化 `MmsModelSelectionV1.h`，调用 `readModelMembers(context, &view, nullptr, 0)`。按 `memberCount` 提供独立的记录数组并重新读取。缓冲不足时只更新所需计数。最终成功的头和数组属于同一次读取。相机模式返回空对象和空集合，`modelSlot` 为 `UINT32_MAX`。
2. 从 [`mms.timeline.readModelTracks`](timeline-marquee.md#模型的完整行和业务键) 获取当前轨道。要求两次读取的对象 ID、对象代次、模型槽和非零 `rowsRevision` 全部一致。不要用标题、语言、可见行、折叠状态或像素作为身份。
3. 向宿主注册的直接命令提交一项 `applyModelMembers(context, &view, operation, items, count)`。原样传回来源头。`REPLACE`、`ADD` 和 `REMOVE` 需要非空且不重叠的目标。`CLEAR` 使用空指针和零数量。宿主在回调成功返回后复核来源，整批生效。与关键帧选择和曲线参数共用一个待提交位置。请以外层 `invoke` 的返回值为准。

| 目标 | `kind` | `index` | `track` |
| --- | --- | --- | --- |
| 骨骼，包括不在列表内的骨骼 | `MMS_TIMELINE_BONE` | 骨骼索引 | `UINT32_MAX` |
| 单条表情引用 | `MMS_TIMELINE_MORPH` | 表情索引 | 完整轨道数组中的下标，包含前面的组头 |
| 同一表情的所有引用，仅限写入 | `MMS_TIMELINE_MORPH` | 表情索引 | `UINT32_MAX` |
| 显示、IK 与外部亲 | `MMS_TIMELINE_DISPLAY` | `UINT32_MAX` | `UINT32_MAX` |

模拟单击表情时，使用 `MMS_SELECTION_ACTIVATE_MORPH` 和一项目标。该操作替换集合，同时按表情类别切换对应的下拉框、滑块和数值框。同一表情的所有引用可用通配下标一并选中。没有可编辑面板的表情返回 `MMS_E_UNSUPPORTED`。目标变化且原数值框有未提交输入时，命令返回 `MMS_E_BUSY`，保留原输入和选择。

只想切换面板并保留骨骼、表情和显示轨选择时，使用 `MMS_SELECTION_SET_MORPH_PANEL`。传入一项 `{MMS_TIMELINE_MORPH, 表情索引, UINT32_MAX}`。宿主按模型的表情表解析目标，无需有可见的同名行。已存在的输入草稿同样受保护。这两种操作仅适用于 `applyModelMembers`。面板目标切换后重新读取选择头再提交后续操作。

要还原原版专用表情组的操作，从 `groupCount` 开始遍历全部轨道，将每条表情引用的 `kind, index` 和该轨道的数组下标加入集合。包含自定义组、折叠及滚出视野的引用。用这个集合替换选择。没有表情时可以清空。普通骨骼组应先按骨骼索引去重。一个请求不能同时指定某个表情的所有引用和它的单条引用。

旧修订或错代返回 `MMS_E_STALE`，重新获取列表与选区。不存在的骨骼、表情引用或不匹配的索引返回 `MMS_E_NOT_FOUND`。未发布可用模型行时不能写入。命令失败、失去权限或插件退役时不保留未接受的选择。成功改选保留仍被选中的活动骨骼，否则启用首个已选骨骼，空选时置为 −1。列表选择不改变关键帧、工程修改标志和共同历史。

## 模型显示分组折叠与展开

`applyModelGroups` 位于 x64 函数表偏移 168，使用 8 字节的 `MmsModelGroupStateV1`。它让替换时间轴或模型面板按来源组头序号批量切换折叠状态，包含当前滚出视野的分组。

1. 先调用 `readModelMembers` 取得当前活动模型的 `MmsModelSelectionV1` 来源头，并结合 `mms.timeline.readModelTracks`（及可选 `readModelTrackLabels`）确认同一对象与非零 `rowsRevision` 下的组头序号和当前折叠位。相机模式或未发布模型行时返回 `MMS_E_NOT_READY`。
2. 在本插件直接命令回调中调用 `applyModelGroups(context, &view, groups, count)`，原样传回来源头。要求非空、无重复 `group`、仅接受可折叠的 `MMS_TIMELINE_GROUP`（`group >= 2`）且 `expanded` 为 `0` 或 `1`；固定根骨（0）、显示轨（1）、重复序号或非法状态返回 `MMS_E_ARGUMENT`，越界组号返回 `MMS_E_NOT_FOUND`。
3. 宿主在暂存时复制并排序整批请求，与 `applyTimeline`、`applyModelMembers`、`applyRows` 及曲线命令共用单一待提交槽位。回调成功退出后重新核对权限、工程代次、场景修订、行修订、成员选择与目标组原始展开位，整批生效或回滚。仅当实际状态改变时推进 `rowsRevision` 与 `selectionRevision` 并刷新行布局；无变化请求保持幂等且不淘汰旧视图。该操作不改变成员勾选、活动骨骼、表情面板目标、关键帧选区、`SceneRevision`、工程修改标志或共同撤销历史。

## 获取完整选区

替换面板可[订阅选区变化](selection-events.md)。在初始快照或逻辑集合变化时刷新，不需要逐帧轮询完整选区。

1. 设置 `MmsTimelineSelectionV1.h` 为本结构大小和 `1, 0`。传入 `nullptr, 0` 获取头与 `keyCount`，或直接提供可复用的键缓冲区。容量不足返回 `MMS_E_MEMORY`，只改写头内的 `keyCount`。分配失败也可能返回 `MMS_E_MEMORY`，若没有更大的计数应停止重试。
2. 每次成功调用返回同一次采样的头和键。两次调用间选区可以变化，应使用最后一次成功的结果。全局模式的 `modelSlot` 为 `UINT32_MAX`，模型模式仅返回活动模型。读回覆盖当前视区外、折叠行、正负帧和零帧，重复显示的同一键只返回一次。顺序未指定。拖动中读取已提交帧号，实际预览锚点用 `readDraft` 获取。
3. 保留快照原值。`projectEpoch`、`sceneRevision` 和 `selectionRevision` 一起约束写请求。`selectionRevision` 是宿主观察到的选区与可写目标修订，不能当作每次点击的事件序号。滚动和重排不改变业务身份。活动对象、工程、源键或选择变化后先重读，收到 `MMS_E_STALE` 不要自动改写新目标。

键用 `kind`、`ownerSlot`、`index` 和有符号的 `frame` 定位。标识在快照约束内有效。不要把可视行号或 `mms.timeline` 的临时池槽号填入 `index`。

| 轨道 | `ownerSlot` | `index` |
| --- | --- | --- |
| 相机、灯光、阴影、重力 | `UINT32_MAX` | `UINT32_MAX` |
| 附件 | 附件槽 | `UINT32_MAX` |
| 骨骼、表情 | 模型槽 | 骨骼或表情索引 |
| 显示、IK 和外部父级 | 模型槽 | `UINT32_MAX` |

返回键的 `flags` 通常为零。`MMS_SELECTION_PARTIAL` 表示负帧显示键只有部分成员被选中。写请求的 `flags` 必须为零，对显示键的显式操作涉及该帧整组成员。需要保留混合状态时不要用全量替换重建该组。

## 命令修改

在自己的命令回调里调用 `applyTimeline`，传原始快照与独立的目标键数组。`MMS_SELECTION_REPLACE` 替换当前时间轴选区，`ADD` 和 `REMOVE` 分别增选和减选。这三项均要求非空且无重复的键。清空使用 `MMS_SELECTION_CLEAR, nullptr, 0`。无效身份、缺失键或过期来源会拒绝整批操作。

回调内成功仅表示申请已复制。回调成功退出后宿主复核并发布，以外层 `mms.ui.invoke` 的结果为准。一个命令只能申请一次选区、曲线设置或手柄修改，不能混用。选择本身不移动播放头、不产生撤销记录。多次精确读回会扫描活动时间轴的关键帧，建议在需要同步时读一次，拖动过程中使用已有草稿。

## 折叠组移键

对 `MMS_UI_TIMELINE_GROUP` 且带有 `MMS_UI_TIMELINE_COLLAPSED` 的单元，使用真实按下点、当前网格和选区头。把起止帧都设为按下帧，首末行都设为按下行，用 [readTimelineRange](timeline-marquee.md) 读取业务键。在请求捕获并绑定网格后，使用 `beginTimelineMove` 显式建立选区和草稿。允许同时移动选区内其他帧和其他轨道。

宿主按操作完成后的选区检查该格全部成员。缺少成员或按下固定零帧返回 `MMS_E_CONFLICT`，空的折叠格返回 `MMS_E_NOT_FOUND`，展开组头返回 `MMS_E_UNSUPPORTED`。按下和取得捕获后都复核成员，来源失效时重新读取。组头没有唯一轨道，`readKey` 与隐式 `beginDraft` 仍返回 `MMS_E_UNSUPPORTED`。预览、取消、提交和撤销与单轨移动共用[时间轴草稿](ui-timeline-edit.md)。

## 同一次按下选中并移动

以下函数用于插件区域的直接 `DOWN` 回调。传入已查询的四张服务表，`view` 和 `draft` 保存在插件的手势对象中。按下可移动键时保留现有组选区或用当前键替换选区。按住 Ctrl 时增选当前键。示例对空白、组和不可移动键放行。

```cpp
#include <mms/selection.h>
#include <mms/ui_input.h>
#include <mms/ui_timeline_edit.h>

MmsResult Press(const MmsUiPointerEventV1& e, uint32_t& action,
                const MmsUiInputApiV1& input, const MmsUiTimelineApiV1& grid,
                const MmsUiTimelineEditApiV1& move, const MmsSelectionApiV1& selection,
                MmsUiTimelineViewV1& view, MmsHandle& draft) {
    action = MMS_UI_INPUT_PASS;
    if (e.kind != MMS_UI_POINTER_DOWN) return MMS_E_ARGUMENT;
    view = {{sizeof(view), 1, 0}};
    auto r = grid.readView(grid.context, &e.target, e.geometryRevision, &view);
    if (r || view.part != MMS_UI_TIMELINE_GRID) return r;
    MmsUiTimelineCellV1 cell{{sizeof(cell), 1, 0}};
    r = grid.hitTest(grid.context, &view, &e.localDip, &cell);
    if (r == MMS_E_NOT_FOUND) return MMS_OK;
    if (r) return r;
    uint32_t flags = 0;
    r = move.readKey(move.context, &view, cell.frame, cell.row, &flags);
    if (r == MMS_E_NOT_FOUND || r == MMS_E_UNSUPPORTED) return MMS_OK;
    if (r) return r;
    if (flags & MMS_UI_TIMELINE_KEY_FIXED) return MMS_OK;
    if ((r = input.capturePointer(input.context, e.region))) return r;
    if ((r = grid.bindPointer(grid.context, &view, e.region))) return r;
    if (flags & MMS_TIMELINE_SELECTED) {
        r = move.beginDraft(move.context, e.region, &draft);
    } else {
        MmsTimelineSelectionV1 source{{sizeof(source), 1, 0}};
        if ((r = selection.readTimeline(selection.context, &source, nullptr, 0))) return r;
        MmsSelectionKeyV1 key{cell.kind, cell.ownerSlot, cell.index, cell.frame, 0};
        const auto op = (e.modifiers & MMS_UI_POINTER_CONTROL)
            ? MMS_SELECTION_ADD : MMS_SELECTION_REPLACE;
        r = selection.beginTimelineMove(selection.context, e.region, &source, op, &key, 1, &draft);
    }
    if (!r) action = MMS_UI_INPUT_HANDLED;
    return r;
}
```

新选区必须包含按下的可移动键。根键可以被选中，不能作为移动锚点。回调成功并取得捕获后临时选择生效。后续按[移动草稿协议](ui-timeline-edit.md)更新并提交。成功保留最终选择，实际移动只产生一条共同历史。Esc、失焦、回调失败、停用或取消时撤销临时选择。如果来源已被外部改写或替换，宿主不会把旧标记写到新状态。

## 插件面板中的整组移动

自绘时间轴需要 `ui.input`、`selection.timeline.edit`、`ui.timeline.edit`。用求值服务取得本面板绘制的业务键，按当前工程和场景核对 `readTimeline` 的选区头。用本面板的几何修订注册指针区域。在本插件工作区面板的直接 `DOWN` 回调中，按绘制时使用的局部 DIP 命中键，先请求 `capturePointer`，再调用以下入口。成功后返回 `MMS_UI_INPUT_HANDLED`。

```cpp
auto r = selection.beginPanelMove(selection.context, event.region, &source, &anchor,
                                  operation, keys, count, &draft);
```

`anchor` 是独立的 `MmsSelectionKeyV1`，标志为零，帧号非零。可用 `REPLACE`、`ADD` 或 `REMOVE` 建立临时选择。最终集合必须包含该锚点。按下已选键并保持整组时，可以只把锚点交给 `MMS_SELECTION_ADD`。要补选其他键，可只传要增加的成员。移除锚点会返回 `MMS_E_CONFLICT`。宿主复制并复核业务键，不需要原生网格行号或 `bindPointer`。局部命中由面板负责，宿主检查面板所有权、指针来源、捕获和选择有效性。

后续沿用[移动草稿](ui-timeline-edit.md)。绘制时把有效锚点减去原锚点得到共同位移，对可移动成员应用一次。零帧固定。成功后通过 `readCommittedFrame` 获取实际落点。下一次刷新场景时重新读取业务键。
