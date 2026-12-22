# 键池扩容和旧插件视图生命周期

2026-12-17，MMS Release x64。参考 `mmd_plugin.h` 第 1420、1430 行。原版表情池的注释说明了指针稳定性，实际扩容与模型更换的原版行为仍需专门采样。下面的扩容规则描述 MMS 的兼容视图。

## 问题与处理

[旧版分发回归](../../build/modern/key-pool-lifetime-01a26bf5/dispatch-before.log)先在同一个模型上扩容，再通过公开的旧 getter 重读，拿不到新增槽。[分离副本测试](../../build/modern/key-pool-lifetime-01a26bf5/ctest-before.log)复现了相同的容量异常。刷新曾按来源地址、分配类型与序号查找旧块，模型地址不变时会误用小块。容量缩小时，旧的尾部仍留在可见范围。

[视图实现](../../src/plugins/legacy_scene_memory.cpp)将每个模型连续分配的区间绑定到已核验的工程代次、模型槽和完整对象身份。骨骼和表情分别核验 `mms.pose` 的键池代次。单池换代只退役该池的私有块。同地址换模型时，模型和该模型的嵌套分配都重新建立。后台分离副本保留身份，写回凭证仍留在所有者线程。

同一身份下，骨骼和表情池分别至少预留 600000 和 20000 槽的虚拟地址空间，或采用更大的实际容量。预留计入 16 GiB 总上限。提交页和对外范围按实际容量计算，1 GiB 提交预算包含基线。预留内增长不移动地址，空槽清零。缩容、超出预留增长或换代时重新分配。旧插件应在新回调中重新取指针，不得在换代后继续解引用旧指针。所有指针重定位和预算检查先完成，再准备内存页。若后续页提交失败，回收复用块的新页并保留原有数据。

## 定向验收

- [内存、历史、几何与布局五项](../../build/modern/key-pool-lifetime-01a26bf5/ctest-checked.log)包含[后台副本](../../tests/legacy_scene_memory_tests.cpp)的容量 2、512、3 跨页变化、超预算时保留旧视图、尾槽编辑与丢弃、旧凭证失效、同地址重绑和两个池独立更换。验证了预算拒绝，未人为制造操作系统提交页失败。
- [根结构和实际引用绑定两项](../../build/modern/key-pool-lifetime-01a26bf5/ctest-binding.log)通过。[隔离桌面](../../build/modern/key-pool-lifetime-01a26bf5/wheel-mesh.log)无法创建 D3D9 设备，使用测试自身的隐藏窗口复测，[附件网格](../../build/modern/key-pool-lifetime-01a26bf5/ctest-mesh.log)通过 2796 项检查。
- [免清单分发](../../build/legacy-scene-dispatch-ko17924q/summary.json)在 25 个非输入桌面通过。[普通菜单](../../build/legacy-scene-dispatch-ko17924q/ordinary-pose/result.log)扩容前的骨骼池有 4 槽，表情池有 5 槽。两者扩容后重新取值，比较前后私有地址，再分别写入第 16 槽。读回检查旧键、链接、占用、权重与新值。无效和空操作不清掉重做，卸载后历史可重放。
- [原版对照脚本](../../build/modern/key-pool-lifetime-01a26bf5/compare_archived.py)核验原版 9.32 留存样本、输入、参考头、原版 MMDLua 及观察插件的摘要。新构建重放五个工程，[127 个采样点](../../build/modern/key-pool-lifetime-01a26bf5/classic-8-17.json)与上次 MMS 的 21 个字段逐点一致，和原版的表情槽链接及权重全部一致。与原版完全一致 70 点，选择差异 24 点，移动预览差异 4 点。该组数据没有触发原版扩容。
- [运行库、宿主及定向测试](../../build/modern/key-pool-lifetime-01a26bf5/build-pool01.log)、[绑定与网格](../../build/modern/key-pool-lifetime-01a26bf5/build-binding.log)、[跨扩容地址回归](../../build/modern/key-pool-lifetime-01a26bf5/build-stable.log)为增量构建。已有 MSB8028 和历史测试中 C4805 警告仍在。[滚轮回归](abi-slider-pairs-2026-12-16.md)单独记录。

## 剩余项

两项指针声明和两类键结构均保留部分实现。继续实测原版写入、换模、跨扩容与播放期的游标和活动字节。兼容侧当前直接复制四组游标或活动数组，公开读取仍缺独立存在性和两种键池代次。还需单独核对超出已公布容量的插入、混合组的选择与移动预览。
