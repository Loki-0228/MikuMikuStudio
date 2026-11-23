"""Exercise the public --test-ui=isolated launcher from the input desktop."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import time

from run_project_sync_probe import events, install, isolated_env, thread_desktop_name

user = c.WinDLL('user32', use_last_error=True)
kernel = c.WinDLL('kernel32', use_last_error=True)
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)


def bind(library, name, result, *arguments):
    function = getattr(library, name)
    function.restype, function.argtypes = result, arguments
    return function


input_desktop = bind(user, 'OpenInputDesktop', w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
open_desktop = bind(user, 'OpenDesktopW', w.HANDLE, w.LPCWSTR, w.DWORD, w.BOOL, w.DWORD)
close_desktop = bind(user, 'CloseDesktop', w.BOOL, w.HANDLE)
query = bind(user, 'GetUserObjectInformationW', w.BOOL, w.HANDLE, c.c_int, c.c_void_p, w.DWORD, c.c_void_p)
enumerate_windows = bind(user, 'EnumDesktopWindows', w.BOOL, w.HANDLE, callback, w.LPARAM)
window_thread = bind(user, 'GetWindowThreadProcessId', w.DWORD, w.HWND, c.POINTER(w.DWORD))
class_name = bind(user, 'GetClassNameW', c.c_int, w.HWND, w.LPWSTR, c.c_int)
visible = bind(user, 'IsWindowVisible', w.BOOL, w.HWND)
post = bind(user, 'PostMessageW', w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
open_process = bind(kernel, 'OpenProcess', w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
wait = bind(kernel, 'WaitForSingleObject', w.DWORD, w.HANDLE, w.DWORD)
exit_code = bind(kernel, 'GetExitCodeProcess', w.BOOL, w.HANDLE, c.POINTER(w.DWORD))
close = bind(kernel, 'CloseHandle', w.BOOL, w.HANDLE)


@contextmanager
def handle(value, release):
    if not value:
        raise c.WinError(c.get_last_error())
    try:
        yield value
    finally:
        release(value)


def identity(desktop):
    name, active = c.create_unicode_buffer(256), w.BOOL()
    for field, value in [(2, name), (6, active)]:  # UOI_NAME, UOI_IO
        if not query(desktop, field, c.byref(value), c.sizeof(value), None):
            raise c.WinError(c.get_last_error())
    return name.value, bool(active)


def owned_windows(desktop, pids):
    found = []

    @callback
    def inspect(hwnd, unused):
        pid = w.DWORD()
        tid = window_thread(hwnd, c.byref(pid))
        if pid.value in pids and visible(hwnd):
            name = c.create_unicode_buffer(256)
            class_name(hwnd, name, len(name))
            found.append((pid.value, tid, hwnd, name.value))
        return True

    if not enumerate_windows(desktop, inspect, 0):
        raise c.WinError(c.get_last_error())
    return found


def ready(log, trace):
    if not events(log, 'ISOLATED_DIALOG') or not trace.exists():
        return False
    return 'EVENT_UI_REGISTRY' in trace.read_text(errors='replace', encoding='utf-8')


def run(args):
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    exe = Path(shutil.copy2(args.exe, root / 'MikuMikuStudio.exe'))
    if '--test-desktop='.encode('utf-16le') not in exe.read_bytes():
        raise ValueError('The executable must implement the isolated launcher.')
    shutil.copytree(args.data, root / 'data')
    install(root, args.plugin)
    if args.mme:
        shutil.copy2(args.exe.parent / 'MMDFacade.dll', root)
        package = root / 'PLUGINS/LEGACY/mme'
        package.mkdir(parents=True)
        shutil.copy2(args.mme, package / 'MMEffect.dll')
    report = dict(hostSha256=hashlib.sha256(exe.read_bytes()).hexdigest(), passed=[], completed=False)
    if args.mme:
        report['mmeSha256'] = hashlib.sha256(args.mme.read_bytes()).hexdigest()
    try:
        exercise(args, root, exe, report)
        report['completed'] = True
    except Exception as error:
        report['error'] = f'{type(error).__name__}: {error}'
        raise
    finally:
        (root / 'verification.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps(report, indent=2))


def exercise(args, root, exe, report):
    startup = subprocess.STARTUPINFO()
    startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 0
    evidence = report['passed']
    rights = 0x41  # DESKTOP_READOBJECTS | DESKTOP_ENUMERATE
    with handle(input_desktop(0, False, rights), close_desktop) as interactive:
        original = identity(interactive)
        report['inputDesktop'] = original[0]
        assert original == (thread_desktop_name(), True), original
        for operation in ('close', 'cancel', 'invalid'):
            current = report['current'] = dict(operation=operation, phase='launch')
            log = root / (operation + '-plugin.log')
            trace = root / (operation + '-trace.log')
            env = dict(isolated_env(root), MMS_TEST_ISOLATED_DIALOG='1',
                       MMS_ABI_PROBE_LOG=str(log), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
            command = [str(exe), '--test-ui=isolated', '--dx9']
            if operation == 'invalid':
                command.append('--test-desktop=unrelated-test-desktop')
            with subprocess.Popen(command, cwd=root, env=env, startupinfo=startup,
                                  stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL) as parent:
                try:
                    current['launcher'] = parent.pid
                    if operation == 'invalid':
                        current['launcherExitCode'] = parent.wait(timeout=15)
                        assert current['launcherExitCode'] == 87 and not log.exists()
                        evidence.append(dict(operation=operation, exit=87))
                        continue
                    current['phase'] = 'wait for plugin dialog and UI registry'
                    deadline = time.monotonic() + 45
                    while not ready(log, trace):
                        if parent.poll() is not None:
                            current['launcherExitCode'] = parent.returncode
                            raise RuntimeError(f'Launcher exited before the plugin was ready: {parent.returncode}')
                        if time.monotonic() >= deadline:
                            raise TimeoutError(f'Plugin readiness timed out after 45 seconds: {trace.name}')
                        time.sleep(.05)
                    if args.mme:
                        assert 'org.mikumikustudio.legacy.mme loaded from' in trace.read_text(encoding='utf-8')
                    [(pid, tid, worker, name)] = events(log, 'ISOLATED_DIALOG')
                    pid, tid, worker = map(int, (pid, tid, worker))
                    current.update(child=pid, desktop=name)
                    current['phase'] = 'verify window desktops'
                    assert pid != parent.pid and tid != worker and name.startswith('MMS_Isolated_')
                    with handle(open_desktop(name, 0, False, rights), close_desktop) as private, \
                            handle(open_process(0x101000, False, pid), close) as child:
                        assert identity(private) == (name, False)
                        assert identity(interactive) == original
                        assert not owned_windows(interactive, {pid, parent.pid})
                        [(owner, thread, hwnd, _)] = [r for r in owned_windows(private, {pid}) if r[3] == 'Polygon Movie Maker']
                        assert (owner, thread) == (pid, tid)
                        current['phase'] = operation
                        started = time.monotonic()
                        if operation == 'close':
                            if not post(hwnd, 0x10, 0, 0):
                                raise c.WinError(c.get_last_error())
                            current['launcherExitCode'] = parent.wait(timeout=60)
                        else:
                            parent.kill()
                            current['launcherExitCode'] = parent.wait(timeout=15)
                        assert wait(child, 15000) == 0
                        code = w.DWORD()
                        if not exit_code(child, c.byref(code)):
                            raise c.WinError(c.get_last_error())
                        current['childExitCode'] = code.value
                        if operation == 'close':
                            assert current['launcherExitCode'] == code.value == 0, current
                        evidence.append(dict(operation=operation, launcher=parent.pid, child=pid,
                                             mainThread=tid, pluginThread=worker, desktop=name, inputWindows=0,
                                             launcherExitCode=current['launcherExitCode'], childExitCode=code.value,
                                             elapsedSeconds=round(time.monotonic() - started, 3)))
                finally:
                    if parent.poll() is None:
                        parent.kill()
                        parent.wait(timeout=15)
        with handle(input_desktop(0, False, rights), close_desktop) as after:
            assert identity(after) == original
    del report['current']


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('exe', 'data', 'plugin', 'output'):
        parser.add_argument('--' + option, type=Path, required=True)
    parser.add_argument('--mme', type=Path, help='Also load original MMEffect using MMDFacade.dll beside the host.')
    run(parser.parse_args())
