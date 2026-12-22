"""Run with python -B tests/embedded_effect_cache_tests.py. No DirectX SDK required."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import compile_effect as fx


class EffectCacheTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        compiler = patch.object(fx, "_compile_effect", side_effect=lambda source: b"binary " + source)
        self.compiler = compiler.start()
        self.addCleanup(compiler.stop)
        identity = patch.object(fx, "_compiler_id", return_value=b"A" * 32)
        self.identity = identity.start()
        self.addCleanup(identity.stop)
        self.addCleanup(fx.compile_effect.cache_clear)

    def build(self, source=b"shader", read_only=False):
        fx.compile_effect.cache_clear()  # New generator process.
        return fx.compile_effect(source, self.directory, read_only)

    def test_reuse_and_invalidation(self):
        self.assertEqual(self.build(), self.build())
        self.assertEqual(self.compiler.call_count, 1)
        self.assertEqual(self.build(b"shader+peeling"), b"binary shader+peeling")
        self.identity.return_value = b"B" * 32
        self.build()
        self.assertEqual(self.compiler.call_count, 3)

    def test_verify_is_read_only_and_corruption_is_repaired(self):
        self.build(read_only=True)
        self.assertFalse(list(self.directory.iterdir()))
        self.build()
        path, = self.directory.iterdir()
        good = path.read_bytes()
        path.write_bytes(good[:-1])
        self.assertEqual(self.build(read_only=True), b"binary shader")
        self.assertEqual(path.read_bytes(), good[:-1])
        self.assertEqual(self.build(), b"binary shader")
        self.assertEqual(path.read_bytes(), good)
        self.build(read_only=True)
        self.assertEqual(self.compiler.call_count, 4)

    def test_swapped_entries_are_rejected(self):
        self.build()
        path, = self.directory.iterdir()
        self.build(b"other")
        other, = set(self.directory.iterdir()) - {path}
        path.write_bytes(other.read_bytes())
        self.assertEqual(self.build(), b"binary shader")
        self.assertEqual(self.compiler.call_count, 3)

    def test_write_failure_and_compilation_error(self):
        with patch.object(fx.os, "replace", side_effect=PermissionError):
            self.assertEqual(self.build(), b"binary shader")
        self.assertFalse(list(self.directory.iterdir()))
        self.compiler.side_effect = RuntimeError("compilation failed")
        with self.assertRaisesRegex(RuntimeError, "compilation failed"):
            self.build()
        self.assertFalse(list(self.directory.iterdir()))


if __name__ == "__main__":
    unittest.main()
