"""Exercise layout sessions on isolated MMS installations and non-input desktops."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("host", type=Path)
    parser.add_argument("plugin", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    report = {"host": hashlib.sha256(args.host.read_bytes()).hexdigest(),
              "dll": hashlib.sha256(args.plugin.read_bytes()).hexdigest(), "cases": []}
    for mode in ("ordinary", "bound"):
        run = root / mode
        package = run / "PLUGINS" / "layout-takeover"
        package.mkdir(parents=True)
        (run / "Data").mkdir()
        (run / "local").mkdir()
        (run / "layout-takeover-test-installation.txt").write_bytes(b"MMS layout takeover test installation v1\n")
        exe = run / "MikuMikuDance.exe"
        shutil.copy2(args.host, exe)
        dll = "data-refresh-probe.dll"
        shutil.copy2(args.plugin, package / dll)
        manifest = dict(schemaVersion=1, id="org.example.layout-takeover", name="Layout takeover",
                        version="1.0.0", kind="native", abi=dict(major=1, minMinor=0),
                        entry=dll, architecture="x64", minWindows="6.1.7601",
                        capabilities=["ui.command", "ui.element"],
                        requiresServices=[dict(id="mms.ui.layout.session", major=1, minMinor=0)],
                        dependencies=[], nativeDependencies=[], reloadPolicy="restart")
        (package / "plugin.json").write_text(json.dumps(manifest), encoding="utf-8")
        env = dict(os.environ, LOCALAPPDATA=str(run / "local"), MMS_TEST_DISABLE_IME="1")
        log = run / "result.log"
        with private_desktop() as desktop:
            command = [str(exe), "--layout-takeover-only", mode, "--test-ui=isolated",
                       "--test-desktop=" + desktop]
            with gui_test_host(command, run, desktop, env, log, allow_windowless_exit=True) as proc:
                code = proc.wait(180)
        text = log.read_text(encoding="utf-8", errors="replace")
        passed = code == 0 and all(marker in text for marker in (
            "PASS loaded DLL public layout session roundtrip steps=255",
            "PASS loaded DLL SDK layout session roundtrip steps=127",
            "PASS loaded DLL SDK workspace layout version=1.0",
            "PASS loaded DLL layout parent session version=1.0",
            "PASS actual cross-mount layout takeover",
            "PASS actual layout takeover mode=" + mode))
        report["cases"].append(dict(mode=mode, exitCode=code, desktop=desktop, passed=passed))
        (root / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(mode, "exit", code, "passed", passed, flush=True)
        if not passed:
            print(text[-1600:])
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
