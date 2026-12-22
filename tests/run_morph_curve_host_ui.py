"""Keep the real WindowFromPoint checks independent of other applications."""
import os
from pathlib import Path
import re
import sys
from tempfile import NamedTemporaryFile

from private_ui_desktop import gui_test_host, private_desktop


def run(binary):
    command = [str(Path(binary).resolve(strict=True))]
    logs = Path.cwd() / "Testing" / "morph-curve-host"
    logs.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(dir=logs, suffix=".log", delete=False) as file:
        log = Path(file.name)
    print(f"Morph curve host log: {log}", flush=True)
    try:
        with private_desktop() as desktop, gui_test_host(
            command, Path.cwd(), desktop, dict(os.environ), log, allow_windowless_exit=True
        ) as child:
            status = child.wait(60)
    finally:
        output = log.read_text(encoding="utf-8", errors="replace")
        print(output, end="", flush=True)
    if status != 0:
        raise RuntimeError(f"Morph curve host exited with code {status}")
    if not re.search(r"^morph_curve_host_ui_tests: [1-9]\d* checks, 0 failures$", output, re.MULTILINE):
        raise RuntimeError("Missing successful full morph curve host test summary")


if __name__ == "__main__":
    run(*sys.argv[1:])
