"""Exercise final parent-batch admission in five isolated ordinary hosts."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import traceback

import run_facade_parent_write_probe as suite


MODES = ("source", "scene", "frame", "history", "view")
EMPTY = [[0, 0], [0, 0]]
FORWARD = [[1, 1], [1, 2]]
TRACE_ROW = re.compile(r"\bCARD_D_ADMISSION (before|proof|after) ([^\r\n]*)")


def save_json(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def validate_admission(trace, mode, report):
    rows = TRACE_ROW.findall(trace.read_text("utf-8", errors="replace"))
    if [name for name, _ in rows] != ["before", "proof", "after"]:
        raise RuntimeError(f"Expected one ordered final admission trace; observed {rows}")
    snapshots = {}
    for name, row in rows:
        fields = dict(re.findall(r"(?:^|\s)(\w+)=([^\s]+)", row))
        if fields.pop("mode") != mode:
            raise RuntimeError(f"Unexpected admission mode: {row}")
        snapshots[name] = {key: int(number, 0) for key, number in fields.items()}
    report["finalAdmission"] = snapshots
    before, proof, after = (snapshots[name] for name in ("before", "proof", "after"))
    required = {"pid", "result", "source", "rows", "changes", "scene", "sceneRevision", "epoch",
                "frame", "historyRevision", "historyResult", "undo", "redo", "dirty", "recorded"}
    for i in (0, 1):
        required.update(f"{field}{i}" for field in ("slot", "parent", "bone", "targetParent", "targetBone"))
    if not required.issubset(before) or not required.issubset(after):
        raise RuntimeError(f"Incomplete pre/post scene and history observations: {snapshots}")
    differences = {key: [before[key], after[key]] for key in required - {"result"} if before[key] != after[key]}
    report["changedStateFields"] = differences
    if differences:
        raise RuntimeError(f"STOP: production state changed during rejected final admission: {differences}")
    if before["dirty"] != 0 or before["undo"] != 0 or before["redo"] != 1 or before["frame"] != 0:
        raise RuntimeError(f"Expected a clean two-row baseline and exactly one genuine Redo: {before}")
    if (before["result"] != 0 or before["pid"] != report["pid"] or proof["pid"] != report["pid"]
            or before["historyResult"] != 0 or proof["historyResult"] != 0 or not before["source"]
            or before["rows"] != 2 or before["changes"] != 2):
        raise RuntimeError(f"Original ordinary two-row preparation or history query failed: {snapshots}")
    if before["slot0"] == before["slot1"] or any(
            (before[f"parent{i}"], before[f"bone{i}"]) ==
            (before[f"targetParent{i}"], before[f"targetBone{i}"]) for i in (0, 1)):
        raise RuntimeError(f"Admission did not cover two distinct changed rows: {before}")
    expected = dict(before=0, after=-5, permit=int(mode != "source"),
                    initialCurrent=int(mode not in ("scene", "frame", "history")),
                    viewCurrent=int(mode != "view"))
    if after["result"] != -5 or any(proof[key] != value for key, value in expected.items()):
        raise RuntimeError(f"Unexpected prepared proof or stale result for {mode}: {snapshots}")
    for label in ("Scene", "Frame", "History"):
        mismatch = proof["expected" + label] != proof["actual" + label]
        if mismatch != (mode == label.lower()):
            raise RuntimeError(f"Unexpected {label} mismatch for {mode}: {proof}")


def exercise(child, main, native, messages, base, install, case, mode, report, timeout):
    editor = suite.ModelImportEditor(child)
    suite.prepare_pair(editor, child, main, native, messages, install, report, timeout)
    suite.observe(child, main, native, messages, report, "checkpoint both complete keys", EMPTY, stage=1)
    if suite.owned_command(child, main, base, suite.ACTIONS["bind01"], report) != 0x6a01:
        raise RuntimeError("Ordinary forward write did not complete")
    suite.observe(child, main, native, messages, report, "forward before Undo", FORWARD)
    suite.history(editor, child, main, 400, report)
    suite.observe(child, main, native, messages, report, "one Undo empties both rows", EMPTY)
    report["cleanCheckpoint"] = suite.save_as(editor, child, main, install / "clean-redo.pmm", report, timeout)
    if suite.history_enabled(main, 400) or not suite.history_enabled(main, 401):
        raise RuntimeError("Save As of the unchanged scene failed to retain the real Redo")
    checkpoint = suite.observe(child, main, native, messages, report, "clean baseline with live Redo", EMPTY)
    trace = case / "host-trace.log"
    if TRACE_ROW.search(trace.read_text("utf-8", errors="replace")):
        raise RuntimeError("Final admission fault ran before the driver armed the case")
    (case / "armed").touch(exist_ok=False)
    report["rejectedCallbackResult"] = suite.owned_command(child, main, base, suite.ACTIONS["bind10"], report)
    validate_admission(trace, mode, report)
    after = suite.observe(child, main, native, messages, report, "after rejected reverse write", EMPTY, legacy=False)
    if after != checkpoint or suite.history_enabled(main, 400) or not suite.history_enabled(main, 401):
        raise RuntimeError("STOP: independent native scene observation or ordinary history differs after rejection")
    suite.history(editor, child, main, 401, report)
    suite.observe(child, main, native, messages, report, "Redo replays the original forward payload", FORWARD, legacy=False)
    if not suite.history_enabled(main, 400) or suite.history_enabled(main, 401):
        raise RuntimeError("STOP: surviving Redo stack has unexpected nodes")
    suite.history(editor, child, main, 400, report)
    suite.observe(child, main, native, messages, report, "Undo of the genuine Redo", EMPTY, legacy=False)
    if suite.history_enabled(main, 400) or not suite.history_enabled(main, 401):
        raise RuntimeError("STOP: restored Undo history contains an unexpected entry")
    report["originalRedoPayloadReplayed"] = True
    writer = (case / "writer.log").read_text("ascii")
    attempts = [int(n) for n in re.findall(r"action=(\d+) phase=two-mirror-rows-written", writer)]
    report["twoRowWriterCallbacks"] = attempts
    if attempts != [suite.ACTIONS["bind01"], suite.ACTIONS["bind10"]]:
        raise RuntimeError(f"Unexpected real owned writer calls: {attempts}")
    lines = trace.read_text("utf-8", errors="replace")
    started = re.search(r"LEGACY_MMD (\S+) loaded [^\r\n]*[\\/]facade_parent_write_legacy_probe\.dll ", lines)
    if (not started or f"LEGACY_MMD {started[1]} started (window_observer_v4)" not in lines
            or "native DLL discovered without a manifest" not in lines or "LEGACY_MME " not in lines):
        raise RuntimeError("Ordinary plugin discovery/start trace incomplete")
    report.update(legacyWriterId=started[1], earlierValidRowNotPublished=True,
                  sameSceneKeyBytesComparedExactly=True)


def run_host(case, install, inputs, mode, report, timeout):
    profile = case / "profile"
    for name in ("Desktop", "Documents", "Downloads", "Pictures", "Music", "Videos", "AppData/Local", "AppData/Roaming"):
        (profile / name).mkdir(parents=True)
    env = dict(os.environ, HOME=str(profile), USERPROFILE=str(profile), LOCALAPPDATA=str(install / "Local"),
               APPDATA=str(install / "Roaming"), TEMP=str(install / "Temp"), TMP=str(install / "Temp"),
               MMS_TEST_DISABLE_IME="1", MMS_CACHE_MANAGER_DIR=str(install / "resource-cache"),
               MMS_RECENT_PROJECTS_FILE=str(case / "recent.txt"),
               MIKUMIKUSTUDIO_TRACE_FILE=str(case / "host-trace.log"), MMS_TEST_PARENT_WRITE_LOG=str(case / "writer.log"),
               MMS_TEST_FACADE_PARENT_ADMISSION=mode, MMS_TEST_FACADE_PARENT_ADMISSION_ARM=str(case / "armed"))
    env.pop("MMS_PLUGIN_TEST_DIR", None)
    env.pop("MMS_TEST_PARENT_KEY_DUMP", None)
    env["MMS_TEST_TEXT_SERVICE_DIR"] = str(case / "text-service")
    private_vars = ("HOME", "USERPROFILE", "LOCALAPPDATA", "APPDATA", "MMS_RECENT_PROJECTS_FILE", "MMS_TEST_TEXT_SERVICE_DIR")
    original = {key: os.environ.get(key) for key in private_vars}
    os.environ.update({key: env[key] for key in private_vars})
    try:
        with suite.private_desktop() as desktop:
            project = install / "accessory-motion-native.pmm"
            command = [str(install / "MikuMikuStudio.exe"), "--dx9", "--test-ui=isolated",
                       "--test-desktop=" + desktop, str(project)]
            report.update(command=command, desktop=desktop, runnerDesktop=suite.thread_desktop_name())
            with suite.gui_test_host(command, install, desktop, env, case / "process.log") as child:
                report.update(pid=child.pid, tid=child.tid, observedDesktop=child.actual_desktop,
                              systemHandle=int(child.handle))
                main = native = None
                try:
                    if desktop != child.actual_desktop or desktop != report["runnerDesktop"]:
                        raise RuntimeError("Runner and host GUI desktop mismatch")
                    main, native, messages, base = suite.wait_ready(child, project, timeout)
                    for label, hwnd in (("mainWindow", main), ("observerWindow", native)):
                        window = suite.desktop_receipt(hwnd, child.pid, desktop, main=main)
                        report[label] = window
                        if window["receivesInput"] or window["tid"] != child.tid:
                            raise RuntimeError(f"Desktop isolation failed for {label}")
                    report["modules"] = suite.mapped_modules(child, install, inputs)
                    exercise(child, main, native, messages, base, install, case, mode, report, timeout)
                except Exception as error:
                    report.update(error=str(error), traceback=traceback.format_exc())
                    save_json(case / "receipt.json", report)
                    print(f"{mode}: {error}", flush=True)
                    raise
                finally:
                    try:
                        if main and child.poll() is None:
                            suite.close_normal(child, main, native, report)
                    finally:
                        report.update(systemExitCode=child.poll(),
                                      exitCodeSource="WaitForSingleObject + GetExitCodeProcess")
    finally:
        for key, value in original.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("host", "facade", "native-probe", "legacy-probe", "mme", "fixtures", "out"):
        parser.add_argument("--" + name, required=True, type=Path)
    for name in ("host-sha256", "facade-sha256"):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--startup-timeout", type=float, default=180)
    args = parser.parse_args()
    sources = {name: suite.absolute_file(parser, path, name) for name, path in zip(
        ("MikuMikuStudio.exe", "MMDFacade.dll", *suite.PROBES, "MMEffect.dll"),
        (args.host, args.facade, args.native_probe, args.legacy_probe, args.mme))}
    companion = args.host.parent / "MMSNvidiaAAFix.dll"
    if companion.is_file():
        sources[companion.name] = companion
    for path, expected in ((args.host, args.host_sha256), (args.facade, args.facade_sha256),
                           (args.mme, suite.ORIGINAL_MME_SHA256)):
        if suite.digest(path) != expected.lower():
            parser.error(f"Input hash mismatch: {path}")
    if not args.out.is_absolute() or args.out.exists() or not args.fixtures.is_absolute():
        parser.error("Use absolute paths and a fresh output directory")
    if args.startup_timeout <= 0:
        parser.error("--startup-timeout must be positive")
    inputs = {name: dict(path=str(path), sha256=suite.digest(path)) for name, path in sources.items()}
    originals = dict(sources)
    originals.update({"fixture:" + name: args.fixtures / name for name in suite.FIXTURES})
    hashes = {name: suite.digest(path) for name, path in originals.items()}
    args.out.mkdir(parents=True)
    matrix = dict(modes=list(MODES), binaries=inputs, inputHashesBefore=hashes, runs=[], passed=False)
    for mode in MODES:
        case = args.out / mode
        case.mkdir()
        install = case / "install"
        report = dict(mode=mode, steps=[], ordinaryCommands=[], nativePoseTestBindingRequested=False,
                      registrationInvoked=False, normalHostExit=False, passed=False)
        try:
            suite.create_install(install, sources, args.fixtures)
            run_host(case, install, inputs, mode, report, args.startup_timeout)
            report["installationAfter"] = suite.installation_contract(install)
            if report.get("systemExitCode") != 0 or not report["normalHostExit"]:
                raise RuntimeError("Host did not exit normally with code zero")
            report["passed"] = True
        except Exception as error:
            report.update(error=str(error), traceback=traceback.format_exc())
        save_json(case / "receipt.json", report)
        matrix["runs"].append(dict(mode=mode, receipt=str(case / "receipt.json"),
                                   passed=report["passed"], systemExitCode=report.get("systemExitCode")))
        save_json(args.out / "receipt.json", matrix)
        print(json.dumps(matrix["runs"][-1]), flush=True)
        if not report["passed"]:
            print(report["traceback"], flush=True)
            break
    matrix["inputHashesAfter"] = {name: suite.digest(path) for name, path in originals.items()}
    matrix["inputsUnchanged"] = hashes == matrix["inputHashesAfter"]
    matrix["passed"] = (matrix["inputsUnchanged"] and len(matrix["runs"]) == len(MODES)
                        and all(row["passed"] for row in matrix["runs"]))
    save_json(args.out / "receipt.json", matrix)
    return 0 if matrix["passed"] else 1


if __name__ == "__main__":
    with ThreadPoolExecutor(max_workers=1) as worker:
        raise SystemExit(worker.submit(main).result())
