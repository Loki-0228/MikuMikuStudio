# 代码与文档优化 Todolist

[开发入口](README.md) · [架构与需求查询](../SKILL.md)

本页汇总一次全仓只读审查发现的代码与中大型文档优化项。极小、安全的文档死链/格式修复已直接提交；**所有代码改动均保留在本清单中，按风险与收益分批推进**，改动后按 [testing.md](testing.md) 执行对应模块的增量构建与定向验证。

---

## 一、极小低风险代码清理（Quick Wins）

以下改动单处仅 1～5 行，无正常路径语义变化：

- [x] **移除重复 `#include`**（编译卫生）
  - `src/render/d3d12_native.cpp:22`（重复 `:1` `"mikumikustudio/d3d12_native.hpp"`）
  - `src/animation/negative_frames.cpp:55`（重复 `:52` `"../plugins/native_signed_key_delete.hpp"`）
  - `src/app/frame_driver.cpp:78`（重复 `:47` `"mikumikustudio/update_coordinator.hpp"`）
  - `src/app/frame_modes.cpp:61`（重复 `:50` `"mikumikustudio/viewport_corner_settings.hpp"`）
  - `src/app/frame_modes.cpp:72`（重复 `:62` `"../plugins/history_runtime.hpp"`）
  - `src/app/oni_skeleton_pump.cpp:80`（重复 `:2` `"mikumikustudio/globals.hpp"`）
  - `src/app/playback_catchup.cpp:118`（重复 `:3` `"mikumikustudio/recording_state.hpp"`）
  - `src/app/pump_edit_keys.cpp:72`（重复 `:2` `"mikumikustudio/key_pool.hpp"`）
  - `src/app/shutdown_cleanup.cpp:490`（重复 `:20` `"mikumikustudio/transparent_sort_cache.hpp"`；已一并修整相邻 `:489` 注释分隔符）
  - `src/io/pmm_load_v1.cpp:135`（重复 `:6` `"mikumikustudio/ui_language.hpp"`）
- [x] **缓存重复构造的 `std::regex`**：`src/render/d3d12_native_aa.inc:137-139`（`ModernShader()` 内改为 `static const std::regex`，避免每次准备 AA 着色器时重新编译正则自动机）。
- [x] **前置空指针检查**：`src/render/accessory.cpp:792-796`（`DisposeAccessory()` 中 `if (accessory == nullptr) return;` 移到 `plugins::ForgetSceneObject` 与 `native_mesh::Forget` 调用之前）。
- [x] **CMake 冗余项清理**：
  - `CMakeLists.txt:1252, 1280, 1301, 1504, 1580`：移除重复的 `enable_testing()`（已在 `:269` 顶层调用）。
  - `CMakeLists.txt:1144`：移除冗余的 `target_compile_options(mikumikustudio_core PRIVATE /Zc:offsetof-)`（已在 `:143` 全局设置）。

---

## 二、高优先级：构建与结构可维护性

- [ ] **CMake 测试目标样板抽象**：`CMakeLists.txt`（2,648 行）与 `cmake/plugin_abi.cmake`（1,849 行）存在大量复制的 `add_executable` / 链接 / `/MANIFEST:NO` / `RUNTIME_OUTPUT_DIRECTORY` 块，建议抽为 `mms_add_test(...)` / `mms_add_host_test(...)` 辅助函数，并统一输出目录（当前混用 `${CMAKE_BINARY_DIR}/tests` 与 `${CMAKE_BINARY_DIR}/tests/$<CONFIG>`）。
- [ ] **翻转 `mmd932` 源列表逻辑**：`CMakeLists.txt:543+` 先无条件加入所有 `full` 源文件，再 `list(REMOVE_ITEM ...)` 移除约 35 个文件。建议改为在 `if(MIKUMIKUSTUDIO_PROFILE STREQUAL "full")` 下追加完整档专属源文件。
- [ ] **渐进消除全局 `/Zc:offsetof-` 与手动剔除模式**：`cmake/plugin_abi.cmake:19-21, 34-36` 需手工 `list(REMOVE_ITEM ... /Zc:offsetof-)`，建议改为仅对需要该选项的目标设置 `PRIVATE` 编译选项。
- [ ] **按职责拆分超大单文件**（仅在触及对应模块时渐进拆分，避免无目的大重构）：
  - `src/window/animation_curve_editor.cpp`（8,598 行）
  - `src/render/d3d12_native.cpp`（7,150 行，外加 11 个同匿名命名空间 `.inc` 片段）
  - `src/plugins/manager.cpp`（6,211 行）
  - `src/animation/negative_frames.cpp`（4,530 行）
  - `src/plugins/evaluation_store.cpp`（4,260 行）
  - 次级热点（3,000～3,900 行）：`src/window/command_control_400.cpp`、`src/window/command_view_menu.cpp`、`src/render/model_renderers.cpp`、`src/io/pmm_load_v2.cpp`、`src/plugins/scene_host.cpp`、`src/window/command_file_menu.cpp`、`src/animation/native_frame_retime.cpp`

---

## 三、中优先级：性能、I/O 与同步热点

- [ ] **合并 `viewport_corner_settings.cpp` 启动期重复读取/解析**：`src/app/viewport_corner_settings.cpp:190-339` 中 8 个辅助函数各自调用 `system_settings::ReadSection("viewport", ...)` 并重复解析同一 JSON 对象；合并为单次 `ReadViewportSection()` 可消除 7 次冗余读取与约 100 行重复代码。
- [ ] **CPU 蒙皮热路径复用暂存缓冲**：`src/model/model_skinning.cpp` 中 `SkinPmx`（`:817, :922`）、`UpdateCachedOutline`（`:964`）与 `SkinModelSample`（`:1031-1051`）每帧分配 `std::vector`；可参考 `src/physics/physics_frame.cpp:1033` 与 `src/model/bone_transform.cpp:1428-1430` 改为 `thread_local` 复用缓冲（需防重入污染）。
- [ ] **DX12 热路径 `std::map` 替换评估**：`src/render/d3d12_native.cpp:331-346, 501, 557, 796, 831, 838, 855`（`textures`、`scriptMipViews`、`frameSamplers`、`scenePipelines` 等）多处使用节点式 `std::map`（含 tuple 键），可评估替换为 `std::unordered_map` 或平坦数组以改善缓存局部性。
- [ ] **D3D9 遮挡查询忙等优化**：`src/render/transparent_peeling.cpp:283` 的 `GetData(..., D3DGETDATA_FLUSH)` 循环使用 `Sleep(0)` 最长空转 10 秒；可考虑 `SwitchToThread` / 渐进退避或减少逐层读回。
- [ ] **插件任务 `Drain()` 减少锁抖动**：`src/plugins/manager.cpp:4855-4915` 在逐任务循环内多次获取/释放 `mutex` 与 `budgetedMutex`；在安全范围内批量更新完成状态可降低与工作线程的锁竞争。
- [ ] **Vulkan 离线提交流水线化**（仅当后续用于实时播放时）：`src/vulkan/compute.cpp:323`、`src/vulkan/offscreen.cpp:464`、`src/vulkan/triangle_sort.cpp:229` 每次提交立即 `vkWaitForFences(..., UINT64_MAX)`；当前离线/测试场景可接受，若推广至实时播放需引入多帧在途栅栏。

---

## 四、低优先级：错误处理、跨平台解耦与文档治理

- [ ] **审计静默吞异常的 `catch (...) {}`**：优先排查 `src/app/viewport_corner_settings.cpp:196, 210, 224, 238, 252, 266, 279, 340`、`src/app/frame_modes.cpp:1531, 1578`、`src/model/model_geometry_cache.cpp:213, 305, 389, 482, 508`，按需改为窄异常捕获或补充诊断日志。
- [ ] **解除 Vulkan 着色器对 DX12 文件的跨目录引用**：`src/vulkan/sort.comp.hlsl:11` 直接 `#include "../render/d3d12_sort.hlsl"`（`src/vulkan/triangle_sort.cpp:14` 依赖其 `Vertex` 布局），后续可将共享结构体抽至平台无关头。
- [ ] **诊断/捕获路径字符串拼接整理**：`src/render/d3d12_native_mesh_capture.inc:77, 193, 319, 382`、`src/render/antialias.cpp:191-193` 等非热路径可在触及该文件时简化。
- [ ] **中大型文档治理**：
  - [ ] **`README.md` 开头三语顺序与精简**：当前 `README.md:3-7` 为 中文 / English / 日本語，与 `docs/SKILL.md` 及正文要求的 English / 中文 / 日本語 不一致（因工作区 `README.md` 含用户未提交的增强摄像机条目，暂缓编辑以免冲突）；且正文约 826 行，后续可将详尽规格下沉至 `docs/guides/` 与 `docs/reference/`，减少三语漂移。
  - [x] **清理活跃文档中 2,262 处指向本地未跟踪 `build/` 的死链**：已在 28 份活跃文档中全部转为纯文本并保留原路径标注「本地证据，未随本文发布」，全仓 89 份活跃文档扫描达 `BROKEN_NON_BUILD_LINKS=0`、`BROKEN_BUILD_LINKS=0`。
  - [ ] **拆分 `docs/development/testing.md` 中的日期快照与隔离桌面专页**：将点对点历史验证结果归并到 `docs/records/`，保持现行指南精炼。
  - [x] **明确 `docs/abi/remaining.md` 中的历史次版本口径**：已在顶部增加说明，明确 `V1_9` / `V1_10` / `mms.scene.evaluate 1.4` 等仅作历史追溯，现行宿主统一使用单一 C ABI `1.0`。
  - [x] **补充 `docs/README.md` 主表直链与移除可变需求计数**：已添加 `testing.md` 与 `linux-build.md` 直接入口，并移除 `docs/abi/README.md` 中硬编码的 `13 个父目标组织 44 项`。
