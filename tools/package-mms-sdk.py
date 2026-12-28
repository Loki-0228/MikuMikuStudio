#!/usr/bin/env python3
"""Build the standalone MikuMikuStudio plugin SDK package from sdk/mms, LICENSE, and docs/SDK_SKILL.md."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import stat
import sys
import tempfile
import zipfile


SDK_DIR = "sdk/mms"
SKILL_SOURCE = "docs/SDK_SKILL.md"
LICENSE_SOURCE = "LICENSE"
REQUIRED_MEMBERS = (
    "SKILL.md",
    "README.md",
    "LICENSE",
    "include/mms/plugin.h",
    "cmake/embed_manifest.cmake",
    "examples/hello_menu/CMakeLists.txt",
)
EXCLUDED_DIRS = frozenset({"build", ".vs", "__pycache__", ".git", ".cache"})
EXCLUDED_SUFFIXES = frozenset({
    ".sha256", ".obj", ".pdb", ".ilk", ".exp", ".lib", ".dll", ".exe", ".pyc", ".pyo",
})
LINK_PATTERN = re.compile(r"\[[^\]]*\]\(([^)]+)\)")


def is_link(path: Path) -> bool:
    try:
        mode = path.lstat()
    except FileNotFoundError:
        return False
    return stat.S_ISLNK(mode.st_mode) or bool(
        getattr(mode, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
    )


def require_regular_file(path: Path, root: Path) -> None:
    if not path.is_file() or is_link(path):
        raise ValueError(f"缺少普通文件：{path}")
    for directory in path.parents:
        if directory == root:
            break
        if is_link(directory):
            raise ValueError(f"打包输入目录不能是链接：{directory}")


def collect_sdk_files(repo: Path) -> dict[str, bytes]:
    sdk_root = repo / SDK_DIR
    if not sdk_root.is_dir() or is_link(sdk_root):
        raise ValueError(f"缺少 SDK 目录：{sdk_root}")

    files: dict[str, bytes] = {}
    for path in sorted(sdk_root.rglob("*")):
        rel = path.relative_to(sdk_root)
        if any(part in EXCLUDED_DIRS for part in rel.parts):
            continue
        if is_link(path):
            raise ValueError(f"SDK 目录包含不允许的符号链接：{path}")
        if path.is_dir():
            continue
        if path.suffix.lower() in EXCLUDED_SUFFIXES:
            continue
        files[rel.as_posix()] = path.read_bytes()

    skill_path = repo / SKILL_SOURCE
    require_regular_file(skill_path, repo)
    files["SKILL.md"] = skill_path.read_bytes()

    license_path = repo / LICENSE_SOURCE
    require_regular_file(license_path, repo)
    files["LICENSE"] = license_path.read_bytes()

    for required in REQUIRED_MEMBERS:
        if required not in files:
            raise ValueError(f"SDK 打包缺少必需文件：{required}")

    validate_skill_links(files)
    return files


def validate_skill_links(files: dict[str, bytes]) -> None:
    skill_text = files["SKILL.md"].decode("utf-8")
    all_dirs: set[str] = set()
    for member in files:
        parts = member.split("/")
        for depth in range(1, len(parts)):
            all_dirs.add("/".join(parts[:depth]))

    broken: list[str] = []
    for match in LINK_PATTERN.finditer(skill_text):
        raw_target = match.group(1).strip()
        if not raw_target or raw_target.startswith("#"):
            continue
        if re.match(r"^[a-zA-Z][a-zA-Z0-9+.-]*:", raw_target):
            continue
        target_path = raw_target.split("#", 1)[0].strip()
        if not target_path:
            continue
        normalized = target_path.rstrip("/")
        if normalized.startswith("../") or normalized == "..":
            broken.append(raw_target)
            continue
        if normalized not in files and normalized not in all_dirs:
            broken.append(raw_target)

    if broken:
        joined = ", ".join(sorted(set(broken)))
        raise ValueError(f"SDK SKILL.md 存在无法在发布包内解析的相对链接：{joined}")


def write_zip(archive: Path, files: dict[str, bytes], root_prefix: str) -> None:
    archive.parent.mkdir(parents=True, exist_ok=True)
    prefix = root_prefix.strip("/")
    with tempfile.TemporaryDirectory(dir=archive.parent, prefix=".mms-sdk-") as temporary:
        zipped = Path(temporary) / "archive.zip"
        with zipfile.ZipFile(zipped, "w", compression=zipfile.ZIP_DEFLATED) as package:
            for name, data in sorted(files.items()):
                arcname = f"{prefix}/{name}" if prefix else name
                info = zipfile.ZipInfo(arcname, date_time=(1980, 1, 1, 0, 0, 0))
                info.external_attr = 0o100644 << 16
                package.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
        os.replace(zipped, archive)


def stage_directory(destination: Path, files: dict[str, bytes]) -> None:
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent, prefix=".mms-sdk-stage-") as temporary:
        staged = Path(temporary)
        for existing in sorted(destination.rglob("*"), reverse=True):
            rel = existing.relative_to(destination).as_posix()
            if existing.is_file() and rel not in files:
                existing.unlink()
            elif existing.is_dir() and not any(existing.iterdir()):
                existing.rmdir()
        for name, data in sorted(files.items()):
            target = destination / name
            if not target.resolve().is_relative_to(destination):
                raise ValueError(f"输出路径越界：{target}")
            if target.is_file() and target.read_bytes() == data:
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            replacement = staged / "member"
            replacement.write_bytes(data)
            os.replace(replacement, target)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=Path("build/packages/mms-sdk"),
                        help="Staging directory under build/packages (also writes <output>.zip).")
    parser.add_argument("--archive", type=Path,
                        help="Write only a standalone SDK ZIP to this exact path.")
    parser.add_argument("--root-prefix", type=str,
                        help="Top-level directory name inside the ZIP (defaults to archive stem).")
    parser.add_argument("--refresh", action="store_true",
                        help="Overwrite an existing output directory or archive.")
    args = parser.parse_args()

    repo = Path(__file__).resolve().parents[1]
    try:
        files = collect_sdk_files(repo)
        if args.archive is not None:
            archive = args.archive if args.archive.is_absolute() else (repo / args.archive)
            archive = archive.resolve()
            if archive.exists() and not args.refresh:
                raise ValueError(f"SDK 压缩包已存在，拒绝覆盖（如需覆盖请加 --refresh）：{archive}")
            prefix = args.root_prefix if args.root_prefix is not None else archive.stem
            write_zip(archive, files, prefix)
            print(json.dumps({
                "archive": str(archive),
                "rootPrefix": prefix,
                "fileCount": len(files),
                "bytes": archive.stat().st_size,
            }, ensure_ascii=False, indent=2))
            return 0

        destination = (repo / args.output).resolve()
        packages = (repo / "build/packages").resolve()
        if not destination.is_relative_to(packages) or destination == packages:
            raise ValueError("output 必须位于当前仓库的 build/packages 子目录下")
        archive = destination.parent / (destination.name + ".zip")
        if (destination.exists() or archive.exists()) and not args.refresh:
            raise ValueError(f"输出已存在，如需更新请加 --refresh：{destination}")
        prefix = args.root_prefix if args.root_prefix is not None else destination.name
        stage_directory(destination, files)
        write_zip(archive, files, prefix)
        print(json.dumps({
            "directory": str(destination),
            "archive": str(archive),
            "rootPrefix": prefix,
            "fileCount": len(files),
            "bytes": archive.stat().st_size,
        }, ensure_ascii=False, indent=2))
        return 0
    except (ValueError, OSError) as error:
        print(error, file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
