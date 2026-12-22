# 指定骨骼手柄与跨区输入框

## 普通插件可以做什么

替换面板保留当前选区，用模型代次、骨骼 ID、轴和相邻帧修改一个非负帧自由曲线的手柄。原有 `readParameters` 取当前编辑器的目标，登记范围写入又无法保留独立轴的全部控制信息。[新服务的使用方法](../../sdk/mms/bone-curve-edit.md)与[1.0 头文件](../../sdk/mms/include/mms/bone_curve_edit.h)说明了 `animation.bone_curve.edit` 授权和调用顺序。

[宿主](../../src/plugins/bone_curve_edit_host.inc)复用骨骼采样来源。UI 线程预览只读取冻结轴，用二分查找定位右键，复用[编辑器的约束](../../src/animation/value_handle.hpp)。返回有效落点和一对完整键，取消可直接丢弃。本插件的命令通过 `stage` 暂存到 `mms.edit`。宿主按历史及场景修订、对象代次、元素身份、相邻键、当前九轴及旋转模式重新检查。原样输入可跳过事务。

[历史计划](../../src/plugins/native_bone_curve_write.cpp)只投影既有内部登记行的受影响分量，不重建九轴时刻并集。可表达的完整原生区间同步速率，保留分裂区段及不能表达的控制字节。四元数模式按旋转轴键时刻并集核对。历史仍持有完整候选用于撤销。负播放头下只处理非负段的手柄，零帧及负帧采样不变，不重置当前姿态或物理状态。整轨写入的边界不变。

## 跨区重排

初次 `plugin_abi_contract` 和单跑 `ui_property_mount_runtime` 均在 `property_mount_checks.inc` 的跨根断言失败。临时预览与正式移动都直接换了输入框的父窗口，持久移动后旧实例仍可用。[原生 UI](../../src/plugins/native_ui.cpp)沿祖先区分保存和生效的挂载根。普通路径只遍历一次。临时跨区和用户接管保留草稿，正式跨根重建输入框、注销旧刷新目标。已覆盖预览已经到达目标区再提交的情况。相同挂载根内的换组保留原行为。

## 证据

目录为 `build/modern/target-bone-handle-01a26bf5/`。大体积测试副本运行于 C 盘临时目录的独立桌面。只增量构建受影响目标。新增服务的请求、结果和表分别为 80、144、32 字节。SDK 现有表保持不变。工作区中直接使用新契约的插件为两个测试 DLL，均已编译，既有外部插件没有引用新头或服务。

| 范围 | 本机核对结果 |
| --- | --- |
| 构建 | `draft-build-01.log` 至 `draft-build-09.log` 覆盖 C 与 C++ 契约、正式宿主、测试 DLL、窗口和原生历史。第 8 批的宿主和历史已链接，最后一个窗口目标因另一个编译进程占用 D3D12 对象而中断，第 9 批已单独重试成功。保留原有共享中间目录和布尔比较警告。`examples.log` 核对 SDK 示例的 C11、C++17 语法 |
| 采样和布局 | `contracts-final.log` 20/20 通过。其中插件契约 46482 项，属性区 681 项，侧栏 3159 项。[输入会话](../../tests/plugins/layout_session_input_tests.cpp)845 项含临时移区、接管、同根换组、跨根正式提交。初次失败日志为 `contracts-01.log` 和 `mount-02.log` |
| 正式启动 | `edit-pmx-signed` 和 `edit-pmd-signed` 内的 `verification.json`。[普通插件](../../tests/plugins/bone_curve_edit_probe.inc)选中骨骼 1 第 16 帧，编辑根骨骼的 Z 出柄、X 入柄，逐键核对九轴、四元数及分数帧姿态。检查准备后取消、提前释放、重复暂存、线程、过期和卸载。两次撤销重做，保存并重开。另一组 `curves-{pmx,pmd}-signed` 无新权限，另五组覆盖正负帧登记读写和负帧数值查询。九组同一宿主和探针均正常退出 |
| 真实控件 | `models-signed/summary.json`，两模型和三组权限通过。[参数检查](../../tests/ui_curve_parameter_checks.inc)在活动轴 Y 下操作未选中的 X，核对取消、手柄精度和一次历史。输入帧号 -5 后执行 400 和 401，确认读回与当前姿态。`ordinary-model-timeline-drag-signed.log` 覆盖混合采样来源、跨客户端、非法输入、错误来源、退休后释放 |
| 历史 | `history-*-signed.log` 中骨骼曲线写入 4424、曲线同步 1470、骨骼插值 2556、相机插值 2506 项通过。覆盖非活动模型、负播放头提交和重放、单轴投影、旋转模式、选择和物理字节 |
| 原版对照 | 沿用原版 MMD 9.32 的归档，未新启原版进程。`comparison-signed-pmx.json` 与 `comparison-signed-pmd.json` 对照相同 VMD 的六组相机控制点。`comparison-signed.json` 两组各八格命中及第 4、6、4 列的预览轨迹一致。未验证旧版 UI 写入 |
| 声明审计 | `tools/audit_mmd_plugin_contract.py` 重生成的 `coverage.json` 与仓库版本 SHA-256 相同。2114 项中待核查 1454、部分实现 539、仅布局 119、已验证 2。指定目标服务为 MMS 扩展 |

每份正式工程连续预览 4096 次，PMX 和 PMD 分别平均 215.2 和 228.4 纳秒。UI 探针每组 1024 次分别为 0.203 和 0.201 微秒。混合通道 4 组各一万次在 0.101 至 0.106 微秒之间。计时含结果检查，已排除逐次写日志。只反映该夹具的单个区间，不含捕获、提交和屏幕绘制。

待验证多目标合并、负帧独立轴、完整替换面板、输入法实际组合、跨屏 DPI、旧坐标写回及八类时间轴命中表。此处没有视觉验收结论。
