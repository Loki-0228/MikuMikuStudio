"""Deterministic playback-clock checks. Run with python -B tests/test_present_clock.py."""
import unittest

from analyze_present_clock import analyze, skin_memory


CPU = 2**59
GPU = 2**64 - 1_000_000_000


def frame(index, *, marker=5_000, sample=False):
    # The CPU clock ticks in microseconds, the GPU clock in nanoseconds.
    t = index * 30_000
    anchor = t + 15_010
    draw_end = GPU + (t + marker) * 1000
    return dict(seconds=t / 1e6, dx12_serial=index + 1, qpc_frequency=1_000_000,
                qpc=CPU + t + 15_020, present_qpc=CPU + t, presented_qpc=CPU + t + 15_000,
                gpu_generation=1, gpu_frequency=1_000_000_000, gpu_valid=1,
                gpu_skin_start=0, gpu_skin_end=0, gpu_draw_start=draw_end - 100_000,
                gpu_draw_end=draw_end, gpu_calibration_attempted=int(sample), gpu_calibration_hr=0,
                gpu_calibration_tick=GPU + anchor * 1000, gpu_calibration_qpc=CPU + anchor,
                gpu_calibration_begin_qpc=CPU + anchor - 5, gpu_calibration_end_qpc=CPU + anchor + 5)


def dispatch(row, part, begin, ticks, *, margin=10, switches=0, reasons=0, error=0):
    data = dict(begin_qpc=begin, end_qpc=begin + ticks + margin, margin_ticks=margin,
                cycles=2**62 + 1, switches=switches, reasons=reasons, error=error)
    row.update(("dispatch_" + part + "_" + k, str(v)) for k, v in data.items())


class SkinClockTests(unittest.TestCase):
    @staticmethod
    def samples(*points):
        return [dict(gpu_index="0", sample_qpc=CPU+t, memory_mhz=str(value)) for t, value in points]

    @staticmethod
    def skin(**fields):
        f = dict(qpc_frequency=1_000_000, valid=True, qpc=CPU+10_000,
                 gpu_skin_start_qpc=CPU+11_000, gpu_skin_end_qpc=CPU+12_000,
                 gpu_skin_start_guard_ms=0, gpu_skin_end_guard_ms=0)
        f.update(fields)
        return f

    def test_late_skin_uses_both_gpu_markers(self):
        f = self.skin()
        samples = self.samples((7000, 6001), (9999, 6001), (10000, 810), (13000, 810))
        result = skin_memory([f], samples, 1_000_000)
        self.assertEqual(result["counts"], {"matching": 1})
        self.assertEqual(f["skin_memory"]["memory_mhz"], 810)

    def test_own_guards_expand_outwards(self):
        samples = self.samples((9999, 6001), (10000, 810), (13000, 810), (13001, 7001))
        for key in ("gpu_skin_start_guard_ms", "gpu_skin_end_guard_ms"):
            f = self.skin(**{key: .0001})
            skin_memory([f], samples, 1_000_000)
            self.assertEqual(f["skin_memory"]["status"], "transition")

    def test_interior_readings_and_gaps(self):
        for value, expected in ((6001, "transition"), ("N/A", "unavailable"), (0, "unavailable")):
            f = self.skin()
            skin_memory([f], self.samples((0, 810), (11500, value), (99000, 810)), 1_000_000)
            self.assertEqual(f["skin_memory"]["status"], expected)
            self.assertNotIn("memory_mhz", f["skin_memory"])
        skin_memory([f], self.samples((0, 810), (180001, 810)), 1_000_000)
        self.assertEqual(f["skin_memory"]["status"], "gap")

    def test_missing_marker_and_partial_coverage(self):
        frames = [self.skin(), self.skin(valid=False), self.skin(), self.skin(gpu_skin_end_qpc=CPU+50000)]
        del frames[2]["gpu_skin_start_qpc"]
        result = skin_memory(frames, self.samples((9000, 6001), (14000, 810)), 1_000_000)
        self.assertEqual(result["counts"], {"no_markers": 2, "transition": 1, "no_bracket": 1})

    def test_incompatible_samples(self):
        mixed = self.samples((0, 6001), (20000, 810))
        mixed[1]["gpu_index"] = "1"
        for samples, hz in [(mixed, 1_000_000), (self.samples((0, 810), (0, 810)), 1_000_000),
                            (self.samples((0, 810), (20000, 810)), 1000),
                            (self.samples((30000, 810), (50000, 810)), 1_000_000)]:
            with self.assertRaises(ValueError):
                skin_memory([self.skin()], samples, hz)

    def test_gpu_skin_has_its_own_calibration_brackets(self):
        rows = [frame(i, sample=True, marker=22000) for i in range(3)]
        rows[0]["gpu_draw_end"] = rows[0]["gpu_draw_start"] = GPU + 10_000_000
        rows[1].update(gpu_skin_start=GPU + 44_000_000, gpu_skin_end=GPU + 46_000_000)
        rows[2]["gpu_calibration_end_qpc"] += 100
        f = analyze(rows)["frames"][0]
        self.assertEqual(f["gpu_skin_start_qpc"], CPU + 44000)
        self.assertEqual(f["gpu_skin_end_qpc"], CPU + 46000)
        self.assertLess(f["gpu_skin_start_guard_ms"], f["gpu_skin_end_guard_ms"])


class PresentClockTests(unittest.TestCase):
    def test_dispatch_switch_classes_and_phase_order(self):
        rows = [frame(0), frame(1)]
        row = rows[1]
        start = rows[0]["qpc"]
        row.update(first_qpc=start+7000, driver_qpc=start+7100, scene_qpc=start+7220,
                   world_qpc=start+8000, render_qpc=start+8300, skin_qpc=start+8500,
                   skinned_qpc=start+9100, native_geometry_qpc=start+9700,
                   native_shadow_qpc=start+10700, queue_qpc=start+12000, dispatch_ticks=10)
        dispatch(row, "wait", start+100, 5000, switches=1, reasons=64)
        dispatch(row, "scene", start+7200, 900, switches=1, reasons=1 << 32)
        dispatch(row, "geometry", start+9000, 900, switches=2, reasons=(1 << 31) | 1)
        dispatch(row, "shadow", start+10000, 900, switches=1, reasons=0)
        dispatch(row, "present", row["present_qpc"] - 5, 15000)
        data = analyze(rows)
        parts = data["frames"][0]["dispatch"]
        self.assertEqual([p["classification"] for p in parts.values()],
                         ["other", "scheduler", "mixed", "unknown", "none"])
        self.assertEqual(parts["present"]["cycles"], 2**62 + 1)
        self.assertEqual(parts["present"]["duration_ms"], 15)
        summary = data["summary"]["dispatch"]
        self.assertEqual(summary["wait"]["slow"], 0)
        self.assertEqual(summary["present"]["slow_classes"], {"none": 1})
        self.assertEqual(summary["scene"]["masks"], {"0x100000000": 1})
        self.assertEqual(summary["geometry"]["switches"]["median"], 2)
        self.assertEqual(summary["present"]["duration_ms"]["median"], 15)
        row["dispatch_shadow_begin_qpc"] = start + 9800
        parts = analyze(rows)["frames"][0]["dispatch"]
        self.assertEqual(parts["shadow"]["reason"], "phase_order")
        self.assertEqual(parts["geometry"]["reason"], "phase_order")
        self.assertTrue(parts["present"]["valid"])

    def test_optional_carrier_phase_belongs_to_current_native_attempt(self):
        rows = [frame(i) for i in range(3)]
        dispatch(rows[1], "scene", rows[0]["qpc"]+10, 1000)
        row = rows[2]
        start = rows[1]["qpc"]
        row.update(render_qpc=start+100, native_objects_qpc=start+310,
                   native_carriers_qpc=start+6300, skin_qpc=start+7000, queue_qpc=start+9000)
        dispatch(row, "carriers", start+300, 6000, switches=1, reasons=64)
        dispatch(row, "geometry", start+7100, 800)
        result = analyze(rows)
        self.assertNotIn("carriers", result["frames"][0]["dispatch"])
        self.assertEqual(result["summary"]["dispatch"]["carriers"]["slow_classes"], {"other": 1})
        self.assertEqual(result["frames"][1]["dispatch"]["carriers"]["duration_ms"], 6)
        for key, delta in (("render_qpc", 320), ("native_objects_qpc", 290),
                           ("native_carriers_qpc", 6320), ("skin_qpc", 6240)):
            with self.subTest(key=key):
                bad = analyze([rows[1], dict(row, **{key: start+delta})])["frames"][0]["dispatch"]
                self.assertEqual(bad["carriers"]["reason"], "invalid_interval")
                self.assertTrue(bad["geometry"]["valid"])
        for key in ("native_objects_qpc", "native_carriers_qpc"):
            del row[key]
        self.assertTrue(analyze(rows)["frames"][1]["dispatch"]["carriers"]["valid"])
        row["dispatch_carriers_error"] = 13
        self.assertEqual(analyze(rows)["frames"][1]["dispatch"]["carriers"]["reason"], "profile_error")

    def test_dispatch_wide_margins_and_failed_reads(self):
        rows = [frame(i) for i in range(8)]
        for index, (duration, margin, error) in enumerate(
                [(2000, 100, 0), (2000, 101, 0), (999, 50, 0), (6000, 20, 13),
                 (6000, 100, 0), (6000, 101, 0), (5001, 10, 0)], 1):
            dispatch(rows[index], "scene", rows[index-1]["qpc"] + 100, duration,
                     margin=margin, switches=1, reasons=1 << 30, error=error)
        data = analyze(rows)
        samples = [f["dispatch"]["scene"] for f in data["frames"]]
        self.assertEqual([s["wide"] for s in samples], [False, True, True, False, False, True, False])
        self.assertEqual(samples[3]["reason"], "profile_error")
        self.assertEqual(samples[3]["error"], 13)
        self.assertIsNone(samples[3]["switches"])
        stats = data["summary"]["dispatch"]["scene"]
        self.assertEqual((stats["valid"], stats["unavailable"], stats["wide"]), (3, 4, 3))
        self.assertEqual(stats["issues"], {"profile_error": 1, "wide_margin": 3})
        self.assertEqual(stats["slow_masks"], {"0x40000000": 2})
        self.assertEqual(stats["classes"], {"scheduler": 3})
        self.assertEqual(data["summary"]["dispatch"]["present"]["classes"], {})

    def test_geometry_pieces_share_reads_and_preserve_counters(self):
        rows = [frame(0), frame(1)]
        row = rows[1]
        start = rows[0]["qpc"] + 100
        # Four reads lasting 5 ticks each. Each piece brackets two reads,
        # so the parent margin counts the two shared reads only once.
        dispatch(row, "geometry", start, 6300, margin=20, switches=3, reasons=(1 << 30) | 1)
        dispatch(row, "geo_indices", start, 200, switches=1, reasons=1)
        dispatch(row, "geo_deformers", start+205, 6000, switches=2, reasons=1 << 30)
        dispatch(row, "geo_finalize", start+6210, 100)
        row["dispatch_geometry_cycles"] = 3*(2**62+1)
        result = analyze(rows)
        parts = result["frames"][0]["geometry_dispatch"]
        self.assertEqual(parts["deformers"]["classification"], "scheduler")
        self.assertEqual(parts["indices"]["classification"], "other")
        self.assertEqual(parts["sort"]["reason"], "missing")
        self.assertEqual(parts["finalize"]["reason"], "wide_margin")
        self.assertEqual(result["summary"]["geometry_dispatch"]["deformers"]["slow"], 1)
        self.assertEqual(result["summary"]["dispatch"]["geometry"]["slow"], 1)
        for key, value in (("geo_deformers_begin_qpc", start+211), ("geo_indices_end_qpc", start+250),
                           ("geo_deformers_cycles", 0), ("geo_indices_switches", 2), ("geo_indices_reasons", 0),
                           ("geo_deformers_error", 13), ("geometry_error", 13), ("geometry_margin_ticks", 21)):
            with self.subTest(key=key):
                altered = dict(row, **{"dispatch_" + key: value})
                bad = analyze([rows[0], altered])["frames"][0]["geometry_dispatch"]
                self.assertFalse(bad["deformers"]["valid"])
                self.assertFalse(bad["indices"]["valid"])

    def test_zero_length_geometry_piece_is_not_a_missing_phase(self):
        rows = [frame(0), frame(1)]
        row = rows[1]
        start = rows[0]["qpc"] + 100
        dispatch(row, "geometry", start, 2000, margin=15)
        dispatch(row, "geo_indices", start, 2000)
        dispatch(row, "geo_finalize", start+2005, 0)
        row["dispatch_geometry_cycles"] = 2*(2**62+1)
        parts = analyze(rows)["frames"][0]["geometry_dispatch"]
        self.assertTrue(parts["indices"]["valid"])
        self.assertEqual(parts["finalize"]["reason"], "wide_margin")
        self.assertEqual(parts["finalize"]["duration_ms"], 0)
        self.assertEqual(parts["deformers"]["reason"], "missing")
        self.assertNotIn("geometry_dispatch", analyze([frame(0), frame(1)])["summary"])

    def test_dispatch_rejects_stale_or_missing_stamps(self):
        rows = [frame(i) for i in range(3)]
        rows[1]["dispatch_ticks"] = 10
        self.assertNotIn("dispatch", analyze(rows)["summary"])
        row = rows[1]
        for key, bad in (("begin_qpc", rows[0]["qpc"]-1), ("end_qpc", row["qpc"]+1),
                         ("begin_qpc", row["present_qpc"]+1), ("end_qpc", row["presented_qpc"]-1),
                         ("margin_ticks", -1), ("margin_ticks", 15010), ("cycles", None),
                         ("error", 13), ("switches", -1), ("reasons", 2**64)):
            with self.subTest(key=key, bad=bad):
                dispatch(row, "present", row["present_qpc"] - 5, 15000)
                row["dispatch_present_" + key] = bad
                data = analyze(rows)
                sample = data["frames"][0]["dispatch"]["present"]
                self.assertFalse(sample["valid"])
                self.assertEqual(sample["classification"], "unavailable")
                self.assertEqual(data["summary"]["dispatch"]["present"]["switches"], {"count": 0})
        dispatch(row, "present", 0, 0, margin=0, error=232)
        self.assertEqual(analyze(rows)["frames"][0]["dispatch"]["present"]["reason"], "missing")

    def test_pre_driver_wait_split(self):
        rows = [frame(i, sample=i % 2 == 0) for i in range(5)]
        for prev, row, reason in zip(rows, rows[1:], ("timer", "message", "timeout", "none")):
            start = prev["qpc"]
            row.update(first_qpc=start + 10000, pre_wait_ticks=7000, pre_gpu_ticks=200,
                       peek_ticks=100, dispatch_ticks=300, eligibility_ticks=2000,
                       last_wait_reason=reason, last_wait_begin_qpc=start + 100,
                       last_wait_enter_qpc=start + 105, last_wait_return_qpc=start + 7100,
                       last_wait_delay_us=6500)
        rows[4].update(pre_wait_ticks=0, last_wait_begin_qpc=0, last_wait_enter_qpc=0, last_wait_return_qpc=0)
        result = analyze(rows)
        stats = result["summary"]["admission"]
        self.assertEqual(stats["timer_return_ms"]["count"], 1)
        self.assertEqual(stats["timer_return_ms"]["median"], .5)
        self.assertEqual(stats["timer_setup_ms"]["median"], .005)
        self.assertEqual(stats["return_to_driver_ms"]["median"], 2.9)
        self.assertEqual(stats["return_to_driver_ms"]["count"], 3)
        self.assertEqual(stats["other_ms"]["median"], .4)
        rows[1]["last_wait_return_qpc"] = rows[1]["first_qpc"] + 1
        rows[2]["dispatch_ticks"] = 10000
        self.assertEqual([r["admission"] for r in analyze(rows)["frames"][:2]], [None, None])
        self.assertNotIn("admission", analyze([frame(0), frame(1)])["summary"])

    def test_message_resume_crosses_present(self):
        rows = [frame(i) for i in range(4)]
        for prev, row in zip(rows, rows[1:]):
            row.update(first_qpc=prev["qpc"]+1000, last_wait_reason="none", pre_wait_ticks=0,
                       pre_gpu_ticks=0, peek_ticks=20, dispatch_ticks=50, eligibility_ticks=10)
        self.assertNotIn("message_resumes", analyze(rows)["summary"]["admission"])
        rows[1].update(dispatched=3, deadline_resumes=1, limit_resumes=1, resume_ticks=8400, peak_resume_ticks=8100)
        rows[2].update(dispatched=0, deadline_resumes=0, limit_resumes=0, resume_ticks=0, peak_resume_ticks=0)
        out = analyze(rows)
        stats = out["summary"]["admission"]["message_resumes"]
        self.assertEqual((stats["intervals"], stats["affected"], stats["dispatched"]), (2, 1, 3))
        self.assertEqual((stats["deadline"], stats["limit"]), (1, 1))
        self.assertEqual((stats["peak_ms"]["count"], stats["peak_ms"]["maximum"]), (1, 8.1))
        self.assertEqual(stats["total_ms"]["maximum"], 8.4)
        self.assertEqual(out["frames"][0]["admission"]["other_ms"], .92)
        for bad in (dict(dispatched=1), dict(deadline_resumes=-1), dict(peak_resume_ticks=4199),
                    dict(limit_resumes=0), dict(peak_resume_ticks=8500), dict(peak_resume_ticks="")):
            with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, "message resume"):
                analyze([rows[0], dict(rows[1], **bad)])
        rows[3]["limit_resumes"] = 0
        with self.assertRaisesRegex(ValueError, "message resume"):
            analyze(rows)

    def test_pre_driver_wake_sources(self):
        rows = [frame(i) for i in range(4)]
        for prev, row in zip(rows, rows[1:]):
            row.update(first_qpc=prev["qpc"]+1000, last_wait_reason="none",
                       pre_wait_ticks=0, pre_gpu_ticks=0, peek_ticks=20,
                       dispatch_ticks=50, eligibility_ticks=10)
        self.assertNotIn("wake_sources", analyze(rows)["summary"]["admission"])
        rows[1].update(pre_viewport_wakes=2, pre_coordinator_timers=1)
        rows[2].update(pre_viewport_wakes=0, pre_coordinator_timers=0)
        self.assertEqual(analyze(rows)["summary"]["admission"]["wake_sources"],
                         dict(intervals=2, viewport=2, coordinator_timer=1))
        rows[3]["pre_viewport_wakes"] = 0
        with self.assertRaisesRegex(ValueError, "wake source"):
            analyze(rows)
        rows[3]["pre_coordinator_timers"] = -1
        with self.assertRaisesRegex(ValueError, "wake source"):
            analyze(rows)

    def test_late_timer_excludes_setup_and_message_wakes(self):
        rows = [frame(i) for i in range(6)]
        for prev, row in zip(rows, rows[1:]):
            start = prev["qpc"]
            row.update(first_qpc=start + 10000, tick_lag_us=6000, pre_wait_ticks=9000,
                       pre_gpu_ticks=0, peek_ticks=0, dispatch_ticks=0, eligibility_ticks=0,
                       last_wait_reason="timer", last_wait_begin_qpc=start,
                       last_wait_enter_qpc=start + 1000, last_wait_return_qpc=start + 9000,
                       last_wait_delay_us=2000)
        rows[2]["last_wait_enter_qpc"] += 1000  # Exactly 5 ms after setup.
        rows[3]["last_wait_reason"] = "message"
        rows[4]["tick_lag_us"] = 5000
        rows[5]["last_wait_delay_us"] = 8500
        result = analyze(rows)
        self.assertEqual(result["summary"]["slow_late_timer_ms"]["count"], 1)
        self.assertEqual(result["summary"]["slow_late_timer_ms"]["median"], 6)
        self.assertEqual(result["summary"]["slow_late_timer_and_long"], 1)
        self.assertEqual(result["frames"][-1]["admission"]["timer_overrun_ms"], 0)

    def test_timer_overrun_and_driver_lag_are_distinct(self):
        rows = [frame(i) for i in range(5)]
        for prev, row in zip(rows, rows[1:]):
            start = prev["qpc"]
            row.update(first_qpc=start+12000, tick_lag_us=6500, pre_wait_ticks=9000,
                       pre_gpu_ticks=0, peek_ticks=0, dispatch_ticks=0, eligibility_ticks=0,
                       last_wait_reason="timer", last_wait_begin_qpc=start+30,
                       last_wait_enter_qpc=start+40, last_wait_return_qpc=start+8042,
                       last_wait_delay_us=3002)
            dispatch(row, "wait", start+35, 8002, switches=1, reasons=64)
        # 8.002 - 3.002 in floating point rounds above the strict 5 ms cutoff.
        rows[2].update(last_wait_delay_us=3001, tick_lag_us=4400)
        rows[3].update(last_wait_delay_us=2500, dispatch_wait_error=5)
        rows[4]["last_wait_reason"] = "message"
        result = analyze(rows)
        self.assertEqual(result["frames"][0]["admission"]["timer_overrun_ms"], 5)
        self.assertEqual(result["summary"]["slow_late_timer_ms"]["count"], 1)
        late = result["summary"]["admission"]["over_5ms"]
        self.assertEqual(late["count"], 2)
        self.assertEqual(late["slow"], 2)
        self.assertEqual(late["switch_classes"], {"other": 1, "unavailable": 1})
        self.assertEqual(late["setup_ms"]["maximum"], .01)
        self.assertEqual(late["return_to_driver_ms"]["median"], 3.958)

    def test_cpu_stages_stay_within_the_current_render_attempt(self):
        rows = [frame(i) for i in range(4)]
        for prev, row in zip(rows, rows[1:]):
            start = prev["qpc"]
            row.update(render_qpc=start+500, native_objects_qpc=start+600, native_carriers_qpc=start+1100,
                       skin_qpc=start+2000, skinned_qpc=start+8500, queue_qpc=start+9000)
        rows[2]["native_objects_qpc"] = rows[1]["native_objects_qpc"]
        rows[3]["skinned_qpc"] = rows[3]["queue_qpc"] + 1
        result = analyze(rows)
        cpu = result["summary"]["cpu_stages"]
        self.assertEqual(cpu["carriers_ms"]["count"], 2)
        self.assertEqual(cpu["carriers_ms"]["median"], .5)
        self.assertEqual(cpu["skin_submit_ms"]["count"], 2)
        self.assertEqual(cpu["skin_submit_ms"]["median"], 6.5)
        self.assertEqual(cpu["slow_with_submit_over_5ms"], 2)
        self.assertNotIn("cpu_stages", analyze([frame(0), frame(1)])["summary"])

    def test_relative_only_and_no_timestamps(self):
        rows = [frame(i) for i in range(4)]
        for row in rows:
            row.update(gpu_ms=6.25, skin_ms=.75, fence_before=4, fence_after=6, fence_submitted=5)
        data = analyze(rows)
        self.assertEqual(data["summary"]["attempts"], 0)
        self.assertEqual(data["summary"]["long_present_aligned"], 0)
        self.assertEqual(data["summary"]["gpu_ms"]["median"], 6.25)
        self.assertTrue(all(r["reason"] == "no_bracket" for r in data["frames"]))
        for row in rows:
            for key in list(row):
                if key.startswith("gpu_") and key not in ("gpu_ms", "gpu_valid"):
                    del row[key]
        data = analyze(rows)
        self.assertEqual(data["summary"]["long_present_crossed_fence"], 3)
        self.assertEqual(data["summary"]["skin_ms"]["median"], .75)
        self.assertTrue(all(r["reason"] == "no_clock_trace" for r in data["frames"]))
        for row in rows:
            row.update(gpu_valid=0, gpu_ms=0, skin_ms=0)
        data = analyze(rows)
        self.assertEqual(data["summary"]["gpu_ms"], {"count": 0})
        self.assertEqual(data["summary"]["interval_ms"]["median"], 30)
        for field in ("gpu_frequency", "gpu_calibration_qpc"):
            rows[1][field] = 123
            with self.assertRaisesRegex(ValueError, "partial GPU clock trace"):
                analyze(rows)
            del rows[1][field]
        for invalid in (float("nan"), float("inf"), -0.1):
            rows[1].update(gpu_valid=1, gpu_ms=invalid)
            with self.assertRaisesRegex(ValueError, "invalid gpu_ms"):
                analyze(rows)

    def test_large_counters_and_no_skin(self):
        rows = [frame(0, sample=True), frame(1, marker=1_001), frame(2, sample=True)]
        result = analyze(rows)
        f = result["frames"][0]
        self.assertEqual(f["gpu_draw_end_qpc"], CPU + 31_001)
        self.assertEqual(f["draw_end_minus_present_ms"], 1.001)
        self.assertEqual(f["draw_end_minus_return_ms"], -13.999)
        self.assertNotIn("gpu_skin_start_qpc", f)
        self.assertEqual(f["classification"], "during")
        self.assertEqual(result["summary"]["slow_and_long"], 2)
        self.assertEqual(result["calibrations"][1]["residual_ms"], 0)

    def test_present_tail_and_removed_fence(self):
        rows = [frame(i, sample=i in (0, 4), marker=mark)
                for i, mark in enumerate((0, -500, 5000, 20000, 1000))]
        for r in rows:
            r.update(fence_before=5, fence_after=6, fence_submitted=6)
        rows[2]["fence_after"] = 2**64 - 1
        rows[3]["fence_before"] = 6
        result = analyze(rows)
        self.assertEqual([r["present_after_marker_ms"] for r in result["frames"]], [15, 10, 0, 14])
        self.assertEqual([r["fence_crossed"] for r in result["frames"]], [True, None, False, True])
        self.assertEqual(result["summary"]["long_present_tail_over_5ms"], 3)
        self.assertEqual(result["summary"]["long_present_crossed_fence"], 2)
        with self.assertRaises(ValueError):
            analyze(rows, first=float("nan"))

    def test_adjacent_frames_use_calibrations_outside_half_open_window(self):
        rows = [frame(i, sample=i in (0, 4)) for i in range(5)]
        rows[2]["gpu_skin_start"] = GPU + 60_000_000
        rows[2]["gpu_skin_end"] = GPU + 61_000_000
        f, g = analyze(rows, first=.03, end=.12)["frames"]
        self.assertEqual((f["serial"], g["serial"]), (3, 4))
        self.assertEqual((f["left_serial"], f["right_serial"]), (1, 5))
        self.assertEqual((f["interval_ms"], f["gpu_skin_end_qpc"]), (30, CPU + 61_000))
        rows[2]["seconds"] = 10
        self.assertFalse(analyze(rows, first=.03, end=.12)["frames"])

    def test_marker_may_follow_its_own_calibration(self):
        rows = [frame(0, sample=True), frame(1, marker=-100),
                frame(2, sample=True, marker=15_050), frame(3, marker=1),
                frame(4, sample=True, marker=14_999), frame(5)]
        result = analyze(rows)["frames"]
        self.assertEqual([f["classification"] for f in result],
                         ["before", "after", "uncertain", "uncertain", "invalid"])
        self.assertEqual(result[1]["left_serial"], 3)
        self.assertEqual(result[1]["gpu_draw_start_qpc"], CPU + 74_950)
        self.assertEqual(result[-1]["reason"], "no_bracket")

    def test_present_results_separate_transitions_and_cycle_deltas(self):
        rows = [frame(i, sample=i % 3 == 0) for i in range(7)]
        for i, row in enumerate(rows):
            row.update(present_hr=0 if i < 2 or i >= 5 else 0x087A0001, present_flags=8,
                       present_cycles=GPU, done_cycles=GPU+31, fence_after=7,
                       fence_before=6, fence_submitted=7)
        rows[4]["done_cycles"] = GPU-1
        rows[5]["present_flags"] = 1  # A successful probe is not a presentation.
        result = analyze(rows)
        groups = result["summary"]["by_present_result"]
        self.assertEqual({name: s["intervals"] for name, s in groups.items()},
                         {"ok": 1, "occluded": 2, "transition": 3})
        self.assertEqual(groups["occluded"]["long_present_crossed_fence"], 2)
        self.assertEqual(groups["occluded"]["long_present_tail_over_5ms"], 2)
        self.assertEqual(groups["occluded"]["thread_cycles"]["count"], 1)
        self.assertEqual(groups["occluded"]["thread_cycles"]["median"], 31)
        self.assertEqual(groups["occluded"]["interval_ms"]["p95"], 30)
        self.assertEqual(result["frames"][4]["present_result"], "test")
        self.assertIsNone(result["frames"][3]["present_thread_cycles"])

    def test_counter_samples_remain_distinct_from_queue_time(self):
        rows = [frame(i, sample=True) for i in range(3)]
        r = rows[1]
        r.update(dxgi_generation=1, present_hr=0)
        for side, base, count in (("before", r["present_qpc"] - 5, 42), ("after", r["presented_qpc"], 43)):
            r.update((f"dxgi_{side}_{k}", v) for k, v in dict(
                begin_qpc=base, end_qpc=base+5, count_hr=0, stats_hr=0,
                submitted=count, displayed=41, refresh=120).items())

        def sample(**changes):
            return analyze([rows[0], {**r, **changes}, rows[2]])["frames"][0]["dxgi"]

        q = sample()
        self.assertEqual((q["before"]["count_gap"], q["after"]["count_gap"], q["displayed_delta"]), (1, 2, 0))
        self.assertAlmostEqual(q["query_ms"], .010)
        self.assertEqual(sample(dxgi_after_displayed=43, dxgi_after_refresh=122)["displayed_delta"], 2)
        for reason, changes in [
                ("no_sample", dict(dxgi_generation=0)),
                ("generation", dict(dxgi_generation=2)),
                ("not_presented", dict(present_hr=0x087a0001)),
                ("not_presented", dict(present_flags=1)),
                ("query_failure", dict(dxgi_before_stats_hr=-2005270526)),
                ("query_failure", dict(dxgi_after_count_hr=1)),
                ("discontinuity", dict(dxgi_after_submitted=0)),
                ("discontinuity", dict(dxgi_after_displayed=40)),
                ("discontinuity", dict(dxgi_before_displayed=0)),
                ("discontinuity", dict(dxgi_after_refresh=119)),
                ("bounds", dict(dxgi_before_end_qpc=r["present_qpc"]+1)),
                ("bounds", dict(dxgi_after_end_qpc=r["qpc"]+1))]:
            with self.subTest(changes=changes):
                bad = sample(**changes)
                self.assertEqual(bad["reason"], reason)
                self.assertIsNone(bad["displayed_delta"])
                self.assertNotIn("count_gap", bad["before"])
        with self.assertRaises(ValueError):
            sample(dxgi_before_submitted=-1)
        summary = analyze(rows)["summary"]["dxgi"]
        self.assertEqual((summary["observed"], summary["valid"]), (1, 1))
        self.assertNotIn("dxgi", analyze([frame(0), frame(1)])["summary"])

    def test_current_submission_includes_overlap_and_rejects_unbracketed_markers(self):
        rows = [frame(i, sample=i % 2 == 0, marker=-400) for i in range(5)]
        for r in rows:
            r["native_executed_qpc"] = r["present_qpc"] - 200
        rows[2]["native_executed_qpc"] = rows[2]["present_qpc"] + 1
        result = analyze(rows)
        self.assertEqual([f["execute_to_draw_ms"] for f in result["frames"]], [-.3, None, -.3, -.3])
        self.assertEqual(result["summary"]["long_present_execute_to_draw_ms"]["count"], 3)
        self.assertEqual(result["summary"]["long_present_after_marker_ms"]["p99"], 15)
        rows[-1]["gpu_calibration_attempted"] = 0
        self.assertIsNone(analyze(rows)["frames"][-1]["execute_to_draw_ms"])

    def test_late_submission_uses_previous_draw_start_and_its_own_guard(self):
        rows = [frame(i, sample=i % 2 == 0) for i in range(5)]
        for r in rows:
            r["native_executed_qpc"] = r["present_qpc"] - 2_000
        rows[2]["native_executed_qpc"] = rows[2]["present_qpc"] - 101
        rows[3]["native_executed_qpc"] = 0
        result = analyze(rows)
        self.assertEqual([f["previous_execute_to_draw_ms"] for f in result["frames"]],
                         [None, 6.9, 5.001, None])
        self.assertEqual(result["summary"]["slow_previous_draw_late_over_5ms"], 1)
        rows[2]["dx12_serial"] += 1
        self.assertIsNone(analyze(rows)["frames"][1]["previous_execute_to_draw_ms"])

    def test_intermediate_fence_must_precede_the_previous_present(self):
        rows = [frame(i, sample=i % 2 == 0, marker=7_100) for i in range(5)]
        for i, r in enumerate(rows):
            target = 2**61 + 2*i
            r.update(native_executed_qpc=r["present_qpc"] - 50,
                     fence_before=target-1, fence_submitted=target, fence_after=target-1)
        rows[2]["gpu_draw_start"] = rows[2]["gpu_draw_end"] - 2_099_000
        rows[3]["fence_before"] -= 1  # Only complete after Present.
        result = analyze(rows)
        self.assertEqual([f["previous_present_to_draw_after_fence_ms"] for f in result["frames"]],
                         [None, 7, 5.001, None])
        self.assertEqual(result["summary"]["slow_previous_draw_after_fence_over_5ms"], 1)
        self.assertEqual(result["summary"]["slow_previous_present_to_draw_after_fence_ms"]["count"], 2)
        for index, override in ((0, dict(fence_submitted=rows[1]["fence_before"])),
                                (0, dict(gpu_generation=2)), (0, dict(dx12_serial=0)),
                                (1, dict(fence_after=2**64-1)), (1, dict(fence_after=1)),
                                (1, dict(fence_before=rows[1]["fence_submitted"],
                                         fence_after=rows[1]["fence_submitted"])),
                                (1, dict(native_executed_qpc=rows[0]["qpc"] - 1)),
                                (1, dict(native_executed_qpc=0))):
            with self.subTest(index=index, override=override):
                altered = list(rows)
                altered[index] = dict(rows[index], **override)
                self.assertIsNone(analyze(altered)["frames"][1]["previous_present_to_draw_after_fence_ms"])

    def test_driver_delay_uses_first_tick_and_excludes_stale_stamps(self):
        rows = [frame(i, sample=i % 2 == 0) for i in range(5)]
        rows[1].update(first_qpc=CPU+26_020, tick_lag_us=4_000, tick_us=100, deadline_us=80, ticks=2)
        rows[2].update(first_qpc=CPU+59_000, tick_lag_us=-2_000)
        rows[3].update(first_qpc=rows[2]["qpc"]-1, tick_lag_us=99_000)
        rows[4].update(first_qpc=rows[4]["present_qpc"]+1, tick_lag_us=99_000)
        result = analyze(rows)
        self.assertEqual([r["tick_lag_ms"] for r in result["frames"]], [4, -2, None, None])
        group = result["summary"]["by_present_result"]["unknown"]
        self.assertEqual(group["slow_tick_lag_ms"]["median"], 1)
        self.assertEqual(group["slow_before_driver_ms"]["maximum"], 13.98)
        self.assertEqual(group["before_driver_ms"]["count"], 2)

    def test_configured_threshold_requires_a_strict_excess(self):
        rows = [frame(i, sample=i % 2 == 0) for i in range(3)]
        rows[1]["presented_qpc"] = rows[1]["present_qpc"] + 8_000
        rows[2]["presented_qpc"] = rows[2]["present_qpc"] + 8_001
        self.assertEqual(analyze(rows)["summary"]["long_present"], 0)
        result = analyze(rows, long_present_ms=8)["summary"]
        self.assertEqual(result["long_present"], 1)
        self.assertEqual(result["by_present_result"]["unknown"]["long_present"], 1)
        for limit in (0, -1, float("inf"), float("nan")):
            with self.assertRaises(ValueError):
                analyze(rows, long_present_ms=limit)

    def test_unknown_or_failed_presents_cannot_be_ok(self):
        rows = [frame(i, sample=i % 2 == 0) for i in range(5)]
        for r in rows[2:]:
            r.update(present_hr=-2005270518, present_flags=8)
        groups = analyze(rows)["summary"]["by_present_result"]
        self.assertEqual(groups["unknown"]["intervals"], 1)
        self.assertEqual(groups["transition"]["intervals"], 1)
        self.assertEqual(groups["0x887a000a"]["intervals"], 2)
        self.assertEqual(groups["unknown"]["thread_cycles"], {"count": 0})
        self.assertNotIn("ok", groups)
        rows[3]["present_hr"] = 2**32
        with self.assertRaises(ValueError):
            analyze(rows)

    def test_bad_probes_break_the_series(self):
        for key, delta in (("gpu_calibration_hr", -1), ("gpu_calibration_qpc", 100),
                           ("gpu_calibration_tick", -60_000_000),
                           ("gpu_calibration_tick", 1_000_000),
                           ("gpu_calibration_end_qpc", 1_000)):
            with self.subTest(key=key, delta=delta):
                rows = [frame(i, sample=i % 2 == 0) for i in range(7)]
                rows[2][key] += delta
                result = analyze(rows)["frames"]
                self.assertFalse(result[0]["valid"])
                self.assertFalse(result[2]["valid"])
                self.assertTrue(result[4]["valid"])

    def test_generation_frequency_and_marker_reset(self):
        for key in ("gpu_frequency", "gpu_generation", "qpc_frequency", "dx12_serial",
                    "gpu_draw_start"):
            with self.subTest(key=key):
                rows = [frame(i, sample=i % 4 == 0) for i in range(5)]
                rows[2][key] = 2
                self.assertFalse(any(f["valid"] for f in analyze(rows)["frames"]))

    def test_partial_skin_or_unresolved_query_is_invalid(self):
        rows = [frame(0, sample=True), frame(1), frame(2), frame(3, sample=True)]
        rows[1]["gpu_skin_end"] = rows[1]["gpu_draw_start"]
        rows[2]["gpu_valid"] = 0
        self.assertEqual([f["valid"] for f in analyze(rows)["frames"]], [False, False, True])


if __name__ == "__main__":
    unittest.main()
