"""Compare the stock read-only PMM observations with the MMS selection DLL log."""
import argparse
import hashlib
import json
import math
import struct
from pathlib import Path


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read_samples(log):
    for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line.startswith("BONE_EDIT "):
            continue
        _, group, step, *items = line.split()
        if len(items) != 14:
            raise ValueError(line)
        frame, focus, *flags = map(int, items[:10])
        yield group, dict(step=step, frame=frame, selected_bone=focus, bone_selected=flags[:4],
                          bone_edited=flags[4:], x=float(items[10]), rootX=float(items[11]),
                          undo=int(items[12]), redo=int(items[13]))


def include_tracks(log, samples):
    lines = [line for line in log.read_text(encoding="utf-8", errors="replace").splitlines()
             if line.startswith("TRACK_STATE ")]
    for line, (group, row) in zip(lines, samples, strict=True):
        _, kind, name, flags, *items = line.split()
        mask = int(flags)
        if (kind, name) != (group, row["step"]) or len(items) != 22 or not 0 <= mask < 16 or not mask & 1:
            raise ValueError(f"Unexpected track observation {line}")
        display, pending = map(int, items[-2:])
        if not 0 <= display <= 0xffffffff or not 0 <= pending <= 255:
            raise ValueError(f"Invalid display playback state at {group} {name}")
        cursors = list(map(int, items[:-2:2]))
        active = list(map(int, items[1:-2:2]))
        for i, (cursor, byte) in enumerate(zip(cursors, active, strict=True)):
            shift = 0 if i < 4 else 2
            if not (0 <= cursor <= 0xffffffff and 0 <= byte <= 255 and
                    (mask & (1 << shift) or not cursor) and (mask & (2 << shift) or not byte)):
                raise ValueError(f"Invalid track column at {group} {name} row {i}")
        # The stock observer only recorded the four bone cursors.
        row["kf"] = cursors[:4]
        row["tracks"] = dict(flags=mask, boneActive=active[:4], morphCursor=cursors[4:], morphActive=active[4:],
                             displayCursor=display, displayActive=pending)


def include_positions(log, samples):
    lines = [line for line in log.read_text(encoding="utf-8", errors="replace").splitlines()
             if line.startswith("LOCAL_POSE ")]
    for line, (group, row) in zip(lines, samples, strict=True):
        _, kind, name, *values = line.split()
        if kind != group or name != row["step"] or len(values) != 12:
            raise ValueError(f"Unexpected local pose observation {line}")
        row["positions"] = [list(map(float, values[i:i+3])) for i in range(0, 12, 3)]
        if row["positions"][1][0] != row["x"]:
            raise ValueError(f"Different X values for {group} {name}")


def pose_file(path, registered_keys=False, local_morphs=False, morph_keys=False, display_keys=False):
    """Decode the four-bone PMM v2 fixture in file order, excluding any MMS trailer."""
    data = path.read_bytes()
    cursor = 0

    def take(fmt):
        nonlocal cursor
        record = struct.Struct("<" + fmt)
        values = record.unpack_from(data, cursor)
        cursor += record.size
        return values

    def track(fmt, count):
        for _ in range(count):
            take(fmt)
        extra, = take("I")
        for _ in range(extra):
            take("I" + fmt)

    head = take("30siiif9BB")
    if head[0].split(b"\0", 1)[0] != b"Polygon Movie maker 0002" or head[-2:] != (1, 0):
        raise ValueError("Expected a one-model PMM v2 with slot zero")
    for _ in range(2):
        take(f'{take("B")[0]}s')
    take("256sB")
    for expected in (4, 6):
        if take("I") != (expected,):
            raise ValueError("Unexpected member count")
        for _ in range(expected):
            take(f'{take("B")[0]}s')
    if take("IIii") != (0, 2, -1, 1):
        raise ValueError("Unexpected IK or parent tracks")
    take("BBi4i")
    take(f'{take("B")[0]}Bii')
    def bone_key(slot):
        frame, prev, following, curves, *values = take("III16s7fBB")
        # PMM groups bytes by channel, while the editor groups them
        # by control point component across all four channels.
        interpolation = bytes(curves[lane * 4 + component] for component in range(4) for lane in range(4))
        return dict(slot=slot, frame=frame, previous=prev, next=following,
                    interpolation=interpolation.hex(), translation=values[:3], rotation=values[3:7],
                    selected=values[7], disabled=values[8])

    pool = {slot: bone_key(slot) for slot in range(4)}
    extra, = take("I")
    for _ in range(extra):
        slot, = take("I")
        if slot in pool:
            raise ValueError("Duplicate bone key slot in PMM")
        pool[slot] = bone_key(slot)
    if morph_keys:
        def morph_key(slot):
            frame, prev, following, weight, selected = take("IIIfB")
            if not math.isfinite(weight):
                raise ValueError("Invalid registered expression weight")
            return dict(slot=slot, frame=frame, previous=prev, next=following, weight=weight,
                        bits=struct.pack("<f", weight).hex(), selected=selected)

        morph_pool = {slot: morph_key(slot) for slot in range(6)}
        extra, = take("I")
        for _ in range(extra):
            slot, = take("I")
            if slot in morph_pool:
                raise ValueError("Duplicate morph key slot")
            morph_pool[slot] = morph_key(slot)
    else:
        track("IIIfB", 6)
    if display_keys:
        def display_key(slot):
            frame, prev, following, visible, m0, b0, m1, b1, selected = take("IIIB4iB")
            return dict(slot=slot, frame=frame, previous=prev, next=following, visible=visible,
                        selected=selected, parents=[[m0, b0], [m1, b1]])

        display_pool = {0: display_key(0)}
        extra, = take("I")
        for _ in range(extra):
            slot, = take("I")
            if slot in display_pool:
                raise ValueError("Duplicate display key slot in PMM")
            display_pool[slot] = display_key(slot)
    else:
        track("IIIB4iB", 1)
    rows = [take("7fBBB") for _ in range(4)]
    weights = take("6f")
    take("8iBfBB")  # Two external parents and model settings.
    track("III7fii24sBiB", 1)
    take("9fB")
    track("III6fB", 1)
    take("6fBi")
    if take("B") != (0,):
        raise ValueError("Expected no accessories")
    take("4i4B2iB256s3i256si3i256s4BfiifB")  # Playback, media and shadow settings.
    mode, gravity = take("Bf")
    if mode > 3 or not 0 < gravity < 100:
        raise ValueError("Invalid physics configuration in pose fixture")
    pose = dict(mode=mode, rotations=[list(row[3:7]) for row in rows], disabled=[row[7] for row in rows],
                positions=[list(row[:3]) for row in rows], edited=[row[8] for row in rows],
                selected=[row[9] for row in rows])
    if local_morphs:
        pose["weights"] = list(weights)
    if display_keys:
        pose["displayKeys"] = []
        slot = 0
        previous, frame = None, None
        while True:
            key = display_pool.pop(slot, None)
            if (not key or (not slot and key["frame"]) or
                    (slot and (key["previous"] != previous or key["frame"] <= frame))):
                raise ValueError("Invalid display key links in PMM")
            pose["displayKeys"].append(key)
            if not key["next"]:
                break
            previous, slot, frame = slot, key["next"], key["frame"]
        if display_pool:
            raise ValueError("Unreachable display keys in PMM")
    if morph_keys:
        pose["morphKeys"] = []
        for index in range(6):
            slot = index
            previous, frame = None, None
            while True:
                key = morph_pool.pop(slot, None)
                if not key or (slot != index and (slot < 6 or key["previous"] != previous or key["frame"] <= frame)):
                    raise ValueError("Invalid morph key links in PMM")
                pose["morphKeys"].append(dict(index=index, **key))
                if not key["next"]:
                    break
                previous, slot, frame = slot, key["next"], key["frame"]
        if morph_pool:
            raise ValueError("Unreachable morph keys in PMM")
    if registered_keys:
        pose["keys"] = []
        for bone in range(4):
            slot = bone
            previous, frame = None, None
            while True:
                key = pool.pop(slot, None)
                if not key or (slot != bone and (slot < 4 or key["previous"] != previous or key["frame"] <= frame)):
                    raise ValueError("Invalid bone key links in PMM")
                pose["keys"].append(dict(index=bone, **key))
                if not key["next"]:
                    break
                previous, slot, frame = slot, key["next"], key["frame"]
        if pool:
            raise ValueError("Unreachable bone keys in PMM")
    return pose


def include_display_keys(log, samples, source, original):
    # These samples only edit bone poses. The original PMM supplies the
    # display records and signed parent pairs, including the selection byte.
    lines = (line.split() for line in log.read_text(encoding="utf-8", errors="replace").splitlines()
             if line.startswith(("DISPLAY_KEY_COUNT ", "DISPLAY_KEY ")))
    for group, row in samples:
        tag, kind, name, count, ik, parents = next(lines, ())
        expected = original if group in ("reopenSteps", "numeric") else source
        if (tag != "DISPLAY_KEY_COUNT" or (kind, name) != (group, row["step"]) or
                (int(count), int(ik), int(parents)) != (len(expected["displayKeys"]), 0, 2)):
            raise ValueError(f"Unexpected display key shape at {group} {row['step']}")
        keys = row["displayKeys"] = []
        for _ in range(int(count)):
            tag, kind, step, *values = next(lines, ())
            if tag != "DISPLAY_KEY" or (kind, step) != (group, name) or len(values) != 11:
                raise ValueError(f"Unexpected display key row at {group} {name}")
            slot, frame, prev, following, visible, selected, flags, m0, b0, m1, b1 = map(int, values)
            if flags != 2:  # MMS_DISPLAY_KEY_HAS_PARENTS only, even when a pair is zero.
                raise ValueError(f"Missing or unexpected display columns at {group} {name}")
            keys.append(dict(slot=slot, frame=frame, previous=prev, next=following, visible=visible,
                             selected=selected, parents=[[m0, b0], [m1, b1]]))
        if keys != expected["displayKeys"]:
            raise ValueError(f"Registered display key mismatch at {group} {name}")
    if next(lines, None):
        raise ValueError("Extra registered display sample")


def compare_files(log, samples, stock, saved, registered_keys=False, local_morphs=False, morph_keys=False,
                  display_keys=False):
    if digest(saved) != stock["savedFile"]["sha256"]:
        raise ValueError("Expected the stock application's saved PMM")
    source, original, copy = (pose_file(p, registered_keys, local_morphs, morph_keys, display_keys) for p in
                              (log.parent / "edits.pmm", saved, log.parent / "pose-copy.pmm"))
    lines = [line.split() for line in log.read_text(encoding="utf-8", errors="replace").splitlines()
             if line.startswith("POSE_PHYSICS ")]
    observations = {}
    for fields, (group, row) in zip(lines, samples, strict=True):
        _, kind, name, mode, *values = fields
        if (kind, name) != (group, row["step"]) or len(values) != 20:
            raise ValueError("Unexpected physics sample")
        observations[group, name] = dict(
            mode=int(mode), disabled=list(map(int, values[::5])),
            rotations=[list(map(float, values[i+1:i+5])) for i in range(0, 20, 5)],
            positions=row["positions"], edited=row["bone_edited"], selected=row["bone_selected"])
    if registered_keys:
        lines = (line.split() for line in log.read_text(encoding="utf-8", errors="replace").splitlines()
                 if line.startswith(("POSE_KEY_COUNT ", "POSE_KEY ")))
        for group, row in samples:
            tag, kind, name, count = next(lines)
            if tag != "POSE_KEY_COUNT" or (kind, name) != (group, row["step"]) or int(count) < 4:
                raise ValueError("Unexpected registered key count")
            keys = observations[group, name]["keys"] = []
            for _ in range(int(count)):
                tag, kind, step, bone, slot, frame, prev, following, selected, disabled, curves, *values = next(lines)
                if (tag != "POSE_KEY" or (kind, step) != (group, name) or len(values) != 7 or
                        len(bytes.fromhex(curves)) != 16):
                    raise ValueError("Unexpected registered key sample")
                channels = list(struct.unpack("<7f", struct.pack("<7f", *map(float, values))))
                keys.append(dict(index=int(bone), slot=int(slot), frame=int(frame), previous=int(prev),
                                 next=int(following), interpolation=curves, translation=channels[:3],
                                 rotation=channels[3:], selected=int(selected), disabled=int(disabled)))
        if next(lines, None):
            raise ValueError("Extra registered key sample")
    if local_morphs:
        lines = (line.split() for line in log.read_text(encoding="utf-8", errors="replace").splitlines()
                 if line.startswith("LOCAL_MORPHS "))
        for fields, (group, row) in zip(lines, samples, strict=True):
            _, kind, name, *values = fields
            if (kind, name) != (group, row["step"]) or len(values) != 6:
                raise ValueError("Unexpected local expression sample")
            weights = list(struct.unpack("<6f", struct.pack("<6f", *map(float, values))))
            if not all(map(math.isfinite, weights)):
                raise ValueError("Invalid expression weight")
            observations[group, name]["weights"] = weights
    if morph_keys:
        # The fixture edits bones and local values only. Check every sample
        # against the original serialized keys, including the selection byte.
        lines = (line.split() for line in log.read_text(encoding="utf-8", errors="replace").splitlines()
                 if line.startswith(("MORPH_KEY_COUNT ", "MORPH_KEY ")))
        for group, row in samples:
            tag, kind, name, count = next(lines)
            expected = original if group == "reopenSteps" else source
            if (tag != "MORPH_KEY_COUNT" or (kind, name) != (group, row["step"]) or
                    int(count) != len(expected["morphKeys"])):
                raise ValueError("Unexpected morph key count")
            keys = observations[group, name]["morphKeys"] = []
            for _ in range(int(count)):
                tag, kind, step, index, slot, frame, prev, following, weight, selected = next(lines)
                if tag != "MORPH_KEY" or (kind, step) != (group, name):
                    raise ValueError("Unexpected registered morph sample")
                bits = struct.pack("<f", float(weight))
                keys.append(dict(index=int(index), slot=int(slot), frame=int(frame), previous=int(prev),
                                 next=int(following), weight=struct.unpack("<f", bits)[0],
                                 bits=bits.hex(), selected=int(selected)))
            if keys != expected["morphKeys"]:
                raise ValueError(f"Registered morph key mismatch at {group} {name}")
        if next(lines, None):
            raise ValueError("Extra registered morph sample")
    if display_keys:
        include_display_keys(log, samples, source, original)
        for group, row in samples:
            observations[group, row["step"]]["displayKeys"] = row["displayKeys"]
    # These are serialized values, not live samples from the original observer.
    checks = {"input": (source, observations["steps", "open"]),
              "saved": (original, observations["saveSteps", "saved"]),
              "file": (original, copy),
              "reopened": (original, observations["reopenSteps", "open"])}
    mismatch = {k: [field for field in a if a[field] != b[field]] for k, (a, b) in checks.items()}
    return dict(input=source, stockSaved=original, mmsSaved=copy,
                mismatch=mismatch, passed=not any(mismatch.values()))


def compare_mixed_morph(directory):
    # This is an MMS command round trip. The stock samples are read-only.
    before, after = directory / "registered-morph.pmm", directory / "mixed-morph.pmm"
    expected = pose_file(before, True, True, True)
    actual = pose_file(after, True, True, True)
    root, = [row for row in expected["morphKeys"] if row["slot"] == 1]
    if (root["index"], root["frame"], root["bits"], expected["weights"][1]) != (1, 0, "00000000", -.375):
        raise ValueError("Unexpected mixed expression source")
    root.update(weight=-.625, bits=struct.pack("<f", -.625).hex())
    expected["weights"][1] = 1.25
    mismatch = [field for field in expected if expected[field] != actual[field]]
    return dict(before=digest(before), after=digest(after), weights=actual["weights"],
                morphKeys=actual["morphKeys"], mismatch=mismatch, passed=not mismatch)


def compare(stock_path, mms_path, local_poses=False, stock_saved_pmm=None, registered_keys=False, local_morphs=False,
            morph_keys=False, mixed_morph=False, track_states=False, display_keys=False):
    if (registered_keys or local_morphs or morph_keys or display_keys) and not stock_saved_pmm:
        raise ValueError("Registered keys and local morphs require the stock saved PMM")
    stock = json.loads(stock_path.read_bytes())
    summary = json.loads(mms_path.read_bytes())
    case, = [c for c in summary["cases"] if c.get("model") == "edits"]
    log = Path(case["log"])
    assets = log.parent / "UserFile/Model"
    if not case["passed"] or case["exit"] or case["sha256"] != stock["inputFile"]["sha256"]:
        raise ValueError("Require successful MMS run with the same PMM")
    for key, path in (("input", log.parent / "edits.pmm"), ("mesh", assets / "model.pmx"),
                      ("texture", assets / "color.bmp")):
        if digest(path) != stock["host"][key]:
            raise ValueError(f"Mismatched {key}")
    samples = list(read_samples(log))
    if local_poses:
        include_positions(log, samples)
    if track_states:
        include_tracks(log, samples)
    numeric = [row for group, row in samples if group == "numeric"]
    if [row["step"] for row in numeric] != ["apply", "undo", "redo", "next", "back"]:
        raise ValueError("Missing MMS numeric pose checks")
    pairs = []
    fields = ("frame", "selected_bone", "bone_selected", "bone_edited")
    if track_states:
        fields += ("kf",)
    original = []
    for group, size in (("steps", 14), ("saveSteps", 7), ("reopenSteps", 12)):
        if len(stock[group]) != size:
            raise ValueError(f"Incomplete stock trace {group}")
        original.extend((group, row) for row in stock[group])
    for (group, row), (kind, actual) in zip(original, samples[:-len(numeric)], strict=True):
        if kind != group or row["step"] != actual["step"]:
            raise ValueError(f"Unexpected sample {kind} {actual['step']}")
        diff = [key for key in fields if row[key] != actual[key]]
        if not math.isclose(row["x"], actual["x"], rel_tol=0, abs_tol=1e-5):
            diff.append("x")
        compared = {key: row[key] for key in (*fields, "x")}
        if local_poses:
            compared["positions"] = row["positions"]
            for bone, (expected, observed) in enumerate(zip(row["positions"], actual["positions"], strict=True)):
                for axis, (a, b) in enumerate(zip(expected, observed, strict=True)):
                    if not math.isclose(a, b, rel_tol=0, abs_tol=1e-5):
                        diff.append(f"positions[{bone}][{axis}]")
        pairs.append(dict(group=group, step=row["step"], command=row["command"],
                          stock=compared, mms=actual, mismatch=diff))
    result = dict(stock=digest(stock_path), host=summary["host"], plugin=summary["plugin"], log=digest(log),
                  saved=digest(log.parent / "pose-copy.pmm"), steps=pairs, numeric=numeric,
                  matched=sum(not pair["mismatch"] for pair in pairs),
                  passed=all(not pair["mismatch"] for pair in pairs))
    if stock_saved_pmm:
        if not local_poses:
            raise ValueError("File comparisons require --local-poses")
        result["files"] = compare_files(log, samples, stock, stock_saved_pmm, registered_keys, local_morphs,
                                        morph_keys, display_keys)
        result["passed"] &= result["files"]["passed"]
    if mixed_morph:
        result["mixedMorph"] = compare_mixed_morph(log.parent)
        result["passed"] &= result["mixedMorph"]["passed"]
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stock-saved-pmm", type=Path, help="also check serialized mode, quaternion and pose flags")
    parser.add_argument("--registered-keys", action="store_true",
                        help="also compare registered key channels, links, interpolation and flags from mms.pose")
    parser.add_argument("--local-morphs", action="store_true", help="compare all six serialized morph weights")
    parser.add_argument("--morph-keys", action="store_true", help="check all registered expression keys at each step")
    parser.add_argument("--mixed-morph", action="store_true", help="check the separate MMS key and local weight round trip")
    parser.add_argument("--track-states", action="store_true", help="compare raw bone cursors with the stock observer")
    parser.add_argument("--display-keys", action="store_true",
                        help="compare display keys and both parent pairs with the original PMM at every step")
    parser.add_argument("--local-poses", action="store_true",
                        help="require ordinary mms.pose reads of all translation components on all four bones")
    for name in ("stock", "mms", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    result = compare(args.stock, args.mms, args.local_poses, args.stock_saved_pmm,
                     args.registered_keys, args.local_morphs, args.morph_keys, args.mixed_morph, args.track_states,
                     args.display_keys)
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"Matched {result['matched']}/{len(result['steps'])} stock observations")
    if "files" in result:
        print("Serialized pose differences", result["files"]["mismatch"])
    if "mixedMorph" in result:
        print("Mixed expression differences", result["mixedMorph"]["mismatch"])
    for pair in result["steps"]:
        if pair["mismatch"]:
            print(pair["group"], pair["step"], *pair["mismatch"])
    raise SystemExit(0 if result["passed"] else 1)
