"""Compile embedded D3DX9 effects at build time, without creating a D3D device."""
import ctypes as ct
from functools import lru_cache
from hashlib import sha256
import os
from pathlib import Path
import tempfile


@lru_cache(maxsize=1)
def _system_directory():
    system = ct.create_unicode_buffer(32768)
    kernel = ct.WinDLL('kernel32', use_last_error=True)
    if not kernel.GetSystemDirectoryW(system, len(system)):
        raise ct.WinError(ct.get_last_error())
    return Path(system.value)


@lru_cache(maxsize=1)
def _compiler_id():
    # Include this script (compiler flags and cache format) and the system
    # compiler binaries. Resource packing runs separately even on cache hits.
    system = _system_directory()
    identity = sha256(bytes([ct.sizeof(ct.c_void_p)]))
    for path in (Path(__file__), system / 'd3dx9_43.dll', system / 'D3DCompiler_43.dll'):
        identity.update(sha256(path.read_bytes()).digest())
    return identity.digest()


def _store_effect(path, key, binary):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = tempfile.NamedTemporaryFile(dir=path.parent, delete=False)
    try:
        with tmp:
            tmp.write(sha256(key + binary).digest())
            tmp.write(binary)
        os.replace(tmp.name, path)
    finally:
        Path(tmp.name).unlink(missing_ok=True)


@lru_cache(maxsize=3)
def compile_effect(source, cache_dir=None, read_only=False):
    if cache_dir is None:
        return _compile_effect(source)
    try:
        key = sha256(_compiler_id() + source).digest()
    except OSError:
        return _compile_effect(source)
    path = Path(cache_dir) / (key.hex() + '.fxo')
    try:
        entry = path.read_bytes()
        binary = entry[32:]
        if binary and entry[:32] == sha256(key + binary).digest():
            return binary
    except OSError:
        pass
    binary = _compile_effect(source)
    if not read_only:
        try:
            _store_effect(path, key, binary)
        except OSError:
            pass  # A read-only or busy cache must not break the build.
    return binary


def _compile_effect(source):
    # Use the same compiler and flags as runtime effect creation. Never
    # load a project-local DLL during a build.
    dll = ct.WinDLL(str(_system_directory() / 'd3dx9_43.dll'))
    ptr = ct.c_void_p
    create = dll.D3DXCreateEffectCompiler
    create.argtypes = [ptr, ct.c_uint, ptr, ptr, ct.c_uint, ct.POINTER(ptr), ct.POINTER(ptr)]
    create.restype = ct.c_long

    def method(obj, slot, result, *args):
        table = ct.cast(obj, ct.POINTER(ct.POINTER(ptr))).contents
        return ct.WINFUNCTYPE(result, ptr, *args)(table[slot])

    def data(obj):
        address = method(obj, 3, ptr)(obj)
        size = method(obj, 4, ct.c_uint)(obj)
        return ct.string_at(address, size)

    compiler, errors, binary, compile_errors = ptr(), ptr(), ptr(), ptr()
    try:
        hr = create(source, len(source), None, None, 0, ct.byref(compiler), ct.byref(errors))
        if hr < 0:
            raise RuntimeError(data(errors).decode('utf-8', errors='replace') if errors else f'D3DX compiler: {hr:#x}')
        hr = method(compiler, 59, ct.c_long, ct.c_uint, ct.POINTER(ptr), ct.POINTER(ptr))(
            compiler, 0, ct.byref(binary), ct.byref(compile_errors))
        if hr < 0 or not binary:
            raise RuntimeError(data(compile_errors).decode('utf-8', errors='replace') if compile_errors else f'CompileEffect: {hr:#x}')
        return data(binary)
    finally:
        for obj in (compile_errors, binary, errors, compiler):
            if obj:
                method(obj, 2, ct.c_ulong)(obj)
