"""Exercise the stock scene view through a separately loaded 1.0 DLL."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile


def main():
    with tempfile.TemporaryDirectory(prefix="mms-view-", dir=Path.cwd()) as folder:
        root = Path(folder).absolute()
        plugins = root / "plugins"
        plugins.mkdir()
        host = root / "MikuMikuDance.exe"
        shutil.copyfile(sys.argv[1], host)
        shutil.copyfile(sys.argv[2], plugins / "scene_view_probe.dll")
        trace = root / "trace.log"
        run = subprocess.run([host, root / "fixture", "--scene-view"], cwd=root, timeout=90,
                             creationflags=subprocess.CREATE_NO_WINDOW, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT,
                             env=dict(os.environ, MMS_PLUGIN_TEST_DIR=str(plugins),
                                      MIKUMIKUSTUDIO_TRACE_FILE=str(trace)))
        print(run.stdout.decode("utf-8", errors="replace"))
        verified = run.stdout.count(b"camera pixels left=") == 6 and b"PASS same-frame plugin views" in run.stdout
        if (run.returncode or not verified) and trace.is_file():
            print(trace.read_text(encoding="utf-8", errors="replace")[-2500:])
        run.check_returncode()
        if not verified:
            raise RuntimeError("Missing plugin camera pixel verification")


if __name__ == "__main__":
    main()
