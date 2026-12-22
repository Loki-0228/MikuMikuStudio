# 显示键交互草稿与视口隔离

2026 年 12 月 17 日。普通插件用 [mms.ui.display.edit 1.0](../../sdk/mms/ui-display-edit.md) 从输入区域发起手势。此项属于 MMS 扩展。原版声明覆盖仍按独立对照统计。

## 服务与生命周期

- [服务查询](../../src/plugins/manager.cpp)同时检查 `ui.input`、`ui.command`、`pose.keys.edit`。新增的是独立的 [64 字节 1.0 表](../../sdk/mms/include/mms/ui_display_edit.h)，保持已发布的 `mms.pose` 表和原版布局不变。[C 断言](../../tests/ui_catalog_c_layout.c)与 C++ 布局一致。
- [输入路由](../../src/plugins/ui_display_input.inc)校验线程、回调、区域、捕获请求和工程，区分显示、曲线及移键令牌。所有者只能在按下时选取一个模型的有序列，初始前后值必须一致。移动与松开时固定原行、原值、登记槽与列。共享的[缓冲区检查](../../src/plugins/pose_spans.hpp)限制别名和越界。
- [宿主草稿](../../src/plugins/native_display_draft.inc)保留模型与显示链依赖并复用[参数预览](abi-display-preview-2026-12-17.md)的列校验和求值。回调成功并处理事件后才切换样本。重复样本不重算矩阵。弹起时重新取值并申请提交，释放捕获后复核，再走正式显示键命令。无修改保留重做，失败和中断撤销预览。
- [私有姿态](../../src/plugins/native_display_draft_pose.inc)用候选窗口重新采样干净的绑定骨，保留脏姿态、缩放和物理结果，自身引用使用私有表，外亲只复制参与计算的骨位置与矩阵。不会步进物理。生效的 IK、外亲或尚未初始化的可见模型需要独立求值。无法建立候选时保留宿主数据。
- [帧作用域](../../include/mikumikustudio/display_preview.hpp)在[交互绘制入口](../../src/render/frame_scene.cpp)固定只读快照，录制、烘焙、播放、静帧和序列输出排除草稿。嵌套输出临时屏蔽外层。预览结束后下一帧回到原值，已开始的读取保有自己的生命周期。登记键、PMM 保存和兼容视图未改为读取私有草稿。

## 定向验收

| 范围 | 结果与复查入口 |
| --- | --- |
| 增量编译 | [直接依赖](../../build/modern/display-draft-01a26bf5/display-tlog-scan.json)扫描 487 份 Release 日志，13 个目标引用新服务或绘制头。[输入](../../build/modern/display-draft-01a26bf5/build-input.log)、[宿主](../../build/modern/display-draft-01a26bf5/build-host.log)、[关联目标](../../build/modern/display-draft-01a26bf5/build-final.log)和[缓存夹具](../../build/modern/display-draft-01a26bf5/build-isolated.log)通过。[工作区其他插件和内置路径追踪](../../build/modern/display-draft-01a26bf5/external-users.log)未发现直接引用。 |
| 普通插件 | [11 个隔离桌面](../../build/modern/display-draft-01a26bf5/ui-final/summary.json)均通过。[真实 DLL](../../tests/plugins/ui_display_draft_probe.inc)在显示行根键捕获，[宿主](../../tests/ui_display_draft_checks.inc)核对候选和正式列。拒绝缺权限、无捕获、过期对象、换键换列和跨服务令牌。Esc、失焦、移除区域、回调失败、缺少最后更新、释放中断及空操作均有检查。实际变更一次提交和撤销重做通过。 |
| 连续输入 | [128 次交替预览](../../build/modern/display-draft-01a26bf5/ui-final.log)平均 24.40 微秒，覆盖窗口消息、插件调用、样本应用和校验。仅计小模型可见性手势，不含 GPU 呈现耗时，也未测密集 IK 的帧率。 |
| 姿态与历史 | [载荷 308 项](../../build/modern/display-draft-01a26bf5/payload-final-retry.log)、[动画 4,322 项](../../build/modern/display-draft-01a26bf5/motion-final-retry.log)、[移键 2,021 项](../../build/modern/display-draft-01a26bf5/move-final-retry.log)通过。[原生夹具](../../tests/native_display_payload_checks.inc)覆盖单节 IK 末端往返、外亲矩阵、脏骨与缩放、同值零分配、失效和取消。 |
| 渲染数据 | [骨矩阵缓存](../../build/modern/display-draft-01a26bf5/bones-isolated-retry.log)核对单骨变化、静止复用、嵌套输出、在绘制中取消及恢复后的完整记录。[11 项 CTest](../../build/modern/display-draft-01a26bf5/ctest-final.log)包含投影、描边、蒙皮、ABI 和 Facade 回归。 |
| 测试环境 | 非输入桌面的 D3D9 HAL 设备创建失败，影响[调度器](../../build/modern/display-draft-01a26bf5/schedule-final-retry.log)和[顶点缓存](../../build/modern/display-draft-01a26bf5/vertices-final-retry.log)。新增 `--viewport-bones-only` 单测跳过窗口初始化，运行相同骨矩阵检查。独立隐藏窗口的[顶点缓存单测](../../build/modern/display-draft-01a26bf5/vertices-local.log)通过 611 组逐字节比较。[调度器夹具](../../tests/sidebar_resize_tests.cpp)补上已有的非输入桌面检测后，[完整调度器场景](../../build/modern/display-draft-01a26bf5/schedule-isolated-retry.log)通过。 |
| 窗口与滚轮 | [主窗 PMX、PMD](../../build/modern/display-draft-01a26bf5/slider-isolated/report.json)共 56 组，每组验证正向、反向与两次半格输入，包含水平和垂直消息。检查滑块、数值框、缩放、历史与捕获。[目录](../../build/modern/display-draft-01a26bf5/catalog-final-retry.log)、[布局](../../build/modern/display-draft-01a26bf5/layout-final-retry.log)、[输入](../../build/modern/display-draft-01a26bf5/input-final-retry.log)、[效果接口](../../build/modern/display-draft-01a26bf5/effect-final-retry.log)通过。 |
| 旧插件 | [62 组分发](../../build/modern/display-draft-01a26bf5/dispatch-final.log)覆盖拒绝、重放和后台快照。[原版 MMD 9.32 存档与 MMS](../../build/modern/display-draft-01a26bf5/comparison-final.json)的 33 个观测点一致。[另一次链表复核](../../build/modern/display-draft-01a26bf5/chain-current.json)第 3 至 32 步有效数据一致，含 12 个拖动样本。33 个原始记录仅 15 个完全一致。初始化和非活动区差异仍保留。 |

## 边界与后续

[核验脚本](../../build/modern/display-draft-01a26bf5/verify.py)检查证据、构建、原版存档、负对照和审计清单。原版数据复用已保存的只读实测记录，本轮没有在原版执行显示键写入。未将新服务计入原版已验证项。

下一步检查插件在捕获中停用、工程重建、几何换代和非空列的替换面板操作。仍需实测运行中物理变化、依赖此模型的其他模型、隐藏模型首次显示、录制输出及 DX9、DX12 和 MMV 的最终画面。原版非空 IK、外亲、选区和跨池重排继续单独核查。
