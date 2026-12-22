"""Compare native and legacy live accessory attachments through ordinary UI input.

All host windows run on a private non-input desktop. Read-only build inputs and
generated fixtures are copied into a fresh installation under this checkout.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import re
import shutil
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
from run_accessory_motion_probe import FIXTURES, generate
from run_model_import_probe import ModelImportEditor
from run_facade_native_flags_probe import (
    ENUM, ORIGINAL_MME_SHA256, desktop_receipt, digest, expected_mme_image,
    owned_windows, send, text, u,
)

READ_MESSAGE = "MMS.NativeAttachment.Read.v1"
NATIVE_CLASS = "MMS.NativeAttachment.Probe"
PROPERTIES = {name: "MMS.NativeAttachment." + name for name in ("Status", "Parent", "Bone")}
PROBES = ("facade_attachment_native_probe.dll", "facade_attachment_legacy_probe.dll")
WM_COMMAND, CBN_SELCHANGE = 0x111, 1
PARENT_COMBO, BONE_COMBO, FRAME_EDIT = 0x1DA, 0x1DB, 0x1A1
HISTORY_SETTINGS = dict(recordAdjustments=True, steps=32, memoryMiB=256)


def find_native(pid):
    """Find only this attachment observer's message-only window, by PID."""
    found = []
    after = None
    while True:
        window = u.FindWindowExW(w.HWND(-3), after, NATIVE_CLASS, None)
        if not window:
            break
        owner = w.DWORD()
        u.GetWindowThreadProcessId(window, c.byref(owner))
        if owner.value == pid:
            found.append(window)
        after = window
    if len(found) > 1:
        raise RuntimeError(f"Multiple native attachment observers for PID {pid}: {found}")
    return found[0] if found else None


def properties(window):
    return {name.lower(): int(u.GetPropW(window, key) or 0) for name, key in PROPERTIES.items()}


def read_pair(main, native, message):
    result = send(native, message, 0)  # Accessory ordinal zero; no native pointers.
    native_value = properties(native)
    send(main, message, 0)  # The independent legacy observer handles this on the main window.
    return dict(nativeResult=result, native=native_value, legacy=properties(main))


def require_pair(pair, expected):
    if pair["nativeResult"] != 0 or pair["native"]["status"] != 1 or pair["legacy"]["status"] != 1:
        raise RuntimeError(f"An attachment observer did not publish a successful observation: {pair}")
    for side in ("native", "legacy"):
        actual = pair[side]["parent"], pair[side]["bone"]
        if actual != expected:
            raise RuntimeError(f"{side} attachment differs from {expected}: {pair}")


def visible_dialogs(pid):
    return [(hwnd, text(hwnd)) for hwnd, cls, _ in owned_windows(pid)
            if cls == "#32770" and u.IsWindowVisible(hwnd)]


def wait_ready(process, project, message, timeout):
    end = time.monotonic() + timeout
    last = None
    while time.monotonic() < end:
        if process.poll() is not None:
            raise RuntimeError(f"MMS exited before attachment observers were ready: {process.returncode}")
        dialogs = visible_dialogs(process.pid)
        if dialogs:
            raise RuntimeError(f"Unexpected project startup dialog: {dialogs}")
        mains = [hwnd for hwnd, cls, _ in owned_windows(process.pid) if cls == "Polygon Movie Maker"]
        native = find_native(process.pid)
        if len(mains) == 1 and native and u.IsWindowEnabled(mains[0]):
            main = mains[0]
            if project.name.casefold() in text(main).casefold():
                try:
                    pair = read_pair(main, native, message)
                    require_pair(pair, (0, 0))
                    return main, native, pair
                except RuntimeError as error:
                    last = str(error)
        time.sleep(.1)
    raise RuntimeError(f"The frame-zero unparented project and both attachment readers did not become ready: {last}")


def current_frame(main):
    edit = u.GetDlgItem(main, FRAME_EDIT)
    if not edit:
        raise RuntimeError("Missing current-frame input")
    # GetWindowText cannot retrieve another process's Edit contents. These
    # system messages marshal the Unicode buffer through SendMessageTimeoutW.
    length = send(edit, 0x0E)  # WM_GETTEXTLENGTH
    if length < 0 or length > 256:
        raise RuntimeError(f"Invalid current-frame input length: {length}")
    buffer = c.create_unicode_buffer(length + 1)
    copied = send(edit, 0x0D, len(buffer), c.addressof(buffer))  # WM_GETTEXT
    value = buffer.value
    if copied != len(value):
        raise RuntimeError(f"Inconsistent current-frame text length: {copied}, {value!r}")
    try:
        return int(value.strip())
    except ValueError as error:
        raise RuntimeError(f"Missing or invalid current-frame input: {value!r}") from error


def control_text(window):
    length = send(window, 0x0E)  # WM_GETTEXTLENGTH
    if length < 0 or length > 65536:
        raise RuntimeError(f"Invalid confirmation control text length: {length}")
    buffer = c.create_unicode_buffer(length + 1)
    copied = send(window, 0x0D, len(buffer), c.addressof(buffer))  # WM_GETTEXT
    value = buffer.value
    if copied != len(value):
        raise RuntimeError(f"Inconsistent confirmation control text length: {copied}, {value!r}")
    return value


def combo(main, control, pid):
    window = u.GetDlgItem(main, control)
    owner = w.DWORD()
    tid = u.GetWindowThreadProcessId(window, c.byref(owner)) if window else 0
    name = c.create_unicode_buffer(128)
    if window:
        u.GetClassNameW(window, name, len(name))
    if not tid or owner.value != pid or name.value.casefold() != "combobox":
        raise RuntimeError(f"Missing fixture-owned combo {control:#x}")
    return window


def choose(main, control, row, process):
    if process.poll() is not None or not u.IsWindowEnabled(main):
        raise RuntimeError("Host is unavailable before ordinary combo input")
    window = combo(main, control, process.pid)
    count = send(window, 0x146)  # CB_GETCOUNT
    if row < 0 or row >= count or send(window, 0x14E, row) != row:  # CB_SETCURSEL
        raise RuntimeError(f"Could not select combo {control:#x} row {row}, count={count}")
    send(main, WM_COMMAND, (CBN_SELCHANGE << 16) | control, window)
    return dict(control=control, hwnd=int(window), row=row, notification="CBN_SELCHANGE", itemCount=count)


def bone_row(main, process, bone):
    window = combo(main, BONE_COMBO, process.pid)
    count = send(window, 0x146)
    rows = [(index, send(window, 0x150, index)) for index in range(max(0, count))]  # CB_GETITEMDATA
    matches = [index for index, value in rows if value == bone]
    if count != 2 or len(matches) != 1:
        raise RuntimeError(f"Two-bone PMX did not expose one item for bone {bone}: {rows}")
    return matches[0], rows


def history_command(editor, process, main, command):
    button = u.GetDlgItem(main, command)
    owner = w.DWORD()
    tid = u.GetWindowThreadProcessId(button, c.byref(owner)) if button else 0
    if not tid or owner.value != process.pid:
        raise RuntimeError(f"Missing fixture-owned ordinary history button {command}")
    editor.undo_redo(main, command)
    return dict(command=command, hwnd=int(button), tid=tid, pid=owner.value, notification="WM_COMMAND")


def verify_step(process, main, native, message, label, expected, report, action=None):
    if process.poll() is not None or not u.IsWindowEnabled(main):
        raise RuntimeError(f"{label}: host unavailable before UI input")
    before = current_frame(main)
    started = time.monotonic()
    operation = action() if action else None
    # Observe synchronously after WM_COMMAND returns. Do not seek, register,
    # pump a replacement frame or poll until an incorrect draft becomes right.
    pair = read_pair(main, native, message)
    after = current_frame(main)
    pair.update(label=label, expectedParent=expected[0], expectedBone=expected[1],
                frameBefore=before, frameAfter=after, ordinaryInput=operation,
                immediateObservation=True, elapsedMs=(time.monotonic() - started) * 1000)
    report["steps"].append(pair)
    if before != 0 or after != before:
        raise RuntimeError(f"{label}: same-frame attachment observation changed frame: {pair}")
    require_pair(pair, expected)
    print(json.dumps(dict(step=label, native=pair["native"], legacy=pair["legacy"], frame=after)), flush=True)
    return pair


def discard_prompt(dialog, main, process, report, phase):
    if phase in ("open", "open-saved"):
        prompt = "OpenUnsaved"
        expected = {
            "ファイルを開く": "保存されていない変更があります。\n変更を破棄してファイルを開きますか？",
            "Open scene": "There are unsaved changes.\nDiscard them and open another scene?",
            "打开场景": "当前有未保存的修改。\n确定放弃修改并打开其他场景吗？",
        }
    elif phase == "close":
        prompt = "QuitUnsaved"
        expected = {
            "終了": "保存されていない変更があります。\n終了してもよろしいですか？",
            "Quit": "There are unsaved changes.\nQuit anyway?",
            "退出": "当前有未保存的修改。\n确定退出吗？",
        }
    else:
        return False
    owner_pid, dialog_pid = w.DWORD(), w.DWORD()
    kind = c.create_unicode_buffer(128)
    u.GetClassNameW(dialog, kind, len(kind))
    if (not u.GetWindowThreadProcessId(main, c.byref(owner_pid)) or owner_pid.value != process.pid or
            not u.GetWindowThreadProcessId(dialog, c.byref(dialog_pid)) or dialog_pid.value != process.pid or
            kind.value != "#32770" or not u.IsWindowVisible(dialog) or u.GetWindow(dialog, 4) != main):
        return False
    title = text(dialog)
    if title not in expected:
        return False
    buttons = [u.GetDlgItem(dialog, item) for item in (1, 2)]  # MB_OKCANCEL, not a Save/No/Cancel question.
    if (not all(buttons) or any(u.GetDlgItem(dialog, item) for item in (6, 7)) or
            not all(u.IsWindowVisible(button) and u.IsWindowEnabled(button) for button in buttons)):
        return False
    labels = []
    bodies = []
    edits = []
    errors = []

    @ENUM
    def visit(child, _):
        try:
            child_kind = c.create_unicode_buffer(128)
            u.GetClassNameW(child, child_kind, len(child_kind))
            if child_kind.value.casefold() == "edit":
                edits.append(child)
            value = control_text(child)
            if value:
                labels.append(value)
                if child_kind.value.casefold() == "static":
                    bodies.append(value.replace("\r\n", "\n"))
            return True
        except Exception as error:
            errors.append(error)
            return False

    u.EnumChildWindows(dialog, visit, 0)
    if errors:
        raise RuntimeError("Could not read a confirmation control; no answer supplied") from errors[0]
    if edits or bodies != [expected[title]]:
        return False
    # These exact messages ask whether to discard and continue. Their IDOK is
    # affirmative; IDNO belongs to a different dialog contract.
    if not u.PostMessageW(dialog, WM_COMMAND, 1, buttons[0]):
        raise c.WinError(c.get_last_error())
    report.setdefault("discardPrompts", []).append(dict(
        hwnd=int(dialog), pid=process.pid, phase=phase, prompt=prompt,
        text=title + " " + " ".join(labels), action="IDOK", command=1, buttons=[1, 2]))
    return True


def close_fixture(process, main, report):
    """Normal close and attachment-specific teardown; never call the flags closer."""
    if not u.PostMessageW(main, 0x10, 0, 0):
        raise c.WinError(c.get_last_error())
    answered = set()
    end = time.monotonic() + 45
    while process.poll() is None and time.monotonic() < end:
        # After WM_DESTROY, the private desktop may have no windows left to
        # enumerate while the process handle still hasn't become signalled.
        try:
            dialogs = visible_dialogs(process.pid) if u.IsWindow(main) else []
        except OSError as error:
            if error.winerror not in (1400, 1421) or u.IsWindow(main):
                raise
            dialogs = []
        for dialog, title in dialogs:
            if dialog in answered:
                continue
            if not discard_prompt(dialog, main, process, report, "close"):
                raise RuntimeError(f"Unexpected shutdown dialog; no answer supplied: {title}")
            answered.add(dialog)
        try:
            # The private-desktop wait services synchronous USER32 messages
            # needed by the host while its GUI thread is shutting down.
            process.wait(.02)
        except subprocess.TimeoutExpired:
            pass
    if process.poll() is None:
        raise RuntimeError("Host did not finish normal shutdown")
    report["exitCode"] = process.wait(5)
    report["normalHostExit"] = report["exitCode"] == 0
    report["mainWindowDestroyed"] = not bool(u.IsWindow(main))
    report["legacyPropertiesAfterExit"] = properties(main)
    report["nativeWindowAfterExit"] = find_native(process.pid)
    if (not report["normalHostExit"] or not report["mainWindowDestroyed"] or
            any(report["legacyPropertiesAfterExit"].values()) or report["nativeWindowAfterExit"]):
        raise RuntimeError("Normal host exit and attachment observer cleanup were not verified")


def mapped_modules(process, install, inputs, mme):
    host = psutil.Process(process.pid)
    actual_exe = Path(host.exe()).resolve()
    if actual_exe != (install / "MikuMikuStudio.exe").resolve() or digest(actual_exe) != inputs["MikuMikuStudio.exe"]["sha256"]:
        raise RuntimeError(f"Real host image differs from the fixture input: {actual_exe}")
    mapped = sorted({str(Path(row.path).resolve()) for row in host.memory_maps()
                     if Path(row.path).suffix.casefold() == ".dll"})
    forbidden = [path for path in mapped if Path(path).name.casefold() in ("mmhack.dll", "mmdplugin.dll")]
    if forbidden:
        raise RuntimeError(f"Separate compatibility DLLs were unexpectedly mapped: {forbidden}")
    mme_paths = [Path(path) for path in mapped if Path(path).name.casefold() == "mmeffect.dll"]
    if not mme and mme_paths:
        raise RuntimeError(f"Unexpected MME was mapped without --mme: {mme_paths}")
    checks = {"MikuMikuStudio.exe": dict(path=str(actual_exe), sha256=digest(actual_exe))}
    for name in ("MMDFacade.dll", *PROBES):
        paths = [Path(path) for path in mapped if Path(path).name.casefold() == name.casefold()]
        if len(paths) != 1 or not paths[0].is_relative_to(install):
            raise RuntimeError(f"Expected exactly one fixture-local {name}: {paths}")
        value = digest(paths[0])
        if value != inputs[name]["sha256"]:
            raise RuntimeError(f"Actual mapped {name} differs from the read-only source")
        checks[name] = dict(path=str(paths[0]), sha256=value)
    if mme:
        paths = mme_paths
        if len(paths) != 1 or not is_mme_generation(install, paths[0].parent):
            raise RuntimeError(f"Original MME was not mapped from the fixture-local cache: {paths}")
        expected, ranges = expected_mme_image(inputs["MMEffect.dll"]["path"])
        actual = paths[0].read_bytes()
        if actual != expected:
            raise RuntimeError("Cached original MME differs from the exact permitted import rewrite")
        checks["MMEffect.dll"] = dict(path=str(paths[0]), sha256=digest(paths[0]),
            originalSourceSha256=ORIGINAL_MME_SHA256, exactImportRewriteVerified=True, rewrittenRanges=ranges)
    return dict(checked=checks, allMappedDllPaths=mapped, separateMMHackMapped=False, separateMMDPluginMapped=False)


def check_log(trace, report, mme):
    value = trace.read_text(encoding="utf-8", errors="replace")
    loaded = re.search(r"LEGACY_MMD (\S+) loaded [^\r\n]*[\\/]facade_attachment_legacy_probe\.dll sha256=[0-9a-f]{64}",
                       value, re.IGNORECASE)
    if not loaded or not re.fullmatch(r"auto\.legacy\.[0-9a-f]{16}", loaded[1]):
        raise RuntimeError("Host trace did not confirm manifestless legacy attachment observer loading")
    identity = loaded[1]
    if (f"LEGACY_MMD {identity} started (window_observer_v4)" not in value or
            f"LEGACY_MMD stopped and destroyed ({identity})" not in value):
        raise RuntimeError("Legacy attachment observer startup and orderly destruction were not logged")
    if "native DLL discovered without a manifest" not in value:
        raise RuntimeError("Host trace did not confirm manifestless native discovery")
    report["legacyObserver"] = dict(id=identity, started=True, stoppedAndDestroyed=True)
    if mme:
        found = re.search(r"LEGACY_MME \S+ loaded from ([^\r\n]+)", value)
        if not found or not found[1].strip():
            raise RuntimeError("Actual original MME loading was not logged")
        folder = Path(found[1].strip()).resolve()
        actual = Path(report["loadedModules"]["checked"]["MMEffect.dll"]["path"]).parent
        if folder != actual:
            raise RuntimeError("MME trace cache directory differs from its actual mapped image")
        report.update(mmeCacheDirectory=str(folder), mmePixelsTested=False)


def reopen_project(editor, process, main, native, message, project, report, timeout):
    # A bound draft immediately before Open makes retaining the preceding
    # unregistered relation distinguishable from correctly reloaded frame zero.
    verify_step(process, main, native, message, "beforeSameProjectOpen:bindBone0", (1, 1), report,
                lambda: choose(main, PARENT_COMBO, 1, process))
    row, items = bone_row(main, process, 1)
    report["reloadBoneComboItems"] = items
    verify_step(process, main, native, message, "beforeSameProjectOpen:bindBone1", (1, 2), report,
                lambda: choose(main, BONE_COMBO, row, process))
    original_file_dialog = editor.file_dialog
    answered = set()

    def open_dialog():
        for dialog, _ in visible_dialogs(process.pid):
            if dialog not in answered and discard_prompt(dialog, main, process, report, "open"):
                answered.add(dialog)
                return None
        return original_file_dialog()

    editor.file_dialog = open_dialog
    try:
        editor.open(main, project)  # Ordinary File/Open and its standard file dialog.
    finally:
        editor.file_dialog = original_file_dialog
    editor.wait(lambda: bool(u.IsWindowEnabled(main)) and not visible_dialogs(process.pid),
                "finish ordinary same-project Open", timeout=timeout)
    new_main, new_native, pair = wait_ready(process, project, message, timeout)
    if new_main != main or new_native != native:
        raise RuntimeError("Same-process Open replaced the verified host/probe window unexpectedly")
    pair.update(label="sameProjectOpen:baselineRestored", expectedParent=0, expectedBone=0,
                frameBefore=0, frameAfter=current_frame(main), ordinaryInput=dict(command=205, entry="File/Open"),
                immediateObservation=False)
    report["steps"].append(pair)
    if pair["frameAfter"] != 0:
        raise RuntimeError("Reopened native fixture did not restore frame zero")
    require_pair(pair, (0, 0))
    report["sameProcessProjectReload"] = dict(tested=True, precedingDraft=[1, 2], reloaded=[0, 0],
        staleAttachmentRelationAbsent=True, runtimeReferenceGenerationsObserved=False)


def run_pass(install, project, inputs, mme, record, timeout, read_only_scope=False):
    record.mkdir()
    report = dict(passed=False, normalHostExit=False, steps=[], registrationInvoked=False,
                  globalGoalComplete=False, sameProcessProjectReload=dict(tested=False),
                  readOnlyScope=read_only_scope, historyTested=False, fullHistoryAcceptance=False,
                  acceptanceScope=("read-only mms.scene + Facade attachment migration" if read_only_scope else
                      "mms.scene + Facade attachment migration with ordinary Undo/Redo checks"),
                  historyExpectation=dict(undo=[1, 1], redo=[1, 2], fallbackPermitted=False),
                  historyPolicy=dict(settings=HISTORY_SETTINGS,
                      settingsPath=str(install / "data/settings.json"), scope="isolated installation only"))
    if read_only_scope:
        report["skipReason"] = "ordinary startup does not bind migrated parent adjustment history"
    trace = record / "host-trace.log"
    env = dict(os.environ, LOCALAPPDATA=str(install / "Local"), APPDATA=str(install / "Roaming"),
               TEMP=str(install / "Temp"), TMP=str(install / "Temp"),
               MMS_CACHE_MANAGER_DIR=str(install / "resource-cache"), MMS_TEST_DISABLE_IME="1",
               MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_TEST_TEXT_SERVICE_DIR=str(record / "text-service"))
    env.pop("MMS_PLUGIN_TEST_DIR", None)
    previous_text_service = os.environ.get("MMS_TEST_TEXT_SERVICE_DIR")
    os.environ["MMS_TEST_TEXT_SERVICE_DIR"] = env["MMS_TEST_TEXT_SERVICE_DIR"]
    try:
        with private_desktop() as desktop:
            command = [str(install / "MikuMikuStudio.exe"), "--dx9", "--test-ui=isolated",
                       "--test-desktop=" + desktop, str(project)]
            report["command"] = command
            with gui_test_host(command, install, desktop, env, record / "process.log") as process:
                report.update(hostPid=process.pid, hostTid=process.tid, desktop=desktop,
                              runnerDesktop=thread_desktop_name(), observedDesktop=process.actual_desktop)
                if not desktop == report["runnerDesktop"] == process.actual_desktop:
                    raise RuntimeError("Real host and runner did not share the requested private desktop")
                message = u.RegisterWindowMessageW(READ_MESSAGE)
                if not message:
                    raise c.WinError(c.get_last_error())
                main, native, _ = wait_ready(process, project, message, timeout)
                report["mainWindow"] = desktop_receipt(main, process.pid, desktop)
                report["nativeWindow"] = desktop_receipt(native, process.pid, desktop, main=main)
                for receipt in (report["mainWindow"], report["nativeWindow"]):
                    if receipt["desktop"] != desktop or receipt["receivesInput"] or receipt["tid"] != process.tid:
                        raise RuntimeError(f"Unexpected ownership or input-desktop receipt: {receipt}")
                report["receivesInput"] = False
                report["loadedModules"] = mapped_modules(process, install, inputs, mme)
                editor = ModelImportEditor(process)
                if send(combo(main, PARENT_COMBO, process.pid), 0x146) != 2:
                    raise RuntimeError("Parent combo must contain ground and exactly one real PMX")
                verify_step(process, main, native, message, "baseline", (0, 0), report)
                verify_step(process, main, native, message, "detach", (0, 0), report,
                            lambda: choose(main, PARENT_COMBO, 0, process))
                verify_step(process, main, native, message, "bindBone0", (1, 1), report,
                            lambda: choose(main, PARENT_COMBO, 1, process))
                row, items = bone_row(main, process, 1)
                report["boneComboItems"] = items
                verify_step(process, main, native, message, "bindBone1", (1, 2), report,
                            lambda: choose(main, BONE_COMBO, row, process))
                if not read_only_scope:
                    report["historyTested"] = True
                    verify_step(process, main, native, message, "ordinaryUndo", (1, 1), report,
                                lambda: history_command(editor, process, main, 400))
                    verify_step(process, main, native, message, "ordinaryRedo", (1, 2), report,
                                lambda: history_command(editor, process, main, 401))
                    report["ordinaryHistoryTransitionsPassed"] = True
                verify_step(process, main, native, message,
                            "detachAfterDraft" if read_only_scope else "detachAfterHistory", (0, 0), report,
                            lambda: choose(main, PARENT_COMBO, 0, process))
                reopen_project(editor, process, main, native, message, project, report, timeout)
                report["propertiesBeforeClose"] = dict(native=properties(native), legacy=properties(main))
                close_fixture(process, main, report)
            check_log(trace, report, mme)
        report["passed"] = True
        report["fullHistoryAcceptance"] = bool(not read_only_scope and
            report.get("ordinaryHistoryTransitionsPassed"))
    except Exception as error:
        report.update(error=repr(error), traceback=traceback.format_exc())
    finally:
        if previous_text_service is None:
            os.environ.pop("MMS_TEST_TEXT_SERVICE_DIR", None)
        else:
            os.environ["MMS_TEST_TEXT_SERVICE_DIR"] = previous_text_service
        (record / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    return report


def installation_contract(install):
    manifests = [str(path.relative_to(install)) for path in install.rglob("*")
                 if path.is_file() and path.name.casefold() == "plugin.json"]
    separate = [str(path.relative_to(install)) for path in install.rglob("*")
                if path.is_file() and path.name.casefold() in ("mmhack.dll", "mmdplugin.dll")]
    if manifests or separate:
        raise RuntimeError(f"Fixture requires no plugin.json or separate compatibility DLL: {manifests}, {separate}")
    return dict(manifestFiles=manifests, manifestless=True, separateCompatibilityDlls=separate)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True, type=Path, help="CMake build directory with Release host and probes")
    parser.add_argument("--fixture-generator", required=True, type=Path,
                        help="This build's tests/Release/pmm_project_settings_tests.exe")
    parser.add_argument("--mme", type=Path, help="Optional pinned unmodified MMEffect 0.37 x64 DLL")
    parser.add_argument("--cold-warm", action="store_true", help="Repeat with the same installation and retained cache")
    parser.add_argument("--read-only-scope", action="store_true", default=False,
                        help="Explicitly limit acceptance to read-only mms.scene/Facade migration; skip ordinary Undo/Redo")
    parser.add_argument("--startup-timeout", type=float, default=180)
    args = parser.parse_args()
    build = args.build.resolve(strict=True)
    generator = args.fixture_generator.resolve(strict=True)
    if not generator.is_file() or args.startup_timeout <= 0:
        parser.error("The fixture generator must exist and the startup timeout must be positive")
    sources = {name: build / "Release" / name for name in ("MikuMikuStudio.exe", "MMDFacade.dll")}
    candidates_report = {}
    all_candidates = {}
    for name in PROBES:
        candidates = [path.resolve() for path in (build / "tests/Release" / name,
                      build / "src/legacy_adapter/Release" / name) if path.is_file()]
        if not candidates or len({digest(path) for path in candidates}) != 1:
            parser.error(f"Expected one unambiguous probe hash for {name}: {candidates}")
        candidates_report[name] = [str(path) for path in candidates]
        all_candidates.update({f"candidate:{name}:{index}": path for index, path in enumerate(candidates)})
        sources[name] = candidates[0]
    if (build / "Release/MMSNvidiaAAFix.dll").is_file():
        sources["MMSNvidiaAAFix.dll"] = build / "Release/MMSNvidiaAAFix.dll"
    if args.mme:
        sources["MMEffect.dll"] = args.mme.resolve(strict=True)
    for path in sources.values():
        if not path.is_file():
            parser.error(f"Missing read-only candidate input: {path}")
    inputs = {name: dict(path=str(path.resolve()), sha256=digest(path)) for name, path in sources.items()}
    if args.mme and inputs["MMEffect.dll"]["sha256"] != ORIGINAL_MME_SHA256:
        parser.error("--mme must be the pinned unmodified original with SHA256 " + ORIGINAL_MME_SHA256)
    original_files = dict(sources, fixtureGenerator=generator, **all_candidates)
    hashes = {name: digest(path) for name, path in original_files.items()}
    base = ROOT / "build/facade-native-attachment-20261201"
    base.mkdir(parents=True, exist_ok=True)
    if not base.resolve().is_relative_to((ROOT / "build").resolve()):
        parser.error("Evidence directory escapes this checkout's build directory")
    output = base / ("run-" + uuid.uuid4().hex)
    output.mkdir()
    print(output, flush=True)
    report = dict(passed=False, inputs=inputs, probeCandidates=candidates_report, runs=[],
                  sourceFilesUnchanged=False, globalGoalComplete=False,
                  readOnlyScope=args.read_only_scope, ordinaryHistoryComplete=False,
                  historyTested=False, fullHistoryAcceptance=False,
                  acceptanceScope=("read-only mms.scene + Facade attachment migration" if args.read_only_scope else
                      "mms.scene + Facade attachment migration with ordinary Undo/Redo checks"),
                  historyPolicy=dict(settings=HISTORY_SETTINGS, scope="isolated installation only"))
    if args.read_only_scope:
        report["skipReason"] = "ordinary startup does not bind migrated parent adjustment history"
    try:
        fixtures = generate(generator, output)
        for name in FIXTURES:
            path = fixtures / name
            if not path.is_file():
                raise RuntimeError(f"Accessory-motion fixture generator omitted {path}")
            original_files["generated:" + name] = path
            hashes["generated:" + name] = digest(path)
        report["fixtureGeneration"] = dict(generator=str(generator),
            command=["--ordinary-global-delete-fixture", str(fixtures)],
            environment={"MMS_TEST_ACCESSORY_MOTION_FIXTURES": "1"}, directory=str(fixtures))
        install = output / "install"
        plugins = install / "PLUGINS"
        legacy = plugins / "LEGACY/attachment"
        legacy.mkdir(parents=True)
        for name, source in sources.items():
            if name == PROBES[0]:
                target = plugins / name
            elif name == PROBES[1]:
                target = legacy / name
            elif name == "MMEffect.dll":
                target = plugins / "LEGACY/mme" / name
                target.parent.mkdir()
            else:
                target = install / name
            shutil.copy2(source, target)
        for name in FIXTURES:
            shutil.copy2(fixtures / name, install / name)
        for name in ("Local", "Roaming", "Temp", "resource-cache", "data"):
            (install / name).mkdir()
        (install / "data/settings.json").write_text(json.dumps(dict(schemaVersion=1,
            sections=dict(autosave=dict(enabled=False), history=HISTORY_SETTINGS))), encoding="utf-8")
        project = install / "accessory-motion-native.pmm"
        copied_hashes = {name: digest(install / name) for name in FIXTURES}
        if any(copied_hashes[name] != hashes["generated:" + name] for name in FIXTURES):
            raise RuntimeError("Fixture copy differs from its generated source")
        report.update(installation=str(install), project=str(project), copiedFixtureHashesBefore=copied_hashes,
                      installationBefore=installation_contract(install))
        for label in (("cold", "warm") if args.cold_warm else ("cold",)):
            result = run_pass(install, project, inputs, bool(args.mme), output / label, args.startup_timeout,
                              read_only_scope=args.read_only_scope)
            report["runs"].append(result)
            if not result["passed"]:
                raise RuntimeError(f"{label} failed: {result.get('error')}")
        if args.cold_warm and args.mme:
            cache = [row.get("mmeCacheDirectory") for row in report["runs"]]
            report["sameMmeCache"] = bool(cache[0]) and cache[0] == cache[1]
            if not report["sameMmeCache"]:
                raise RuntimeError(f"Cold/warm MME did not use the same cache: {cache}")
        report["installationAfter"] = installation_contract(install)
        report["copiedFixtureHashesAfter"] = {name: digest(install / name) for name in FIXTURES}
        if report["copiedFixtureHashesAfter"] != copied_hashes:
            raise RuntimeError("Ordinary UI run modified a fixture; the runner never issues Save")
    except Exception as error:
        report.update(error=repr(error), traceback=traceback.format_exc())
    finally:
        if "installation" in report:
            install = Path(report["installation"])
            try:
                report["installationAfter"] = installation_contract(install)
                report["copiedFixtureHashesAfter"] = {
                    name: digest(install / name) if (install / name).is_file() else None for name in FIXTURES}
                if report["copiedFixtureHashesAfter"] != report["copiedFixtureHashesBefore"]:
                    raise RuntimeError("A disposable fixture changed; no Save command is permitted")
            except Exception as error:
                report["installationFinalCheckError"] = repr(error)
                report.setdefault("error", repr(error))
        report["inputHashesBefore"] = hashes
        report["inputHashesAfter"] = {name: digest(path) if path.is_file() else None for name, path in original_files.items()}
        report["sourceFilesUnchanged"] = report["inputHashesAfter"] == hashes
        if not report["sourceFilesUnchanged"]:
            report["error"] = "A read-only source or generated fixture changed during the run"
        report["passed"] = bool(report["runs"]) and not report.get("error") and report["sourceFilesUnchanged"]
        report["ordinaryHistoryComplete"] = bool(report["passed"] and not args.read_only_scope and
            all(row.get("fullHistoryAcceptance", False) for row in report["runs"]))
        report["historyTested"] = any(row.get("historyTested", False) for row in report["runs"])
        report["fullHistoryAcceptance"] = report["ordinaryHistoryComplete"]
        (output / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(json.dumps(dict(report=str(output / "report.json"), passed=report["passed"],
            acceptanceScope=report["acceptanceScope"], readOnlyScope=report["readOnlyScope"],
            ordinaryHistoryComplete=report["ordinaryHistoryComplete"])), flush=True)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
