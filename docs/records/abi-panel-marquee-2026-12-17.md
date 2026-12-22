# 自有面板按业务轨道框选

2026 年 12 月 17 日，Windows x64 Release。涉及 UI-04、UI-07、EDIT-02 和 ABI-05。

## 缺口和使用条件

普通插件已能在自己的面板中[移动选区](abi-panel-timeline-2026-12-17.md)。当面板自行分组或显示主网格之外的帧时，原有 `readTimelineRange` 和 `beginMarquee` 仍要求原生可见网格及其绑定。完整选区读回缺少未选键，`readModelTracks` 取键受原生列区间限制，命令式改选也没有指针草稿的取消及松手验证。普通 DLL 已在工作区子窗口实测未绑定网格时旧入口返回 `MMS_E_NOT_READY`。

[选区 1.0 契约](../../sdk/mms/include/mms/selection.h)共用原有选区头、轨道身份、矩形和草稿。新增的 16 字节 `MmsTimelinePanelTrackV1` 以 `kind, ownerSlot, index, row` 关联逻辑轨与插件行。x64 函数表由 128 字节改为 152 字节。以下入口直接加入同一张表，旧尺寸查询被拒绝。

| 入口 | x64 偏移 | 操作 |
| --- | --- | --- |
| `readPanelRange` | 128 | 按活动对象、面板行映射和有符号帧区间查询未选与已选键，按逻辑身份去重 |
| `beginPanelMarquee` | 136 | 本插件工作区面板的直接按下回调请求捕获后，冻结业务映射、可见键和锚点 |
| `updatePanelMarquee` | 144 | 本插件直接移动或松手回调提交当前单元，立即可用 `readMarquee` 读取候选集合 |

[调用示例](../../sdk/mms/timeline-marquee.md#自有面板的框选)包含重复成员、汇总行和空行。读取需要选区读或编辑权限，框选需要编辑和输入权限。无需移动或命令权限。插件用同一局部几何绘制和命中，内部行序或缩放变化要取消当前手势。宿主验证区域所有者、组件实例、工程、几何、捕获、活动轨道及选区来源。旧消息无法直接取得这些凭据。

## 实现和失败路径

- [面板索引](../../src/plugins/timeline_panel_index.inc)按轨道存储一次帧号，另存稀疏行与轨道的关系。重复引用不重复存储键，行号可达 `UINT32_MAX`。行区间不变时复用已去重的轨道列表。左右反向和上下反向都按闭区间查询。
- [选区提供端](../../src/plugins/timeline_selection_host.inc)在按下时按实际所有者与数量验证索引。松手时重扫映射内所有键，包括当前框外的未选键。复合显示记录按同一逻辑键处理。身份、成员或选区变化使草稿失效。
- [输入路由](../../src/plugins/ui_input.cpp)要求松手时有一次新的有效采样。回调成功退出、释放捕获并重新验证后，[选区命令](../../src/plugins/ui_selection_commands.hpp)才会发布。取消、撤权、失效或回调失败均不得留下选择修改。空框替换清除选区，空框增减保持原状。稳定选择才通知，不产生撤销记录。
- [提供端测试](../../tests/native_panel_marquee_checks.inc)覆盖稀疏行、隐藏附件、混合组、模型索引、重复引用、未选键变动、正负帧和负帧显示键的部分标记。复查同一范围不分配新存储。[工作区夹具](../../tests/plugins/panel_marquee_surface_checks.inc)覆盖 14 个分支。4 次准备，2 次发布，其中 1 次撤权还原，只有 1 次接受和刷新。

## 原版对照

本轮使用原版 MMD 9.32、MMDLua 与只读观察插件的[首次采样](../../build/modern/marquee-01a26bf5/stock-batch/result.json)和[重复采样](../../build/modern/marquee-01a26bf5/repeat-batch/result.json)，没有重新启动原版。两份记录均有 46 步，步骤 3、8、24、30 的标记不一致，未作为判断依据。对照相同 VMD、播放头 2 和面板实际重放的 15 个稳定步骤。原版拖动时临时改写标记，MMS 用草稿绘制预览，提交前保持选区不变。这里比较候选键和松手结果，未验证旧坐标逐像素等价。

| 步骤 | 普通 DLL 的操作 | 核对结果 |
| --- | --- | --- |
| 4、5、6、7 | 折叠相机、灯光、阴影、重力，第二行留空，第三行再次显示相机 | 四个根键、空集、四个根键、提交四个根键。两处可见标记共用相机键 |
| 9、13、15、17、18、19、20 | 从第 3 帧空白处开始，变更末行和末帧 | 候选数依次为 3、2、1、0、3、4，释放后四个键的身份一致 |
| 21、22、23、44 | 从第 7 帧反向框选相机 | 空集、第 6 帧、第 4 和 6 帧，松手保留两键 |

[测试 DLL](../../tests/plugins/ui_panel_marquee_probe.inc)走正式 ABI。[测试宿主](../../tests/ui_panel_marquee_checks.inc)在隔离桌面的真实 Win32 窗口合成消息，用 `WM_PRINTCLIENT` 核查预览像素及消失位置。主时间轴已滚至第 1000 帧。PMX 和 PMD 另测有符号骨骼轨，最后一次预览止于 11，松手扩到 12，选择 −6、0 和 12，随后反向移除 0 和 12。每次检查选择通知、历史、场景修订和播放头。

[对照脚本](../../tests/plugins/compare_panel_marquee.py)将原版槽和轨道译为业务键，校验两个进程的输入、稳定步骤、预览掩码和终态。分别改动本地日志副本中的像素、键集合或步骤，均被拒绝。可从仓库根目录复核本机的[逐步结果](../../build/modern/panel-marquee-01a26bf5/marquee-comparison.json)。

```powershell
python -B tests/plugins/compare_panel_marquee.py --stock build/modern/marquee-01a26bf5/stock-batch --repeat build/modern/marquee-01a26bf5/repeat-batch --mms build/modern/panel-marquee-01a26bf5/ui-verified/summary.json --output build/modern/panel-marquee-01a26bf5/marquee-comparison.json
```

## 验证与剩余范围

- [受影响模块](../../build/modern/panel-marquee-01a26bf5/build-affected.log)和[探针](../../build/modern/panel-marquee-01a26bf5/build-integration.log)增量编译通过。宿主、MMDFacade、UI 目录及骨骼动作探针与 C/C++ 契约已同步。其余工作区插件源码未找到这张表的直接使用。仍有共享中间目录等构建警告。
- [五组定向检查](../../build/modern/panel-marquee-01a26bf5/private-verified.log)包括面板 1400、目录 25686、选区 178、输入 1559 和布局输入 859 项。[11 项契约](../../build/modern/panel-marquee-01a26bf5/ctest-verified.log)和[12 个 DLL 进程](../../build/modern/panel-marquee-01a26bf5/ui-verified/summary.json)全部通过。骨骼探针首次复制宿主时遇到文件占用，链接后用 [PMX](../../build/modern/panel-marquee-01a26bf5/bone-verified-pmx.log) 和 [PMD](../../build/modern/panel-marquee-01a26bf5/bone-verified-pmd.log) 重跑并校验二进制摘要。[既有数据对照](../../build/modern/panel-marquee-01a26bf5/comparison-verified.json)匹配 33 个观测点。
- 复核时共享构建目录的宿主又于 10:01:55 更新。保留前一轮的独立副本，用新产物再次运行 [PMX](../../build/modern/panel-marquee-01a26bf5/bone-relinked-pmx.log) 和 [PMD](../../build/modern/panel-marquee-01a26bf5/bone-relinked-pmd.log)，核对两批进程各自的宿主与插件摘要。两轮均通过。
- [实测](../../build/modern/panel-marquee-01a26bf5/ui-verified/mms-ui-catalog-host-panel/host.log)交替发送 128 次移动，平均 4.67 微秒。包含同步消息分派、终点更新和候选键读取。按下建索引、松手复核与后续异步绘制不在计时范围。样本使用小型全局轨道，不能推算高密度模型的帧率。
- [复核结果](../../build/modern/panel-marquee-01a26bf5/verify.log)确认审计输出与仓库覆盖清单一致。新增操作按 MMS 扩展记录。原版 `marquee_rect` 语义、边缘不稳定位置、完整组件替换、跨屏输入与旧坐标写回仍待验证。
