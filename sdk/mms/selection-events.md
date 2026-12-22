# 订阅时间轴选区变化

## 全局行与附件行变化

用 `selection.members.read` 或 `selection.members.edit` 订阅 `1ull << MMS_EVENT_ROW_SELECTION_CHANGED`（20）。首次稳定后收到当前选择，随后合并同批变更。事件对象为空，版本 1 负载是回调内有效的 `MmsRowSelectionV1`。需要已选附件身份时重新调用 [`readRows`](selection.md#全局行与附件行选择)。

工程或活动模式变化、四个全局标志、活动附件、范围锚点和按顺序排列的已选附件身份变化均会触发通知。单纯重绘或修订变化不会触发。事件不能代替提交前的新快照。只修改行名时，关键帧和模型成员的选区事件保持独立。

## 模型成员变化

用 `selection.members.read` 或 `selection.members.edit` 声明对[模型列表选择](selection.md#模型列表选择)的访问。订阅 `1ull << MMS_EVENT_MODEL_SELECTION_CHANGED`，事件号为 19。事件 `object` 是当前模型，`payloadVersion` 为 1，负载只在本次回调内借出 72 字节的 `MmsModelSelectionV1`。相机模式的对象为空。需要明细时调用 `readModelMembers`，不保留事件指针。

初次订阅、切换工程或活动模型，以及当前模型的成员集合、活动骨骼或任一表情面板目标改变后异步通知。需要区分单独切换面板时，在回调中用负载的对象和槽号调用 `readModelMarks`。非活动模型可单独查询。单纯滚动或改名不改变成员集合。备用界面仍须单独观察几何和标签变化。事件 18 和 19 可分别订阅，或在同时具有两类权限时用一个掩码订阅。两者各自去重，不经过通用广播。退订和停止后不再投递。

## 关键帧变化

替换面板可以在 UI 线程通过 [`mms.events` 1.0](include/mms/events.h) 订阅 [`MMS_EVENT_TIMELINE_SELECTION_CHANGED`](include/mms/selection.h)。插件清单声明 `selection.timeline.read` 或 `selection.timeline.edit`，无需输入权限。先检查 `supportedMask` 中的 `1ull << MMS_EVENT_TIMELINE_SELECTION_CHANGED`。缺少权限时不公布该位，尝试订阅返回 `MMS_E_UNSUPPORTED`，混合掩码也不会部分成功。

订阅成功后，宿主在 UI 线程可读取稳定选择时异步发送一次当前快照。其后，同一批次的改选只发送最终集合。工程变化、活动模型切换、相同数量的键替换、已选键移到新帧、显示键在整组选中和部分选中之间切换，都可能触发通知。框选和拖动预览留在手势内。取消后恢复原集合，或者先改选再在投递前改回，均不触发额外通知。单独更改播放头、布局或场景修订不会产生改选事件。

事件只交给显式订阅回调。`payloadVersion` 为 1，`payload` 借出一个 40 字节的 `MmsTimelineSelectionV1`，只在当前回调内有效。需要联动插值区时，另行申请[曲线参数权限](ui-curve-parameters.md)，在回调里读取曲线快照。选区修订和曲线修订须分别核对。下面的面板对象由插件持有，`latest` 保存头的副本，`pending` 供面板合并刷新请求。

```cpp
#include <mms/events.h>
#include <mms/selection.h>
#include <cstring>

struct SelectionPanel {
    MmsEventSubscriptionApiV1 events{};
    MmsHandle token{};
    MmsTimelineSelectionV1 latest{};
    bool pending{};

    static void MMS_CALL Changed(void* context, const MmsEventV1* e) {
        if (!e || e->kind != MMS_EVENT_TIMELINE_SELECTION_CHANGED ||
            e->payloadVersion != 1 || !e->payload.data ||
            e->payload.bytes != sizeof(MmsTimelineSelectionV1)) return;
        auto& panel = *static_cast<SelectionPanel*>(context);
        MmsTimelineSelectionV1 view{};
        std::memcpy(&view, e->payload.data, sizeof(view));
        if (view.h.size != sizeof(view) || view.h.major != 1 || view.h.minor) return;
        panel.latest = view;
        panel.pending = true;
    }
    MmsResult Start(const MmsEventSubscriptionApiV1& api) {
        if (token) return MMS_E_CONFLICT;
        events = api;
        MmsEventCapabilitiesV1 caps{{sizeof(caps), 1, 0}};
        auto r = events.getCapabilities(events.context, &caps);
        if (r) return r;
        constexpr auto bit = 1ull << MMS_EVENT_TIMELINE_SELECTION_CHANGED;
        if (!(caps.supportedMask & bit)) return MMS_E_UNSUPPORTED;
        MmsEventSubscriptionDescV1 desc{{sizeof(desc), 1, 0}, bit, 0, 0, this, Changed};
        return events.subscribe(events.context, &desc, &token);
    }
    MmsResult Stop() {
        if (!token) return MMS_OK;
        auto r = events.unsubscribe(events.context, token);
        if (!r) { token = 0; pending = false; }
        return r;
    }
};
```

调用 `Start` 后保持对象地址不变，销毁前调用 `Stop`。回调可以退订自身或其他本插件订阅，回调中新订阅的初始快照会推迟到后续投递。插件停用时宿主自动撤销存留的订阅。

面板需要键明细时再调用 [`readTimeline`](selection.md)。单次读回的头和键属于同一快照。写入前重新读取来源，因为其他场景变化也能使写令牌过期。相同逻辑集合下，事件不承诺逐项报告复合键内部标记或每次修订的变化。连续拖动用[框选草稿](timeline-marquee.md)或[移动草稿](ui-timeline-edit.md)，无需每次移动时扫描工程。
