# 同步提交表情登记键与局部权重

2026-12-17 · MMS 的原子命令扩展

## 解决的问题

表情面板可以在同一条命令里修改登记数据和当前显示值。两次独立提交会形成两笔历史。第一笔还会推进场景修订，使第二笔原样本失效。旧插件在同一菜单回调修改两个通道时，以前会整批拒绝。

[SDK](../../sdk/mms/pose.md) 在单一 `mms.pose` 1.0 服务内扩展 `applyPoseBatch`。模型行增加 `morphKeys`，请求头的 `morphKeyCount` 为所有模型的表情键行数合计。头为 64 字节，模型行为 88 字节。旧 56 字节请求在复制模型数组前返回参数错误。[C](../../tests/ui_catalog_c_layout.c) 与 [C++](../../sdk/mms/include/mms/pose.h) 均校验尺寸及偏移。需要重新编译调用者。

普通插件在自己的 UI 命令中按实际通道申请权限。提交前把 `readLocalMorphs` 与 `readMorphKeys` 返回的模型、池、工程、修订和帧逐项对齐。骨骼行与标记行仍使用原有姿态和物理样本。仅有表情键时可继续使用 `applyMorphKeys`。

| 修改内容 | 额外授权 | 单次提交时的所有者 |
| --- | --- | --- |
| 登记权重、选择、链接和槽 | `pose.keys.edit` | 表情键历史 |
| 局部权重、当前姿态和已有的当前帧骨骼键 | `pose.batch.edit` | 局部权重及骨骼历史 |
| 骨骼编辑字节 | `pose.flags.edit` | 同一骨骼行的编辑标记 |

[命令入口](../../src/plugins/manager_local_pose.inc)验证每个模型的授权、嵌套身份、合计、保留位和 64 MiB 输入预算。复制所有行前先预留存储。多个模型引用相同来源数组时，预算仍按每个模型计算。普通插件不能借用宿主来源。旧菜单通过[冻结的隔离视图](../../src/plugins/legacy_pose_projection.hpp)构造同样的模型行，经 Facade 限定本次调用的凭证进入同一提供端。

[批次提供端](../../src/plugins/pose_batch_host.inc)复用独立登记键的整链校验。在[每条受影响轨道](../../src/plugins/morph_key_payload.inc)上记录是否有权重行。[重采样](../../src/plugins/native_morph_keys.cpp)仍更新游标，遇到显式权重时由局部历史独占该值。权重与原求值相同、目标保持原值时也适用。其他轨道继续保护未登记修改。取消未提交的草稿仍由插件完成。该命令没有跨调用拖动预览。

## 可复核的结果

- [输入目标](../../build/modern/morph-pose-01a26bf5/build-inputs.log)和[集成目标](../../build/modern/morph-pose-01a26bf5/build-mixed.log)共 21 个增量目标，覆盖编译依赖记录中 [18 个直接使用者](../../build/modern/morph-pose-01a26bf5/pose-tlogs-final.txt)。工作区的外部插件源码和现有编译依赖未检出本头的其他使用者。
- [13 项契约](../../build/modern/morph-pose-01a26bf5/ctest-verified.log)包含真实 Manager、来源、截短头、嵌套拷贝、共享输入超预算、提交前五种失效和禁止分配的发布测试。已准备的事务遇到授权撤回、令牌替换、换帧、局部值或登记值变化均不发布。另测[移动 888 项](../../build/modern/morph-pose-01a26bf5/morph-key-move.log)和[删除与范围编辑 1096 项](../../build/modern/morph-pose-01a26bf5/morph-key-delete.log)。
- [十组普通 DLL 进程](../../build/modern/morph-pose-01a26bf5/ui-mixed/summary.json)覆盖四组受限权限、两模型、同轨和异轨、多通道撤销重做和保存重开。测试在非输入桌面运行。[独立文件解析](../../build/modern/morph-pose-01a26bf5/comparison-mixed.json)比较 `registered-morph.pmm` 与 `mixed-morph.pmm`。表情 1 根槽由 0 改为 -0.625，当前值由 -0.375 改为 1.25。其余已解析通道一致。另以错误根键、错误权重和无关骨骼变动验证比较器能发现差异。
- [25 组旧插件分发](../../build/legacy-scene-dispatch-gciz7hj5/summary.json)中的[普通回调](../../build/legacy-scene-dispatch-gciz7hj5/ordinary-pose/result.log)保留独立表情键的 6 种命令及 11 种拒绝或未处理场景。[测试插件](../../tests/plugins/legacy_scene_dispatch_fixture.cpp)把同轨两值先同步为 0.625，再分开设置为 -0.25 和 1.25，随后修改另一轨尾键，最后同步修改骨骼、当前帧骨骼键和编辑字节。四步各一条历史。另五种错误或未处理请求保留重做。卸载后完整回放。
- [原版只读对照](../../build/modern/morph-pose-01a26bf5/classic-8-16.json)使用存档的 MMD 9.32 样本，在当前 MMS 重放五个工程。127 次前后链与登记权重相同，21 个字段有 70 次全部一致。仍有 24 次选择差异，其中 4 次还涉及预览帧。与前一轮 MMS 相比 127 次均一致。[原版成员操作](../../build/modern/morph-pose-01a26bf5/member-comparison.json)为 13/13，既有姿态操作为 33/33。另核对 38 组共 342 行表情键。
- [复核脚本](../../build/modern/morph-pose-01a26bf5/verify.py)校验二进制摘要、命令、文件、对照与清单。[文件比较器](../../tests/plugins/compare_bone_edits.py)的 `--mixed-morph` 选项仅报告 MMS 两份保存文件之间的预期变动。

## 未验收边界

未向原版 MMD 提交相同的混合写入。显式局部值优先和共同历史属于 MMS 扩展。任意骨骼键池结构编辑仍须单独提交。旧坐标的选区和预览差异、表情定义、游标读回、键池扩容或换模后的隔离视图存续继续追踪。
