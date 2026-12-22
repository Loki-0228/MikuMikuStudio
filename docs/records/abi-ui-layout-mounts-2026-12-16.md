# 临时布局换组与用户接管

2026-12-16，Windows x64 Release。针对 UI-02，在[组件绘制](abi-ui-paint-2026-12-16.md)之后检查普通插件能否将已有控件移动到另一个挂载区，再让用户直接拖动目标区域的分隔线。

## 问题与修复

1. [临时布局会话](../../sdk/mms/layout-session.md)的提供端只接受 1.0。原说明仍要求插件为面板和换组申请两个不同的次版本。已统一示例、头文件注释、C++ 包装和测试 DLL。表仍为 128 字节，14 个函数槽，五个 Ex 入口与普通入口共享同一组记录和句柄。目标记录 32 字节，值记录 48 字节，头为 1.0，数组版本为 1。C++ 包装现拒绝缺失任一槽的表。
2. [布局会话提供端](../../src/plugins/ui_layout_preview.cpp)允许自有控件跨根换组，原抢占逻辑只检查持久父链，漏掉了目标区域。现同时校验持久、当前有效和本批申请的挂载根。用户接管时先在同一份父链上计算每个会话的冲突位，再撤回相应字段。这样父组会话和子控件会话以任意顺序建立都能得到一致结果。未冲突字段和用户的新操作保留。
3. [原生控件管理](../../src/plugins/native_ui.cpp)原先发现挂载窗口变化就销毁重建控件，导致未提交文字和选择范围丢失。现在只在宿主拥有的同一主窗口挂载区之间移动原有子窗口。输入框移动前暂停草稿提交并撤销排队的失焦提交，移动后重建归属于新挂载窗口的提示信息，再由布局发布新的几何。原生插件自有面板窗口不走这条路径。

## 证据

证据目录为 `build/modern/ui-paint-01a26bf5/`。本轮只构建对应目标，不涉及全量回归。

| 条件 | 结果 |
| --- | --- |
| 修复前复现 | `layout-ctest-before-move.log` 的 INPUT 包装窗口与 EDIT 身份断言失败。`layout-host-before-move/ordinary/result.log` 的原按钮移入属性行断言失败。 |
| 修复后逻辑与窗口 | `layout-ctest-final.log` 八项通过。布局会话 460、C++ 包装 254、父组 284、父组 C++ 包装 185、输入框 788、工具栏溢出 675、surface 278、面板 664 项检查。包含未应用声明、目标区忙碌、已有会话改投、父子创建顺序、部分抢占、过期修订和正式布局历史。C++ 模拟宿主测试独立于原生窗口验收。 |
| 草稿与焦点 | [INPUT 夹具](../../tests/plugins/layout_session_input_tests.cpp)通过公开会话把含有 `37` 的真实编辑框从工具栏移到属性行，保留选区、EDIT 与容器窗口。属性区接管后移回原挂载根。未抢回焦点、未提交属性、未改变共同历史或偏好。该独立测试使用本地焦点模拟和无渲染设备的测试后端。 |
| 实际宿主与 DLL | `layout-host-after-move/report.json` 记录普通和绑定共同历史两例，均在独立非输入桌面退出 0。[测试 DLL](../../tests/plugins/data_refresh_plugin.cpp)完成 C 表协商、工作区能力、同根换组回退、布局提交、撤销重做及 C++ 句柄清理。[宿主夹具](../../tests/plugins/layout_takeover_host_checks.inc)用协商的表将工具栏按钮移入属性组，向原生分隔线发送按下消息。原 HWND 回到原挂载根，矩形和预留区域恢复，占用中的新请求返回 `BUSY`。捕获与焦点由夹具隔离，未进行可见界面的人工验收。 |
| 编译与示例 | `layout-build-2.log`、`layout-move.log`、`layout-all-related.log` 对应测试 DLL、C 布局契约、主程序、布局及目录测试、旧消息夹具。`layout-example.log` 对应 C++ 布局静态断言和 SDK 中 C11、C++17 示例的语法检查。初次独立输入测试链接缺少渲染可用性入口，按现有无设备测试规则仅在该测试中补齐。 |
| 相关回归 | `ctest.log` 三项目录契约通过。`mms-ui-catalog-host-06/host.log` 通过 99,097 项检查，包含缩放下绘制、捕获、撤销预览及旧像素恢复。`ordinary-timeline-drag-3`、`ordinary-model-timeline-drag-3`、`camera-interpolation-3` 各含 PMX 和 PMD 两个成功用例。`build/legacy-scene-dispatch-_6t1qgla/summary.json` 五例通过。`coverage-final.json` 与仓库旧声明清单逐字节一致。 |

## 复现

```powershell
$b = 'build/modern'
$d = Join-Path $b ('layout-takeover-' + [guid]::NewGuid().ToString('N'))
cmake --build $b --config Release --parallel 3 --target layout_session_tests layout_session_cpp_tests layout_session_parent_cpp_tests layout_session_parent_tests layout_session_panel_tests layout_session_input_tests layout_session_surface_tests layout_session_overflow_tests mms_data_refresh_probe mms_abi_c_check sidebar_resize_tests
ctest --test-dir $b -C Release -V -R '^layout_session(_cpp|_parent|_parent_cpp|_panel|_input|_surface|_overflow)?$'
python.exe -B tests/plugins/run_layout_takeover_probe.py "$b/tests/sidebar/Release/sidebar_resize_tests.exe" "$b/tests/plugins/data_refresh/Release/data_refresh_probe.dll" $d
```

当前窗口级跨根操作覆盖工具栏到属性区及回退。其他挂载组合、跨屏 DPI、真实输入法正在合成时的跨区移动、任意插件面板托管、自由分屏和换壳仍需分别验收。此处布局历史与输入框草稿独立于关键帧及插值控制点的业务草稿，后者仍需实现。
