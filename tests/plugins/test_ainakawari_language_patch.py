"""File-only acceptance tests for the distributed AINakawari language patch."""
import ast
import codecs
from contextlib import contextmanager
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools/ainakawari_patch/install.py"
spec = importlib.util.spec_from_file_location("language_patch", SCRIPT)
patch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(patch)

INSTALL = '''import hashlib

def check_version(mmd):
    from mmd_mcp.bone_state import VERIFIED_SHA256
    if sha256(os.path.join(mmd, EXE)) != VERIFIED_SHA256:
        raise Stop("日本語版のみ。"
                   "版本不符。")

def check_mmm_version(mmm):
    if sha256(os.path.join(mmm, MMM_EXE)) != MMM_SHA256:
        raise Stop("Other executable")

def check_dependencies(path, reference):
    return hashlib.sha256(path.read_bytes()).digest() == reference
'''
MEMORY = '''VERIFIED_SHA256 = "07516fd3bf1e6b1339836b6773a156f61bdd6f848eeb621fdda012375df313a1"

class BoneMemory:
    def __init__(self, target):
        process = psutil.Process(target.pid)
        if process.create_time() != target.process_started:
            raise RuntimeError("stale process")
        executable = Path(process.exe())
        if executable_digest(executable) != VERIFIED_SHA256:
            raise ValueError("Unsupported Japanese executable")
        self.handle = win32api.OpenProcess(0x0410, False, target.pid)
        try:
            modules = win32process.EnumProcessModules(self.handle)
            if not modules or Path(win32process.GetModuleFileNameEx(self.handle, modules[0])).resolve() != executable.resolve():
                raise RuntimeError("unexpected image")
            if psutil.Process(target.pid).create_time() != target.process_started:
                raise RuntimeError("stale process")
            self.base = modules[0]
        except Exception:
            self.close()
            raise
'''


class LanguagePatchTests(unittest.TestCase):
    def setUp(self):
        # The interpreter, all package sources, and DLLs are inert fixtures.
        self.tmp = tempfile.TemporaryDirectory(dir=ROOT / "build", prefix="ain-language-")
        self.addCleanup(self.tmp.cleanup)
        self.outer = Path(self.tmp.name)
        self.package = self.outer / "MMD-AINakawari"
        self.first = self.package / patch.INSTALLER
        self.second = self.package / patch.READER
        self.dll = self.outer / "plugin/MMD-AINakawari/MMD-AINakawari.dll"
        self.init = self.package / "app/mmd_ainakawari/__init__.py"
        for file in (self.first, self.second, self.dll, self.init):
            file.parent.mkdir(parents=True, exist_ok=True)
        self.dll.write_bytes(b"MZ\0\xfe\x02original fixture DLL")
        self.init.write_bytes(b'__version__ = "0.6.0"\n')
        self.first.write_bytes(codecs.BOM_UTF8 + INSTALL.replace("\n", "\r\n").encode())
        self.second.write_bytes(MEMORY.encode())
        self.original = self.sources()
        self.backup = self.package / patch.BACKUP

    def sources(self):
        return self.first.read_bytes(), self.second.read_bytes()

    def command(self, *args):
        result = subprocess.run([sys.executable, "-I", "-S", "-B", SCRIPT, self.outer, *args], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout.strip()

    def test_exact_two_statement_diff_outer_inner_restore_and_reapply(self):
        others = {p: p.read_bytes() for p in (self.dll, self.init)}
        self.assertEqual(self.command("--check"), "ready")
        self.assertFalse(self.backup.exists())
        self.assertEqual(self.command(), "installed")
        data = self.sources()
        # Compare raw byte spans, including BOM and the distinct newline styles.
        install_guard = INSTALL[INSTALL.index("    if sha256"):INSTALL.index("\n\ndef check_mmm") + 1]
        reader_guard = MEMORY[MEMORY.index("        if executable_digest"):MEMORY.index("        self.handle")]
        self.assertEqual(data, (
            self.original[0].replace(install_guard.replace("\n", "\r\n").encode(), b""),
            self.original[1].replace(reader_guard.encode(), b"")))
        self.assertEqual(self.command("--check"), "installed")
        with mock.patch.object(patch, "replace", side_effect=AssertionError("unexpected write")):
            self.assertEqual(patch.install(self.package), "installed")
        self.assertEqual(self.command("--restore"), "original")
        self.assertEqual(self.sources(), self.original)
        self.assertTrue((self.backup / "files.json").is_file())
        self.assertEqual(self.command("--restore"), "original")
        self.assertEqual(patch.install(self.package), "installed")
        self.assertEqual(self.sources(), data)
        for path, original in others.items():
            self.assertEqual(path.read_bytes(), original)

    def test_docstring_translated_errors_remain_utf8_and_bom_exact(self):
        self.first.write_bytes(INSTALL.replace("    from mmd_mcp", '    """校验版本。"""\n    from mmd_mcp').encode())
        before = self.first.read_bytes()
        patch.install(self.package)
        self.assertIn('"""校验版本。"""'.encode(), self.first.read_bytes())
        self.assertEqual(ast.get_docstring(ast.parse(self.first.read_bytes()).body[1]), "校验版本。")
        patch.install(self.package, restore=True)
        self.assertEqual(self.first.read_bytes(), before)

    def test_changed_source_backup_and_foreign_manifest_refused(self):
        patch.install(self.package)
        first, second = self.sources()
        self.second.write_bytes(second + b"# my edit\n")
        with self.assertRaises(ValueError):
            patch.install(self.package, restore=True)
        self.assertEqual(self.first.read_bytes(), first)
        self.second.write_bytes(second)
        backup = self.backup / patch.COPIES[patch.READER]
        backup.write_bytes(self.original[1] + b"# damaged\n")
        with self.assertRaises(ValueError):
            patch.install(self.package, check=True)
        backup.write_bytes(self.original[1])
        manifest = self.backup / "files.json"
        record = json.loads(manifest.read_bytes())
        record["files"]["../outside.py"] = record["files"].pop(patch.READER)
        manifest.write_text(json.dumps(record), encoding="ascii")
        with self.assertRaises(ValueError):
            patch.install(self.package, restore=True)
        self.assertEqual(self.sources(), (first, second))

    def test_unknown_structure_or_missing_second_source_never_mutates_first(self):
        for variant in (MEMORY.replace(" != VERIFIED_SHA256", " == VERIFIED_SHA256"),
                        MEMORY.replace('            raise ValueError', '            audit()\n            raise ValueError'),
                        MEMORY.replace("self.base = modules[0]", "self.base = 0"),
                        MEMORY + "\nclass BoneMemory: pass\n"):
            with self.subTest(variant=variant[-40:]):
                self.second.write_bytes(variant.encode())
                with self.assertRaises(ValueError):
                    patch.install(self.outer)
                self.assertFalse(self.backup.exists())
                self.assertEqual(self.first.read_bytes(), self.original[0])
        self.second.unlink()
        with self.assertRaises(FileNotFoundError):
            patch.install(self.package)
        self.assertFalse(self.backup.exists())

    def test_old_adapter_and_active_manifest_rejected(self):
        for file in (self.init.with_name("mms_compat.py"), self.init.with_name("mms_memory.py"),
                     self.package / ".mms-compat-backup/files.json"):
            file.parent.mkdir(exist_ok=True)
            file.touch()
            with self.assertRaisesRegex(ValueError, "earlier MMS"):
                patch.install(self.package)
            file.unlink()
        self.init.write_bytes(b"from .mms_compat import install as _install_mms_compat\n")
        with self.assertRaisesRegex(ValueError, "Active MMS"):
            patch.install(self.package)
        self.assertEqual(self.sources(), self.original)

    @contextmanager
    def deny_second_replace(self):
        if os.name == "nt":
            # A real Windows handle without FILE_SHARE_DELETE blocks os.replace.
            with self.second.open("rb"):
                yield
        else:
            real = patch.replace

            def replace(path, data):
                if path == self.second:
                    raise PermissionError("locked")
                real(path, data)

            with mock.patch.object(patch, "replace", side_effect=replace):
                yield

    def test_locked_second_file_rolls_back_both_install_and_restore(self):
        with self.deny_second_replace(), self.assertRaises(PermissionError):
            patch.install(self.outer)
        self.assertEqual(self.sources(), self.original)
        self.assertTrue((self.backup / "files.json").is_file())
        patch.install(self.outer)
        installed = self.sources()
        with self.deny_second_replace(), self.assertRaises(PermissionError):
            patch.install(self.outer, restore=True)
        self.assertEqual(self.sources(), installed)
        patch.install(self.outer, restore=True)
        self.assertEqual(self.sources(), self.original)

    def test_recover_interruption_and_serialize_mutations(self):
        patch.install(self.outer)
        (self.backup / "pending").write_bytes(b"original")
        self.second.write_bytes(self.original[1])
        self.assertEqual(patch.install(self.outer, check=True), "recovery pending")
        patch.install(self.outer, restore=True)
        self.assertEqual(self.sources(), self.original)
        self.assertFalse((self.backup / "pending").exists())
        with patch.exclusive(self.backup / "lock"), self.assertRaises(OSError):
            patch.install(self.outer)
        self.assertEqual(self.sources(), self.original)

    def test_interrupt_after_replace_restores_actual_bytes(self):
        real = patch.replace
        def interrupt(path, data):
            real(path, data)
            if path == self.first and data != self.original[0]:
                raise KeyboardInterrupt
        with mock.patch.object(patch, "replace", side_effect=interrupt), self.assertRaises(KeyboardInterrupt):
            patch.install(self.outer)
        self.assertEqual(self.sources(), self.original)
        self.assertFalse((self.backup / "pending").exists())

    def test_redirected_directory_does_not_escape_package(self):
        real = self.outer / "external"
        self.second.parent.rename(real)
        alias = self.second.parent
        if os.name == "nt":
            # Use ordinary Windows junctions; the isolated test owns both
            # fixed relative names. No selected package path enters the shell.
            subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J",
                            str(alias.relative_to(self.outer)), "external"],
                           cwd=self.outer, capture_output=True, check=True)
        else:
            alias.symlink_to(real, target_is_directory=True)
        try:
            with self.assertRaisesRegex(ValueError, "redirected"):
                patch.install(self.outer)
            self.assertEqual((real / self.second.name).read_bytes(), self.original[1])
            self.assertFalse(self.backup.exists())
        finally:
            if os.name == "nt":
                alias.rmdir()
            else:
                alias.unlink()


if __name__ == "__main__":
    unittest.main()
