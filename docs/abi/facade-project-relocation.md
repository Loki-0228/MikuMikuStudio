# 原版 MMD 插件在工程目录搬迁后的模型恢复

2026-12-14，Windows x64 Release。按 [MME-01](remaining.md) 和[项目路径恢复约定](project.md)测试。原包来源、摘要和 `refs/mmd_plugin.h` 的文件接口范围沿用[模型输入实测](facade-model-streams.md)。此处验证移动工程目录，宿主和插件的安装目录保持不变。

## 断点与修复

原来的 V2 模型加载器先尝试在旧绝对路径打开逻辑流。某些插件在原资源不存在时也能返回通用的 PMD 模板，成功打开模板会遮蔽用户刚确认的新目录。v0.25 单独加载、v0.21 与 MME 共存两种配置均复现。两者都能通过真实选择器定位第一项，随后第二个逻辑模型的路径检查失败。

[定位器](../../src/model/path_resolve.cpp)现在先接受可用的原始实体文件，再检查本工程已成功确认的文件或根映射。歧义、过长和不确定结果保持拒绝。只有没有对应映射时，才能继续对唯一、规范化且容量合法的原始缺失路径探测模型流。候选仍交给原来的实际加载器，配件和 V1 的定位策略不变。没有改写 PMM 编码、增加私有记录、拼接特定格式后缀或修改公开 ABI。

## 原包与证据

[隔离驱动](../../tests/plugins/run_original_legacy_plugins.py)为每一组单独复制原包的 PMD 模板作为实体模型，另将同一原始样本以两个不同文件名放到测试目录。使用主窗口的一次多文件拖放加载两个样本，测试分别检查模型槽、两套形变存储、逻辑路径和模型次序。两个模型的姿态错开，避免相同画面在同一深度叠加。早期重叠对照中，v0.25 的启用画面有两个像素不一致，其余四对画面一致。最终用例保留逐字节相等的条件。

第一次进程保存 PMM 后退出。驱动在自己的测试安装下移动整个资源目录，确认旧目录不存在。第二次进程用真实 PMM 选择器定位一个实体模型，随后不再选择文件，检查另两个逻辑模型均引用新目录。按相同的第 0 到 20 帧序列驱动形变和绘制。另存使用新的文件名，分别核对新旧 PMM 及存在时的 EMM。最后通过编辑器命令删除其中一个逻辑模型，检查另一对象仍存在并绘制。

| 原始插件 | 单独运行 | 与 MMEffect 0.37 共存 |
| --- | --- | --- |
| v0.21，Win32 文件入口 | 通过，5 对画面一致 | 通过，5 对画面一致 |
| v0.25，SDK 文件入口 | 通过，5 对画面一致 | 通过，5 对画面一致 |

- 4 组共 8 个进程。启用、重置后、停用、重启和单独删除后的 20 对 RGB 画面逐字节一致。启用、设备重置、重启各自与停用相差 2,057 个像素。删除一个模型后与重启画面相差 1,061 个像素，与停用画面相差 1,026 个像素。
- 两组共存测试在另存的 EMM 中验证了三个对象的顺序和新绝对路径。源 PMM、源 EMM、模板与样本的摘要不变。[Effect] 段在这四组中使用默认的 `none`。非默认材质另测如下。测试中两个逻辑模型使用同一份粒子数据，未验证两种不同模拟状态的保存。
- 2 项路径与文件回调 CTest 通过。冻结工程目录专项、V1/V2 分根恢复的直接与缓冲读取均通过。未运行全量回归。

## 两个同名 FX 的实际绑定

在原始手动保存的项目副本中，只修改 [Effect] 段。给第二和第三个模型的第二材质分别写入旧工程下的绝对路径 `effects/A/bound.fx` 和 `effects/B/bound.fx`，生成左右分离的绿、红标记。首个材质继续使用原设置。每个版本启动四个独立进程，依次完成手动保存、搬迁前参照、旧目录缺失时定位实体模型并另存、无定位重开另存文件。每个进程都使用独立的非输入桌面。

v0.21 和 v0.25 均与原始 MMEffect 0.37 共存。比较后三个进程的启用、设备重置、停用粒子插件、重启及删除第二个逻辑模型后五幅 RGB 画面，逐字节相同。前四种状态的两个标记各有 4,595 个像素。删除后绿标记保持，红标记为零。另存 EMM 中三个 [Object] 条目和两个 [Effect] 材质路径逐项指向新工程。初始保存、赋值副本及 FX 文件均未被重写。

粒子验证独立于标记。以重启和停用相差的 2,059 个像素为范围，删除后 1,006 个与重启时相同，1,041 个恢复到停用时的值。早期对照把 FX 指派给整个模型，两个版本在搬迁前均能绘制标记，但停用粒子插件前后差异为零。只覆盖首个材质时 v0.25 也出现这种现象。后续用原始宿主对照查明了这一问题，见下节。

## 原版 9.32 对照与嵌套绘制

原版 [v0.21 源码](https://github.com/oigami/EffekseerForMMD/blob/v0.21/EffekseerForMMD/effekseer_dll.cpp#L487-L544)在材质绘制前回调中提交自己的渲染命令。宿主外层的回调去重能防止重复调用插件，但进入 MMHack 时仍会经过宿主当前材质的效果路由。这样整模型或首材质的 FX 会覆盖回调自身的绘制。

对照使用 `refs/MikuMikuDance_v932x64` 的 EXE 和数据副本，EXE 摘要为 `07516fd3bf1e6b1339836b6773a156f61bdd6f848eeb621fdda012375df313a1`。v0.21 使用原压缩包中的代理、加载器和 MME。v0.25 使用工作区原件、相同的 MME 和[公开发行包](https://github.com/BeamManP/MMD-AINakawari/releases/tag/v0.6.0)内的 MMDPlugin 0.41、d3d9 与 d3dx9_43 三个文件。未加载该发行包的其他插件。原版在非输入桌面上无法创建设备，改用图形桌面上的隐藏进程。通过 `refs/mmd_plugin.h` 编译的 ABI 2 观察插件在 Present 之前读取后台缓冲，未改原版 EXE 或插件。

每个版本分别测默认、整模型、首个材质和第二个材质。只在测试副本中同步根关键帧与当前播放值，定位第 0 至 20 帧，读取相同视角。控制组使用实体 PMD 模板且不加载粒子插件。8 组的 RGB 差分均为 329 个像素，带符号差分摘要一致。另对照自动播放和循环值，v0.21 的四组均相差 1,234 个像素，v0.25 的四组均无变化。因此自动播放键不能作为两版通用的停用对照。实体模板对照还改变了对象路径，只用于比较不同 FX 是否改变差分。原版与 MMS 测试的视口和模型位置不同，不比较两宿主的绝对像素数。

[宿主](../../src/plugins/legacy_mmd_plugin.cpp)通过私有导出 `MMSLegacyMmdDeviceCallbackActiveV1` 报告当前线程是否在该设备的回调内。[内置桥](../../src/legacy_mmhack/com_wrappers.cpp)最初将回调内的 DrawPrimitive 和 DrawIndexedPrimitive 直接交给底层设备。该方式通过了下表的多模型测试，但单模型对照暴露了绘制顺序问题，已按[后续修正](#首个绘制来自设备回调)更新。未扩充公开 MMS ABI，不依赖插件标识、文件名或材质编号。

| MMS 上的分配范围 | 两个版本各自的启用与停用差异 | 删除后的粒子像素保留 / 消失 |
| --- | ---: | ---: |
| 整个模型 | 2,067 | 1,006 / 1,061 |
| 首材质 | 2,067 | 1,006 / 1,043 |
| 第二材质 | 2,059 | 1,006 / 1,041 |

修复前复跑 v0.21 整个模型和 v0.25 首材质，二者差异均为 0。修复后 6 组共 24 个 MMS 进程通过，逐组核对五种状态在搬迁前、搬迁后和另存重开时的 RGB 摘要、EMM 中两个效果的完整路径以及单独删除后的标记。设备分发的两个模式、三个安装位置和三个宿主名称组合共 18 项通过。[本地原版差分](../../build/modern/facade-original-draw-01a26bf5/evidence/stock.json)和[专项汇总](../../build/modern/facade-original-draw-01a26bf5/review.json)保存本轮证据。

## 首个绘制来自设备回调

在没有实体锚点的单模型工程中，插件可能提交场景内的首个绘制。此前直接绕过 MME 时，两个版本均能保存 PMM，但启用、设备重置和停用三张图像一致。用上轮宿主及缩短后的安装路径均可复现。再向前复查引入直通绘制之前的构建，v0.21 单模型差分为 1,010 像素。测试脚本已将保存阶段和重开阶段的失败断言分别写入摘要，避免把保存后的绘制错误误报为文件写入失败。

[场景分派](../../src/legacy_mmhack/scene_router.cpp)在 MME 场景有效时仍把插件自己的绘制交给 MME。进入前保存并清空[材质上下文](../../src/legacy_mmhack/state.hpp)，包含模型、子材质、绘制类型、纹理与混合状态。离开时恢复外层值，并返回本次回调的 HRESULT。尚未初始化、场景已结束、效果关闭或相应回调缺失时使用底层设备。设备和场景的状态独立于材质上下文。[路由专项](../../src/legacy_mmhack/tests/scene_router_tests.cpp)检查首个绘制、错误返回、外层字段恢复和后续正常分派。

固定相同 D3D9Ex 专项程序，仅替换桥 DLL。两版原包在相对路径单模型测试中的差分均从 0 恢复至 1,010 像素，重置、重启及重开均通过。前表 6 组材质分配的结果全部保持不变。共计 8 组、28 个独立进程，38 项图像摘要对照通过。[本地复测汇总](../../build/modern/fixed-budget-01a26bf5/evidence/summary.json)中的 mms-fb5、mms-fb21 和 mms-fb25 使用相同的专项程序。另以 18 个组合核对设备回调的两种模式、三个安装位置及三个宿主名。没有新增公开 ABI，也没有针对插件名称、模型数量或材质顺序分流。

## 复测

先在 `MMS-ABI` 目录使用[模型输入实测](facade-model-streams.md#复测)定义的 `$probe` 参数。

```powershell
python.exe @probe eff-move eff-move-mme ef25-move ef25-move-mme eff-move-fx-mme ef25-move-fx-mme
python.exe @probe eff-move-whole-mme ef25-move-whole-mme eff-move-first-mme ef25-move-first-mme
& ./build/modern/tests/Release/pmm_input_host_tests.exe --relative-anchor-only
& ./build/modern/tests/Release/pmm_input_host_tests.exe --split-root-relocation
```

[非默认材质与快照专项记录](../../build/modern/facade-present-01a26bf5/review.json)包含前后文件摘要、各进程结果与限制。没有确认配对时，不能只凭旧路径能打开模板推断新目录。

本地记录包括[旧顺序复现](../../build/modern/facade-relocate-01a26bf5/evidence/trial/report.json)、[重叠对照](../../build/modern/facade-relocate-01a26bf5/evidence/fixed/report.json)、[v0.21 结果](../../build/modern/facade-relocate-01a26bf5/evidence/offset21/report.json)、[v0.25 结果](../../build/modern/facade-relocate-01a26bf5/evidence/offset25/report.json)和[专项汇总](../../build/modern/facade-relocate-01a26bf5/review.json)。
