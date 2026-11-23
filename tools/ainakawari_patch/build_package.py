"""Assemble a distributable patch from verified local build products."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import zipfile

parser = argparse.ArgumentParser()
parser.add_argument("--launcher", type=Path)
parser.add_argument("--release", type=Path, required=True, help="Release directory with the matching host and combined MMDFacade.dll")
parser.add_argument("--base-package", type=Path, help="Reuse the verified AINakawari launcher and license")
parser.add_argument("--output", type=Path, required=True)
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "tests/plugins"))
from pe_audit import inspect

payload = Path(__file__).resolve().parent
host_names = ("MikuMikuStudio.exe", "MMDFacade.dll")
host = {name: inspect(args.release / name) for name in host_names}
facade_exports = {entry["name"] for entry in host["MMDFacade.dll"]["exports"]}
if not {"ExpGetPmdNum", "getMMDPluginVersion", "getHWND", "MMSInitializeBuiltinMme"} <= facade_exports:
    parser.error("--release must contain the combined MMDFacade.dll")
if any(dependency["dll"].casefold() in {"mmdplugin.dll", "mmhack.dll"}
       for binary in host.values() for dependency in binary["imports"]):
    parser.error("--release still imports a standalone MMDPlugin.dll or MMHack.dll")

files = {}
launcher_names = ("MMD-AINakawari.dll", "AINakawari-LICENSE.txt")
if args.base_package:
    with zipfile.ZipFile(args.base_package) as archive:
        manifest = json.loads(archive.read("SHA256.json"))
        for name in launcher_names:
            data = archive.read(name)
            if hashlib.sha256(data).hexdigest() != manifest.get(name):
                raise RuntimeError(f"Base package checksum mismatch: {name}")
            files[name] = data
elif args.launcher is None:
    parser.error("Provide --base-package or --launcher")
else:
    for name in launcher_names:
        files[name] = (args.launcher / name).read_bytes()
for name in ("README.md", "install.py", "mms_memory.py", "mms_compat.py", "prepare_launcher.py"):
    files[name] = (payload / name).read_bytes()
for name in host_names:
    files["host/" + name] = (args.release / name).read_bytes()
for name in ("include/mikumikustudio/legacy_memory_bridge.hpp", "sdk/mms/include/mms/legacy_memory.h",
             "src/plugins/legacy_memory_bridge.cpp", "src/plugins/legacy_scene_memory.cpp", "src/plugins/legacy_scene_memory.hpp",
             "tests/legacy_memory_layout_tests.cpp", "tests/legacy_scene_memory_tests.cpp",
             "tests/plugins/run_legacy_memory_snapshot.py", "tests/plugins/run_ainakawari_launcher.py",
             "tests/plugins/test_ainakawari_patch_install.py", "tests/plugins/test_ainakawari_worker_import.py"):
    files["source/" + name] = (root / name).read_bytes()
files["mms-build.patch"] = subprocess.check_output(["git", "diff", "--", "CMakeLists.txt", "cmake/plugin_abi.cmake",
                                                  "src/legacy_adapter/CMakeLists.txt", "src/window/wndproc.cpp"], cwd=root)
files["SHA256.json"] = (json.dumps({name: hashlib.sha256(data).hexdigest() for name, data in sorted(files.items())},
                                  indent=2) + "\n").encode()
args.output.parent.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(args.output, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
    for name, data in files.items():
        archive.writestr(name, data)
digest = hashlib.sha256(args.output.read_bytes()).hexdigest()
args.output.with_suffix(args.output.suffix + ".sha256").write_text(f"{digest}  {args.output.name}\n", encoding="ascii")
print(json.dumps({"file": str(args.output.resolve()), "bytes": args.output.stat().st_size, "sha256": digest}))
