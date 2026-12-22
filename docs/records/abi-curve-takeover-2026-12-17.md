# 插值画布接管与自定义手柄

2026 年 12 月 17 日，Windows x64 Release。对应 ABI-05、UI-02、UI-04、UI-07、ANI-01 和 EDIT-02。普通插件如何在原生插值区使用不同的手柄布局，并保证画面、命中和共同历史一致，是本次的验收场景。

## 接管边界

[工作区服务](../../sdk/mms/ui-workspace.md)为独立的 [1.0 表](../../sdk/mms/include/mms/ui_workspace.h)，x64 下 48 字节，状态值 32 字节。[管理器](../../src/plugins/manager.cpp)要求同时具备 `ui.workspace.replace` 与 `ui.input`。接管只提供呈现与输入，业务权限另行核对。此次接管保留插值画布原有矩形，原生离屏曲线和选择发布继续维护，以便查询和回退。周围按钮、通道选择、停靠树、视口空间没有改变。

[实现](../../src/plugins/ui_workspace_canvas.inc)以插件实例、目标实例、工程、几何和曲线内容修订为准。首帧须以完整不透明底图起始。校验、分配或绘制失败时不留下半个挂载。普通层和普通命中区域在接管期间让位。裸点击、放行、双击与迟到的释放均不能再进入原生手柄。自定义手柄通过参数快照和受控草稿完成编辑，只有已授权的曲线参数读取能使用这一范围。时间轴和其他面板的权限保持原样。

[宿主绘制](../../src/window/wm_paint.cpp)先检查矩形、修订和有效画面。成功时按损伤区域复制不透明位图，跳过该处的原生曲线复制。失败时同帧恢复原生绘制。绘制过程中无插件回调。取消通知和捕获释放在安全时机执行。回调报错、布局或业务修订失效、主动释放、插件退休后，不再派发到旧接管区域。

## 可复核用例

- [C 布局](../../tests/ui_catalog_c_layout.c)检查表大小、字段偏移和调用方打包还原。[目录和画布夹具](../../tests/ui_workspace_contract_checks.inc)通过[40 组共 25928 项检查](../../build/modern/curve-takeover-01a26bf5/catalog-copy-retry.log)，其中 3 组专测工作区。覆盖 144 DPI、负原点、半开矩形、同名客户端、错误线程、无效首帧、旧修订、回调重入、用户取消、窗口重排、切工程和卸载。另以空目标 DC 和偏移矩形模拟复制不可用与重排，确认绘制时不进入插件，后续只取消一次。
- [普通 DLL](../../tests/plugins/ui_catalog_probe.cpp)通过服务查询验证完整 1.0 表、拒绝 1.1 和短表、失败保持输出。[宿主夹具](../../tests/ui_workspace_canvas_checks.inc)核对真实窗口中的像素、捕获、原生控点和历史。已有普通图层和先注册的区域都不能抢占。放行后无原生拖动。交还、换通道或回调失败后原生控点再次可用。按原生手柄语义操作时，插件吸附结果为 (24,52)。
- [独立布局的探针](../../tests/plugins/ui_workspace_probe.inc)只从服务获取尺寸和参数，绘制上方的贝塞尔曲线和双手柄。原生命中点按下不启动手势。新手柄位于原生命中范围之外。移动时 DLL 用局部坐标和 16 单位吸附计算请求，像素取样确认有效点 (16,64) 与指针、按下点分离。Esc 后原值、场景修订和重做分支不变。再次拖动并释放得到 (64,48)，原始相机键由测试宿主读回，撤销和重做各一次。插件没有读取宿主内部对象。
- [PMX](../../build/modern/curve-takeover-01a26bf5/ui-final/mms-ui-catalog-host-pmx/host.log) 与 [PMD](../../build/modern/curve-takeover-01a26bf5/ui-final/mms-ui-catalog-host-pmd/host.log) 各发送 128 次自定义画布移动，平均每次 16.36 和 14.37 微秒。计时包含同步消息、参数约束、预览列表编译和提交。像素取样单独执行。该记录没有测量合成显示延迟。
- [安全模式](../../build/modern/curve-takeover-01a26bf5/ui-final/mms-ui-catalog-host-safe-ui/host.log)与[用户禁用](../../build/modern/curve-takeover-01a26bf5/ui-final/mms-ui-catalog-host-workspace-disabled/host.log)分别运行。测试进程把 `--safe-ui` 解析到与 [WinMain](../../src/main/winmain.cpp) 相同的启动入口。配置用例在隔离目录写入 `sections.workspace.allowNativeReplacement=false`。两者均能发现服务，接管被拒，原生像素与按下仍然正常。设置读取的缺失、禁用、损坏和锁竞争由[设置契约](../../build/modern/curve-takeover-01a26bf5/ctest-store.log)覆盖。未通过实际发布程序的完整命令行启动流程做交互测试。

## 验收与剩余项

[Release 重链接](../../build/modern/curve-takeover-01a26bf5/build-policy.log)、[探针和宿主增量编译](../../build/modern/curve-takeover-01a26bf5/build-custom.log)、[C 与 C++ 契约](../../build/modern/curve-takeover-01a26bf5/ctest-services.log)、[面板及输入回归](../../build/modern/curve-takeover-01a26bf5/private-support.log)和[隔离进程清单](../../build/modern/curve-takeover-01a26bf5/ui-final/summary.json)分别保留。新表没有修改已有公共头。当前工作区内新增表的直接插件使用者为普通 UI 目录探针，未发现路径追踪、PhysX、MMV、PPF-Bone、MME-RE 或 DXFX12 插件引用新头或申请新服务。未运行全量构建或回归。

对比留存的 MMD 9.32 样本，[业务读回](../../build/modern/curve-takeover-01a26bf5/comparison-final.json)覆盖 33 项，[框选](../../build/modern/curve-takeover-01a26bf5/marquee-final.json)覆盖 15 个稳定步骤，第 3、8、24、30 步仍单列。原版没有定义该接管服务，声明状态保持独立。[汇总核验](../../build/modern/curve-takeover-01a26bf5/verify.log)包含二进制摘要、定向测试和审计清单一致性。

当前 `readView` 返回原生控制点。另一插件无法仅凭它推算压缩布局的手柄位置。下一步应让替换组件按语义发布只读命中信息，并在预览、取消、重排或销毁时与画面一起换代。缺失或歧义时不得向猜测的位置发送输入。整块参数区与时间轴的替换、布局空间回收、旧版坐标写入、真实跨屏 DPI、整壳和人工视觉验收仍未完成。
