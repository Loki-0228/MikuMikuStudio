# 时间轴命中表与拖动预览

本轮按 [mmd_plugin.h 审计清单](../abi/mmd-plugin-status.json) 保留八项部分实现。未改变 SDK 结构、版本或服务注册。

## 数据来源和生命周期

- [投影](../../src/plugins/legacy_timeline_projection.inc)通过 [mms.timeline 1.0](../../sdk/mms/include/mms/timeline.h) 的同一次成功读取获取可见范围、滚动、模式、手势及键行。通常先用 128 行栈空间，超出容量时按返回数量有界重试。检查版本、所有者、类型、槽位、已提交帧、选中标志和可见范围。宿主绘制缓存不作为输入。
- 只填充兼容层自己的隔离视图。四个全局单行各 200 列，附件和三种模型网格各 200 × 200，按列再按行索引。单行和附件以 -1 表示空格，0 是有效槽。模型直接命中槽 0 记作 -10，空格 0，折叠时优先选中标记 -1，其次 -2。这些模型标记还需原版验证。
- 选中正帧的预览使用已提交帧加偏移，固定根键不移动。同一骨骼或表情出现多次只移动一次。隐藏的选中键可参与拖动记录，不填可见单元。`kf_selection` 保留已提交帧。释放后在新视图中恢复，未生成虚构的原生负帧槽。
- [场景编辑](../../src/plugins/legacy_scene_history.cpp)依据基线识别预览期间的关键帧池改动，以 `MMS_E_BUSY` 拒绝整笔混合编辑。测试同时改相机位置和预览池，确认真实键和相机未动且历史为空。
- [后台快照](../../src/plugins/legacy_effect_worker_scene.hpp)在已有读取请求后，由所有者线程核对视图元数据。列数、起始帧、列表滚动、模式、锚点、手势和偏移改变时重新发布，原读取作用域继续持有旧副本。[同帧选区及行变化](abi-timeline-rows-2026-12-16.md)另以显式失效信号合并刷新。

## 可复核证据

[原版 MMD 9.32](../../build/modern/legacy-hit-observer-01a26bf5/origbatch/result.json)及 [MMS Release](../../build/modern/legacy-hit-observer-01a26bf5/mmsbatch09/result.json)使用同一 PMM、VMD、原版 MMDLua 和只读观察插件。原版主程序哈希来自采样记录，未从采样目录重新读取原版 EXE。可用[逐格比较脚本](../../build/modern/timeline-hits-01a26bf5/compare_hits_09.py)复核[结果](../../build/modern/timeline-hits-01a26bf5/comparison-09.json)。

| 项目 | 结果 |
| --- | --- |
| 打开、重复读取、导入、按下、移动、返回、释放、根键按下与释放、新建 | 10 对快照共 1,608,000 对单元格无差异。相机、灯光、阴影、重力共 68 对有效槽帧号相符 |
| 拖动中的三次采样 | 相机槽 1、2 由 4、6 移到 6、8 再返回。灯光与自阴影槽 1 由 4 移到 6 再返回。9 对非空选区、12 对记录一致 |
| 释放、根键按下与释放、新建 | 双方选区指针均空。原版前三组旧计数为 2、1、1，MMS 清零。仅 6 对快照全部比较项目一致 |
| [参考头测试](../../tests/legacy_timeline_projection_checks.inc) | 八字段偏移和形状、滚动、附件、模型、折叠与隐藏、147 行重试、错误重复行和错误槽位。另由 [根视图](../../tests/legacy_root_memory_tests.cpp) 与 [历史测试](../../tests/legacy_scene_history_tests.cpp) 检查隔离、释放和拒绝写入 |
| 实际 DLL 与后台 | [定向日志](../../build/modern/timeline-hits-01a26bf5/dispatch-06.log) 中 effect-worker、effect-busy、effect-refresh、timeline-ui、timeline-signed-ui、global-key-move、morph-ui、light-ui 通过。另见 [历史准入](../../build/modern/timeline-hits-01a26bf5/history-protect-09.log) |

原版样本没有滚动、非空附件、模型或非根重力键。两次附加原版启动在独立桌面首次采样前以 `0xC000041D` 退出。全局模式下模型空表和附件空表的一致性不证明活动行正确。跨零拖动、跨屏替换组件、异步框选中间采样和旧坐标写回继续保留。
