"""Split successful DX12 playback attempts by MMS_DX12_CPU_TIMING audit markers."""
import argparse
import csv
import json
import math
from pathlib import Path


# Each pair names a span and its closing stamp. The final draw recording
# begins after skin submission, or after Gather on frames without geometry.
STAGES = (
    ("drain", "drained"), ("setup", "setup"), ("samplers", "samplers"),
    ("objects", "objects"), ("carriers", "carriers"), ("indices", "indices"),
    ("describe", "described"), ("prepare", "prepared"), ("resize", "resized"),
    ("clocks", "before_index"), ("slot", "slot"), ("wait", "ready"),
    ("reset", "reset"), ("gather", "gathered"), ("skin_setup", "skinned"),
    ("record", "queue"), ("execute", "executed"), ("retain", "retained"),
    ("signal", "signaled"), ("visibility", "visible"),
)


# The optional slot breakdown is nested in reset and gather, not additional
# time in the successful attempt. Use the real swap-chain index, even when
# an occluded or rejected Present has left the back buffer unchanged.
RECYCLE_STAGES = (
    ("release_uploads", "recycle_uploaded"), ("publish_timing", "recycle_published"),
    ("clear_retained", "recycle_cleared"), ("clear_capture", "recycle_mesh"),
    ("reset_allocator", "recycle_allocator"), ("reset_list", "reset"),
    ("readback", "recycle_readback"), ("start_timing", "recycle_timing"),
    ("prepare_gather", "recycle_gather"), ("gather", "gathered"),
)
RECYCLE_FIELDS = ("slot", "previous_serial", "uploads", "retained", "pipelines", "mip_pages", "mip_views")


def gpu_gap(row):
    """Same-queue marker distance. This requires no CPU clock calibration."""
    try:
        hz, generation, valid, start, end, draw, drawn = (
            int(row["gpu_" + k]) for k in ("frequency", "generation", "valid", "skin_start",
                                          "skin_end", "draw_start", "draw_end"))
    except (KeyError, TypeError, ValueError):
        return None
    if hz > 0 and generation > 0 and valid == 1 and 0 < start <= end <= draw <= drawn:
        try:
            first = int(row.get("gpu_readback_start", 0))
            last = int(row.get("gpu_readback_end", 0))
        except (TypeError, ValueError):
            return None
        if (first or last) and not end <= first <= last <= draw:
            return None
        return (draw - end - (last - first)) * 1000 / hz


def stamp(row, name):
    return int(row[name + "_qpc"]), int(row.get(name + "_cycles") or 0)


def split(row, hz, recycle=False):
    last, cycles = stamp(row, "native_ready" if recycle else "render")
    now = int(row["qpc"])
    ms, counts = {}, {}
    skinned = int(row["skinned_qpc"])
    stages = RECYCLE_STAGES if recycle else STAGES
    points = [(key, *stamp(row, "native_" + field)) for key, field in stages]
    if not recycle:
        points.append(("before_present", *stamp(row, "present")))
        points.append(("present", int(row["presented_qpc"]), int(row.get("done_cycles") or 0)))
    for key, tick, count in points:
        if key == "skin_setup":
            if not (skinned or tick or count):
                continue
            if not last <= skinned <= tick:
                raise ValueError("invalid skin marker")
        if key == "record" and not skinned:
            key = "record_no_skin"
        if not 0 < last <= tick <= now:
            raise ValueError("invalid stamp at " + key)
        ms[key] = (tick - last) * 1000 / hz
        # Failed cycle reads leave zero. Keep the QPC span and omit its
        # unavailable cycle delta. Thread cycles do not measure clock speed.
        if count < cycles:
            count = 0
        counts[key] = count - cycles if cycles > 0 and count > 0 else None
        last, cycles = tick, count
    return ms, counts


def topology_detail(row, hz):
    # This is a subdivision of the existing indices span. Keep the parent
    # totals unchanged for comparisons with captures made before the split.
    start, first = stamp(row, "native_carriers")
    middle, boundary = stamp(row, "native_index_sources")
    end, last = stamp(row, "native_indices")
    if not start <= middle <= end:
        raise ValueError("invalid index source stamp")
    revision = int(row["native_topology_revision"])
    size = int(row["native_model_index_bytes"])
    skipped = int(row["native_index_skipped_bytes"]) if "native_index_skipped_bytes" in row else None
    if revision < 0 or size < 0 or size % 4 or (size and not revision):
        raise ValueError("invalid index metadata")
    if skipped is not None and (not 0 <= skipped <= size or skipped % 4):
        raise ValueError("invalid skipped index length")
    return dict(revision=revision, model_bytes=size, skipped_bytes=skipped,
                ms=dict(sources=(middle - start) * 1000 / hz, poll=(end - middle) * 1000 / hz),
                cycles=dict(sources=boundary - first if 0 < first <= boundary else None,
                            poll=last - boundary if 0 < boundary <= last else None))


def analyze(rows, first=None, end=None):
    if any(t is not None and not math.isfinite(t) for t in (first, end)):
        raise ValueError("playback bounds must be finite")
    if first is not None and end is not None and first >= end:
        raise ValueError("first must precede end")
    frames, previous = [], None
    for row in rows:
        if "native_drained_qpc" not in row and "native_setup_qpc" not in row:
            raise ValueError("missing native stages, record with MMS_DX12_CPU_TIMING=1 or 2")
        serial, seconds = int(row["dx12_serial"]), float(row["seconds"])
        if serial <= 0 or (first is not None and seconds < first) or (end is not None and seconds >= end):
            previous = None
            continue
        now, hz = int(row["qpc"]), int(row["qpc_frequency"])
        interval = None
        if (previous and serial > previous[0] and hz == previous[1] and hz > 0
                and 0 < previous[2] < now):
            interval = (now - previous[2]) * 1000 / hz
        previous = serial, hz, now
        frame = dict(serial=serial, seconds=seconds, interval_ms=interval, valid=False,
                     reason=None, ms={}, cycles={}, gpu_gap_ms=None)
        frames.append(frame)
        try:
            if int(row["skinned_qpc"]) > 0:
                frame["gpu_gap_ms"] = gpu_gap(row)
            if hz <= 0:
                raise ValueError("invalid QPC frequency")
            for kind in ("deferred", "rejected"):
                count = int(row["native_" + kind])
                ticks = int(row["native_" + kind + "_ticks"])
                if min(count, ticks) < 0 or (not count and ticks):
                    raise ValueError("invalid retries for " + kind)
                frame[kind], frame[kind + "_ms"] = count, ticks * 1000 / hz
            ms, cycles = split(row, hz)
            topology = None
            if any(k in row for k in ("native_index_sources_qpc", "native_index_sources_cycles",
                                      "native_topology_revision", "native_model_index_bytes", "native_index_skipped_bytes")):
                topology = topology_detail(row, hz)
            if "native_recycle_slot" in row or any(k and k.startswith("native_recycle_") for k in row):
                slot = {k: int(row["native_recycle_" + k]) for k in RECYCLE_FIELDS}
                if min(slot.values()) < 0 or slot["slot"] >= 3 or slot["previous_serial"] >= serial:
                    raise ValueError("invalid frame slot or previous serial")
                slot["ms"], slot["cycles"] = split(row, hz, recycle=True)
                frame["recycle"] = slot
            if topology is not None:
                frame["topology"] = topology
            frame["ms"], frame["cycles"] = ms, cycles
            frame["valid"] = True
        except (KeyError, TypeError, ValueError) as exc:
            frame["reason"] = str(exc)
    summary = dict(frames=len(frames), valid=sum(f["valid"] for f in frames),
                   gpu_gaps=sum(f["gpu_gap_ms"] is not None for f in frames))
    for kind in ("deferred", "rejected"):
        summary[kind] = sum(f.get(kind, 0) for f in frames)
        summary[kind + "_ms"] = math.fsum(f.get(kind + "_ms", 0) for f in frames)
    return dict(summary=summary, frames=frames)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--first", type=float, help="First playback second (inclusive)")
    parser.add_argument("--end", type=float, help="Last playback second (exclusive)")
    args = parser.parse_args()
    try:
        with args.csv.open(encoding="utf-8-sig", newline="") as stream:
            result = analyze(csv.DictReader(stream), args.first, args.end)
        args.output.write_text(json.dumps(result, allow_nan=False) + "\n", encoding="utf-8")
    except (KeyError, TypeError, ValueError, OSError) as exc:
        parser.error(f"Cannot analyze {args.csv}: {exc}")
    print(json.dumps(result["summary"]))


if __name__ == "__main__":
    main()
