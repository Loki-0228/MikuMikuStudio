#!/usr/bin/env python3
"""Contract tests for tools/package-mms-sdk.py and docs/SDK_SKILL.md."""
from __future__ import annotations

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile


ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/package-mms-sdk.py"


class PackageMmsSdkTest(unittest.TestCase):
    def test_real_repo_sdk_archive_and_skill_links(self) -> None:
        with tempfile.TemporaryDirectory(prefix="mms-sdk-test-") as temporary:
            archive = Path(temporary) / "MikuMikuStudio-v2026.12.29.1-sdk.zip"
            result = subprocess.run(
                [sys.executable, str(TOOL), "--archive", str(archive),
                 "--root-prefix", "MikuMikuStudio-v2026.12.29.1-sdk"],
                capture_output=True, text=True, cwd=ROOT,
                env={**os.environ, "PYTHONIOENCODING": "utf-8"}, encoding="utf-8",
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            payload = json.loads(result.stdout)
            self.assertEqual(Path(payload["archive"]).resolve(), archive.resolve())
            self.assertGreater(payload["fileCount"], 100)

            with zipfile.ZipFile(archive, "r") as zf:
                names = set(zf.namelist())
                prefix = "MikuMikuStudio-v2026.12.29.1-sdk/"
                for expected in (
                    "SKILL.md",
                    "README.md",
                    "LICENSE",
                    "legacy-facade.md",
                    "include/mms/plugin.h",
                    "include/mms/cache.h",
                    "include/mms/cpp/ui.hpp",
                    "cmake/embed_manifest.cmake",
                    "examples/hello_menu/CMakeLists.txt",
                    "examples/hello_menu/plugin.cpp",
                    "examples/auto_refresh/plugin.cpp",
                ):
                    self.assertIn(prefix + expected, names, f"missing {expected}")
                # No .sha256 files or build artifacts may be shipped inside the SDK ZIP.
                for name in names:
                    self.assertFalse(name.endswith(".sha256"), f"unexpected hash file: {name}")
                    self.assertFalse(name.endswith(".pdb"), f"unexpected pdb: {name}")
                    self.assertFalse(name.endswith(".dll"), f"unexpected binary: {name}")
                # SKILL.md inside the package must match docs/SDK_SKILL.md verbatim.
                self.assertEqual(
                    zf.read(prefix + "SKILL.md"),
                    (ROOT / "docs/SDK_SKILL.md").read_bytes(),
                )
                # Refusing overwrite without --refresh.
                again = subprocess.run(
                    [sys.executable, str(TOOL), "--archive", str(archive)],
                    capture_output=True, text=True, cwd=ROOT,
                    env={**os.environ, "PYTHONIOENCODING": "utf-8"}, encoding="utf-8",
                )
                self.assertNotEqual(again.returncode, 0)

    def test_rejects_broken_relative_link_in_skill(self) -> None:
        with tempfile.TemporaryDirectory(prefix="mms-sdk-broken-") as temporary:
            fake_repo = Path(temporary) / "repo"
            (fake_repo / "tools").mkdir(parents=True)
            shutil.copyfile(TOOL, fake_repo / "tools/package-mms-sdk.py")
            (fake_repo / "LICENSE").write_text("MIT\n", encoding="utf-8")
            (fake_repo / "docs").mkdir()
            (fake_repo / "docs/SDK_SKILL.md").write_text(
                "---\nname: mms-plugin-sdk\ndescription: test\n---\n"
                "See [missing](include/mms/does_not_exist.h).\n",
                encoding="utf-8",
            )
            for rel in (
                "sdk/mms/README.md",
                "sdk/mms/include/mms/plugin.h",
                "sdk/mms/cmake/embed_manifest.cmake",
                "sdk/mms/examples/hello_menu/CMakeLists.txt",
            ):
                p = fake_repo / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text("stub\n", encoding="utf-8")

            archive = Path(temporary) / "out.zip"
            result = subprocess.run(
                [sys.executable, str(fake_repo / "tools/package-mms-sdk.py"),
                 "--archive", str(archive)],
                capture_output=True, text=True, cwd=fake_repo,
                env={**os.environ, "PYTHONIOENCODING": "utf-8"}, encoding="utf-8",
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("does_not_exist.h", result.stderr)
            self.assertFalse(archive.exists())


if __name__ == "__main__":
    unittest.main()
