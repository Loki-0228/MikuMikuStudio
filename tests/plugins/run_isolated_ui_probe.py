"""Exercise the public --test-ui=isolated launcher from the input desktop."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from contextlib import contextmanager, ExitStack
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import time
import uuid

from run_project_sync_probe import events, install, isolated_env, thread_desktop_name
from private_ui_desktop import PrivateProcess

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
        if pids is None or (pid.value in pids and visible(hwnd)):
            name = c.create_unicode_buffer(256)
            class_name(hwnd, name, len(name))
            found.append((pid.value, tid, hwnd, name.value))
        return True

    c.set_last_error(0)
    if not enumerate_windows(desktop, inspect, 0) and c.get_last_error():
        raise c.WinError(c.get_last_error())
    return found


def ready(log, trace):
    if not events(log, 'ISOLATED_DIALOG') or not trace.exists():
        return False
    return 'EVENT_UI_REGISTRY' in trace.read_text(errors='replace', encoding='utf-8')


def nested_main_window(exe, outer_name, rights):
    names = []
    visitor = c.WINFUNCTYPE(w.BOOL, w.LPWSTR, w.LPARAM)
    enum = bind(user, 'EnumDesktopsW', w.BOOL, w.HANDLE, visitor, w.LPARAM)
    station = bind(user, 'GetProcessWindowStation', w.HANDLE)
    def collect(name, unused):
        if name == outer_name or name.startswith('MMS_Isolated_'):
            names.append(name)
        return True
    if not enum(station(), visitor(collect), 0):
        raise c.WinError(c.get_last_error())
    image = bind(kernel, 'QueryFullProcessImageNameW', w.BOOL, w.HANDLE, w.DWORD, w.LPWSTR, c.POINTER(w.DWORD))
    for name in names:
        desktop = open_desktop(name, 0, False, rights)
        if not desktop:
            continue
        with handle(desktop, close_desktop):
            for pid, tid, hwnd, cls in owned_windows(desktop, None):
                if cls != 'Polygon Movie Maker':
                    continue
                process = open_process(0x1000, False, pid)
                if not process:
                    continue
                with handle(process, close):
                    path = c.create_unicode_buffer(32768)
                    size = w.DWORD(len(path))
                    if image(process, 0, path, c.byref(size)) and Path(path.value) == exe:
                        return pid, name


def run(args):
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    exe = Path(shutil.copy2(args.exe, root / 'MikuMikuStudio.exe'))
    if '--test-desktop='.encode('utf-16le') not in exe.read_bytes():
        raise ValueError('The executable must implement the isolated launcher.')
    shutil.copytree(args.data, root / 'data')
    install(root, args.plugin)
    if args.legacy_observer:
        package = root / 'PLUGINS/LEGACY/reset-observer'
        package.mkdir(parents=True)
        shutil.copy2(args.legacy_observer, package / 'observer.dll')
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
        for operation in (('nested-cancel',) if args.nested_only else ('close', 'cancel', 'invalid', 'nested-cancel')):
            current = report['current'] = dict(operation=operation, phase='launch')
            log = root / (operation + '-plugin.log')
            trace = root / (operation + '-trace.log')
            env = dict(isolated_env(root), MMS_TEST_ISOLATED_DIALOG='1',
                       MMS_ABI_PROBE_LOG=str(log), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
            command = [str(exe), '--test-ui=isolated', '--dx9']
            observer_log = root / (operation + '-observer.log')
            if args.legacy_observer:
                env['MMS_EFFECT_FIXTURE_TRACE'] = str(observer_log)
            if operation == 'invalid':
                command.append('--test-desktop=unrelated-test-desktop')
            with ExitStack() as resources:
                if operation == 'nested-cancel':
                    outer_name = 'MMS_ProbeOuter_' + uuid.uuid4().hex
                    create = bind(user, 'CreateDesktopW', w.HANDLE, w.LPCWSTR, c.c_void_p,
                                  c.c_void_p, w.DWORD, w.DWORD, c.c_void_p)
                    outer = resources.enter_context(handle(create(outer_name, None, None, 0, 0x10000000, None), close_desktop))
                    assert identity(outer) == (outer_name, False)
                    current['outerDesktop'] = outer_name
                    output = resources.enter_context((root / 'nested-process.log').open('wb'))
                    parent = PrivateProcess(command, root, outer_name, output, output, env=env, windowless_launcher=True)
                    resources.callback(parent.close)
                else:
                    parent = resources.enter_context(subprocess.Popen(command, cwd=root, env=env, startupinfo=startup,
                                      stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                      stderr=subprocess.DEVNULL))
                try:
                    current['launcher'] = parent.pid
                    if operation == 'nested-cancel':
                        deadline = time.monotonic() + 45
                        match = nested_main_window(exe, outer_name, rights)
                        while not match and time.monotonic() < deadline and parent.poll() is None:
                            time.sleep(.05)
                            match = nested_main_window(exe, outer_name, rights)
                        assert match, 'Nested main window missing'
                        pid, name = match
                        current.update(child=pid, desktop=name)
                        assert pid != parent.pid and name != outer_name
                        assert not owned_windows(interactive, {pid, parent.pid})
                        with handle(open_process(0x101000, False, pid), close) as child:
                            parent.kill()
                            parent.wait(15)
                            assert wait(child, 15000) == 0
                        evidence.append(dict(current, inputWindows=0))
                        continue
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
                            for reset_index in range(2 if args.device_reset else 0):
                                before = trace.stat().st_size
                                observer_offset = observer_log.stat().st_size if observer_log.exists() else 0
                                if not post(hwnd, 0x111, 290, 0):
                                    raise c.WinError(c.get_last_error())
                                deadline = time.monotonic() + 30
                                while True:
                                    tail = trace.read_bytes()[before:].decode('utf-8', errors='replace')
                                    resets = [line for line in tail.splitlines() if 'DEVICE_RESET size=' in line]
                                    if resets:
                                        assert 'hr=0x00000000' in resets[0], resets
                                        client = 'org.example.sync-storage-a [1] '
                                        markers = [client + 'RENDER_LEASE_RELEASED', resets[0], client + 'EVENT_DEVICE_LOST',
                                                   client + 'EVENT_DEVICE_RESTORED', client + 'RENDER_LEASE_ACQUIRED']
                                        if args.mme:
                                            bridge = 'LEGACY_MME OnLostDevice/Reset/OnResetDevice'
                                            assert tail.count(bridge) == 1, 'Expected one completed MME callback pair'
                                            markers.insert(1, bridge + ' device=0x00000000 effect=0x00000000')
                                        offsets = [tail.find(marker) for marker in markers]
                                        if all(offset >= 0 for offset in offsets):
                                            assert offsets == sorted(offsets), markers
                                            report['deviceReset'] = dict(result=resets[0], orderedEvents=markers)
                                            if args.legacy_observer:
                                                lines = observer_log.read_bytes()[observer_offset:].decode().splitlines()
                                                callbacks = [line.split('\t') for line in lines if line.startswith(('1100\t', '1101\t'))]
                                                dimensions = resets[0].split('size=', 1)[1].split()[0]
                                                assert [(row[0], row[1], row[3]) for row in callbacks] == [
                                                    ('1100', '00000000', dimensions), ('1101', '00000000', dimensions)], callbacks
                                                assert all(int(row[2]) == tid for row in callbacks), callbacks
                                                report['legacyObserverReset'] = [row[:3] + [name] for row, name in
                                                                                 zip(callbacks, ('Reset', 'PostReset'))]
                                            report.setdefault('deviceResetPasses', []).append(dict(
                                                iteration=reset_index + 1, result=resets[0], orderedEvents=markers,
                                                legacyCallbacks=callbacks if args.legacy_observer else []))
                                            break
                                    if parent.poll() is not None or time.monotonic() >= deadline:
                                        raise RuntimeError('Missing device reset after view command 290')
                                    time.sleep(.05)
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
    parser.add_argument('--nested-only', action='store_true', help='Exercise a launcher already on a private desktop.')
    parser.add_argument('--device-reset', action='store_true', help='Send view command 290 and verify a successful device reset before normal close.')
    parser.add_argument('--legacy-observer', type=Path, help='Verify manifest-free ABI 4 Reset and PostReset with --device-reset.')
    options = parser.parse_args()
    if options.legacy_observer and not options.device_reset:
        parser.error('--legacy-observer requires --device-reset')
    if options.device_reset and options.nested_only:
        parser.error('--device-reset requires the normal close case')
    run(options)
