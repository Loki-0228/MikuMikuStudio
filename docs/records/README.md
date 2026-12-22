# 专题记录

按主题查原实现、失败现象、限制和验证条件。原文件名保留日期以便追溯。当前用法见[文档导航](../README.md)。本地测试产物可能未随仓库提供。

[返回架构与需求查询](../SKILL.md) · [按 ABI 功能定位](../abi/README.md) · [原版插件专项证据](legacy-plugins.md)

## 画面与渲染

- [模型导入取景和面板](model-import-panel-framing-2026-11-24.md) · [删除模型后的相机和视图](model-delete-camera-view-2026-11-25.md)
- [抗锯齿实现与验证记录](rendering/anti-aliasing.md)
- [材质、光照与描边记录](rendering/materials.md)
- [阴影实现与验证记录](rendering/shadows.md)
- [透明排序与合成记录](rendering/transparency.md)
- [背景媒体导入与操作记录](rendering/background-media.md)

## 性能与设备

- [场景性能测量记录](performance/benchmarks.md)
- [CPU 等待与查找优化记录](performance/cpu.md)
- [运算器与 GPU 蒙皮记录](performance/devices.md)
- [预览缩放与模型缓存记录](performance/preview.md)
- [启动与资源初始化记录](performance/startup.md)

## 动画与物理

- [骨骼显示取样](playback-bone-interpolation-2026-11-15.md) · [实时物理补间](realtime-physics-interpolation-2026-11-15.md)
- [相机父骨骼共同历史迁移原计划](abi-camera-parent-bone-plan-2026-10-21.md)
- [相机父骨骼共同历史实现与验收](abi-camera-parent-bone-history-2026-10-21.md)
- [相机父模型共同历史实现与验收](abi-camera-parent-model-history-2026-10-21.md)
- [工程地面开关共同历史](abi-floor-history-2026-10-21.md)
- [黑白背景共同历史](abi-black-background-history-2026-10-21.md)
- [模型物理资源、私有编辑与共同历史](abi-model-physics-history-2026-10-21.md)
- [烘焙与导出验证记录](animation/baking.md)
- [骨骼、曲线与镜头编辑记录](animation/editing.md)
- [物理状态与关节验证记录](animation/physics.md)

### 曲线编辑与回调

- [曲线原生控件回调寿命与捕获验收](abi-curve-native-control-lifetime-2026-10-21.md)
- [曲线普通采样的会话保护](abi-curve-sampler-lifetime-2026-10-21.md)
- [曲线原始兼容配置的堆故障现场](abi-curve-heap-observation-2026-10-21.md)
- [曲线测试按构建配置注册](abi-profile-curve-tests-2026-10-21.md)
- [表情曲线测试的模型槽初始化](abi-morph-fixture-slots-2026-10-21.md)
- [曲线原生插帧回调寿命](abi-curve-subdivision-lifetime-2026-10-21.md)
- [曲线来源回调会话保护](abi-curve-source-lifetime-2026-10-21.md)
- [曲线写入回调与撤销失败恢复](abi-curve-write-lifetime-2026-10-21.md)
- [曲线选择回调与稳定时钟](abi-curve-selection-lifetime-2026-10-21.md)
- [曲线比较、相邻控制开关及筛选发布](abi-curve-comparison-lifetime-2026-10-21.md)
- [曲线帧号及播放状态查询保护与全集诊断](abi-curve-transport-query-lifetime-2026-10-21.md)
- [曲线跳帧与播放写回调的会话保护](abi-curve-transport-write-lifetime-2026-10-21.md)
- [曲线原生构造与插件回调边界](abi-curve-native-construction-2026-10-21.md)

## 载入、保存与格式

- [本地数据目录记录](local-data-storage-2026-10-17.md) · [当前文件位置](../abi/cache.md#当前文件位置)
- [模型载入与格式验证记录](formats/models.md)
- [工程、动作与容量验证记录](formats/projects.md)
- [PMM 无效保存探针的 Capture 重载修复](abi-pmm-invalid-save-probe-2026-11-24.md)

## 特效兼容

- [MME 兼容与分配记录](effects/compatibility.md)

## 界面与语言

- [骨骼位置读数与数值输入的原版口径](abi-bone-position-readout-2026-11-24.md)
- [视口与编辑控件记录](interface/controls.md)
- [语言、名称与界面编码记录](interface/languages.md)

### 属性刷新、输入与面板生命周期

- [绑定观察与已尝试工作的恢复](abi-binding-observation-2026-10-22.md)
- [范围订阅的观察失败恢复](abi-scoped-observation-2026-10-22.md)
- [原属性与共同历史的范围自动刷新](abi-scoped-property-2026-10-22.md)
- [显式 UI 依赖刷新与同对象 SDK](abi-ui-dependencies-2026-10-21.md)
- [菜单状态刷新、原生身份及跟踪生命周期](abi-menu-state-2026-10-21.md)
- [已挂载面板状态刷新及故障恢复](abi-panel-state-2026-10-21.md)
- [通道滚动条的取消与计时器身份](abi-curve-repeat-timer-2026-10-21.md)
- [属性区插件扩展行与验证边界](abi-property-mount-2026-10-21.md)

## 开发与维护

- [资源生成步骤的 rc 临时目录修复](abi-build-resource-generation-2026-11-24.md)
- [ABI 分支合入 main 功能记录](abi-main-merge-2026-10-17.md)
- [main 源码审查与本地验收记录](main-source-review-2026-10-17.md)
- [代码审查与缺陷记录](development/audits.md)
- [历史功能范围审计](development/features.md)
- [跨模块集成与兼容记录](development/integration.md)
- [原版二进制核验记录](development/reference-audit.md)
- [用户问题与回归记录](development/user-reports.md)
- [工作区快照与清理记录](development/workspace.md)

## 可选扩展的独立资料

- [可选网格插件 FX 参考](extensions/effects.md)
- [可选网格插件宿主与渲染记录](extensions/host.md)
- [可选网格插件界面与分配记录](extensions/interface.md)
- [可选网格插件参数界面参考](extensions/parameters.md)
- [可选网格插件性能记录](extensions/performance.md)
- [可选网格插件形变与物理参考](extensions/physics.md)
- [可选网格插件安装与存档参考](extensions/usage.md)

## 发布

[发布说明与构建记录](releases.md)保留各版本的原始说明。实际可下载版本见仓库首页的发布链接。

## 原始测量数据

下列数据对应专题记录中的特定样本与版本，不代表当前构建的通用性能。

- [pmx-loading](formats/data/pmx-loading.json)
- [mme-frame-performance](performance/data/mme-frame-performance.json)
- [mme-preview-performance](performance/data/mme-preview-performance.json)
- [model-vertex-cache](performance/data/model-vertex-cache.json)
- [performance-d3dx](performance/data/performance-d3dx.json)
- [performance-phases](performance/data/performance-phases.json)
- [performance-pmd](performance/data/performance-pmd.json)
- [performance-sort](performance/data/performance-sort.json)
- [performance](performance/data/performance.json)
- [pmm-frame-performance](performance/data/pmm-frame-performance.json)
- [reverse-performance-evidence](performance/data/reverse-performance-evidence.txt)
- [stage-frame-performance](performance/data/stage-frame-performance.json)
- [stage-no-ray-gpu-timing](performance/data/stage-no-ray-gpu-timing.json)
- [stage-no-ray-performance](performance/data/stage-no-ray-performance.json)
