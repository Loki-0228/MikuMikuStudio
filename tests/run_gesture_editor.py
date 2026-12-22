"""Run the real editor gesture test in disposable settings on a private desktop."""
from pathlib import Path
import json
import os
import shutil
import sys
from tempfile import TemporaryDirectory

from private_ui_desktop import gui_test_host
from private_text_service import text_service_desktop


def run(source, plugin):
    with TemporaryDirectory(prefix="gesture-editor-", dir=Path.cwd()) as directory:
        root = Path(directory)
        for name in ("data", "PLUGINS"):
            (root / name).mkdir()
        exe = shutil.copy2(source, root / Path(source).name)
        package = root / "PLUGINS" / "gesture-fixture"
        package.mkdir()
        shutil.copy2(plugin, package / "hud-fixture.dll")
        (package / "plugin.json").write_text(json.dumps({
            "schemaVersion": 1, "id": "org.example.gesture-editor", "name": "Gesture test",
            "version": "1.0.0", "kind": "native", "abi": {"major": 1, "minMinor": 0},
            "entry": "hud-fixture.dll", "architecture": "x64", "minWindows": "10.0.0",
            "capabilities": ["ui.command", "ui.input", "ui.hud", "ui.gesture"],
            "requiresServices": [{"id": "mms.ui.hud", "major": 1, "minMinor": 0}],
            "dependencies": [], "nativeDependencies": [], "reloadPolicy": "restart"
        }), encoding="utf-8")
        env = dict(os.environ, LOCALAPPDATA=str(root / "Local"), APPDATA=str(root / "Roaming"),
                   TEMP=directory, TMP=directory, MMS_PLUGIN_TEST_DIR=str(root / "PLUGINS"))
        log = root / "editor.log"
        try:
            with text_service_desktop(root / "text-service") as desktop, gui_test_host(
                [str(exe), "editor", "--test-ui=isolated", "--test-desktop=" + desktop],
                root, desktop, env, log, allow_windowless_exit=True
            ) as child:
                status = child.wait(60)
        finally:
            output = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
            print(output)
        return status or int("PASS MainWndProc" not in output)


if __name__ == "__main__":
    sys.exit(run(*sys.argv[1:]))
