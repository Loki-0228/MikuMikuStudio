import importlib.util
from pathlib import Path
import tempfile
import unittest
import shutil
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
PAYLOAD = ROOT / "tools/ainakawari_patch"
spec = importlib.util.spec_from_file_location("patch_install", PAYLOAD / "install.py")
patch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(patch)


class InstallationTest(unittest.TestCase):
    def test_manifestless_install_does_not_publish_backup_dll(self):
        with tempfile.TemporaryDirectory() as folder:
            payload = Path(folder)
            for name in ("mms_compat.py", "mms_memory.py"):
                shutil.copy2(PAYLOAD / name, payload / name)
            name = "MMD-AINakawari.dll"
            (payload / name).write_bytes(b"patched")
            (self.package / name).write_bytes(b"original")
            (self.package / "python").mkdir()
            (self.package / "python/pythonw.exe").touch()
            patch.install(self.package, payload)
            self.assertFalse((self.package / "plugin.json").exists())
            self.assertEqual(list(self.package.rglob("*.dll")), [self.package / name])
            patch.install(self.package, payload, restore=True)
            self.assertEqual((self.package / name).read_bytes(), b"original")

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=ROOT / "build", prefix="ainakawari-install-test-")
        if not Path(self.temp.name).resolve().is_relative_to((ROOT / "build").resolve()):
            raise RuntimeError("Test directory is outside the workspace")
        self.addCleanup(self.temp.cleanup)
        self.package = Path(self.temp.name)
        app = self.package / "app/mmd_ainakawari"
        app.mkdir(parents=True)
        (app / "mmd_link.py").write_bytes(b"# original\r\n")
        (app / "__init__.py").write_bytes(b'__version__ = "0.6.0"\r\n')
        (app / "mmd_memory.py").write_bytes(
            b'struct.unpack_from("<i", data, off + 56)\r\n'
            b'struct.unpack_from("<7f", b, 28))\r\n'
            b'for f, _pre, _nxt, ip, v in _chain(bone_entry, i):\r\n'
            b'    interp = interp_bytes(ip[0:4], ip[4:8], ip[8:12], ip[12:16])\r\n')
        self.original = {str(path.relative_to(self.package)): path.read_bytes() for path in app.iterdir()}

    def test_install_repeat_restore_exact(self):
        patch.install(self.package, PAYLOAD)
        patch.install(self.package, PAYLOAD)
        patch.install(self.package, PAYLOAD, restore=True)
        for name, data in self.original.items():
            self.assertEqual((self.package / name).read_bytes(), data)
        self.assertFalse((self.package / "app/mmd_ainakawari/mms_memory.py").exists())

    def test_failed_restore_preserves_installed_patch_and_can_be_retried(self):
        patch.install(self.package, PAYLOAD)
        app = self.package / "app/mmd_ainakawari"
        installed = {p: p.read_bytes() for p in app.iterdir()}
        real_replace = patch.replace

        def refuse_original_reader(path, data):
            if path == app / "mmd_memory.py" and data != installed[path]:
                raise PermissionError("fixture reader file lock")
            real_replace(path, data)

        with mock.patch.object(patch, "replace", side_effect=refuse_original_reader):
            with self.assertRaises(PermissionError):
                patch.install(self.package, PAYLOAD, restore=True)
        self.assertEqual({p: p.read_bytes() for p in app.iterdir()}, installed)
        patch.install(self.package, PAYLOAD, restore=True)
        self.assertEqual({str(p.relative_to(self.package)): p.read_bytes() for p in app.iterdir()},
                         self.original)

    def test_changed_user_file_prevents_all_restores(self):
        patch.install(self.package, PAYLOAD)
        target = self.package / "app/mmd_ainakawari/mmd_memory.py"
        target.write_bytes(b"user edit")
        init = self.package / "app/mmd_ainakawari/__init__.py"
        before = init.read_bytes()
        with self.assertRaises(RuntimeError):
            patch.install(self.package, PAYLOAD, restore=True)
        self.assertEqual(init.read_bytes(), before)
        self.assertEqual(target.read_bytes(), b"user edit")

    def test_upgrade_preserves_first_backup_and_restore(self):
        payload = self.package / "payload"
        shutil.copytree(PAYLOAD, payload)
        patch.install(self.package, payload)
        helper = payload / "mms_compat.py"
        helper.write_bytes(helper.read_bytes() + b"\n# upgrade fixture\n")
        patch.install(self.package, payload)
        self.assertEqual((self.package / "app/mmd_ainakawari/mms_compat.py").read_bytes(), helper.read_bytes())
        patch.install(self.package, payload)
        patch.install(self.package, payload, restore=True)
        for name, data in self.original.items():
            self.assertEqual((self.package / name).read_bytes(), data)

    def test_v1_upgrade_from_crlf_does_not_rewrite_motion_reader(self):
        # v1 used read_text(), so its installed motion reader is LF even when
        # the first-install backup is CRLF. Reconstruct that published state.
        import hashlib
        import json
        payload = self.package / "payload"
        shutil.copytree(PAYLOAD, payload)
        patch.install(self.package, payload)
        name = "app/mmd_ainakawari/mmd_memory.py"
        target = self.package / name
        before = target.read_bytes().replace(b"\r\n", b"\n").replace(b"\r", b"\n")
        target.write_bytes(before)
        manifest = self.package / ".mms-compat-backup/files.json"
        record = json.loads(manifest.read_text(encoding="utf-8"))
        record[name]["installed"] = hashlib.sha256(before).hexdigest()
        manifest.write_text(json.dumps(record), encoding="utf-8")
        helper = payload / "mms_compat.py"
        helper.write_bytes(helper.read_bytes() + b"\n# upgrade fixture\n")
        with mock.patch.object(patch, "replace", wraps=patch.replace) as writes:
            patch.install(self.package, payload)
        self.assertNotIn(target, [call.args[0] for call in writes.call_args_list])
        self.assertEqual(target.read_bytes(), before)
        patch.install(self.package, payload, restore=True)
        self.assertEqual(target.read_bytes(), self.original[str(Path(name))])

    def test_failed_upgrade_rolls_back_and_keeps_manifest(self):
        payload = self.package / "payload"
        shutil.copytree(PAYLOAD, payload)
        patch.install(self.package, payload)
        target = self.package / "app/mmd_ainakawari/mms_compat.py"
        previous = target.read_bytes()
        (payload / "mms_compat.py").write_bytes(previous + b"\n# upgrade\n")
        manifest = self.package / ".mms-compat-backup/files.json"
        before_manifest = manifest.read_bytes()
        original_replace = patch.replace
        def refuse_manifest(path, data):
            if path == manifest:
                raise PermissionError("fixture manifest lock")
            original_replace(path, data)
        with mock.patch.object(patch, "replace", side_effect=refuse_manifest):
            with self.assertRaises(PermissionError):
                patch.install(self.package, payload)
        self.assertEqual(target.read_bytes(), previous)
        self.assertEqual(manifest.read_bytes(), before_manifest)
        patch.install(self.package, payload, restore=True)

    def test_corrupt_backup_prevents_all_restores(self):
        patch.install(self.package, PAYLOAD)
        backup = self.package / ".mms-compat-backup/app/mmd_ainakawari/mmd_memory.py"
        backup.write_bytes(b"corrupt")
        init = self.package / "app/mmd_ainakawari/__init__.py"
        before = init.read_bytes()
        with self.assertRaises(RuntimeError):
            patch.install(self.package, PAYLOAD, restore=True)
        self.assertEqual(init.read_bytes(), before)

    def test_host_update_restore(self):
        payload = self.package / "payload"
        host = self.package / "host"
        host.mkdir()
        for name in patch.HOST_FILES:
            (payload / "host" / name).parent.mkdir(parents=True, exist_ok=True)
            (payload / "host" / name).write_bytes(b"new " + name.encode())
            (host / name).parent.mkdir(parents=True, exist_ok=True)
            (host / name).write_bytes(b"original " + name.encode())
        patch.install(host, payload, host=True)
        patch.install(host, payload, restore=True, host=True)
        self.assertFalse((host / "MMHack.dll").exists())
        for name in patch.HOST_FILES:
            self.assertEqual((host / name).read_bytes(), b"original " + name.encode())

    def test_host_update_ignores_standalone_compatibility_files(self):
        payload = self.package / "payload"
        host = self.package / "host"
        host.mkdir()
        (payload / "host").mkdir(parents=True)
        for name in patch.HOST_FILES:
            (payload / "host" / name).write_bytes(b"new host file")
        (host / "MikuMikuStudio.exe").write_bytes(b"original host")
        for name in ("PLUGINS/LEGACY/MMDPlugin.dll", "MMHack.dll"):
            obsolete = payload / "host" / name
            obsolete.parent.mkdir(parents=True, exist_ok=True)
            obsolete.write_bytes(b"old patch payload")
        original_provider = host / "PLUGINS/LEGACY/MMDPlugin.dll"
        original_provider.parent.mkdir(parents=True)
        original_provider.write_bytes(b"original MMD provider")

        patch.install(host, payload, host=True)
        self.assertEqual((host / "MMDFacade.dll").read_bytes(), b"new host file")
        self.assertEqual(original_provider.read_bytes(), b"original MMD provider")
        self.assertFalse((host / "MMHack.dll").exists())
        patch.install(host, payload, host=True, restore=True)
        self.assertEqual(original_provider.read_bytes(), b"original MMD provider")
        self.assertFalse((host / "MMDFacade.dll").exists())

    def test_host_update_rolls_back_if_facade_is_locked(self):
        payload = self.package / "payload"
        host = self.package / "host"
        host.mkdir()
        (payload / "host").mkdir(parents=True)
        for name in patch.HOST_FILES:
            (payload / "host" / name).write_bytes(b"new " + name.encode())
            (host / name).write_bytes(b"original " + name.encode())
        original_replace = patch.replace
        fail = [True]
        def refuse_once(path, data):
            if path == host / "MMDFacade.dll" and fail[0]:
                fail[0] = False
                raise PermissionError("fixture file lock")
            return original_replace(path, data)
        with mock.patch.object(patch, "replace", side_effect=refuse_once):
            with self.assertRaises(PermissionError):
                patch.install(host, payload, host=True)
        for name in patch.HOST_FILES:
            self.assertEqual((host / name).read_bytes(), b"original " + name.encode())


if __name__ == "__main__":
    unittest.main()
