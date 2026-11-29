"""Start the patched native DLL/Python hub in an isolated MMS fixture."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import os
from pathlib import Path
import sys
from contextlib import ExitStack
import time
import psutil

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import private_desktop, gui_test_host

parser = argparse.ArgumentParser()
parser.add_argument("fixture", type=Path)
args = parser.parse_args()
fixture = args.fixture.resolve()
u = c.WinDLL("user32")
u.FindWindowExW.argtypes = [w.HWND, w.HWND, w.LPCWSTR, w.LPCWSTR]
u.FindWindowExW.restype = w.HWND
u.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
u.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
instance = f"mms_patch_test_{os.getpid()}"
env = os.environ.copy()
env.update(LOCALAPPDATA=str(fixture / "LauncherLocal"), APPDATA=str(fixture / "LauncherRoaming"),
           MMS_TEST_DISABLE_IME="1", AINAKAWARI_INSTANCE=instance, MIKUMIKUSTUDIO_TRACE_FILE=str(fixture / "ainakawari-launcher-trace.log"))
with ExitStack() as stack:
    desktop = stack.enter_context(private_desktop())
    command = [str(fixture / "MikuMikuStudio.exe"), "--dx9", "--test-ui=isolated", "--test-desktop=" + desktop]
    process = stack.enter_context(gui_test_host(command,
                                                fixture, desktop, env, fixture / "launcher-process.log"))
    children = {}
    try:
        main = None
        panel = hub = None
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            assert process.poll() is None, f"MMS exited {process.poll()}"
            for child in psutil.Process(process.pid).children(recursive=True):
                children[child.pid] = child
            @callback
            def visit(hwnd, _):
                global main
                pid = w.DWORD()
                u.GetWindowThreadProcessId(hwnd, c.byref(pid))
                cls = c.create_unicode_buffer(128)
                u.GetClassNameW(hwnd, cls, len(cls))
                if pid.value == process.pid and cls.value == "Polygon Movie Maker":
                    main = hwnd
                return True
            u.EnumWindows(visit, 0)
            if main:
                panel = u.FindWindowExW(main, None, "AINakawari.Panel", None)
            hub = u.FindWindowExW(w.HWND(-3), None, "AINakawari.Hub." + instance, None)
            if panel and hub:
                owner = w.DWORD()
                u.GetWindowThreadProcessId(hub, c.byref(owner))
                assert owner.value in children, "Hub did not belong to this test's child process"
                print({"mms_pid": process.pid, "python_pid": owner.value, "native_panel": int(panel), "python_hub": int(hub)}, flush=True)
                break
            time.sleep(.2)
        else:
            raise RuntimeError(f"Launcher did not start native panel and Python hub: panel={panel} hub={hub} children={list(children)}")
        hub_process = children[owner.value]
        closing = time.monotonic()
        if not u.PostMessageW(main, 0x10, 0, 0):
            raise RuntimeError("Could not post WM_CLOSE to the isolated host")
        process.wait(timeout=90)
        assert process.poll() == 0
        host_closed = time.monotonic()
        # Keep the retained Process identity: a reused PID is not this hub.
        # Cleanup in finally must never count as a successful plugin unload.
        try:
            hub_process.wait(timeout=15)
        except psutil.TimeoutExpired as error:
            raise RuntimeError("The isolated Python hub survived host shutdown") from error
        print({"host_close_seconds": round(host_closed - closing, 3),
               "hub_wait_after_host_seconds": round(time.monotonic() - host_closed, 3),
               "hub_exited_without_cleanup": True}, flush=True)
    finally:
        for child in children.values():
            try:
                child.terminate()
                child.wait(timeout=10)
            except psutil.NoSuchProcess:
                pass
