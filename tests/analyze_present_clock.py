"""Align DX12 render markers with Present in an in-memory playback audit CSV."""
import argparse
from bisect import bisect_left, bisect_right
from collections import Counter
import csv
from itertools import combinations
import json
import math
from pathlib import Path
from statistics import median


MARKERS = ("gpu_skin_start", "gpu_skin_end", "gpu_draw_start", "gpu_draw_end")
FIELDS = ("dx12_serial", "qpc", "qpc_frequency", "present_qpc", "presented_qpc", "gpu_valid")
CLOCK_FIELDS = ("gpu_generation", "gpu_frequency", *MARKERS)
# Check phases in execution order. The ordinary audit and optional
# native stage stamps provide additional bounds when they are present.
DISPATCH_BOUNDS = {
    "wait": ("last_wait_begin_qpc", "last_wait_enter_qpc", "last_wait_return_qpc", "first_qpc"),
    "scene": ("driver_qpc", "scene_qpc", "world_qpc", "render_qpc"),
    "carriers": ("render_qpc", "native_objects_qpc", "native_carriers_qpc", "skin_qpc"),
    "geometry": ("skin_qpc", "skinned_qpc", "native_geometry_qpc", "queue_qpc"),
    "shadow": ("native_geometry_qpc", None, "native_shadow_qpc", "queue_qpc"),
    "present": ("queue_qpc", "present_qpc", "presented_qpc", "qpc"),
}
GEOMETRY_PIECES = ("indices", "bindings", "deformers", "restore", "sort", "finalize")
DISPATCH_PREFIXES = tuple("dispatch_" + name + "_" for name in DISPATCH_BOUNDS)
# WrQuantumEnd, WrDispatchInt, WrPreempted, WrDeferredPreempt.
SCHEDULER_MASK = (1 << 30) | (1 << 31) | (1 << 32) | (1 << 38)


def calibration(row, frame, limit):
    def read(name):
        return int(row["gpu_calibration_" + name])

    begin, end, cpu, gpu = map(read, ("begin_qpc", "end_qpc", "qpc", "tick"))
    hz = frame["qpc_frequency"]
    cost = (end - begin) * 1000 / hz if hz > 0 else None
    hr = read("hr")
    reason = None
    if hr != 0:
        reason = "calibration_failed"
    elif min(hz, frame["gpu_frequency"], frame["gpu_generation"], begin, gpu) <= 0:
        reason = "invalid_clock"
    elif not begin <= cpu <= end:
        reason = "outside_call"
    elif cost > limit:
        reason = "slow_calibration"
    return dict(serial=frame["serial"], gpu_generation=frame["gpu_generation"],
                gpu_frequency=frame["gpu_frequency"], qpc_frequency=hz, hr=hr,
                gpu_tick=gpu, qpc=cpu, begin_qpc=begin, end_qpc=end, cost_ms=cost,
                valid=reason is None, reason=reason, residual_ms=None, guard_ms=None)


def link(left, right, limit):
    """Test clock continuity using integer differences before unit conversion."""
    gpu_hz, hz = right["gpu_frequency"], right["qpc_frequency"]
    dg, dc = right["gpu_tick"] - left["gpu_tick"], right["qpc"] - left["qpc"]
    if dg <= 0 or dc <= 0:
        right["break_reason"] = "clock_reset"
        return False
    error = (dc * gpu_hz - dg * hz) * 1000 / (gpu_hz * hz)
    # A diagnostic guard, not a bound on driver or hardware clock accuracy.
    guard = max(left["cost_ms"], right["cost_ms"]) + abs(error) + 1000 / hz + 1000 / gpu_hz
    right.update(previous_serial=left["serial"], residual_ms=error, guard_ms=guard)
    if guard > limit:
        right["break_reason"] = "clock_disagreement"
        return False
    return True


def align(frame, samples):
    """Use a separate bracket for each marker, including a late draw end."""
    start, end = frame["present_qpc"], frame["presented_qpc"]
    frame.update(valid=False, classification="invalid", draw_end_minus_present_ms=None,
                 draw_end_minus_return_ms=None, present_after_marker_ms=None, guard_ms=None)
    if frame.get("reason"):
        return
    skin, skinned, draw, drawn = (frame[k] for k in MARKERS)
    if not frame["gpu_valid"] or not 0 < draw <= drawn or not (
            skin == skinned == 0 or 0 < skin <= skinned <= draw):
        frame["reason"] = "invalid_markers"
        return
    if not 0 < start <= end <= frame["qpc"]:
        frame["reason"] = "invalid_present"
        return
    for name in MARKERS:
        tick = frame[name]
        if not tick:
            continue
        i = max(1, bisect_left(samples, tick, key=lambda s: s["gpu_tick"]))
        if i >= len(samples) or tick < samples[i - 1]["gpu_tick"]:
            continue
        a, b = samples[i - 1], samples[i]
        span = b["gpu_tick"] - a["gpu_tick"]
        offset = (tick - a["gpu_tick"]) * (b["qpc"] - a["qpc"])
        # Retain integer precision even for GPU counters close to UINT64_MAX.
        frame[name + "_qpc"] = a["qpc"] + (offset + span // 2) // span
        if name in ("gpu_skin_start", "gpu_skin_end"):
            frame[name + "_guard_ms"] = b["guard_ms"]
        if name == "gpu_draw_start":
            frame["draw_start_guard_ms"] = b["guard_ms"]
        if name == "gpu_draw_end":
            frame.update(left_serial=a["serial"], right_serial=b["serial"], guard_ms=b["guard_ms"])
    if "gpu_draw_end_qpc" not in frame:
        frame["reason"] = "no_bracket"
        return
    delta = frame["gpu_draw_end_qpc"] - start
    before = delta * 1000 / frame["qpc_frequency"]
    after = (delta - (end - start)) * 1000 / frame["qpc_frequency"]
    if min(abs(before), abs(after)) <= frame["guard_ms"]:
        category = "uncertain"
    else:
        category = "before" if before < 0 else "after" if after > 0 else "during"
    # Only include the part inside Present. The final marker precedes
    # ResolveQueryData and the fence signal, so this is not GPU idle time.
    tail = min(frame["present_ms"], max(0.0, -after))
    frame.update(valid=True, classification=category, draw_end_minus_present_ms=before,
                 draw_end_minus_return_ms=after, present_after_marker_ms=tail)


def present_result(row):
    # S_OK says nothing about desktop visibility or scanout. Never turn
    # missing HRESULTs from earlier logs or successful probes into S_OK.
    if row.get("present_hr") in (None, ""):
        return "unknown"
    if int(row.get("present_flags") or 0) & 1:  # DXGI_PRESENT_TEST
        return "test"
    hr = int(row["present_hr"])
    if not -(2**31) <= hr < 2**32:
        raise ValueError("present_hr is outside the 32-bit HRESULT range")
    if hr == 0:
        return "ok"
    if hr == 0x087a0001:
        return "occluded"
    return f"0x{hr & 0xffffffff:08x}"


def distribution(values):
    data = sorted(x for x in values if x is not None)
    if not data:
        return {"count": 0}
    return dict(count=len(data), median=median(data), p95=data[math.ceil(len(data) * .95)-1],
                p99=data[math.ceil(len(data) * .99)-1], maximum=data[-1])


def switch_class(switches, reasons):
    # A bitmap reports the kinds of switches observed, never their durations.
    if not switches and not reasons:
        return "none"
    if not reasons or reasons.bit_count() > switches:
        return "unknown"
    if not (reasons & SCHEDULER_MASK):
        return "other"
    return "mixed" if reasons & ~SCHEDULER_MASK else "scheduler"


def dispatch_sample(row, frame, part, *, piece=False):
    sample = dict(valid=False, reason="missing", wide=False, error=None, classification="unavailable",
                  begin_qpc=None, end_qpc=None, duration_ms=None, margin_ms=None,
                  cycles=None, switches=None, reasons=None)
    prefix = "dispatch_" + part + "_"
    try:
        begin, end, margin, cycles, switches, reasons, error = (
            int(row[prefix + field]) for field in
            ("begin_qpc", "end_qpc", "margin_ticks", "cycles", "switches", "reasons", "error"))
        bounds = (None,) * 4 if piece else DISPATCH_BOUNDS[part]
        lo, left, right, hi = (int(row.get(k) or 0) if k else 0 for k in bounds)
    except (KeyError, TypeError, ValueError):
        return sample
    sample.update(error=error, begin_qpc=begin, end_qpc=end)
    if not begin and not end:
        return sample
    if error:
        sample["reason"] = "profile_error"
        return sample
    if not (0 <= cycles < 2**64 and 0 <= switches < 2**32 and 0 <= reasons < 2**64):
        sample["reason"] = "invalid_counter"
        return sample
    if (not 0 < frame["prior_qpc"] <= (lo or begin) <= begin or
            not begin <= (left or begin) <= (right or end) <= end or
            not end <= (hi or end) <= frame["qpc"] or not 0 <= margin <= end - begin or
            (not piece and margin == end - begin) or
            (part == "wait" and row.get("last_wait_reason") == "none")):
        sample["reason"] = "invalid_interval"
        return sample
    # Both dispatch reads lie inside the outer QPC stamps. Keep integer
    # differences through both strict boundary checks (0.1 ms and 5%).
    hz = frame["qpc_frequency"]
    ticks = end - begin - margin
    wide = not ticks or margin * 10_000 > hz or margin * 20 > ticks
    sample.update(duration_ms=ticks * 1000 / hz, margin_ms=margin * 1000 / hz, wide=wide,
                  cycles=cycles, switches=switches, reasons=reasons, valid=not wide,
                  reason="wide_margin" if wide else None)
    return sample


def dispatch_samples(row, frame):
    samples = {part: dispatch_sample(row, frame, part) for part in DISPATCH_BOUNDS
               if part != "carriers" or "dispatch_carriers_begin_qpc" in row}
    recorded = [s for s in samples.values() if s["duration_ms"] is not None]
    for earlier, later in combinations(recorded, 2):
        if earlier["end_qpc"] > later["begin_qpc"]:
            # Neither attribution is trustworthy when two phases overlap.
            for bad in (earlier, later):
                bad.update(valid=False, reason="phase_order")
    for sample in recorded:
        if sample["valid"]:
            sample["classification"] = switch_class(sample["switches"], sample["reasons"])
    return samples


def geometry_samples(row, frame, parent):
    """Adjacent pieces overlap by exactly one shared profiling read."""
    parts = {name: dispatch_sample(row, frame, "geo_" + name, piece=True) for name in GEOMETRY_PIECES}
    active = [s for s in parts.values() if s["begin_qpc"] or s["end_qpc"]]
    if not active:
        return parts
    good = (parent["duration_ms"] is not None and parent["reason"] != "phase_order" and
            all(s["duration_ms"] is not None for s in active) and
            parts["indices"]["begin_qpc"] == parent["begin_qpc"] and
            parts["finalize"]["end_qpc"] == parent["end_qpc"])
    if good:
        overlaps = [0] + [a["end_qpc"] - b["begin_qpc"] for a, b in zip(active, active[1:])] + [0]
        margins = [int(row["dispatch_geo_" + name + "_margin_ticks"]) for name, s in parts.items()
                   if s["duration_ms"] is not None]
        reasons = 0
        for s in active:
            reasons |= s["reasons"]
        good = (min(overlaps) >= 0 and
                all(m >= a + b for m, a, b in zip(margins, overlaps, overlaps[1:])) and
                sum(margins) - sum(overlaps) == int(row["dispatch_geometry_margin_ticks"]) and
                sum(s["cycles"] for s in active) == parent["cycles"] and
                sum(s["switches"] for s in active) % 2**32 == parent["switches"] and
                reasons == parent["reasons"])
    for s in active:
        if not good and s["duration_ms"] is not None:
            s.update(valid=False, reason="geometry_mismatch")
        if s["valid"]:
            s["classification"] = switch_class(s["switches"], s["reasons"])
    return parts


def dispatch_summary(frames, key="dispatch"):
    rows = [f[key] for f in frames if key in f]
    if not rows:
        return {}
    summary = {}
    for part in dict.fromkeys(name for row in rows for name in row):
        samples = [row[part] for row in rows if part in row]
        valid = [s for s in samples if s["valid"]]
        slow = [s for s in valid if s["duration_ms"] > 5]
        summary[part] = dict(
            valid=len(valid), unavailable=len(samples) - len(valid), wide=sum(s["wide"] for s in samples),
            issues=dict(Counter(s["reason"] for s in samples if not s["valid"])),
            duration_ms=distribution(s["duration_ms"] for s in valid),
            switches=distribution(s["switches"] for s in valid),
            classes=dict(Counter(s["classification"] for s in valid)),
            masks=dict(Counter(hex(s["reasons"]) for s in valid)), slow=len(slow),
            slow_classes=dict(Counter(s["classification"] for s in slow)),
            slow_masks=dict(Counter(hex(s["reasons"]) for s in slow)))
    return {key: summary}


def admission(row, prior, first, hz):
    """Separate ordinary waits, GPU backoff, the message pump and the DX12 gate."""
    if not row.get("last_wait_reason"):
        return None
    names = ("pre_wait", "pre_gpu", "peek", "dispatch", "eligibility")
    ticks = {k: int(row[k + "_ticks"]) for k in names}
    ticks["other"] = first - prior - sum(ticks.values())
    if min(ticks.values()) < 0:
        return None
    data = {k + "_ms": value * 1000 / hz for k, value in ticks.items()}
    sources = ("pre_viewport_wakes", "pre_coordinator_timers")
    if any(k in row for k in sources):
        if not all(k in row and 0 <= int(row[k]) < 2**32 for k in sources):
            raise ValueError("invalid wake source counts")
        data.update((k, int(row[k])) for k in sources)
    # A resumed dispatch can follow a presentation. Its interruption
    # therefore overlaps other frame stages and is never added to "other".
    resume = ("deadline_resumes", "limit_resumes", "resume_ticks", "peak_resume_ticks")
    if any(k in row for k in resume):
        try:
            deadline, limit, total, peak = (int(row[k]) for k in resume)
            dispatched = int(row["dispatched"])
        except (KeyError, TypeError, ValueError) as exc:
            raise ValueError("invalid message resume fields") from exc
        count = deadline + limit
        if not (min(deadline, limit) >= 0 and count <= dispatched < 2**32 and
                0 <= peak <= total < 2**63 and total <= count * peak):
            raise ValueError("invalid message resume totals")
        data["message_resumes"] = dict(deadline=deadline, limit=limit, dispatched=dispatched,
                                       total_ms=total * 1000 / hz, peak_ms=peak * 1000 / hz)
    reason = row["last_wait_reason"]
    data.update(reason=reason, timer_return_ms=None, return_to_driver_ms=None)
    if reason == "none":
        return data
    begin, enter, returned = (int(row["last_wait_" + k + "_qpc"]) for k in ("begin", "enter", "return"))
    if not prior <= begin <= enter <= returned <= first or returned - begin > ticks["pre_wait"]:
        return None
    data["return_to_driver_ms"] = (first - returned) * 1000 / hz
    if reason == "timer":
        # Relative delay is armed between begin and enter. Include the setup
        # span in this estimate, never count a message wake as a late timer.
        # Subtract before converting to milliseconds. Separately rounded operands
        # can put an exact 5 ms overrun on the wrong side of the slow-wait cutoff.
        requested = int(row["last_wait_delay_us"]) * hz
        data["timer_return_ms"] = ((returned - begin) * 1_000_000 - requested) / (hz * 1000)
        data["timer_setup_ms"] = (enter - begin) * 1000 / hz
        # Exclude the entire setup span for a conservative measure of how
        # long the wait exceeded the request. This includes rescheduling.
        data["timer_overrun_ms"] = max(0, (returned - enter) * 1_000_000 - requested) / (hz * 1000)
    return data


def admission_summary(frames):
    entries = [f["admission"] for f in frames if f.get("admission")]
    if not entries:
        return {}
    stats = {k: distribution(e.get(k) for e in entries)
             for k in ("pre_wait_ms", "pre_gpu_ms", "peek_ms", "dispatch_ms", "eligibility_ms", "other_ms",
                       "timer_return_ms", "timer_setup_ms", "timer_overrun_ms", "return_to_driver_ms")}
    stats["last_wake"] = dict(Counter(e["reason"] for e in entries))
    # Include late waits that recovered before a slow presentation. The switch
    # classes describe the whole call and cannot time individual wait reasons.
    late = [f for f in frames if (f.get("admission") or {}).get("timer_overrun_ms", 0) > 5]
    stats["over_5ms"] = dict(
        count=len(late), slow=sum(f["interval_ms"] > 25 for f in late),
        setup_ms=distribution(f["admission"]["timer_setup_ms"] for f in late),
        return_to_driver_ms=distribution(f["admission"]["return_to_driver_ms"] for f in late),
        switch_classes=dict(Counter(f.get("dispatch", {}).get("wait", {}).get("classification", "unavailable")
                                    for f in late)))
    sources = [e for e in entries if "pre_viewport_wakes" in e]
    if sources:
        # Messages processed before the first driver entry, not the number
        # of worker jobs, adopted samples or wait calls returning for input.
        stats["wake_sources"] = dict(intervals=len(sources),
                                     viewport=sum(e["pre_viewport_wakes"] for e in sources),
                                     coordinator_timer=sum(e["pre_coordinator_timers"] for e in sources))
    resumes = [e["message_resumes"] for e in entries if "message_resumes" in e]
    if resumes:
        affected = [m for m in resumes if m["deadline"] or m["limit"]]
        stats["message_resumes"] = dict(
            intervals=len(resumes), affected=len(affected),
            deadline=sum(m["deadline"] for m in resumes), limit=sum(m["limit"] for m in resumes),
            dispatched=sum(m["dispatched"] for m in resumes),
            total_ms=distribution(m["total_ms"] for m in affected),
            peak_ms=distribution(m["peak_ms"] for m in affected))
    return {"admission": stats}


def cpu_stages(row, frame):
    """Use only CPU stamps from the current render, even after a retry."""
    begin = int(row.get("render_qpc") or 0)
    end = int(row.get("queue_qpc") or 0)
    if not frame["prior_qpc"] <= begin <= end <= frame["present_qpc"]:
        return {}
    stages = {}
    for key, a, b in (("carriers_ms", "native_objects_qpc", "native_carriers_qpc"),
                      ("skin_submit_ms", "skin_qpc", "skinned_qpc")):
        left, right = int(row.get(a) or 0), int(row.get(b) or 0)
        if begin <= left <= right <= end:
            stages[key] = (right - left) * 1000 / frame["qpc_frequency"]
    return stages


def cpu_stage_summary(frames):
    measured = [f for f in frames if f.get("cpu_stages")]
    if not measured:
        return {}
    stats = {}
    for name, key in (("carriers", "carriers_ms"), ("submit", "skin_submit_ms")):
        stats[key] = distribution(f["cpu_stages"].get(key) for f in measured)
        stats["slow_with_" + name + "_over_5ms"] = sum(
            f["interval_ms"] > 25 and f["cpu_stages"].get(key, 0) > 5 for f in measured)
    return {"cpu_stages": stats}


def dxgi_sample(row, frame):
    """Bracket the call without treating a stale display statistic as queue depth."""
    generation = int(row["dxgi_generation"])
    values = {}
    for side in ("before", "after"):
        data = {key: int(row[f"dxgi_{side}_{key}"]) for key in (
            "begin_qpc", "end_qpc", "count_hr", "submitted", "stats_hr", "displayed", "refresh")}
        if not all(0 <= data[k] < 2**32 for k in ("submitted", "displayed", "refresh")) or not all(
                -(2**31) <= data[k] < 2**32 for k in ("count_hr", "stats_hr")):
            raise ValueError("invalid DXGI counter or HRESULT")
        values[side] = data
    a, b = values["before"], values["after"]
    result = dict(generation=generation, **values, reason=None, query_ms=None, displayed_delta=None)
    if not generation or not frame["serial"]:
        result["reason"] = "no_sample"
    elif generation != frame.get("gpu_generation", generation):
        result["reason"] = "generation"
    elif not (0 < frame["prior_qpc"] <= a["begin_qpc"] <= a["end_qpc"] <= frame["present_qpc"]
              <= frame["presented_qpc"] <= b["begin_qpc"] <= b["end_qpc"] <= frame["qpc"]):
        result["reason"] = "bounds"
    else:
        result["query_ms"] = sum(v["end_qpc"] - v["begin_qpc"] for v in (a, b)) * 1000 / frame["qpc_frequency"]
        if frame["present_result"] != "ok":
            result["reason"] = "not_presented"
        elif any(v["count_hr"] or v["stats_hr"] for v in (a, b)):
            result["reason"] = "query_failure"
        elif not (0 < a["displayed"] <= b["displayed"] <= b["submitted"] == a["submitted"] + 1
                  and a["displayed"] <= a["submitted"] and a["refresh"] <= b["refresh"]):
            result["reason"] = "discontinuity"
        else:
            # GetFrameStatistics can reflect earlier presents or skip frames.
            # These are raw counter differences, never scanout times.
            result["displayed_delta"] = b["displayed"] - a["displayed"]
            for v in (a, b):
                v["count_gap"] = v["submitted"] - v["displayed"]
    return result


def dxgi_summary(frames):
    samples = [f["dxgi"] for f in frames if "dxgi" in f]
    if not samples:
        return {}
    valid = [s for s in samples if not s["reason"]]
    return {"dxgi": dict(observed=len(samples), valid=len(valid),
                         excluded=dict(Counter(s["reason"] for s in samples if s["reason"])),
                         query_ms=distribution(s["query_ms"] for s in samples),
                         before_gap=distribution(s["before"]["count_gap"] for s in valid),
                         after_gap=distribution(s["after"]["count_gap"] for s in valid),
                         displayed_delta=distribution(s["displayed_delta"] for s in valid))}


def present_summary(frames, long_present_ms):
    long = [f for f in frames if f["present_ms"] > long_present_ms]
    slow = [f for f in frames if f["interval_ms"] > 25]
    late_timers = [f for f in slow if (f["tick_lag_ms"] or 0) > 5 and
                   (f.get("admission") or {}).get("timer_overrun_ms", 0) > 5]
    return dict(**admission_summary(frames), **dispatch_summary(frames), **dispatch_summary(frames, "geometry_dispatch"), **cpu_stage_summary(frames),
                **dxgi_summary(frames),
                intervals=len(frames), valid=sum(f["valid"] for f in frames),
                execute_to_draw_ms=distribution(f["execute_to_draw_ms"] for f in frames),
                long_present_execute_to_draw_ms=distribution(f["execute_to_draw_ms"] for f in long),
                long_present_after_marker_ms=distribution(f["present_after_marker_ms"] for f in long),
                slow_late_timer_ms=distribution(f["admission"]["timer_overrun_ms"] for f in late_timers),
                slow_late_timer_and_long=sum(f["present_ms"] > long_present_ms for f in late_timers),
                gpu_ms=distribution(f["gpu_ms"] for f in frames),
                skin_ms=distribution(f["skin_ms"] for f in frames),
                long_present_aligned=sum(f["valid"] for f in long),
                slow=len(slow), long_present=len(long),
                slow_and_long=sum(f["interval_ms"] > 25 for f in long),
                long_present_crossed_fence=sum(f["fence_crossed"] is True for f in long),
                long_present_tail_over_5ms=sum(f["valid"] and
                    f["present_after_marker_ms"] > 5 + f["guard_ms"] for f in long),
                interval_ms=distribution(f["interval_ms"] for f in frames),
                present_ms=distribution(f["present_ms"] for f in frames),
                before_driver_ms=distribution(f["before_driver_ms"] for f in frames),
                slow_before_driver_ms=distribution(f["before_driver_ms"] for f in slow),
                slow_previous_execute_to_draw_ms=distribution(f["previous_execute_to_draw_ms"] for f in slow),
                slow_previous_draw_late_over_5ms=sum(
                    f["previous_execute_to_draw_ms"] is not None and
                    f["previous_execute_to_draw_ms"] > 5 + f["previous_draw_guard_ms"] for f in slow),
                slow_previous_present_to_draw_after_fence_ms=distribution(
                    f["previous_present_to_draw_after_fence_ms"] for f in slow),
                slow_previous_draw_after_fence_over_5ms=sum(
                    f["previous_present_to_draw_after_fence_ms"] is not None and
                    f["previous_present_to_draw_after_fence_ms"] > 5 + f["previous_draw_guard_ms"] for f in slow),
                tick_lag_ms=distribution(f["tick_lag_ms"] for f in frames),
                slow_tick_lag_ms=distribution(f["tick_lag_ms"] for f in slow),
                thread_cycles=distribution(f["present_thread_cycles"] for f in frames),
                long_thread_cycles=distribution(f["present_thread_cycles"] for f in long))


def analyze(rows, first=None, end=None, max_error_ms=0.5, long_present_ms=10):
    if not math.isfinite(long_present_ms) or long_present_ms <= 0:
        raise ValueError("long-present-ms must be positive and finite")
    if not math.isfinite(max_error_ms) or max_error_ms <= 0:
        raise ValueError("max-error-ms must be positive and finite")
    if any(not math.isfinite(t) for t in (first, end) if t is not None):
        raise ValueError("playback bounds must be finite")
    if first is not None and end is not None and first >= end:
        raise ValueError("first must precede end")
    frames, calibrations, samples = [], [], []
    previous, was_selected = None, False
    for row in rows:
        f = {k: int(row[k]) for k in FIELDS}
        # An ordinary audit may have relative durations without any clock
        # trace. A partial trace is malformed, not a disabled trace.
        clock = "gpu_calibration_attempted" in row
        if clock:
            f.update((k, int(row[k])) for k in CLOCK_FIELDS)
        elif any(k in row for k in CLOCK_FIELDS) or any(k.startswith("gpu_calibration_") for k in row):
            raise ValueError("partial GPU clock trace")
        else:
            f["reason"] = "no_clock_trace"
        for key in ("gpu_ms", "skin_ms"):
            value = float(row[key]) if f["gpu_valid"] and key in row else None
            if value is not None and (not math.isfinite(value) or value < 0):
                raise ValueError("invalid " + key)
            f[key] = value
        f["serial"] = f.pop("dx12_serial")
        f["seconds"] = float(row["seconds"])
        f["present_result"] = present_result(row)
        f["executed_qpc"] = int(row.get("native_executed_qpc") or 0)
        # QueryThreadCycleTime is cumulative. Frequency scaling prevents
        # converting this difference to elapsed milliseconds.
        start = int(row.get("present_cycles") or 0)
        end_cycles = int(row.get("done_cycles") or 0)
        f["present_thread_cycles"] = end_cycles - start if 0 < start <= end_cycles else None
        f["fence_crossed"] = None
        f["intermediate_fence_complete"] = False
        if "fence_submitted" in row:
            a, target, b = (int(row[k]) for k in ("fence_before", "fence_submitted", "fence_after"))
            # UINT64_MAX is the device-removed sentinel, not a completed signal.
            if 0 < target < 2**64 - 1 and 0 <= a <= b < 2**64 - 1:
                f["fence_crossed"] = a < target <= b
                f.update(fence_before=a, fence_submitted=target, fence_after=b)
        hz = f["qpc_frequency"]
        selected = (first is None or f["seconds"] >= first) and (end is None or f["seconds"] < end)
        adjacent = (previous and hz > 0 and hz == previous["qpc_frequency"] and
                    f["qpc"] > previous["qpc"])
        if (not adjacent or not clock or f["gpu_generation"] != previous.get("gpu_generation") or
                f["gpu_frequency"] != previous["gpu_frequency"] or f["serial"] <= previous["serial"]):
            samples = []
        elif (f["gpu_valid"] and previous["gpu_valid"] and
              0 < (f["gpu_skin_start"] or f["gpu_draw_start"]) < previous["gpu_draw_end"]):
            samples = []
            f["reason"] = "marker_reset"
        if clock and int(row["gpu_calibration_attempted"]):
            point = calibration(row, f, max_error_ms)
            calibrations.append(point)
            if not point["valid"]:
                samples = []
            else:
                if samples and not link(samples[-1], point, max_error_ms):
                    samples = []
                samples.append(point)
        # Hold a reference to this contiguous run so the right anchor may
        # come from beyond the requested interval, never across a failed probe.
        if adjacent and selected and was_selected:
            # The same graphics queue can signal between frames, e.g. for
            # shadow bounds. Only credit a distinct intermediate signal seen
            # complete *before* Present, never one inferred from the next frame.
            if (clock and f["gpu_generation"] == previous.get("gpu_generation") and
                    f["gpu_frequency"] == previous["gpu_frequency"] and
                    f["serial"] == previous["serial"] + 1 and "fence_submitted" in previous and
                    "fence_submitted" in f and previous["fence_after"] <= f["fence_before"]):
                f["intermediate_fence_complete"] = (
                    previous["fence_submitted"] < f["fence_before"] == f["fence_submitted"] - 1)
            f["prior_qpc"] = previous["qpc"]
            f["interval_ms"] = (f["qpc"] - previous["qpc"]) * 1000 / hz
            f["present_ms"] = (f["presented_qpc"] - f["present_qpc"]) * 1000 / hz
            if "dxgi_generation" in row:
                f["dxgi"] = dxgi_sample(row, f)
            stages = cpu_stages(row, f)
            if stages:
                f["cpu_stages"] = stages
            if any(k and k.startswith(DISPATCH_PREFIXES) for k in row):
                f["dispatch"] = dispatch_samples(row, f)
                if "dispatch_geo_indices_begin_qpc" in row:
                    f["geometry_dispatch"] = geometry_samples(row, f, f["dispatch"]["geometry"])
            # Retried frames carry the *last* tick_us and deadline_us. The
            # first_qpc / tick_lag_us pair describes the initial driver entry.
            first_tick = int(row.get("first_qpc") or 0)
            has_tick = previous["qpc"] <= first_tick <= f["present_qpc"] and first_tick > 0
            f["before_driver_ms"] = (first_tick - previous["qpc"]) * 1000 / hz if has_tick else None
            if has_tick and "last_wait_reason" in row:
                f["admission"] = admission(row, previous["qpc"], first_tick, hz)
            lag = row.get("tick_lag_us")
            f["tick_lag_ms"] = int(lag) / 1000 if has_tick and lag not in (None, "") else None
            # Keep intervals straddling an occlusion change out of both steady groups.
            f["present_group"] = (f["present_result"] if f["present_result"] == previous["present_result"]
                                  else "transition")
            frames.append((f, samples))
        previous, was_selected = f, selected

    previous = None
    for f, anchors in frames:
        align(f, anchors)
        f["execute_to_draw_ms"] = None
        if (f["valid"] and "gpu_draw_start_qpc" in f and
                0 < f["prior_qpc"] <= f["executed_qpc"] <= f["present_qpc"]):
            ticks = f["gpu_draw_start_qpc"] - f["executed_qpc"]
            f["execute_to_draw_ms"] = ticks * 1000 / f["qpc_frequency"]
        # An outstanding submission can delay the next frame. Use the first
        # draw-list timestamp of that submission, not the current GPU span.
        # The marker can precede the CPU return from ExecuteCommandLists.
        f["previous_execute_to_draw_ms"] = f["previous_draw_guard_ms"] = None
        f["previous_present_to_draw_after_fence_ms"] = None
        if (previous and previous["execute_to_draw_ms"] is not None and "gpu_generation" in f and
                previous["serial"] + 1 == f["serial"] and previous["qpc"] == f["prior_qpc"] and
                previous["gpu_generation"] == f["gpu_generation"] and
                previous["gpu_frequency"] == f["gpu_frequency"]):
            f["previous_execute_to_draw_ms"] = previous["execute_to_draw_ms"]
            f["previous_draw_guard_ms"] = previous["draw_start_guard_ms"]
            if previous["intermediate_fence_complete"]:
                # The fence read precedes the CPU stamp. A positive delta
                # beyond the clock guard isolates a tail after that read.
                ticks = previous["gpu_draw_start_qpc"] - previous["present_qpc"]
                f["previous_present_to_draw_after_fence_ms"] = ticks * 1000 / previous["qpc_frequency"]
        previous = f
    output = [f for f, _ in frames]
    slow = [f for f in output if f["interval_ms"] > 25]
    long = [f for f in output if f["present_ms"] > long_present_ms]
    groups = {}
    for f in output:
        groups.setdefault(f["present_group"], []).append(f)

    def counts(group):
        return dict(Counter(f["classification"] for f in group))

    totals = present_summary(output, long_present_ms)
    summary = dict(**totals, long_present_ms=long_present_ms,
                   by_present_result={name: totals if len(groups) == 1 else present_summary(group, long_present_ms)
                                      for name, group in groups.items()},
                   classifications=counts(output),
                   slow_classifications=counts(slow), long_present_classifications=counts(long),
                   attempts=len(calibrations), accepted=sum(c["valid"] for c in calibrations),
                   max_error_ms=max_error_ms)
    return dict(summary=summary, calibrations=calibrations, frames=output)


def skin_memory(frames, samples, hz, *, margin_ms=1.0, max_gap_ms=180.0):
    """Bracket the GPU skin interval with external, single-device QPC samples.

    The margin covers the timestamp granularity of the sampler. Matching
    readings do not establish a constant clock between samples.
    """
    if (not samples or hz <= 0 or not math.isfinite(margin_ms) or margin_ms < 0
            or not math.isfinite(max_gap_ms) or max_gap_ms <= 0):
        raise ValueError("invalid memory clock sampling parameters")
    stamps, readings = [], []
    device = samples[0]["gpu_index"]
    for sample in samples:
        qpc = int(sample["sample_qpc"])
        if sample["gpu_index"] != device or qpc <= (stamps[-1] if stamps else 0):
            raise ValueError("expected ordered memory clock samples from one adapter")
        stamps.append(qpc)
        value = sample["memory_mhz"]
        readings.append(None if value in ("", "N/A", "[N/A]") else int(value))

    def bound(f, name, direction):
        ticks = math.ceil((margin_ms + f[name + "_guard_ms"]) * hz / 1000)
        return f[name + "_qpc"] + direction * ticks

    def classify(f):
        if f["qpc_frequency"] != hz:
            raise ValueError("memory and playback clocks differ")
        if not f["valid"] or not all(name + "_qpc" in f for name in MARKERS[:2]):
            return dict(status="no_markers")
        lo = bound(f, "gpu_skin_start", -1)
        hi = bound(f, "gpu_skin_end", 1)
        left = bisect_right(stamps, lo) - 1
        right = bisect_left(stamps, hi)
        if left < 0 or right == len(stamps):
            return dict(status="no_bracket")
        result = dict(left_qpc=stamps[left], right_qpc=stamps[right],
                      left_mhz=readings[left], right_mhz=readings[right])
        if any((stamps[k+1] - stamps[k]) * 1000 > max_gap_ms * hz for k in range(left, right)):
            return dict(result, status="gap")
        values = readings[left:right+1]
        if any(v is None or v <= 0 for v in values):
            return dict(result, status="unavailable")
        if len(set(values)) > 1:
            return dict(result, status="transition")
        return dict(result, status="matching", memory_mhz=values[0])

    counts = Counter()
    for f in frames:
        f["skin_memory"] = classify(f)
        counts[f["skin_memory"]["status"]] += 1
    if counts and counts["no_bracket"] == len(frames):
        raise ValueError("memory samples do not bracket any GPU skin intervals")
    return dict(device=device, margin_ms=margin_ms, max_gap_ms=max_gap_ms, counts=dict(counts))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--memory-clock", type=Path,
                        help="Optional clock.csv with sample_qpc and matching clock.json metadata")
    parser.add_argument("--first", type=float, help="First playback second (inclusive)")
    parser.add_argument("--end", type=float, help="Last playback second (exclusive)")
    parser.add_argument("--max-error-ms", type=float, default=0.5,
                        help="Reject calibration uncertainty above this limit (default 0.5 ms)")
    parser.add_argument("--long-present-ms", type=float, default=10,
                        help="Count Present calls longer than this many milliseconds (default 10)")
    args = parser.parse_args()
    try:
        with args.csv.open(encoding="utf-8-sig", newline="") as stream:
            data = analyze(csv.DictReader(stream), args.first, args.end, args.max_error_ms, args.long_present_ms)
        if args.memory_clock:
            info = json.loads(args.memory_clock.with_suffix(".json").read_text(encoding="utf-8"))
            with args.memory_clock.open(encoding="utf-8-sig", newline="") as stream:
                samples = list(csv.DictReader(stream))
            drift = abs(float(info["driftMs"]))
            if info["parseIssues"] or info["samples"] != len(samples) or not math.isfinite(drift) or drift > 20:
                raise ValueError("incomplete or unstable memory clock trace")
            data["summary"]["skin_memory"] = skin_memory(
                data["frames"], samples, int(info["qpcFrequency"]), margin_ms=1 + drift)
        args.output.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    except (KeyError, TypeError, ValueError, OSError) as exc:
        parser.error(f"Cannot analyze {args.csv}: {exc}")
    print(json.dumps(data["summary"]))


if __name__ == "__main__":
    main()
