"""Exercise real legacy mirror parent writes on a private, non-input desktop.

The writer is a manifestless reference-header legacy plugin. Its owned menu
callback edits two accessories at once; the independent observer only reads
mms.scene/evaluation. All inputs are copied, and every negative callback gets a
fresh ordinary host because a rejected legacy package can be retired.
"""
import argparse
import codecs
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import ntpath
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import subprocess
import sys
import time
import traceback

import psutil

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
from legacy_mmd_cache import is_mme_generation
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name
from facade_parent_key_evidence import compare_captures
from run_accessory_motion_probe import FIXTURES, generate
from run_model_import_probe import ModelImportEditor
from run_facade_native_attachment_probe import (
    current_frame, discard_prompt, history_command, installation_contract, visible_dialogs,
)
from run_facade_native_flags_probe import (
    ORIGINAL_MME_SHA256, desktop_receipt, digest, expected_mme_image, owned_windows, send, text, u,
)

NATIVE_CLASS = "MMS.FacadeParentWrite.Observer"
READ_MESSAGE = "MMS.FacadeParentWrite.Read.v1"
UNOWNED_MESSAGE = "MMS.FacadeParentWrite.Unowned.v1"
PREFIX = "MMS.FacadeParentWrite."
PROBES = ("facade_parent_write_native_probe.dll", "facade_parent_write_legacy_probe.dll")
ACTIONS = dict(bind01=1, bind10=2, noop=3, invalid_bone=4, invalid_parent=5,
               mixed_camera=6, mixed_pose=7, mixed_pointer=8, throw=9, unhandled=10)
NEGATIVE_CASES = ("invalid_bone", "invalid_parent", "mixed_camera", "mixed_pose",
                  "mixed_pointer", "unowned", "throw", "unhandled")
HISTORY_SETTINGS = dict(recordAdjustments=False, steps=64, memoryMiB=256)
PROPERTY_NAMES = ("Status", "Count", "Models", "Parent0", "Bone0", "Parent1", "Bone1",
                  "Keys0", "Keys1", "KeysExact", "ReferencesChanged", "SceneGeneration",
                  "Generation0", "Generation1", "ModelGeneration", "Id0Lo", "Id0Hi", "Id1Lo", "Id1Hi",
                  "RestoredKeysExact", "Restorations", "KeysCaptured", "ModelIdLo", "ModelIdHi")


def accessory_load_filename(value):
    if (not value or PureWindowsPath(value).name != value or Path(value).suffix.casefold() != ".x"
            or value.endswith((" ", ".")) or any(ch in '<>:"/\\|?*' or ord(ch) < 32 for ch in value)):
        raise argparse.ArgumentTypeError("--accessory-load-name must be one legal .x filename, without directories")
    try:
        if len(value.encode("utf-16-le", errors="strict")) // 2 > 255:
            raise ValueError("filename exceeds 255 UTF-16 code units")
    except (UnicodeError, ValueError) as error:
        raise argparse.ArgumentTypeError(str(error)) from error
    if re.fullmatch(r"(?:CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?:\..*)?", value, re.IGNORECASE):
        raise argparse.ArgumentTypeError("--accessory-load-name cannot name a Windows device")
    if value.casefold() == "triangle.x":
        return "triangle.x"
    if value.casefold() in {name.casefold() for name in FIXTURES}:
        raise argparse.ArgumentTypeError("--accessory-load-name cannot replace another original fixture")
    return value


def emm_object_paths(payload):
    if payload.startswith((codecs.BOM_UTF16_LE, codecs.BOM_UTF16_BE)):
        lines, outer = payload.decode("utf-16", errors="strict").split("\n"), "utf-16-bom"
    elif payload.startswith(codecs.BOM_UTF8):
        lines, outer = payload.decode("utf-8-sig", errors="strict").split("\n"), "utf-8-bom"
    else:
        lines, outer = payload.split(b"\n"), "ansi"
    inside, sections, paths, keys = False, 0, [], set()
    for line in lines:
        binary = isinstance(line, bytes)
        line = line.strip(b" \t\r" if binary else " \t\r")
        if not line or line.startswith((b";", b"#") if binary else (";", "#")):
            continue
        if line.startswith(b"[" if binary else "[") and line.endswith(b"]" if binary else "]"):
            section = line[1:-1].strip().lower()
            inside = section == (b"object" if binary else "object")
            sections += int(inside)
            if sections > 1:
                raise RuntimeError("Saved EMM contains duplicate [Object] sections")
            continue
        if not inside:
            continue
        equal = b"=" if binary else "="
        if equal not in line:
            if line.lower().startswith(b"acs" if binary else "acs"):
                raise RuntimeError("Saved EMM contains a malformed Acs entry")
            continue
        key, value = (part.strip() for part in line.split(equal, 1))
        if not key.lower().startswith(b"acs" if binary else "acs"):
            continue
        key = key.decode("ascii", errors="strict") if binary else key
        if not re.fullmatch(r"Acs[0-9]+", key, re.IGNORECASE) or key.casefold() in keys:
            raise RuntimeError(f"Saved EMM contains an invalid or duplicate Acs key: {key!r}")
        keys.add(key.casefold())
        if binary:
            if value.startswith(codecs.BOM_UTF8):
                decoded, encoding = value[len(codecs.BOM_UTF8):].decode("utf-8", errors="strict"), "utf-8-value-bom"
            else:
                decoded, encoding = value.decode("mbcs", errors="strict"), "windows-acp"
        else:
            decoded, encoding = value, outer
        if "\0" in decoded:
            raise RuntimeError(f"Saved EMM contains a NUL in {key}")
        paths.append(dict(key=key, path=decoded, valueEncoding=encoding))
    if sections != 1:
        raise RuntimeError("Saved EMM does not contain exactly one [Object] section")
    return dict(outerEncoding=outer, storedObjectPaths=paths)


def lexical_absolute_path(value):
    path = PureWindowsPath(value)
    return ntpath.normcase(ntpath.normpath(str(path))) if path.is_absolute() else None


def verify_saved_accessory_path(project, loaded_path, report=None):
    emm = project.with_suffix(".emm")
    payload = emm.read_bytes()
    result = dict(project=str(project), emmPath=str(emm), emmSHA=hashlib.sha256(payload).hexdigest(),
                  ordinaryLoadedAccessoryPath=loaded_path, pathValidationPassed=False)
    if report is not None:
        report.setdefault("savedEmmPathChecks", []).append(result)
    try:
        result.update(emm_object_paths(payload))
    except (UnicodeError, RuntimeError) as error:
        result.update(storedObjectPaths=None, decodingError=repr(error))
        raise
    expected = lexical_absolute_path(loaded_path)
    if expected is None:
        raise RuntimeError("The actual ordinary accessory Load did not use an absolute path")
    paths = result["storedObjectPaths"]
    matched = [row["key"] for row in paths if lexical_absolute_path(row["path"]) == expected]
    result.update(exactLexicalAbsolutePathMatches=matched,
                  pathComparison="full Windows lexical absolute path; no basename, filesystem existence or encoding guesses")
    if len(paths) != 2 or len(matched) != 1:
        raise RuntimeError(f"Saved EMM must preserve exactly one of two Acs paths as the full ordinary Load path: "
                           f"loaded={loaded_path!r}, stored={paths!r}, matches={matched!r}")
    result["pathValidationPassed"] = True
    return result


def find_native(pid):
    found, after = [], None
    while window := u.FindWindowExW(w.HWND(-3), after, NATIVE_CLASS, None):
        owner = w.DWORD()
        u.GetWindowThreadProcessId(window, c.byref(owner))
        if owner.value == pid:
            found.append(window)
        after = window
    if len(found) > 1:
        raise RuntimeError(f"Duplicate independent observers: {found}")
    return found[0] if found else None


def properties(window):
    return {name: int(u.GetPropW(window, PREFIX + name) or 0) for name in PROPERTY_NAMES}


def parents(value):
    return [[value["Parent0"], value["Bone0"]], [value["Parent1"], value["Bone1"]]]


def observe(process, main, native, messages, report, label, expected, *, stage=2, legacy=True, models=1):
    if process.poll() is not None or not u.IsWindowEnabled(main):
        raise RuntimeError(f"{label}: ordinary host unavailable")
    before = current_frame(main)
    result = send(native, messages[0], stage)
    value = properties(native)
    row = dict(label=label, nativeResult=result, native=value, stage=stage,
               frameBefore=before, frameAfter=current_frame(main), immediateObservation=True)
    report["steps"].append(row)
    if result or value["Status"] != 1 or value["Count"] != len(expected) or value["Models"] != models:
        raise RuntimeError(f"{label}: independent native observation failed: {row}")
    if parents(value)[:len(expected)] != expected or before != 0 or row["frameAfter"] != before:
        raise RuntimeError(f"{label}: same-frame relations differ: {row}; expected={expected}")
    if stage == 2 and value["KeysExact"] != 1:
        raise RuntimeError(f"{label}: exact same-scene key comparison was not published")
    if stage in (6, 7) and (value["RestoredKeysExact"] != 1 or not value["Restorations"]):
        raise RuntimeError(f"{label}: original key bytes at the independently validated restored reference differ")
    if stage == 5 and value["KeysCaptured"]:
        raise RuntimeError(f"{label}: temporary deleted-state keys must not replace the original membership baseline")
    if legacy:
        send(main, messages[0], 0)
        old = properties(main)
        row["legacy"] = old
        if (old["Status"] != 1 or old["Count"] != len(expected) or old["Models"] != models
                or parents(old)[:len(expected)] != expected):
            raise RuntimeError(f"{label}: public legacy getter differs from native: {row}")
    print(json.dumps(dict(label=label, native=parents(value), keysExact=bool(value["KeysExact"]),
                          legacyCompared=legacy), ensure_ascii=False), flush=True)
    return value


def wait_ready(process, project, timeout):
    deadline, last = time.monotonic() + timeout, None
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"Host exited during ordinary startup: {process.returncode}")
        dialogs = visible_dialogs(process.pid)
        if dialogs:
            raise RuntimeError(f"Unexpected startup dialog, left unanswered: {dialogs}")
        mains = [hwnd for hwnd, kind, _ in owned_windows(process.pid) if kind == "Polygon Movie Maker"]
        native = find_native(process.pid)
        if len(mains) == 1 and native and u.IsWindowEnabled(mains[0]):
            main = mains[0]
            if project.name.casefold() in text(main).casefold():
                messages = tuple(u.RegisterWindowMessageW(name) for name in (READ_MESSAGE, UNOWNED_MESSAGE))
                if not all(messages):
                    raise c.WinError(c.get_last_error())
                base = int(u.GetPropW(main, PREFIX + "CommandBase") or 0)
                # Native Start precedes ordinary legacy/MME startup. The main
                # title and observer HWND can already exist while that GUI
                # thread is still loading plugins. Do not synchronously enter
                # the observer until the writer's real start/menu publication
                # proves this startup phase has finished.
                if not base:
                    last = dict(commandBase=0, phase="waiting for ordinary legacy writer start")
                    time.sleep(.1)
                    continue
                status = send(native, messages[0], 0)
                last = dict(status=status, value=properties(native), commandBase=base)
                if status == 0 and last["value"]["Status"] == 1 and base:
                    return main, native, messages, base
        time.sleep(.1)
    raise RuntimeError(f"Ordinary parent writer/observer startup not ready: {last}")


def owned_command(process, main, base, action, report):
    command = base + action - 1
    u.GetMenu.argtypes, u.GetMenu.restype = [w.HWND], w.HMENU
    u.GetMenuState.argtypes, u.GetMenuState.restype = [w.HMENU, w.UINT, w.UINT], w.UINT
    menu = u.GetMenu(main)
    state = u.GetMenuState(menu, command, 0)
    if state == 0xffffffff or state & 3 or not 0x8000 <= command < 0xc000:
        raise RuntimeError(f"Writer command is not an enabled real registered menu item: {command:#x}/{state:#x}")
    before = current_frame(main)
    result = send(main, 0x111, command, 0)
    report["ordinaryCommands"].append(dict(command=command, action=action, menuState=state,
        result=result, lParam=0, notification="owned WM_COMMAND", frameBefore=before, frameAfter=current_frame(main)))
    if before != 0 or current_frame(main) != before:
        raise RuntimeError("Owned parent callback moved the current frame")
    return result


def history(editor, process, main, command, report):
    before = current_frame(main)
    row = history_command(editor, process, main, command)
    row.update(frameBefore=before, frameAfter=current_frame(main))
    report["ordinaryCommands"].append(row)
    if before != 0 or row["frameAfter"] != before:
        raise RuntimeError("Ordinary Undo/Redo moved the playhead")


def history_enabled(main, command):
    button = u.GetDlgItem(main, command)
    if not button:
        raise RuntimeError(f"Missing ordinary history control {command}")
    return bool(u.IsWindowEnabled(button))


def open_saved(editor, process, main, native, project, report, timeout):
    editor.post(main, 0x111, 205)
    answered = set()

    def dialog():
        for hwnd, title in visible_dialogs(process.pid):
            if hwnd not in answered and discard_prompt(hwnd, main, process, report, "open-saved"):
                answered.add(hwnd)
                return None
        return editor.file_dialog()

    edit, button = editor.wait(dialog, "ordinary File/Open dialog", timeout=timeout)
    value = c.create_unicode_buffer(str(project))
    if not editor.send(edit, 0x0c, 0, c.addressof(value)):
        raise RuntimeError("File/Open rejected the disposable saved project path")
    editor.post(button, 0xf5)
    editor.wait(lambda: project.name.casefold() in text(main).casefold() and u.IsWindowEnabled(main)
                and not visible_dialogs(process.pid), "ordinary project reopen", timeout=timeout)
    if find_native(process.pid) != native:
        raise RuntimeError("Open replaced the independently verified observer window")
    report["ordinaryCommands"].append(dict(command=205, entry="File/Open", project=str(project)))


def save_as(editor, process, main, project, report, timeout):
    if project.exists():
        raise RuntimeError(f"Refusing to overwrite an existing project: {project}")
    path_mode = report.get("accessoryPathAcceptance", {}).get("enabled", False)
    if path_mode and project.with_suffix(".emm").exists():
        raise RuntimeError(f"Refusing to overwrite existing EMM evidence: {project.with_suffix('.emm')}")
    editor.save_as(main, project)
    editor.wait(lambda: u.IsWindowEnabled(main) and not visible_dialogs(process.pid)
                and project.name.casefold() in text(main).casefold(), "ordinary Save As completion", timeout=timeout)
    report["ordinaryCommands"].append(dict(command=208, entry="File/Save As", project=str(project)))
    evidence = None
    if path_mode:
        loaded_path = report.get("ordinaryLoadedAccessoryPath")
        if not loaded_path:
            raise RuntimeError("Unicode accessory verification requires a completed ordinary accessory Load")
        emm = project.with_suffix(".emm")
        editor.wait(lambda: project.is_file() and emm.is_file() and project.stat().st_size > 0 and emm.stat().st_size > 0,
                    "ordinary paired PMM and EMM Save As", timeout=timeout)
        evidence = verify_saved_accessory_path(project, loaded_path, report)
    result = dict(path=str(project), sha256=digest(project), bytes=project.stat().st_size)
    if evidence is not None:
        result.update(evidence)
    return result


def delete_parent(editor, process, main, report, timeout):
    # A prior real CBN_SELCHANGE selects the fixture's sole model. This is the
    # ordinary model Delete button and its owned confirmation, never native edit.
    control = u.GetDlgItem(main, 437)
    if not control or not u.IsWindowEnabled(control):
        raise RuntimeError("Ordinary model Delete is unavailable after selecting the fixture model")
    editor.post(main, 0x111, 437, control)
    titles = ("モデル削除", "Delete model", "删除模型")

    def confirmation():
        dialogs = visible_dialogs(process.pid)
        for hwnd, title in dialogs:
            if title not in titles:
                raise RuntimeError(f"Unexpected model deletion dialog, left unanswered: {title}")
            owner = w.DWORD()
            tid = u.GetWindowThreadProcessId(hwnd, c.byref(owner))
            if owner.value != process.pid or tid != process.tid or u.GetWindow(hwnd, 4) != main:
                raise RuntimeError("Delete model confirmation does not belong to the verified main window")
            button = u.GetDlgItem(hwnd, 1)
            if not button or not u.GetDlgItem(hwnd, 2):
                raise RuntimeError("Delete model confirmation is not the expected OK/Cancel contract")
            return hwnd, button

    dialog, button = editor.wait(confirmation, "ordinary model Delete confirmation", timeout=timeout)
    editor.post(button, 0xf5)
    editor.wait(lambda: not u.IsWindow(dialog) and u.IsWindowEnabled(main) and not visible_dialogs(process.pid),
                "ordinary model Delete completion", timeout=timeout)
    report["ordinaryCommands"].append(dict(command=437, entry="Model/Delete", hwnd=int(control),
        confirmation=dict(hwnd=int(dialog), button=1, action="IDOK")))


def membership_history(editor, process, main, native, messages, base, report, timeout):
    forward, reverse, empty = [[1, 1], [1, 2]], [[1, 2], [1, 1]], [[0, 0], [0, 0]]
    # Open has already produced fresh references and an empty history. Select
    # the model before the two writes, so deletion needs no hidden mode change
    # between their final live readback and the real Delete command.
    editor.choose(main, 436, 1)
    report["ordinaryCommands"].append(dict(control=436, row=1, notification="CBN_SELCHANGE"))
    for action, expected, label in ((1, forward, "first parent batch before model membership history"),
                                    (2, reverse, "second parent batch before model membership history")):
        if owned_command(process, main, base, action, report) != 0x6a00 + action:
            raise RuntimeError(f"{label}: actual owned callback did not commit")
        observe(process, main, native, messages, report, label, expected)
    original = observe(process, main, native, messages, report,
        "immutable original model, both children, stable bones and registered keys", reverse, stage=4)
    delete_parent(editor, process, main, report, timeout)
    observe(process, main, native, messages, report, "ordinary model deletion detaches both retained children",
            empty, stage=5, models=0)
    history(editor, process, main, 400, report)
    restored = observe(process, main, native, messages, report,
        "Undo model deletion restores reverse pair, stable bones and original keys at new parent generation",
        reverse, stage=6)
    history(editor, process, main, 400, report)
    observe(process, main, native, messages, report,
        "Undo older two-accessory parent batch after model restoration", forward, stage=7)
    history(editor, process, main, 401, report)
    observe(process, main, native, messages, report,
        "Redo older two-accessory parent batch at the restored parent", reverse, stage=7)
    history(editor, process, main, 401, report)
    observe(process, main, native, messages, report,
        "Redo model deletion detaches both children again", empty, stage=5, models=0)
    history(editor, process, main, 400, report)
    restored_again = observe(process, main, native, messages, report,
        "Undo redone deletion retains original stable identities and exact expected key payloads",
        reverse, stage=6)
    identity = ("ModelIdLo", "ModelIdHi")
    children = ("Id0Lo", "Id0Hi", "Generation0", "Id1Lo", "Id1Hi", "Generation1")
    for value in (restored, restored_again):
        if any(value[name] != original[name] for name in (*identity, *children)):
            raise RuntimeError("Membership replay changed an original stable model ID or either exact child reference")
        if value["ModelGeneration"] == original["ModelGeneration"]:
            raise RuntimeError("Undo model deletion reused the original model generation")
    if (restored_again["ModelGeneration"] == restored["ModelGeneration"] or
            restored["Restorations"] != 1 or restored_again["Restorations"] != 2):
        raise RuntimeError("Second model restoration did not have a fresh independently validated generation")
    report["modelDeletionHistory"] = dict(tested=True, usedOrdinaryModelDelete=True,
        deletionCommand=437, undoCommand=400, redoCommand=401, restorationCount=2,
        originalModelGeneration=original["ModelGeneration"],
        restoredModelGenerations=[restored["ModelGeneration"], restored_again["ModelGeneration"]],
        modelStableIdPreserved=True, childReferencesPreserved=True, stableBonesPreserved=True,
        originalKeyEvidenceRetained=True, olderParentBatchUndoRedoPassed=True,
        historyBaselineRebuilt=False, temporaryDeletedKeysRebased=False,
        keyComparison="The immutable original key copy changes only an exact original parentModel reference to the independently validated restored model ref; every other byte stays exact.")


def prepare_pair(editor, process, main, native, messages, install, report, timeout, accessory_load_name="triangle.x"):
    observe(process, main, native, messages, report, "original generated one-accessory fixture", [[0, 0]], stage=0)
    editor.post(main, 0x111, 472)  # Ordinary accessory Load, not a private provider or fake mirror.
    edit, button = editor.wait(editor.file_dialog, "ordinary second-accessory Load dialog", timeout=timeout)
    path = c.create_unicode_buffer(str(install / accessory_load_name))
    if not editor.send(edit, 0x0c, 0, c.addressof(path)):
        raise RuntimeError(f"Accessory Load rejected {accessory_load_name}")
    editor.post(button, 0xf5)
    editor.wait(lambda: u.IsWindowEnabled(main) and not visible_dialogs(process.pid)
                and send(native, messages[0], 0) == 0 and properties(native)["Count"] == 2,
                "ordinary second accessory import", timeout=timeout)
    report["ordinaryCommands"].append(dict(command=472, entry="Accessory/Load", path=path.value))
    if accessory_load_name != "triangle.x":
        report["ordinaryLoadedAccessoryPath"] = path.value
    checkpoint = observe(process, main, native, messages, report, "two real accessories before baseline Save As",
                         [[0, 0], [0, 0]], stage=1)
    if checkpoint["Keys0"] < 5 or checkpoint["Keys1"] < 1:
        raise RuntimeError("Fixture does not contain the authored five-key source and a real imported accessory key")
    project = install / "pair-baseline.pmm"
    report["pairBaseline"] = save_as(editor, process, main, project, report, timeout)
    open_saved(editor, process, main, native, project, report, timeout)
    fresh = observe(process, main, native, messages, report, "baseline Open resets ordinary history and native references",
                    [[0, 0], [0, 0]], stage=3)
    if fresh["ReferencesChanged"] != 1 or history_enabled(main, 400) or history_enabled(main, 401):
        raise RuntimeError("Baseline Open did not replace references and reset Undo/Redo")
    report.update(pairFixtureUsedOrdinaryLoad=True, baselineHistoryReset=True,
                  crossReloadKeyBytesCompared=False)
    return project


def positive(editor, process, main, native, messages, base, install, report, timeout):
    empty, forward, reverse = [[0, 0], [0, 0]], [[1, 1], [1, 2]], [[1, 2], [1, 1]]
    for action, label, expected in ((1, "one owned callback binds bone zero and bone one", forward),):
        result = owned_command(process, main, base, action, report)
        if result != 0x6a00 + action:
            raise RuntimeError(f"Valid two-row callback did not finish successfully: {result}")
        observe(process, main, native, messages, report, label, expected)
    history(editor, process, main, 400, report)
    observe(process, main, native, messages, report, "one ordinary Undo restores both rows", empty)
    if history_enabled(main, 400) or not history_enabled(main, 401):
        raise RuntimeError("Two-row callback was split into multiple history entries")
    if owned_command(process, main, base, ACTIONS["noop"], report) != 0x6a03 or not history_enabled(main, 401):
        raise RuntimeError("A two-row NoOp cleared the existing Redo entry")
    observe(process, main, native, messages, report, "NoOp preserves both rows and Redo", empty)
    history(editor, process, main, 401, report)
    observe(process, main, native, messages, report, "one ordinary Redo restores both bound rows", forward)
    if history_enabled(main, 401):
        raise RuntimeError("Two-row callback created multiple Redo entries")
    if owned_command(process, main, base, ACTIONS["bind10"], report) != 0x6a02:
        raise RuntimeError("Second genuine batch callback did not commit")
    observe(process, main, native, messages, report, "same-frame unregistered reverse binding", reverse)
    if report.get("keyEvidenceFile"):
        result = send(native, messages[0], 8)
        if result or properties(native)["Status"] != 1 or not Path(report["keyEvidenceFile"]).is_file():
            raise RuntimeError(f"Pre-Save As read of complete registered keys failed: {result}")
    saved = install / "unregistered-pair.pmm"
    report["savedProject"] = save_as(editor, process, main, saved, report, timeout)
    observe(process, main, native, messages, report, "Save As preserves unregistered pair and exact keys", reverse)
    open_saved(editor, process, main, native, saved, report, timeout)
    value = observe(process, main, native, messages, report, "Open preserves unregistered pair with new references",
                    reverse, stage=3)
    if not value["ReferencesChanged"] or digest(saved) != report["savedProject"]["sha256"]:
        raise RuntimeError("Saved relation Open did not replace references or modified the new saved PMM")
    report.update(singleCallbackTwoAttachments=True, singleUndoRedo=True, noOpPreservedRedo=True,
                  explicitCommitWithAdjustmentsDisabled=True, sameFrameNativeLegacyEqual=True,
                  unregisteredSaveReopenPassed=True, sameSceneKeyBytesComparedExactly=True,
                  crossReloadKeyBytesCompared=False)
    membership_history(editor, process, main, native, messages, base, report, timeout)


def negative(case, editor, process, main, native, messages, base, report):
    empty = [[0, 0], [0, 0]]
    observe(process, main, native, messages, report, "negative fresh scene key checkpoint", empty, stage=1)
    if history_enabled(main, 400) or history_enabled(main, 401):
        raise RuntimeError("Negative case did not begin with empty ordinary history")
    action = ACTIONS.get(case, ACTIONS["bind01"])
    if case == "unowned":
        before = current_frame(main)
        result = send(main, messages[1], ACTIONS["bind01"], 0)
        report["ordinaryCommands"].append(dict(message=UNOWNED_MESSAGE, action=action, result=result,
            owned=False, frameBefore=before, frameAfter=current_frame(main)))
    else:
        result = owned_command(process, main, base, action, report)
    # Do not require a now-retired legacy package to answer its observer message.
    # The native DLL has an independent lifetime and never reads the mirror.
    observe(process, main, native, messages, report, case + ": whole host scene remains unbound",
            empty, legacy=False)
    if history_enabled(main, 400) or history_enabled(main, 401):
        raise RuntimeError(f"Rejected {case} callback published a history entry")
    report.update(wholeBatchRejected=True, earlierValidRowNotPublished=True,
                  sameSceneKeyBytesComparedExactly=True, hostCallbackResult=result,
                  cameraDraftIndependentlyCompared=False, accessoryLocalDraftIndependentlyCompared=False)


def mapped_modules(process, install, inputs):
    host = psutil.Process(process.pid)
    exe = Path(host.exe()).resolve()
    if exe != install / "MikuMikuStudio.exe" or digest(exe) != inputs[exe.name]["sha256"]:
        raise RuntimeError(f"Mapped host differs from the copied input: {exe}")
    paths = sorted({Path(item.path).resolve() for item in host.memory_maps() if Path(item.path).suffix.casefold() == ".dll"})
    if any(path.name.casefold() in ("mmhack.dll", "mmdplugin.dll") for path in paths):
        raise RuntimeError("A separate compatibility DLL was mapped")
    checked = {exe.name: dict(path=str(exe), sha256=digest(exe))}
    for name in ("MMDFacade.dll", *PROBES):
        found = [path for path in paths if path.name.casefold() == name.casefold()]
        if len(found) != 1 or not found[0].is_relative_to(install) or digest(found[0]) != inputs[name]["sha256"]:
            raise RuntimeError(f"Mapped {name} does not uniquely match the disposable input: {found}")
        checked[name] = dict(path=str(found[0]), sha256=digest(found[0]))
    effects = [path for path in paths if path.name.casefold() == "mmeffect.dll"]
    expected, changes = expected_mme_image(inputs["MMEffect.dll"]["path"])
    if len(effects) != 1 or not is_mme_generation(install, effects[0].parent) or effects[0].read_bytes() != expected:
        raise RuntimeError(f"Pinned original MME was not mapped with exactly the permitted import rewrite: {effects}")
    checked["MMEffect.dll"] = dict(path=str(effects[0]), sha256=digest(effects[0]),
        originalSourceSha256=ORIGINAL_MME_SHA256, exactImportRewriteVerified=True, rewrittenRanges=changes)
    return dict(checked=checked, allMappedDllPaths=[str(path) for path in paths])


def close_normal(process, main, native, report):
    if not u.PostMessageW(main, 0x10, 0, 0):
        raise c.WinError(c.get_last_error())
    answered, deadline = set(), time.monotonic() + 45
    while process.poll() is None and time.monotonic() < deadline:
        for hwnd, title in visible_dialogs(process.pid):
            if hwnd not in answered:
                if not discard_prompt(hwnd, main, process, report, "close"):
                    raise RuntimeError(f"Unexpected shutdown dialog, left unanswered: {title}")
                answered.add(hwnd)
        try:
            process.wait(.02)
        except subprocess.TimeoutExpired:
            pass
    if process.poll() is None:
        raise RuntimeError("Host did not complete normal shutdown")
    report.update(exitCode=process.wait(5), mainWindowDestroyed=not bool(u.IsWindow(main)),
                  nativeWindowDestroyed=not bool(u.IsWindow(native)))
    report["normalHostExit"] = report["exitCode"] == 0
    if not report["normalHostExit"] or not report["mainWindowDestroyed"] or not report["nativeWindowDestroyed"]:
        raise RuntimeError("Normal host exit and observer destruction were not verified")


def verify_trace(trace, writer_log, report):
    value = trace.read_text(encoding="utf-8", errors="replace")
    found = re.search(r"LEGACY_MMD (\S+) loaded [^\r\n]*[\\/]facade_parent_write_legacy_probe\.dll sha256=[0-9a-f]{64}", value, re.I)
    if not found or not re.fullmatch(r"auto\.legacy\.[0-9a-f]{16}", found[1]):
        raise RuntimeError("Host did not confirm manifestless legacy writer discovery")
    if f"LEGACY_MMD {found[1]} started (window_observer_v4)" not in value:
        raise RuntimeError("Legacy writer factory/start was not confirmed")
    if "native DLL discovered without a manifest" not in value or "LEGACY_MME " not in value:
        raise RuntimeError("Trace did not confirm native discovery and real MME")
    case = report["case"]
    log = "" if case == "reload_keys" and not writer_log.exists() else writer_log.read_text(encoding="ascii")
    attempts = [int(action) for action in re.findall(r"action=(\d+) phase=two-mirror-rows-written", log)]
    expected = [1, 3, 2, 1, 2] if case == "positive" else ([] if case in ("prepare", "reload_keys") else [ACTIONS.get(case, 1)])
    if attempts != expected:
        raise RuntimeError(f"Actual completed mirror write attempts differ from requested cases: {attempts} != {expected}")
    if case == "throw" and "window result callback threw; stopping package" not in value:
        raise RuntimeError("The deliberate exception did not reach the real legacy callback boundary")
    report.update(legacyWriterId=found[1], writerAttempts=attempts,
                  manifestlessLoadingConfirmed=True, originalMmeMapped=True)


def run_case(case, install, project, inputs, record, timeout, prepare=False, accessory_load_name="triangle.x",
             capture_keys=False):
    record.mkdir()
    report = dict(case=case, passed=False, steps=[], ordinaryCommands=[], normalHostExit=False,
        registrationInvoked=False, seekInvoked=False, nativePoseTestBindingRequested=False,
        recordAdjustments=False, fullMmdHeaderCompatibility=False, globalGoalComplete=False,
        acceptanceScope="two-accessory legacy parent-field writeback via ordinary host history")
    if accessory_load_name != "triangle.x":
        report["accessoryPathAcceptance"] = dict(enabled=True, loadName=accessory_load_name,
            scope="exact EMM paths at existing Save As checkpoints plus unchanged parent-model deletion/Undo/Redo checks",
            accessoryDeletionTested=False, allPluginCompatibilityTested=False,
            privateEmmAutoSaveEnabled=True)
        report["additionalAccessoryCopyHashBefore"] = digest(install / accessory_load_name)
    trace, writer_log = record / "host-trace.log", record / "writer.log"
    fixture_hashes = {name: digest(install / name) for name in FIXTURES}
    report["copiedFixtureHashesBefore"] = fixture_hashes
    env = dict(os.environ, LOCALAPPDATA=str(install / "Local"), APPDATA=str(install / "Roaming"),
        TEMP=str(install / "Temp"), TMP=str(install / "Temp"), MMS_TEST_DISABLE_IME="1",
        MMS_CACHE_MANAGER_DIR=str(install / "resource-cache"), MIKUMIKUSTUDIO_TRACE_FILE=str(trace),
        MMS_TEST_TEXT_SERVICE_DIR=str(record / "text-service"), MMS_TEST_PARENT_WRITE_LOG=str(writer_log))
    env.pop("MMS_PLUGIN_TEST_DIR", None)
    env.pop("MMS_TEST_PARENT_KEY_DUMP", None)
    if capture_keys:
        report["keyEvidenceFile"] = env["MMS_TEST_PARENT_KEY_DUMP"] = str(record / "keys.bin")
    previous = os.environ.get("MMS_TEST_TEXT_SERVICE_DIR")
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
                    raise RuntimeError("Host and runner did not share the non-input private desktop")
                main, native, messages, base = wait_ready(process, project, timeout)
                for name, hwnd in (("mainWindow", main), ("observerWindow", native)):
                    receipt = desktop_receipt(hwnd, process.pid, desktop, main=main)
                    if receipt["receivesInput"] or receipt["tid"] != process.tid:
                        raise RuntimeError(f"Invalid private-desktop window receipt: {receipt}")
                    report[name] = receipt
                report.update(receivesInput=False, commandBase=base,
                              loadedModules=mapped_modules(process, install, inputs))
                editor = ModelImportEditor(process)
                try:
                    if prepare:
                        prepare_pair(editor, process, main, native, messages, install, report, timeout, accessory_load_name)
                    else:
                        if case == "reload_keys":
                            open_saved(editor, process, main, native, install / "pair-baseline.pmm", report, timeout)
                        observe(process, main, native, messages, report, "fresh pair checkpoint", [[0, 0], [0, 0]], stage=1)
                    if case == "positive":
                        positive(editor, process, main, native, messages, base, install, report, timeout)
                    elif case == "reload_keys":
                        open_saved(editor, process, main, native, install / "unregistered-pair.pmm", report, timeout)
                        observe(process, main, native, messages, report, "independent Open of the unregistered reverse pair",
                                [[1, 2], [1, 1]], stage=8)
                    elif case != "prepare":
                        negative(case, editor, process, main, native, messages, base, report)
                finally:
                    if process.poll() is None:
                        close_normal(process, main, native, report)
                    report["systemExitCode"] = process.wait(0)
                    report["exitCodeSource"] = "GetExitCodeProcess on retained CreateProcessW handle"
                if not report["normalHostExit"]:
                    raise RuntimeError(f"Host exited before ordinary Close: {report['systemExitCode']}")
        verify_trace(trace, writer_log, report)
        settings = json.loads((install / "data/settings.json").read_text("utf-8-sig"))
        if settings.get("sections", {}).get("history", {}).get("recordAdjustments") is not False:
            raise RuntimeError("The private explicit-only history preference changed")
        report["passed"] = True
    except Exception as error:
        report.update(error=repr(error), traceback=traceback.format_exc())
    finally:
        if previous is None:
            os.environ.pop("MMS_TEST_TEXT_SERVICE_DIR", None)
        else:
            os.environ["MMS_TEST_TEXT_SERVICE_DIR"] = previous
        report["copiedFixtureHashesAfter"] = {
            name: digest(install / name) if (install / name).is_file() else None for name in FIXTURES}
        if report["copiedFixtureHashesAfter"] != fixture_hashes:
            report.update(passed=False, error="An original copied fixture changed; only new Save As outputs are authorized")
        if accessory_load_name != "triangle.x":
            extra = install / accessory_load_name
            report["additionalAccessoryCopyHashAfter"] = digest(extra) if extra.is_file() else None
            if report["additionalAccessoryCopyHashAfter"] != report["additionalAccessoryCopyHashBefore"]:
                report.update(passed=False, error="The additional owned accessory copy changed")
        try:
            report["installationAfter"] = installation_contract(install)
        except Exception as error:
            report.update(passed=False, installationFinalCheckError=repr(error))
        (record / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    return report


def absolute_file(parser, path, label):
    if not path or not path.is_absolute() or not path.is_file():
        parser.error(f"{label} must be an existing absolute file path: {path}")
    return path.resolve(strict=True)


def create_install(install, sources, fixtures, pair=None, accessory_load_name="triangle.x"):
    install.mkdir()
    for name, source in sources.items():
        if name == PROBES[0]:
            target = install / "PLUGINS" / name
        elif name == PROBES[1]:
            target = install / "PLUGINS/LEGACY/parent-writer" / name
        elif name == "MMEffect.dll":
            target = install / "PLUGINS/LEGACY/mme" / name
        else:
            target = install / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    for name in FIXTURES:
        shutil.copy2(fixtures / name, install / name)
    if accessory_load_name != "triangle.x":
        accessory_load_name = accessory_load_filename(accessory_load_name)
        target = install / accessory_load_name
        if target.exists():
            raise RuntimeError(f"Additional accessory copy must be a fresh file: {target}")
        shutil.copy2(install / "triangle.x", target)
        if digest(target) != digest(install / "triangle.x"):
            raise RuntimeError("Additional accessory copy differs from the original fixture")
        (install / "PLUGINS/LEGACY/mme/MMEffect.ini").write_text("[System]\nEMMAutoSave=true\n", encoding="ascii")
    for name in ("Local", "Roaming", "Temp", "resource-cache", "data"):
        (install / name).mkdir()
    (install / "data/settings.json").write_text(json.dumps(dict(schemaVersion=1, sections=dict(
        autosave=dict(enabled=False), history=HISTORY_SETTINGS))), encoding="utf-8")
    if pair:
        shutil.copy2(pair, install / "pair-baseline.pmm")
    installation_contract(install)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("host", "native-probe", "legacy-probe", "mme", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--facade", type=Path, help="Defaults to MMDFacade.dll beside --host")
    fixture = parser.add_mutually_exclusive_group(required=True)
    fixture.add_argument("--fixture-generator", type=Path)
    fixture.add_argument("--fixture-dir", type=Path)
    parser.add_argument("--cases", nargs="+", choices=("positive", *NEGATIVE_CASES),
                        default=["positive", *NEGATIVE_CASES])
    parser.add_argument("--startup-timeout", type=float, default=180)
    parser.add_argument("--cross-reload-keys", action="store_true",
                        help="Compare all live and registered relation bytes in a second ordinary host; requires --cases positive")
    parser.add_argument("--accessory-load-name", type=accessory_load_filename, default="triangle.x",
                        help="Additional owned .x filename for ordinary second Load; nondefault names require --cases positive")
    args = parser.parse_args()
    if args.cross_reload_keys and args.cases != ["positive"]:
        parser.error("--cross-reload-keys requires --cases positive")
    if args.accessory_load_name != "triangle.x" and set(args.cases) != {"positive"}:
        parser.error("--accessory-load-name with a nondefault filename requires --cases positive")
    host = absolute_file(parser, args.host, "--host")
    sources = {"MikuMikuStudio.exe": host,
        "MMDFacade.dll": absolute_file(parser, args.facade or host.parent / "MMDFacade.dll", "--facade"),
        PROBES[0]: absolute_file(parser, args.native_probe, "--native-probe"),
        PROBES[1]: absolute_file(parser, args.legacy_probe, "--legacy-probe"),
        "MMEffect.dll": absolute_file(parser, args.mme, "--mme")}
    if digest(sources["MMEffect.dll"]) != ORIGINAL_MME_SHA256:
        parser.error("--mme must be the pinned, unmodified original MMEffect 0.37 x64: " + ORIGINAL_MME_SHA256)
    if (host.parent / "MMSNvidiaAAFix.dll").is_file():
        sources["MMSNvidiaAAFix.dll"] = host.parent / "MMSNvidiaAAFix.dll"
    generator = absolute_file(parser, args.fixture_generator, "--fixture-generator") if args.fixture_generator else None
    fixtures = args.fixture_dir.resolve(strict=True) if args.fixture_dir else None
    if fixtures and (not args.fixture_dir.is_absolute() or not fixtures.is_dir()):
        parser.error("--fixture-dir must be an existing absolute directory")
    if not args.out.is_absolute() or args.startup_timeout <= 0:
        parser.error("--out must be absolute and --startup-timeout must be positive")
    output = args.out.resolve()
    if output.exists() and (not output.is_dir() or any(output.iterdir())):
        parser.error("--out must be new or empty; previous evidence is never overwritten")
    output.mkdir(parents=True, exist_ok=True)
    print(output, flush=True)
    originals = dict(sources)
    if generator:
        originals["fixtureGenerator"] = generator
    hashes = {name: digest(path) for name, path in originals.items()}
    inputs = {name: dict(path=str(path), sha256=digest(path)) for name, path in sources.items()}
    report = dict(passed=False, inputs=inputs, runs=[], requestedCases=list(dict.fromkeys(args.cases)),
                  globalGoalComplete=False, fullMmdHeaderCompatibility=False,
                  historyPolicy=dict(settings=HISTORY_SETTINGS, scope="disposable installations only"))
    if args.accessory_load_name != "triangle.x":
        report["accessoryPathAcceptance"] = dict(enabled=True, loadName=args.accessory_load_name,
            scope="exact EMM paths at existing Save As checkpoints plus unchanged parent-model deletion/Undo/Redo checks",
            accessoryDeletionTested=False, allPluginCompatibilityTested=False)
    try:
        fixtures = fixtures or generate(generator, output)
        for name in FIXTURES:
            path = absolute_file(parser, fixtures / name, "fixture")
            originals["fixture:" + name] = path
            hashes["fixture:" + name] = digest(path)
        first = output / "bootstrap-install"
        create_install(first, sources, fixtures, accessory_load_name=args.accessory_load_name)
        case = "positive" if "positive" in report["requestedCases"] else "prepare"
        result = run_case(case, first, first / "accessory-motion-native.pmm", inputs,
                          output / "bootstrap", args.startup_timeout, prepare=True, accessory_load_name=args.accessory_load_name,
                          capture_keys=args.cross_reload_keys)
        report["runs"].append(result)
        if not result["passed"]:
            raise RuntimeError(f"{case} failed: {result.get('error')}")
        if args.cross_reload_keys:
            saved = first / "unregistered-pair.pmm"
            def saved_hashes():
                return {p.name: digest(p) for p in first.glob("unregistered-pair.*") if p.is_file()}
            before = saved_hashes()
            if before.get(saved.name) != result["savedProject"]["sha256"]:
                raise RuntimeError("Saved PMM changed before the independent process started")
            cold = run_case("reload_keys", first, first / "accessory-motion-native.pmm", inputs,
                            output / "independent-reopen", args.startup_timeout, capture_keys=True)
            report["independentReopen"] = cold
            if not cold["passed"] or cold["hostPid"] == result["hostPid"]:
                raise RuntimeError(f"Independent ordinary host Open failed: {cold.get('error')}")
            before_keys, reopened_keys = Path(result["keyEvidenceFile"]), Path(cold["keyEvidenceFile"])
            try:
                comparison = compare_captures(before_keys, reopened_keys)
            except ValueError as error:
                comparison = dict(crossReloadKeyBytesCompared=False, error=str(error))
            after = saved_hashes()
            comparison.update(beforeSavePid=result["hostPid"], independentOpenPid=cold["hostPid"],
                              systemExitCodes=[result["systemExitCode"], cold["systemExitCode"]],
                              beforeKeyFile=dict(path=str(before_keys), sha256=digest(before_keys)),
                              reopenedKeyFile=dict(path=str(reopened_keys), sha256=digest(reopened_keys)),
                              savedFilesBeforeOpen=before, savedFilesAfterOpen=after)
            (output / "cross-reload-comparison.json").write_text(json.dumps(comparison, indent=2), encoding="utf-8")
            if not comparison["crossReloadKeyBytesCompared"] or before != after:
                raise RuntimeError(f"Independent Open or complete key payload mismatch; see cross-reload-comparison.json: {comparison.get('error')}")
            report["crossReloadKeyBytesCompared"] = True
        pair = first / "pair-baseline.pmm"
        pair_hash = digest(pair)
        for case in report["requestedCases"]:
            if case == "positive":
                continue
            install = output / (case + "-install")
            create_install(install, sources, fixtures, pair)
            copied_pair = install / pair.name
            result = run_case(case, install, copied_pair, inputs, output / case, args.startup_timeout)
            report["runs"].append(result)
            if digest(copied_pair) != pair_hash or digest(pair) != pair_hash:
                raise RuntimeError("A read-only pair baseline changed during a case")
            if not result["passed"]:
                raise RuntimeError(f"{case} failed: {result.get('error')}")
        report["passed"] = True
    except Exception as error:
        report.update(error=repr(error), traceback=traceback.format_exc())
    finally:
        report["inputHashesBefore"] = hashes
        report["inputHashesAfter"] = {name: digest(path) if path.is_file() else None for name, path in originals.items()}
        report["sourceFilesUnchanged"] = hashes == report["inputHashesAfter"]
        if not report["sourceFilesUnchanged"]:
            report.update(passed=False, error="An original binary or fixture changed")
        report["allRequestedCasesPassed"] = bool(report["passed"] and len(report["runs"]) ==
            len(report["requestedCases"]) + ("positive" not in report["requestedCases"]))
        report["modelDeletionHistoryTested"] = any(
            row.get("modelDeletionHistory", {}).get("tested", False) for row in report["runs"])
        (output / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(json.dumps(dict(report=str(output / "report.json"), passed=report["passed"],
                              allRequestedCasesPassed=report["allRequestedCasesPassed"])), flush=True)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
