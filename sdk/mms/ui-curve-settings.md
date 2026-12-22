# 在插件面板中选择插值模式和通道

插件可以在尚未选择关键帧或原插值画布未绘制时设置活动编辑器。先读取相机或骨骼上下文，按用户选择提交整组设置。需要编辑控制点时，等设置命令完成后再读取[手柄参数](ui-curve-parameters.md)。

## 授权与调用

清单声明 `ui.curve.settings`，在 UI 线程查询 [`mms.ui.curve.edit` 1.0](include/mms/ui_curve_edit.h)。写入还需 `ui.command`、`mms.ui` 和本插件自己注册的命令。设置权限独立于 `ui.curve.edit` 和 `ui.curve.parameters`，单独授予它不会开放手柄编辑。x64 的完整函数表为 104 字节。旧表使用者必须重新编译。

1. 初始化 `MmsUiCurveSettingsV1.h`，调用 `readSettings`。保留整份快照，包括工程代次、场景修订、设置修订、`kind`、`ownerSlot` 和 `boneIndex`。缺席的槽位或骨骼使用 `UINT32_MAX`。工程、编辑器或上下文未就绪时不要猜测目标。
2. 从 `options` 复制请求，只改需要的字段。`MMS_UI_CURVE_LINKED` 是共享的相邻联动和自动插值偏好，会影响后续骨骼登记、相机重新登记和帧操作，正常退出时随宿主设置保存。数值模式下仍要保留这项偏好。用户仅切换通道时应原样复制 `flags`。
3. 从插件自己的直接命令回调调用 `applySettings`，传入未改动的快照和新选项。一次命令只能申请一组设置或一次手柄修改。回调失败、停用或复查失败时丢弃申请。以外层 `invoke` 的结果为准。设置本身不改键、不加入撤销历史。
4. 成功后重新读取设置。发生 `MMS_E_STALE` 时刷新面板并让用户核对目标。捕获、播放或其他交互冲突可返回 `MMS_E_BUSY`。不要重放对旧目标的请求。读取失败时输出保持不变。

## 通道与轴

`axisMask` 只描述当前通道可选的数值轴，位号就是轴号。切换到其他通道时可以先设 `MMS_UI_CURVE_AXIS_AUTO`，再读新掩码。已知新通道的合法轴时可以在一次命令中同时指定。`MMS_UI_CURVE_RATE` 只接受自动轴。`MMS_UI_CURVE_VALUE` 可以指定一根轴或保留宿主默认及组预览。空选区、组预览或不可编辑的区间仍可能没有可写手柄。

| `MMS_UI_CURVE_CHANNEL_` 后缀 | 编辑器 | 可用数值轴 |
| --- | --- | --- |
| `X`、`Y`、`Z` | 相机和骨骼 | 分别为 0、1、2 |
| `ROTATION` | 相机和骨骼 | 3 至 5 |
| `CAMERA_DISTANCE`、`CAMERA_FOV` | 相机 | 分别为 6、7 |
| `CAMERA_ALL` | 相机 | 0 至 7 |
| `BONE_SCALE` | 骨骼 | 6 至 8 |
| `BONE_ALL` | 骨骼 | 0 至 8 |

## 示例

下面的命令把正在显示的相机或骨骼编辑器切到旋转 Y 数值曲线。填入两个服务表和本插件命令 ID，注册时将 `context` 设为该对象，`invoke` 设为 `CurveChoice::Run`，`getState` 仅在 `armed` 时启用。显示面板时调用 `Refresh`。用户确认时从允许调用命令的 UI 调度点调用 `RotationY`。如需重新确认，请先刷新面板。

```cpp
#include <mms/ui.h>
#include <mms/ui_curve_edit.h>

struct CurveChoice {
    MmsUiApiV1 ui{};
    MmsUiCurveEditApiV1 edit{};
    MmsString command{};
    MmsUiCurveSettingsV1 shown{};
    bool ready = false, armed = false;

    MmsResult Refresh() {
        if (armed) return MMS_E_BUSY;
        shown = {{sizeof(shown), 1, 0}};
        auto r = edit.readSettings(edit.context, &shown);
        ready = r == MMS_OK;
        return r;
    }
    MmsResult RotationY() {
        if (!ready || armed) return MMS_E_NOT_READY;
        ready = false;
        armed = true;
        auto r = ui.invoke(ui.context, command, {}, {});
        armed = false;
        return r;
    }
    static MmsResult MMS_CALL Run(void* context, MmsObjectRef, MmsSpan, MmsHandle) {
        auto& c = *static_cast<CurveChoice*>(context);
        if (!c.armed) return MMS_E_NOT_READY;
        c.armed = false;
        auto request = c.shown.options;
        request.mode = MMS_UI_CURVE_VALUE;
        request.channel = MMS_UI_CURVE_CHANNEL_ROTATION;
        request.axis = 4;
        return c.edit.applySettings(c.edit.context, &c.shown, &request);
    }
};
```

命令成功后另行调用 `Refresh`。用 `readParameters` 获取实际可编辑区间，按[指针手势](ui-curve-edit.md)操作时还须等待新画面发布，重新命中并捕获。设置快照不赋予指针权限，也不能用于切换模型或建立时间轴选区。
