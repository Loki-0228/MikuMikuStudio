"""Record the reference HookEffect ABI in an isolated process without an MMD host.

Only synthetic COM vtables are supplied. Sentinel function addresses are never
called. This checks table mutation/return values, not real D3DX method dispatch,
plugin unloading, or concurrent calls. Run each provider in a fresh process:
the reference caches its first original function per exported HookEffect API.
"""
import argparse
import ctypes as c
import hashlib
import json
from pathlib import Path
import re

import capstone
import pefile


def inspect(provider, header, output):
    output.mkdir(parents=True, exist_ok=False)
    data = provider.read_bytes()
    pe = pefile.PE(data=data)
    assert pe.FILE_HEADER.Machine == 0x8664, 'x64 provider required'
    names = re.findall(r'MMD_DLL_FUNC_API HookEffect\w+PF (HookEffect\w+)\(',
                       header.read_text(encoding='utf-8-sig'))
    assert len(names) == 79 and len(set(names)) == 79
    exported = {e.name.decode(): e.address for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
    ranges = {e.struct.BeginAddress: e.struct.EndAddress for e in pe.DIRECTORY_ENTRY_EXCEPTION}
    decoder = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    exports, assembly = [], []
    for slot, name in enumerate(names):
        matches = [(symbol, rva) for symbol, rva in exported.items()
                   if symbol.startswith('?' + name + '@mmp@@')]
        assert len(matches) == 1, (name, matches)
        symbol, rva = matches[0]
        exports.append(dict(name=name, slot=slot, symbol=symbol, rva=rva))
        end = ranges.get(rva)
        assembly.append(f'\n{name} slot={slot} RVA={rva:#x}')
        if end is None:
            assembly.append('No unwind range; no guessed function boundary.')
        else:
            for instruction in decoder.disasm(pe.get_data(rva, end-rva), pe.OPTIONAL_HEADER.ImageBase+rva):
                assembly.append(f'{instruction.address:016x} {instruction.mnemonic:12} {instruction.op_str}')
    (output / 'exports.json').write_text(json.dumps(exports, indent=2), encoding='utf-8')
    (output / 'functions.asm').write_text('\n'.join(assembly), encoding='utf-8')

    kernel = c.WinDLL('kernel32', use_last_error=True)
    kernel.SetErrorMode(0x8003)
    kernel.VirtualProtect.argtypes = [c.c_void_p, c.c_size_t, c.c_uint, c.POINTER(c.c_uint)]
    kernel.CreateFileW.argtypes = [c.c_wchar_p, c.c_uint, c.c_uint, c.c_void_p, c.c_uint, c.c_uint, c.c_void_p]
    kernel.CreateFileW.restype = c.c_void_p
    kernel.CreateFileMappingW.argtypes = [c.c_void_p, c.c_void_p, c.c_uint, c.c_uint, c.c_uint, c.c_wchar_p]
    kernel.CreateFileMappingW.restype = c.c_void_p
    kernel.MapViewOfFile.argtypes = [c.c_void_p, c.c_uint, c.c_uint, c.c_uint, c.c_size_t]
    kernel.MapViewOfFile.restype = c.c_void_p
    kernel.UnmapViewOfFile.argtypes = [c.c_void_p]
    kernel.CloseHandle.argtypes = [c.c_void_p]
    class MemoryInfo(c.Structure):
        _fields_ = [('base', c.c_void_p), ('allocation', c.c_void_p),
                    ('allocation_protect', c.c_uint), ('region_size', c.c_size_t),
                    ('state', c.c_uint), ('protect', c.c_uint), ('kind', c.c_uint)]
    kernel.VirtualQuery.argtypes = [c.c_void_p, c.POINTER(MemoryInfo), c.c_size_t]
    kernel.VirtualQuery.restype = c.c_size_t
    kernel.GetProcAddress.argtypes = [c.c_void_p, c.c_char_p]
    kernel.GetProcAddress.restype = c.c_void_p
    dll = c.WinDLL(str(provider))
    pages = []

    def table(base):
        file = kernel.CreateFileW(str(provider), 0x80000000, 7, None, 3, 0, None)
        if file == c.c_void_p(-1).value:
            raise c.WinError(c.get_last_error())
        try:
            mapping = kernel.CreateFileMappingW(file, None, 0x1000002, 0, 0, None)
            if not mapping:
                raise c.WinError(c.get_last_error())
            try:
                view = kernel.MapViewOfFile(mapping, 4, 0, 0, 0)
                if not view:
                    raise c.WinError(c.get_last_error())
            finally:
                kernel.CloseHandle(mapping)
        finally:
            kernel.CloseHandle(file)
        pages.append(view)
        section = next(s for s in pe.sections if s.Name.startswith(b'.rdata'))
        address = view + section.VirtualAddress
        old = c.c_uint()
        if not kernel.VirtualProtect(address, 79*8, 0x80, c.byref(old)):
            raise c.WinError(c.get_last_error())
        value = (c.c_void_p * 79).from_address(address)
        for slot in range(79):
            value[slot] = base + slot*16
        # Separate, non-executed SEC_IMAGE views supply read-only image pages.
        # Changes use copy-on-write and never modify the original file.
        if not kernel.VirtualProtect(address, 79*8, 2, c.byref(old)):
            raise c.WinError(c.get_last_error())
        return value

    results = []
    failure = None
    try:
        first, second = table(0x10000000), table(0x20000000)
        first_object = c.c_void_p(c.addressof(first))
        shared_object = c.c_void_p(c.addressof(first))
        second_object = c.c_void_p(c.addressof(second))
        for export in exports:
            slot = export['slot']
            print(f"checking {slot}: {export['name']}", flush=True)
            entry = kernel.GetProcAddress(dll._handle, export['symbol'].encode())
            assert entry
            hook = c.WINFUNCTYPE(c.c_void_p, c.c_void_p, c.c_void_p)(entry)
            original, other = first[slot], second[slot]
            before_first, before_second = list(first), list(second)
            replacement1, replacement2 = 0x30000000 + slot*16, 0x40000000 + slot*16
            returns = []
            returns.append(hook(c.byref(first_object), replacement1))
            assert first[slot] == replacement1 and second[slot] == other
            returns.append(hook(c.byref(shared_object), replacement2))
            assert first[slot] == replacement2
            returns.append(hook(c.byref(second_object), replacement1))
            assert second[slot] == replacement1
            returns.append(hook(c.byref(second_object), None))
            assert second[slot] is None
            assert returns == [original]*4, (export['name'], returns, original)
            hook(c.byref(first_object), original)
            hook(c.byref(second_object), other)
            assert list(first) == before_first and list(second) == before_second
            for value in (first, second):
                info = MemoryInfo()
                assert kernel.VirtualQuery(c.addressof(value), c.byref(info), c.sizeof(info))
                assert info.protect == 2 and info.kind == 0x1000000, (info.protect, info.kind)
            results.append(dict(**export, passed=True, original=original, returns=returns,
                                sharedTableMutation=True, distinctTableFirstReturn=True,
                                nullReplacementStored=True, unrelatedSlotsPreserved=True,
                                readOnlyImageProtectionRestored=True))
    except Exception as error:
        failure = repr(error)
        raise
    finally:
        for address in pages:
            kernel.UnmapViewOfFile(address)
        unchanged = provider.read_bytes() == data
        report = dict(passed=len(results) == 79 and unchanged and failure is None,
                      provider=str(provider), sha256=hashlib.sha256(data).hexdigest(),
                      headerSha256=hashlib.sha256(header.read_bytes()).hexdigest(),
                      originalFileUnchanged=unchanged, failure=failure, scope=__doc__, cases=results)
        (output / 'summary.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    assert report['passed']
    print(json.dumps(dict(passed=report['passed'], cases=len(results), report=str(output / 'summary.json'))))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--provider', type=Path, required=True)
    parser.add_argument('--header', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    inspect(args.provider.resolve(), args.header.resolve(), args.output.resolve())
