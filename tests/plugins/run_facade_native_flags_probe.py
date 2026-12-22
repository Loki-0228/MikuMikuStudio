"""Compare ordinary native and reference-header legacy flag readers on a private desktop.

Creates a fresh installation under this checkout's build directory. Source binaries
and the supplied project are read-only inputs; the runner never issues Save.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import time
import traceback
import uuid

import psutil

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
from legacy_mmd_cache import is_mme_generation
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name

u = c.WinDLL("user32", use_last_error=True)
k = c.WinDLL("kernel32", use_last_error=True)
ENUM = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
u.EnumWindows.argtypes = [ENUM, w.LPARAM]
u.EnumWindows.restype = w.BOOL
u.EnumChildWindows.argtypes = [w.HWND, ENUM, w.LPARAM]
u.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
u.GetWindowThreadProcessId.restype = w.DWORD
u.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
u.GetWindowTextLengthW.argtypes = [w.HWND]
u.GetWindowTextW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
u.GetDlgItem.argtypes = [w.HWND, c.c_int]
u.GetDlgItem.restype = w.HWND
u.GetWindow.argtypes = [w.HWND, w.UINT]
u.GetWindow.restype = w.HWND
u.IsWindow.argtypes = [w.HWND]
u.IsWindowVisible.argtypes = [w.HWND]
u.IsWindowEnabled.argtypes = [w.HWND]
u.FindWindowExW.argtypes = [w.HWND, w.HWND, w.LPCWSTR, w.LPCWSTR]
u.FindWindowExW.restype = w.HWND
u.GetPropW.argtypes = [w.HWND, w.LPCWSTR]
u.GetPropW.restype = w.HANDLE
u.RegisterWindowMessageW.argtypes = [w.LPCWSTR]
u.RegisterWindowMessageW.restype = w.UINT
u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
u.PostMessageW.restype = w.BOOL
u.SendMessageTimeoutW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM,
                                w.UINT, w.UINT, c.POINTER(c.c_size_t)]
u.SendMessageTimeoutW.restype = c.c_ssize_t
u.OpenDesktopW.argtypes = [w.LPCWSTR, w.DWORD, w.BOOL, w.DWORD]
u.OpenDesktopW.restype = w.HANDLE
u.CloseDesktop.argtypes = [w.HANDLE]
u.CloseDesktop.restype = w.BOOL
u.EnumDesktopWindows.argtypes = [w.HANDLE, ENUM, w.LPARAM]
u.EnumDesktopWindows.restype = w.BOOL
u.GetUserObjectInformationW.argtypes = [w.HANDLE, c.c_int, c.c_void_p,
                                      w.DWORD, c.POINTER(w.DWORD)]
u.GetUserObjectInformationW.restype = w.BOOL
k.GetCurrentThreadId.restype = w.DWORD

READ_MESSAGE = "MMS.NativeFlags.Read.v1"
NATIVE_CLASS = "MMS.NativeFlags.Probe"
LEGACY_PROPERTY = "MMS.NativeFlags.LegacyValue"
ALL_FLAGS = (1 << 11) - 1
ORIGINAL_MME_SHA256 = "74b3f5882a3bad28131cbc57994e2f960938e6ca850fc7139018ce4822bd87dc"
COMMANDS = (
    ("groundShadow", 221), ("characterTransparency", 214),
    ("cameraLightTracking", 247), ("playFromCurrentFrame", 414),
    ("groundShadowTransparency", 254), ("selfShadow", 279),
    ("blackBackground", 282), ("characterHidden", 283),
    ("wavOnFrameMove", 284), ("floorVisible", 285), ("wireframe", 287),
)


def digest(path):
    with Path(path).open("rb") as stream:
        return sha256(stream.read()).hexdigest()


def expected_mme_image(source):
    """Independently reproduce RedirectBuiltinMmeImports for the pinned original.

    Only the host import's existing name slot, MMHack descriptor Name RVA and
    MMHack ordinal low dwords may change. Compare the entire resulting file.
    """
    original = Path(source).read_bytes()
    if sha256(original).hexdigest() != ORIGINAL_MME_SHA256:
        raise RuntimeError("MME input is not the pinned original MMEffect 0.37 x64")
    pe, = struct.unpack_from("<I", original, 0x3c)
    machine, sections = struct.unpack_from("<HH", original, pe + 4)
    optional_bytes, = struct.unpack_from("<H", original, pe + 20)
    optional = pe + 24
    magic, = struct.unpack_from("<H", original, optional)
    if original[pe:pe + 4] != b"PE\0\0" or machine != 0x8664 or magic != 0x20b:
        raise RuntimeError("Pinned MME does not have its expected AMD64 PE32+ layout")
    headers, = struct.unpack_from("<I", original, optional + 60)
    section_table = optional + optional_bytes

    def offset(rva, size):
        candidates = []
        if rva < headers and rva + size <= headers:
            candidates.append(rva)
        for index in range(sections):
            start = section_table + 40 * index
            virtual, raw_size, raw = struct.unpack_from("<III", original, start + 12)
            if virtual <= rva and rva - virtual + size <= raw_size:
                candidates.append(raw + rva - virtual)
        if len(candidates) != 1 or candidates[0] + size > len(original):
            raise RuntimeError(f"MME import RVA does not map uniquely: {rva:#x}")
        return candidates[0]

    output = bytearray(original)
    changes = []

    def patch(at, replacement, reason):
        before = original[at:at + len(replacement)]
        if before != replacement:
            output[at:at + len(replacement)] = replacement
            changes.append(dict(offset=at, bytes=len(replacement), before=before.hex(),
                                after=replacement.hex(), reason=reason))

    directory, extent = struct.unpack_from("<II", original, optional + 112 + 8)
    if not directory or not extent or extent % 20:
        raise RuntimeError("MME import directory is missing or malformed")
    first = offset(directory, extent)
    host_name = None
    hack = []
    terminated = False
    for at in range(first, first + extent, 20):
        lookup, stamp, chain, name_rva, iat = struct.unpack_from("<IIIII", original, at)
        if not any((lookup, stamp, chain, name_rva, iat)):
            terminated = True
            break
        if stamp or chain or not name_rva:
            raise RuntimeError("MME imports are bound or missing a module name")
        name_at = offset(name_rva, 1)
        name_end = original.find(b"\0", name_at, name_at + 260)
        if name_end < 0:
            raise RuntimeError("MME import name has no bounded terminator")
        offset(name_rva, name_end - name_at + 1)
        name = original[name_at:name_end].lower()
        if name == b"mikumikuDance.exe".lower():
            replacement = b"MMDFacade.dll\0"
            slot = name_end - name_at + 1
            if len(replacement) > slot:
                raise RuntimeError("Facade import name does not fit the original MME name slot")
            patch(name_at, replacement.ljust(slot, b"\0"), "host import name slot")
            host_name = name_rva
        elif name == b"mmhack.dll":
            hack.append((at, lookup or iat, iat))
    if not terminated or host_name is None or not hack:
        raise RuntimeError("Pinned MME is missing its terminated host/MMHack import contract")
    for descriptor, lookup, iat in hack:
        patch(descriptor + 12, struct.pack("<I", host_name), "MMHack descriptor Name RVA")
        for index in range(4096):
            source_at, target_at = offset(lookup + 8 * index, 8), offset(iat + 8 * index, 8)
            value, = struct.unpack_from("<Q", original, source_at)
            target, = struct.unpack_from("<Q", original, target_at)
            if value != target:
                raise RuntimeError("MME MMHack lookup and address thunks differ")
            if not value:
                break
            low, high = value & 0xffffffff, value >> 32
            if high:
                if high != 0x80000000 or not 1 <= low <= 25 or low == 23:
                    raise RuntimeError("MME contains an unsupported MMHack ordinal")
                replacement = struct.pack("<I", low + 100)
                patch(source_at, replacement, "MMHack lookup ordinal +100")
                if source_at != target_at:
                    patch(target_at, replacement, "MMHack address ordinal +100")
        else:
            raise RuntimeError("MME MMHack import thunk table has no terminator")
    return bytes(output), changes


def text(hwnd):
    value = c.create_unicode_buffer(u.GetWindowTextLengthW(hwnd) + 1)
    u.GetWindowTextW(hwnd, value, len(value))
    return value.value


def owned_windows(pid):
    result = []

    @ENUM
    def visit(hwnd, _):
        owner = w.DWORD()
        tid = u.GetWindowThreadProcessId(hwnd, c.byref(owner))
        if owner.value == pid:
            name = c.create_unicode_buffer(128)
            u.GetClassNameW(hwnd, name, len(name))
            result.append((hwnd, name.value, tid))
        return True

    if not u.EnumWindows(visit, 0):
        raise c.WinError(c.get_last_error())
    return result


def find_native(pid):
    found = []
    after = None
    while True:
        window = u.FindWindowExW(w.HWND(-3), after, NATIVE_CLASS, None)  # HWND_MESSAGE
        if not window:
            break
        owner = w.DWORD()
        u.GetWindowThreadProcessId(window, c.byref(owner))
        if owner.value == pid:
            found.append(window)
        after = window
    if len(found) > 1:
        raise RuntimeError(f"More than one native flags probe belongs to PID {pid}: {found}")
    return found[0] if found else None


def desktop_receipt(hwnd, pid, expected_desktop, *, main=None):
    owner = w.DWORD()
    tid = u.GetWindowThreadProcessId(hwnd, c.byref(owner))
    if not tid or owner.value != pid:
        raise RuntimeError("Window ownership changed before its desktop receipt")
    main = hwnd if main is None else main
    main_owner = w.DWORD()
    main_tid = u.GetWindowThreadProcessId(main, c.byref(main_owner))
    if main_owner.value != pid or main_tid != tid:
        raise RuntimeError("Probe window does not belong to the verified main GUI thread")
    # A desktop handle returned for a foreign TID is not a caller-owned
    # query handle. Open the expected desktop, then prove the real HWND is
    # enumerated on that handle before using its NAME/IO information.
    access = 0x0001 | 0x0040 | 0x0100  # READOBJECTS | ENUMERATE | SWITCHDESKTOP
    desktop = u.OpenDesktopW(expected_desktop, 0, False, access)
    if not desktop:
        raise c.WinError(c.get_last_error())
    try:
        name = c.create_unicode_buffer(256)
        input_desktop = w.BOOL(True)
        if (not u.GetUserObjectInformationW(desktop, 2, name, c.sizeof(name), None)
                or not u.GetUserObjectInformationW(desktop, 6, c.byref(input_desktop),
                                                  c.sizeof(input_desktop), None)):
            raise c.WinError(c.get_last_error())
        if name.value != expected_desktop:
            raise RuntimeError("Opened desktop name differs from the requested private desktop")
        evidence = []

        @ENUM
        def visit(window, _):
            if window == main:
                actual_owner = w.DWORD()
                actual_tid = u.GetWindowThreadProcessId(window, c.byref(actual_owner))
                cls = c.create_unicode_buffer(128)
                u.GetClassNameW(window, cls, len(cls))
                evidence.append(dict(hwnd=int(window), pid=actual_owner.value,
                                     tid=actual_tid, windowClass=cls.value))
            return True

        if not u.EnumDesktopWindows(desktop, visit, 0):
            raise c.WinError(c.get_last_error())
        expected_main = dict(hwnd=int(main), pid=pid, tid=main_tid, windowClass="Polygon Movie Maker")
        if evidence != [expected_main]:
            raise RuntimeError(f"Expected main HWND was not enumerated on the private desktop: {evidence}")
        return dict(hwnd=int(hwnd), pid=owner.value, tid=tid, desktop=name.value,
                    receivesInput=bool(input_desktop.value), desktopAccess=access,
                    method="opened-desktop-main-enumeration" if hwnd == main
                           else "same-pid-and-thread-as-enumerated-main",
                    enumeratedMainWindow=evidence[0],
                    messageOnlyWindow=hwnd != main, messageOnlyWindowEnumerated=False)
    finally:
        if not u.CloseDesktop(desktop):
            raise c.WinError(c.get_last_error())


def send(hwnd, message, wp=0, lp=0):
    value = c.c_size_t()
    if not u.SendMessageTimeoutW(hwnd, message, wp, lp, 2, 10000, c.byref(value)):
        raise RuntimeError(f"Message {message:#x} failed: {c.get_last_error()}")
    return c.c_ssize_t(value.value).value


def read_pair(main, native, message):
    native_value = send(native, message)
    send(main, message)
    legacy_value = int(u.GetPropW(main, LEGACY_PROPERTY) or 0)
    if native_value <= 0 or legacy_value <= 0:
        raise RuntimeError(f"A flags observation failed: native={native_value}, legacy={legacy_value}")
    if native_value > ALL_FLAGS + 1 or legacy_value > ALL_FLAGS + 1:
        raise RuntimeError(f"Flags contain unknown bits: native={native_value}, legacy={legacy_value}")
    return dict(nativeEncoded=native_value, legacyEncoded=legacy_value,
                nativeMask=native_value - 1, legacyMask=legacy_value - 1)


def wait_ready(process, project, message, timeout):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"MMS exited during startup: {process.returncode}")
        windows = owned_windows(process.pid)
        dialogs = [text(hwnd) for hwnd, cls, _ in windows
                   if cls == "#32770" and u.IsWindowVisible(hwnd)]
        if dialogs:
            raise RuntimeError(f"Unexpected startup dialog: {dialogs}")
        mains = [hwnd for hwnd, cls, _ in windows if cls == "Polygon Movie Maker"]
        native = find_native(process.pid)
        if len(mains) == 1 and native and u.IsWindowEnabled(mains[0]):
            main = mains[0]
            if project.name.casefold() in text(main).casefold():
                try:
                    pair = read_pair(main, native, message)
                    if pair["nativeMask"] == pair["legacyMask"]:
                        return main, native, pair
                    last = f"Initial reader mismatch: {pair}"
                except RuntimeError as error:
                    last = str(error)
        time.sleep(.1)
    raise RuntimeError(f"MMS and both readers did not become ready: {last}")


def verify_step(process, main, native, message, previous, bit, command, label, rows):
    if process.poll() is not None:
        raise RuntimeError("MMS exited before a flag transition")
    if not u.IsWindowEnabled(main):
        raise RuntimeError("Main window is disabled before a flag transition")
    send(main, 0x111, command)  # Real WM_COMMAND; command is not sent to the probe.
    pair = read_pair(main, native, message)
    pair.update(label=label, command=command, bit=bit,
                expectedDelta=1 << bit, actualDelta=pair["nativeMask"] ^ previous)
    rows.append(pair)
    if pair["actualDelta"] != 1 << bit:
        raise RuntimeError(f"{label}: wrong native transition {pair}")
    if pair["legacyMask"] != pair["nativeMask"]:
        raise RuntimeError(f"{label}: legacy and native readers disagree: {pair}")
    print(json.dumps(dict(step=label, native=pair["nativeMask"], legacy=pair["legacyMask"])), flush=True)
    return pair["nativeMask"]


def close_fixture(process, main, report):
    if not u.PostMessageW(main, 0x10, 0, 0):  # WM_CLOSE, never Save.
        raise c.WinError(c.get_last_error())
    answered = set()
    deadline = time.monotonic() + 45
    while process.poll() is None and time.monotonic() < deadline:
        for dialog, cls, _ in owned_windows(process.pid):
            if cls != "#32770" or not u.IsWindowVisible(dialog) or dialog in answered:
                continue
            labels = []

            @ENUM
            def visit(child, _):
                value = text(child)
                if value:
                    labels.append(value)
                return True

            u.EnumChildWindows(dialog, visit, 0)
            description = text(dialog) + " " + " ".join(labels)
            if (u.GetWindow(dialog, 4) != main or
                    not all(u.GetDlgItem(dialog, button) for button in (6, 7, 2)) or
                    not re.search(r"save|保存|変更|场景|工程", description, re.IGNORECASE)):
                raise RuntimeError(f"Unexpected shutdown dialog; no answer supplied: {description}")
            report.setdefault("discardPrompts", []).append(dict(
                hwnd=int(dialog), text=description, action="IDNO", pid=process.pid))
            answered.add(dialog)
            if not u.PostMessageW(dialog, 0x111, 7, u.GetDlgItem(dialog, 7)):
                raise c.WinError(c.get_last_error())
        try:
            # The private-desktop wait services synchronous USER32 messages
            # needed by the host while its GUI thread is shutting down.
            process.wait(.02)
        except subprocess.TimeoutExpired:
            pass
    if process.poll() is None:
        raise RuntimeError("MMS did not finish normal shutdown")
    report["exitCode"] = process.wait(5)
    report["normalHostExit"] = report["exitCode"] == 0
    report["mainWindowDestroyed"] = not bool(u.IsWindow(main))
    report["legacyPropertyAfterExit"] = int(u.GetPropW(main, LEGACY_PROPERTY) or 0)
    report["nativeWindowAfterExit"] = find_native(process.pid)
    if (not report["normalHostExit"] or not report["mainWindowDestroyed"]
            or report["legacyPropertyAfterExit"] or report["nativeWindowAfterExit"]):
        raise RuntimeError("Host/probe shutdown or property cleanup was not verified")


def mapped_modules(process, install, inputs, mme):
    mapped = sorted({str(Path(row.path).resolve()) for row in psutil.Process(process.pid).memory_maps()
                     if Path(row.path).suffix.casefold() == ".dll"})
    facade = [Path(path) for path in mapped if Path(path).name.casefold() == "mmdfacade.dll"]
    if len(facade) != 1 or not facade[0].is_relative_to(install):
        raise RuntimeError(f"Expected exactly the fixture's one Facade module: {facade}")
    checks = {}
    for name in ("MMDFacade.dll", "facade_flags_native_probe.dll", "facade_flags_legacy_probe.dll"):
        paths = [Path(path) for path in mapped if Path(path).name.casefold() == name.casefold()]
        if len(paths) != 1 or not paths[0].is_relative_to(install):
            raise RuntimeError(f"Expected one fixture-local {name}: {paths}")
        value = digest(paths[0])
        if value != inputs[name]["sha256"]:
            raise RuntimeError(f"Loaded {name} differs from its source")
        checks[name] = dict(path=str(paths[0]), sha256=value)
    if mme:
        paths = [Path(path) for path in mapped if Path(path).name.casefold() == "mmeffect.dll"]
        if len(paths) != 1 or not is_mme_generation(install, paths[0].parent):
            raise RuntimeError(f"Original MME was not mapped from the fixture cache: {paths}")
        if inputs["MMEffect.dll"]["sha256"] != ORIGINAL_MME_SHA256:
            raise RuntimeError("MME source hash differs from the pinned original")
        expected, changes = expected_mme_image(inputs["MMEffect.dll"]["path"])
        actual = paths[0].read_bytes()
        if actual != expected:
            raise RuntimeError("Cached MME differs from the exact permitted built-in import rewrite")
        checks["MMEffect.dll"] = dict(path=str(paths[0]), sha256=sha256(actual).hexdigest(),
            originalSourceSha256=ORIGINAL_MME_SHA256, expectedCacheSha256=sha256(expected).hexdigest(),
            exactImportRewriteVerified=True, rewrittenRanges=changes)
    return checks


def check_log(trace, report, mme):
    value = trace.read_text(encoding="utf-8", errors="replace")
    loaded = re.search(r"LEGACY_MMD (\S+) loaded [^\r\n]*[\\/]facade_flags_legacy_probe\.dll sha256=[0-9a-f]{64}",
                       value, re.IGNORECASE)
    if not loaded or not re.fullmatch(r"auto\.legacy\.[0-9a-f]{16}", loaded[1]):
        raise RuntimeError("Host log did not confirm manifestless legacy observer loading")
    identity = loaded[1]
    if (f"LEGACY_MMD {identity} started (window_observer_v4)" not in value
            or f"LEGACY_MMD stopped and destroyed ({identity})" not in value):
        raise RuntimeError("Legacy observer startup and orderly destruction were not logged")
    report["legacyObserver"] = dict(id=identity, started=True, stoppedAndDestroyed=True)
    if mme:
        match = re.search(r"LEGACY_MME \S+ loaded from ([^\r\n]+)", value)
        if not match or not match[1].strip():
            raise RuntimeError("Host log did not confirm loading actual MME")
        report["mmeCacheDirectory"] = match[1].strip()
        if Path(report["mmeCacheDirectory"]).resolve() != Path(report["loadedModules"]["MMEffect.dll"]["path"]).parent:
            raise RuntimeError("Host MME cache receipt differs from the actual mapped module directory")
        report["mmePixelsTested"] = False


def run_pass(install, project, inputs, mme, record, timeout):
    record.mkdir()
    trace = record / "host-trace.log"
    report = dict(passed=False, normalHostExit=False, steps=[], globalGoalComplete=False,
                  sameProcessProjectReload=dict(tested=False,
                      reason="No in-process HDROP producer; cross-process pointer injection is not used."))
    env = dict(os.environ, LOCALAPPDATA=str(install / "Local"), APPDATA=str(install / "Roaming"),
               TEMP=str(install / "Temp"), TMP=str(install / "Temp"),
               MMS_CACHE_MANAGER_DIR=str(install / "resource-cache"), MMS_TEST_DISABLE_IME="1",
               MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_TEST_TEXT_SERVICE_DIR=str(record / "text-service"))
    env.pop("MMS_PLUGIN_TEST_DIR", None)
    old_text_service = os.environ.get("MMS_TEST_TEXT_SERVICE_DIR")
    os.environ["MMS_TEST_TEXT_SERVICE_DIR"] = env["MMS_TEST_TEXT_SERVICE_DIR"]
    try:
        with private_desktop() as desktop:
            command = [str(install / "MikuMikuStudio.exe"), "--test-ui=isolated",
                       "--test-desktop=" + desktop, "--dx9", str(project)]
            report["command"] = command
            with gui_test_host(command, install, desktop, env, record / "process.log") as process:
                report.update(hostPid=process.pid, desktop=desktop,
                              runnerDesktop=thread_desktop_name(), observedDesktop=process.actual_desktop)
                if not desktop == report["runnerDesktop"] == process.actual_desktop:
                    raise RuntimeError("Runner and real host GUI did not share their private desktop")
                message = u.RegisterWindowMessageW(READ_MESSAGE)
                if not message:
                    raise c.WinError(c.get_last_error())
                main, native, pair = wait_ready(process, project, message, timeout)
                report["mainWindow"] = desktop_receipt(main, process.pid, desktop)
                report["nativeWindow"] = desktop_receipt(native, process.pid, desktop, main=main)
                for receipt in (report["mainWindow"], report["nativeWindow"]):
                    if receipt["desktop"] != desktop or receipt["receivesInput"] or receipt["tid"] != process.tid:
                        raise RuntimeError(f"Unexpected GUI ownership/desktop receipt: {receipt}")
                report["receivesInput"] = False
                report["loadedModules"] = mapped_modules(process, install, inputs, mme)
                pair.update(label="baseline", bit=None, command=None)
                report["steps"].append(pair)
                baseline = previous = pair["nativeMask"]
                for bit, (name, command_id) in enumerate(COMMANDS):
                    for operation in ("toggle", "restore"):
                        previous = verify_step(process, main, native, message, previous, bit,
                                               command_id, name + ":" + operation, report["steps"])
                    if previous != baseline:
                        raise RuntimeError(f"{name} did not restore the exact baseline")
                report["baselineRestored"] = previous == baseline
                report["transitionCount"] = len(report["steps"]) - 1
                report["legacyPropertyBeforeClose"] = int(u.GetPropW(main, LEGACY_PROPERTY) or 0)
                close_fixture(process, main, report)
            check_log(trace, report, mme)
        report["passed"] = True
    except Exception as error:
        report["error"] = repr(error)
        report["traceback"] = traceback.format_exc()
    finally:
        if old_text_service is None:
            os.environ.pop("MMS_TEST_TEXT_SERVICE_DIR", None)
        else:
            os.environ["MMS_TEST_TEXT_SERVICE_DIR"] = old_text_service
        (record / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--project", type=Path, required=True)
    parser.add_argument("--mme", type=Path, help="Optional original MMEffect.dll, copied without modification")
    parser.add_argument("--cold-warm", action="store_true", help="Repeat in the same installation with its retained cache")
    parser.add_argument("--startup-timeout", type=float, default=180)
    args = parser.parse_args()
    build, project = args.build.resolve(strict=True), args.project.resolve(strict=True)
    if not project.is_file() or project.suffix.casefold() != ".pmm" or args.startup_timeout <= 0:
        parser.error("--project must be a PMM file and the startup timeout must be positive")
    sources = {name: build / "Release" / name for name in ("MikuMikuStudio.exe", "MMDFacade.dll")}
    probe_candidates = {}
    for name in ("facade_flags_native_probe.dll", "facade_flags_legacy_probe.dll"):
        candidates = [path.resolve() for path in (build / "tests/Release" / name,
                      build / "src/legacy_adapter/Release" / name) if path.is_file()]
        if not candidates or len({digest(path) for path in candidates}) != 1:
            parser.error(f"Expected one unambiguous probe hash for {name}: {candidates}")
        probe_candidates[name] = [str(path) for path in candidates]
        sources[name] = candidates[0]
    if (build / "Release/MMSNvidiaAAFix.dll").is_file():
        sources["MMSNvidiaAAFix.dll"] = build / "Release/MMSNvidiaAAFix.dll"
    if args.mme:
        sources["MMEffect.dll"] = args.mme.resolve(strict=True)
    for source in sources.values():
        if not source.is_file():
            parser.error(f"Missing candidate input: {source}")
    inputs = {name: dict(path=str(path.resolve()), sha256=digest(path)) for name, path in sources.items()}
    if args.mme and inputs["MMEffect.dll"]["sha256"] != ORIGINAL_MME_SHA256:
        parser.error("--mme must be the unmodified MMEffect 0.37 x64 with SHA256 " + ORIGINAL_MME_SHA256)
    original_files = dict(sources)
    original_files["project"] = project
    for extension in (".emm", ".emd"):
        if project.with_suffix(extension).is_file():
            original_files["project" + extension] = project.with_suffix(extension)
    hashes = {name: digest(path) for name, path in original_files.items()}
    base = ROOT / "build/facade-native-flags-20261201"
    base.mkdir(parents=True, exist_ok=True)
    if not base.resolve().is_relative_to((ROOT / "build").resolve()):
        parser.error("Evidence directory escapes this checkout's build directory")
    output = base / ("run-" + uuid.uuid4().hex)
    output.mkdir()
    print(output, flush=True)
    install = output / "install"
    native = install / "PLUGINS"
    legacy = native / "LEGACY/flags"
    legacy.mkdir(parents=True)
    for name, source in sources.items():
        if name == "facade_flags_native_probe.dll":
            target = native / name
        elif name == "facade_flags_legacy_probe.dll":
            target = legacy / name
        elif name == "MMEffect.dll":
            target = native / "LEGACY/mme" / name
            target.parent.mkdir()
        else:
            target = install / name
        shutil.copy2(source, target)
    for name in ("Local", "Roaming", "Temp", "resource-cache", "data"):
        (install / name).mkdir()
    (install / "data/settings.json").write_text(json.dumps(dict(schemaVersion=1,
        sections=dict(autosave=dict(enabled=False)))), encoding="utf-8")
    report = dict(passed=False, inputs=inputs, probeCandidates=probe_candidates,
                  project=str(project), runs=[], globalGoalComplete=False,
                  sourceFilesUnchanged=False, sameProcessProjectReloadTested=False)
    try:
        manifests = [str(path.relative_to(install)) for path in native.rglob("*")
                     if path.is_file() and path.name.casefold() == "plugin.json"]
        report["manifestFiles"] = manifests
        report["manifestless"] = not manifests
        if manifests:
            raise RuntimeError(f"Unexpected plugin manifests in fresh fixture: {manifests}")
        for label in (("cold", "warm") if args.cold_warm else ("cold",)):
            result = run_pass(install, project, inputs, bool(args.mme), output / label, args.startup_timeout)
            report["runs"].append(result)
            if not result["passed"]:
                raise RuntimeError(f"{label} failed: {result.get('error')}")
        if args.cold_warm and args.mme:
            cache = [run.get("mmeCacheDirectory") for run in report["runs"]]
            report["sameMmeCache"] = bool(cache[0]) and cache[0] == cache[1]
            if not report["sameMmeCache"]:
                raise RuntimeError(f"Cold/warm MME did not share the same cache: {cache}")
        report["manifestFilesAfter"] = [str(path.relative_to(install)) for path in native.rglob("*")
                                        if path.is_file() and path.name.casefold() == "plugin.json"]
        if report["manifestFilesAfter"]:
            raise RuntimeError("A plugin manifest appeared during the supposedly manifestless run")
    except Exception as error:
        report["error"] = repr(error)
    finally:
        report["inputHashesBefore"] = hashes
        report["inputHashesAfter"] = {name: digest(path) if path.is_file() else None
                                     for name, path in original_files.items()}
        report["sourceFilesUnchanged"] = report["inputHashesAfter"] == hashes
        if not report["sourceFilesUnchanged"]:
            report["error"] = "A read-only input file changed during the run"
        report["passed"] = bool(report["runs"]) and not report.get("error") and report["sourceFilesUnchanged"]
        (output / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(json.dumps(dict(report=str(output / "report.json"), passed=report["passed"])), flush=True)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
