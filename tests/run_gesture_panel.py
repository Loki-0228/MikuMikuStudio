"""Keep the native panel and all of its USER/IME helper threads on a private desktop."""
import os
from pathlib import Path
from shutil import copyfile
import sys
from tempfile import TemporaryDirectory

from private_ui_desktop import gui_test_host
from private_text_service import text_service_desktop


def run(binary, plugin, manifest):
    with TemporaryDirectory(prefix="gesture-panel-", dir=Path.cwd()) as directory:
        root = Path(directory)
        package = root / "PLUGINS" / "gesture-panel"
        package.mkdir(parents=True)
        copyfile(plugin, package / "gesture_panel.dll")
        copyfile(manifest, package / "plugin.json")
        command = [str(Path(binary).resolve()), "--gestures-only", "PLUGINS"]
        log = root / "panel.log"
        try:
            with text_service_desktop(root / "text-service") as desktop, gui_test_host(
                command, root, desktop, dict(os.environ, TEMP=directory, TMP=directory,
                    LOCALAPPDATA=str(root / "Local"), APPDATA=str(root / "Roaming")), log,
                allow_windowless_exit=True,
            ) as child:
                status = child.wait(60)
        finally:
            output = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
            print(output)
        return status or int("PANEL gesture replay:" not in output)


if __name__ == "__main__":
    sys.exit(run(*sys.argv[1:]))
