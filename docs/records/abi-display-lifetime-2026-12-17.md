# 显示键预览的捕获生命周期和 DX9 回读

2026 年 12 月 17 日。延续[显示键草稿](abi-display-draft-2026-12-17.md)对照，使用普通插件、主窗网格和真实工程重载。本轮涉及 MMS 扩展。没有更改 SDK 函数表或原版结构。

## 捕获及重入

| 操作 | 原先观察 | 修复与结果 |
| --- | --- | --- |
| 在宿主释放鼠标时重入绘制 | [修复前失败](../../build/modern/display-lifetime-01a26bf5/ui-before.log)。`ReleaseCapture` 同步分发 `WM_CAPTURECHANGED`，新一帧仍能取得旧视图 | [路由](../../src/plugins/ui_input.cpp)在释放前撤下来源，保留最终候选直到回调结束。嵌套 `WM_CANCELMODE` 取消提交。 |
| 其他控件接管捕获 | [第二次独立失败](../../build/modern/display-lifetime-01a26bf5/ui-transfer.log)。消息尚未到达宿主路由，新的绘制仍读旧图 | [插件读回](../../src/plugins/ui_display_input.inc)和[帧入口](../../src/plugins/native_display_draft.inc)校验实际捕获窗口。旧令牌返回过期，新控件保留捕获。 |
| 调整尺寸并还原 | 恢复到相同尺寸不能恢复原修订 | 先取消一次，随后释放不会提交。旧区域在两次尺寸变化后均被拒绝。插件重新取得几何，后续提交和撤销成功。 |
| 保存、重开和卸载 | 需要独立验证工程和 DLL 两种生命周期 | 先保存[两键副本](../../build/modern/display-lifetime-01a26bf5/ui-final/mms-ui-catalog-host-edits/display-before.pmm)。拖动时保存被拒绝，没有创建目标文件，候选仍可读。重新打开副本会取消捕获，清除历史，拒绝旧项目样本。重新发起手势后关闭，插件在 `UI_CLOSING` 查询到 `STOPPING` 取消结果，最后卸载 DLL。 |

[宿主测试](../../tests/ui_display_draft_checks.inc)实际调度按下、移动、释放、调整窗口与重开文件。[插件](../../tests/plugins/ui_catalog_probe.cpp)只使用公开表。其关闭回调和测试执行器都核对停用顺序。测试通过非输入桌面的窗口消息驱动，未测实体鼠标和跨屏切换。

## 视口和姿态

[回读夹具](../../tests/ui_display_viewport_checks.inc)在 DX9 交互帧内直接调用生产渲染器，确认场景计数增加，读取呈现前的后缓冲。保持相同视口和静止播放头，仅在取样期间关闭抗锯齿。忽略边缘 HUD，筛选与可见基线 RGB 至少相差 24 且落到背景色的像素，逐阶段保留与预期每通道偏差不超过 2 的同位置像素。要求至少 16 点且最终保留九成以上。

[最终日志](../../build/modern/display-lifetime-01a26bf5/ui-final/mms-ui-catalog-host-edits/host.log)记录的视口为 1024 × 576。移动隐藏、Esc、提交和第一次撤销四次比较均保留 1,165 / 1,165 点。位置 (532, 432) 从 `C53819` 变为 `FFFFFF` 并恢复。此项只验证 DX9 后缓冲的可见性变化，未验证其他渲染器、录制成片或实际屏幕。

[私有求值](../../src/plugins/native_display_draft_pose.inc)仅冻结参与本次计算的外亲骨位置、矩阵和身份。已解析目标按[通道与索引查验](../../src/plugins/scene_element_identity.hpp)，没有每次逆向遍历全部骨骼。已应用和待应用候选分别复核。更换外亲失败保留上一个样本。已引用的外亲发生移动时，即使场景修订相同，继续提交也被拒绝。进行中的绘制保留原值 27，新帧使用正式骨表，重新捕获后得到 28。未参与求值的外亲矩阵变化不会误取消。

重复的同步更新和读回各去掉一次源池遍历，保留跨插件回调的独立校验。128 次交替移动平均每次 11.65 微秒，包含窗口消息和 DLL 调用，未计入绘制。样本为两键项目，不据此推断密集工程的耗时。

## 已确认的面板缺口

[工作区面板夹具](../../tests/plugins/layout_session_surface_tests.cpp)通过工厂创建真实子窗口，向目录解析 PANEL 身份并获取几何。[运行记录](../../build/modern/display-lifetime-01a26bf5/surface-live-retry.log)给出 400 × 80 DIP、修订 1。使用相同元素、实例、工程和几何修订时，所有者与其他插件注册区域均返回 `MMS_E_UNSUPPORTED`，没有分配句柄。首次试验没有初始化输出结构头，得到参数错误。补齐头后才得到上述结果。

[发布端](../../src/plugins/native_ui_catalog.cpp)目前对时间尺、网格、轨道和插值区开放指针。[输入区域校验](../../src/plugins/ui_catalog.cpp)要求已授权的原生观察目标。独立面板还需要验证所属实例、根窗口和授权，将该窗口的实际指针转换到同一版几何坐标，区分面板背景、原生子控件及其他插件。现阶段不能据此开放旧坐标写入。

## 定向验收与剩余范围

- [Release 依赖](../../build/modern/display-lifetime-01a26bf5/display-tlog-scan.json)扫描 487 份日志，命中 14 个直接目标，已核对[宿主](../../build/modern/display-lifetime-01a26bf5/build-final.log)和[关联构建](../../build/modern/display-lifetime-01a26bf5/build-dependents.log)。[外部及内置插件检索](../../build/modern/display-lifetime-01a26bf5/external-users.log)没有直接引用。
- [普通插件](../../build/modern/display-lifetime-01a26bf5/ui-final/summary.json)通过 11 组隔离桌面用例。[原生载荷](../../build/modern/display-lifetime-01a26bf5/payload-live-retry.log)通过 332 项，[动画](../../build/modern/display-lifetime-01a26bf5/motion-live-retry.log)通过 4,322 项，[移键](../../build/modern/display-lifetime-01a26bf5/move-live-retry.log)通过 2,021 项。[主窗滚轮](../../build/modern/display-lifetime-01a26bf5/slider-final/report.json)通过 PMX 与 PMD 共 224 项检查。
- [7 项 CTest](../../build/modern/display-lifetime-01a26bf5/ctest-final.log)和[62 组分发](../../build/modern/display-lifetime-01a26bf5/dispatch-final.log)通过。[原版 9.32 归档与本次 MMS](../../build/modern/display-lifetime-01a26bf5/comparison-final.json)的 33 个观测点一致。[独立键链](../../build/modern/display-lifetime-01a26bf5/chain-current.json)第 3 至 32 步有效值一致，含 12 个拖动点，原始记录 15 / 33 完全一致。保留初始化与非活动区域差异。
- [核验脚本](../../build/modern/display-lifetime-01a26bf5/verify.py)检查二进制、输入样本、旧版对照、负例、链接和审计输出。12 条显示配置声明仍为部分实现。后续还要验证独立面板、DX12、MMV、实时物理、模型间反向依赖、原版非空外亲和 IK，以及跨池重排。
