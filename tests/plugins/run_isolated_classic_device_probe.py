from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import ctypes
from ctypes import wintypes as w
import json
import os
import sys
import time

if len(sys.argv) != 3:
    raise SystemExit("usage: run_isolated_classic_device_probe.py <probe.exe> <output-directory>")
exe = Path(sys.argv[1]).resolve(strict=True)
work = Path(sys.argv[2]).resolve()
work.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop

def run():
    stage = work / 'owner_lifecycle.log'
    user = ctypes.WinDLL('user32', use_last_error=True)
    user.OpenInputDesktop.argtypes = [w.DWORD, w.BOOL, w.DWORD]
    user.OpenInputDesktop.restype = w.HANDLE
    enum_proc = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    user.EnumDesktopWindows.argtypes = [w.HANDLE, enum_proc, w.LPARAM]
    user.CloseDesktop.argtypes = [w.HANDLE]
    with private_desktop() as name, gui_test_host([str(exe)], work, name,
            dict(os.environ), stage, allow_windowless_exit=True) as proc:
        input_desktop = user.OpenInputDesktop(0, False, 0x41)
        assert input_desktop
        observed = set()
        @enum_proc
        def observe(hwnd, _):
            pid = w.DWORD()
            user.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            if pid.value == proc.pid:
                observed.add(hex(hwnd))
            return True
        try:
            deadline = time.monotonic() + 50
            while proc.poll() is None and time.monotonic() < deadline:
                assert user.EnumDesktopWindows(input_desktop, observe, 0)
                time.sleep(.01)
            exit_code = proc.wait(1)
        finally:
            user.CloseDesktop(input_desktop)
        output = stage.read_text()
        report = dict(exit_code=exit_code, requested_desktop=name, observed_desktop=proc.actual_desktop,
                      input_desktop_windows=sorted(observed), output=output)
        (work/'owner-lifecycle.json').write_text(json.dumps(report, indent=2))
        print(json.dumps(report, indent=2))
        assert exit_code == 0 and not observed and 'both worker threads joined' in output
        assert output.count('realDeviceReleased=0') == 2
        assert output.count('bb=100x80') == output.count('bb=200x160') == 2
if __name__ == '__main__':
    with ThreadPoolExecutor(max_workers=1) as pool:
        pool.submit(run).result()
