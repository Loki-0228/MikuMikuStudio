# 自有工作区面板的指针授权与显示键编辑

2026 年 12 月 17 日，Windows x64 Release。对应 UI-07、ABI-05 和 [MMS 界面要求](../PLUGIN_UI_PRESENTATION.md)。本次复用 1.0 服务，未更改公开函数表、结构布局和旧版声明分类。

## 插件能完成的操作

插件可以在自己的工作区面板拖动以修改模型可见性。时间轴不必充当输入源。插件注册 `mms.ui.surface` 工厂和 `mms.workspace.tabs.extensions` 下的 `MMS_UI_PANEL`，按元素 ID 获取 `mms.ui.geometry` 快照，再用 `mms.ui.input` 注册局部区域。按下请求捕获时，用 `mms.pose` 读到的模型与键身份向 `mms.ui.display.edit` 提交草稿请求。移动更新预览，松手提交最后一次样本，取消丢弃预览。

[输入说明](../../sdk/mms/ui-input.md)和[显示键手势](../../sdk/mms/ui-display-edit.md)列出了完整的权限和调用顺序。[测试 DLL](../../tests/plugins/ui_display_draft_probe.inc)只通过正式服务创建面板和编辑数据。窗口父句柄来自挂载契约。测试驱动在插件外侧定位已发布区域最前方的子窗口，向它发送按下，再把移动与松手送到取得捕获的主窗口。

## 三条设计约束

- **授权跟随真实视图实例。** [初始记录](../../build/modern/display-lifetime-01a26bf5/surface-live-retry.log)中 400×80 DIP 面板的区域注册对所有者和外部插件都返回 `MMS_E_UNSUPPORTED`。[目录](../../src/plugins/ui_catalog.cpp)现在复核工厂所有者实例、元素、视图、工程与几何修订。[刷新服务](../../src/plugins/ui_refresh.cpp)在锁内提取同一版发布值，解锁后核对实际位置、尺寸和 DPI。拖动期间用缓存的 ID 查找当前条目。不同工厂错误地交回已挂载根窗口时，拒绝第二次挂载并标记该提供者无法安全卸载，避免调用错误的销毁回调破坏原窗口。
- **事件来源与坐标必须同时成立。** [根窗口路由](../../src/plugins/ui_panel_input.inc)只对实际面板按下做命中，沿父窗口逐级检查客户区、遮挡和滚动裁剪。坐标以完整的 Win32 点转换为主客户区像素，再按目标 DPI 计算局部 DIP。子编辑框保留自己的输入。主窗和面板共用[编辑门禁](../../src/plugins/integration.cpp)和[事务收尾](../../src/plugins/ui_input.cpp)。捕获转移不能释放其他窗口的捕获，主动请求主窗焦点不会被当作失焦。主循环在子窗口保留焦点时也会[优先检查 Esc](../../src/main/winmain.cpp)。
- **窗口失效立即撤销身份。** [初次销毁实验](../../build/modern/panel-input-01a26bf5/surface-lifetime-before-retry.log)中，移动回调销毁根窗口后，旧几何仍可读取，重排也未再调用工厂。[视图生命周期](../../src/plugins/ui_registry.cpp)现在从挂载起监视根窗口销毁，在销毁时撤下刷新目标并取消关联手势。下一次布局释放旧视图上下文并重建。旧几何取得结果从 0 变为 `MMS_E_NOT_READY`，工厂创建次数从 1 变为 2。更新区域需要新目标和新几何。

## 验收证据

| 范围 | 结果 |
| --- | --- |
| [面板窗口夹具](../../build/modern/panel-input-01a26bf5/surface-final-retry.log) | 406 项通过。所有者注册返回 0，外部插件和同名不同实例返回 -3。覆盖非面板拒绝、重复根窗口、编辑框、放行、无捕获双击、焦点、负坐标、滚动裁剪、隐藏、重新挂载、移动中销毁、捕获转移与客户端退役。 |
| [普通 DLL 显示键用例](../../build/modern/panel-input-01a26bf5/ui-final/mms-ui-catalog-host-edits/host.log) | 输入来自 DLL 面板。128 次捕获移动，单次运行平均 9.34 微秒。预览与视口状态一致，正式数据和场景修订保持不变。Esc 保留重做，成功提交一次。销毁面板后仍能撤销和重做。该用例也验证面板不能冒用原生时间轴绑定。 |
| [权限与工程组合](../../build/modern/panel-input-01a26bf5/ui-final/summary.json) | 11 组通过。含 PMX、PMD、原版工程和受限能力。仅 edits 组运行新面板手势。原有主窗 DX9 显示用例的 1165 个取样点分别一致，未作为面板绘制验收。 |
| [同批契约](../../build/modern/panel-input-01a26bf5/private-contracts.log) | 布局面板 664 项、输入布局 859 项、组件目录 25674 项、属性输入 1559 项、样式与画布 46 项、工作区状态 626 项、两侧挂载 3201 项通过。 |
| [普通滑块](../../build/modern/panel-input-01a26bf5/slider-panel/report.json)与 [Facade 回归](../../build/legacy-scene-dispatch-3der55y5/summary.json) | PMX、PMD 共 224 条滚轮和 10 条松手断言通过。兼容层 62 组分发用例通过。 |
| [原版留存对照](../../build/modern/panel-input-01a26bf5/comparison-final.json)与[复核结果](../../build/modern/panel-input-01a26bf5/verify.log) | 复核留存的 MMD 9.32 原始读数与本轮 MMS 工程，33 个既有观测点一致。面板输入是 MMS 扩展，原版观测点不能证明新面板行为。 |

[增量编译](../../build/modern/panel-input-01a26bf5/build-affected.log)覆盖受影响的宿主与定向测试。复测可在非输入桌面运行 `layout_session_surface_tests.exe`，再用 `tests/plugins/run_ui_curve_edit_probe.py` 的 `--private-desktop`、`--bone-project` 和 `--check-access` 组合执行 DLL 验收。夹具使用真实 Win32 窗口和合成消息。耗时包含回调与预览操作，单次测量不作为性能上限。

## 尚未验证

本轮没有把面板授权扩大到其他插件的控件、原生时间轴轨道、插值手柄或宿主绘制层。独立面板捕获中的曲线参数预览与提交、时间轴整组选区移动、跨屏 DPI、替换组件、整壳恢复和旧坐标转发仍须分别验证。显示键面板尚未实测 IK、外亲列、实时物理和多渲染后端。
