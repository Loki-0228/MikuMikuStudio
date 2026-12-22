# 模型列表选择、滚动与数值回显

2026-12-16，MMS Release x64。原版声明的覆盖状态保持不变。本轮验证普通插件能否用公开服务重建模型列表选择。主窗口滑块和底栏滚轮见[独立记录](abi-slider-pairs-2026-12-16.md)。

## 原版对照

复用[上轮原版 MMD 9.32 隔离采样](../../build/modern/timeline-labels-01a26bf5/stock-distinct18/result.json)，按步骤读取观察插件记录。MMS 在独立窗口载入与原采样逐字节相同的 PMX，SHA-256 为 `00d47f9d280017d0c686e5a3a6623210b488ad097358f307cef483ee64e66235`。两端没有共用进程或模型对象。

[普通 DLL](../../tests/plugins/ui_member_probe.inc)读取完整轨道，在自己的直接命令中提交成员集合。[宿主检查](../../tests/ui_member_selection_checks.inc)分别核对原生记录和公开回读。取两条表情引用各自的选择标记，按源序排列。原版前 3 步为打开、重复及布局准备，另 7 步参与选择对照。

| 操作 | 原版 | MMS 普通命令 |
| --- | --- | --- |
| 第一条表情 | 1, 0 | 1, 0 |
| 第二条表情 | 0, 1 | 0, 1 |
| 骨骼 | 0, 0 | 0, 0 |
| 回到第一条表情 | 1, 0 | 1, 0 |
| 同一骨骼的另一处引用 | 0, 0 | 0, 0 |
| 表情组全部引用 | 1, 1 | 1, 1 |
| 重复选择表情组 | 1, 1 | 1, 1 |

[原始对照](../../build/modern/timeline-labels-01a26bf5/marks-18-28.json)中，直接点击 MMS 原生组头的末两步都是 0, 0。[本轮对照](../../build/modern/member-selection-01a26bf5/comparison.json)中，普通 DLL 枚举明确的表情引用并提交，7 步一致。[比较脚本](../../build/modern/member-selection-01a26bf5/compare_members.py)的参数为 `ui-final02`。这项证据仅覆盖上述选择结果，未验证原生组头点击相同、原工程全部状态、旧插件写入、跨屏命中或视觉一致性。

## 公开契约与副作用

- [mms.selection 1.0](../../sdk/mms/selection.md) 在本轮的 x64 表为 104 字节。[后续按模型读取](abi-model-marks-2026-12-16.md)已将当前表更新为 112 字节。`readModelMembers` 和 `applyModelMembers` 独立于关键帧选区和当前表情面板。骨骼按模型内索引，表情按目标和完整轨道表序号，可选同一表情的全部引用。显示轨单独标识。组名、屏幕行号及可见位置都不充当身份。
- [授权和命令](../../src/plugins/ui_selection_commands.hpp)复核插件自己的读写权限。成员和关键帧的直接写入还需 `ui.command`。成员选择、关键帧选择、曲线参数共用暂存位置，回调失败或撤销授权时丢弃。无须模拟指针。切换工程、模型、行修订或已有选择后拒绝过期提交。
- [提供端](../../src/plugins/model_selection_host.inc)在 UI 线程验证对象身份和代次，逐项验证源表及实际标记。保留未修改的非布尔标记，失败恢复，成功后清理名称列范围锚点。列表操作不写键、不更改播放头、不入历史。[独立事件 19](../../sdk/mms/selection-events.md)按订阅投递。只改骨骼或显示轨也使后台快照失效，不增加行几何修订，未变的名称和成员表继续复用。
- [滚动后扩选](../../src/window/ui_panel_sweep.cpp)保留同一模型、同一条引用。已折叠入组头、滚出表格或换模型时放弃失效的起点。[横向扩选](../../src/window/ui_editor_click.cpp)以起点处首帧还原绝对帧，再投影到当下列。
- [初次清空](../../build/modern/member-selection-01a26bf5/ui-member01/mms-ui-catalog-host-pmx/host.log)回填控件曾触发同步通知，产生 `eval=1`。现在局部隔离程序化刷新。另一次[首帧实验](../../build/modern/member-selection-01a26bf5/ui-reference03/mms-ui-catalog-host-reference/host.log)中骨骼基尚为空，均匀缩放 1.75 显示 1.00。[数值读取](../../src/window/ui_palette.cpp)现在直接给出均匀因子，非均匀缩放沿父链计算当前骨骼所需的线性部分。读取不安装整模变换缓存。实测三框立即显示 1.75，未置求值标记。

## 验证记录

| 范围 | 结果 |
| --- | --- |
| [定向增量构建](../../build/modern/member-selection-01a26bf5/build-host03.log)及[最终宿主](../../build/modern/member-selection-01a26bf5/build-host05.log) | 重编直接消费该表的 UI 目录与骨骼运动探针、宿主及相关测试。当前工作区其他插件未发现该表的直接依赖 |
| [定向 CTest](../../build/modern/member-selection-01a26bf5/contracts05.log) | 5/5。PMX 877 项、UI 目录 37 例 25549 项、C 布局、事件 187 项和骨骼缩放。缩放夹具原先缺少有效显示区域，读回空白。现用独立设置、有效隐藏窗口和真实 UI 比例，100%、150%、200% 各六次 GPU 回读。另核对两层非均匀父缩放在应用前后的读数 |
| [普通插件](../../build/modern/member-selection-01a26bf5/ui-final02/summary.json) | PMX、PMD、混合组、原版对照模型、四种权限组合均通过。覆盖隐藏骨、引用去重、短缓冲、失败回滚、重入、通知、退订和卸载。57 轨和 2 项选择的 1024 次稳定读取，本轮均值 0.467 微秒。单次运行不能代表大型工程的延迟分布 |
| [后台和兼容视图](../../build/legacy-scene-dispatch-3dc7b8xx/summary.json) | 四个隔离用例通过，覆盖行与成员变化、选择、刷新和重复发布去重 |
| 骨骼运动插件 | [PMX](../../build/modern/member-selection-01a26bf5/recheck-bone-pmx/bone-motion-8mpv5foc/verification.json) 与 [PMD](../../build/modern/member-selection-01a26bf5/recheck-bone-pmd/bone-motion-gv3ms02n/verification.json) 曲线编辑、选区和保存重开通过 |

## 剩余边界

[旧视图构造](../../src/plugins/legacy_scene_memory.cpp)仍从原生记录复制当前骨、逐骨标记及显示轨标记。新服务返回逻辑集合，尚不能证明精确原始字节、非活动模型和活动骨身份在同一快照下可重建。下一步先复核已有服务组合，再迁移这些直接读取。旧界面坐标映射、原生组头行为差异及受控写回均保持待验收。
