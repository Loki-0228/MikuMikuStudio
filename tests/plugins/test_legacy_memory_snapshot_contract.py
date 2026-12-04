"""Exercise the test client's published snapshot ranges and lease lifetime."""
import struct
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

import legacy_memory_client as memory


class SnapshotContractTest(unittest.TestCase):
    def setUp(self):
        self.descriptor = 0x14000
        self.table = 0x15000
        self.anchor = 0x200000
        self.root = 0x400000
        self.target = SimpleNamespace(hwnd=12, pid=42)
        self.version = 1
        self.size = 72
        self.ranges = [(self.root, 677344), (self.anchor + 8, 4),
                       (self.anchor, 32), (self.anchor + 32, 8)]

        def owner(hwnd, output):
            output._obj.value = self.target.pid

        def raw(address, size):
            if address == self.descriptor:
                self.assertEqual(size, 56)
                return struct.pack("<QIIQQQQII", memory.MAGIC, self.size, self.version,
                                   1, 2, self.anchor, self.table, len(self.ranges), 8)
            if address == self.table:
                return b"".join(struct.pack("<QQ", *item) for item in self.ranges)
            if address == self.anchor and size == 8:
                return struct.pack("<Q", self.root)
            return bytes(size)

        self.kernel = Mock()
        self.kernel.OpenProcess.return_value = 15
        self.send = Mock(side_effect=lambda hwnd, command, arg: self.descriptor if command == 1 else 1)
        for mocked in (patch.object(memory, "_kernel", self.kernel),
                       patch.object(memory._user, "GetWindowThreadProcessId", owner),
                       patch.object(memory, "_send", self.send),
                       patch.object(memory.Snapshot, "_raw", side_effect=raw)):
            mocked.start()
            self.addCleanup(mocked.stop)

    def test_extended_descriptor_and_nested_ranges(self):
        snapshot = memory.Snapshot(self.target)
        try:
            self.assertEqual(snapshot.read(self.anchor + 9, 23), bytes(23))
            self.assertEqual(snapshot.read(self.anchor + 32, 8), bytes(8))
            for address, size in [(self.anchor + 31, 2), (self.anchor - 1, 2),
                                  (self.anchor + 40, 1), (self.anchor, 0)]:
                with self.subTest(address=address, size=size), self.assertRaises(RuntimeError):
                    snapshot.read(address, size)
        finally:
            self.assertTrue(snapshot.close())
        with self.assertRaises(RuntimeError):
            snapshot.read(self.anchor, 8)
        self.assertTrue(snapshot.close())
        self.assertEqual(self.send.call_count, 2)
        self.kernel.CloseHandle.assert_called_once_with(15)

    def test_release_rejection_closes_the_local_handle(self):
        snapshot = memory.Snapshot(self.target)
        self.send.side_effect = None
        self.send.return_value = 0
        self.assertFalse(snapshot.close())
        self.kernel.CloseHandle.assert_called_once_with(15)
        self.send.assert_called_with(self.target.hwnd, 2, self.descriptor)
        with self.assertRaises(RuntimeError):
            snapshot.read(self.anchor, 8)

    def test_rejected_descriptors_release_the_lease(self):
        for self.version, self.size in [(2, 72), (1, 55)]:
            with self.subTest(version=self.version, size=self.size), self.assertRaisesRegex(RuntimeError, "contract"):
                memory.Snapshot(self.target)
            self.send.assert_called_with(self.target.hwnd, 2, self.descriptor)
        self.assertEqual(self.kernel.CloseHandle.call_count, 2)


if __name__ == "__main__":
    unittest.main()
