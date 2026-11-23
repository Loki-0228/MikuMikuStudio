#!/usr/bin/env python3
"""Build the standalone MMS adaptive UI source package from its declared inputs."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile


# Keys are archive paths. In particular the archive's LICENSE is the template license.
TEMPLATE_DIR = "sdk/adaptive-ui-template"
NATIVE_DIR = "third_party/native_ui"
SOURCES = {name: f"{TEMPLATE_DIR}/{name}" for name in (
    "CMakeLists.txt", "README.md", "examples/app.manifest", "examples/workspace.cpp",
    "tests/layout_checks.cpp", "tests/workspace_checks.inc",
)}
SOURCES.update({f"{NATIVE_DIR}/{name}": f"{NATIVE_DIR}/{name}" for name in (
    "CMakeLists.txt", "LICENSE", "README.md", "native_ui.lock.json",
    "include/native_ui/layout.hpp", "include/native_ui/update.hpp", "include/native_ui/win32_host.hpp",
    "src/layout.cpp", "src/tree_layout.cpp", "src/update.cpp", "src/win32_host.cpp",
    "examples/form.cpp", "examples/native_form/CMakeLists.txt", "examples/viewport_host/CMakeLists.txt",
)})
SOURCES["LICENSE"] = f"{NATIVE_DIR}/LICENSE"


def payload(repo: Path) -> dict[str, bytes]:
    files = {name: (repo / source).read_bytes() for name, source in SOURCES.items()}
    packager = "tools/package-adaptive-ui-template.py"
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()
    status = subprocess.check_output(
        ["git", "status", "--porcelain", "--untracked-files=all", "--", packager, *sorted(set(SOURCES.values()))],
        cwd=repo,
    )
    manifest = {
        "schemaVersion": 1, "name": "mms-adaptive-ui-template", "version": "0.2.0",
        "sourceCommit": None if status else head, "baseCommit": head,
        "packagerSha256": hashlib.sha256((repo / packager).read_bytes()).hexdigest(),
        "license": "LICENSE", "binariesIncluded": False,
        "files": {name: hashlib.sha256(data).hexdigest() for name, data in sorted(files.items())},
    }
    files["MANIFEST.json"] = (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode()
    return files


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=Path("build/packages/mms-adaptive-ui-template"))
    parser.add_argument("--refresh", action="store_true", help="update a previous template package")
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    destination = (repo / args.output).resolve()
    packages = (repo / "build/packages").resolve()
    if not destination.is_relative_to(packages) or destination == packages:
        parser.error("output must be a child of this checkout's build/packages")
    archive = destination.parent / (destination.name + ".zip")
    if (destination.exists() or archive.exists()) and not args.refresh:
        parser.error("output already exists; use --refresh or a different --output")
    files = payload(repo)
    if destination.exists() and any(destination.iterdir()):
        manifest_path = destination / "MANIFEST.json"
        if not manifest_path.is_file():
            parser.error("existing directory has no template manifest")
        previous = json.loads(manifest_path.read_bytes())
        existing = {path.relative_to(destination).as_posix() for path in destination.rglob("*") if path.is_file()}
        if (previous.get("name") != "mms-adaptive-ui-template" or not existing <= files.keys()
                or not set(previous.get("files", {})) <= files.keys()):
            parser.error("existing directory contains files outside the template inventory")
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent, prefix=".mms-ui-") as temporary:
        staged = Path(temporary)
        zipped = staged / "archive.zip"
        with zipfile.ZipFile(zipped, "w", compression=zipfile.ZIP_DEFLATED) as package:
            for name, data in sorted(files.items()):
                info = zipfile.ZipInfo(f"{destination.name}/{name}", date_time=(1980, 1, 1, 0, 0, 0))
                info.external_attr = 0o100644 << 16
                package.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
        for name, data in files.items():
            target = destination / name
            if not target.resolve().is_relative_to(destination):
                parser.error(f"output escapes its template directory: {target}")
            if target.is_file() and target.read_bytes() == data:
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            replacement = staged / "member"
            replacement.write_bytes(data)
            os.replace(replacement, target)
        os.replace(zipped, archive)
    print(json.dumps({"directory": str(destination), "archive": str(archive), "fileCount": len(files),
                      "sha256": hashlib.sha256(archive.read_bytes()).hexdigest()}, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
