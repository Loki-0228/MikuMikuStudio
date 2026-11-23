"""Launch and address Windows GUI test children on a named Windows desktop."""
import ctypes as c
from ctypes import wintypes as w
from contextlib import contextmanager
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
def gui_test_host(command, directory, desktop_name, env, log):
    """Start hidden, verify the child's GUI thread and clean up this PID."""
    with Path(log).open('wb') as output:
        child = PrivateProcess(command, directory, desktop_name, output, output, env=env)
        try:
            yield child
        finally:
            if child.poll() is None:
                child.kill()
                child.wait(10)
            child.close()


class PrivateProcess:
    """CreateProcessW is required: subprocess.STARTUPINFO ignores lpDesktop."""
    def __init__(self, command, directory, desktop_name, stdout, stderr, *, env=None):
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
        create = api('CreateProcessW',w.BOOL,w.LPCWSTR,w.LPWSTR,c.c_void_p,c.c_void_p,w.BOOL,
                     w.DWORD,c.c_void_p,w.LPCWSTR,c.POINTER(Startup),c.POINTER(Information))
        self._close=api('CloseHandle',w.BOOL,w.HANDLE)
        self._wait=api('WaitForSingleObject',w.DWORD,w.HANDLE,w.DWORD)
        self._exit=api('GetExitCodeProcess',w.BOOL,w.HANDLE,c.POINTER(w.DWORD))
        self._terminate=api('TerminateProcess',w.BOOL,w.HANDLE,w.UINT)
        user = c.WinDLL('user32', use_last_error=True)
        user.GetProcessWindowStation.restype = w.HANDLE
        user.GetUserObjectInformationW.argtypes = [w.HANDLE,c.c_int,c.c_void_p,w.DWORD,c.POINTER(w.DWORD)]
        station = c.create_unicode_buffer(256)
        needed = w.DWORD()
        if not user.GetUserObjectInformationW(user.GetProcessWindowStation(),2,station,c.sizeof(station),c.byref(needed)):
            raise c.WinError(c.get_last_error())
        start=Startup();start.cb=c.sizeof(start);start.desktop=station.value+'\\'+desktop_name;start.flags=0x101
        info=Information(); self.command=command; self.handle=None; self.returncode=None
        with open(os.devnull,'rb') as stdin:
            handles=[msvcrt.get_osfhandle(f.fileno()) for f in (stdin,stdout,stderr)]
            old=[os.get_handle_inheritable(h) for h in handles]
            try:
                for h in handles: os.set_handle_inheritable(h,True)
                start.stdin,start.stdout,start.stderr=handles
                line=c.create_unicode_buffer(subprocess.list2cmdline(command))
                block = None
                if env is not None:
                    pairs = sorted(env.items(), key=lambda pair: pair[0].upper())
                    block = c.create_unicode_buffer(''.join(f'{k}={v}\0' for k, v in pairs) + '\0')
                if not create(command[0],line,None,None,True,subprocess.CREATE_NO_WINDOW | 0x400,
                              block,str(directory),c.byref(start),c.byref(info)):
                    raise c.WinError(c.get_last_error())
            finally:
                for h,state in zip(handles,old): os.set_handle_inheritable(h,state)
        self.handle=info.process;self.pid=info.pid;self.tid=info.tid;self._close(info.thread)
        self.actual_desktop=None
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
        ready=time.monotonic()+5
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
        state=self._wait(self.handle,int(timeout*1000))
        if state==258: raise subprocess.TimeoutExpired(self.command,timeout)
        if state!=0: raise c.WinError(c.get_last_error())
        return self.poll()

    def kill(self):
        if self.poll() is None and not self._terminate(self.handle,1): raise c.WinError(c.get_last_error())

    def close(self):
        if self.handle: self._close(self.handle);self.handle=None
