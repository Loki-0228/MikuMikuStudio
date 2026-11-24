# 帮助菜单展开二级菜单时变长

2026-11-25。对应问题：鼠标移到「帮助 → 模型扩展编辑」等带二级菜单的项时，整个帮助菜单先展开成长列表，之后才显示二级菜单。

## 现象与根因

帮助菜单显示期间，宿主把自身的设置项（系统设置、自动备份、界面缩放、运算器、操作柄位置、NVIDIA 修复等）暂时从 popup 中移出，只保留「设置…」「关于」和 MMD 原有条目，所以刚打开时菜单很短。这部分在 [`settings_center.inc`](../../src/window/settings_center.inc) 的 park/restore 逻辑里。

打开帮助里的二级菜单时，Windows 会针对子菜单再发一次 `WM_INITMENUPOPUP`。主窗口原先对任何 `WM_INITMENUPOPUP` 都先 `RestoreHelpPopup()`，把收起的设置项插回**正在显示**的帮助 popup，接着 `PrepareHelpPopup()` 再次收起。插入和删除改变了已显示菜单的条目数，菜单窗口先按长列表重新布局；等条目重新收起时，这次布局已经发生，用户看到的就是「先变长，再出现二级菜单」。

同一次初始化还会重跑整套菜单刷新（`EnsureItem`、自动备份、运算器、快捷键设置等）。这些函数面向已经收起的 popup，会把它当作缺项补插，同样改动正在显示的菜单。

## 修复

- [`settings_center.inc`](../../src/window/settings_center.inc)：新增 `IsDisplayedHelpSubmenu(HMENU)`。只有当 popup 仍是已收起帮助 popup 的后代子菜单时返回 true；被收起的子菜单已经从菜单树上移除，不算在内。`PrepareHelpPopup` 对已经收起、正在显示的 popup 直接返回，不再执行「恢复—重新收起」。
- [`wndproc.cpp`](../../src/window/wndproc.cpp)：`WM_INITMENUPOPUP` 命中上述判断时跳过恢复、菜单刷新和重新收起，让已显示的帮助菜单保持原样；其他 popup 的打开、关闭流程不变。

## 验证

- `menu_language_tests` 新增序列：打开帮助 → 打开「模型扩展编辑」子菜单 → 关闭子菜单 → 关闭帮助。断言子菜单初始化前后帮助 popup 的条目数和设置项（301、32812）不变，关闭帮助后恢复。该测试原先没有考虑帮助菜单的收起状态，直接读取被收起的条目；本次补上关闭步骤后恢复通过，两种菜单资源、三种语言均通过（`PASS menu language: 28 items x 3 languages`，退出码 0）。
- `system_settings_ui_tests --isolated`：新增收起子菜单判断的断言（仍挂在 popup 上的子菜单为真，popup 自身、已收起的子菜单和空句柄为假，恢复后为假），退出码 0，共 238 项检查（原 236 项继续通过）。
- 本轮未做前台交互的肉眼复测：菜单显示需要真实桌面点击，自动探针无法确认画面；以上以真实菜单消息序列和 popup 条目状态为准。
