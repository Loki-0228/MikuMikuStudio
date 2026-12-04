"""Test client for the public, read-only MMS legacy scene snapshot protocol."""
import ctypes
from bisect import bisect_right
from itertools import accumulate
import os
import struct
from ctypes import wintypes

MAGIC = 0x314D454D534D4D
ROOT_RVA = 0x1445F8
_user = ctypes.WinDLL("user32", use_last_error=True)
_kernel = ctypes.WinDLL("kernel32", use_last_error=True)
_user.RegisterWindowMessageW.argtypes = [wintypes.LPCWSTR]
_user.RegisterWindowMessageW.restype = wintypes.UINT
_message = _user.RegisterWindowMessageW("MikuMikuStudio.LegacyMemory.v1")
_user.SendMessageTimeoutW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM,
                                    wintypes.LPARAM, wintypes.UINT, wintypes.UINT,
                                    ctypes.POINTER(ctypes.c_size_t)]
_user.SendMessageTimeoutW.restype = wintypes.LPARAM
_user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
_kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
_kernel.OpenProcess.restype = wintypes.HANDLE
_kernel.CloseHandle.argtypes = [wintypes.HANDLE]
_kernel.ReadProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p,
                                    ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
_kernel.ReadProcessMemory.restype = wintypes.BOOL


def _send(hwnd, command, argument=0):
    result = ctypes.c_size_t()
    if not _message or not _user.SendMessageTimeoutW(hwnd, _message, command, argument,
                                                   0x22, 10000, ctypes.byref(result)):
        raise RuntimeError("MMS compatibility interface is not responding.")
    return result.value


def available(hwnd):
    return _send(hwnd, 0) == MAGIC


class Snapshot:
    def __init__(self, target, *, geometry=False):
        self.hwnd = target.hwnd
        self.handle = None
        self.descriptor = 0
        owner = wintypes.DWORD()
        _user.GetWindowThreadProcessId(target.hwnd, ctypes.byref(owner))
        if owner.value != target.pid or ctypes.sizeof(ctypes.c_void_p) != 8:
            raise RuntimeError("MMS window identity or Python architecture changed.")
        self.handle = _kernel.OpenProcess(0x0410, False, target.pid)
        if not self.handle:
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            self.descriptor = _send(self.hwnd, 3 if geometry else 1, os.getpid())
            if not self.descriptor:
                raise RuntimeError("MMS is busy or could not capture the motion. Retry when editing has finished.")
            values = struct.unpack("<QIIQQQQII", self._raw(self.descriptor, 56))
            magic, size, version, self.generation, self.revision, anchor, ranges, count, pointer_size = values
            if (magic, version, pointer_size) != (MAGIC, 1, 8) or size < 56 or not 1 <= count <= 262144:
                raise RuntimeError("Unsupported MMS scene-memory contract.")
            self.ranges = list(struct.iter_unpack("<QQ", self._raw(ranges, count * 16)))
            if any(not 0x10000 <= start < 0x800000000000 or not 0 < size <= 128 * 1024 * 1024
                   or start + size >= 0x800000000000 for start, size in self.ranges):
                raise RuntimeError("Invalid MMS snapshot ranges.")
            ordered = sorted(self.ranges)
            self._starts = [start for start, length in ordered]
            self._ends = list(accumulate((start + length for start, length in ordered), max))
            self.base = anchor - ROOT_RVA
            root, = struct.unpack("<Q", self.read(anchor, 8))
            self.read(root, 677344)
        except BaseException:
            self.close()
            raise

    def _raw(self, address, size):
        if not self.handle or not 0x10000 <= address < 0x800000000000 or not 0 < size <= 128 * 1024 * 1024:
            raise RuntimeError("Invalid MMS snapshot read.")
        buffer = ctypes.create_string_buffer(size)
        count = ctypes.c_size_t()
        if not _kernel.ReadProcessMemory(self.handle, address, buffer, size, ctypes.byref(count)) or count.value != size:
            raise RuntimeError("MMS closed or the snapshot is no longer available.")
        return buffer.raw

    def read(self, address, size):
        index = bisect_right(self._starts, address) - 1
        if not self.handle or size <= 0 or index < 0 or address + size > self._ends[index]:
            raise RuntimeError("Read is outside the MMS snapshot's published ranges.")
        return self._raw(address, size)

    def close(self):
        descriptor, self.descriptor = self.descriptor, 0
        try:
            if descriptor:
                return _send(self.hwnd, 2, descriptor) == 1
            return True
        except (OSError, RuntimeError):
            return False
        finally:
            if self.handle:
                _kernel.CloseHandle(self.handle)
                self.handle = None


def open_snapshot(target, *, geometry=False):
    return Snapshot(target, geometry=geometry) if available(target.hwnd) else None
