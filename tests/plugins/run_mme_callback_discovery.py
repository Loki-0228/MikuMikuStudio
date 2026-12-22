"""Exercise loose x64 MME builds in a fresh installation on a non-input desktop."""
import argparse
import json
from pathlib import Path
import shutil
import sys

from run_legacy_mme_probe import FX, X_MESH, digest, isolated_environment

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop


def run(build, root, effects):
    exe = root / "MMS test.exe"
    shutil.copyfile(build / "tests/mme/Release/MikuMikuDance.exe", exe)
    shutil.copyfile(build / "Release/MMDFacade.dll", root / "MMDFacade.dll")
    package = root / "PLUGINS/legacy932"
    package.mkdir(parents=True)
    entry = package / "MMEffect.dll"
    (package / "MMEffect.ini").write_text("[System]\nEMMAutoSave=false\n", encoding="ascii")
    model = root / "probe.x"
    model.write_text(X_MESH, encoding="ascii")
    model.with_suffix(".fx").write_text(FX, encoding="ascii")
    project = root / "relative-project"
    (project / "effects").mkdir(parents=True)
    (project / "scene.emm").write_text("[Effect]\nPmd1=effects/relative.fx\n", encoding="ascii")
    (project / "effects/relative.fx").write_text("project-relative-effect", encoding="ascii")
    env = isolated_environment(root)
    cache = root / "cache/plugins/legacy-discovery.json"
    report = {"host": digest(exe), "facade": digest(root / "MMDFacade.dll"), "cases": []}
    settings = None
    for i, source in enumerate(effects):
        source_hash = digest(source)
        shutil.copyfile(source, entry)
        for phase in ("cold", "warm"):
            case = {"source": str(source), "hash": source_hash, "phase": phase}
            report["cases"].append(case)
            label = f"{i}-{phase}"
            log = root / (label + ".log")
            env["MIKUMIKUSTUDIO_TRACE_FILE"] = str(root / (label + "-runtime.log"))
            with private_desktop() as desktop:
                cmd = [str(exe), str(model), "1", "--legacy-package", "--dx9", "--test-desktop=" + desktop]
                with gui_test_host(cmd, root, desktop, env, log) as child:
                    case.update(desktop=desktop, observed=child.actual_desktop, exit=child.wait(90))
            case["unchanged"] = digest(source) == source_hash == digest(entry)
            case["rendered"] = "PASS renamed packaged MME" in log.read_text(encoding="utf-8", errors="replace")
            snapshot = json.loads(cache.read_bytes()) if cache.is_file() else {}
            matches = [f for f in snapshot.get("files", []) if f["path"] == r"legacy932\mmeffect.dll"]
            case["discovered"] = (snapshot.get("schemaVersion") == 6 and len(matches) == 1 and
                                  matches[0]["hash"] == source_hash and matches[0]["profile"] == "mme_callbacks"
                                  and not matches[0]["error"])
            paths = list((root / "data/plugins/legacy_mme/settings").glob("*/MMEffect.ini"))
            if not settings and len(paths) == 1:
                settings = paths[0]
            case["stable"] = (len(paths) == 1 and paths[0] == settings and
                              "wide=retained" in settings.read_text(encoding="utf-8", errors="replace"))
            case["passed"] = (case["exit"] == 0 and case["observed"] == desktop and
                              all(case[k] for k in ("discovered", "rendered", "unchanged", "stable")) and
                              not (package / "plugin.json").exists())
            (root / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
            print(label, "PASS" if case["passed"] else "FAIL", source_hash[:12], case["exit"], flush=True)
            if not case["passed"]:
                print(log.read_text(encoding="utf-8", errors="replace")[-900:])
                return 1
    return 0


def run_product(build, root, effect):
    from run_original_legacy_plugins import files, environment
    from run_facade_native_flags_probe import desktop_receipt, owned_windows, text, u
    from types import SimpleNamespace
    import time

    root.mkdir()
    exe = build / "Release/MikuMikuStudio.exe"
    facade = build / "Release/MMDFacade.dll"
    files(SimpleNamespace(facade=facade), root, [], exe)
    entry = root / "PLUGINS/legacy932/MMEffect.dll"
    entry.parent.mkdir(parents=True)
    shutil.copyfile(effect, entry)
    trace = root / "trace.log"
    env = environment(root)
    with private_desktop() as desktop:
        command = [str(root / exe.name), "--test-ui=isolated", "--test-desktop=" + desktop, "--dx9"]
        with gui_test_host(command, root, desktop, env, root / "process.log") as child:
            deadline = time.monotonic() + 50
            while child.poll() is None and time.monotonic() < deadline:
                windows = owned_windows(child.pid)
                dialogs = [text(h) for h, cls, _ in windows if cls == "#32770" and u.IsWindowVisible(h)]
                if dialogs:
                    raise RuntimeError("Unexpected startup dialogs: " + repr(dialogs))
                main = next((h for h, cls, _ in windows if cls == "Polygon Movie Maker" and
                             u.IsWindowVisible(h) and u.IsWindowEnabled(h)), None)
                if main and trace.is_file() and "coord state=" in trace.read_text("utf8", errors="replace"):
                    break
                time.sleep(.1)
            else:
                raise RuntimeError("No interactive first frame")
            receipt = desktop_receipt(main, child.pid, desktop)
            if receipt["receivesInput"] or receipt["tid"] != child.tid:
                raise RuntimeError("Unexpected test desktop")
            if not u.PostMessageW(main, 0x10, 0, 0) or child.wait(25):
                raise RuntimeError("Normal shutdown failed")
    result = trace.read_text("utf8", errors="replace")
    if ("LEGACY_MME org.mikumikustudio.legacy.mme loaded from " not in result or
            "NORMAL_EXIT code=0" not in result or "initialization failed" in result or
            "startup failed" in result or digest(entry) != digest(effect)):
        raise RuntimeError("MME failed to start or the effect source changed")
    (root / "result.json").write_text(json.dumps(dict(host=digest(root / exe.name), facade=digest(root / facade.name),
        effect=digest(entry), desktop=receipt, passed=True), indent=2), encoding="utf8")
    print("PASS product first frame and clean shutdown", digest(entry)[:12], flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--effect", type=Path, action="append", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    build = args.build.resolve()
    effects = [p.resolve(strict=True) for p in args.effect]
    if run(build, root, effects):
        return 1
    for i, effect in enumerate(effects):
        run_product(build, root / f"product-{i}", effect)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
