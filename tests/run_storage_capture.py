"""Run storage capture and publication checks without displaying test windows."""
import os
from pathlib import Path
import sys
import tempfile

from private_ui_desktop import gui_test_host, private_desktop


def main(binary):
    with tempfile.TemporaryDirectory(prefix="storage-capture-", dir=Path.cwd()) as directory:
        root = Path(directory)
        log = root / "result.log"
        env = dict(os.environ, TEMP=directory, TMP=directory)
        with private_desktop() as desktop, gui_test_host(
            [str(binary), "--storage-capture-only"], root, desktop, env, log, allow_windowless_exit=True
        ) as child:
            result = child.wait(120)
        output = log.read_text(encoding="utf-8", errors="replace")
        print(output)
        return result or int("PASS storage capture and publication checks=" not in output)


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1]).resolve()))
