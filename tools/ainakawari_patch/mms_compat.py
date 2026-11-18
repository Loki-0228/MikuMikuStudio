"""AINakawari host adapter. Loaded before app modules bind mmd-mcp functions."""
import sys
import os
import importlib.util

# Do not attach MMS to an already-running, unpatched original-MMD Python hub.
os.environ.setdefault("AINAKAWARI_INSTANCE", "mms")

_installed = False


def install():
    global _installed
    if _installed:
        return
    # Kimodo workers share text_keys with the UI but intentionally have no
    # mmd-mcp/Win32 dependencies. Leave installation retryable in that process.
    # Only an absent top-level package is optional; broken UI dependencies must
    # still raise their original errors instead of silently disabling the bridge.
    if "mmd_mcp" not in sys.modules and importlib.util.find_spec("mmd_mcp") is None:
        return
    from mmd_mcp import bone_state, windows, ui_language
    from . import mms_memory
    import psutil
    import pywintypes
    import win32con
    import win32gui
    import win32process

    old_windows = windows.list_windows

    def list_windows():
        result = old_windows()
        def visit(hwnd, _):
            try:
                if (not win32gui.IsWindowVisible(hwnd) or win32gui.GetWindow(hwnd, win32con.GW_OWNER)
                        or win32gui.GetClassName(hwnd) != windows.MAIN_WINDOW_CLASS):
                    return
                _, pid = win32process.GetWindowThreadProcessId(hwnd)
                process = psutil.Process(pid)
                if process.name().casefold() != "mikumikustudio.exe":
                    return
                result.append(windows.MMDWindow(hwnd, pid, win32gui.GetWindowText(hwnd),
                                               bool(win32gui.IsIconic(hwnd)), process.create_time()))
            except (psutil.Error, pywintypes.error):
                return
        win32gui.EnumWindows(visit, None)
        return sorted(result, key=lambda item: (item.pid, item.hwnd))

    original_init = bone_state.BoneMemory.__init__
    original_read = bone_state.BoneMemory.read
    original_close = bone_state.BoneMemory.close
    original_mode = bone_state.BoneMemory.operation_mode

    def initialize(self, target):
        self._mms_snapshot = None
        process = psutil.Process(target.pid)
        if process.create_time() != target.process_started:
            raise RuntimeError("The host process changed before memory inspection.")
        if process.name().casefold() == "mikumikustudio.exe":
            snapshot = mms_memory.open_snapshot(target)
            if snapshot is None:
                raise RuntimeError("This MMS needs the scene-memory compatibility update.")
            self._mms_snapshot = snapshot
            self._mms_target = target
            self.handle, self.base = snapshot.handle, snapshot.base
            return
        original_init(self, target)

    def read(self, address, size):
        snapshot = getattr(self, "_mms_snapshot", None)
        return snapshot.read(address, size) if snapshot else original_read(self, address, size)

    def close(self):
        if hasattr(self, "_mms_target"):
            snapshot, self._mms_snapshot = self._mms_snapshot, None
            if snapshot:
                snapshot.close()
        else:
            original_close(self)

    def operation_mode(self):
        if getattr(self, "_mms_snapshot", None):
            # This method is called both before and after clicking Select.
            # Each observation needs a fresh snapshot; motion reads retain one.
            snapshot = mms_memory.Snapshot(self._mms_target)
            self._mms_snapshot.close()
            self._mms_snapshot = snapshot
            self.handle, self.base = snapshot.handle, snapshot.base
        return original_mode(self)

    old_english = ui_language.english_mode

    def english_mode(reader):
        label = reader.text(reader.control(536, "Button"))
        if label in {"到模型", "到相机", "相机编辑", "模型编辑"}:
            return False
        return old_english(reader)

    for key, aliases in {"カメラ編": ("到相机",), "モデル編": ("到模型",),
                         "全ﾌﾚｰﾑ": ("所有帧", "全部帧"),
                         "全ボーンﾌﾚｰﾑ": ("所有骨骼", "全部骨骼", "全部骨骼帧"),
                         "全表情ﾌﾚｰﾑ": ("所有表情", "全部表情", "全部表情帧"),
                         "モーションデータ読込": ("加载动作",),
                         "モーションデータ保存": ("保存动作",),
                         "ポーズデータ読込": ("加载姿势",),
                         "ポーズデータ保存": ("保存姿势",),
                         "ファイルを保存する": ("保存文件",),
                         "ファイルを開く": ("打开文件",),
                         "名前を付けて保存の確認": ("确认另存为",),
                         "はい(&Y)": ("是(&Y)",),}.items():
        current = ui_language.LABELS.get(key, ())
        if isinstance(current, str):
            current = (current,)
        ui_language.LABELS[key] = tuple(current) + aliases

    # Update already-bound imports too; app startup may have loaded mmd-mcp
    # indirectly before importing this package's entry point.
    for module in tuple(sys.modules.values()):
        if module and getattr(module, "__name__", "").startswith("mmd_mcp"):
            if getattr(module, "list_windows", None) is old_windows:
                module.list_windows = list_windows
            if getattr(module, "english_mode", None) is old_english:
                module.english_mode = english_mode
    windows.list_windows = list_windows
    ui_language.english_mode = english_mode
    bone_state.BoneMemory.__init__ = initialize
    bone_state.BoneMemory.read = read
    bone_state.BoneMemory.close = close
    bone_state.BoneMemory.operation_mode = operation_mode
    _installed = True
    from .mmd_link import MMDLink
    old_track = MMDLink._track

    def track(self, name):
        from mmd_mcp.ui_state import UIReader
        if mms_memory.available(self.hwnd):
            items = UIReader(self.hwnd).combo(434)
            aliases = ui_language.variants([name])
            matches = [item for item in items["items"] if item in aliases]
            if len(matches) != 1:
                raise RuntimeError(f"MMS range track is missing or ambiguous: {name}")
            return matches[0]
        return old_track(self, name)

    MMDLink._track = track
