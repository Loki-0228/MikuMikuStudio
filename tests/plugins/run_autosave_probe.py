"""Run one hidden autosave case in a new folder with an original PMD fixture.

Pass --crash-callback, --crash-window, --crash-worker or --crash-stale after the output folder
to test recovery when direct serialization of the live scene is unavailable.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pmd_selection_fixtures import make_fixture

binary, output = [Path(arg).resolve() for arg in sys.argv[1:3]]
mode = sys.argv[3:]
output.mkdir(exist_ok=False)
(output / "Data").mkdir()
make_fixture(output / "fixture", 255, [f"toon{i:02}.bmp" for i in range(1, 11)])
shutil.copy2(binary, output / "autosave.exe")
startup = subprocess.STARTUPINFO()
startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
startup.wShowWindow = 0
env = os.environ.copy()
env["LOCALAPPDATA"] = str(output / "profile")
with (output / "result.log").open("w", encoding="utf-8") as log:
    result = subprocess.run([str(output / "autosave.exe"), str(output), *mode], cwd=output, env=env,
                            startupinfo=startup, stdout=log, stderr=subprocess.STDOUT, timeout=120)
transcript = (output / "result.log").read_text(encoding="utf-8", errors="replace")
report = {"binary": str(binary), "sha256": hashlib.sha256(binary.read_bytes()).hexdigest(), "exitCode": result.returncode}
if mode and mode[0] in ("--crash", "--crash-default", "--crash-disabled", "--crash-callback",
                        "--crash-window", "--crash-worker", "--crash-stale"):
    marker = ("PASS worker recovery" if mode[0] in ("--crash-worker", "--crash-stale")
              else "PASS actual unhandled-exception recovery")
    report.update(mode=mode[0], verified=marker in transcript)
(output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
sys.stdout.reconfigure(encoding="utf-8", errors="replace")
print(transcript)
if result.returncode == 0 and report.get("verified") is False:
    sys.exit("Crash probe ended before the recovery assertions completed")
sys.exit(result.returncode)
