# 全局行名选择和后台读回

2026 年 12 月 17 日，Windows x64 Release。普通插件替换时间轴时，点击灯光行应只改变行高亮，当前帧、关键帧选区和历史都应保持不变。相机行可以在模型模式保留。没有全局行选中也是合法状态。

## 读取与边界

- 在 UI 线程用 `mms.ui.timeline` 的 `TRACKS` 视图和 `locate` 解析可见行。按[时间轴契约](../../sdk/mms/timeline-marquee.md#全局行名选择)，从 `mms.timeline.readView` 或 `readModelTracks` 读取 `globalRowMask`。从低位到高位依次表示相机、灯光、自阴影、重力。用 `readAccessoryTracks` 区分选中的附件行、当前附件和播放状态。关键帧选区由 `mms.selection.readTimeline` 表达。
- [提供端](../../src/plugins/timeline_view_host.inc)在元数据快路径中将四个值转成四位，不额外查询服务或枚举键。[服务](../../src/plugins/scene_store.cpp)拒绝未知位，失败保持调用方输出。[兼容层](../../src/plugins/legacy_timeline_projection.inc)只在自己的参考布局副本里还原四个布尔值，不再从宿主标量表读取。模型模式与当前轨道同批采样。[后台发布](../../src/plugins/legacy_effect_worker_scene.hpp)检查四位变化。
- 直接复用 [1.0 头](../../sdk/mms/include/mms/timeline.h) 原有的 32 位预留位置，偏移 36，视图和函数表各 48 字节。没有降级入口。[依赖复核](../../build/modern/global-rows-01a26bf5/consumers.json)反查七个 SDK 头及服务符号。路径追踪、MMV、PhysX、PPF-Bone、MME-RE、DXFX12、Bullet3、Nedo 及本地 MES 代码未命中，当前工作区没有单独的 MME-RE-Native 目录。已按影响范围增量构建[宿主与 Facade](../../build/modern/global-rows-01a26bf5/build-services.log)、[独立 DLL 与宿主测试](../../build/modern/global-rows-01a26bf5/build-ui.log)、[骨骼探针与相关契约](../../build/modern/global-rows-01a26bf5/build-consumers.log)。

## 原版归档和 MMS 实测

原版使用已有 MMD 9.32 记录。原版在非输入桌面创建 D3D 设备有[已知限制](abi-curve-rate-state-2026-12-17.md)，没有在用户桌面重跑。校验原包中宿主、输入、MMDLua 及各组观察插件的散列。六组 MMS 均在非输入桌面运行，使用同一固定构建，宿主和 Facade 的 SHA-256 前缀为 `6547ca1d0645` 与 `34387ee40877`。[逐步对照](../../build/modern/global-rows-01a26bf5/rows.json)只判定四个标志。

| 数据来源 | 样本 | 结果与边界 |
| --- | ---: | --- |
| 原版 MMDLua 自有管道 | 43 | 五次行名点击、22 次键操作、12 次打开或重复与导入、四次新建均一致。新建后原版包仍有旧路径，MMS 清空。 |
| 附件只读观察插件 | 26 | 三次点击附件行后四位全空，依次选中槽与顺序 (2,0)、(0,1)、(5,3)。十个选中键仍在。九个时点的保留鼠标位置不同。 |
| 混合模型只读观察插件 | 42 | 全程保留相机行。一次保留位置不同，侧栏边缘分别为 540 与 597，12 步行数不同。见[混合组差异](abi-timeline-classic-2026-12-16.md)。 |

在 MMS-ABI 根目录执行以下离线对照，需要归档的管道包及两组只读插件输出。

```powershell
& 'C:/Python314/python.exe' -B tests/plugins/compare_global_rows.py --rows build/modern/legacy-curve-01a270bd/stock-rowposted.json --selection build/modern/legacy-selection-01a270bd --run build/modern/global-rows-01a26bf5 --reference ../refs/mmd_plugin.h --output build/modern/global-rows-01a26bf5/rows.json --accessory build/modern/timeline-accessories-01a26bf5/stock-swaps2 build/modern/global-rows-01a26bf5-acc/mms-swaps6 --model build/modern/timeline-classic-01a26bf5/stock-mixed8 build/modern/global-rows-01a26bf5-classic/mms-mixed21
```

## 定向验收

- [12 个契约](../../build/modern/global-rows-01a26bf5/ctest-services.log)、[3 个相关用例](../../build/modern/global-rows-01a26bf5/ctest-consumers.log)及[组件目录](../../build/modern/global-rows-01a26bf5/private-green.log)通过。[根视图测试](../../tests/legacy_root_memory_tests.cpp)给宿主源和服务相反的标志，核对 16 种组合、非法高位、私有改写隔离、冻结副本和同代刷新。
- [14 个普通 DLL 宿主用例](../../build/modern/global-rows-01a26bf5/ui-final/summary.json)通过。四个包含完整主窗的用例各走过 16 种组合、Shift 范围、切换到附件和键选区独立性。每组连续 16384 次只读元数据，[包含结果判断](../../build/modern/global-rows-01a26bf5/ui-final.log)每次平均 38.3 至 121.5 ns，该数值不含绘制或消息分发。[原版骨骼对照](../../build/modern/global-rows-01a26bf5/compare-final.log)33 组一致，[框选](../../build/modern/global-rows-01a26bf5/compare-panel-final.log)15 组稳定样本一致，原版 4 步不稳定。
- [四个隔离分发用例](../../build/modern/global-rows-01a26bf5/worker-initial.log)通过。保持相机键拖动预览不变，单独翻转四行，各发送两次空消息，[每次只发布一次](../../build/legacy-scene-dispatch-nko6zuvr/effect-worker/result.log)，后台读回灯光和重力。
- [真实 D3D9Ex 回调](../../build/mmdfacade-callbacks-h86cf8cn/summary.json)两种 Effect 模式、三种目录和三种宿主名共 18 例通过。[测试夹具](../../tests/plugins/legacy_effect_callback_tests.cpp)补齐附件原点键、每一代的行列表和释放后的清理。在相同帧与场景修订、同一后台线程保留的视图上，先读到相机，再仅改变行标志并向主窗发空消息。回调内、嵌套与退出前均读到灯光、重力。宿主测试源中的非零重力值保留，旧字段为真。另验捕获期间替换场景、拒绝后台写入及卸载。

尚缺原版多行组合及写回语义。四项维持部分实现。后续先核验普通插件能否以稳定身份、选择修订、范围锚点和权限完成全局行及附件联合选择。禁止用键选区或组合框序号代替。旧坐标写入继续等待通用能力验收。

目前[选区接口](../../sdk/mms/include/mms/selection.h)的事件 18 对应逻辑键，事件 19 对应模型成员及活动目标。两者都无法完整表述原生[行名单击](../../src/window/ui_editor_click.cpp)的 Ctrl 切换、Shift 跨附件范围和锚点。下一项验收应覆盖只改行后重新读取、旧命令被拒绝、撤销数不变及选区事件次数。

[本轮汇总](../../build/modern/global-rows-01a26bf5/verify.log)也复核了[滚轮原点](abi-slider-pairs-2026-12-16.md#屏幕原点的时间轴与滑块焦点)。滚轮修复后的主程序完成[增量链接](../../build/modern/global-rows-01a26bf5/build-origin.log)。对这个 Release 构建（SHA-256 前缀 `84e81beed669`）用同一个 Facade 重新执行六组操作，[仍为 111/111](../../build/modern/global-rows-01a26bf5-final/rows.json)。第二轮复用原版样本。附件及模型的[17 个反例](../../build/modern/global-rows-01a26bf5/negative.log)均被对照脚本拒绝。第二轮报告可以这样复核。

```powershell
& 'C:/Python314/python.exe' -B tests/plugins/compare_global_rows.py --rows build/modern/legacy-curve-01a270bd/stock-rowposted.json --selection build/modern/legacy-selection-01a270bd --run build/modern/global-rows-01a26bf5-final --reference ../refs/mmd_plugin.h --output build/modern/global-rows-01a26bf5-final/rows.json --accessory build/modern/timeline-accessories-01a26bf5/stock-swaps2 build/modern/global-rows-01a26bf5-acc/mms-swaps7 --model build/modern/timeline-classic-01a26bf5/stock-mixed8 build/modern/global-rows-01a26bf5-classic/mms-mixed22
```
