"""Launch and address Windows GUI test children on a named Windows desktop."""
import ctypes as c
from ctypes import wintypes as w
from contextlib import contextmanager
import _winapi
import msvcrt
import os
from pathlib import Path
import subprocess
import time
import uuid


def thread_desktop_name():
    user = c.WinDLL('user32', use_last_error=True)
    user.GetThreadDesktop.restype = w.HANDLE
    user.GetUserObjectInformationW.argtypes = [w.HANDLE, c.c_int, c.c_void_p, w.DWORD, c.c_void_p]
    name = c.create_unicode_buffer(256)
    handle = user.GetThreadDesktop(c.windll.kernel32.GetCurrentThreadId())
    if not user.GetUserObjectInformationW(handle, 2, name, c.sizeof(name), None):
        raise c.WinError(c.get_last_error())
    return name.value


@contextmanager
def private_desktop():
    output = os.environ.get('MMS_TEST_TEXT_SERVICE_DIR')
    if output:
        from private_text_service import text_service_desktop
        session = text_service_desktop(Path(output) / uuid.uuid4().hex)
    else:
        session = _runner_desktop()
    with session as name:
        yield name


@contextmanager
def _runner_desktop():
    """Bind only this runner thread. The desktop is never selected for input."""
    user = c.WinDLL('user32', use_last_error=True)
    user.CreateDesktopW.argtypes = [w.LPCWSTR, c.c_void_p, c.c_void_p, w.DWORD, w.DWORD, c.c_void_p]
    user.CreateDesktopW.restype = w.HANDLE
    user.GetThreadDesktop.argtypes = [w.DWORD]
    user.GetThreadDesktop.restype = w.HANDLE
    user.SetThreadDesktop.argtypes = user.CloseDesktop.argtypes = [w.HANDLE]
    original = user.GetThreadDesktop(c.windll.kernel32.GetCurrentThreadId())
    name = 'MMS_GuiTest_' + uuid.uuid4().hex
    desktop = user.CreateDesktopW(name, None, None, 0, 0x10000000, None)
    if not desktop:
        raise c.WinError(c.get_last_error())
    try:
        if not original or not user.SetThreadDesktop(desktop):
            raise c.WinError(c.get_last_error())
        try:
            yield name
        finally:
            if not user.SetThreadDesktop(original):
                raise c.WinError(c.get_last_error())
    finally:
        user.CloseDesktop(desktop)


@contextmanager
def gui_test_host(command, directory, desktop_name, env, log, *, allow_windowless_exit=False):
    """Start on the requested desktop, verify the GUI thread and clean up this PID."""
    with Path(log).open('wb') as output:
        child = PrivateProcess(command, directory, desktop_name, output, output, env=env,
                               allow_windowless_exit=allow_windowless_exit)
        try:
            yield child
        finally:
            if child.poll() is None:
                child.kill()
                child.wait(10)
            child.close()


class PrivateProcess:
    """Run a child with only the selected desktop and its redirected standard handles."""
    def __init__(self, command, directory, desktop_name, stdout, stderr, *, env=None, allow_windowless_exit=False,
                 windowless_launcher=False, job=None):
        kernel = c.WinDLL('kernel32', use_last_error=True)
        def api(name, result, *params):
            fn = getattr(kernel, name); fn.restype = result; fn.argtypes = params; return fn
        class Startup(c.Structure):
            _fields_ = [('cb',w.DWORD),('reserved',w.LPWSTR),('desktop',w.LPWSTR),('title',w.LPWSTR),
                        ('x',w.DWORD),('y',w.DWORD),('width',w.DWORD),('height',w.DWORD),
                        ('chars_x',w.DWORD),('chars_y',w.DWORD),('fill',w.DWORD),('flags',w.DWORD),
                        ('show',w.WORD),('reserved_size',w.WORD),('reserved_data',c.c_void_p),
                        ('stdin',w.HANDLE),('stdout',w.HANDLE),('stderr',w.HANDLE)]
        class Information(c.Structure):
            _fields_ = [('process',w.HANDLE),('thread',w.HANDLE),('pid',w.DWORD),('tid',w.DWORD)]
        class ExtendedStartup(c.Structure):
            _fields_ = [('startup', Startup), ('attributes', c.c_void_p)]
        create = api('CreateProcessW',w.BOOL,w.LPCWSTR,w.LPWSTR,c.c_void_p,c.c_void_p,w.BOOL,
                     w.DWORD,c.c_void_p,w.LPCWSTR,c.POINTER(ExtendedStartup),c.POINTER(Information))
        initialize = api('InitializeProcThreadAttributeList', w.BOOL, c.c_void_p, w.DWORD, w.DWORD, c.POINTER(c.c_size_t))
        update = api('UpdateProcThreadAttribute', w.BOOL, c.c_void_p, w.DWORD, c.c_size_t, c.c_void_p,
                     c.c_size_t, c.c_void_p, c.c_void_p)
        delete = api('DeleteProcThreadAttributeList', None, c.c_void_p)
        self._close=api('CloseHandle',w.BOOL,w.HANDLE)
        self._wait=api('WaitForSingleObject',w.DWORD,w.HANDLE,w.DWORD)
        self._exit=api('GetExitCodeProcess',w.BOOL,w.HANDLE,c.POINTER(w.DWORD))
        self._terminate=api('TerminateProcess',w.BOOL,w.HANDLE,w.UINT)
        user = c.WinDLL('user32', use_last_error=True)
        user.OpenDesktopW.restype = w.HANDLE
        user.OpenDesktopW.argtypes = [w.LPCWSTR, w.DWORD, w.BOOL, w.DWORD]
        user.GetUserObjectInformationW.argtypes = [w.HANDLE, c.c_int, c.c_void_p, w.DWORD, c.c_void_p]
        user.CloseDesktop.argtypes = [w.HANDLE]
        start = ExtendedStartup()
        start.startup.cb = c.sizeof(start)
        # An explicit empty string selects inherited desktop handles. NULL
        # inherits the parent's startup desktop; a name takes a different
        # USER32 initialization path on Windows.
        start.startup.desktop = ''
        start.startup.flags = 0x101  # STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW
        info=Information(); self.command=command; self.handle=None; self.returncode=None
        with open(os.devnull,'rb') as stdin:
            desktop = user.OpenDesktopW(desktop_name, 0, True, 0x02000000)  # MAXIMUM_ALLOWED
            if not desktop:
                raise c.WinError(c.get_last_error())
            std_handles = []
            try:
                if '--test-ui=isolated' in command or allow_windowless_exit:
                    receives_input = w.BOOL(True)
                    if not user.GetUserObjectInformationW(desktop, 6, c.byref(receives_input),
                                                          c.sizeof(receives_input), None):
                        raise c.WinError(c.get_last_error())
                    if receives_input.value or desktop_name.lower() in ('default', 'winlogon', 'screen-saver'):
                        raise ValueError('An isolated GUI test requires a non-input desktop')
                    if allow_windowless_exit and thread_desktop_name() != desktop_name:
                        raise ValueError('Windowless verification requires a runner on the requested desktop')
                if '--test-ui=isolated' in command:
                    # STARTF_USESHOWWINDOW + SW_HIDE can hide the first plugin
                    # dialog even on its own thread, before the main window is placed.
                    start.startup.flags = 0x100  # STARTF_USESTDHANDLES
                process = _winapi.GetCurrentProcess()
                for f in (stdin, stdout, stderr):
                    handle = _winapi.DuplicateHandle(process, msvcrt.get_osfhandle(f.fileno()),
                                                     process, 0, True, _winapi.DUPLICATE_SAME_ACCESS)
                    std_handles.append(handle)
                start.startup.stdin, start.startup.stdout, start.startup.stderr = std_handles
                selected = (w.HANDLE * 4)(desktop, *std_handles)
                size = c.c_size_t()
                attribute_count = 2 if job is not None else 1
                initialize(None, attribute_count, 0, c.byref(size))
                attributes = c.create_string_buffer(size.value)
                if not initialize(attributes, attribute_count, 0, c.byref(size)):
                    raise c.WinError(c.get_last_error())
                start.attributes = c.addressof(attributes)
                if not update(attributes, 0, 0x20002, selected, c.sizeof(selected), None, None):
                    raise c.WinError(c.get_last_error())
                if job is not None:
                    # Assign the helper during creation, before it can run or start children.
                    jobs = (w.HANDLE * 1)(int(job))
                    if not update(attributes, 0, 0x2000D, jobs, c.sizeof(jobs), None, None):
                        raise c.WinError(c.get_last_error())
                line=c.create_unicode_buffer(subprocess.list2cmdline(command))
                block = None
                if env is not None:
                    pairs = sorted(env.items(), key=lambda pair: pair[0].upper())
                    block = c.create_unicode_buffer(''.join(f'{k}={v}\0' for k, v in pairs) + '\0')
                if not create(command[0],line,None,None,True,subprocess.CREATE_NO_WINDOW | 0x400 | 0x80000,
                              block,str(directory),c.byref(start),c.byref(info)):
                    raise c.WinError(c.get_last_error())
            finally:
                if start.attributes: delete(start.attributes)
                for h in std_handles: self._close(h)
                user.CloseDesktop(desktop)
        self.handle=info.process;self.pid=info.pid;self.tid=info.tid;self._close(info.thread)
        self.actual_desktop=None
        if windowless_launcher:
            return  # The launcher has no main window. Its child's plugin reports the desktop.
        user=c.WinDLL('user32',use_last_error=True)
        open_desktop=user.OpenDesktopW;open_desktop.restype=w.HANDLE
        open_desktop.argtypes=[w.LPCWSTR,w.DWORD,w.BOOL,w.DWORD]
        close_desktop=user.CloseDesktop;close_desktop.restype=w.BOOL;close_desktop.argtypes=[w.HANDLE]
        callback=c.WINFUNCTYPE(w.BOOL,w.HWND,w.LPARAM)
        enumerate_desktop=user.EnumDesktopWindows;enumerate_desktop.restype=w.BOOL
        enumerate_desktop.argtypes=[w.HANDLE,callback,w.LPARAM]
        window_pid=user.GetWindowThreadProcessId;window_pid.restype=w.DWORD
        window_pid.argtypes=[w.HWND,c.POINTER(w.DWORD)]
        query=user.GetUserObjectInformationW;query.restype=w.BOOL
        query.argtypes=[w.HANDLE,c.c_int,c.c_void_p,w.DWORD,c.POINTER(w.DWORD)]
        name=c.create_unicode_buffer(256);needed=w.DWORD()
        observed_desktop=open_desktop(desktop_name,0,False,0x41)
        ready=time.monotonic()+15
        @callback
        def observe_window(hwnd,_):
            pid=w.DWORD();tid=window_pid(hwnd,c.byref(pid))
            if pid.value==self.pid and tid==self.tid: self.actual_desktop=name.value
            return True
        try:
            if observed_desktop and query(observed_desktop,2,name,c.sizeof(name),c.byref(needed)):
                while time.monotonic()<ready and self.poll() is None:
                    enumerate_desktop(observed_desktop,observe_window,0)
                    if self.actual_desktop: break
                    time.sleep(.01)
        finally:
            if observed_desktop: close_desktop(observed_desktop)
        if self.actual_desktop is None and allow_windowless_exit and self.poll() is not None:
            return  # No GUI thread was observed; the caller must verify the exit and its diagnostic.
        if self.actual_desktop != desktop_name:
            failure={'desktop':self.actual_desktop,'pid':self.pid,'exit':self.poll(),'win32_error':c.get_last_error()}
            self.kill();self.wait(5);self.close()
            raise RuntimeError('Child desktop was not verified: '+repr(failure))

    def poll(self):
        if self.returncode is None and self._wait(self.handle,0)==0:
            code=w.DWORD()
            if not self._exit(self.handle,c.byref(code)): raise c.WinError(c.get_last_error())
            self.returncode=code.value
        return self.returncode

    def wait(self, timeout):
        # The test driver shares the child's desktop and has a USER32 queue.
        # Service synchronous messages while waiting for the child to close.
        user = c.WinDLL('user32', use_last_error=True)
        wait = user.MsgWaitForMultipleObjectsEx
        wait.argtypes = [w.DWORD, c.POINTER(w.HANDLE), w.DWORD, w.DWORD, w.DWORD]
        wait.restype = w.DWORD
        peek = user.PeekMessageW
        peek.argtypes = [c.POINTER(w.MSG), w.HWND, w.UINT, w.UINT, w.UINT]
        handle, message = w.HANDLE(self.handle), w.MSG()
        deadline = time.monotonic() + timeout
        while True:
            remaining = max(0, int((deadline - time.monotonic()) * 1000))
            state = wait(1, c.byref(handle), remaining, 0x40, 0x4)  # QS_SENDMESSAGE, MWMO_INPUTAVAILABLE
            if state == 0:
                return self.poll()
            if state == 258 or (state == 1 and time.monotonic() >= deadline):
                raise subprocess.TimeoutExpired(self.command, timeout)
            if state != 1:
                raise c.WinError(c.get_last_error())
            peek(c.byref(message), None, 0, 0, 0x400000)  # PM_QS_SENDMESSAGE | PM_NOREMOVE

    def kill(self):
        if self.poll() is None and not self._terminate(self.handle,1): raise c.WinError(c.get_last_error())

    def close(self):
        if self.handle: self._close(self.handle);self.handle=None
