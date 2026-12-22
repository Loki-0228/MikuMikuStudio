"""Run with python -B tests/test_native_stages.py."""
import csv
import io
import unittest

from analyze_native_stages import RECYCLE_STAGES, STAGES, analyze


def frame(index=0):
    start = 2**59 + index * 30_000
    base = 2**64 - 500_000
    row = dict(dx12_serial=index + 1, seconds=index * .03, qpc_frequency=1_000_000,
               render_qpc=start, render_cycles=base, qpc=start + 14_000,
               skinned_qpc=start + 1_499, present_qpc=start + 2_020, present_cycles=base + 2050,
               presented_qpc=start + 13_020, done_cycles=base + 2060,
               native_deferred=2, native_deferred_ticks=540, native_rejected=1, native_rejected_ticks=320,
               gpu_valid=1, gpu_generation=1, gpu_frequency=1_000_000_000,
               gpu_skin_start=base, gpu_skin_end=base + 99,
               gpu_draw_start=base + 200, gpu_draw_end=base + 280)
    for i, (_, point) in enumerate(STAGES, 1):
        row["native_" + point + "_qpc"] = start + i * 100
        row["native_" + point + "_cycles"] = base + i * 100
    return row


def slot_frame():
    row = dict(frame(4), native_recycle_slot=1, native_recycle_previous_serial=4,
               native_recycle_uploads=0, native_recycle_retained=3, native_recycle_pipelines=2,
               native_recycle_mip_pages=1, native_recycle_mip_views=8)
    # The old Ready, Reset and Gathered stamps remain at offsets 0, 100 and 200.
    for (_, point), offset in zip(RECYCLE_STAGES, [10, 20, 30, 50, 95, 100, 115, 120, 135, 200]):
        if point.startswith("recycle_"):
            for counter in ("qpc", "cycles"):
                row[f"native_{point}_{counter}"] = row["native_ready_" + counter] + offset
    return row


class NativeStageTests(unittest.TestCase):
    def test_recycle_preserves_existing_totals(self):
        old, updated = (analyze([r])["frames"][0] for r in (frame(4), slot_frame()))
        self.assertNotIn("recycle", old)
        self.assertTrue(updated["valid"])
        part = updated["recycle"]
        self.assertEqual((part["previous_serial"], part["slot"], part["retained"]), (4, 1, 3))
        self.assertEqual(part["ms"]["reset_allocator"], .045)
        self.assertEqual(part["cycles"]["reset_list"], 5)
        for key in ("ms", "cycles"):
            self.assertEqual(updated[key], old[key])
            self.assertAlmostEqual(sum(part[key].values()), updated[key]["reset"] + updated[key]["gather"])

    def test_topology_keeps_existing_totals_and_older_captures(self):
        row = slot_frame()
        old = analyze([row])["frames"][0]
        self.assertNotIn("topology", old)
        row.update(native_index_sources_qpc=row["native_carriers_qpc"] + 15,
                   native_index_sources_cycles=row["native_carriers_cycles"] + 16,
                   native_topology_revision=2**32 + 3, native_model_index_bytes=4096)
        before = analyze([row])["frames"][0]["topology"]
        self.assertIsNone(before["skipped_bytes"])
        updated = analyze([dict(row, native_index_skipped_bytes=2048)])["frames"][0]
        part = updated["topology"]
        self.assertEqual((part["revision"], part["model_bytes"], part["skipped_bytes"]), (2**32 + 3, 4096, 2048))
        self.assertEqual(part["cycles"], {"sources": 16, "poll": 84})
        self.assertEqual(part["ms"]["poll"], .085)
        for key in ("ms", "cycles"):
            self.assertEqual(updated[key], old[key])
            self.assertAlmostEqual(sum(part[key].values()), old[key]["indices"])

    def test_topology_validates_optional_counters(self):
        row = slot_frame()
        row.update(native_index_sources_qpc=row["native_carriers_qpc"], native_index_sources_cycles=0,
                   native_topology_revision=0, native_model_index_bytes=0, native_index_skipped_bytes=0)
        part = analyze([row])["frames"][0]["topology"]
        self.assertEqual(part["cycles"], {"sources": None, "poll": None})
        self.assertEqual(part["ms"], {"sources": 0, "poll": .1})
        for field, value in [("index_sources_qpc", row["native_indices_qpc"] + 1),
                             ("index_sources_qpc", row["native_carriers_qpc"] - 1),
                             ("index_sources_qpc", None), ("topology_revision", -1),
                             ("model_index_bytes", 4), ("index_skipped_bytes", 4)]:
            modified = dict(row)
            key = "native_" + field
            if value is None:
                del modified[key]
            else:
                modified[key] = value
            result = analyze([modified])["frames"][0]
            self.assertFalse(result["valid"])
            self.assertNotIn("topology", result)

    def test_partial_or_invalid_recycle_sample(self):
        for field, value in [("previous_serial", 5), ("uploads", -1), ("slot", 3),
                             ("allocator_qpc", 0), ("readback_qpc", 2**61), ("mesh_qpc", None),
                             ("slot", None)]:
            row = slot_frame()
            key = "native_recycle_" + field
            if value is None:
                del row[key]
            else:
                row[key] = value
            f = analyze([row])["frames"][0]
            self.assertFalse(f["valid"])
            self.assertFalse(f["ms"])
            self.assertNotIn("recycle", f)

    def test_recycle_missing_cycles_preserves_elapsed_time(self):
        row = dict(slot_frame(), native_recycle_cleared_cycles=0)
        part = analyze([row])["frames"][0]["recycle"]
        self.assertIsNone(part["cycles"]["clear_retained"])
        self.assertIsNone(part["cycles"]["clear_capture"])
        self.assertEqual(part["cycles"]["reset_allocator"], 45)
        self.assertEqual(part["ms"]["clear_retained"], .01)

    def test_csv_large_counters_and_retries(self):
        stream = io.StringIO()
        writer = csv.DictWriter(stream, fieldnames=frame())
        writer.writeheader()
        writer.writerows([frame(), frame(1)])
        stream.seek(0)
        result = analyze(csv.DictReader(stream))
        a, b = result["frames"]
        self.assertIsNone(a["interval_ms"])
        self.assertEqual(b["interval_ms"], 30)
        self.assertEqual((a["ms"]["record"], a["cycles"]["record"]), (.1, 100))
        self.assertEqual((a["ms"]["present"], a["cycles"]["present"]), (11, 10))
        self.assertAlmostEqual(sum(a["ms"].values()), 13.02)
        self.assertEqual(sum(a["cycles"].values()), 2060)
        self.assertEqual(a["gpu_gap_ms"], .000101)
        self.assertEqual(result["summary"], dict(frames=2, valid=2, gpu_gaps=2,
                         deferred=4, deferred_ms=1.08, rejected=2, rejected_ms=.64))

    def test_empty_geometry_and_missing_gpu_clock(self):
        row = dict(frame(), skinned_qpc=0, native_skinned_qpc=0, native_skinned_cycles=0,
                   gpu_skin_start=0, gpu_skin_end=0)
        a, b = analyze([row, {k: v for k, v in frame(1).items() if not k.startswith("gpu_")}])["frames"]
        self.assertEqual(a["ms"]["record_no_skin"], .2)
        self.assertNotIn("skin_setup", a["ms"])
        self.assertTrue(a["valid"] and b["valid"])
        self.assertIsNone(a["gpu_gap_ms"])
        self.assertIsNone(b["gpu_gap_ms"])

    def test_geometry_readback_is_not_a_queue_gap(self):
        row = frame()
        end = row["gpu_skin_end"]
        for first, last, gap in ((0, 0, 101), (end + 10, end + 60, 51), (end, end + 101, 0)):
            row.update(gpu_readback_start=first, gpu_readback_end=last)
            self.assertAlmostEqual(analyze([row])["frames"][0]["gpu_gap_ms"], gap / 1e6)
        for first, last in ((0, end), (end - 1, end), (end + 3, end + 1), (end, end + 102), ("x", 0)):
            row.update(gpu_readback_start=first, gpu_readback_end=last)
            self.assertIsNone(analyze([row])["frames"][0]["gpu_gap_ms"])

    def test_unusable_counters_and_markers(self):
        for key in ("gpu_valid", "gpu_generation", "gpu_frequency", "gpu_skin_start",
                    "gpu_skin_end", "gpu_draw_start", "gpu_draw_end"):
            with self.subTest(key=key):
                row = dict(frame(), native_slot_cycles=0, **{key: 0})
                f = analyze([row])["frames"][0]
                self.assertTrue(f["valid"])
                self.assertIsNone(f["gpu_gap_ms"])
                self.assertIsNone(f["cycles"]["slot"])
                self.assertIsNone(f["cycles"]["wait"])
                self.assertEqual(f["ms"]["slot"], .1)
        for key in ("qpc_frequency", "native_skinned_qpc", "skinned_qpc", "presented_qpc",
                    "native_deferred", "native_executed_qpc"):
            with self.subTest(key=key):
                row = frame()
                if key == "native_executed_qpc":
                    del row[key]
                else:
                    row[key] = 0
                f = analyze([row])["frames"][0]
                self.assertFalse(f["valid"])
                self.assertTrue(f["reason"])
                self.assertFalse(f["ms"])

    def test_out_of_order_readings(self):
        row = frame()
        row["native_slot_cycles"] -= 101
        row["gpu_skin_end"] = row["gpu_draw_start"] + 1
        f = analyze([row])["frames"][0]
        self.assertTrue(f["valid"])
        self.assertIsNone(f["gpu_gap_ms"])
        self.assertIsNone(f["cycles"]["slot"])
        self.assertIsNone(f["cycles"]["wait"])
        self.assertEqual(f["cycles"]["reset"], 100)
        row["native_queue_qpc"] = row["native_skinned_qpc"] - 1
        f = analyze([row])["frames"][0]
        self.assertFalse(f["valid"])
        self.assertIn("record", f["reason"])

    def test_no_interval_over_skipped_or_reset_rows(self):
        rows = [frame(i) for i in range(6)]
        rows[2]["dx12_serial"] = 0
        rows[4]["dx12_serial"] = 1
        a, b, c = analyze(rows, first=.03, end=.15)["frames"]
        self.assertEqual([a["serial"], b["serial"], c["serial"]], [2, 4, 1])
        self.assertTrue(all(f["interval_ms"] is None for f in (a, b, c)))
        with self.assertRaisesRegex(ValueError, "MMS_DX12_CPU_TIMING"):
            analyze([{"dx12_serial": 1}])


if __name__ == "__main__":
    unittest.main()
