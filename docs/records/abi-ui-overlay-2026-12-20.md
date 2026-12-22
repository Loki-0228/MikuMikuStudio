# `mms.ui.overlay` 1.0 透明覆盖层与桌宠模式

## 已完成的接口

- [覆盖层函数表](../../sdk/mms/include/mms/ui_overlay.h)支持客户区、独立窗与桌宠三种模式。独立窗和桌宠接受虚拟屏幕负坐标。桌宠必须提供 `onRestoreEditor` 以恢复普通编辑器。覆盖层操作不改变工程脏位或历史，默认不参与导出。
- x64 下 `MmsUiOverlayDescV1`、`MmsUiOverlayFrameV1`、`MmsUiOverlayStateV1`、`MmsUiOverlayApiV1` 分别为 56、40、48、72 字节。函数表依次为创建、销毁、设置边界、提交帧、读取状态、恢复编辑器、查询桌宠状态。
- [宿主管理](../../src/plugins/manager.cpp)校验归属、每插件和全局配额、16 MiB 单帧上限与步长。插件卸载时回收覆盖层。

## 现代 Windows 版呈现与输入

[现代 Windows x64 完整档](../abi/windows-gestures.md#如何运行正式版)为独立窗和桌宠提供[分层窗口呈现](../../src/plugins/ui_overlay_window.inc)和 [HUD 输入](../../sdk/mms/ui-hud.md)。显示预乘 BGRA8888 帧，透明像素不启动交互。整窗穿透、鼠标捕获、触摸和笔回调使用同一覆盖层句柄。关闭手势的完整档（包括 Win7）保留状态及提交接口，不创建分层窗口。

## 已验证的范围

- `mms_abi_c_check` 与 `ui_catalog_c_layout_contract` 检查 C 结构大小、打包与偏移。
- [`ui_style_canvas_time`](../../tests/plugins/ui_style_canvas_time_tests.cpp)检查桌宠恢复回调、负坐标与边界、帧步长、状态切换及重复销毁。
- [`ui_gesture_service`](../../tests/plugins/overlay_hud_checks.inc)检查分层窗口、透明像素、插件归属、鼠标与触点回放、隐藏及取消。实体触屏、笔和跨屏 DPI 尚待实机验收。
