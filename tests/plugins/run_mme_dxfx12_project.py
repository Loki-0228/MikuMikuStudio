"""Open a valid PMM with MMEffect and DXFX12, then open a renamed PMM copy.

Use a dedicated fixture directory with the PMM, its same-name EMM, and any
relative assets. Absolute asset paths must also be accessible to the test.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

import psutil

from legacy_mmd_cache import is_mme_generation
from host_smoke import send, text, u, windows


def open_project(install, project, renderer, expected_models, trace):
    environment = os.environ.copy()
    for variable, folder in (("LOCALAPPDATA", "local"), ("APPDATA", "roaming"),
                             ("TEMP", "tmp"), ("TMP", "tmp"), ("MMS_CACHE_MANAGER_DIR", "resource-cache")):
        directory = install / folder
        directory.mkdir(exist_ok=True)
        environment[variable] = str(directory)
    environment.pop("MMS_PLUGIN_TEST_DIR", None)
    environment["MIKUMIKUSTUDIO_TRACE_FILE"] = str(trace)
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 0
    process = subprocess.Popen([str(install / "MikuMikuStudio.exe"), "--" + renderer, str(project)],
                               cwd=install, env=environment, startupinfo=startup)
    try:
        ready_since = None
        deadline = time.monotonic() + 45
        while process.poll() is None and time.monotonic() < deadline:
            owned = windows(process.pid)
            dialogs = [text(hwnd) for hwnd, kind in owned if kind == "#32770" and u.IsWindowVisible(hwnd)]
            if dialogs:
                raise RuntimeError(f"Unexpected dialog opening {project.name}: {dialogs}")
            main = next((hwnd for hwnd, kind in owned
                         if kind == "Polygon Movie Maker" and project.name.casefold() in text(hwnd).casefold()), None)
            combo = u.GetDlgItem(main, 436) if main else None
            if combo and send(combo, 0x146) == expected_models + 1:  # CB_GETCOUNT includes the camera row.
                if ready_since is None:
                    u.SetWindowPos(main, None, -15000, -15000, 1080, 760, 0x54)
                    ready_since = time.monotonic()
                elif time.monotonic() - ready_since >= 2:
                    break
            else:
                ready_since = None
            time.sleep(.1)
        else:
            raise RuntimeError(f"{project.name} failed to settle with {expected_models} models; exit={process.poll()}")

        loaded = [Path(row.path) for row in psutil.Process(process.pid).memory_maps()]
        effect = [path for path in loaded if path.name.lower() == "mmeffect.dll"]
        native = [path for path in loaded if path.name.lower() == "dxfx12.dll"]
        if len(effect) != 1 or not is_mme_generation(install, effect[0].parent):
            raise RuntimeError(f"Expected one cached legacy MMEffect: {effect}")
        if native != [install / "PLUGINS/DXFX12.dll"]:
            raise RuntimeError(f"DXFX12 loaded from unexpected location: {native}")
        if not u.PostMessageW(main, 0x10, 0, 0):  # WM_CLOSE
            raise c.WinError(c.get_last_error())
        if process.wait(timeout=15) != 0:
            raise RuntimeError(f"Host returned {process.returncode} closing {project.name}")
        lines = trace.read_text(encoding="utf-8", errors="replace").splitlines()
        if not any("mme-native: started" in line for line in lines):
            raise RuntimeError("DXFX12 did not report successful startup")
        return dict(project=str(project), models=expected_models, modules=list(map(str, effect + native)),
                    exitCode=process.returncode, backend=[line for line in lines if "MME_BACKEND" in line])
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=10)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("release", "mme", "dxfx12", "project", "out"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--models", type=int, required=True)
    parser.add_argument("--backend", choices=("dx9", "dx12"), default="dx9")
    args = parser.parse_args()
    project = args.project.resolve(strict=True)
    emm = project.with_suffix(".emm")
    if project.suffix.lower() != ".pmm" or not emm.is_file() or args.models < 1:
        parser.error("Expected a PMM with its matching EMM and a positive model count")
    if args.out.resolve().is_relative_to(project.parent):
        parser.error("Output must be outside the fixture directory")
    args.out.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="mme-dxfx12-", dir=args.out.resolve()))
    print(root, flush=True)
    install = root / "host"
    legacy = install / "PLUGINS/LEGACY/mme"
    legacy.mkdir(parents=True)
    for name in ("MikuMikuStudio.exe", "MMDFacade.dll"):
        shutil.copy2(args.release / name, install)
    shutil.copy2(args.mme, legacy / "MMEffect.dll")
    shutil.copy2(args.dxfx12, install / "PLUGINS/DXFX12.dll")
    data = install / "data"
    data.mkdir()
    (data / "settings.json").write_text(json.dumps({
        "schemaVersion": 1, "sections": {"autosave": {"enabled": False}, "language": {"modelInfo": 0}}
    }), encoding="utf-8")

    fixture = root / "project"
    original = emm.read_bytes()
    shutil.copytree(project.parent, fixture)
    paired = fixture / project.name
    # Leave the original pair intact. Only the PMM gets the new name.
    with tempfile.NamedTemporaryFile(prefix="renamed-", suffix=".pmm", dir=fixture, delete=False) as handle:
        renamed = Path(handle.name)
    shutil.copy2(paired, renamed)
    report = dict(emmSha256=sha256(original).hexdigest(), runs=[])
    try:
        for path in (paired, renamed):
            if path == renamed and path.with_suffix(".emm").exists():
                raise RuntimeError("The renamed fixture unexpectedly has a matching EMM")
            result = open_project(install, path, args.backend, args.models, root / (path.stem + ".log"))
            report["runs"].append(result)
            if (fixture / emm.name).read_bytes() != original or emm.read_bytes() != original:
                raise RuntimeError("The original EMM changed while opening the project")
    finally:
        (root / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print("PASS both modules loaded, both projects closed normally, original EMM preserved")


if __name__ == "__main__":
    u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
    main()
