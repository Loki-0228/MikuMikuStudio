"""Assemble a distributable patch from verified local build products."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import zipfile

parser = argparse.ArgumentParser()
parser.add_argument("--launcher", type=Path)
parser.add_argument("--release", type=Path)
parser.add_argument("--base-package", type=Path, help="Freeze native binaries/source from a previously verified package")
parser.add_argument("--output", type=Path, required=True)
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
payload = Path(__file__).resolve().parent
files = {}
if args.base_package:
    with zipfile.ZipFile(args.base_package) as archive:
        files = {name: archive.read(name) for name in archive.namelist()}
    manifest = json.loads(files.pop("SHA256.json"))
    if set(manifest) != set(files) or any(hashlib.sha256(files[name]).hexdigest() != value for name, value in manifest.items()):
        raise RuntimeError("Base package checksum mismatch")
elif args.launcher is None or args.release is None:
    parser.error("Provide --base-package, or both --launcher and --release")
for name in ("README.md", "install.py", "mms_memory.py", "mms_compat.py", "prepare_launcher.py"):
    files[name] = (payload / name).read_bytes()
for name in (() if args.base_package else ("MMD-AINakawari.dll", "AINakawari-LICENSE.txt")):
    files[name] = (args.launcher / name).read_bytes()
for name in (() if args.base_package else ("MikuMikuStudio.exe", "MMDFacade.dll", "MMHack.dll", "PLUGINS/LEGACY/MMDPlugin.dll")):
    files["host/" + name] = (args.release / name).read_bytes()
for name in (() if args.base_package else ("include/mikumikustudio/legacy_memory_bridge.hpp", "sdk/mms/include/mms/legacy_memory.h",
             "src/plugins/legacy_memory_bridge.cpp", "src/plugins/legacy_scene_memory.cpp", "src/plugins/legacy_scene_memory.hpp",
             "tests/legacy_memory_layout_tests.cpp", "tests/legacy_scene_memory_tests.cpp",
             "tests/plugins/run_legacy_memory_snapshot.py", "tests/plugins/run_ainakawari_launcher.py",
             "tests/plugins/test_ainakawari_patch_install.py")):
    files["source/" + name] = (root / name).read_bytes()
if not args.base_package:
    files["mms-build.patch"] = subprocess.check_output(["git", "diff", "--", "CMakeLists.txt", "cmake/plugin_abi.cmake", "src/window/wndproc.cpp"], cwd=root)
for name in ("tests/plugins/test_ainakawari_patch_install.py", "tests/plugins/test_ainakawari_worker_import.py"):
    files["source/" + name] = (root / name).read_bytes()
files["SHA256.json"] = (json.dumps({name: hashlib.sha256(data).hexdigest() for name, data in sorted(files.items())},
                                  indent=2) + "\n").encode()
args.output.parent.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(args.output, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
    for name, data in files.items():
        archive.writestr(name, data)
digest = hashlib.sha256(args.output.read_bytes()).hexdigest()
args.output.with_suffix(args.output.suffix + ".sha256").write_text(f"{digest}  {args.output.name}\n", encoding="ascii")
print(json.dumps({"file": str(args.output.resolve()), "bytes": args.output.stat().st_size, "sha256": digest}))
