"""Boundary and pairing tests for the offline UI-thread sampler."""
import unittest

from playback_wait_states import present_observations, timer_observations


class WaitStates(unittest.TestCase):
    def setUp(self):
        self.prior = dict(qpc=10, qpc_frequency=1000000)
        self.row = dict(last_wait_reason="timer", qpc_frequency=1000000, dx12_serial=4,
                        qpc=16000, first_qpc=15500, pre_timers=1, pre_waits=2,
                        last_wait_tid=21, last_wait_delay_us=3000, pre_wait_ticks=15000,
                        last_wait_begin_qpc=900, last_wait_arm_begin_qpc=980,
                        last_wait_arm_end_qpc=1000, last_wait_enter_qpc=1050,
                        last_wait_return_qpc=15000, dispatch_wait_begin_qpc=1010,
                        dispatch_wait_end_qpc=15050, dispatch_wait_error=0,
                        dispatch_wait_margin_ticks=5, dispatch_wait_switches=2,
                        dispatch_wait_reasons=64)

    @staticmethod
    def point(at, state=5, sw=3, reason=6, width=10):
        return dict(pid=12, tid=21, hz=1000000, before=at, after=at + width,
                    state=state, reason=reason, switches=sw)

    def observations(self, *samples):
        return list(timer_observations([self.prior, self.row], samples, 12, 21))

    def test_same_wait_across_requested_deadline(self):
        p = self.point
        obs, = self.observations(p(3000), p(6000), p(10500), p(11500, 1))
        self.assertEqual(obs["waiting_after_due_ms"], 6.5)
        self.assertEqual(obs["ready_span_ms"], 0)
        self.assertEqual(obs["overrun_ms"], 11)
        self.assertTrue(obs["late"])

    def test_same_ready_group_without_running(self):
        p = self.point
        obs, = self.observations(p(3000), p(4050, 7), p(8400, 1), p(12800, 3))
        self.assertEqual(obs["ready_span_ms"], 8.74)
        self.assertEqual(obs["waiting_after_due_ms"], 0)

    def test_no_credit_for_unobserved_or_different_wait(self):
        p = self.point
        for middle in (p(3800, 2), p(3800, 1), p(3800, reason=0),
                       p(4100, width=101), p(4100, sw=4)):
            with self.subTest(middle=middle):
                obs, = self.observations(p(3000), middle, p(7000))
                self.assertEqual(obs["waiting_after_due_ms"], 0)
        obs, = self.observations(p(3000), p(9000))
        self.assertEqual((obs["waiting_after_due_ms"], obs["gaps"]), (0, 1))

    def test_no_ready_span_across_reschedule_or_reblock(self):
        p = self.point
        for middle in (p(6400), p(6400, 2), p(6400, 1, sw=4)):
            obs, = self.observations(p(4100, 1), middle, p(8900, 1))
            self.assertEqual(obs["ready_span_ms"], 0)

    def test_wait_after_a_context_switch_is_separate(self):
        p = self.point
        obs, = self.observations(p(3000), p(4150, sw=4, reason=27), p(8000, sw=4, reason=27),
                                 p(11500, sw=4, reason=27), p(13000, 3, sw=4))
        self.assertEqual((obs["switched_wait_ms"], obs["switched_reason"]), (7.34, 27))
        self.assertEqual((obs["waiting_after_due_ms"], obs["ready_span_ms"]), (0, 0))

    def test_no_stitching_across_interruptions(self):
        p = self.point
        for middle in (p(6700, 2, sw=4), p(6700, 7, sw=4), p(6700, sw=4, reason=0),
                       p(6700, sw=4, width=101), p(6700, sw=5)):
            with self.subTest(middle=middle):
                obs, = self.observations(p(3000), p(4200, sw=4), middle, p(8800, sw=4))
                self.assertEqual((obs["switched_wait_ms"], obs["switched_reason"]), (0, None))

    def test_second_wait_needs_a_baseline_and_two_late_samples(self):
        p = self.point
        for points in ((p(4200, sw=4), p(6500, sw=4)),
                       (p(3000), p(3999, sw=4), p(7000, sw=4)),
                       (p(3000), p(4200, sw=4), p(10000, sw=4)),
                       (p(2000), p(8000, sw=4), p(10000, sw=4)),
                       (p(3000), p(4200), p(7000))):
            with self.subTest(points=points):
                obs, = self.observations(*points)
                self.assertEqual(obs["switched_wait_ms"], 0)

    def test_exclude_straddling_and_late_anchor(self):
        p = self.point
        obs, = self.observations(p(1040, width=20), p(3975), p(7000), p(14995))
        self.assertEqual((obs["samples"], obs["waiting_after_due_ms"]), (2, 0))

    def test_5ms_boundary_from_last_possible_arm(self):
        self.row["last_wait_return_qpc"] = 9000
        self.row["dispatch_wait_end_qpc"] = 9002
        obs, = self.observations(self.point(2000))
        self.assertFalse(obs["late"])
        self.row["last_wait_return_qpc"] += 1
        obs, = self.observations(self.point(2000))
        self.assertTrue(obs["late"])

    def test_dispatch_gating_and_message_wake(self):
        for key, value in [("dispatch_wait_margin_ticks", 101), ("dispatch_wait_error", 5),
                           ("dispatch_wait_begin_qpc", 990)]:
            old = self.row[key]
            self.row[key] = value
            obs, = self.observations(self.point(3000))
            self.assertTrue(obs["invalid_dispatch"])
            self.row[key] = old
        self.row["last_wait_reason"] = "message"
        self.assertEqual(self.observations(self.point(3000)), [])

    def test_reject_other_process_thread_clock_or_order(self):
        p = self.point
        for key in ("pid", "tid", "hz"):
            with self.assertRaises(ValueError):
                self.observations(p(3000), dict(p(4000), **{key: 123}))
        with self.assertRaises(ValueError):
            self.observations(p(4000), p(3000))
        for key in ("last_wait_tid", "first_qpc", "last_wait_arm_end_qpc", "pre_timers"):
            old = self.row[key]
            self.row[key] = 0
            with self.assertRaises(ValueError):
                self.observations(p(3000))
            self.row[key] = old


class PresentStates(unittest.TestCase):
    def setUp(self):
        self.frame = dict(serial=13, qpc_frequency=1_000_000, prior_qpc=100,
                          present_qpc=1000, presented_qpc=18000, qpc=18200,
                          valid=True, gpu_draw_end_qpc=3900, guard_ms=.1,
                          present_result="ok")

    def observe(self, *samples, **changes):
        result, = present_observations([dict(self.frame, **changes)], samples, 12, 21)
        return result

    def test_pair_with_calibrated_present_clock_frames(self):
        from analyze_present_clock import analyze

        rows = [dict(dx12_serial=i, seconds=i * .02, qpc_frequency=1_000_000,
                     qpc=t, present_qpc=t-13000, presented_qpc=t-1000, present_hr=0,
                     gpu_generation=1, gpu_frequency=1_000_000, gpu_valid=1,
                     gpu_skin_start=0, gpu_skin_end=0, gpu_draw_start=t-11000,
                     gpu_draw_end=t-10000, gpu_calibration_attempted=1, gpu_calibration_hr=0,
                     gpu_calibration_tick=t-500, gpu_calibration_qpc=t-500,
                     gpu_calibration_begin_qpc=t-505, gpu_calibration_end_qpc=t-495)
                for i, t in enumerate((20000, 40000), 1)]
        frames = analyze(rows)["frames"]
        p = WaitStates.point
        obs, = present_observations(frames, [p(28000), p(30001), p(32000)], 12, 21)
        self.assertEqual((obs["serial"], obs["present_result"]), (2, "ok"))
        self.assertEqual((obs["present"]["samples"], obs["tail"]["samples"]), (3, 1))

    def test_full_present_and_strict_tail_are_independent(self):
        p = WaitStates.point
        obs = self.observe(p(1000), p(3000, 2), p(3999), p(4200, 1), p(6600, 3),
                           p(8100, 7), p(10600, 5, reason=27), p(12500, 6),
                           p(14000, 2), p(17990, 5, reason=27))
        full, tail = obs["present"], obs["tail"]
        self.assertEqual((obs["serial"], obs["tail_status"]), (13, "aligned"))
        self.assertEqual((full["samples"], full["duration_ms"]), (10, 17))
        self.assertEqual(full["waiting_reasons"], {6: 2, 27: 2})
        self.assertEqual((tail["begin_qpc"], tail["end_qpc"]), (4001, 18000))
        self.assertEqual((tail["samples"], tail["rejected"]), (7, 1))
        self.assertEqual((tail["waiting"], tail["ready"], tail["running"], tail["other"]),
                         (2, 3, 1, 1))
        self.assertEqual(tail["waiting_reasons"], {27: 2})

    def test_strict_boundary_at_large_qpc_and_fractional_guard(self):
        p = WaitStates.point
        base = 2**55
        frame = {k: v + base for k, v in self.frame.items() if k.endswith("_qpc") or k == "qpc"}
        pts = (p(base+4000, width=0), p(base+4001, width=0))
        self.assertEqual(self.observe(*pts, **frame)["tail"]["samples"], 1)
        self.assertEqual(self.observe(*pts, **frame, guard_ms=.0999)["tail"]["samples"], 2)
        self.assertEqual(self.observe(*pts, **frame, guard_ms=.1001)["tail"]["samples"], 1)

    def test_straddling_and_wide_samples_leave_edge_and_internal_gaps(self):
        p = WaitStates.point
        obs = self.observe(p(995), p(6000, width=100), p(7500, width=101),
                           p(11101), p(17999))
        full = obs["present"]
        self.assertEqual((full["samples"], full["rejected"]), (2, 3))
        # Exactly 5 ms before the first valid sample, 5.001 ms between
        # queries, 6.889 ms after the last one.
        self.assertEqual((full["gaps"], full["max_gap_ms"]), (2, 6.889))
        blank = self.observe(p(20000))["tail"]
        self.assertEqual((blank["samples"], blank["gaps"]), (0, 1))
        self.assertEqual(blank["max_gap_ms"], blank["duration_ms"])

    def test_unaligned_clock_or_absent_tail_preserves_full_call(self):
        p = WaitStates.point(15000)
        unaligned = self.observe(p, valid=False, guard_ms=None, gpu_draw_end_qpc=None,
                                 present_result="occluded")
        self.assertEqual((unaligned["tail_status"], unaligned["tail"]), ("unaligned", None))
        self.assertEqual((unaligned["present_result"], unaligned["present"]["samples"]),
                         ("occluded", 1))
        for marker in (17900, 19000):
            end = self.observe(p, gpu_draw_end_qpc=marker)
            self.assertEqual((end["tail_status"], end["tail"]), ("empty", None))
        before = self.observe(p, gpu_draw_end_qpc=500)
        self.assertEqual(before["present"], before["tail"])

    def test_disjoint_calls_and_zero_length(self):
        p = WaitStates.point
        next_frame = dict(self.frame, serial=14, prior_qpc=18200, present_qpc=20500,
                          presented_qpc=20500, qpc=21000)
        a, b = present_observations([self.frame, next_frame],
                                    [p(17000), p(19000), p(20500, width=0)], 12, 21)
        self.assertEqual((a["present"]["samples"], b["present"]["samples"]), (1, 0))
        self.assertEqual((b["serial"], b["tail_status"]), (14, "empty"))

    def test_reject_wrong_owner_clock_and_bad_or_partial_data(self):
        p = WaitStates.point
        for key in ("pid", "tid", "hz", "before", "after", "state", "reason", "switches"):
            sample = p(1250)
            del sample[key]
            with self.subTest(missing=key), self.assertRaises(ValueError):
                self.observe(sample)
        for points in ((), (p(4000), p(3990)), (p(4000), p(4008)), (p(4000, width=-1),),
                       (p(4000, state=-1),), (p(4000), dict(p(8000), hz=42)),
                       (dict(p(2000), pid=17),), (dict(p(2000), tid=34),)):
            with self.subTest(points=points), self.assertRaises(ValueError):
                self.observe(*points)
        for changes in (dict(qpc_frequency=5), dict(guard_ms=None), dict(guard_ms=-1),
                        dict(guard_ms=float("nan")), dict(guard_ms=float("inf")),
                        dict(gpu_draw_end_qpc=None), dict(present_qpc=99),
                        dict(present_qpc=18100), dict(presented_qpc=18201)):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                self.observe(p(2000), **changes)
        with self.assertRaises(ValueError):
            present_observations([self.frame, self.frame], [p(2000)], 12, 21)


if __name__ == "__main__":
    unittest.main()
