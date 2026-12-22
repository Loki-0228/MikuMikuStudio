"""Own the Windows text services monitor for one non-input GUI test desktop."""
from contextlib import contextmanager
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import subprocess
import sys
import time

from private_ui_desktop import PrivateProcess, _runner_desktop, thread_desktop_name


def run_monitor(desktop, directory):
    user = c.WinDLL('user32', use_last_error=True)
    user.GetThreadDesktop.restype = w.HANDLE
    user.GetUserObjectInformationW.argtypes = [w.HANDLE, c.c_int, c.c_void_p, w.DWORD, c.c_void_p]
    tid = c.windll.kernel32.GetCurrentThreadId()
    current = user.GetThreadDesktop(tid)
    active = w.BOOL(True)
    if not user.GetUserObjectInformationW(current, 6, c.byref(active), c.sizeof(active), None):
        raise c.WinError(c.get_last_error())
    if active.value or thread_desktop_name() != desktop:
        raise RuntimeError('Text services require the requested non-input desktop')

    monitor = c.WinDLL('msctfmonitor.dll', winmode=0x800)  # LOAD_LIBRARY_SEARCH_SYSTEM32
    # ILMCM_CHECKLAYOUTANDTIPENABLED | ILMCM_LANGUAGEBAROFF
    hr = monitor.InitLocalMsCtfMonitor(3)
    if hr != 0:
        raise RuntimeError(f'InitLocalMsCtfMonitor returned {hr:#x}')
    try:
        payload = dict(desktop=desktop, input=False, pid=os.getpid(), tid=tid, init=hr)
        pending = directory / 'ready.tmp'
        pending.write_text(json.dumps(payload), encoding='utf8')
        pending.replace(directory / 'ready.json')
        message = w.MSG()
        while not (directory / 'stop').exists():
            while user.PeekMessageW(c.byref(message), None, 0, 0, 1):
                user.TranslateMessage(c.byref(message))
                user.DispatchMessageW(c.byref(message))
            time.sleep(.02)
    finally:
        print('UninitLocalMsCtfMonitor begin', flush=True)
        hr = monitor.UninitLocalMsCtfMonitor()
        print(f'UninitLocalMsCtfMonitor returned {hr:#x}', flush=True)
        if hr != 0:
            raise RuntimeError(f'UninitLocalMsCtfMonitor returned {hr:#x}')


@contextmanager
def _monitor(desktop, directory, report):
    import win32job as jobs

    job = jobs.CreateJobObject(None, '')
    try:
        limits = jobs.QueryInformationJobObject(job, jobs.JobObjectExtendedLimitInformation)
        limits['BasicLimitInformation']['LimitFlags'] |= jobs.JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        jobs.SetInformationJobObject(job, jobs.JobObjectExtendedLimitInformation, limits)
        command = [sys.executable, str(Path(__file__).resolve()), desktop, str(directory)]
        with (directory / 'monitor.log').open('wb') as stream:
            proc = PrivateProcess(command, directory, desktop, stream, stream, env=os.environ,
                                  allow_windowless_exit=True, windowless_launcher=True, job=job)
            try:
                report['helper_pid'] = proc.pid
                if not jobs.IsProcessInJob(proc.handle, job):
                    raise RuntimeError('Monitor started outside its private job')
                ready = directory / 'ready.json'
                deadline = time.monotonic() + 15
                # A Windows rename can expose the new name briefly before
                # the producer closes its delete-sharing handle.
                while True:
                    try:
                        receipt = ready.read_text(encoding='utf8')
                        break
                    except (FileNotFoundError, PermissionError):
                        if proc.poll() is not None or time.monotonic() >= deadline:
                            raise RuntimeError(f'Monitor failed to start (exit {proc.poll()})')
                        time.sleep(.02)
                report['ready'] = json.loads(receipt)
                if report['ready'] != dict(desktop=desktop, input=False, pid=proc.pid, tid=proc.tid, init=0):
                    raise RuntimeError('Monitor ready receipt differs from the launched process')
                yield
            finally:
                original_error = sys.exc_info()[1]
                try:
                    if proc.poll() is not None:
                        raise RuntimeError(f'Monitor exited before stop (exit {proc.returncode})')
                    (directory / 'stop').touch()
                    report['job_stop_requested'] = False
                    try:
                        report['helper_exit'] = proc.wait(2)
                    except subprocess.TimeoutExpired:
                        report['job_stop_requested'] = True
                        jobs.TerminateJobObject(job, 1223)  # ERROR_CANCELLED
                        report['helper_exit'] = proc.wait(10)
                    if report['helper_exit'] == 0:
                        report['helper_stop'] = 'graceful'
                    elif report['job_stop_requested'] and report['helper_exit'] == 1223:
                        report['helper_stop'] = 'job_termination'
                    else:
                        raise RuntimeError(f"Monitor shutdown failed (exit {report['helper_exit']})")
                    deadline = time.monotonic() + 5
                    while jobs.QueryInformationJobObject(job, jobs.JobObjectBasicProcessIdList):
                        if time.monotonic() >= deadline:
                            raise RuntimeError('Private monitor job still has live processes')
                        time.sleep(.02)
                    report['remaining_job_pids'] = []
                except Exception as cleanup_error:
                    report['cleanup_error'] = repr(cleanup_error)
                    if original_error is None:
                        raise
                finally:
                    proc.close()
    finally:
        job.Close()


@contextmanager
def text_service_desktop(output):
    """Create an isolated desktop whose monitor lives in a dedicated helper job.

    The caller retains responsibility for waiting for each GUI host's normal exit.
    The job contains only the text service helper and any children it creates.
    """
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {}
    try:
        with _runner_desktop() as desktop:
            report['desktop'] = desktop
            with _monitor(desktop, output, report):
                yield desktop
    finally:
        if 'desktop' in report:
            user = c.WinDLL('user32', use_last_error=True)
            user.OpenDesktopW.argtypes = [w.LPCWSTR, w.DWORD, w.BOOL, w.DWORD]
            user.OpenDesktopW.restype = w.HANDLE
            user.CloseDesktop.argtypes = [w.HANDLE]
            deadline = time.monotonic() + 5
            while True:
                handle = user.OpenDesktopW(report['desktop'], 0, False, 1)  # DESKTOP_READOBJECTS
                if not handle:
                    report['desktop_open_error'] = c.get_last_error()
                    break
                user.CloseDesktop(handle)
                if time.monotonic() >= deadline:
                    break
                time.sleep(.05)
            report['desktop_released'] = report.get('desktop_open_error') == 2  # ERROR_FILE_NOT_FOUND
        (output / 'session.json').write_text(json.dumps(report, indent=2), encoding='utf8')
        if 'desktop' in report and not report['desktop_released'] and sys.exc_info()[1] is None:
            raise RuntimeError('Private text-service desktop release could not be verified')


if __name__ == '__main__':
    run_monitor(sys.argv[1], Path(sys.argv[2]))
