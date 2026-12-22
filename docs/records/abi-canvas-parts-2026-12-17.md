# 插值画布的跨插件手柄定位

2026 年 12 月 17 日，Windows x64 Release。对应 UI-02、UI-04、ABI-05。接续[画布接管验收](abi-curve-takeover-2026-12-17.md)。本页记录 MMS 扩展，原版声明计数保持不变。

## 操作与风险

一个插件将手柄绘制到缩小的插值区，另一个插件需要按第一或第二控制点定位并反查命中。`mms.ui.curve.readView` 的原生位置仍然正确，但不代表接管者实际使用的位置。若继续把这组数当作自绘坐标，旧插件可能点到空白或另一个手柄。

[公开单一 1.0 头](../../sdk/mms/include/mms/ui_workspace.h)将工作区表更新为 56 字节，增加 40 字节只读表。原有接管方需要重编译。已检索工作区内的路径追踪、PhysX-MMS、PPF-Bone、MMV、MME-RE、DXFX12、Nedo-MMS 和 Bullet3-MMS 源码，这些插件未直接使用工作区表。当前消费方为[普通插件探针](../../tests/plugins/ui_workspace_probe.inc)。[增量构建](../../build/modern/canvas-parts-01a26bf5/build-canvas.log)覆盖宿主、探针、C 布局、C++ SDK、目录契约与真实窗口夹具。

## 发布与消费

- 接管方从同一份矩形产生绘制命令和命中几何。宿主[复制与校验](../../src/plugins/ui_paint.cpp)最多两个条目，首条必须不透明且覆盖整个画布。普通绘制预览没有语义时，底图手柄也不可见。完整预览和底图均走一次可检查结果的位图复制。
- [输入路由](../../src/plugins/ui_workspace_canvas.inc)只在接受事件后公布暂存帧。只读方以目标、几何和业务修订取得呈现修订。宿主校验整份快照，按 ID 定位或按半开 DIP 矩形命中。多个命中报告冲突。拒绝的帧不改变上次发布，预览撤下后旧底图令牌也失效。
- 按[SDK 说明](../../sdk/mms/ui-workspace.md)调用 `mms.ui.canvas.geometry`。插件无法通过该表取得工作区区域句柄、回调、窗口或编辑权。查到局部坐标后使用同一修订的几何快照转换。业务提交仍由持有权限的组件负责。

## 验证

[目录契约](../../build/modern/canvas-parts-01a26bf5/catalog-canvas-retry.log)通过 42 组、26231 项检查。其中五组直接验证工作区。覆盖不完整帧、重复 ID、越界与非有限值、稀疏发布、边界和重叠、无权限读取、后台线程拒绝、零分配查询、未获捕获的暂存帧、恢复时的新修订、重排、工程切换和卸载。[C 与 C++ 契约和刷新](../../build/modern/canvas-parts-01a26bf5/ctest-services.log)四项通过。[输入与布局](../../build/modern/canvas-parts-01a26bf5/private-support.log)验证挂载点、捕获、侧栏、布局和弹出窗口。

[真实窗口夹具](../../tests/ui_workspace_canvas_checks.inc)从两个独立路径加载同源 DLL，使用各自清单与插件上下文。第二个实例没有输入、接管和编辑权限。实例分别通过 SDK 解析几何和内容。验证空映射、局部命中和像素、吸附预览、Esc 恢复、提交及撤销重做。两种模型均出现 `Curve DLL workspace mapping PASS`。每组 128 次移动，[PMX](../../build/modern/canvas-parts-01a26bf5/ui-final/mms-ui-catalog-host-pmx/host.log)平均 53.90 微秒，[PMD](../../build/modern/canvas-parts-01a26bf5/ui-final/mms-ui-catalog-host-pmd/host.log)平均 22.28 微秒。数值是该次宿主夹具的移动耗时，包含绘制和输入，存在机器负载差异。

[14 组运行](../../build/modern/canvas-parts-01a26bf5/ui-final/summary.json)包括缺权限、禁用接管和安全模式。原版 MMD 9.32 留存样本复核中，[33 项数据观测](../../build/modern/canvas-parts-01a26bf5/comparison-final.json)及[15 个稳定的框选步骤](../../build/modern/canvas-parts-01a26bf5/marquee-final.json)一致。原版两次结果不一致的步骤 3、8、24、30 保留，未计入通过。以上对照仅覆盖原有行为。新服务及滚轮保护属于 MMS 界面验收。

## 剩余范围

只读几何依赖接管者主动发布。宿主可以验证范围、版本与权限，无法证明任意第三方绘制和声明完全一致。仍需原版插值窗口、父区和画布坐标往返采样，验证重叠、裁剪、缩放和跨屏重排。完整面板替换、释放空间和旧插件坐标写入尚未开放。[复核结果](../../build/modern/canvas-parts-01a26bf5/verify.log)与[工作清单](../abi/mmd-plugin-work-status.json)分开记录原版覆盖与 MMS 扩展。
