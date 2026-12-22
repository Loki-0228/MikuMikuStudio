"""Opt-in integration using locally supplied original MME DLLs, never shipped.

Run from an interactive Windows desktop. Each case has its own installation,
data directory, original DLL copies, and deliberately renamed test executable.
"""
from pathlib import Path
import argparse
import ctypes
import hashlib
import json
import os
import shutil
import subprocess
import tempfile

from legacy_mmd_cache import MME_CACHE, cached_modules

ROOT = Path(__file__).resolve().parents[2]


def isolated_environment(directory):
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("MMS_")}
    for name in ("temp", "local"):
        (directory / name).mkdir()
    env.update(TEMP=str(directory / "temp"), TMP=str(directory / "temp"),
               LOCALAPPDATA=str(directory / "local"))
    return env

X_MESH = """xof 0303txt 0032
Mesh {
3;
-1.0;0.0;0.0;,
0.0;2.0;0.0;,
1.0;0.0;0.0;;
1;
3;0,1,2;;
MeshMaterialList {
1;1;0;;
Material { 1.0;0.0;0.0;1.0;; 1.0; 0.0;0.0;0.0;; 0.0;0.0;0.0;; }
}
}
"""
FX = """float4x4 WVP : WORLDVIEWPROJECTION;
struct Input { float4 position : POSITION0; };
struct Output { float4 position : POSITION0; };
Output VS(Input input) { Output o; o.position = mul(input.position, WVP); return o; }
float4 PS() : COLOR0 { return float4(0,1,0,1); }
technique Object < string MMDPass = "object"; > {
pass P { CullMode = NONE; AlphaBlendEnable = FALSE;
VertexShader = compile vs_3_0 VS(); PixelShader = compile ps_3_0 PS(); }
}
"""

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--originals", type=Path, required=True)
    parser.add_argument("--host", type=Path, default=ROOT / "build/cmake/tests/mme/Release/MikuMikuDance.exe")
    parser.add_argument("--adapter", type=Path, default=ROOT / "build/cmake/Release/MMDFacade.dll")
    parser.add_argument("--ascii-only", action="store_true")
    parser.add_argument("--bridge", type=Path, help="Use the built-in MMHack bridge instead of the original hack")
    parser.add_argument("--automatic", action="store_true", help="Discover the original MME under LEGACY without a manifest")
    parser.add_argument("--patch", type=Path)
    parser.add_argument("--backend", choices=["dx9", "dx12"], default="dx9")
    parser.add_argument("--require-on12", action="store_true")
    args = parser.parse_args()
    originals = {name: args.originals.resolve() / name for name in ("MMHack.dll", "MMEffect.dll")}
    before = {name: digest(path) for name, path in originals.items()}
    verification = ROOT / "build/verification"
    verification.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="legacy-mme-", dir=verification))
    report = {"root": str(root), "originals": before, "cases": []}
    names = ["MikuMikuDance.exe", "An arbitrarily named MMS.exe"]
    if not args.ascii_only:
        names.append("自定义名字的MMS.exe")
    for index, name in enumerate(names):
        directory = root / str(index)
        directory.mkdir()
        exe = directory / name
        shutil.copy2(args.host, exe)
        shutil.copy2(args.adapter, directory / "MMDFacade.dll")
        if args.bridge:
            shutil.copy2(args.bridge, directory / "MMHack.dll")
        package = directory / ("PLUGINS/LEGACY/effects/user" if args.automatic else "PLUGINS/effects/user/legacy_mme")
        package.mkdir(parents=True)
        for filename, path in originals.items():
            shutil.copy2(path, package / filename)
        (package / "MMEffect.ini").write_text("[System]\nSkipValidation=true\nEMMAutoSave=false\n", encoding="ascii")
        manifest = dict(schemaVersion=1, id="user.legacy.mme", name="Local MME", version="0.37.0",
                        kind="legacy_mme", entry="MMEffect.dll", hack="MMHack.dll",
                        architecture="x64", minWindows="6.1.0", reloadPolicy="restart")
        if args.bridge:
            manifest.pop("hack")
        if args.automatic:
            if not args.bridge: raise ValueError("automatic MME requires the built-in bridge")
        else: (package / "plugin.json").write_text(json.dumps(manifest), encoding="utf-8")
        (directory / "PLUGINS/config.json").write_text(json.dumps(dict(schemaVersion=1, maxDepth=3,
            disabledPlugins=[])), encoding="utf-8")
        if args.patch: shutil.copytree(args.patch, directory / "PLUGINS/dx12mmepatch")
        model = directory / "probe.x"
        model.write_text(X_MESH, encoding="ascii")
        model.with_suffix(".fx").write_text(FX, encoding="ascii")
        project = directory / "relative-project"
        (project / "effects").mkdir(parents=True)
        (project / "scene.emm").write_text("[Effect]\nPmd1=effects/relative.fx\n", encoding="ascii")
        (project / "effects/relative.fx").write_text("project-relative-effect", encoding="ascii")
        case = dict(executable=name, hostHash=digest(exe), adapterHash=digest(directory / "MMDFacade.dll"))
        environment = isolated_environment(directory)
        environment["MIKUMIKUSTUDIO_TRACE_FILE"] = str(directory / "runtime.log")
        with (directory / "result.log").open("wb") as out:
            try:
                run = subprocess.run([str(exe), str(model), "1", "--legacy-package", "--"+args.backend], cwd=directory,
                                     env=environment, stdin=subprocess.DEVNULL,
                                     stdout=out, stderr=subprocess.STDOUT, timeout=90,
                                     creationflags=subprocess.CREATE_NO_WINDOW)
                case["exitCode"] = run.returncode
            except subprocess.TimeoutExpired:
                case.update(exitCode=None, error="timeout")
        log = (directory / "result.log").read_text(encoding="utf-8", errors="replace")
        case["sourceCopiesUnchanged"] = all(digest(package / n) == h for n, h in before.items())
        case["settingsRemainInData"] = not any(directory.glob("MMEffect.*"))
        case["passed"] = case.get("exitCode") == 0 and "PASS renamed packaged MME" in log and case["sourceCopiesUnchanged"] and case["settingsRemainInData"]
        if args.require_on12:
            trace = (directory / "runtime.log").read_text(encoding="utf-8", errors="replace")
            case["actualDeviceOn12"] = "MME_BACKEND D3D12 active via D3D9On12" in trace
            case["passed"] &= case["actualDeviceOn12"]
        case["cacheDlls"] = [str(p.relative_to(directory)) for p in (directory / "cache").rglob("*.dll")]
        case["cacheSeparated"] = bool(case["cacheDlls"]) and not any((directory / "data").rglob("*.dll"))
        case["passed"] &= case["cacheSeparated"]
        stable = list((directory / "data/plugins/legacy_mme/settings").glob("*/MMEffect.ini"))
        case["stableSettings"] = len(stable) == 1 and "wide=retained" in stable[0].read_text(encoding="utf-8", errors="replace")
        case["passed"] = case["passed"] and case["stableSettings"]
        if case["passed"]:
            # Change only this isolated installation's original adapter copy.
            # A PE overlay changes the cache key while retaining exported code.
            with (directory / "MMDFacade.dll").open("ab") as adapter:
                adapter.write(b"MMS settings upgrade probe")
            with (directory / "upgrade.log").open("wb") as out:
                upgrade = subprocess.run([str(exe), str(model), "1", "--legacy-package", "--"+args.backend], cwd=directory,
                    env=environment, stdin=subprocess.DEVNULL, stdout=out,
                    stderr=subprocess.STDOUT, timeout=90, creationflags=subprocess.CREATE_NO_WINDOW)
            case["upgradeExitCode"] = upgrade.returncode
            generations = [p.parent for p in cached_modules(directory, "MMEffect.dll", MME_CACHE)]
            case["upgradeRetainedSettings"] = upgrade.returncode == 0 and len(generations) == 2 and len(stable) == 1 and \
                stable[0].read_text(encoding="utf-8", errors="replace").count("wide=retained") >= 2 and \
                all(not (p / "MMEffect.ini").exists() for p in generations)
            case["passed"] = case["passed"] and case["upgradeRetainedSettings"]
        if case["passed"] and index == 0:
            def refused(log_name, reason):
                # The dialog is localized. Match only diagnostics appended by this launch.
                startup = directory / MME_CACHE / "startup.log"
                offset = startup.stat().st_size
                result = subprocess.run([str(exe), str(model), "1", "--legacy-package", "--"+args.backend], cwd=directory,
                    env=environment, stdin=subprocess.DEVNULL, capture_output=True, timeout=90, creationflags=subprocess.CREATE_NO_WINDOW)
                output = result.stdout + result.stderr
                (directory / log_name).write_bytes(output)
                with startup.open("rb") as log:
                    log.seek(offset)
                    return result.returncode == 8 and b"MMDFacade" in output and reason in log.read()

            kernel = ctypes.WinDLL("kernel32", use_last_error=True)
            kernel.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p]
            kernel.CreateFileW.restype = ctypes.c_void_p
            kernel.CloseHandle.argtypes = [ctypes.c_void_p]
            lock = kernel.CreateFileW(str(stable[0].parent / "preferences.lock"), 0x80000000, 0, None, 3, 0x80, None)
            if lock in (None, ctypes.c_void_p(-1).value):
                raise RuntimeError("cannot hold isolated preferences lock")
            try:
                case["lockedPreferencesRefused"] = refused("locked.log", b"legacy file access error 32")
            finally:
                kernel.CloseHandle(lock)

            def refuses_unattributed(generation, log_name):
                old = generation / "MMEffect.ini"
                original = b"[System]\nSkipValidation=true\n;unattributed-old-preferences\n"
                old.write_bytes(original)
                try:
                    return (refused(log_name, b"unattributed old MMEffect.ini") and
                            not stable[0].exists() and old.read_bytes() == original)
                finally:
                    old.unlink()

            backup = stable[0].with_name("preserved-settings.ini")
            stable[0].rename(backup)
            try:
                previous = directory / "cache/plugins/legacy_mme" / ("a" * 64)
                previous.mkdir(parents=True)
                case["unattributedPreferencesRefused"] = refuses_unattributed(generations[0], "conflict.log")
                case["oldCachePreferencesRefused"] = refuses_unattributed(previous, "prior-conflict.log")
                sentinel = directory / "hardlink-sentinel.ini"
                sentinel.write_bytes(b"[System]\n;must-not-change\n")
                os.link(sentinel, stable[0])
                try:
                    case["hardlinkedPreferencesRefused"] = (refused("hardlink.log", b"invalid legacy preferences file")
                        and sentinel.read_bytes() == b"[System]\n;must-not-change\n")
                finally:
                    stable[0].unlink()
            finally:
                backup.rename(stable[0])
            case["passed"] &= all(case[key] for key in ("lockedPreferencesRefused", "unattributedPreferencesRefused",
                                                        "oldCachePreferencesRefused", "hardlinkedPreferencesRefused"))
        if case["passed"] and index == 0:
            # Make the generated cache absent while retaining all settings.
            # Keep the old cache as evidence instead of deleting test files.
            preferences_before = stable[0].read_bytes()
            (directory / "cache").rename(directory / "cache-before-rebuild")
            with (directory / "rebuild.log").open("wb") as out:
                rebuilt = subprocess.run([str(exe), str(model), "1", "--legacy-package", "--"+args.backend], cwd=directory,
                    env=environment, stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                    timeout=90, creationflags=subprocess.CREATE_NO_WINDOW)
            case["cacheRebuiltWithSettings"] = rebuilt.returncode == 0 and \
                bool(cached_modules(directory, "MMEffect.dll", MME_CACHE)) and \
                stable[0].read_bytes().count(b"wide=retained") > preferences_before.count(b"wide=retained") and \
                not any((directory / "data").rglob("*.dll"))
            case["passed"] &= case["cacheRebuiltWithSettings"]
        report["cases"].append(case)
        print(name, case["passed"], case.get("exitCode"), flush=True)
        if not case["passed"]:
            print(log[-3000:].encode('ascii', errors='backslashreplace').decode('ascii'), flush=True)
            break
    report["originalsUnchanged"] = all(digest(p) == before[n] for n, p in originals.items())
    report["passed"] = report["originalsUnchanged"] and len(report["cases"]) == len(names) and all(c["passed"] for c in report["cases"])
    (root / "summary.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print(root / "summary.json", flush=True)
    return 0 if report["passed"] else 1

if __name__ == "__main__":
    raise SystemExit(main())
