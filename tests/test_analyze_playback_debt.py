import unittest

from analyze_playback_debt import analyze


def frame(i, *, steps=1, debt_in=0, debt_out=0, skips=0, **changes):
    # Use counters above the exact integer range of double.
    now = 2**60 + 30 * i
    row = dict(seconds=i, dx12_serial=i, presented=i, ticks=1, qpc=now, qpc_frequency=1000,
               first_qpc=now-29, render_qpc=now-26, present_qpc=now-22, presented_qpc=now-1,
               gpu_wait_ticks=0, physics_executed=steps, physics_dropped=skips, debt_drops=skips,
               prediction_drops=0, deadline_drops=0, step_limit_drops=0, live_extension_drops=0,
               fixed_budget_ms=10, fixed_spent_ms=10+debt_out if steps else 0,
               debt_in_ms=debt_in, debt_out_ms=debt_out, covered=int(not skips))
    row.update(changes)
    return {k: str(v) for k, v in row.items()}


def sequence():
    return [frame(1, steps=3, debt_out=31), frame(2, steps=0, debt_in=31, debt_out=21, skips=4),
            frame(3, steps=0, debt_in=21, debt_out=11, skips=1),
            frame(4, steps=0, debt_in=11, debt_out=1, skips=1), frame(5, debt_in=1)]


def profiled(i, *, duration=11000, steps=1, **changes):
    now = 2**60 + 30000 * i
    values = dict(qpc=now, qpc_frequency=1000000, first_qpc=now-29000, fixed_qpc=now-28000,
                  advanced_qpc=now-6000, render_qpc=now-5000, present_qpc=now-2000,
                  presented_qpc=now-1000, world_qpc=now-5500, fixed_detail_valid=1,
                  world_calls=steps, fixed_world_ticks=duration * steps, fixed_world_cycles=100 * steps,
                  longest_world_call=steps, longest_world_begin_qpc=now-27000,
                  longest_world_end_qpc=now-27000+duration, longest_world_margin_ticks=2,
                  longest_world_thread_cycles=100, longest_world_process_cycles=180,
                  longest_world_process_valid=1, longest_world_single_cpu=1, longest_world_profile_error=0,
                  longest_world_switches=2, longest_world_wait_reasons=2**63+3)
    values.update(changes)
    return frame(i, steps=steps, **values)


class PlaybackDebtTests(unittest.TestCase):
    def test_present_percentile_and_signed_phase_changes(self):
        rows = [frame(i, present_hr=0) for i in range(1, 22)]
        # Move the last start by 2 ticks, its Present by 1 and completion by 3.
        for key, offset in (("first_qpc", 2), ("presented_qpc", 1), ("qpc", 3)):
            rows[-1][key] = str(int(rows[-1][key]) + offset)
        summary = analyze(rows, slow_ms=40)["summary"]
        self.assertEqual(summary["slow"], 0)
        self.assertEqual(summary["present_intervals"], 20)
        self.assertEqual(summary["present_interval_p95_ms"], 30)
        tail = summary["slowest_5pct"]
        self.assertEqual((tail["samples"], tail["comparable"], tail["detailed"]), (1, 1, 0))
        self.assertEqual(tail["mean_ms"], dict(interval_ms=33, start_interval_ms=32,
            driver_delta_ms=-2, record_delta_ms=0, present_delta_ms=1, finish_delta_ms=2))
        self.assertEqual(analyze(rows, first=2)["summary"]["present_interval_p95_ms"], 33)

    def test_present_coverage_and_gaps(self):
        rows = [frame(1), frame(2, present_hr=0), frame(3, present_hr=0x087A0001),
                frame(4, present_hr=0), frame(6, present_hr=0)]
        summary = analyze(rows)["summary"]
        self.assertEqual(summary["present_intervals"], 0)
        self.assertIsNone(summary["present_interval_p95_ms"])
        for key, value in (("ticks", 2), ("first_qpc", 0), ("render_qpc", 1)):
            rows = [frame(1, present_hr=0, **{key: value}), frame(2, present_hr=0)]
            summary = analyze(rows)["summary"]
            self.assertEqual(summary["present_interval_p95_ms"], 30)
            self.assertEqual(summary["slowest_5pct"], dict(samples=1, comparable=0, detailed=0))

    def test_tail_world_and_render_exclude_deformer(self):
        def measured(i, world, end, queue):
            now = 2**60 + 30000 * i
            return profiled(i, duration=world, present_hr=0, skinned_qpc=now-4900,
                            dispatch_geo_deformers_begin_qpc=now-4800,
                            dispatch_geo_deformers_end_qpc=now-end, queue_qpc=now-queue)
        rows = [measured(1, 1000, 4700, 4000), measured(2, 2000, 4200, 3000)]
        tail = analyze(rows)["summary"]["slowest_5pct"]
        self.assertEqual((tail["detailed"], tail["both_increased"]), (1, 1))
        self.assertEqual(tail["world_delta_ms"], 1)
        self.assertEqual(tail["record_after_skin_delta_ms"], .5)
        rows[0]["dispatch_geo_deformers_end_qpc"] = rows[0]["present_qpc"]
        tail = analyze(rows)["summary"]["slowest_5pct"]
        self.assertEqual((tail["comparable"], tail["detailed"]), (1, 0))

    def test_long_present_links_to_short_following_pass(self):
        flags = dict(present_hr=0, present_flags=8)
        previous = profiled(1, duration=500, fixed_spent_ms=1.2, longest_world_end_qpc=2**60 + 3500,
                            advanced_qpc=2**60 + 3800, render_qpc=2**60 + 3900,
                            present_qpc=2**60 + 4000, presented_qpc=2**60 + 29500, **flags)
        row = profiled(2, steps=3, duration=2000, fixed_spent_ms=9.0983, covered=0,
                       physics_dropped=2, prediction_drops=2, stop_remaining_ms=.9019,
                       stop_step_ms=2.6264, stop_ema_ms=2.049856808, stop_prediction_ms=2.6264,
                       ema_only_drops=0, extra_steps=2, extra_step_total_ms=5.2805, **flags)
        row.update(qpc=str(2**60+50000), render_qpc=str(2**60+45000), advanced_qpc=str(2**60+43000),
                   present_qpc=str(2**60+46000), presented_qpc=str(2**60+49000))
        result = analyze([previous, row])
        self.assertEqual(result["summary"]["slow"], 0)
        event, = result["after_long_present"]
        self.assertEqual((event["previous_serial"], event["serial"], event["present_ms"]), (1, 2, 25.5))
        self.assertEqual((event["steps"], event["drops"], event["causes"]["prediction_drops"]), (3, 2, 2))
        self.assertEqual((event["covered"], event["budget_ms"], event["world_ms"]), (False, 10, 6))
        self.assertAlmostEqual(event["first_decision_ms"], 3.8176)
        for key, value in (("extra_steps", 3), ("extra_step_total_ms", 11), ("extra_step_total_ms", "")):
            changed = analyze([previous, dict(row, **{key: value})])["after_long_present"][0]
            self.assertNotIn("first_decision_ms", changed)
        mixed, = analyze([previous, dict(row, ticks=2)])["after_long_present"]
        self.assertEqual(mixed["drops"], 2)
        self.assertNotIn("stop_prediction_ms", mixed)
        self.assertNotIn("first_decision_ms", mixed)

    def test_prediction_only_and_expired_budget_after_present(self):
        a = frame(1, present_hr=0, present_flags=0)
        b = frame(2, present_hr=0, present_flags=0, fixed_spent_ms=4.9, stop_step_ms=4.8,
                  stop_ema_ms=6, stop_prediction_ms=6, stop_remaining_ms=5.1, physics_dropped=1,
                  prediction_drops=1, ema_only_drops=1, extra_steps=0, extra_step_total_ms=0)
        event, = analyze([a, b], slow_ms=20)["after_long_present"]
        self.assertEqual(event["ema_only_drops"], 1)
        self.assertAlmostEqual(event["first_decision_ms"], 4.9)
        for changes in (dict(ema_only_drops=0), dict(physics_dropped=2, prediction_drops=2),
                        dict(ema_only_drops=0, prediction_drops=0, step_limit_drops=1)):
            inconsistent, = analyze([a, dict(b, **changes)], slow_ms=20)["after_long_present"]
            self.assertNotIn("first_decision_ms", inconsistent)
        b.update(fixed_spent_ms=11.1, stop_step_ms=11, stop_prediction_ms=11, stop_remaining_ms=-1,
                 deadline_drops=1, prediction_drops=0, ema_only_drops=0)
        event, = analyze([a, b], slow_ms=20)["after_long_present"]
        self.assertEqual(event["first_decision_ms"], 11)
        b["stop_remaining_ms"] = "NaN"
        self.assertNotIn("first_decision_ms", analyze([a, b], slow_ms=20)["after_long_present"][0])

    def test_present_recovery_requires_adjacent_matching_calls(self):
        a, b = [frame(i, present_hr=0x087A0001, present_flags=0, stop_remaining_ms=0, stop_step_ms=0,
                      stop_ema_ms=0, stop_prediction_ms=0, ema_only_drops=0, extra_steps=0,
                      extra_step_total_ms=0) for i in (1, 2)]
        result = analyze([a, b], slow_ms=20)
        self.assertEqual(result["summary"]["after_long_present"], {"occluded": 1})
        event, = result["after_long_present"]
        self.assertNotIn("stop_remaining_ms", event)
        self.assertNotIn("first_decision_ms", event)
        self.assertFalse(analyze([a, b], slow_ms=21)["after_long_present"])
        self.assertFalse(analyze([a, b], slow_ms=20, first=2)["after_long_present"])
        for key, value in (("present_hr", 0), ("present_hr", -1), ("present_hr", ""), ("present_flags", 1),
                           ("presented", 3), ("qpc_frequency", 2000), ("first_qpc", 1), ("covered", 2)):
            with self.subTest(key=key):
                altered = dict(b, **{key: value})
                self.assertFalse(analyze([a, altered], slow_ms=20)["after_long_present"])
        for source in (frame(1), dict(a, present_flags=1), dict(a, render_qpc=0), dict(a, presented_qpc=2**61)):
            self.assertFalse(analyze([source, b], slow_ms=20)["after_long_present"])

    def test_multiple_skips_per_payment_and_exclusive_causes(self):
        data = sequence() + [frame(6, physics_dropped=3, prediction_drops=2,
                                   ema_only_drops=2, live_extension_drops=1)]
        result = analyze(data)
        window, = result["debt_windows"]
        self.assertEqual(window["source"]["steps"], 3)
        self.assertTrue(window["source"]["covered"])
        self.assertEqual([p["drops"] for p in window["payments"]], [4, 1, 1])
        self.assertEqual(result["summary"]["linked_debt_drops"], 6)
        self.assertEqual(result["summary"]["drops"], 9)
        self.assertEqual(result["world_median_by_steps"], {})
        self.assertNotIn("longest_world_stats", result)
        self.assertNotIn("longest_world", window["source"])

    def test_longest_world_per_row_is_distinct_from_total_and_links_to_source(self):
        result = analyze([profiled(1, duration=10000), profiled(2, steps=2, debt_out=12),
                          profiled(3, steps=0, debt_in=12, debt_out=2, skips=1)])
        stats = result["longest_world_stats"]
        self.assertEqual((stats["rows"], stats["median_ms"], stats["max_ms"]), (2, 10.5, 11))
        self.assertEqual(stats["with_switches"], 2)
        event, = result["longest_world_events"]
        self.assertEqual((event["serial"], event["call"], event["duration_ms"]), (2, 2, 11))
        self.assertEqual((event["process_minus_thread_cycles"], event["wait_reasons"]), (80, 2**63+3))
        self.assertEqual(result["world_median_by_steps"]["2"]["world_ms"], 22)
        window, = result["debt_windows"]
        peak = window["source"]["longest_world"]
        self.assertEqual(window["source"]["world_ms"], 22)
        self.assertEqual(peak, result["slow_intervals"][0]["longest_world"])
        self.assertNotIn("longest_world", result["slow_intervals"][1])
        self.assertEqual(peak["begin_qpc"], 2**60 + 33000)
        self.assertEqual(peak["issues"], [])

    def test_unavailable_counters_are_not_observed_zeros(self):
        report = analyze([profiled(1, longest_world_profile_error=5, longest_world_switches=0),
                          profiled(2, longest_world_process_valid=0, longest_world_switches=0,
                                   longest_world_wait_reasons=0)])
        a, b = report["longest_world_events"]
        self.assertIsNone(a["switches"])
        self.assertIsNone(a["wait_reasons"])
        self.assertEqual(a["process_minus_thread_cycles"], 80)
        self.assertEqual(b["switches"], 0)
        self.assertIsNone(b["process_cycles"])
        self.assertIsNone(b["process_minus_thread_cycles"])
        stats = report["longest_world_stats"]
        self.assertEqual((stats["profiled"], stats["with_switches"], stats["comparable_cycles"]), (1, 0, 1))
        self.assertEqual(stats["profile_errors"], {5: 1})

    def test_dispatch_only_and_process_measurements_have_independent_validity(self):
        report = analyze([profiled(1, longest_world_process_requested=0, longest_world_process_valid=0,
                                   longest_world_process_cycles=0),
                          profiled(2, longest_world_process_requested=1, longest_world_process_valid=0),
                          profiled(3, longest_world_process_requested=1, longest_world_margin_ticks=400),
                          profiled(4, longest_world_process_requested=1, longest_world_margin_ticks=100)])
        light, failed, wide, narrow = report["longest_world_events"]
        self.assertEqual(light["issues"], [])
        self.assertEqual((light["switches"], light["wait_reasons"]), (2, 2**63+3))
        self.assertIsNone(light["process_minus_thread_cycles"])
        self.assertEqual(failed["issues"], ["process_unavailable"])
        self.assertFalse(wide["narrow"])
        self.assertEqual(wide["switches"], 2)
        self.assertTrue(narrow["narrow"])
        self.assertEqual(narrow["process_minus_thread_cycles"], 80)
        stats = report["longest_world_stats"]
        self.assertEqual((stats["profiled"], stats["narrow_profiled"], stats["narrow_with_switches"]), (4, 3, 3))
        self.assertEqual((stats["process_samples"], stats["comparable_cycles"]), (2, 1))
        self.assertAlmostEqual(stats["median_margin_ms"], 0.051)
        self.assertEqual(stats["p95_margin_ms"], 0.4)

    def test_reject_uncertain_cycle_differences_without_losing_duration(self):
        cases = [(dict(longest_world_single_cpu=0), "not_single_cpu"),
                 (dict(longest_world_process_cycles=99), "process_below_thread"),
                 (dict(longest_world_margin_ticks=101), "large_margin"),
                 (dict(longest_world_thread_cycles=105), "thread_exceeds_total"),
                 (dict(longest_world_process_cycles="unknown"), "invalid_process_cycles")]
        for changes, issue in cases:
            with self.subTest(changes=changes):
                event, = analyze([profiled(1, **changes)])["longest_world_events"]
                self.assertEqual(event["duration_ms"], 11)
                self.assertIn(issue, event["issues"])
                self.assertIsNone(event["process_minus_thread_cycles"])
        report = analyze([profiled(1, duration=1000, longest_world_margin_ticks=51)])
        self.assertEqual(report["longest_world_stats"]["issues"], {"large_margin": 1})

    def test_partial_world_details_and_invalid_bounds(self):
        partial = profiled(1)
        del partial["longest_world_wait_reasons"]
        rows = [partial, profiled(2, longest_world_call=2), profiled(3, fixed_world_ticks=10999),
                profiled(4, longest_world_begin_qpc=""), profiled(5, longest_world_end_qpc=2**60),
                profiled(6, fixed_detail_valid=0), profiled(7, ticks=2), profiled(8, world_calls=4)]
        result = analyze(rows)
        self.assertEqual(result["world_median_by_steps"]["1"]["rows"], 5)
        self.assertEqual(result["longest_world_stats"]["issues"], {
            "missing_wait_reasons": 1, "invalid_call": 1, "invalid_interval": 2, "missing_begin_qpc": 1})
        event, = result["longest_world_events"]
        self.assertIsNone(event["wait_reasons"])
        self.assertEqual(result["longest_world_stats"]["profiled"], 0)
        self.assertIsNone(analyze(rows, first=2)["longest_world_stats"]["median_ms"])

    def test_half_open_window_does_not_borrow_an_origin(self):
        result = analyze(sequence(), first=2, end=4)
        self.assertEqual(result["summary"]["intervals"], 1)
        self.assertEqual(result["summary"]["uncertain_debt_drops"], 5)
        window, = result["debt_windows"]
        self.assertIsNone(window["source"])
        self.assertEqual(window["issues"], ["left_truncated", "right_truncated"])
        self.assertEqual(analyze(sequence(), end=2)["debt_windows"][0]["issues"], ["right_truncated"])

    def test_gap_and_debt_reset_do_not_join_windows(self):
        data = sequence()
        for rows, reason in [(data[:2] + data[3:], "presentation_gap"),
                             ([frame(1, debt_out=30)] + data[1:], "debt_discontinuity")]:
            result = analyze(rows)
            self.assertTrue(all(reason in w["issues"] for w in result["debt_windows"]))
            self.assertEqual(result["summary"]["linked_debt_drops"], 0)
            self.assertEqual(sum(w["drops"] for w in result["debt_windows"]),
                             result["summary"]["causes"]["debt_drops"])

    def test_mixed_driver_rows_are_uncertain(self):
        data = sequence()
        data[1]["ticks"] = "2"
        result = analyze(data)
        self.assertEqual(result["summary"]["uncertain_debt_drops"], 6)
        self.assertIn("ambiguous_payment", result["debt_windows"][0]["issues"])
        self.assertEqual(result["summary"]["longest_phase"], {"uncertain": 1, "present": 3})

    def test_world_medians_only_compare_like_step_counts(self):
        def timed(i, steps, ticks, calls, cycles):
            return frame(i, steps=steps, fixed_detail_valid=1, world_calls=calls,
                         fixed_world_ticks=ticks, fixed_world_cycles=cycles)
        rows = [timed(1, 1, 1, 1, 100), timed(2, 2, 4, 2, 200), timed(3, 1, 3, 1, 160),
                timed(4, 1, 11, 4, 900), timed(5, 1, 15, 1, 1000)]
        rows[-1]["fixed_detail_valid"] = "0"
        medians = analyze(rows)["world_median_by_steps"]
        self.assertEqual(medians["1"], dict(rows=2, world_ms=2, world_cycles=130))
        self.assertEqual(medians["2"], dict(rows=1, world_ms=4, world_cycles=200))

    def test_integer_timestamps_and_missing_markers(self):
        data = [frame(1), frame(2, dx12_serial=3, gpu_wait_ticks=2), frame(3, dx12_serial=4, first_qpc=0)]
        result = analyze(data)
        self.assertEqual(result["summary"]["slow_with_gpu_wait"], 1)
        first, second = result["slow_intervals"]
        self.assertEqual(first["phase_ms"]["present"], 21)
        self.assertEqual(second["longest"], "uncertain")
        self.assertEqual(analyze(data, slow_ms=30)["summary"]["slow"], 0)

    def test_invalid_inputs(self):
        duplicate = sequence()[1]
        for rows in ([], [duplicate, duplicate], [frame(1, physics_dropped=2)],
                     [frame(1, debt_out=float("nan"))]):
            with self.assertRaises(ValueError):
                analyze(rows)
        with self.assertRaises(ValueError):
            analyze(sequence(), first=4, end=4)


if __name__ == "__main__":
    unittest.main()
