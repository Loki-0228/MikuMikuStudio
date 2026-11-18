"""Start the patched native DLL/Python hub in an isolated MMS fixture."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import os
from pathlib import Path
import subprocess
import time
import psutil

parser = argparse.ArgumentParser()
parser.add_argument("fixture", type=Path)
args = parser.parse_args()
fixture = args.fixture.resolve()
u = c.WinDLL("user32")
u.FindWindowExW.argtypes = [w.HWND, w.HWND, w.LPCWSTR, w.LPCWSTR]
u.FindWindowExW.restype = w.HWND
u.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
u.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
u.SetWindowPos.argtypes = [w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT]
u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
instance = f"mms_patch_test_{os.getpid()}"
env = os.environ.copy()
env.update(LOCALAPPDATA=str(fixture / "LauncherLocal"), APPDATA=str(fixture / "LauncherRoaming"),
           AINAKAWARI_INSTANCE=instance, MIKUMIKUSTUDIO_TRACE_FILE=str(fixture / "ainakawari-launcher-trace.log"))
process = subprocess.Popen([str(fixture / "MikuMikuStudio.exe")], cwd=fixture, env=env)
children = {}
try:
    main = None
    panel = hub = None
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        assert process.poll() is None, f"MMS exited {process.returncode}"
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
            u.SetWindowPos(main, None, -10000, -10000, 1200, 900, 0x14)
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
    u.PostMessageW(main, 0x10, 0, 0)
    process.wait(timeout=20)
    assert process.returncode == 0
finally:
    if process.poll() is None:
        process.terminate()
        process.wait(timeout=15)
    for child in children.values():
        try:
            child.terminate()
            child.wait(timeout=10)
        except psutil.NoSuchProcess:
            pass
