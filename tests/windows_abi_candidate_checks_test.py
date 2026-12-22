"""Host-only self-test: validate evidence checks without invoking Windows."""

import hashlib
import json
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

from run_windows_abi_candidate import (
    CTEST_CASES, FACADE, MANUAL_CASES, TEMPLATE, Evidence,
    cache_values, digest, require_pe_x64, template_sources, verify_combined_facade, verify_package, verify_template,
)
from verify_candidate_export_alpha import verify


HOST = Path("MikuMikuStudio.exe")
ALEMBIC = Path("plugins/MmsAlembicIO.dll")


class Fixture(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="mms-candidate-check-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def put(self, path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path


class PackageTests(Fixture):
    def setUp(self):
        super().setUp()
        self.release, self.install, self.build, self.licenses = (
            self.root / name for name in ("release", "install", "build", "licenses"))
        self.archive = self.root / "template.zip"
        self.config = self.put(self.root / "PLUGINS/config.json", b"{}")
        self.put(self.licenses / "cmake-only.txt", b"install-only notice")
        self.put(self.install / "licenses/cmake-only.txt", b"install-only notice")
        for tree in (self.release, self.install, self.build):
            for name in (HOST, FACADE, ALEMBIC):
                self.put(tree / name, str(name).encode())
        files = {
            "LICENSE": "LICENSE",
            "licenses/native_ui-LICENSE.txt": "third_party/native_ui/LICENSE",
            "licenses/Bullet3-LICENSE.txt": "third_party/bullet3/LICENSE.txt",
        }
        for notice in ("Alembic-LICENSE.txt", "FXAA-LICENSE.txt", "Imath-LICENSE.md", "MinHook-LICENSE.txt",
                       "README.md", "SMAA-LICENSE.txt", "ufbx-LICENSE.txt"):
            files["licenses/" + notice] = "licenses/" + notice
        for name, source in files.items():
            for path in (self.root / source, self.install / name, self.release / name):
                self.put(path, source.encode())
        self.put(self.release / "plugins/config.json", self.config.read_bytes())
        self.put(self.install / "plugins/config.json", self.config.read_bytes())
        self.put(self.install / "an-allowed-runtime.dll", b"runtime")

    def check(self, archive=None):
        return verify_package(self.release, self.install, self.build, archive, self.licenses, self.config)

    def test_exact_release_and_install_facade(self):
        hashes = self.check()
        self.assertNotIn(TEMPLATE.as_posix(), hashes)
        for name in (HOST, FACADE, ALEMBIC):
            record = hashes[name.as_posix()]
            self.assertEqual(record["sha256"], digest(self.build / name))
            self.assertEqual(record["copies"], [str(self.release / name), str(self.install / name)])

    def test_template_must_be_requested_and_match_input(self):
        self.put(self.archive, b"copy check")
        with self.assertRaisesRegex(ValueError, "top-level release"):
            self.check(self.archive)
        self.put(self.release / TEMPLATE, self.archive.read_bytes())
        with self.assertRaisesRegex(ValueError, "top-level release"):
            self.check()
        record = self.check(self.archive)[TEMPLATE.as_posix()]
        self.assertEqual(record["copies"], [str(self.release / TEMPLATE)])
        self.put(self.release / TEMPLATE, b"changed")
        with self.assertRaisesRegex(ValueError, "SHA-256 differs"):
            self.check(self.archive)

    def test_refuse_root_alembic_or_misnamed_install(self):
        stale = self.put(self.install / ALEMBIC.name, (self.build / ALEMBIC).read_bytes())
        with self.assertRaisesRegex(ValueError, "root Alembic"):
            self.check()
        stale.unlink()
        plugin_dir = self.install / "plugins"
        plugin_dir.rename(self.install / "temporary")
        (self.install / "temporary").rename(self.install / "PLUGINS")
        with self.assertRaisesRegex(ValueError, "missing or misnamed"):
            self.check()

    def test_refuse_standalone_compatibility_dlls(self):
        for tree in (self.release, self.install):
            for name in ("PLUGINS/LEGACY/MmDPlugin.dll", "MMHack.dll"):
                with self.subTest(tree=tree, name=name):
                    standalone = self.put(tree / name, b"standalone")
                    with self.assertRaisesRegex(ValueError, "standalone compatibility DLL"):
                        self.check()
                    standalone.unlink()

    def test_refuse_facade_without_integrated_provider(self):
        facade = self.build / FACADE
        image = {"imports": [], "exports": [{"name": name} for name in (
            "ExpGetPmdNum", "getHWND", "getMMDPluginVersion",
            "MMSRegisterLegacyEffectOwner", "MMSInitializeBuiltinMme",
        )]}
        with patch("run_windows_abi_candidate.inspect_pe", return_value=image):
            verify_combined_facade(facade)
            export = image["exports"].pop(2)
            with self.assertRaisesRegex(ValueError, "getMMDPluginVersion"):
                verify_combined_facade(facade)
            image["exports"].append(export)
            image["imports"].append({"dll": "MMDPlugin.dll", "delayed": True})
            with self.assertRaisesRegex(ValueError, "standalone compatibility DLL"):
                verify_combined_facade(facade)

    def test_refuse_release_extra_or_changed_bytes(self):
        extra = self.put(self.release / "unrelated.log", b"stray")
        with self.assertRaisesRegex(ValueError, "top-level release"):
            self.check()
        extra.unlink()
        self.put(self.release / FACADE, b"changed")
        with self.assertRaisesRegex(ValueError, "SHA-256 differs"):
            self.check()

    def test_refuse_license_omission(self):
        (self.install / "licenses/cmake-only.txt").unlink()
        with self.assertRaisesRegex(ValueError, "license inventory"):
            self.check()

    def test_match_main_and_third_party_licenses_to_their_sources(self):
        for tree in (self.release, self.install):
            for name in ("LICENSE", "licenses/native_ui-LICENSE.txt", "licenses/ufbx-LICENSE.txt",
                         "licenses/Bullet3-LICENSE.txt"):
                with self.subTest(tree=tree, name=name):
                    path = tree / name
                    original = path.read_bytes()
                    self.put(path, b"wrong license")
                    with self.assertRaisesRegex(ValueError, "SHA-256 differs"):
                        self.check()
                    self.put(path, original)

    def test_cache_and_x64_header_preflight(self):
        fixture = bytearray(90)
        fixture[:2] = b"MZ"
        struct.pack_into("<I", fixture, 60, 64)
        fixture[64:70], fixture[88:90] = b"PE\0\0\x64\x86", b"\x0b\x02"
        executable = self.put(self.build / HOST, fixture)
        self.assertEqual(require_pe_x64(executable), executable)
        fixture[68:70] = b"\x4c\x01"
        self.put(executable, fixture)
        with self.assertRaisesRegex(ValueError, r"PE32\+ x64"):
            require_pe_x64(executable)
        cache = self.build / "CMakeCache.txt"
        base = (f"CMAKE_HOME_DIRECTORY:INTERNAL={self.root.as_posix()}\n"
                "CMAKE_GENERATOR_PLATFORM:STRING=x64\n"
                "MIKUMIKUSTUDIO_PROFILE:STRING=full\n"
                "MIKUMIKUSTUDIO_BUILD_UI_TESTS:BOOL=")
        self.put(cache, (base + "ON\n").encode())
        self.assertEqual(cache_values(self.build, self.root)["MIKUMIKUSTUDIO_PROFILE"], "full")
        with self.assertRaisesRegex(ValueError, "different checkout"):
            cache_values(self.build, self.install)
        self.put(cache, (base + "OFF\n").encode())
        with self.assertRaisesRegex(ValueError, "BUILD_UI_TESTS"):
            cache_values(self.build, self.root)

    def test_template_identity_and_members(self):
        paths = template_sources()
        files = {name: path.encode() for name, path in paths.items()}
        hashes = {name: hashlib.sha256(data).hexdigest() for name, data in files.items()}
        source = {"head": "current", "files_sha256": {
            **{path: hashes[name] for name, path in paths.items()},
            "tools/package-adaptive-ui-template.py": "packager"}}
        manifest = {"schemaVersion": 1, "name": "mms-adaptive-ui-template", "binariesIncluded": False,
                    "sourceCommit": "current", "baseCommit": "current", "packagerSha256": "packager", "files": hashes}

        def write_zip():
            with zipfile.ZipFile(self.archive, "w") as archive:
                archive.writestr("template/MANIFEST.json", json.dumps(manifest))
                for name, data in files.items():
                    archive.writestr(f"template/{name}", data)

        write_zip()
        verify_template(self.archive, source)
        manifest["sourceCommit"] = "old"
        write_zip()
        with self.assertRaisesRegex(ValueError, "identify this checkout"):
            verify_template(self.archive, source)
        manifest["sourceCommit"] = "current"
        files["README.md"] = b"tampered"
        write_zip()
        with self.assertRaisesRegex(ValueError, "member SHA-256 differs"):
            verify_template(self.archive, source)

    @unittest.skipIf(os.name == "nt", "non-Windows safety check")
    def test_windows_runner_does_not_create_output_on_linux(self):
        evidence = self.root / "new"
        result = subprocess.run([sys.executable, "-B", str(Path(__file__).with_name("run_windows_abi_candidate.py")),
                                 "--build", str(self.build),
                                 "--evidence", str(evidence)], capture_output=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn(b"Windows only", result.stderr)
        self.assertFalse(evidence.exists())

    def test_empty_ctest_and_missing_marker_never_pass(self):
        evidence = Evidence(self.root)

        def fake_run(*args, **kwargs):
            kwargs["stdout"].write(b"No tests were found!!!\n")
            return subprocess.CompletedProcess(args, returncode=0)

        with patch("run_windows_abi_candidate.subprocess.CREATE_NO_WINDOW", 0, create=True), \
                patch("run_windows_abi_candidate.subprocess.run", side_effect=fake_run):
            self.assertFalse(evidence.command(CTEST_CASES[0], ["ctest"], self.root, 1, no_tests=True))
            self.assertFalse(evidence.command("probe", ["image_sequence_tests.exe"], self.root, 1, marker="PASS"))
        summary = json.loads((self.root / "summary.json").read_text(encoding="utf-8"))
        self.assertEqual(summary["automated"][CTEST_CASES[0]]["status"], "BLOCKED")
        self.assertEqual(summary["automated"]["probe"]["status"], "FAIL")
        self.assertEqual(summary["manual"], dict.fromkeys(MANUAL_CASES, "NOT RUN"))


class AlphaTests(Fixture):
    size = (8, 8)
    samples = [(1, 1, 0, 0), (6, 5, 255, 255), (5, 2, 126, 130)]

    def setUp(self):
        super().setUp()
        try:
            from PIL import Image
        except ImportError:
            self.skipTest("Pillow unavailable")
        self.image = Image.new("RGBA", self.size, (0, 0, 255, 255))
        self.image.putpixel((1, 1), (0, 0, 0, 0))
        self.image.putpixel((5, 2), (255, 0, 0, 128))
        directory = self.root / "png"
        directory.mkdir()
        self.still = directory / "still.png"
        self.image.save(self.still)

    def test_still_alpha_and_hash(self):
        result = verify(self.still, *self.size, self.samples)
        self.assertEqual(result["decoded_frames"], 1)
        self.assertEqual(result["sha256"], digest(self.still))
        self.assertEqual(result["alpha_samples_each_frame"][2]["observed_range"], [128, 128])
        self.assertIn("product menu or chooser", result["not_verified"])

    def test_wrong_alpha_or_dimensions(self):
        with self.assertRaisesRegex(ValueError, "Expected a single"):
            verify(self.still, 9, 8, self.samples)
        self.image.putpixel((1, 1), (0, 0, 0, 255))
        self.image.save(self.still)
        with self.assertRaisesRegex(ValueError, "alpha=255"):
            verify(self.still, *self.size, self.samples)

    def test_truncation_and_leftovers(self):
        self.put(self.still.parent / "still.tmp", b"leftover")
        with self.assertRaisesRegex(ValueError, "dedicated directory"):
            verify(self.still, *self.size, self.samples)
        (self.still.parent / "still.tmp").unlink()
        self.still.write_bytes(self.still.read_bytes()[:36])
        with self.assertRaises((SyntaxError, OSError)):
            verify(self.still, *self.size, self.samples)

    def test_candidate_hash_binding(self):
        candidate = self.put(self.root / "candidate.exe", b"candidate")
        self.assertEqual(verify(self.still, *self.size, self.samples, exe=candidate,
                                exe_hash=digest(candidate))["candidate_exe_sha256"], digest(candidate))
        with self.assertRaisesRegex(ValueError, "executable SHA-256 mismatch"):
            verify(self.still, *self.size, self.samples, exe=candidate, exe_hash="0" * 64)

    @unittest.skipUnless(shutil.which("ffmpeg") and shutil.which("ffprobe"), "FFmpeg tools unavailable")
    def test_mov_codec_frame_count_rate_and_late_alpha_failure(self):
        from fractions import Fraction

        directory = self.root / "mov"
        directory.mkdir()
        frames = self.root / "frames"
        frames.mkdir()
        for n in range(3):
            self.image.save(frames / f"frame{n}.png")
        mov = directory / "out.mov"

        def encode(codec, pixel_format):
            subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-y", "-framerate", "30", "-i",
                            str(frames / "frame%d.png"), "-c:v", codec, "-pix_fmt", pixel_format, str(mov)],
                           timeout=30, check=True, capture_output=True)

        def check(count=3, fps=30):
            return verify(mov, *self.size, self.samples, frames=count, fps=Fraction(fps))

        encode("png", "rgba")
        self.assertEqual(check()["decoded_frames"], 3)
        with self.assertRaisesRegex(ValueError, "fully decoded frames"):
            check(count=2)
        with self.assertRaisesRegex(ValueError, "frame rate"):
            check(fps=24)
        encode("mpeg4", "yuv420p")
        with self.assertRaisesRegex(ValueError, "one PNG video stream"):
            check()
        self.image.putpixel((1, 1), (0, 0, 0, 255))
        self.image.save(frames / "frame2.png")
        encode("png", "rgba")
        with self.assertRaisesRegex(ValueError, r"Frame 3 pixel .* alpha=255"):
            check()


if __name__ == "__main__":
    unittest.main(verbosity=2)
