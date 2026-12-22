# 原版插件兼容证据索引

从[现行安装和布局规则](../MMDFACADE.md)、[验收范围](../abi/facade-original-plugins.md)或[架构与需求查询](../SKILL.md)进入。需要解释某项结果时，再选下面的一组证据。标题和正文中的“通过”只适用于该记录的版本、布局、插件与操作。原始文件名保留用于追溯。

## 先选证据类型

| 要回答的问题 | 首选证据 |
| --- | --- |
| 9.26 或 9.32 能否运行某个插件 | [版本与实测](#版本与实测)，并对照当前[插件覆盖表](../abi/mmd-plugin-coverage.json)和[文件回调](../abi/facade-file-dispatch.md)。 |
| 某个字段是否有可靠布局 | [声明和结构](#声明和结构)。结构尺寸、偏移与函数声明不能独立证明运行时读写。 |
| 插件看到的值是否来自正确对象 | [隔离读取](#隔离读取)，另查[身份校验](../abi/facade-object-identity-guard.md)。 |
| 插件是否能改动场景，是否能撤销 | [写回与历史](#写回与历史)，另查[受控附件写入](../abi/facade-parent-write.md)。 |
| 布局变化后鼠标为何错位 | [坐标与输入](#坐标与输入)，另查[空闲消息分发](../abi/facade-idle-dispatch.md)。 |

## 版本与实测

- [合并范围](mmdfacade-abi-merge-2026-11-15.md) · [Windows x64 验证](mmdfacade-2026-11-15.md) · [启停、像素、设备恢复及后端](mmdfacade-extended-validation-2026-11-15.md)
- [实际发布 DLL](mmdfacade-real-plugins-2026-11-15.md) · [Effekseer 与 FirstPersonCamera](mmdfacade-integration-2026-11-15.md) · [原版相机](mmdfacade-original-camera-2026-11-15.md)
- [9.26 布局与版本锚点](abi-facade-mmd926-compat-2026-12-20.md) · [隔离桌面集成回归](abi-real-dll-regression-2026-12-19.md) · [含 9.26 的联合回归](abi-real-dll-regression-2026-12-20.md)
- [两类插件目录与物理写回](abi-real-dll-regression-round16p-2026-12-20.md) · [绘制包装及场景路由修复后回归](abi-real-dll-regression-round16r-2026-12-20.md)

## 声明和结构

- [枚举与辅助函数](abi-mmd-plugin-helpers-2026-12-18.md) · [函数绑定声明](abi-winapi-hooker-2026-12-18.md) · [虚函数及类型别名](abi-mmd-plugin-aliases-2026-12-18.md) · [核心类型与布局断言](abi-mmd-plugin-layouts-2026-12-18.md)
- [模型及键盘状态表](abi-mmd-plugin-model-keys-2026-12-18.md) · [骨骼与模型嵌套结构](abi-mmd-plugin-bone-nested-2026-12-18.md) · [刚体、关节及材质](abi-mmd-plugin-physics-layout-2026-12-18.md) · [关键帧剪贴板](abi-mmd-plugin-clipboard-layout-2026-12-18.md)
- [主数据界面字段](abi-mmd-plugin-main-ui-layout-2026-12-18.md) · [子系统结构](abi-mmd-plugin-subsystems-layout-2026-12-18.md) · [主数据尾部](abi-mmd-plugin-main-tail-layout-2026-12-18.md)

## 隔离读取

- [灯光、阴影、重力与材质](abi-runtime-global-keys-material-2026-12-18.md) · [骨骼与模型](abi-runtime-bone-model-readback-2026-12-18.md) · [模型绘制状态](abi-runtime-model-render-bone-final-2026-12-18.md) · [物理元数据](abi-runtime-physics-metadata-2026-12-18.md)
- [路径与矩形](abi-runtime-maindata-scalars-paths-2026-12-18.md) · [媒体与矩阵](abi-runtime-maindata-media-matrix-2026-12-18.md) · [剪贴板数组](abi-runtime-clipboard-arrays-2026-12-19.md) · [键盘与界面](abi-runtime-maindata-keys-ui-2026-12-19.md) · [镜像与物理键](abi-runtime-maindata-mirrors-physics-2026-12-20.md)

## 写回与历史

- [核心写回](abi-verified-controlled-writeback-2026-12-18.md) · [灯光及键类型](abi-verified-light-types-abi4-array-2026-12-18.md) · [全局键池](abi-verified-global-key-pools-2026-12-18.md) · [重力及自阴影](abi-verified-env-scalars-2026-12-18.md)
- [附件键池](abi-verified-accessory-key-pool-2026-12-18.md) · [附件记录](abi-verified-accessory-record-2026-12-18.md) · [附件绘制顺序和选择](abi-verified-accessory-order-selection-2026-12-20.md)
- [模型可见性与选择](abi-verified-model-scalars-2026-12-19.md) · [模型扩展字段](abi-verified-model-extended-2026-12-20.md) · [材质](abi-verified-material-data-2026-12-20.md) · [刚体与关节](abi-verified-rigid-joint-2026-12-20.md) · [主数组与物理键](abi-verified-root-arrays-physics-key-2026-12-20.md)
- [视图开关](abi-verified-view-toggles-2026-12-19.md) · [播放与录屏](abi-verified-session-params-2026-12-19.md) · [工作区与输出](abi-verified-workspace-params-2026-12-19.md) · [编辑状态和路径](abi-verified-editor-state-paths-2026-12-20.md)
- [窗口和媒体尺寸](abi-verified-window-ui-state-2026-12-20.md) · [叠加与交互](abi-verified-runtime-misc-2026-12-20.md) · [滚动条和最近文件](abi-verified-root-mirror2-2026-12-20.md) · [键盘输入状态](abi-verified-key-states-2026-12-20.md) · [全屏与光标](abi-verified-ui-latch-2026-12-20.md)

## 坐标与输入

- [坐标换算与写入转发](abi-legacy-coord-forward-2026-12-18.md) · [真实窗口和 DLL](abi-legacy-coord-live-2026-12-18.md) · [鼠标逆变换](abi-legacy-pointer-inverse-2026-12-18.md) · [DPI、面板替换和侧栏](abi-legacy-pointer-full-ui-2026-12-18.md)
