# 插件自有面板上的插值手柄

2026 年 12 月 17 日，Windows x64 Release。覆盖 UI-04、UI-07、ANI-01 和 EDIT-02。普通 DLL 利用 [mms.ui.curve.edit 1.0](../../sdk/mms/ui-curve-edit.md) 在自己的工作区面板中绘制和拖动手柄。使用原有函数表、权限及结果句柄，公开结构体布局没有变化。

## 原有问题

[原生画布手势](abi-ui-curve-draft-2026-12-16.md)要先绑定原生手柄的真实命中。[独立数值操作](abi-ui-curve-parameters-2026-12-16.md)可在没有原画布时读参数，但写入只接受直接命令。在插件自己的面板中按下相机速率手柄时，[真实 DLL 的 readParameters 返回 -7](../../build/modern/panel-curve-01a26bf5/ui-red.log)。宿主把指针回调也当成了重入。

## 现在的边界

- [输入路由](../../src/plugins/ui_input.cpp)只允许拥有该工作区面板的插件在当前区域的直接按下回调内绑定参数。放行后下一区域必须重新获取。手柄命中由面板用自己的局部坐标判定，原生插值区继续检查真实画布命中。命令入口 `applyParameter` 的权限不变。
- [面板业务草稿](../../src/window/curve_publication.cpp)保留工程、选区、时间轴键、曲线、历史对象与修订。数值模式保留原始轨道信息，并在提交时用原请求重新拟合，避免将有效落点重复换算。移动时不绘制宿主曲线位图，插件自行绘制受约束的落点。
- [插件示例](../../tests/plugins/ui_panel_curve_probe.inc)在 120 × 56 DIP 的局部区域绘制并命中手柄。按下时重新读取来源。移动时以 `previewParameter` 得到本次有效坐标，`updateDraft` 传入原请求，下一次回调通过 `readDraft` 核对。松手时传入最后一个样本并请求提交，宿主退出回调、释放捕获后复查编辑条件、选区和草稿。取消、放行或失败均不能写键。

## 定向验收

[窗口夹具](../../tests/ui_panel_curve_checks.inc)在非输入桌面的真实子窗口上按下，移动和松手由捕获的主窗口处理。每次测试都临时撤下原生曲线 DC，并监视通道及联动控件。预览不读这两个控件。由 DLL 处理 `WM_PRINTCLIENT`，检测原始手柄、移动后有效落点、撤销预览以及提交、撤销和重做后的刷新像素。消息由测试合成，像素来自插件绘制回调。

| 项目 | 结果 |
| --- | --- |
| [PMX](../../build/modern/panel-curve-01a26bf5/ui-scale/mms-ui-catalog-host-pmx/host.log) 和 [PMD](../../build/modern/panel-curve-01a26bf5/ui-scale/mms-ui-catalog-host-pmd/host.log) | 相机和骨骼的速率、数值手柄，缩放双键同改和邻键联动均通过。两侧分别核对原始字节、未修改手柄权重、最终落点、单次历史和重放。数值模式在释放捕获期间换到同一区间的另一枚键，旧请求均返回 `MMS_E_STALE`。 |
| [面板权限和生命周期](../../build/modern/panel-curve-01a26bf5/surface-ready-retry.log) | 623 项通过。另一个同名客户端、嵌套调用和未授权请求不能取得绑定。六次草稿覆盖捕获转移、失效、提交申请后回调失败、撤权、宿主转忙和正常提交，六次均已回收，仅正常提交写入。 |
| [契约与历史](../../build/modern/panel-curve-01a26bf5/private-contracts.log) | 组件目录 25674 项、布局输入 859 项、面板 664 项、属性状态 1559 项，曲线写入 3834 项、骨骼写入 4424 项、负帧曲线核心 4507 项通过。另有 [C 和 C++ SDK 契约](../../build/modern/panel-curve-01a26bf5/sdk.log)两项通过。 |
| [真实插件矩阵](../../build/modern/panel-curve-01a26bf5/ui-scale/summary.json)与[滑块复测](../../build/modern/panel-curve-01a26bf5/slider-curve/report.json) | 11 组 DLL 工程与权限用例通过。PMX、PMD 另有 224 条滚轮、10 条拖动松手断言通过。 |

两种模型各测六种场景，每种连续发送 128 次移动，共 1536 次。各场景的单次平均耗时在 5.03 至 7.80 微秒之间。计时含消息分发、插件回调、预览计算和面板失效，不含随后绘制和屏幕合成。数据为本机单轮观测。

## 与原版对照

从 [MMD 9.32 和 MMDLua 留存记录](../../build/modern/legacy-curve-01a270bd/stock-channels.json)关联的六份通道数据包复核旧画布字节。两次运行的 `curve-channels.vmd` 与留存原件的 SHA-256 均为 `8d5f4ce067220e9339409f43590ad7c2034e19a2e2e29577109798bf700f1aae`。[六个相机通道](../../build/modern/panel-curve-01a26bf5/curve-comparison.json)每通道四个字节分别吻合。另有[既有工程 33 个观测点](../../build/modern/panel-curve-01a26bf5/comparison-scale.json)一致。未重启原版。工作区面板、权重精度和捕获提交由 MMS 扩展测试证明，不增加旧声明已验证数。

[增量构建](../../build/modern/panel-curve-01a26bf5/build-affected.log)与[验收复核](../../build/modern/panel-curve-01a26bf5/verify.log)覆盖当前构建和日志。未验证完整替换面板、真实多屏 DPI、自由曲线界面、原版骨骼拖动及旧坐标写入。下一项检查自有面板如何通过公开服务建立时间轴选区并移动整组键。
