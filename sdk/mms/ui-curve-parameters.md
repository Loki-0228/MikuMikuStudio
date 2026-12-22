# 用插件数值框编辑插值手柄

原生插件可以在自己的数值框中输入手柄坐标。用户输入时在插件内显示受约束的有效落点，按下确定后通过自己的命令提交一次。放弃输入只需丢弃本地预览。操作不申请鼠标捕获，不要求几何租约或模拟消息。

清单声明 `ui.command`、`ui.curve.edit` 和 `ui.curve.parameters`，在 UI 线程查询 `mms.ui` 和 [`mms.ui.curve.edit` 1.0](include/mms/ui_curve_edit.h) 的完整表。现有[指针手势](ui-curve-edit.md)仍要求实际按下、区域绑定和捕获。数值操作多一项能力声明，单有指针编辑权限不能调用三个参数入口。

## 从时间轴选区进入编辑

面板可以[订阅时间轴选区](selection-events.md)，在回调里复制 `readTimeline` 读回的键和 `readParameters` 成功返回的参数。先核对工程、场景、模式和轨道，再更新输入框。`keyCount` 覆盖整个活动时间轴，`selectedCount` 只统计当前曲线采用的键，两者不保证相等。回调内只读，提交留到独立命令。读取失败时清空旧目标，保留用户输入供核对。

速率编辑使用相机或本模型所有已选骨骼键。正负帧可以一起编辑。负帧须有完整的原生控制点，包含骨骼缩放通道。未保存控制点的旧线性键和使用自由曲线求值的负帧键不能参与这类修改。

## 按骨骼读取其他曲线

面板展示未选中骨骼的非负帧手柄时，按[冻结自由曲线](evaluation.md#非负帧骨骼自由曲线)分别读取九条轴。绘制旋转时先检查四元数标志。键页没有几何、焦点或编辑授权。要按身份修改指定区间的一个手柄，单独申请 [`animation.bone_curve.edit`](bone-curve-edit.md)。要遵循当前选区、编辑轴和联动设置，继续使用 `readParameters`。

## 负帧数值手柄

只读检查任意骨骼负帧平移区间时，使用[骨骼动作快照的数值覆盖查询](evaluation.md#负帧骨骼数值覆盖)。它不改变选区。休眠轴保留原来的端点，不能直接用作当前编辑区间。预览和提交仍须按当前编辑器的选区、通道及修订获取参数。

数值编辑以相机或当前骨骼的一条轨道为准。单选负帧登记键时，编辑进入该键的最后一个子段。该轨道没有选中键时，按负播放头查找 `(xMin, xMax]`。例如相机登记于 −32、−8 帧，X 轴在 −24 帧有隐藏点。选中 −8 帧时，面板显示 −24 至 −8 帧。清空选区并把播放头放在 −24 帧时，面板显示 −32 至 −24 帧。换轴后须重新取参数，各轴的隐藏点可以不同。单选正帧键优先于播放头。

支持骨骼位移和相机的八条连续轴。`controls[i].x` 是带符号的绝对帧，可以有小数。相机旋转和视角的 `y` 以度表示，[求值服务](evaluation.md#冻结相机自由曲线采样)返回弧度制旋转和角度制视角。旧线性段初始手柄在弦长的三分之一和三分之二处。原生段从右键的计时字节换算。完整自由曲线保留其他子段、相邻手柄、其他轴的计时和外亲阶跃。手柄随 PMM 保存，不要把数值和权重量化为字节。

相机控制点绝对值上限为 `1e8`。完整相机曲线以及独立的距离、视角手柄还要求每帧斜率绝对值不超过 `1e8`。视角端点须在 1 至 179 度之间，手柄可以过冲，求值按该范围限制。距离只在透视区间允许过零。宿主按隐藏投影开关分段检查正交区间的极值。无效预览返回 `MMS_E_ARGUMENT` 并保留输出。

以下情况不支持负帧数值编辑。

- 同轨涉及负键的多选、负播放头下的正帧多选、没有前驱的首键和末负键到零帧。
- 阶跃、原生单帧保持、越过登记边界的子段、无法无损表达的计时手柄，以及保留采样域和显示端点不一致的片段。
- 骨骼旋转和缩放，以及独立覆盖与现有前驱或端点不匹配的轴。

`readParameters` 对不支持的区间返回 `MMS_E_UNSUPPORTED` 并保留输出。混合形状、组预览等没有可编辑手柄的状态仍可能返回 `MMS_E_NOT_READY`。不要过滤部分键重试，也不要把失败当成空选区并改写其他区间。

## 联动方向

`MMS_UI_CURVE_LINKED` 表示启用邻键联动。速率手柄使用区间右端键的控制点。第一柄联动上一键的第二柄，第二柄联动下一键的第一柄。负帧在同一轨道内按帧号找相邻键，镜像不穿过第 0 帧。最早的负帧也能保存控制点，在它前面没有区间时只保留数据。

| 参数或视图的标志 | 面板行为 |
| --- | --- |
| `MMS_UI_CURVE_FIRST_BLOCKED` | 禁用第一柄的拖动和数值提交。仍可读位置和命中 |
| `MMS_UI_CURVE_SECOND_BLOCKED` | 禁用第二柄的拖动和数值提交。仍可读位置和命中 |

联动遇到无法精确写回的相邻键时，受影响的方向返回 `MMS_E_UNSUPPORTED`，另一个方向单独判断。即使选中多键，也不能只修改可用的部分。用户明确关闭联动后，重新读取参数再编辑。切换联动会使旧快照失效。

一次选择通知可以合并多次改选。即使最终选择相同，旧曲线修订也可能失效。单独编辑参数、移动播放头或改变布局不保证有选区通知。命令完成后主动重读，遇到过期结果先重新确认目标。指针手势另外依赖当前几何快照。

## 精确值与授权

- `readParameters` 按当前业务选区重新解析可编辑的相机或骨骼插值，包含工程代次、场景和曲线修订、选区计数、通道、区间、端点值、两个控制点与原始时间权重。`sceneRevision` 的初值可以为零。原生图表未绘制也可读取。通道无效、混合曲线、组预览、阶梯曲线或冲突手势可能拒绝读取。保留原快照，单独存放请求值。
- 速率模式的两个坐标是 0 到 127 的整数，Y 向上，`MMS_UI_CURVE_LINKED` 表示启用相邻手柄联动。数值模式用绝对帧和通道值，横向限于区间。`yMin` 与 `yMax` 是显示范围，实际手柄可超过该范围。首柄从起点出发，次柄指向终点。用 `weights` 保留归一化时间长度，避免从大帧号相减丢失精度。
- `previewParameter` 对照最近一次发布校验快照并返回有效落点，包含相邻手柄的约束。骨骼数值曲线的斜率绝对值最多为 `1e12`，缩放控制点必须在 `[0.001, 1000]` 内。超限返回 `MMS_E_ARGUMENT`，保留输出。该调用不修改宿主画布、选区、键或历史。连续输值时复用快照，避免逐次重建轨道。察觉选区、活动通道或工程变化后重新读取。插件预览只替换显示副本中的控制点，提交时仍传入原始快照与原请求。
- `applyParameter` 只能在本插件直接执行的命令回调中申请一次。入队前重新读取选区，回调成功退出后，宿主再次复查选区、修订、精确控制点、权重、联动状态和实际约束，再写入共同历史。回调返回错误会丢弃请求。以外层 `invoke` 的返回值判断最终结果。一次实际修改对应一个撤销步骤，原值提交不增加历史。

这些入口操作当前曲线。切换模式、活动通道或联动选项不属于 `applyParameter` 的授权范围。`mms.ui.curve` 的指针命中还要求相应曲线已在当前目标上绘制。重建画面前，数值读回成功也不能继续使用旧画面的命中结果。

## 示例

示例将服务表和本插件命令 ID 填入 `CurveField`。注册命令时把 `context` 设为该对象，`invoke` 设为 `CurveField::Run`，在 `getState` 中仅当 `armed` 为真时启用该命令。先调用 `Begin`，每次数值改变调用 `Preview`。用户确定时从插件 UI 的正常调度点调用 `Accept`。禁止在只读回调或另一个命令内嵌套调用。

```cpp
#include <mms/ui.h>
#include <mms/ui_curve_edit.h>

struct CurveField {
    MmsUiApiV1 ui{};
    MmsUiCurveEditApiV1 edit{};
    MmsString command{};
    MmsUiCurveParametersV1 source{};
    MmsUiGeometryPointV1 request{}, effective{};
    uint32_t handle = MMS_UI_CURVE_NONE;
    bool ready = false, armed = false;

    MmsResult Begin(uint32_t grip) {
        ready = false;
        if (grip != MMS_UI_CURVE_FIRST && grip != MMS_UI_CURVE_SECOND) return MMS_E_ARGUMENT;
        handle = grip;
        source = {{sizeof(source), 1, 0}};
        if (auto r = edit.readParameters(edit.context, &source)) return r;
        const auto blocked = grip == MMS_UI_CURVE_FIRST ?
            MMS_UI_CURVE_FIRST_BLOCKED : MMS_UI_CURVE_SECOND_BLOCKED;
        return (source.flags & blocked) ? MMS_E_UNSUPPORTED : MMS_OK;
    }
    MmsResult Preview(double x, double y) {
        request = {x, y};
        auto r = edit.previewParameter(edit.context, &source, handle, &request, &effective);
        ready = r == MMS_OK;
        return r;
    }
    void Cancel() { ready = false; }
    MmsResult Accept() {
        if (!ready || armed) return MMS_E_NOT_READY;
        ready = false;
        armed = true;
        auto r = ui.invoke(ui.context, command, {}, {});
        armed = false;
        return r;
    }
    static MmsResult MMS_CALL Run(void* context, MmsObjectRef, MmsSpan, MmsHandle) {
        auto& f = *static_cast<CurveField*>(context);
        if (!f.armed) return MMS_E_NOT_READY;
        f.armed = false;
        return f.edit.applyParameter(f.edit.context, &f.source, f.handle, &f.request);
    }
};
```

快照失效时重新读取并让用户核对新目标。不要把旧输入自动应用到另一个选区。需要修改模式、通道、数值轴或共享联动时，先在独立命令中[设置插值编辑器](ui-curve-settings.md)，成功后重新读取手柄。完整替换面板、任意轨道指定、通用属性事务和三维视口预览仍需分别验证。
