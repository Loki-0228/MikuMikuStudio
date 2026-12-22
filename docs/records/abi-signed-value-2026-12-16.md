# 负帧单轴数值手柄验收

## 插件要完成的操作

普通插件选中一枚负帧骨骼键，在自己的输入框中修改进入该键的 X 位移手柄，允许超过两端值。另一侧手柄、旋转、缩放矩阵、物理标记和零帧附近的运动应保持原样。用户可以取消，也可以一次提交、撤销和重做。重新打开 PMM 后仍能以原精度读取和采样。对应 UI-04、UI-07、ANI-01、EDIT-02、HIS-02。

[上一轮速率编辑](abi-signed-rate-2026-12-16.md)操作归一化的原生字节。数值手柄使用绝对帧和轴值，过冲与任意小数不能通过这一组字节往返。将所有通道改成自由曲线还会改变未编辑的四元数插值、角度取整和离散通道。

## 服务与数据边界

1. 复用 [mms.ui.curve.edit 1.0](../../sdk/mms/ui-curve-parameters.md) 的 `readParameters`、`previewParameter` 和 `applyParameter`。指针操作走组件几何、命中、捕获和草稿。没有修改 SDK 结构、函数表或版本。普通插件不持有宿主轨道地址。
2. [区间解析](../../src/animation/negative_value.inc)只查看当前相机或活动骨骼。同轨单选取右键，无标记取包含负播放头的左开右闭区间。负键多选、正负混选、负播放头下正键多选、首负键前及末负键至零帧均不推断其他区间。原生按下时复查绘制版本，数值命令和手势在发布前复查选区、代次、端点及共同历史。
3. 支持相机位置与欧拉角、骨骼位移。原生曲线从右键通道换算斜率和权重，旧线性段从直线的三等分点开始。原生单帧相机保持段和无法无损转成标量权重的手柄拒绝修改。单轴提交沿用[区间历史](../../src/animation/negative_rate.inc)，只替换一个右键的不可变数据，不重建整轨。初次发布只检查本轨正键链和已索引的负键，不保存其他骨骼的缩放或选择。
4. [求值](../../src/animation/negative_key_sampling.hpp)先取原生或旧线性结果，只叠加实际修改的轴。精确键、外亲和跨零尾段沿用登记值。前驱或端点变化仅停用不匹配的轴。重新登记姿态保留已有手柄。原生区间写回允许原值重提，拒绝会丢失曲线的修改。
5. [相机快照](../../src/plugins/scene_host.cpp)保留冻结作者及外亲。普通来源对实际生效的覆盖返回 `MMS_E_UNSUPPORTED`，仅保留未生效覆盖时仍可采样。骨骼快照复用不可变区间，已取得的旧快照不受后续提交或撤销影响。
6. [PMM 扩展](../../src/animation/negative_value_codec.hpp)以 `org.mikudancestudio.timeline.negative_value_overrides.v1` 保存轴编号及两个双精度曲线点。基础键、行身份、原生控制数据及记录自身均校验。允许与其他行的完整相机曲线共存。同一行冲突、错配或损坏均拒绝加载，保留当前工程。没有覆盖时移除本记录。

## 可复核证据

日志位于本机 `build/modern/signed-value-01a26bf5/`。Release 按受影响目标增量编译。首次 DLL 回归发现测试夹具将 Y 轴改成了异形控制点，破坏原有同形多选条件。改用 Z 轴区分左右键后重跑。宿主与测试构建见 `draft-build-04.log`，新增 DLL 手势用例见 `draft-build-05.log`，相机 PMM 重开用例见 `draft-build-06.log`。保留已有 MSBuild 中间目录警告及小键盘测试中的类型比较警告。

| 证据 | 结果 |
| --- | --- |
| `models-05/summary.json` 和两个模型的 `host.log` | [实际 DLL](../../tests/ui_signed_value_checks.inc) 在 PMX、PMD 宿主分别通过 148300、148295 项检查。三个权限配置分别通过 153、151、305 项。覆盖 −24 至 −16 帧原生 XYZ、−10 至 −6 帧旧线性等值过冲、无标记负播放头、失效参数、失败丢弃、精确对侧权重、跨帧冻结采样、指针吸附、Esc 和撤销重做 |
| `camera-06.log` | [正式窗口消息](../../tests/plugins/ordinary_timeline_host_checks.inc) 在 PMX、PMD 上拖动 −8 至 −3 帧的相机 Y 旋转手柄。取消不写，释放提交一次，−5.5 帧其他通道及外亲逐值相同。保存副本并撤销后验证原生曲线往返跨零。重开编辑后的副本，逐值核对两个手柄、原生控制字节、−5.5 帧姿态与外亲、−1.5 帧线性尾段 |
| `ordinary-model-timeline-drag-04.log` | 两种模型在 PMM 重开后读回 −21.8125 帧、6.125 的 X 出柄，保留对侧权重。以贝塞尔参数 1/2 独立计算采样时刻和期望值 |
| `scene-04.log` | [实际场景服务](../../tests/plugins/scene_host_checks.inc) 覆盖位置、旋转、原生单帧保持、旧线性、外亲和尾段。撤销后工作线程读取旧快照。缺前驱、插键、端点变化时，普通来源仍可采样 |
| `value-persistence-04.log`、`camera-parent-removal-04.log` | [独立编码与损坏检查](../../tests/negative_value_persistence_checks.inc) 48 项、相机外亲检查 62 项通过 |
| `contracts-04.log`、`history-*-04.log` | 定向 CTest 14/14，另有历史 7 组通过，含选择、移动、手势、相机与骨骼插值 |
| `draft-build-07.log`、`sampling-07.log` | 另行增量构建并通过骨骼运动快照、骨骼曲线采样、原生相机采样 3 项 CTest |
| `negative-04.log`、`camera-interpolation-04.log`、`ordinary-timeline-drag-04.log`、`legacy-04.log` | 负帧宿主 30 项、相机按钮及实际插件历史、相机窗口拖动和旧插件分发 7 种场景通过 |

在同一已发布参数上，普通 DLL 交替请求原值及新值各 1024 次。PMX 平均每次 155.7 纳秒，PMD 122.3 纳秒。该数据只覆盖 `previewParameter` 与结果核对，未计建索引、参数获取、绘制、提交和保存，不据此推断帧率。

## 原版对照与未验收项

复用原版 MMD 9.32 既有样本，本轮未重启原版。`comparison-05-pmx.json` 和 `comparison-05-pmd.json` 与 `legacy-curve-01a270bd/comparison.json` 对照，同一 VMD 的相机六通道控制点一致。`comparison-05.json` 与 `legacy-hit-observer-01a26bf5/origbatch/readout.txt` 对照，两组各 8 个格点及第 4、6、4 列的有效轨迹一致。负帧数值手柄属于 MMS 扩展。`tools/audit_mmd_plugin_contract.py` 产物与仓库覆盖文件逐字节一致，2114 项中待核查 1454、部分实现 539、仅布局核对 119、已验证 2。

下一项复核已有完整相机自由曲线的局部编辑，特别是隐藏中间键、原生计时和父级。骨骼独立覆盖的登记查询标识、带覆盖键的其他速率通道、多选、骨骼旋转及缩放、相机距离及视角、跨零搬移作者曲线仍未收口。极大负帧下，插件的有理时间段内偏移与编辑器双精度绝对帧存在舍入差异，需单独核实。尚未验证完整替换面板、跨屏 DPI、视觉效果和旧插件坐标写回。
