#!/usr/bin/env python3
"""Dedicated ABI staging contract. All EXE/DLL inputs are inert PE-header fixtures."""
from __future__ import annotations

import hashlib
import importlib.util
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile


ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools/package-abi-release.py"
PE_AUDIT = "tests/plugins/pe_audit.py"
PRODUCT = (
    "MikuMikuStudio.exe", "MMDFacade.dll",
    "plugins/MmsAlembicIO.dll",
)
FIXTURE_PAYLOAD = {
    "LICENSE", "licenses/Alembic-LICENSE.txt", "licenses/FXAA-LICENSE.txt",
    "licenses/Imath-LICENSE.md", "licenses/MinHook-LICENSE.txt", "licenses/README.md",
    "licenses/SMAA-LICENSE.txt", "licenses/ufbx-LICENSE.txt",
}
CAMERA_DIR = "PLUGINS/first-person-camera"
EXTRA = {
    "plugins/config.json": "PLUGINS/config.json",
    "licenses/native_ui-LICENSE.txt": "third_party/native_ui/LICENSE",
    "licenses/Bullet3-LICENSE.txt": "third_party/bullet3/LICENSE.txt",
}
PACKAGE = set(PRODUCT) | FIXTURE_PAYLOAD | set(EXTRA)


def fake_pe(name: str, machine: int = 0x8664, is_dll: bool | None = None,
            combined: bool = True, delayed_import: str | None = None,
            forward_provider: bool = False) -> bytes:
    header = bytearray(1024)
    optional = 64 + 24
    directories = optional + 112
    header[:2] = b"MZ"
    struct.pack_into("<I", header, 60, 64)
    if is_dll is None:
        is_dll = name.endswith(".dll")
    struct.pack_into("<4sHHIIIHHH", header, 64, b"PE\0\0", machine, 0, 0, 0, 0,
                     240, 0x2002 if is_dll else 0x0002, 0x020B)
    struct.pack_into("<I", header, optional + 60, len(header))
    struct.pack_into("<I", header, optional + 108, 16)
    exports = []
    if name == "MMDFacade.dll":
        exports = ["ExpGetPmdNum"]
        if combined:
            exports += ["getHWND", "getMMDPluginVersion", "MMSRegisterLegacyEffectOwner",
                        "MMSInitializeBuiltinMme"]
    elif Path(name).name == "MmsAlembicIO.dll":
        exports = ["MmsGetAlembicIoTable"]
    if exports:
        struct.pack_into("<II", header, directories, 0x200, 0x140)
        struct.pack_into("<IIIIII", header, 0x210, 1, len(exports), len(exports), 0x230, 0x250, 0x270)
        end = 0x280
        for index, symbol in enumerate(sorted(exports)):
            address = 0x3f0
            if forward_provider and symbol == "getMMDPluginVersion":
                address = 0x310
                forwarder = b"MMDPlugin.getMMDPluginVersion\0"
                header[address:address + len(forwarder)] = forwarder
            struct.pack_into("<I", header, 0x230 + index * 4, address)
            struct.pack_into("<I", header, 0x250 + index * 4, end)
            struct.pack_into("<H", header, 0x270 + index * 2, index)
            encoded = symbol.encode() + b"\0"
            header[end:end + len(encoded)] = encoded
            end += len(encoded)
    if delayed_import:
        struct.pack_into("<II", header, directories + 13 * 8, 0x340, 64)
        struct.pack_into("<IIIIII", header, 0x340, 1, 0x3a0, 0, 0, 0x390, 0)
        encoded = delayed_import.encode() + b"\0"
        header[0x3a0:0x3a0 + len(encoded)] = encoded
    return bytes(header) + f"INERT TEST FIXTURE: {name}".encode()


class PackageAbiTest(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory(prefix="mms-abi-contract-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name) / "源码 space"
        self.build = self.root / "build tree"
        self.release = self.root / "output" / "new staging"
        self.template = self.root / "source template.zip"
        self.tool = self.root / "tools" / TOOL.name
        self.tool.parent.mkdir(parents=True)
        shutil.copyfile(TOOL, self.tool)
        audit = self.root / PE_AUDIT
        audit.parent.mkdir(parents=True)
        shutil.copyfile(ROOT / PE_AUDIT, audit)
        for name in FIXTURE_PAYLOAD:
            target = self.root / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)
        for name in EXTRA.values():
            target = self.root / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)
        for name in PRODUCT:
            target = self.build / "Release" / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(fake_pe(name))
        self.write_cache()
        with zipfile.ZipFile(self.template, "w") as archive:
            archive.writestr("README.md", "source-only ABI packaging fixture")

    def write_cache(self, source: Path | None = None, profile: str = "full",
                    platform: str = "x64") -> None:
        (self.build / "CMakeCache.txt").write_text(
            f"CMAKE_HOME_DIRECTORY:INTERNAL={source or self.root}\n"
            f"MIKUMIKUSTUDIO_PROFILE:STRING={profile}\n"
            f"CMAKE_GENERATOR_PLATFORM:STRING={platform}\n",
            encoding="utf-8",
        )

    def run_packager(self, *args: str, release: Path | None = None,
                     template: Path | None = None) -> subprocess.CompletedProcess[str]:
        command = [sys.executable, str(self.tool), "--build-directory=build tree",
                   f"--release-directory={release or self.release}"]
        if template is not None:
            command += [f"--ui-template-archive={template}"]
        result = subprocess.run(command + list(args), capture_output=True, text=True,
                                cwd=ROOT, env={**os.environ, "PYTHONIOENCODING": "utf-8"},
                                encoding="utf-8")
        self.assertEqual(list(self.release.parent.glob(".mms-abi-stage-*")), [])
        return result

    def test_exact_files_and_hashes_with_build_and_repo_noise(self) -> None:
        for relative in ("build tree/Release/MMEffect.dll", "build tree/Release/MMSNvidiaAAFix.dll",
                         "build tree/Release/d3dx9_43.dll", "build tree/Release/MikuMikuStudio.pdb",
                         "build tree/Release/MMHack.dll", "build tree/Release/MikuMikuDance.exe",
                         "build tree/Release/MmsAlembicIO.dll", "build tree/Release/plugins/local.dll",
                         f"build tree/Release/{CAMERA_DIR}/MMSFirstPersonCamera.dll",
                         f"build tree/Release/{CAMERA_DIR}/plugin.json",
                         "build tree/Release/PLUGINS/LEGACY/MMDPlugin.dll",
                         "build tree/Release/PLUGINS/LEGACY/raw-observer.dll",
                         "PLUGINS/local-dev-plugin.dll", "licenses/local-notes.txt"):
            path = self.root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"must not be copied")
        result = self.run_packager()
        self.assertEqual(result.returncode, 0, result.stderr)
        actual = {path.relative_to(self.release).as_posix() for path in self.release.rglob("*")
                  if path.is_file()}
        self.assertEqual(actual, PACKAGE)
        lines = result.stdout.splitlines()
        for name, line in zip(sorted(PACKAGE), lines, strict=False):
            if name in EXTRA:
                expected = (self.root / EXTRA[name]).read_bytes()
            else:
                expected = ((self.build / "Release" / name) if name in PRODUCT else self.root / name).read_bytes()
            self.assertEqual((self.release / name).read_bytes(), expected)
            self.assertEqual(line, f"{hashlib.sha256(expected).hexdigest()}  {len(expected)}  {name}")
        self.assertEqual(len(lines), len(PACKAGE) + 1)

    def test_missing_required_build_and_repository_files(self) -> None:
        for root, name in [(self.build / "Release", n) for n in PRODUCT] + [
            (self.root, "PLUGINS/config.json"), (self.root, "LICENSE"), (self.root, "licenses/README.md")
        ]:
            with self.subTest(name=name):
                path = root / name
                initial = path.read_bytes()
                path.unlink()
                result = self.run_packager()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(path.name, result.stderr)
                self.assertFalse(self.release.exists())
                path.write_bytes(initial)

    def test_cache_must_describe_this_full_x64_source(self) -> None:
        for fields in ({"source": self.root.parent}, {"profile": "mmd932"}, {"platform": "Win32"}):
            with self.subTest(fields=fields):
                self.write_cache(**fields)
                self.assertNotEqual(self.run_packager().returncode, 0)
                self.assertFalse(self.release.exists())

    def test_requires_x64_executable_and_dll_headers(self) -> None:
        name = "MMDFacade.dll"
        for source in (fake_pe(name, machine=0x14C), fake_pe(name, is_dll=False), b"MZ"):
            with self.subTest(source=source):
                (self.build / "Release" / name).write_bytes(source)
                result = self.run_packager()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(name, result.stderr)
                self.assertFalse(self.release.exists())

    def test_rejects_split_facade_without_replacing_previous_release(self) -> None:
        facade = self.build / "Release/MMDFacade.dll"
        old = self.prepare_previous_release()
        for options in ({"combined": False}, {"forward_provider": True}):
            with self.subTest(options=options):
                facade.write_bytes(fake_pe(facade.name, **options))
                result = self.run_packager("--force")
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("getMMDPluginVersion", result.stderr)
                self.assertEqual(old.read_bytes(), b"previous package placeholder")

    def test_alembic_requires_the_plugin_copy_with_io_table(self) -> None:
        helper = self.build / "Release/plugins/MmsAlembicIO.dll"
        helper.rename(self.build / "Release" / helper.name)
        old = self.prepare_previous_release()
        result = self.run_packager("--force")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(helper.name, result.stderr)
        self.assertEqual(old.read_bytes(), b"previous package placeholder")
        helper.write_bytes(fake_pe("other.dll"))
        result = self.run_packager("--force")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("MmsGetAlembicIoTable", result.stderr)
        self.assertEqual(old.read_bytes(), b"previous package placeholder")

    def test_rejects_standalone_bridge_imports(self) -> None:
        for name, dependency in (("MikuMikuStudio.exe", "MmdPlugin.dll"), ("MMDFacade.dll", "MMHack.dll")):
            with self.subTest(name=name):
                path = self.build / "Release" / name
                path.write_bytes(fake_pe(name, delayed_import=dependency))
                result = self.run_packager()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(name, result.stderr)
                self.assertIn(dependency.casefold(), result.stderr)
                self.assertFalse(self.release.exists())
                path.write_bytes(fake_pe(name))

    def test_default_omits_template_and_migrates_previous_package(self) -> None:
        default = self.root / "build/packages/mms-adaptive-ui-template.zip"
        self.assertEqual(self.load_core().PACKAGE_FILES, PACKAGE)
        result = self.run_packager()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(default.parent.exists())
        self.assertFalse((self.release / default.name).exists())
        result = self.run_packager("--force", template=self.template)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.release / default.name).read_bytes(), self.template.read_bytes())
        default.parent.mkdir(parents=True)
        default.write_bytes(b"leave existing source archive untouched")
        result = self.run_packager("--force")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse((self.release / default.name).exists())
        self.assertEqual(default.read_bytes(), b"leave existing source archive untouched")

    def test_custom_template_must_exist_and_be_a_zip(self) -> None:
        self.template.unlink()
        self.assertNotEqual(self.run_packager(template=self.template).returncode, 0)
        self.assertFalse(self.release.exists())
        self.template.write_text("not a zip", encoding="utf-8")
        self.assertNotEqual(self.run_packager(template=self.template).returncode, 0)
        self.assertFalse(self.release.exists())
        self.assertFalse((self.root / "build/packages").exists())

    def test_explicit_standard_template_generation_and_refresh(self) -> None:
        default = self.root / "build/packages/mms-adaptive-ui-template.zip"
        (self.tool.parent / "package-adaptive-ui-template.py").write_text(
            "from pathlib import Path\n"
            "import sys, zipfile\n"
            "output = Path(__file__).resolve().parents[1] / 'build/packages/mms-adaptive-ui-template'\n"
            "assert ('--refresh' in sys.argv) == output.exists()\n"
            "output.mkdir(parents=True, exist_ok=True)\n"
            "with zipfile.ZipFile(output.with_suffix('.zip'), 'w') as archive:\n"
            "    archive.writestr('README.md', 'default generator fixture')\n",
            encoding="utf-8",
        )
        result = self.run_packager(template=default)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.release / default.name).read_bytes(), default.read_bytes())
        default.write_bytes(b"stale template with old license")
        result = self.run_packager("--force", template=default)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.release / default.name).read_bytes(), default.read_bytes())
        self.assertTrue(zipfile.is_zipfile(default))
        default.unlink()
        result = self.run_packager("--force", template=default)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(zipfile.is_zipfile(default))

    def test_nonempty_does_not_replace_without_force_or_if_preflight_fails(self) -> None:
        self.release.mkdir(parents=True)
        old = self.release / "MikuMikuStudio.exe"
        old.write_bytes(b"previous package placeholder")
        self.assertNotEqual(self.run_packager().returncode, 0)
        (self.build / "Release/MMDFacade.dll").unlink()
        self.assertNotEqual(self.run_packager("--force").returncode, 0)
        self.assertEqual(old.read_bytes(), b"previous package placeholder")

    def test_force_replaces_only_known_staging_contents(self) -> None:
        self.release.mkdir(parents=True)
        old = self.release / "MikuMikuStudio.exe"
        extra = self.release / "my-project.pmm"
        old.write_bytes(b"previous package placeholder")
        extra.write_bytes(b"preserve")
        self.assertNotEqual(self.run_packager("--force").returncode, 0)
        self.assertEqual(extra.read_bytes(), b"preserve")
        self.assertEqual(old.read_bytes(), b"previous package placeholder")
        extra.unlink()
        result = self.run_packager("--force")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(old.read_bytes(), fake_pe(old.name))

    def test_force_refuses_input_directory(self) -> None:
        for release in (self.root, self.build, self.build / "Release"):
            with self.subTest(release=release):
                self.assertNotEqual(self.run_packager("--force", release=release).returncode, 0)
                self.assertTrue((self.build / "Release/MMDFacade.dll").is_file())

    def test_force_migrates_old_layout_without_removing_user_files(self) -> None:
        previous = [self.release / directory / "MMDPlugin.dll"
                    for directory in ("legacy-mmdplugin", "PLUGINS/legacy-mmdplugin")]
        previous.append(self.release / "optional-plugins/first-person-camera/MMSFirstPersonCamera.dll")
        for old in previous:
            old.parent.mkdir(parents=True)
            old.write_bytes(b"previous provider")
        for name in ("plugin.json", "LICENSE", "README.md"):
            (previous[-1].parent / name).write_bytes(b"previous camera metadata")
        manifest = self.release / CAMERA_DIR / "plugin.json"
        manifest.parent.mkdir()
        manifest.write_bytes(b"previous bundled camera manifest")
        (self.release / "PLUGINS/config.json").write_bytes(b"previous configuration")
        old_exe = self.release / "MikuMikuDance.exe"
        old_exe.write_bytes(b"previous executable")
        old_hack = self.release / "MMHack.dll"
        old_hack.write_bytes(b"previous helper")
        for old in previous:
            extra = old.parent / "user-plugin.dll"
            extra.write_bytes(b"preserve user plugin")
            self.assertNotEqual(self.run_packager("--force").returncode, 0)
            self.assertEqual(extra.read_bytes(), b"preserve user plugin")
            self.assertEqual(old.read_bytes(), b"previous provider")
            extra.unlink()
        result = self.run_packager("--force")
        self.assertEqual(result.returncode, 0, result.stderr)
        for old in previous:
            self.assertFalse(old.parent.exists())
        self.assertFalse((self.release / "optional-plugins").exists())
        self.assertFalse(manifest.exists() or old_exe.exists() or old_hack.exists())
        self.assertEqual({path.relative_to(self.release).as_posix() for path in self.release.rglob("*")
                          if path.is_file()}, PACKAGE)
        self.assertEqual((self.release / "MikuMikuStudio.exe").read_bytes(), fake_pe("MikuMikuStudio.exe"))
        self.assertFalse((self.release / "PLUGINS/LEGACY").exists())

    def test_original_mmd_directory_is_preserved(self) -> None:
        original = self.release / "PLUGINS/LEGACY/MMDPlugin.dll"
        original.parent.mkdir(parents=True)
        original.write_bytes(b"original MMD installation file")
        result = self.run_packager("--force")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(original.read_bytes(), b"original MMD installation file")

    def load_core(self):
        spec = importlib.util.spec_from_file_location("abi_release_fixture", TOOL)
        tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(tool)
        return tool

    def prepare_previous_release(self) -> Path:
        self.release.mkdir(parents=True)
        old = self.release / "MikuMikuStudio.exe"
        old.write_bytes(b"previous package placeholder")
        return old

    def test_failed_copy_leaves_previous_release_and_cleans_stage(self) -> None:
        tool = self.load_core()
        old = self.prepare_previous_release()
        real_copy = shutil.copyfile

        def fail_after_first_file(source: Path, destination: Path) -> None:
            if destination.name == "MikuMikuStudio.exe":
                raise OSError("injected copy failure")
            real_copy(source, destination)

        with patch.object(tool.shutil, "copyfile", side_effect=fail_after_first_file):
            with self.assertRaisesRegex(OSError, "injected copy failure"):
                tool.stage_package(self.root, self.build, self.release, self.template, True)
        self.assertEqual(old.read_bytes(), b"previous package placeholder")
        self.assertEqual(list(self.release.parent.glob(".mms-abi-stage-*")), [])


    def test_failed_stage_rename_restores_previous_release(self) -> None:
        tool = self.load_core()
        old = self.prepare_previous_release()
        real_rename = Path.rename

        def fail_stage_rename(source: Path, destination: Path) -> Path:
            if source.name == "stage":
                raise OSError("injected stage rename failure")
            return real_rename(source, destination)

        with patch.object(Path, "rename", fail_stage_rename):
            with self.assertRaisesRegex(OSError, "injected stage rename failure"):
                tool.stage_package(self.root, self.build, self.release, self.template, True)
        self.assertEqual(old.read_bytes(), b"previous package placeholder")
        self.assertEqual(list(self.release.parent.glob(".mms-abi-stage-*")), [])

    def test_failed_rollback_keeps_previous_release_recoverable(self) -> None:
        tool = self.load_core()
        old = self.prepare_previous_release()
        original = old.read_bytes()
        real_rename = Path.rename

        def fail_stage_and_rollback(source: Path, destination: Path) -> Path:
            if source.name in {"stage", "previous"}:
                raise OSError("injected rename failure")
            return real_rename(source, destination)

        with patch.object(Path, "rename", fail_stage_and_rollback):
            with self.assertRaisesRegex(RuntimeError, "previous"):
                tool.stage_package(self.root, self.build, self.release, self.template, True)
        self.assertFalse(self.release.exists())
        backup, = self.release.parent.glob(".mms-abi-stage-*/previous/MikuMikuStudio.exe")
        self.assertEqual(backup.read_bytes(), original)

    def test_linked_provider_is_not_copied(self) -> None:
        runtime = self.build / "Release"
        provider = runtime / "PLUGINS/LEGACY"
        provider.parent.mkdir(exist_ok=True)
        outside = self.root / "other provider"
        outside.mkdir()
        (outside / "MMDPlugin.dll").write_bytes(b"third-party provider")
        try:
            provider.symlink_to(outside, target_is_directory=True)
        except OSError as error:
            self.skipTest(f"directory symlinks unavailable: {error}")
        result = self.run_packager()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse((self.release / "PLUGINS/LEGACY").exists())


if __name__ == "__main__":
    unittest.main()
