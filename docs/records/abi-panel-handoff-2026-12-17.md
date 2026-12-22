# 工作区页签切换与插件实例归属

2026 年 12 月 17 日，Windows x64 Release。两个插件各自挂载一个工作区面板，在时间轴整组选中并拖动关键帧的过程中切换到曲线面板，再切回时间轴。此次检查覆盖宿主管理的工作区页签。原生曲线或时间轴整块替换、整壳切换、旧坐标写入和跨屏 DPI 均未验收。

## 手势交接

[面板切换](../../src/plugins/native_ui.cpp)在撤销临时布局之前记录被选中项的句柄、注册代次及已有根窗口实例。换页前由[输入路由](../../src/plugins/ui_input.cpp)取消当前挂载容器中的捕获。同步回调结束后再检查目标。重入或目标已重建时停止本次操作，不能用新实例接收旧请求。排版先隐藏旧页，再显示新页。隐藏、显示或聚焦失败时，只尝试恢复仍有效的原实例，已经取消的手势保持结束。

[窗口消息](../../src/plugins/ui_panel_input.inc)在原容器内拦截上一手势迟到的拖动与左键释放。新按下重新命中。测试覆盖两个切换方向、捕获转移期间重入、回调忽略操作或在操作前后抛出异常、同一注册项重新挂载、保留未提交文本和重试。

- [原始失败](../../build/modern/panel-handoff-01a26bf5/surface-red-retry.log)共 2052 项中 30 项失败。[扩大故障覆盖后](../../build/modern/panel-handoff-01a26bf5/surface-failover-retry.log)，没有注册任何组件的同名客户端退出也会使已有捕获失效。修复后只在实际移除注册项时发布变更，临时布局的撤销独立发布。
- [双面板夹具](../../tests/plugins/panel_handoff_checks.inc)在非输入桌面上通过[2265 项面板检查](../../build/modern/panel-handoff-01a26bf5/surface-verified-retry.log)。宿主在进入下一页的显示回调前完成取消和释放。迟到的释放未触发新页原生处理，正常的新按下和释放仍可执行。
- [真实宿主测试](../../tests/ui_panel_timeline_checks.inc)使用同一普通探针 DLL 的两份本地副本及不同清单 ID。插件通过公开服务操作，测试宿主在自己的窗口上模拟页签选择。时间轴中相机第 4 和 6 帧、灯光和阴影第 4 帧临时右移两帧后切换。原页收到 `MMS_UI_CANCEL_HIDDEN`，业务草稿返回 `MMS_E_CANCELLED`，持久关键帧、原选区和历史保持不变。曲线页得到焦点，原插件无法作废对方映射或注册输入。反向切换同样释放捕获。重取几何后可以完成提交、撤销和重做。
- [面板进程](../../build/modern/panel-handoff-01a26bf5/ui-verified/mms-ui-catalog-host-panel/host.log)共 2829 项。整组移动 128 次预览平均每次 641.83 微秒。计时包括该测试的编辑路径，单次运行不用于推断帧率或性能改善。

## 读写和生命周期

[注册表](../../src/plugins/ui_registry.cpp)对动态组件、命令、属性、事务和租约核对实际注册实例。[临时布局](../../src/plugins/ui_layout_preview.cpp)同样检查目标和祖先。持久化布局组按稳定 ID 保存，显式布局操作仍受自身权限约束。插件退出不再删除同名其他实例的组件。

[刷新队列](../../src/plugins/ui_refresh.cpp)将实例归属和拓扑、刷新目标一起发布。后台请求比较缓存身份，不读取 UI 线程的注册表，不向插件暴露宿主地址。只有布局事务创建的持久组可以按布局所有者 ID 匹配。刷新目标换注册实例后旧代次失效。属性服务在绑定前核对配对客户端。

- [同名客户端测试](../../tests/plugins/client_identity_checks.inc)直接构造两个内部客户端，用于检验实例隔离。实际插件管理器禁止同时装载同 ID 的清单。
- [修复前](../../build/modern/panel-handoff-01a26bf5/surface-refreshred-retry.log)同名客户端可查询面板目标，并能凭复制的目标从工作线程申请重绘。修复后两次请求均返回 `MMS_E_ARGUMENT` 且不改写输出。原客户端仍可从工作线程申请、取消并释放票据，正常完成原手势。
- [刷新和属性定向测试](../../build/modern/panel-handoff-01a26bf5/private-refreshverified.log)覆盖后台重绘、依赖、子树、输入、菜单、状态、数据、布局、订阅和恢复。订阅探针按完整的 1.0 表验证普通与范围操作，旧前缀和 1.1 查询失败且保留输出。此轮未修改公共 SDK 函数表。

## 复核范围

[增量编译](../../build/modern/panel-handoff-01a26bf5/build-combined.log)和[刷新夹具重编译](../../build/modern/panel-handoff-01a26bf5/build-refreshverified.log)后运行[布局契约 5 项](../../build/modern/panel-handoff-01a26bf5/ctest-verified.log)、[UI 与刷新契约 4 项](../../build/modern/panel-handoff-01a26bf5/ctest-uiverified.log)、[隔离桌面 9 组](../../build/modern/panel-handoff-01a26bf5/private-verified.log)和[普通插件 12 个进程](../../build/modern/panel-handoff-01a26bf5/ui-verified/summary.json)。[滚轮与长按](abi-slider-pairs-2026-12-16.md#曲线通道树滚动条)单独记录。

使用已留存的 MMD 9.32 样本，[数据对照](../../build/modern/panel-handoff-01a26bf5/comparison-verified.json)匹配 33 项，[框选对照](../../build/modern/panel-handoff-01a26bf5/marquee-comparison.json)匹配 15 个稳定步骤。原版第 3、8、24、30 步采样不稳定，单列保留。页签交接属于 MMS 操作，原版样本只对照业务数据。未增加参考头已验证声明。[复核结果](../../build/modern/panel-handoff-01a26bf5/verify.log)包含二进制摘要、审计和链接检查。
