# 设置窗口资源缺失与快捷键完整清单

2026-11-24。对应问题：在「帮助 → 设置…」窗口里，部分条目点击后没有窗口打开；「快捷键」页显示的快捷键不全。

## 现象与定位

- 「自动备份设置…」「界面缩放…」等条目点击后无反应，设置中心重新出现；「撤销历史与资源预算…」和「操作轴辅助线不透明度…」正常。
- 设置中心的命令派发链正常：[`settings_center.inc`](../../src/window/settings_center.inc) 把行命令交给主窗口 `WM_COMMAND`，`CommandDispatch` 会进入对应处理函数。逐项排除 `WM_COMMAND` 早退、owner 禁用、`GetCapture` 门、子菜单句柄失效后，失败条目都停在对话框创建这一步。
- `build/modern` 以 `-DCMAKE_DISABLE_FIND_PACKAGE_Python3=ON` 配置，[`CMakeLists.txt`](../../CMakeLists.txt) 回退链接源码树的 `res/gen_resources_x64.res`。该文件停在 2026-10-11，只含 48 个原始对话框；[`res/templates/dialog/dialogs.rc`](../../res/templates/dialog/dialogs.rc) 新增的 9100（图像序列导出）、9120（自动备份设置）、9140（视口倍率）、9162（备份命名）、9170（界面缩放）、9200（缓存管理）都在构建目录的生成结果里，没有被链接。
- 这些调用走 [`ui_translation.cpp`](../../src/window/ui_translation.cpp) 的 `UiDialogBoxParamW`，`DialogBoxParamW` 找不到模板时返回 -1，调用处没有检查，于是表现为静默无动作。

## 修改

### 资源

- 重新生成并提交 [`res/gen_resources.res`](../../res/gen_resources.res)、[`res/gen_resources_x64.res`](../../res/gen_resources_x64.res)：现在包含 54 个对话框、两个菜单（SAMPLE02/SAMPLE02E）、PNG/BITMAP/ICON/RCDATA 与 x64 manifest，默认效果按完整配置预编译。无 Python 的构建回退链接这两个文件时也能得到完整界面。
- [`CMakeLists.txt`](../../CMakeLists.txt)：Python 3 未找到（或被 `CMAKE_DISABLE_FIND_PACKAGE_Python3` 关闭）时输出 WARNING，说明当前链接的是提交的旧资源、哪些后加的对话框会缺失，以及 `scripts/gen_resources.py gen` 的修复方式。
- [`ui_translation.cpp`](../../src/window/ui_translation.cpp)：`UiDialogBoxParamA/W`、`CreateUiDialogParamA/W` 在创建前检查 RT_DIALOG。模板缺失时按界面语言说明缺少的资源号并返回失败，不再静默。

### 快捷键清单

- [`shortcut_settings.hpp`](../../include/mikumikustudio/shortcut_settings.hpp)、[`shortcut_settings.cpp`](../../src/window/shortcut_settings.cpp)：新增目录接口。可改动作从 7 项扩到 30 项，全部指向真实主窗口控件（`BM_CLICK` 路径不变）：视图 7（含 557 坐标轴，原来命令 id 为 0 的死占位改为 `view.axis`）、时间轴 9、关键帧 7、骨骼 7。
- 固定快捷键 48 行只读展示：字母键 26、编辑键 12、小键盘 7、其它 3。字母、方向键、Delete、Enter、Tab、小键盘由 [`frame_modes.cpp`](../../src/app/frame_modes.cpp) 每帧轮询消费，吞 `WM_KEYDOWN` 无效，因此不提供重绑，只列出说明。
- 编辑器对话框由单个下拉框改为 LISTBOX：每行显示分组、动作和当前按键，选中行用 HOTKEY 控件录入 F1–F24（可组合 Ctrl/Shift），保存/取消与 `mms-shortcuts` v1 JSON 导入导出保持不变。
- [`settings_center.inc`](../../src/window/settings_center.inc)：「快捷键」页顶部新增完整清单（可修改 / 固定两块），三个操作按钮下移；页面切换时销毁重建。

## 验证

- 资源枚举（`LoadLibraryEx` + `EnumResourceNames`）：修复前 exe 有 51 个 RT_DIALOG，缺 9100/9120/9140/9162/9170/9200；重新链接后 57 个，上述六个与新增的 9282（快捷键编辑器）都在列表里。
- 运行时（真实窗口消息，未用夹具）：设置中心常规页 7 行；点「自动备份设置…」打开「自动备份设置」；视口页「界面缩放…」打开「界面缩放」；快捷键页清单 81 行（2 个分组标题 + 30 个可改动作 + 1 个空行 + 48 个固定项）；点「设置快捷键…」打开编辑器，动作列表 30 行，选中行显示当前按键。截图保存在本次会话的构建目录（未随文档发布）。
- 回归：`system_settings_ui_tests --shortcuts <孤立目录>` 通过 52 项；`system_settings_ui_tests --isolated <孤立目录>` 通过 218 项（含设置中心三页检查与新增快捷键清单断言）。
- 单文件编译：`shortcut_settings.cpp`、`system_settings_ui.cpp`（含 `settings_center.inc`）、`ui_translation.cpp`、`tests/system_settings_ui_tests.cpp` 通过 MSBuild 的 `ClCompile`/`cl /c`。
