"""Opt-in, read-only UI thread samples for a private playback test.

Wrap playback in sample_window_thread(child, hwnd, output) on Windows x64.
Use MIKUMIKUSTUDIO_PLAYBACK_WAIT_TIMING=4 on the host for matching QPC
brackets. No system-wide trace or second waiter on the host timer.
"""

import csv
import ctypes as c
import threading
import time
from contextlib import contextmanager


class _ThreadInfo(c.Structure):
    # SYSTEM_THREAD_INFORMATION, Windows x64. Verify the returned size and
    # both client IDs on every call. The native information class is optional.
    _fields_ = [
        ("kernel", c.c_int64), ("user", c.c_int64), ("created", c.c_int64),
        ("wait", c.c_uint32), ("address", c.c_void_p),
        ("pid", c.c_size_t), ("tid", c.c_size_t),
        ("priority", c.c_int32), ("base", c.c_int32),
        ("switches", c.c_uint32), ("state", c.c_uint32), ("reason", c.c_uint32),
    ]


@contextmanager
def sample_window_thread(child, hwnd, output):
    """Sample the verified test window's thread. Flush after playback stops."""
    if c.sizeof(_ThreadInfo) != 80:
        raise RuntimeError("unsupported thread information layout")
    from ctypes import wintypes as w
    kernel = c.WinDLL("kernel32", use_last_error=True)
    owner = c.WinDLL("user32").GetWindowThreadProcessId
    owner.argtypes = [w.HWND, c.POINTER(w.DWORD)]
    owner.restype = w.DWORD
    pid = w.DWORD()
    tid = owner(hwnd, c.byref(pid))
    if not tid or tid != child.tid or pid.value != child.pid or child.poll() is not None:
        raise ValueError("window does not belong to the active test host")
    query = c.WinDLL("ntdll").NtQueryInformationThread
    query.argtypes = [w.HANDLE, w.ULONG, c.POINTER(_ThreadInfo), w.ULONG, c.POINTER(w.ULONG)]
    query.restype = w.LONG
    kernel.OpenThread.argtypes = [w.DWORD, w.BOOL, w.DWORD]
    kernel.OpenThread.restype = w.HANDLE
    kernel.CloseHandle.argtypes = [w.HANDLE]
    stamp, hz = c.c_int64(), c.c_int64()
    if not kernel.QueryPerformanceFrequency(c.byref(hz)) or hz.value <= 0:
        raise RuntimeError("QPC unavailable")
    ticks = kernel.QueryPerformanceCounter
    stop = threading.Event()
    samples, errors = [], []
    info, size = _ThreadInfo(), w.ULONG()

    def capture():
        ticks(c.byref(stamp))
        before = stamp.value
        status = query(handle, 40, c.byref(info), c.sizeof(info), c.byref(size))
        ticks(c.byref(stamp))
        if (status != 0 or size.value != c.sizeof(info) or
                (info.pid, info.tid) != (child.pid, tid) or not 0 < before <= stamp.value):
            raise RuntimeError(f"invalid thread sample (status={status}, size={size.value})")
        samples.append((info.pid, tid, hz.value, before, stamp.value,
                        info.switches, info.state, info.reason))

    def sample():
        try:
            while not stop.is_set():
                capture()
                time.sleep(.0015)
        except Exception as exc:
            errors.append(exc)

    handle = kernel.OpenThread(0x0800, False, tid)  # THREAD_QUERY_LIMITED_INFORMATION
    if not handle:
        raise c.WinError(c.get_last_error())
    try:
        capture()
        worker = threading.Thread(target=sample)
        worker.start()
        try:
            yield
        finally:
            stop.set()
            worker.join()
    finally:
        kernel.CloseHandle(handle)
    if errors:
        raise errors[0]
    with open(output, "x", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(("pid", "tid", "hz", "before", "after", "switches", "state", "reason"))
        writer.writerows(samples)


def timer_observations(rows, samples, pid, tid):
    """Return per-wait evidence, not an estimate of the kernel signal time.

    Keep integer QPC arithmetic through the cutoff comparisons. A state
    observation is a snapshot somewhere between its two timestamps. The
    span between matching observations does not prove continuous residency.
    """
    from bisect import bisect_left
    if not samples or not pid or not tid:
        raise ValueError("missing thread samples or identity")
    hz = samples[0]["hz"]
    previous = 0
    for s in samples:
        if ((s["pid"], s["tid"], s["hz"]) != (pid, tid, hz) or hz <= 0 or
                not 0 < previous + 1 <= s["before"] <= s["after"] or s["switches"] < 0):
            raise ValueError("mismatched or unordered thread samples")
        previous = s["after"]
    stamps = [s["before"] for s in samples]
    for prior, row in zip(rows, rows[1:]):
        if row["last_wait_reason"] != "timer":
            continue
        def number(key):
            return int(row[key])
        begin, arm, armed, enter, end = (number("last_wait_" + k + "_qpc")
                                         for k in ("begin", "arm_begin", "arm_end", "enter", "return"))
        delay = number("last_wait_delay_us")
        if (number("last_wait_tid") != tid or number("qpc_frequency") != hz or
                int(prior["qpc_frequency"]) != hz):
            raise ValueError("timer and observer clocks or threads differ")
        if not (0 < int(prior["qpc"]) <= begin <= arm <= armed <= enter <= end <=
                number("first_qpc") <= number("qpc") and 0 < delay < 100000 and
                0 < number("pre_timers") <= number("pre_waits") and
                end - begin <= number("pre_wait_ticks")):
            raise ValueError("invalid timer interval")
        lo, hi, margin = (number("dispatch_wait_" + k) for k in ("begin_qpc", "end_qpc", "margin_ticks"))
        ticks = hi - lo - margin
        if (number("dispatch_wait_error") or not armed <= lo <= enter <= end <= hi <= number("first_qpc")
                or ticks <= 0 or margin < 0 or margin * 10000 > hz or margin * 20 > ticks):
            yield {"serial": number("dx12_serial"), "invalid_dispatch": True}
            continue

        # Bound the requested deadline by the timestamps around SetWaitableTimer.
        earliest = arm * 1000000 + delay * hz
        latest = armed * 1000000 + delay * hz
        overrun = end * 1000000 - latest
        region = samples[bisect_left(stamps, enter):bisect_left(stamps, end)]
        count = waiting = ready = gaps = changes = 0
        last = anchor = first_ready = None
        initial = subsequent = None
        switched_span = 0
        switched_reason = None
        for s in region:
            if s["after"] > end or (s["after"] - s["before"]) * 10000 > hz:
                last = anchor = first_ready = initial = subsequent = None
                gaps += 1
                continue
            if last and (s["before"] - last["after"]) * 200 > hz:
                anchor = first_ready = initial = subsequent = None
                gaps += 1
            if last and s["switches"] != last["switches"]:
                changes += 1
                anchor = first_ready = subsequent = None
            count += 1
            if s["state"] != 5:
                subsequent = None
            if s["state"] == 5:  # Waiting
                first_ready = None
                if anchor and s["reason"] != anchor["reason"]:
                    anchor = None
                if s["after"] * 1000000 <= earliest:
                    anchor = initial = s
                # The message wait can block again after a context switch.
                # Do not attribute this second span to the original timer.
                elif (initial and s["before"] * 1000000 >= latest and
                      s["switches"] != initial["switches"]):
                    if not subsequent or s["reason"] != subsequent["reason"]:
                        subsequent = s
                    span = s["before"] - subsequent["after"]
                    if span > switched_span:
                        switched_span = span
                        switched_reason = s["reason"]
                if anchor:
                    waiting = max(waiting, s["before"] * 1000000 - latest)
            elif s["state"] in (1, 3, 7):  # Ready, Standby, DeferredReady
                anchor = None
                if first_ready is None:
                    first_ready = s
                # A single Ready sample never establishes a span.
                ready = max(ready, s["before"] * 1000000 - max(first_ready["after"] * 1000000, latest))
            else:
                anchor = first_ready = None
            last = s
        yield dict(serial=number("dx12_serial"), samples=count, gaps=gaps, changes=changes,
                   switches=number("dispatch_wait_switches"), mask=number("dispatch_wait_reasons"),
                   late=overrun > 5000 * hz, setup_ms=(armed - arm) * 1000 / hz,
                   overrun_ms=max(0, overrun) / (1000 * hz),
                   waiting_after_due_ms=waiting / (1000 * hz),
                   switched_wait_ms=switched_span * 1000 / hz, switched_reason=switched_reason,
                   ready_span_ms=ready / (1000 * hz))


def _present_region(samples, begin, end, hz):
    """Count snapshots and uncovered gaps, including the two window edges."""
    from bisect import bisect_left, bisect_right
    from collections import Counter

    first = bisect_left(samples, begin, key=lambda s: s["after"])
    stop = bisect_right(samples, end, key=lambda s: s["before"])
    reasons = Counter()
    ready = running = other = rejected = 0
    gaps = []
    last = begin
    for s in samples[first:stop]:
        a, b = s["before"], s["after"]
        if a < begin or b > end or (b - a) * 10000 > hz or begin == end:
            rejected += 1
            continue
        gaps.append(a - last)
        last = b
        if s["state"] == 5:
            reasons[s["reason"]] += 1
        elif s["state"] in (1, 3, 7):  # Ready, Standby, DeferredReady
            ready += 1
        elif s["state"] == 2:
            running += 1
        else:
            other += 1
    gaps.append(end - last)
    waiting = sum(reasons.values())
    return dict(begin_qpc=begin, end_qpc=end, duration_ms=(end - begin) * 1000 / hz,
                samples=waiting + ready + running + other, rejected=rejected,
                waiting=waiting, ready=ready, running=running, other=other,
                waiting_reasons=dict(reasons), gaps=sum(g * 200 > hz for g in gaps),
                max_gap_ms=max(gaps) * 1000 / hz)


def present_observations(frames, samples, pid, tid):
    """Pair analyze_present_clock frames with samples from the same UI thread.

    Report the full Present call even without GPU alignment. The optional tail
    starts strictly after the guarded draw marker, never before Present. It
    does not imply GPU idle time. State counts are observations, not durations.
    Reject queries wider than 0.1 ms or crossing an edge. Gaps exceed 5 ms.
    """
    import math

    if not samples or not all(type(k) is int and k > 0 for k in (pid, tid)):
        raise ValueError("missing thread samples or identity")
    hz = samples[0].get("hz")
    previous = 0
    for s in samples:
        if (not all(type(s.get(k)) is int for k in
                    ("pid", "tid", "hz", "before", "after", "switches", "state", "reason"))
                or (s["pid"], s["tid"], s["hz"]) != (pid, tid, hz) or hz <= 0
                or not previous < s["before"] <= s["after"]
                or not all(0 <= s[k] < 2**32 for k in ("switches", "state", "reason"))):
            raise ValueError("invalid or unordered thread samples")
        previous = s["after"]

    result = []
    previous = 0
    for f in frames:
        if (not all(type(f.get(k)) is int for k in
                    ("serial", "qpc_frequency", "prior_qpc", "present_qpc", "presented_qpc", "qpc"))
                or f["serial"] < 0 or f["qpc_frequency"] != hz or type(f.get("valid")) is not bool
                or not previous <= f["prior_qpc"] < f["qpc"]
                or not 0 < f["prior_qpc"] <= f["present_qpc"] <= f["presented_qpc"] <= f["qpc"]):
            raise ValueError("invalid Present interval or clock")
        previous = f["qpc"]
        begin, end = f["present_qpc"], f["presented_qpc"]
        tail, status = None, "unaligned"
        if f["valid"]:
            marker, guard = f.get("gpu_draw_end_qpc"), f.get("guard_ms")
            if (type(marker) is not int or marker <= 0 or type(guard) not in (int, float)
                    or not 0 <= guard < math.inf):
                raise ValueError("missing or invalid draw marker or clock guard")
            # Keep absolute QPC values integral even above 2**53. A sample
            # starting exactly on the uncertainty boundary is not in the tail.
            status = "empty"
            if (end - marker) * 1000 / hz > guard:
                start = max(begin, marker + math.ceil(guard * hz / 1000))
                if (start - marker) * 1000 / hz <= guard:
                    start += 1
                if start < end:
                    tail = _present_region(samples, start, end, hz)
                    status = "aligned"
        result.append(dict(serial=f["serial"], present_result=f.get("present_result", "unknown"),
                           present=_present_region(samples, begin, end, hz),
                           tail=tail, tail_status=status))
    return result


def main():
    import argparse
    import json

    parser = argparse.ArgumentParser(description="Pair playback waits or Present calls with UI thread samples")
    parser.add_argument("--present", action="store_true",
                        help="Report Present and its guarded post-draw tail instead of timer waits")
    parser.add_argument("playback")
    parser.add_argument("samples")
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--tid", type=int, required=True)
    parser.add_argument("--first", type=float, default=0.0)
    parser.add_argument("--end", type=float)
    args = parser.parse_args()
    try:
        with open(args.playback, encoding="utf-8-sig", newline="") as source:
            rows = list(csv.DictReader(source)) if args.present else [
                r for r in csv.DictReader(source) if args.first <= float(r["seconds"]) and (args.end is None or float(r["seconds"]) < args.end)]
        with open(args.samples, encoding="utf-8-sig", newline="") as source:
            samples = [{k: int(v) for k, v in r.items()} for r in csv.DictReader(source)]
        if args.present:
            from analyze_present_clock import analyze

            # Keep anchors outside the time window for clock interpolation.
            frames = analyze(rows, first=args.first, end=args.end)["frames"]
            paired = present_observations(frames, samples, args.pid, args.tid)
            if not any(entry["present"]["samples"] for entry in paired):
                raise ValueError("no Present calls with in-range samples")
            print(json.dumps(paired, indent=2, allow_nan=False))
            return
        waits = list(timer_observations(rows, samples, args.pid, args.tid))
        valid = [obs for obs in waits if "late" in obs]
        if not valid or not any(obs["samples"] for obs in valid):
            parser.error("no valid waits with in-range samples")
        print(json.dumps(dict(valid=len(valid), rejected=len(waits) - len(valid),
                              observed=sum(obs["samples"] > 0 for obs in valid),
                              maximum_ms=max(obs["overrun_ms"] for obs in valid),
                              late=[obs for obs in valid if obs["late"]]), indent=2))
    except (KeyError, TypeError, ValueError, OSError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
