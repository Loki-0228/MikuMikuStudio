"""Exercise two ordinary MMS processes sharing a cold legacy MME installation."""
import argparse
import configparser
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from legacy_mmd_cache import is_mme_generation


MME_PACKAGE = "org.mikumikustudio.legacy.mme"
AUTO_SAVE_MAPPING = 40022


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def path_length(path):
    return len(str(path).encode("utf-16-le", errors="surrogatepass")) // 2


def settings_file(install):
    key = hashlib.sha256(("MME preferences identity v1" + MME_PACKAGE).encode("ascii")).hexdigest()
    return install / "data/plugins/legacy_mme/settings" / key / "MMEffect.ini"


def deep_install(record, settings_length):
    directory = record
    if settings_length is not None:
        while (missing := settings_length - path_length(settings_file(directory / "install"))) > 0:
            directory /= "p" * max(1, min(100, missing - 1))
    return directory / "install"


def settings_snapshot(path):
    raw_path = str(path)
    if raw_path.startswith("\\\\"):
        raw_path = "\\\\?\\UNC\\" + raw_path[2:]
    else:
        raw_path = "\\\\?\\" + raw_path
    payload = Path(raw_path).read_bytes()
    encoding = "utf-16" if payload.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
    preferences = configparser.ConfigParser(interpolation=None, strict=False)
    preferences.read_string(payload.decode(encoding, errors="replace"))
    return {
        "bytes": len(payload),
        "sha256": hashlib.sha256(payload).hexdigest(),
        "autoSaveMapping": preferences.getboolean("System", "EMMAutoSave"),
        "skipValidation": preferences.getboolean("System", "SkipValidation", fallback=None),
    }


def stage_install(install, template, release, getter):
    for name in (
        "MMSNvidiaAAFix.dll", "data/mmconfig.ini",
        "data/settings.json", "PLUGINS/config.json", "PLUGINS/dx12mmepatch",
        "PLUGINS/LEGACY/mme",
    ):
        source, target = template / name, install / name
        target.parent.mkdir(parents=True, exist_ok=True)
        if source.is_dir():
            shutil.copytree(source, target)
        else:
            shutil.copy2(source, target)
    for name in ("MikuMikuStudio.exe", "MMDFacade.dll", "PLUGINS/LEGACY/MMDPlugin.dll"):
        shutil.copy2(release / name, install / name)
    package = install / "PLUGINS/test-ordinary-scene-getter"
    package.mkdir()
    shutil.copy2(getter, package / "legacy_scene_dispatch_fixture.dll")
    shutil.copy2(release / "native_auto_dependency.dll", package)
    return package / "legacy_scene_dispatch_fixture.dll"


def window_api():
    api = c.WinDLL("user32", use_last_error=True)
    callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    api.EnumWindows.argtypes = [callback, w.LPARAM]
    api.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
    api.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
    api.GetWindowTextW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
    api.GetMenu.argtypes = [w.HWND]
    api.GetMenu.restype = w.HMENU
    api.GetMenuState.argtypes = [w.HMENU, w.UINT, w.UINT]
    api.GetMenuState.restype = w.UINT
    api.SetWindowPos.argtypes = [w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT]
    api.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
    api.SendMessageTimeoutW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM,
                                       w.UINT, w.UINT, c.POINTER(c.c_size_t)]
    api.SendMessageTimeoutW.restype = c.c_ssize_t
    return api, callback


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--release", type=Path, required=True)
    parser.add_argument("--template", type=Path, required=True, help="Disposable working MME install")
    parser.add_argument("--getter", type=Path, required=True)
    parser.add_argument("--project", type=Path, required=True)
    parser.add_argument("--models", type=int, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--min-settings-path-length", type=int,
                        help="Stage a deeper installation and verify MME settings survive a restart")
    parser.add_argument("--require-discovery-cache", action="store_true",
                        help="Require both discovery publication and a valid recognition record")
    args = parser.parse_args()
    deep = args.min_settings_path_length is not None
    if deep and args.min_settings_path_length < 260:
        parser.error("--min-settings-path-length must be at least 260 Windows path code units")
    record = Path(tempfile.mkdtemp(prefix="legacy-mme-instances-", dir=args.out.resolve()))
    install = deep_install(record, args.min_settings_path_length)
    project = args.project.resolve()
    exe = install / "MikuMikuStudio.exe"
    report = {"passed": False, "install": str(install), "project": str(project), "processes": {}, "checks": []}
    if deep:
        settings = settings_file(install)
        report["pathLengths"] = {"install": path_length(install), "executable": path_length(exe),
                                 "managedSettings": path_length(settings),
                                 "settingsLock": path_length(settings.with_name("preferences.lock"))}
        report["managedSettings"] = {"path": str(settings)}
    processes = {}
    api, callback = window_api()

    def windows(process):
        found = []

        @callback
        def visit(hwnd, _):
            pid = w.DWORD()
            api.GetWindowThreadProcessId(hwnd, c.byref(pid))
            if pid.value == process.pid:
                kind, title = c.create_unicode_buffer(128), c.create_unicode_buffer(512)
                api.GetClassNameW(hwnd, kind, len(kind))
                api.GetWindowTextW(hwnd, title, len(title))
                found.append((hwnd, kind.value, title.value))
            return True

        api.EnumWindows(visit, 0)
        return found

    def probe(label, command, expected):
        process = processes[label]
        deadline = time.monotonic() + 90
        hwnd = None
        last = {}
        while process.poll() is None and time.monotonic() < deadline:
            entries = windows(process)
            dialogs = [title for _, kind, title in entries if kind == "#32770"]
            if any("MMDFacade" in title for title in dialogs):
                raise RuntimeError(f"{label}: {dialogs}")
            if hwnd is None:
                hwnd = next((handle for handle, kind, _ in entries if kind == "Polygon Movie Maker"), None)
                if hwnd:
                    api.SetWindowPos(hwnd, None, -10000, -10000, 0, 0, 0x15)
            if hwnd:
                result = c.c_size_t()
                c.set_last_error(0)
                delivered = api.SendMessageTimeoutW(hwnd, 0x8511, command, 0, 2, 1500, c.byref(result))
                last = {"delivered": bool(delivered), "reply": hex(result.value), "win32": c.get_last_error()}
                if delivered and result.value == expected:
                    report["checks"].append(dict(process=label, command=command, **last))
                    return hwnd
            time.sleep(.15)
        raise RuntimeError(f"{label}: getter {command} expected {expected:#x}, last {last}, "
                           f"exit {process.poll()}, windows {windows(process)}")

    def close(label, hwnd):
        if not api.PostMessageW(hwnd, 0x10, 0, 0):
            raise c.WinError(c.get_last_error())
        code = processes[label].wait(timeout=25)
        report["processes"][label]["exit"] = code
        if code:
            raise RuntimeError(f"{label}: shutdown returned {code}")

    def launch(name, paths, env):
        trace = record / f"{name}.log"
        processes[name] = subprocess.Popen([str(exe), *paths], cwd=install,
                                           env=dict(env, MIKUMIKUSTUDIO_TRACE_FILE=str(trace)))
        report["processes"][name] = {"pid": processes[name].pid, "trace": trace.name}

    def auto_save_checked(hwnd):
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            state = api.GetMenuState(api.GetMenu(hwnd), AUTO_SAVE_MAPPING, 0)
            if state != 0xffffffff:
                return bool(state & 8)
            time.sleep(.15)
        raise RuntimeError("MME Auto Save Mapping File menu command was unavailable")

    try:
        getter = stage_install(install, args.template.resolve(), args.release.resolve(), args.getter.resolve())
        report["sha256"] = {str(path.relative_to(install)): sha256(path) for path in (
            exe, getter, install / "MMDFacade.dll",
            install / "PLUGINS/LEGACY/MMDPlugin.dll", install / "PLUGINS/LEGACY/mme/MMEffect.dll",
            install / "PLUGINS/dx12mmepatch/dx12mmepatch.dll",
        )}
        report["projectSha256"] = sha256(project)
        env = os.environ.copy()
        for name, path in (("LOCALAPPDATA", "Local"), ("APPDATA", "Roaming"), ("TEMP", "temp"),
                           ("TMP", "temp"), ("MMS_CACHE_MANAGER_DIR", "resource-cache")):
            location = record / path
            location.mkdir(exist_ok=True)
            env[name] = str(location)
        env["MMS_TEST_ORDINARY_GETTER"] = "1"
        for name, paths in (("project", [str(project)]), ("blank", [])):
            launch(name, paths, env)
        blank = probe("blank", 3, 0x720)
        expected = 0x720 + args.models
        probe("project", 0, expected)  # Write to the private scene view.
        probe("blank", 3, 0x720)
        probe("project", 2, expected)  # Check the original camera and the same model view.
        close("blank", blank)
        scene = probe("project", 2, expected)
        if deep:
            initial = settings_snapshot(settings)
            report["managedSettings"]["cold"] = initial
            if auto_save_checked(scene) != initial["autoSaveMapping"]:
                raise RuntimeError("MME menu did not read Auto Save Mapping File from managed settings")
            result = c.c_size_t()
            if not api.SendMessageTimeoutW(scene, 0x111, AUTO_SAVE_MAPPING, 0, 2, 5000, c.byref(result)):
                raise c.WinError(c.get_last_error())
            if auto_save_checked(scene) == initial["autoSaveMapping"]:
                raise RuntimeError("MME Auto Save Mapping File menu did not toggle")
        close("project", scene)
        if deep:
            updated = settings_snapshot(settings)
            report["managedSettings"]["afterMenuWrite"] = updated
            if updated["autoSaveMapping"] == initial["autoSaveMapping"]:
                raise RuntimeError("MME did not write the changed setting into the managed file")
            launch("settings-reopen", [str(project)], env)
            probe("settings-reopen", 0, expected)
            reopened = probe("settings-reopen", 2, expected)
            report["managedSettings"]["reopenedMenuChecked"] = auto_save_checked(reopened)
            if report["managedSettings"]["reopenedMenuChecked"] != updated["autoSaveMapping"]:
                raise RuntimeError("The restarted MME did not load the saved menu setting")
            close("settings-reopen", reopened)
            report["managedSettings"]["afterRestart"] = settings_snapshot(settings)
            if report["managedSettings"]["afterRestart"]["autoSaveMapping"] != updated["autoSaveMapping"]:
                raise RuntimeError("Restarting MME replaced the saved setting")
        directories = []
        for item in report["processes"].values():
            trace = (record / item["trace"]).read_text(encoding="utf-8", errors="replace")
            marker = f"LEGACY_MME {MME_PACKAGE} loaded from "
            directories.append(next(line.split(marker, 1)[1] for line in trace.splitlines() if marker in line))
            item["mmeDirectory"] = directories[-1]
            if not any("Patch4MMS" in line and "actual=12" in line and "mme=1" in line and "bridge=1" in line
                       for line in trace.splitlines()):
                raise RuntimeError(f"No DX12 MME bridge in {item['trace']}")
            if args.require_discovery_cache:
                warnings = [line for line in trace.splitlines()
                            if "legacy discovery cache unavailable" in line or "legacy discovery cache ignored" in line]
                item["discoveryCacheWarnings"] = warnings
                if warnings:
                    raise RuntimeError(f"Discovery cache warning in {item['trace']}: {warnings}")
        cache = Path(directories[0])
        if len(set(directories)) != 1 or not is_mme_generation(install, cache):
            raise RuntimeError("The processes did not share the staged legacy DLL cache")
        if (cache / "MMHack.dll").exists() or (install / "MMHack.dll").exists():
            raise RuntimeError("The built-in MME install staged a separate MMHack.dll")
        report["cachedSha256"] = {name: sha256(cache / name) for name in ("MMEffect.dll", "MMDFacade.dll")}
        if report["cachedSha256"]["MMDFacade.dll"] != report["sha256"]["MMDFacade.dll"]:
            raise RuntimeError("The cached MME bridge differs from the installed facade")
        if args.require_discovery_cache:
            discovery = install / "cache/plugins/legacy-discovery.json"
            snapshot = json.loads(discovery.read_text(encoding="utf-8"))
            mme = next((entry for entry in snapshot["files"] if entry["path"] == r"legacy\mme\mmeffect.dll"), {})
            original = sha256(install / "PLUGINS/LEGACY/mme/MMEffect.dll")
            if snapshot["schemaVersion"] != 6 or mme.get("profile") != "mme_callbacks" or mme.get("hash") != original:
                raise RuntimeError("Discovery cache did not publish the recognized MME image")
            if list(discovery.parent.glob("legacy-discovery-*.tmp")):
                raise RuntimeError("Discovery cache left an unpublished temporary file")
            report["discoveryCache"] = {"path": str(discovery), "sha256": sha256(discovery),
                                        "entries": len(snapshot["files"])}
        if deep:
            report["pathLengths"]["cachedDlls"] = {name: path_length(cache / name) for name in report["cachedSha256"]}
        if sha256(project) != report["projectSha256"]:
            raise RuntimeError("The original PMM changed during the read-only probe")
        report["passed"] = True
    except Exception as error:
        report["failure"] = str(error)
        for label, process in processes.items():
            report["processes"][label]["windowsAtFailure"] = windows(process)
    finally:
        for process in processes.values():
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=15)
        (record / "summary.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(record / "summary.json", flush=True)
        if "failure" in report:
            print(report["failure"], flush=True)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
