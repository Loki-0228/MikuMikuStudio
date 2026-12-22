# 原生速率快照与旧插值画布

2026 年 12 月 17 日，Windows x64 Release。涉及 ABI-05、UI-04、UI-07、ANI-01 和 EDIT-02。原版声明保持部分实现。

## 读取边界

原生插值画布的速率数据、当前可用性、拖动点和复制内容变化时机不同。过去兼容层从宿主字段分别读取四项。可见曲线服务在混合与空选区不能提供这些保留值，手柄草稿的画面还可能早于登记键。

[唯一 1.0 表](../../sdk/mms/include/mms/ui_curve.h)的 x64 大小调整到 56 字节，末项 `readRateState` 返回 48 字节的值副本。[宿主](../../src/plugins/integration.cpp)在 UI 线程读取原生速率预览或保留缓存，坐标 Y 轴向上，不在读取期间重绘或求值。[目录](../../src/plugins/ui_catalog.cpp)拒绝后台、关闭中和非法输出。普通插件按[SDK 说明](../../sdk/mms/ui-curve.md)读取，不需要输入、接管或编辑权限。

[Facade 原生客户端](../../src/legacy_adapter/native_scene.cpp)仅在自己的生命周期内缓存服务表。[场景快照](../../src/plugins/legacy_scene_memory.cpp)经同一个读取入口填充兼容侧私有副本，后台只接收已完成的快照。丢失服务或内容非法会拒绝整个候选，不允许回到宿主字段。兼容字段不授予写入权。

| 参考头字段 | 快照来源与转换 |
| --- | --- |
| `interp_curve_single` | `MMS_UI_RATE_UNIFORM` 表示有共同速率曲线，保留字节不能代替标志 |
| `edit_interpolation_curve[4]` | `controls` 转为 x1、127−y1、x2、127−y2，原生速率拖动中使用预览 |
| `interp_curve_drag_point` | `dragHandle` 为 0、1 或 2，独立插件草稿不冒充原生按下 |
| `interp_curve_edit[4][6]` | `clipboard[6]` 从逐通道的四字节转为逐控制量的六列，保留原始 Y 和未用列 |

工作区内检索了路径追踪、PhysX-MMS、PPF-Bone、MMV、MME-RE、DXFX12、Nedo-MMS、Bullet3-MMS。直接使用曲线表的消费方是 Facade 和 UI 目录探针。已[增量构建 Facade 与宿主](../../build/modern/curve-rate-state-01a26bf5/build-state.log)及[探针和相关窗口测试](../../build/modern/curve-rate-state-01a26bf5/build-clip.log)。

## 定向复核

- 初次[隔离视图测试](../../build/modern/curve-rate-state-01a26bf5/ctest-state.log)暴露旧夹具只提供编辑器标志。补入速率提供端和缺服务拒绝断言。[6 项契约](../../build/modern/curve-rate-state-01a26bf5/ctest-green.log)覆盖旧视图、Facade 表发现、关闭和重入，另有[6 项 SDK、布局与刷新](../../build/modern/curve-rate-state-01a26bf5/ctest-services.log)和[输入及布局夹具](../../build/modern/curve-rate-state-01a26bf5/private-support.log)通过。
- [目录 43 组 26266 项](../../build/modern/curve-rate-state-01a26bf5/catalog-clip-retry.log)包括零分配读数、失败输出保持、144 DPI 负原点及只改变右下可见范围的重排。接管者提交整幅图，宿主在发布时略去中心不可见的手柄，裁剪其余命中矩形。裁剪边界不触发替换画布的按下回调。
- [独立原生 DLL](../../tests/ui_catalog_host_tests.cpp)通过 [14 组宿主运行](../../build/modern/curve-rate-state-01a26bf5/ui-final/summary.json)验证 PMX、PMD、权限、策略等。相机六个不同通道通过原生复制命令进入同一份快照，混合与空选区保持副本。对照既有原版样本的[33 个数据点](../../build/modern/curve-rate-state-01a26bf5/comparison-final.json)和[15 个稳定框选步骤](../../build/modern/curve-rate-state-01a26bf5/marquee-final.json)均通过，四个原版不稳定步骤保留。
- [只读旧插件](../../build/modern/curve-reference-01a26bf5/reader.cpp)由插件加载器启动，借助原版 MMDLua 导入 VMD。初次将相对帧 33 误当绝对帧，已按打开工程的第 12 帧校验第 45 帧。采样改为等待实际导入完成，退出时允许窗口先销毁。共享 Release 目录在测试过程中被另一轮构建刷新。本轮固定首组宿主与 Facade 重新跑了边界和缩窗记录，合并时核对五组程序及观察 DLL 哈希。

## 原版与 MMS 的证据范围

[原版采样复核](../../build/modern/curve-reference-01a26bf5/stock-reference.json)核对原版 9.32 已存的 12 份 MMDLua 包。与[当前 MMS 插件读数](../../build/modern/curve-reference-01a26bf5/mms-channels-final/readout.txt)可直接对照的 9 组画布四字节均一致，覆盖打开、六通道、全部和回到 X。原版启动早期两次读到 96 DPI 下相同的四个控件矩形。选择框左上角相同，高度原版 21 像素，MMS 25 像素。不能把选择框或窗口的像素直接当作手柄位置。

[五组共 131 条记录](../../build/modern/curve-rate-state-01a26bf5/rates.json)由[比对脚本](../../tests/plugins/compare_curve_rate_state.py)复核。[常规手柄](../../build/modern/curve-reference-01a26bf5/mms-grips-final/readout.txt)、[重叠](../../build/modern/curve-reference-01a26bf5/mms-overlap/readout.txt)、[边界](../../build/modern/curve-reference-01a26bf5/mms-edge-pinned/readout.txt)与[缩窗](../../build/modern/curve-reference-01a26bf5/mms-resized-smoke-pinned/readout.txt)共 41 次手柄和边界按下，6 次移动。MMS 画布原点由 (8,688) 变成 (8,626)。当前配置下两轴相差 4 格仍在命中区，5 格已在区外。重叠时原生速率画布先查第一柄，自绘组件的通用查询仍对重叠返回冲突。只复制 X 后六列一致，清空选区不清除复制内容。手柄预览与提交分开，六次移动时旧鼠标字段均仍记录按下点。

本轮非输入桌面上的原版 9.32 初始化失败，[无插件复现](../../build/modern/curve-reference-01a26bf5/raw-smoke/result.json)提示 Direct3D 设备创建失败。尝试隐藏启动时专用窗口曾短暂取得前台，已停止，未向该窗口发送测试手势。未验证原版拖动点、命中次序、复制缓冲及骨骼场景。主窗鼠标当前值与前值尚待独立迁移，跨屏与旧坐标写回保持未验收。见[复核汇总](../../build/modern/curve-rate-state-01a26bf5/verify.log)及[工作清单](../abi/mmd-plugin-work-status.json)。
