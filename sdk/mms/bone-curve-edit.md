# 按骨骼和轴编辑一个数值手柄

替换面板可以直接编辑未选中骨骼的非负帧自由曲线。模型、骨骼、轴和区间由面板指定。操作不切换选区、播放头、曲线模式或联动设置。要编辑用户当前选择的一组速率手柄或跟随相邻联动，请使用[当前曲线的参数命令](ui-curve-parameters.md)。

## 取得可编辑目标

1. 清单声明 `animation.bone_curve.edit`。在 UI 线程查询 [`mms.animation.bone_curve` 1.0](include/mms/bone_curve_edit.h)、`mms.scene.evaluate` 1.0 和 [`mms.edit` 1.0](edit.md)。使用自己的 UI 命令时同时声明 `ui.command`。新服务的 x64 函数表为 32 字节。缺少编辑声明时查询返回 `MMS_E_UNSUPPORTED`。
2. 用模型的 `MmsObjectRef` 创建[骨骼采样来源](evaluation.md#非负帧骨骼自由曲线)。可选 `createSource` 或包含 `MMS_EVALUATION_CAP_BONE_CHANNELS` 的 `createSourceChannels`。用同一来源的 `describeSource` 取模型及 `hostRevision`，`boneAt` 取骨骼 ID，`queryData` 读轴的两条相邻键。`createBoneMotionSource` 的登记来源不能直接用于此服务。
3. 填入 80 字节的 `MmsBoneCurveHandleV1`。轴 0 至 2 为位置，3 至 5 为欧拉角度，6 至 8 为缩放矩阵行长。`firstFrame` 与 `lastFrame` 按这条轴的键序列取值。出柄属于左键，入柄属于右键。`frame` 是区间内的绝对帧数，允许小数，`value` 使用该轴的实际单位。两者必须有限。
4. 在 UI 线程调用 `preview`，预填 144 字节输出的 1.0 报头。用返回的实际落点和两个完整键重绘曲线。预览仅计算该区间，场景和冻结来源均不改变。取消时丢弃结果，失败时原输出不变。后台线程可按求值服务约定持有独立来源读键页，不能调用该编辑服务。

## 确认一次修改

以下示例在本插件的顶层 UI 命令或受管 UI 任务中调用。调用方持有同一来源，负责最终释放。代码可用于 C11 和 C++17。

```c
#include <mms/bone_curve_edit.h>
#include <mms/edit.h>

MmsResult apply_bone_handle(const MmsEvaluationApiV1* eval,
                            const MmsBoneCurveEditApiV1* curve,
                            const MmsEditApiV1* edit, MmsHandle source,
                            const MmsBoneCurveHandleV1* request) {
    MmsBoneCurvePreviewV1 preview = {{sizeof(MmsBoneCurvePreviewV1), 1, 0}};
    MmsResult rc = curve->preview(curve->context, source, request, &preview);
    if (rc != MMS_OK || !preview.changed) return rc;
    MmsEvaluationSourceInfoV1 info = {0};
    rc = eval->describeSource(eval->context, source, &info);
    if (rc != MMS_OK) return rc;

    const MmsString label = {"Edit bone handle", sizeof("Edit bone handle") - 1};
    MmsHandle transaction = 0;
    rc = edit->begin(edit->context, label, info.hostRevision, &transaction);
    if (rc != MMS_OK) return rc;
    rc = curve->stage(curve->context, transaction, source, request);
    if (rc == MMS_OK) rc = edit->prepare(edit->context, transaction);
    if (rc == MMS_OK) rc = edit->commit(edit->context, transaction);
    if (rc != MMS_OK) edit->cancel(edit->context, transaction);
    return rc;
}
```

`stage` 重算原始请求，使用事务的唯一原生修改位置。传入原始输入，避免用经过约束的落点重新推导斜率。暂存成功后可以释放采样来源。准备后放弃用 `cancel`。成功提交计入一次共同撤销。原样输入跳过事务，空事务无法准备。提交、撤销、重做或工程变化后重新捕获，再读回实际结果。

## 边界

- 同一段另一侧的权重限制手柄横向范围。线性段转为贝塞尔时，对侧取弦斜率并保留权重。编辑侧转为自由切线，保留相邻区间原有的另一侧斜率。缩放控制点越界或斜率不合法时拒绝修改。
- 仅编辑已有的独立标量轴。原生登记轨、阶跃段和离散轴返回 `MMS_E_UNSUPPORTED`。没有右键返回 `MMS_E_NOT_FOUND`，左键不相邻、模型代次或场景修订过期返回 `MMS_E_STALE`。失败后不要自动改写当前选中骨骼。
- 保留四元数模式。旋转按三轴键的时刻并集分段，修改标量手柄不一定改变最终姿态。外亲等条件也可能限制局部采样。用新来源分别核对标量键和可用的采样结果。
- 在停止播放且编辑器空闲时提交。播放头可位于负帧。只改非负段内部的手柄不会改变零帧姿态，负帧下的提交和撤销重做保留当前姿态。此服务未提供跨轴批量、负帧区间或从登记轨创建自由曲线的操作。旧插件画布字节与绝对数值手柄分开转换。
