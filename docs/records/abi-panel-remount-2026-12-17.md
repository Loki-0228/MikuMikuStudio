# 工作区面板重排、重新挂载与捕获失效

2026-12-17，Windows x64 Release。围绕 UI-07 与 ABI-05，验证普通插件在自有工作区面板内改变时间轴行序、滚动与缩放时，旧坐标是否还能读写新视图。原版 MMD 没有这项面板服务，结果单独记入 MMS 扩展。

## 复现与处理

[修复前面板日志](../../build/modern/panel-remount-01a26bf5/surface-red-retry.log)有 36 条失败断言。多条断言可以来自同一手势。

| 触发方式 | 失效与恢复 |
| --- | --- |
| 面板移动后返回原位、隐藏再显示、尺寸变更后工厂抛错再修复 | [视图](../../src/plugins/ui_registry.cpp)在位置消息中比较真实客户区。即使插件处理位置消息后不调用系统默认过程，[刷新队列](../../src/plugins/ui_refresh.cpp)也会记住中间变化。恢复发布时，旧修订不能复用。无变化的布局保留修订。受控隐藏仍可完成原有可见性事务。 |
| 滚动容器或工作区短暂移动，或工作区高度缩到 1 像素再恢复 | [工作区](../../src/plugins/native_ui.cpp)通知所属面板。旧区域停止命中，拖动取消。编辑子控件单独移动不取消面板手势。 |
| 捕获先转移，宿主稍后收到通知 | [输入路由](../../src/plugins/ui_input.cpp)区分按下时的捕获请求与之后的实际所有权。曲线、移键和框选读取保留输出哨兵。宿主正常释放到空目标只豁免一次，再次发生捕获转移取消提交。 |
| 手势中重建视图，旧根的左键移动或松手落到新根 | [面板消息](../../src/plugins/ui_panel_input.inc)按同一元素拦截旧尾部消息。新按下按新实例独立命中。新一轮捕获期间，投递给根窗口的旧消息不能结束主窗口当前的拖动。 |
| 框选松手回调、准备或发布中几何变化 | [选择事务](../../src/plugins/ui_selection_commands.hpp)在临时发布后、接受之前复核捕获和来源。失效时恢复旧选择，不发送成功刷新。 |

## 插件自己改变业务坐标

窗口外框不能体现插件内部的行序和比例。原有 `releasePointer` 只结束当前手势，在释放捕获的同步回调中也不能代替版本作废。单一 [mms.ui.input 1.0](../../sdk/mms/include/mms/ui_input.h) 增加 `invalidatePanelMapping`，x64 函数表 72 字节，新增槽位偏移 64。C、C++ 和加载器探针检查表大小、版本、函数指针及短表拒绝。

- 按[调用约定](../../sdk/mms/ui-input.md#面板内部滚动与重排)，先核对实际客户端、目标、实例、工程与修订。仅允许在 UI 线程回调外或本面板直接指针回调中作废。嵌套回调、读操作及最终发布期间遇到忙碌要推迟重排。
- 一次作废推进该面板的几何修订。所有旧映射、旧区域和待提交的旧手势一起失效。无需逐区域扫描。释放刷新锁后才分派取消。重新获取几何并逐个更新区域，未更新的保持失效。
- [普通 DLL](../../tests/plugins/ui_panel_move_probe.inc)用同一份布局绘制和命中。先把相机从首行换到第三行，每帧 8 DIP 调为 5 DIP，首帧改成 1，再滚到第 2 帧。[宿主用例](../../tests/ui_panel_timeline_checks.inc)分别在移动中和已请求提交的释放捕获通知中调用插件。相机第 4 帧的局部像素依次为 `(44,10)`、`(25,42)`、`(20,42)`。打印客户区复核四个标记及原位置底色，随后用新坐标实际选中、拖动并提交。两次失效均撤回临时选择，保持工程修订、存储键、脏标记和历史，成功提交只增加一次撤销。面板关闭后撤销、重做通过。

## 验证范围

- [定向增量构建](../../build/modern/panel-remount-01a26bf5/build-verified.log)和[最终探针构建](../../build/modern/panel-remount-01a26bf5/build-reordered.log)通过。检索工作区中 `MmsUiInputApiV1` 和 `MMS_UI_INPUT_SERVICE` 的源码消费者，直接插件为 `mms_plugin_ui_catalog_probe`。提供端复用完整表大小检查。未发现其他工作区插件直接使用该表。保留共享中间目录等已有编译警告。
- [四个契约测试](../../build/modern/panel-remount-01a26bf5/ctest-verified.log)与[八组定向检查](../../build/modern/panel-remount-01a26bf5/private-verified.log)通过。面板手势 1790 项、目录 25687 项、面板布局 664 项、面板状态 626 项、侧栏 3201 项、布局输入 859 项、输入状态 1559 项、原生选择 178 项。面板夹具覆盖同步重入，普通 DLL 复核真实业务草稿。
- [主窗滚轮](../../build/modern/panel-remount-01a26bf5/sliders-verified.log)覆盖 PMX 和 PMD 两个独立桌面进程、14 个控件、224 次滚轮断言和 10 次拖动松手断言。面板根有焦点时捕获前后可接收滚轮，主窗口持有面板捕获时拦截横纵滚轮。
- [12 个 DLL 进程](../../build/modern/panel-remount-01a26bf5/ui-reordered/summary.json)在隔离桌面运行。[面板记录](../../build/modern/panel-remount-01a26bf5/ui-reordered/mms-ui-catalog-host-panel/host.log)中 128 次框选预览平均每次 7.80 微秒，128 次四键移动平均每次 454.28 微秒。前者含候选读回，后者含共同规划和同步消息处理。数据只描述该批用例，未做独占机器对比。
- [工程对照](../../build/modern/panel-remount-01a26bf5/comparison-reordered.json)复用留存的 33 个原版观测点。[框选对照](../../build/modern/panel-remount-01a26bf5/marquee-comparison.json)用两轮留存的原版 MMD 9.32 记录核对 15 个稳定步骤。原版第 3、8、24、30 步不稳定，继续排除。本轮没有重新启动原版。
- [复核记录](../../build/modern/panel-remount-01a26bf5/verify.log)核对产物摘要、隔离桌面、日志和审计输出。原版声明清单维持已验证 39、部分实现 623、仅布局核对 69、待核查 1383。

仍待验收完整替换组件、浮窗、跨屏 DPI、实体滚轮与触控板，以及原版坐标写入的双向转换。窗口消息与客户区采样不替代硬件和整屏视觉验收。
