"""Check the host and native curve editor without third-party panels on a private Windows desktop."""
from pathlib import Path
import ctypes as c
import shutil
import sys
from tempfile import TemporaryDirectory

from run_camera_motion_write_probe import Editor, isolated_env
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host
from private_text_service import text_service_desktop


def run(release):
    with TemporaryDirectory(prefix="gesture-host-", dir=release.parent) as directory:
        root = Path(directory)
        (root / "plugins").mkdir()
        for filename in ("MikuMikuStudio.exe", "MMDFacade.dll", "plugins/MmsAlembicIO.dll", "plugins/MMSNvidiaAAFix.dll"):
            shutil.copy2(release / filename, root / filename)
        trace = root / "startup.log"
        env = dict(isolated_env(root), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
        with text_service_desktop(root / "text-service") as desktop:
            cmd = [str(root / "MikuMikuStudio.exe"), "--test-ui=isolated", "--test-desktop=" + desktop]
            with gui_test_host(cmd, root, desktop, env, root / "host.log") as child:
                ui = Editor(child)
                main = ui.wait(lambda: next((hwnd for hwnd, name, _ in ui.windows()
                    if name == "Polygon Movie Maker" and ui.api.IsWindowVisible(hwnd)), None), "MMS main window")
                def ready():
                    result = c.c_size_t()
                    return ui.api.IsWindowEnabled(main) and ui.api.SendMessageTimeoutW(
                        main, 0, 0, 0, 2, 500, c.byref(result))

                ui.wait(ready, "responsive editor")
                ui.post(main, 0x111, 32900)  # WM_COMMAND, kAccessoryCurve
                curve = ui.wait(lambda: next((hwnd for hwnd, name, _ in ui.windows()
                    if name == "MikuMikuStudioCurveEditorWindow" and ui.api.IsWindowVisible(hwnd)), None),
                    "native curve editor")
                canvas = ui.api.GetDlgItem(curve, 1020)
                if not canvas or not ui.owns(canvas) or not ui.api.IsWindowVisible(canvas):
                    raise RuntimeError("native curve canvas unavailable")
                # Check registration before the first click, when supported.
                params = (c.c_uint32 * 11)(1)  # TOUCHPAD_PARAMETERS_V1
                if (hasattr(ui.api, "RegisterTouchpadCapableWindow") and
                        hasattr(ui.api, "GetPointerFrameTouchpadInfo") and
                        ui.api.SystemParametersInfoW(0xAE, c.sizeof(params), c.byref(params), 0) and
                        params[1] >= 2 and params[3] & 0x10 and params[4] & 0x180):
                    def pad_bound():
                        log = trace.read_text(encoding="utf-8", errors="replace")
                        return ("GESTURE main touchpadWindow=1" in log and
                                "GESTURE curve touchpadWindow=1" in log)

                    ui.wait(pad_bound, "main window and curve touchpad registration", 10)
                    print("PASS main and curve touchpad registration before first click")
                ui.send(curve, 0x10)
                ui.post(main, 0x10)  # WM_CLOSE
                if child.wait(60):
                    raise RuntimeError("MMS exited with an error")
                print("PASS host startup, native curve editor and normal exit without gesture plugin")


if __name__ == "__main__":
    run(Path(sys.argv[1]).resolve())
