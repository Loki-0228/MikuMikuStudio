# 负帧骨骼平移曲线的冻结读回

## 普通插件能否识别实际手柄

涉及 ANI-01、EDIT-02、UI-07。两个 PMM 的登记键摘要相同，其中一份在骨骼第 −24 至 −16 帧之间单独改了 X 出柄。使用原生插值字节无法区分这两份工程。面板还需要判断插入第 −20 帧后原手柄能否继续用于求值。修改当前选区来检查每条轨道会干扰正在进行的交互。

[单一 1.0 查询契约](../../sdk/mms/evaluation.md#负帧骨骼数值覆盖)使用现有 `queryData`。插件在 UI 线程创建骨骼动作来源，以 BIND 骨骼 ID 和帧确定同一来源内的扁平键索引。读取结果给出各平移轴的端帧、端值、双精度权重和斜率。`storedAxes` 保留存储状态，`activeAxes` 仅包括与相邻登记区间及两端数值都相符的轴。

- [宿主捕获](../../src/plugins/scene_host.cpp)给原有不可变作者引用加上键索引。旧线性键通常没有作者，禁止将作者数组的下标当作登记键下标。作者索引容量计入保留配额。
- [提供端](../../src/plugins/evaluation_store.cpp)检查请求、客户端和来源类型。两次二分定位所属骨骼与稀疏作者，复用播放采样的 `MatchesInterval`。不读实时模型或选区，不复制整条曲线，不创建额外工作区。读回结果为 208 字节的独立副本。
- [C 契约](../../sdk/mms/include/mms/bone_motion_curve.h)和 [C++17 封装](../../sdk/mms/include/mms/cpp/bone_motion_curve.hpp)使用独立头。800 字节函数表、168 字节登记键、原有可写标志和登记摘要保持不变。保留源针对旧工程继续可读，句柄释放后不能再次查询。
- 独立头只被新查询的使用方引入。全工作区搜索新增头和数据名，只命中 MMS-ABI 的 SDK、提供端和测试。现有 PhysX-MMS、PPF-Bone、DXFX12、MMV、MME-RE 和内置路径追踪使用的头、布局及调用约定均未调整。未发现独立名为 MMV4MMS 或 MME-RE-Native 的同级目录。未重建未受影响的外部项目。

## 定向验收

证据目录为 `build/modern/bone-value-query-01a26bf5/`。普通启动探针使用临时工程和私有非输入桌面。按实际测试区分如下。

| 证据 | 结果 |
| --- | --- |
| `draft-build-01.log` 至 `draft-build-06.log` | Release 增量构建宿主、求值运行时、C 与 C++ 布局、SDK、使用新查询的两套 DLL、窗口和历史测试。保留既有 MSBuild 共享中间目录及布尔比较警告。 |
| `contracts-03.log` | 8/8 通过。负帧、骨骼快照、曲线采样、编辑宿主、登记、求值存储、场景、C++ 引用。存储 4388 项、场景 927 项、引用 989 项。覆盖错误来源、跨客户端、退休、越界、标识长度、缓冲区保护、分配失败条件下的读取以及损坏的提供端响应。 |
| `examples.log` | MSVC 对求值 SDK 文档的三段 C11 示例及一段 C++17 示例执行 `/Zs` 语法检查。 |
| `models-01/summary.json` | [实际 UI 插件](../../tests/ui_signed_value_checks.inc)在 PMX、PMD 完成 X、Y、Z 和旧线性区间修改。读回两柄与编辑器相符，撤销后后台仍读到已提交的精确快照。另有设置、手柄及无输入权限三组。 |
| `ordinary-model-timeline-drag-03.log` | [原生窗口](../../tests/plugins/ordinary_timeline_host_checks.inc)在 PMX 和 PMD 插入第 −20 帧后，X 保留 −24 至 −16 的旧区间，Y 在 −20 至 −16 生效。重开插入前的工程逐字节恢复存储轴，分数时刻求值与控制点计算相符。 |
| `probe-pmx-03`、`probe-pmd-03` 下的 `verification.json` | [免清单原生 DLL](../../tests/plugins/bone_motion_host_probe.cpp)通过正式宿主依次打开速率、数值、速率工程。模型代次变更，骨骼 ID 与登记摘要一致。出柄为 (−21.8125, 6.125)，入柄权重与斜率未改变。每次换工程后在工作线程检查旧来源 16,384 次，四组共 65,536 次均相同。 |
| `probe-read-03`、`probe-positive-03`、`probe-signed-03` 下的 `verification.json` | 免清单 DLL 按单一 1.0 查询，短表和非零次版本保留原缓冲区。跨工程旧源只读、正帧与跨零提交、无效写、单步撤销重做、保存重开、过期拒绝与停用释放通过。 |
| `history-*-01.log`、`pmm-01.log`、`scene-01.log` | 7 组定向历史、真实有符号手势的 PMM 往返与生产场景快照通过。 |

`probe-positive-01` 初次把非负区间写入用例放在 −5 帧，测试失败。改用第 17 帧的工程后通过，跨零用例仍从 −5 帧开始。`ordinary-model-timeline-drag-02.log` 的补充用例漏掉提交前的预览，随后按同一预览结果提交并通过。保留两份初次失败记录。

初测与写入回归之间 Release 宿主发生重新链接。已重跑两种模型，`verification.json` 核对上述五组免清单用例采用同一宿主及 DLL。后台单线程查询含逐字节比较，最终 PMX 无覆盖与 X 生效分别为 59.1、54.2 纳秒，PMD 分别为 42.5、51.4 纳秒。仅代表这组小模型的重复热读，未测大模型或多线程争用。独立 UI 数值预览各 2048 次，PMX、PMD 分别为 140.3、124.7 纳秒。两组测量操作不同。

## 复验与边界

用 [运行器](../../tests/plugins/run_bone_motion_probe.py) 指定 `--install build/modern/Release --probe build/modern/Release/bone_motion_host_probe.dll`。`--fixtures` 指向普通模型时间轴测试生成的 `pmx` 或 `pmd` 目录，配套传入 `--values pmx` 或 `--values pmd`。读取和写入回归改用有符号手势 PMM 目录，分别省略模式、传入 `--write positive` 和 `--write signed`。`--out` 指定各次证据目录。

复用原版 MMD 9.32 已有采样。`comparison-01-pmx.json` 和 `comparison-01-pmd.json` 对照同一 VMD 的六组相机画布控制点，`comparison-01.json` 对照两种模型各八个格及第 4、6、4 列的拖动位置。该对照只覆盖既有原版行为，本轮没有启动新原版实例。负帧独立数值轴是 MMS 扩展，不增加旧声明覆盖。审计文件逐字节相同，2114 项中待核查 1454、部分实现 539、仅布局 119、已验证 2。

非负键及完整独立轨道明确返回不支持。需继续核对正帧九条轴的独立键、四元数求值、原生登记变化后的重整，以及含独立覆盖的同轨区间写入边界。跨屏替换面板和旧坐标的双向转发仍未验收。
