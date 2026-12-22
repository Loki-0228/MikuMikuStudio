# MikuMikuStudio 的跨平台编辑体验

[架构与需求查询](docs/SKILL.md) · [交互规范](docs/ui/compact-editor.md) · [打开原型](docs/ui/compact-editor.html) · [界面语言包](docs/development/ui-language-packs.md)

## 平台

本页只约定 iOS、Android 和低分辨率 Linux 的小屏编辑体验。现有 Windows 界面、旧插件兼容和 macOS 桌面布局各自独立。目标编译与发行边界见[分平台设计](docs/development/pipeline-and-platforms.md)。

## 使用场景

动画作者需要随时查看成片构图，再回到同一帧调整模型和关键帧。单手触控、触控笔、键鼠和窗口缩放不应迫使作者重新选择对象。小屏上的可用工作面积随方向、输入法和分屏变化。

## 操作原则

- 一步切换纯预览与编辑视口。竖屏上下分区，横屏左右分区，分隔条可调整。
- 全屏编辑时可以浮动一个小视口。用户移动浮窗后，编辑区主动给它留出位置。
- 切换布局和界面语言不修改工程，不清空当前帧、选择和临时编辑。模型名称和界面文案分别处理。
- 原型以单个离线 HTML 验证交互。正式客户端通过平台视图接入相同编辑语义。原型不进入发行包。

## 范围和证据

已有[动画编辑语义](docs/guides/animation.md)和[界面翻译接口](sdk/mms/include/mms/localization.h)可供对照。[小屏规范](docs/ui/compact-editor.md)区分原型覆盖和待实机验证的能力。平台渲染性能、移动端发布和脚本运行时另行验收。
