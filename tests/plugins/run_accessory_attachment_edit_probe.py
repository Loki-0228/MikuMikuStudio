"""Exercise public attachment edits in an ordinary MMS on a private desktop.

Inputs remain read-only. Only a fresh --out installation is edited; Save As
writes a new PMM there. No registration, seek, native test binding, foreground
activation or private host export is used to make a failed check pass.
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

import psutil

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
from legacy_mmd_cache import is_mme_generation
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name
from run_accessory_motion_probe import FIXTURES, generate
from run_model_import_probe import ModelImportEditor
from run_facade_native_attachment_probe import (
    current_frame, discard_prompt, history_command, visible_dialogs,
)
from run_facade_native_flags_probe import (
    ORIGINAL_MME_SHA256, desktop_receipt, digest, expected_mme_image,
    owned_windows, send, text, u,
)

PROBE_CLASS = "MMSAccessoryAttachmentEditProbe"
PROBE_FILE = "accessory_attachment_edit_host_probe.dll"
PROBE_MESSAGE = 0x8090
HISTORY_SETTINGS = dict(recordAdjustments=False, steps=64, memoryMiB=256)
NEGATIVES = {
    "direct-outside-callback": -7,
    "worker-thread": -6,
    "null-request": -1,
    "short-header": -1,
    "wrong-major": -1,
    "nonzero-minor": -1,
    "parent-without-bone": -1,
    "bone-without-parent": -1,
    "generation-without-parent-id": -1,
    "model-as-child": -3,
    "accessory-as-parent": -3,
    "nonmember-bone": -4,
    "unknown-child-id": -5,
    "unknown-parent-id": -5,
    "stale-child-generation": -5,
    "stale-parent-generation": -5,
}


class AttachmentEditor(ModelImportEditor):
    probe_class = PROBE_CLASS


def absolute_file(parser, path, label):
    if not path.is_absolute() or not path.is_file():
        parser.error(f"{label} must be an existing absolute file path: {path}")
    return path.resolve(strict=True)


def find_probe(pid):
    found = []
    after = None
    while True:
        window = u.FindWindowExW(w.HWND(-3), after, PROBE_CLASS, None)
        if not window:
            break
        owner = w.DWORD()
        u.GetWindowThreadProcessId(window, c.byref(owner))
        if owner.value == pid:
            found.append(window)
        after = window
    if len(found) > 1:
        raise RuntimeError(f"Multiple attachment edit probes belong to PID {pid}: {found}")
    return found[0] if found else None


def wait_ready(process, project, timeout, attempts):
    deadline = time.monotonic() + timeout
    last = None
    ready_since = None
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"Ordinary host exited during startup: {process.returncode}")
        dialogs = visible_dialogs(process.pid)
        if dialogs:
            raise RuntimeError(f"Unexpected startup dialog; no answer supplied: {dialogs}")
        mains = [hwnd for hwnd, cls, _ in owned_windows(process.pid) if cls == "Polygon Movie Maker"]
        probe = find_probe(process.pid)
        if len(mains) == 1 and probe and u.IsWindowEnabled(mains[0]) and project.name.casefold() in text(mains[0]).casefold():
            main = mains[0]
            model_combo = u.GetDlgItem(main, 436)
            if model_combo and send(model_combo, 0x146) == 2 and current_frame(main) == 0:
                status = send(probe, PROBE_MESSAGE, 0, 0)
                attempts.append(dict(stage=0, status=status))
                if status == 0:
                    # Initial loading publishes lifecycle events asynchronously.
                    # This startup-only fence performs no writes and never
                    # retries a failed post-edit evidence check.
                    initial = send(probe, PROBE_MESSAGE, 8)
                    attempts.append(dict(stage=8, status=initial, startupReadOnlyFence=True))
                    if initial == 0:
                        if ready_since is None:
                            ready_since = time.monotonic()
                        if time.monotonic() - ready_since >= .6:
                            return main, probe
                    elif initial not in (-7, -8):
                        raise RuntimeError(f"Initial frame-zero attachment evidence check failed: {initial}")
                    else:
                        ready_since = None
                    last = initial
                    time.sleep(.1)
                    continue
                if status not in (-7, -8):
                    raise RuntimeError(f"Public edit probe stage 0 failed after ordinary fixture readiness: {status}; inspect host-trace.log accessory-attachment-edit-capture phase")
                ready_since = None
                last = status
        time.sleep(.1)
    raise RuntimeError(f"The ordinary fixture and public edit probe did not become ready: {last}")


def mapped_modules(process, install, inputs, mme):
    native = psutil.Process(process.pid)
    actual_exe = Path(native.exe()).resolve()
    if actual_exe != install / "MikuMikuStudio.exe" or digest(actual_exe) != inputs["MikuMikuStudio.exe"]["sha256"]:
        raise RuntimeError(f"Mapped host differs from --host: {actual_exe}")
    paths = sorted({Path(row.path).resolve() for row in native.memory_maps()
                    if Path(row.path).suffix.casefold() == ".dll"})
    forbidden = [str(path) for path in paths if path.name.casefold() in ("mmhack.dll", "mmdplugin.dll")]
    if forbidden:
        raise RuntimeError(f"Separate compatibility DLLs were mapped: {forbidden}")
    result = {"MikuMikuStudio.exe": dict(path=str(actual_exe), sha256=digest(actual_exe))}
    for name in ("MMDFacade.dll", PROBE_FILE):
        matches = [path for path in paths if path.name.casefold() == name.casefold()]
        if len(matches) != 1 or not matches[0].is_relative_to(install):
            raise RuntimeError(f"Expected exactly one fixture-local {name}: {matches}")
        if digest(matches[0]) != inputs[name]["sha256"]:
            raise RuntimeError(f"Mapped {name} differs from its read-only input")
        result[name] = dict(path=str(matches[0]), sha256=digest(matches[0]))
    effects = [path for path in paths if path.name.casefold() == "mmeffect.dll"]
    if mme:
        expected, changes = expected_mme_image(inputs["MMEffect.dll"]["path"])
        if len(effects) != 1 or not is_mme_generation(install, effects[0].parent):
            raise RuntimeError(f"Original MME was not mapped from the isolated cache: {effects}")
        if effects[0].read_bytes() != expected:
            raise RuntimeError("Mapped MME cache is not the exact permitted original import rewrite")
        result["MMEffect.dll"] = dict(path=str(effects[0]), sha256=digest(effects[0]),
                                     exactImportRewriteVerified=True, rewrittenRanges=changes)
    elif effects:
        raise RuntimeError(f"MME was mapped without an explicit --mme input: {effects}")
    return dict(checked=result, allMappedDllPaths=[str(path) for path in paths])


def stage(process, main, probe, report, number, label, *, queued=False, argument=0, timeout=60):
    if process.poll() is not None or not u.IsWindowEnabled(main):
        raise RuntimeError(f"{label}: ordinary host is unavailable")
    before = current_frame(main)
    started = time.monotonic()
    status = send(probe, PROBE_MESSAGE, number, argument)
    row = dict(stage=number, label=label, status=status, queued=queued,
               frameBefore=before, argument=argument)
    report["steps"].append(row)
    if status != 0:
        raise RuntimeError(f"{label}: stage {number} returned {status}")
    if queued:
        polls = []
        deadline = time.monotonic() + timeout
        while True:
            if process.poll() is not None:
                raise RuntimeError(f"{label}: host exited before its UI task completed")
            result = send(probe, PROBE_MESSAGE, 10)
            polls.append(result)
            if result != -8:
                row.update(pollStage=10, pollResults=polls, completion=result)
                if result != 0:
                    raise RuntimeError(f"{label}: authorized UI task returned {result}")
                break
            if time.monotonic() >= deadline:
                row.update(pollStage=10, pollResults=polls)
                raise RuntimeError(f"{label}: authorized UI task did not complete")
            time.sleep(.05)
    row.update(frameAfter=current_frame(main), elapsedMs=(time.monotonic() - started) * 1000)
    if before != 0 or row["frameAfter"] != before:
        raise RuntimeError(f"{label}: probe operation moved the playhead: {row}")
    print(json.dumps(row), flush=True)


def ordinary_history(editor, process, main, report, command, label):
    before = current_frame(main)
    result = history_command(editor, process, main, command)
    after = current_frame(main)
    report["ordinaryCommands"].append(result | dict(label=label, frameBefore=before, frameAfter=after))
    if before != 0 or after != before:
        raise RuntimeError(f"{label}: ordinary history command moved frame zero")


def redo_enabled(main, pid):
    button = u.GetDlgItem(main, 401)
    owner = w.DWORD()
    if not button or not u.GetWindowThreadProcessId(button, c.byref(owner)) or owner.value != pid:
        raise RuntimeError("Missing fixture-owned ordinary Redo button")
    return bool(u.IsWindowEnabled(button))


def open_saved(editor, process, main, probe, project, report, timeout):
    editor.post(main, 0x111, 205)
    answered = set()

    def dialog():
        for hwnd, title in visible_dialogs(process.pid):
            if hwnd not in answered and discard_prompt(hwnd, main, process, report, "open-saved"):
                answered.add(hwnd)
                return None
        return editor.file_dialog()

    edit, button = editor.wait(dialog, "fixture-owned ordinary File/Open dialog", timeout=timeout)
    value = c.create_unicode_buffer(str(project))
    if not editor.send(edit, 0x0C, 0, c.addressof(value)):
        raise RuntimeError("File/Open did not accept the new saved PMM path")
    editor.post(button, 0xF5)
    editor.wait(lambda: project.name.casefold() in text(main).casefold() and u.IsWindowEnabled(main)
                and not visible_dialogs(process.pid), "ordinary saved PMM load completion", timeout=timeout)
    if find_probe(process.pid) != probe:
        raise RuntimeError("Same-process reopen replaced the verified native probe window")
    report["ordinaryCommands"].append(dict(command=205, entry="File/Open", project=str(project)))


def close_normal(process, main, probe, report):
    if not u.PostMessageW(main, 0x10, 0, 0):
        raise c.WinError(c.get_last_error())
    answered = set()
    deadline = time.monotonic() + 45
    while process.poll() is None and time.monotonic() < deadline:
        for hwnd, title in visible_dialogs(process.pid):
            if hwnd in answered:
                continue
            if not discard_prompt(hwnd, main, process, report, "close"):
                raise RuntimeError(f"Unexpected shutdown dialog; no answer supplied: {title}")
            answered.add(hwnd)
        try:
            process.wait(.02)
        except subprocess.TimeoutExpired:
            pass
    if process.poll() is None:
        raise RuntimeError("Ordinary host did not complete normal shutdown")
    report.update(exitCode=process.wait(5), mainWindowDestroyed=not bool(u.IsWindow(main)),
                  probeWindowDestroyed=not bool(u.IsWindow(probe)), remainingProbe=find_probe(process.pid))
    if report["exitCode"] != 0 or not report["mainWindowDestroyed"] or not report["probeWindowDestroyed"] or report["remainingProbe"]:
        raise RuntimeError("Normal exit and probe-window destruction were not verified")
    report["normalHostExit"] = True


def probe_records(trace):
    if not trace.is_file():
        return []
    rows = []
    for match in re.finditer(r"accessory-attachment-edit ([^\r\n]+)", trace.read_text("utf-8", errors="replace")):
        values = dict(item.split("=", 1) for item in match[1].split() if "=" in item)
        for name in ("stage", "setter", "check", "pending", "readback", "index", "keys"):
            if name in values:
                values[name] = int(values[name])
        rows.append(values)
    return rows


def verify_trace(rows):
    for label, expected in NEGATIVES.items():
        matches = [row for row in rows if row.get("label") == label]
        if not matches or any(row.get("setter") != expected or row.get("check") != 0
                              or row.get("readback") != 1 for row in matches):
            raise RuntimeError(f"Missing successful native readback for rejection {label}: {matches}")
    for number in (15, 16):
        matches = [row for row in rows if row.get("stage") == number and row.get("label") == "get-state-callback"]
        if not matches or any(row.get("setter") != -7 or row.get("check") != 0 for row in matches):
            raise RuntimeError(f"Nested/wrong callback authorization was not proved at stage {number}: {matches}")
    baseline = [row for row in rows if row.get("label") == "model-removal-baseline"]
    removed = [row for row in rows if row.get("label") == "model-removed"]
    restored = [row for row in rows if row.get("label") == "model-restored"]
    calls = [row for row in rows if row.get("label") == "remove-model"]
    if (len(baseline) != 1 or baseline[0].get("keys") != 5 or baseline[0].get("index") != 1
            or len(calls) != 1 or calls[0].get("setter") != 0 or calls[0].get("check") != 0
            or len(removed) != 2 or len(restored) != 2):
        raise RuntimeError("Missing complete parent removal/restoration evidence")
    previous_parent = baseline[0]["parent"]
    for absent, present in zip(removed, restored):
        if (absent.get("stage") != 20 or absent.get("readback") != 1
                or absent.get("parent") != "0:0/0" or absent.get("index") != 0xffffffff
                or present.get("stage") != 21 or present.get("readback") != 1
                or present.get("index") != 1 or present.get("keys") != 5
                or present.get("child") != baseline[0]["child"]
                or present.get("parent", "").split("/")[0] != baseline[0]["parent"].split("/")[0]
                or present.get("parent") == previous_parent or present.get("parent") == baseline[0]["parent"]):
            raise RuntimeError("Removal/restoration failed exact child identity, stable parent ID, refreshed generation or key checks")
        previous_parent = present["parent"]
    if any(row.get("check") != 0 for row in rows):
        raise RuntimeError("Native probe reported a failed evidence check")


def exercise(editor, process, main, probe, install, record, report, timeout):
    step = lambda number, label, **options: stage(process, main, probe, report, number, label,
                                                timeout=timeout, **options)
    step(8, "initial unparented frame-zero relation")
    step(17, "checkpoint before unauthorized calls")
    step(1, "direct BUSY and worker THREAD, with unchanged native evidence")
    step(18, "unauthorized calls preserved checkpoint")
    step(2, "authorized negative-request matrix", queued=True)
    step(15, "getState callback has no write authorization")
    step(16, "scheduled task does not pass write authority into nested getState", queued=True)
    step(3, "scheduled explicit pair to bone zero", queued=True)
    step(4, "bone zero immediate readback")
    step(5, "scheduled explicit pair to bone one", queued=True)
    step(6, "bone one immediate readback")
    ordinary_history(editor, process, main, report, 400, "scheduled ExplicitCommit Undo despite recordAdjustments=false")
    step(4, "ordinary Undo restored bone zero")
    if not redo_enabled(main, process.pid):
        raise RuntimeError("Ordinary Undo did not expose a Redo before scheduled NoOp")
    step(9, "scheduled NoOp with a live Redo branch", queued=True)
    if not redo_enabled(main, process.pid):
        raise RuntimeError("Scheduled NoOp discarded Redo")
    ordinary_history(editor, process, main, report, 401, "Redo survived scheduled NoOp")
    step(6, "Redo restored bone one after scheduled NoOp")
    ordinary_history(editor, process, main, report, 400, "prepare Redo before command NoOp")
    step(4, "Undo before command NoOp")
    if not redo_enabled(main, process.pid):
        raise RuntimeError("No Redo branch before command NoOp")
    step(14, "UI-command NoOp preserves a live Redo branch")
    if not redo_enabled(main, process.pid):
        raise RuntimeError("UI-command NoOp discarded Redo")
    ordinary_history(editor, process, main, report, 401, "Redo survived command NoOp")
    step(6, "Redo restored bone one after command NoOp")
    step(11, "UI command explicit pair to bone zero")
    step(4, "UI command bone zero readback")
    ordinary_history(editor, process, main, report, 400, "UI-command ExplicitCommit Undo")
    step(6, "UI-command Undo restored bone one")
    ordinary_history(editor, process, main, report, 401, "UI-command ExplicitCommit Redo")
    step(4, "UI-command Redo restored bone zero")
    step(12, "UI command complete pair to bone one")
    step(6, "UI command bone one readback")
    step(13, "UI command detach")
    step(8, "UI command detach readback")
    ordinary_history(editor, process, main, report, 400, "Undo UI-command detach")
    step(6, "Undo UI-command detach restored the complete pair")
    ordinary_history(editor, process, main, report, 401, "Redo UI-command detach")
    step(8, "Redo UI-command detach restored no parent")
    step(3, "prepare a changed scheduled detach", queued=True)
    step(7, "scheduled complete detach", queued=True)
    step(8, "scheduled detach readback")
    ordinary_history(editor, process, main, report, 400, "Undo scheduled detach")
    step(4, "Undo scheduled detach restored bone zero")
    ordinary_history(editor, process, main, report, 401, "Redo scheduled detach")
    step(8, "Redo scheduled detach restored no parent")
    report.update(explicitCommitWithAdjustmentsDisabled=True, scheduledNoOpPreservedRedo=True,
                  commandNoOpPreservedRedo=True, bothEditOriginsChecked=True)

    step(12, "unregistered bone-one pair before Save As")
    step(6, "unregistered pair immediately before Save As")
    saved = install / ("unregistered-attachment-" + record.name + ".pmm")
    if saved.exists():
        raise RuntimeError(f"Save As output already exists; no overwrite authorized: {saved}")
    editor.save_as(main, saved)
    editor.wait(lambda: u.IsWindowEnabled(main) and not visible_dialogs(process.pid)
                and saved.name.casefold() in text(main).casefold(), "ordinary Save As completion", timeout=timeout)
    report["ordinaryCommands"].append(dict(command=208, entry="File/Save As", output=str(saved)))
    report["savedProject"] = dict(path=str(saved), sha256=digest(saved), bytes=saved.stat().st_size)
    try:
        step(6, "unregistered parent must remain bone one after Save As at frame zero")
    except Exception as error:
        raise RuntimeError("Save As changed the unregistered frame-zero attachment or its key evidence, possibly by re-sampling a stored key; no registration/seek fallback was attempted") from error
    open_saved(editor, process, main, probe, saved, report, timeout)
    step(0, "fresh native references after opening the saved PMM")
    try:
        step(6, "saved unregistered parent must survive ordinary frame-zero reopen")
    except Exception as error:
        raise RuntimeError("Saved unregistered attachment did not survive ordinary reopen at frame zero; a stored key may have re-sampled the initial parent. The check was not skipped or repaired with K/seek") from error
    if digest(saved) != report["savedProject"]["sha256"]:
        raise RuntimeError("Ordinary Open modified the newly saved PMM")
    report.update(unregisteredSaveReopenPassed=True, sameProcessProjectReload=True,
                  registrationInvoked=False, seekInvoked=False)

    # Keep the freshly reopened baseline throughout the mixed history test.
    # No stage zero, registration or seek may conceal a failed restore.
    step(11, "mixed history parent pair to bone zero")
    step(4, "bone-zero entry before mixed deletion history")
    step(12, "mixed history parent pair to bone one")
    step(6, "bone-one entry before parent deletion")
    step(19, "scheduled public removeModel of the retained parent", queued=True)
    step(20, "removed parent absent, original child detached")
    ordinary_history(editor, process, main, report, 400, "Undo public parent model deletion")
    step(21, "restored parent stable ID, new generation, bone-one pair and exact five-key payloads")
    ordinary_history(editor, process, main, report, 400, "Undo parent bone after model restoration")
    step(4, "older parent history restores bone zero after deletion Undo")
    ordinary_history(editor, process, main, report, 401, "Redo parent bone before deletion Redo")
    step(6, "older parent history restores bone one before deletion Redo")
    ordinary_history(editor, process, main, report, 401, "Redo public parent model deletion")
    step(20, "redone deletion again removes parent and detaches original child")
    ordinary_history(editor, process, main, report, 400, "Undo redone parent deletion")
    step(21, "second restoration retains stable IDs and exact five-key payloads")
    report.update(parentRemovalMixedHistoryPassed=True, removalUsedPublicSceneEdit=True,
                  removalRestorationCount=2, removalHistoryBaselineRebuilt=False,
                  removalRegisteredKeyPayloadsComparedExactly=True,
                  removalExpectedParentRefGenerationRefreshed=True,
                  removalKeyComparison="Only exact original parent references in expected key copies use the independently validated restored model reference; all other bytes stay exact")


def run_pass(install, project, inputs, mme, record, timeout):
    record.mkdir()
    report = dict(passed=False, steps=[], ordinaryCommands=[], startupAttempts=[], normalHostExit=False,
                  registrationInvoked=False, seekInvoked=False, nativePoseTestBindingRequested=False,
                  recordAdjustments=False, globalGoalComplete=False,
                  sceneSnapshotStage="BIND", livePoseIndependentlyCompared=False,
                  acceptanceScope="public accessory attachment edits and ordinary history/save/reopen")
    trace = record / "host-trace.log"
    env = dict(os.environ, LOCALAPPDATA=str(install / "Local"), APPDATA=str(install / "Roaming"),
               TEMP=str(install / "Temp"), TMP=str(install / "Temp"), MMS_TEST_DISABLE_IME="1",
               MMS_CACHE_MANAGER_DIR=str(install / "resource-cache"),
               MMS_TEST_TEXT_SERVICE_DIR=str(record / "text-service"), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    env.pop("MMS_PLUGIN_TEST_DIR", None)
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
                    raise RuntimeError("Host and runner did not share the requested private desktop")
                main, probe = wait_ready(process, project, timeout, report["startupAttempts"])
                for name, window in (("mainWindow", main), ("probeWindow", probe)):
                    receipt = desktop_receipt(window, process.pid, desktop, main=main)
                    if receipt["receivesInput"] or receipt["tid"] != process.tid:
                        raise RuntimeError(f"Invalid private-desktop window receipt: {receipt}")
                    report[name] = receipt
                report["loadedModules"] = mapped_modules(process, install, inputs, mme)
                editor = AttachmentEditor(process)
                exercise(editor, process, main, probe, install, record, report, timeout)
                close_normal(process, main, probe, report)
        report["nativeProbeRecords"] = probe_records(trace)
        verify_trace(report["nativeProbeRecords"])
        settings = json.loads((install / "data/settings.json").read_text("utf-8-sig"))
        if settings.get("sections", {}).get("history", {}).get("recordAdjustments") is not False:
            raise RuntimeError("The isolated history preference did not remain recordAdjustments=false")
        report["passed"] = True
    except Exception as error:
        report.update(error=repr(error), traceback=traceback.format_exc())
    finally:
        report.setdefault("nativeProbeRecords", probe_records(trace))
        if previous is None:
            os.environ.pop("MMS_TEST_TEXT_SERVICE_DIR", None)
        else:
            os.environ["MMS_TEST_TEXT_SERVICE_DIR"] = previous
        (record / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", type=Path, required=True)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--facade", type=Path, help="Defaults to MMDFacade.dll beside --host")
    parser.add_argument("--mme", type=Path, help="Optional pinned unmodified MMEffect 0.37 x64")
    fixtures = parser.add_mutually_exclusive_group(required=True)
    fixtures.add_argument("--fixture-generator", type=Path)
    fixtures.add_argument("--fixture-dir", type=Path)
    parser.add_argument("--cold-warm", action="store_true")
    parser.add_argument("--startup-timeout", type=float, default=180)
    args = parser.parse_args()
    host = absolute_file(parser, args.host, "--host")
    probe = absolute_file(parser, args.probe, "--probe")
    facade = absolute_file(parser, args.facade or host.parent / "MMDFacade.dll", "--facade")
    if not args.out.is_absolute() or args.startup_timeout <= 0:
        parser.error("--out must be absolute and --startup-timeout must be positive")
    output = args.out.resolve()
    if output.exists() and (not output.is_dir() or any(output.iterdir())):
        parser.error("--out must be a new or empty directory; existing evidence will not be overwritten")
    generator = absolute_file(parser, args.fixture_generator, "--fixture-generator") if args.fixture_generator else None
    fixture_input = None
    if args.fixture_dir:
        if not args.fixture_dir.is_absolute() or not args.fixture_dir.is_dir():
            parser.error("--fixture-dir must be an existing absolute directory")
        fixture_input = args.fixture_dir.resolve(strict=True)
        for name in FIXTURES:
            absolute_file(parser, fixture_input / name, "fixture")
    mme = absolute_file(parser, args.mme, "--mme") if args.mme else None
    if mme and digest(mme) != ORIGINAL_MME_SHA256:
        parser.error("--mme must be the pinned unmodified MMEffect 0.37 x64")
    output.mkdir(parents=True, exist_ok=True)
    print(output, flush=True)
    sources = {"MikuMikuStudio.exe": host, "MMDFacade.dll": facade, PROBE_FILE: probe}
    if (host.parent / "MMSNvidiaAAFix.dll").is_file():
        sources["MMSNvidiaAAFix.dll"] = host.parent / "MMSNvidiaAAFix.dll"
    if mme:
        sources["MMEffect.dll"] = mme
    original_files = dict(sources)
    if generator:
        original_files["fixtureGenerator"] = generator
    input_hashes = {name: digest(path) for name, path in original_files.items()}
    report = dict(passed=False, inputs={name: dict(path=str(path), sha256=digest(path)) for name, path in sources.items()},
                  runs=[], historyPolicy=dict(settings=HISTORY_SETTINGS, scope="isolated installation only"),
                  registrationInvoked=False, seekInvoked=False, nativePoseTestBindingRequested=False,
                  globalGoalComplete=False, keyContentAcrossSaveReloadIndependentlyCompared=False)
    try:
        fixture_directory = fixture_input or generate(generator, output)
        for name in FIXTURES:
            path = fixture_directory / name
            if not path.is_file():
                raise RuntimeError(f"Missing generated fixture: {path}")
            original_files["fixture:" + name] = path
            input_hashes["fixture:" + name] = digest(path)
        report["fixtureGeneration"] = dict(generator=str(generator) if generator else None,
                                           directory=str(fixture_directory), reusedExisting=bool(fixture_input))
        install = output / "install"
        (install / "PLUGINS/AccessoryAttachmentEditProbe").mkdir(parents=True)
        for name, source in sources.items():
            if name == PROBE_FILE:
                target = install / "PLUGINS/AccessoryAttachmentEditProbe" / name
            elif name == "MMEffect.dll":
                target = install / "PLUGINS/LEGACY/mme" / name
                target.parent.mkdir(parents=True)
            else:
                target = install / name
            shutil.copy2(source, target)
        for name in FIXTURES:
            shutil.copy2(fixture_directory / name, install / name)
        copied = {name: digest(install / name) for name in FIXTURES}
        if any(copied[name] != input_hashes["fixture:" + name] for name in FIXTURES):
            raise RuntimeError("A copied fixture differs from its read-only source")
        for name in ("Local", "Roaming", "Temp", "resource-cache", "data"):
            (install / name).mkdir()
        settings = install / "data/settings.json"
        settings.write_text(json.dumps(dict(schemaVersion=1, sections=dict(
            autosave=dict(enabled=False), history=HISTORY_SETTINGS))), encoding="utf-8")
        report.update(installation=str(install), copiedFixtureHashesBefore=copied,
                      externalPluginJsonCreated=False, stagedInputs=list(sources), unselectedTargetTested=False)
        for label in (("cold", "warm") if args.cold_warm else ("cold",)):
            result = run_pass(install, install / "accessory-motion-native.pmm", report["inputs"], bool(mme),
                              output / label, args.startup_timeout)
            report["runs"].append(result)
            if not result["passed"]:
                raise RuntimeError(f"{label} failed: {result.get('error')}")
        report["passed"] = True
    except Exception as error:
        report.update(passed=False, error=repr(error), traceback=traceback.format_exc())
    finally:
        after = {name: digest(path) if path.is_file() else None for name, path in original_files.items()}
        report.update(inputHashesBefore=input_hashes, inputHashesAfter=after, sourceFilesUnchanged=after == input_hashes)
        install = output / "install"
        if install.is_dir() and "copiedFixtureHashesBefore" in report:
            copied_after = {name: digest(install / name) if (install / name).is_file() else None for name in FIXTURES}
            report["copiedFixtureHashesAfter"] = copied_after
            if copied_after != report["copiedFixtureHashesBefore"]:
                report.update(passed=False, fixtureIntegrityError="Original copied fixtures changed")
        if not report["sourceFilesUnchanged"]:
            report.update(passed=False, sourceIntegrityError="A read-only build input or fixture source changed")
        (output / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(json.dumps(dict(report=str(output / "report.json"), passed=report["passed"])), flush=True)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
