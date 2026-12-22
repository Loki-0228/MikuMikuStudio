"""Check an MME-only installation and two dynamically loaded extensions in both layouts."""
import argparse
import json
from pathlib import Path
import re
import shutil
import sys
import time
from types import SimpleNamespace

from legacy_mmd_cache import MME_CACHE, cached_modules
from run_facade_native_attachment_probe import close_fixture
from run_facade_native_flags_probe import desktop_receipt, owned_windows, send, text, u
from run_legacy_mme_probe import digest
from run_original_legacy_plugins import environment, files

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop


def run_case(release, root, version, result, original, model, panel_only):
    exe = release / "MikuMikuStudio.exe"
    files(SimpleNamespace(facade=release / "MMDFacade.dll"), root, [], exe)
    package = root / "PLUGINS" / f"legacy{version}"
    (package / "Extensions").mkdir(parents=True)
    sources = {"MMEffect.dll": release / "legacy_mme_wrapper_fixture.dll",
               "Extensions/panel.dll": release / "legacy_mme_child_fixture.dll"}
    if not panel_only:
        sources["Extensions/probe.dll"] = release / "legacy_mme_child_fixture.dll"
    if original:
        sources["MMEffect.original.dll"] = original
    settings = "Extensions/probe.ini"
    (package / settings).write_bytes(b"[Probe]\r\nEnabled=1\r\n")
    for name, source in sources.items():
        shutil.copyfile(source, package / name)
    result["sourceHashes"] = {name: digest(source) for name, source in sources.items()}
    result["sourceHashes"][settings] = digest(package / settings)
    trace = root / "trace.log"
    with private_desktop() as desktop:
        command = [str(root / exe.name), "--test-ui=isolated", "--test-desktop=" + desktop, "--dx9"]
        if model:
            command.append(str(model.resolve(strict=True)))
        with gui_test_host(command, root, desktop, environment(root), root / "process.log") as child:
            deadline = time.monotonic() + 50
            dismissed = set()
            while child.poll() is None and time.monotonic() < deadline:
                windows = owned_windows(child.pid)
                for h, cls, tid in windows:
                    if cls != "#32770" or not u.IsWindowVisible(h) or h in dismissed:
                        continue
                    title = text(h)
                    button = u.GetDlgItem(h, 1)
                    if (not model or tid != child.tid or not button or u.GetDlgItem(h, 687) or
                            title.casefold() not in ("model infomation", "model information", "モデル情報", "模型信息")):
                        raise RuntimeError(f"Unexpected startup dialog: {title}")
                    reports = cached_modules(root, "wrapper-probe.json", MME_CACHE)
                    if len(reports) != 1 or not json.loads(reports[0].read_bytes())["panel"]["hwnd"]:
                        raise RuntimeError("Wrapper and panel must start before the model information dialog")
                    result["modelPrompt"] = dict(title=title, wrapperReady=True)
                    if not u.PostMessageW(button, 0xF5, 0, 0):  # BM_CLICK
                        raise RuntimeError("Cannot accept model information")
                    dismissed.add(h)
                main = next((h for h, cls, _ in windows if cls == "Polygon Movie Maker" and
                             u.IsWindowVisible(h) and u.IsWindowEnabled(h)), None)
                if (main and trace.exists() and "coord state=" in trace.read_text("utf8", errors="replace")
                        and cached_modules(root, "wrapper-probe.json", MME_CACHE)):
                    combo = u.GetDlgItem(main, 436)
                    if not model or (combo and send(combo, 0x146) == 2):  # CB_GETCOUNT includes camera
                        break
                time.sleep(.1)
            else:
                raise RuntimeError(f"No interactive frame with wrapper evidence, exit={child.poll()}")
            if model and "modelPrompt" not in result:
                raise RuntimeError("Model dialog did not exercise the first-frame ordering check")
            receipt = desktop_receipt(main, child.pid, desktop)
            result["desktop"] = receipt
            if receipt["receivesInput"] or receipt["tid"] != child.tid:
                raise RuntimeError("Unexpected test desktop")
            # owned_windows filters by process ID. GW_OWNER verifies the
            # window relationship independently of the in-process probe.
            panels = [dict(hwnd=h, pid=child.pid, tid=tid, owner=u.GetWindow(h, 4),
                           visible=bool(u.IsWindowVisible(h)))
                      for h, cls, tid in owned_windows(child.pid) if cls == "MMS.LegacyMme.PanelProbe"]
            result["panels"] = panels
            if model:
                shutdown = {}
                close_fixture(child, main, shutdown)
                result["exit"] = shutdown["exitCode"]
                result["discardPrompts"] = shutdown.get("discardPrompts", [])
            else:
                # There is no discard prompt without a model. Avoid racing
                # EnumWindows against destruction of the desktop's last HWND.
                if not u.PostMessageW(main, 0x10, 0, 0):
                    raise RuntimeError("Cannot request normal shutdown")
                result["exit"] = child.wait(25)
            if u.IsWindow(main) or any(u.IsWindow(panel["hwnd"]) for panel in panels):
                raise RuntimeError("Main or panel window still present after host shutdown")

    reports = cached_modules(root, "wrapper-probe.json", MME_CACHE)
    if len(reports) != 1:
        raise RuntimeError(f"Expected exactly one active MME cache: {reports}")
    result["probe"] = probe = json.loads(reports[0].read_bytes())
    expected = dict(versionA=version, versionW=version, imageVersion=version, rootA=1, rootW=1, ordinary=1)
    panel = dict(loaded=1, queried=1, imageVersion=version, helperVersion=version, exports=1,
                 versionA=version, versionW=version,
                 contextA=1, contextW=1, hwnd=probe["panel"]["hwnd"])
    # Without the first extension LoadLibraryExW must report ERROR_MOD_NOT_FOUND.
    present = int(not panel_only)
    if probe != dict(original=int(bool(original)), retained=present, unloaded=present,
                     loaded=present, queried=present, error=126 if panel_only else 0, wrapper=expected,
                     child=dict.fromkeys(expected, 0) if panel_only else expected, panel=panel):
        raise RuntimeError(f"Unexpected legacy module observations: {probe}")
    if not panel["hwnd"] or panels != [dict(hwnd=panel["hwnd"], pid=receipt["pid"], tid=receipt["tid"],
                                           owner=main, visible=True)]:
        raise RuntimeError(f"Expected one visible owned panel on the main GUI thread: {panels}")
    if digest(reports[0].parent / settings) != result["sourceHashes"][settings]:
        raise RuntimeError("Extension settings missing or changed")
    result["cleanup"] = (reports[0].parent / "wrapper-cleanup.log").read_text("ascii").splitlines()
    cleanup = ["begin", "panel closed", "panel released"]
    if not panel_only:
        cleanup.append("child released")
    if result["cleanup"] != cleanup + (["effect cleaned"] if original else []) + ["done"]:
        raise RuntimeError("Incomplete wrapper cleanup")
    if any(digest(package / name) != checksum for name, checksum in result["sourceHashes"].items()):
        raise RuntimeError("Source package changed")
    log = trace.read_text("utf8", errors="replace")
    startup = (root / MME_CACHE / "startup.log").read_text("utf8", errors="replace")
    modules = ["mmeffect.dll", r"extensions\panel.dll"]
    if not panel_only:
        modules.append(r"extensions\probe.dll")
    for module in modules:
        if f"Facade 9.{version % 100} {module}: legacy scene queries bound" not in startup:
            raise RuntimeError(f"Missing binding diagnostic for {module}")
    panel_lines = [line for line in startup.splitlines() if r"extensions\panel.dll: " in line]
    for marker in ("reason=split-mz-check", "reason=sdk-leaf",
                   "api=GetModuleHandleA request=MikuMikuDance.exe ", "api=GetModuleHandleW request=MikuMikuDance ",
                   "target=EXE name=MissingPanelSymbol error=127", "target=MMDFacade.dll ordinal=65535 error="):
        matches = [line for line in panel_lines if marker in line]
        if len(matches) != 1 or not re.search(r"callerRva=0x[0-9A-F]+ ", matches[0]):
            raise RuntimeError(f"Missing, duplicate or unlocated diagnostic for {marker}")
    if not any("request=NULL " in line and "native=EXE returned=EXE" in line for line in panel_lines):
        raise RuntimeError("Ordinary executable query was not preserved")
    if not any("native=MMDFacade.dll returned=MMDFacade.dll" in line for line in panel_lines):
        raise RuntimeError("Named host lookup did not return the facade")
    if "UnrelatedPanelSymbol" in startup or "scene unavailable" in "\n".join(panel_lines):
        raise RuntimeError("Unrelated export logged or panel scene unavailable")
    if original and "nested MME callbacks retained" not in log:
        raise RuntimeError("Nested effect was not retained")
    for marker in ("LEGACY_MME org.mikumikustudio.legacy.mme loaded from ",
                   f"LEGACY_MMD MMD x64 layout 9.{version % 100}", "NORMAL_EXIT code=0"):
        if marker not in log:
            raise RuntimeError(f"Missing trace marker: {marker}")
    if result["exit"] != 0 or any(message in log for message in (
            "scene binding skipped", "initialization failed", "startup failed")):
        raise RuntimeError("Legacy host reported a failure")
    result["passed"] = True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--original", type=Path, help="Optional original x64 MMEffect to load through the wrapper")
    parser.add_argument("--model", type=Path, help="Optional PMX or PMD to load on the host command line")
    parser.add_argument("--panel-only", action="store_true", help="Omit the other extension to verify independent startup")
    args = parser.parse_args()
    release = args.build.resolve() / "Release"
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    summary = dict(host=digest(release / "MikuMikuStudio.exe"), facade=digest(release / "MMDFacade.dll"), cases=[])
    for version in (926, 932):
        root = output / str(version)
        root.mkdir()
        result = dict(version=version, passed=False)
        summary["cases"].append(result)
        try:
            run_case(release, root, version, result, args.original, args.model, args.panel_only)
        except Exception as exc:
            result["failure"] = str(exc)
        (root / "result.json").write_text(json.dumps(result, indent=2), encoding="utf8")
        print(version, "PASS" if result["passed"] else "FAIL", result.get("failure", ""), flush=True)
    summary["passed"] = all(case["passed"] for case in summary["cases"])
    (output / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf8")
    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
