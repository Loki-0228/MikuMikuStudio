"""Classify DX12 presentation intervals and contiguous fixed-step debt in a playback audit."""
import argparse
from collections import Counter, defaultdict
import csv
import json
import math
from pathlib import Path
from statistics import median


PHASES = ("before_driver", "driver", "record", "present", "finish")
CAUSES = ("debt_drops", "deadline_drops", "prediction_drops", "step_limit_drops", "live_extension_drops")
PRECISION_MS = 0.000002  # Each debt and budget value is rounded to six decimal places.
LONG_WORLD_MS = 10
MAX_MARGIN_MS = 0.1
MAX_MARGIN_FRACTION = 0.05


def contiguous(a, b):
    # Rejected renders may skip a serial without losing a presentation.
    key = "presented" if "presented" in a and "presented" in b else "dx12_serial"
    return (int(b[key]) == int(a[key]) + 1 and int(b["dx12_serial"]) > int(a["dx12_serial"]) > 0
            and int(b["qpc_frequency"]) == int(a["qpc_frequency"]) > 0
            and int(b["qpc"]) > int(a["qpc"]))


def interval(a, b):
    marks = [int(a["qpc"])] + [int(b[k]) for k in
             ("first_qpc", "render_qpc", "present_qpc", "presented_qpc", "qpc")]
    hz = int(b["qpc_frequency"])
    result = dict(serial=int(b["dx12_serial"]), interval_ms=(marks[-1] - marks[0]) * 1000 / hz,
                  drops=int(b["physics_dropped"]), gpu_wait_ms=int(b["gpu_wait_ticks"]) * 1000 / hz,
                  longest="uncertain")
    if int(b["ticks"]) == 1 and marks == sorted(marks):
        times = {name: (end - start) * 1000 / hz for name, start, end in zip(PHASES, marks, marks[1:])}
        result.update(phase_ms=times, longest=max(times, key=times.get))
    return result


def presentation_change(previous, row, timing):
    """Separate start-to-start cadence from the change in each frame's work."""
    if "phase_ms" not in timing or int(previous["ticks"]) != 1:
        return None
    marks = [int(previous[k]) for k in
             ("first_qpc", "render_qpc", "present_qpc", "presented_qpc", "qpc")]
    if marks[0] <= 0 or marks != sorted(marks):
        return None
    scale = 1000 / int(row["qpc_frequency"])
    result = dict(interval_ms=timing["interval_ms"],
                  start_interval_ms=(int(row["first_qpc"]) - marks[0]) * scale)
    for name, start, end in zip(PHASES[1:], marks, marks[1:]):
        result[name + "_delta_ms"] = timing["phase_ms"][name] - (end - start) * scale
    return result


def world_and_record(row):
    # These are subsets of driver and record. Keep the deformer callback out
    # of the CPU time between skin submission and the graphics queue.
    try:
        steps = int(row["physics_executed"])
        if (not int(row["fixed_detail_valid"]) or steps <= 0 or int(row["world_calls"]) != steps):
            return None
        world = int(row["fixed_world_ticks"])
        first, render, skin, begin, end, queue, present = (int(row[k]) for k in (
            "first_qpc", "render_qpc", "skinned_qpc", "dispatch_geo_deformers_begin_qpc",
            "dispatch_geo_deformers_end_qpc", "queue_qpc", "present_qpc"))
        if 0 <= world <= render - first and render <= skin <= begin <= end <= queue <= present:
            return world, queue - skin - (end - begin)
    except (KeyError, TypeError, ValueError):
        pass
    return None


def present_summary(pairs):
    # Rank all successful contiguous pairs before filtering for stage coverage.
    pairs.sort(key=lambda sample: sample[0], reverse=True)
    # For descending order the nearest-rank P95 is at floor(N/20).
    p95_ms = pairs[len(pairs) // 20][0] if pairs else None
    count = (len(pairs) + 19) // 20
    changes, detailed = [], []
    for _, change, detail in pairs[:count]:
        if change is not None:
            changes.append(change)
            if detail is not None:
                detailed.append(detail)
    result = dict(samples=count, comparable=len(changes), detailed=len(detailed))
    if changes:
        result["mean_ms"] = {k: math.fsum(t[k] for t in changes) / len(changes) for k in changes[0]}
    if detailed:
        result["world_delta_ms"] = math.fsum(w for w, _ in detailed) / len(detailed)
        result["record_after_skin_delta_ms"] = math.fsum(r for _, r in detailed) / len(detailed)
        result["both_increased"] = sum(w > 0 and r > 0 for w, r in detailed)
    return dict(present_intervals=len(pairs), present_interval_p95_ms=p95_ms, slowest_5pct=result)


def world_sample(row, steps):
    if (steps > 0 and int(row["ticks"]) == 1 and int(row.get("fixed_detail_valid", 0))
            and int(row["world_calls"]) == steps and int(row["qpc_frequency"]) > 0):
        return dict(world_ms=int(row["fixed_world_ticks"]) * 1000 / int(row["qpc_frequency"]),
                    world_cycles=int(row["fixed_world_cycles"]))
    return {}


def stop_sample(row, steps, drops, budget, spent):
    # The stop fields default to zero on a completed pass. They describe only
    # the last missed target, whereas extra_steps accumulates across retries.
    if not steps or drops["debt_drops"] or sum(drops[k] > 0 for k in
            ("deadline_drops", "prediction_drops", "step_limit_drops")) != 1:
        return {}
    try:
        last, ema, prediction, remaining = (float(row[k]) for k in
            ("stop_step_ms", "stop_ema_ms", "stop_prediction_ms", "stop_remaining_ms"))
        ema_only = int(row["ema_only_drops"])
    except (KeyError, TypeError, ValueError):
        return {}
    elapsed = budget - remaining
    if (not all(map(math.isfinite, (last, ema, prediction, remaining))) or min(last, ema) < 0
            or prediction != max(last, ema) or ema_only not in (0, drops["prediction_drops"])
            or last > elapsed + PRECISION_MS or elapsed > spent + PRECISION_MS
            or (drops["prediction_drops"] and not 0 < remaining <= prediction)
            or (drops["prediction_drops"] and last != remaining and bool(ema_only) != (last < remaining))
            or (drops["step_limit_drops"] and (remaining <= 0 or remaining < prediction))
            or (drops["deadline_drops"] and remaining > 0)):
        return {}
    sample = dict(stop_step_ms=last, stop_ema_ms=ema, stop_prediction_ms=prediction,
                  stop_remaining_ms=remaining, ema_only_drops=ema_only)
    # The spent clock is read after leaving the loop. Subtract the time
    # between decisions from the last decision time, not from spent.
    try:
        count, extra = int(row["extra_steps"]), float(row["extra_step_total_ms"])
    except (KeyError, TypeError, ValueError):
        return sample
    if count == steps - 1 and 0 <= extra <= elapsed and (extra >= last if count else extra == 0):
        sample["first_decision_ms"] = elapsed - extra
    return sample


def after_long_present(previous, row, slow_ms, steps, ticks, drops, budget, spent, world):
    """Link adjacent presentations even when catch-up itself makes a short interval."""
    try:
        duration = (int(previous["presented_qpc"]) - int(previous["present_qpc"])) * 1000
        hz = int(previous["qpc_frequency"])
        if duration <= slow_ms * hz or budget <= 0 or ticks < 1 or steps < 0:
            return None
        hr = int(previous["present_hr"])
        status = {0: "ok", 0x087A0001: "occluded"}.get(hr)
        if not status or hr != int(row["present_hr"]):
            return None
        for r in (previous, row):
            flags = int(r["present_flags"])
            if not 0 <= flags < 2**32 or flags & 1:  # DXGI_PRESENT_TEST
                return None
            if not (0 < int(r["first_qpc"]) <= int(r.get("fixed_qpc", r["first_qpc"]))
                    <= int(r.get("advanced_qpc", r["render_qpc"])) <= int(r["render_qpc"])
                    <= int(r["present_qpc"]) <= int(r["presented_qpc"]) <= int(r["qpc"])):
                return None
        covered = int(row["covered"])
        if int(previous["qpc"]) > int(row["first_qpc"]) or covered not in (0, 1):
            return None
    except (KeyError, TypeError, ValueError):
        return None
    event = dict(previous_serial=int(previous["dx12_serial"]), serial=int(row["dx12_serial"]),
                 present_result=status, present_ms=duration / hz, ticks=ticks, steps=steps,
                 spent_ms=spent, drops=sum(drops.values()), causes=drops, covered=bool(covered), **world)
    if ticks == 1:
        event.update(budget_ms=budget, **stop_sample(row, steps, drops, budget, spent))
    return event


def longest_world_sample(row):
    """Read one bracketed call without treating unavailable counters as zeros."""
    issues = []

    def counter(name, bits=64):
        value = row.get("longest_world_" + name)
        if value in (None, ""):
            issues.append("missing_" + name)
            return None
        try:
            number = int(value)
            if 0 <= number < (1 << bits):
                return number
        except (TypeError, ValueError):
            pass
        issues.append("invalid_" + name)
        return None

    call = counter("call", 32)
    begin, end = counter("begin_qpc", 63), counter("end_qpc", 63)
    hz = int(row["qpc_frequency"])
    if issues:
        return dict(issues=issues)
    if not 1 <= call <= int(row["world_calls"]):
        return dict(issues=["invalid_call"])
    # world_qpc belongs to rendering. Only fixed/advanced bracket the physics pass.
    if not (0 < begin < end and end - begin <= int(row["fixed_world_ticks"])
            and int(row.get("fixed_qpc") or 0) <= begin and end <= int(row.get("advanced_qpc") or row["qpc"])):
        return dict(issues=["invalid_interval"])

    duration = (end - begin) * 1000 / hz
    margin = counter("margin_ticks", 63)
    margin_ms = margin * 1000 / hz if margin is not None else None
    # A switch during the outer probes can inflate both their elapsed time and
    # the process delta. Keep the inner QPC duration and the raw measurements.
    narrow = margin_ms is not None and margin_ms <= min(MAX_MARGIN_MS, duration * MAX_MARGIN_FRACTION)
    if margin is not None and not narrow:
        issues.append("large_margin")
    thread = counter("thread_cycles")
    if thread is not None and thread > int(row["fixed_world_cycles"]):
        issues.append("thread_exceeds_total")
        thread = None
    valid, single = counter("process_valid", 1), counter("single_cpu", 1)
    # The first dispatch CSV format had only a validity bit. A missing request
    # bit cannot distinguish a disabled measurement from a failed query.
    requested = counter("process_requested", 1) if "longest_world_process_requested" in row else None
    process = counter("process_cycles") if valid else None
    if valid and requested == 0:
        issues.append("unexpected_process_sample")
        process = None
    if valid == 0 and requested:
        issues.append("process_unavailable")
    if single == 0 and process is not None:
        issues.append("not_single_cpu")
    delta = None
    if process is not None and thread is not None:
        if process < thread:
            issues.append("process_below_thread")
        elif narrow and single:
            delta = process - thread
    error = counter("profile_error", 32)
    switches = reasons = None
    if error == 0:
        switches = counter("switches", 32)
        reasons = counter("wait_reasons")
    elif error:
        issues.append("profile_unavailable")
    return dict(call=call, begin_qpc=begin, end_qpc=end, duration_ms=duration,
                margin_ticks=margin, margin_ms=margin_ms, narrow=narrow,
                thread_cycles=thread, process_cycles=process, single_cpu=single,
                process_requested=requested, process_valid=valid,
                process_minus_thread_cycles=delta, profile_error=error, switches=switches,
                wait_reasons=reasons, issues=issues)


def p95(values):
    return sorted(values)[math.ceil(0.95 * len(values)) - 1] if values else None


def analyze(rows, first=None, end=None, slow_ms=25.0):
    if not math.isfinite(slow_ms) or slow_ms <= 0 or (first is not None and end is not None and end <= first):
        raise ValueError("Require positive slow threshold and increasing window bounds")
    if any(t is not None and not math.isfinite(t) for t in (first, end)):
        raise ValueError("Window bounds must be finite")
    groups = defaultdict(list)
    causes = Counter()
    slow, windows, recoveries = [], [], []
    presentations = []
    previous_detail = None
    dispatch = False
    durations, margins, deltas, events = [], [], [], []
    issues, errors = Counter(), Counter()
    profiled = with_switches = narrow_profiled = narrow_with_switches = process_samples = 0
    selected = intervals = breaks = 0
    previous = current = None

    def finish(issue=None):
        nonlocal current
        if current is not None:
            if issue:
                current["issues"].append(issue)
            windows.append(current)
            current = None

    for row in rows:
        seconds = float(row["seconds"])
        if not math.isfinite(seconds):
            raise ValueError("Nonfinite playback time")
        if (first is not None and seconds < first) or (end is not None and seconds >= end):
            finish("right_truncated")
            previous = None
            continue
        selected += 1
        serial, steps, ticks = (int(row[k]) for k in ("dx12_serial", "physics_executed", "ticks"))
        drops = {k: int(row[k]) for k in CAUSES}
        if min(drops.values()) < 0 or sum(drops.values()) != int(row["physics_dropped"]):
            raise ValueError(f"Drop totals disagree at serial {serial}")
        causes.update(drops)
        budget, spent, before, after = (float(row[k]) for k in
            ("fixed_budget_ms", "fixed_spent_ms", "debt_in_ms", "debt_out_ms"))
        if not all(math.isfinite(t) and t >= 0 for t in (budget, spent, before, after)):
            raise ValueError(f"Invalid budget or debt at serial {serial}")
        world = world_sample(row, steps)
        peak = None
        dispatch = dispatch or any(k and k.startswith("longest_world_") for k in row)
        if world:
            groups[steps].append(world)
            if dispatch:
                peak = longest_world_sample(row)
                issues.update(peak["issues"])
                if "duration_ms" in peak:
                    durations.append(peak["duration_ms"])
                    if peak["margin_ms"] is not None:
                        margins.append(peak["margin_ms"])
                    if peak["duration_ms"] > LONG_WORLD_MS:
                        events.append(dict(serial=serial, steps=steps, **peak))
                    process_samples += peak["process_cycles"] is not None
                    if peak["process_minus_thread_cycles"] is not None:
                        deltas.append(peak["process_minus_thread_cycles"])
                    if peak["profile_error"]:
                        errors[peak["profile_error"]] += 1
                    if peak["switches"] is not None and peak["wait_reasons"] is not None:
                        profiled += 1
                        with_switches += peak["switches"] > 0
                        if peak["narrow"]:
                            narrow_profiled += 1
                            narrow_with_switches += peak["switches"] > 0

        success = row.get("present_hr") in (0, "0")
        current_detail = world_and_record(row) if success else None
        missing = "left_truncated"
        if previous is not None:
            if row["qpc"] == previous["qpc"] and serial == int(previous["dx12_serial"]):
                raise ValueError(f"Duplicate presentation at serial {serial}")
            if not contiguous(previous, row):
                breaks += 1
                missing = "presentation_gap"
                finish(missing)
            else:
                intervals += 1
                timing = interval(previous, row)
                if success and previous.get("present_hr") in (0, "0"):
                    change = presentation_change(previous, row, timing)
                    detail = None
                    if change and previous_detail and current_detail:
                        scale = 1000 / int(row["qpc_frequency"])
                        detail = tuple((b - a) * scale for a, b in zip(previous_detail, current_detail))
                    presentations.append((timing["interval_ms"], change, detail))
                recovery = after_long_present(previous, row, slow_ms, steps, ticks, drops, budget, spent, world)
                if recovery:
                    recoveries.append(recovery)
                if timing["interval_ms"] > slow_ms:
                    if peak:
                        timing["longest_world"] = peak
                    slow.append(timing)
                missing = "source_unknown"
                if abs(float(previous["debt_out_ms"]) - before) > PRECISION_MS:
                    missing = "debt_discontinuity"
                    finish(missing)
        previous, previous_detail = row, current_detail

        # Count every repayment once. A row can skip several steps for one
        # budget payment. Multiple driver calls can mix accrual and repayment.
        debt = drops["debt_drops"]
        if debt:
            if current is None:
                current = dict(source=None, payments=[], drops=0, issues=[missing])
            current["payments"].append(dict(serial=serial, drops=debt))
            current["drops"] += debt
            if (steps or ticks != 1 or budget <= 0 or before < budget
                    or abs(before - after - budget) > PRECISION_MS):
                finish("ambiguous_payment")
            elif after < budget:
                finish()
        else:
            finish("nonconsecutive_payment")
            if budget > 0 and after >= budget and after > before:
                source = dict(serial=serial, steps=steps, spent_ms=spent, debt_ms=after,
                              covered=bool(int(row["covered"])), **world)
                if peak:
                    source["longest_world"] = peak
                current = dict(source=source, payments=[], drops=0, issues=[])
                if ticks != 1 or not steps or spent <= budget or before:
                    current["issues"].append("ambiguous_source")
    finish("right_truncated")
    if not selected:
        raise ValueError("No playback rows in the requested window")
    medians = {str(n): dict(rows=len(group), **{k: median(x[k] for x in group) for k in group[0]})
               for n, group in sorted(groups.items())}
    linked = sum(w["drops"] for w in windows if not w["issues"])
    summary = dict(rows=selected, intervals=intervals, gaps=breaks, slow=len(slow),
                   longest_phase=dict(Counter(t["longest"] for t in slow)),
                   slow_with_drops=sum(t["drops"] > 0 for t in slow),
                   slow_with_gpu_wait=sum(t["gpu_wait_ms"] > 0 for t in slow),
                   drops=sum(causes.values()), causes=dict(causes), linked_debt_drops=linked,
                   uncertain_debt_drops=causes["debt_drops"] - linked)
    summary.update(present_summary(presentations))
    summary["after_long_present"] = dict(Counter(r["present_result"] for r in recoveries))
    result = dict(summary=summary, first=first, end=end, slow_ms=slow_ms, after_long_present=recoveries,
                  world_median_by_steps=medians, debt_windows=windows, slow_intervals=slow,
                  limits="Longest phase is descriptive. Thread cycles do not measure waiting time. "
                         "World samples cover one driver call with one world update per executed step. "
                         "Present percentiles require two contiguous successes. The slowest 5% use "
                         "start-to-start time plus signed changes in work. Detailed means cover only "
                         "the pairs with valid world and post-skin recording measurements.")
    if dispatch:
        summary.update(longest_world_samples=len(durations), longest_world_over_10ms=len(events))
        result["longest_world_events"] = events
        result["longest_world_stats"] = dict(
            rows=len(durations), median_ms=median(durations) if durations else None,
            p95_ms=p95(durations), max_ms=max(durations, default=None),
            median_margin_ms=median(margins) if margins else None, p95_margin_ms=p95(margins),
            profiled=profiled, with_switches=with_switches,
            narrow_profiled=narrow_profiled, narrow_with_switches=narrow_with_switches,
            profile_errors=dict(errors), issues=dict(issues),
            process_samples=process_samples, comparable_cycles=len(deltas),
            median_process_minus_thread_cycles=median(deltas) if deltas else None,
            max_margin_ms=MAX_MARGIN_MS, max_margin_fraction=MAX_MARGIN_FRACTION)
        result["limits"] += (" Only the longest call per eligible row is recorded. Switches and wait masks "
                             "cover the outer probes. Cycle differences require narrow single-CPU brackets "
                             "and do not establish a cause for a pause.")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--first", type=float, help="First playback second (inclusive)")
    parser.add_argument("--end", type=float, help="Last playback second (exclusive)")
    parser.add_argument("--slow-ms", type=float, default=25.0)
    parser.add_argument("--output", type=Path, help="Write full JSON here and print the summary")
    args = parser.parse_args()
    try:
        with args.csv.open(encoding="utf-8-sig", newline="") as stream:
            report = analyze(csv.DictReader(stream), args.first, args.end, args.slow_ms)
        if args.output:
            if args.output.exists() and args.output.samefile(args.csv):
                raise ValueError("Output must differ from input")
            args.output.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")
        print(json.dumps(report["summary"] if args.output else report, allow_nan=False))
    except (KeyError, TypeError, ValueError, OSError, csv.Error) as exc:
        parser.error(f"Cannot analyze {args.csv}: {exc}")


if __name__ == "__main__":
    main()
