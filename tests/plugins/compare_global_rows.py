"""Compare all four timeline row marks in archived and replayed MMDLua packets."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from compare_curve_rate_state import digest, require
from compare_pointer_state import compare as compare_actions


ROWS = ("camera", "light", "selfshadow", "gravity")
CLICKS = (1, 2, 3, 0, 2)
STEPS = {
    "rowposted": [f"{ROWS[row]}-{i}" for i, row in enumerate(CLICKS)],
    "early": ["press", "move", "return", "release", "root", "released-root"],
    "batch": ["press", "release", "press1", "release1", "press2", "release2"],
    "toggle": [f"{op}-{i}-{column}" for i, column in enumerate((4, 0, 0, 4, 4))
               for op in ("press", "release")],
}


def read_rows(report, index):
    saved = report["packets"][index]
    path = Path(report["directory"]) / f"packet{index}.bin"
    data = path.read_bytes()
    require(saved["fromHost"] and len(data) == saved["bytes"] == 840860 and
            data[:4].hex() == saved["type"] == "01000000", f"{path}: invalid pipe receipt")
    # Shared.h serializes frame, four interpolation bytes, 128 selection
    # bytes, output dimensions, length and 256 UTF-16 path units at the end.
    frame, *flags = struct.unpack_from("<i4x4B", data, -660)
    require(frame == saved["frame"] and all(v in (0, 1) for v in flags), f"{path}: invalid fields")
    has_path = "sample.pmm".encode("utf-16le") in data[-512:]
    require(has_path == saved["hasPath"], f"{path}: inconsistent path receipt")
    return flags, frame, has_path, hashlib.sha256(data).hexdigest()


def compare(case, stock, actual, binaries):
    # This checks the pinned builds, matching fixtures, session status, number
    # of packets and pointer positions for every posted gesture.
    actions = compare_actions(stock, actual, binaries, len(STEPS[case]))
    steps = ["open", "repeat", "drop", *STEPS[case], "new"]
    if case == "rowposted":
        require(stock["clicks"] == [[48, 167 + 14 * row] for row in CLICKS], "changed row sequence")
    else:
        require(stock["steps"] == steps, f"{case}: changed sequence")
    require(not stock.get("error") and stock["new"] == actual["new"], f"{case}: invalid reset")
    for report in (stock, actual):
        folder = Path(report["directory"])
        require(digest(folder / "sample.pmm") == report["input"] and
                digest(folder / "MMDLua/motion.vmd") == report["vmd"], f"{case}: modified fixture")
    staged = Path(actual["directory"])
    for key, path in binaries.items():
        require(digest(staged / path.name) == actual[key], f"{case}: modified {key}")
    require(digest(staged / "PLUGINS/LEGACY/MMDLua/MMDLua.dll") == stock["dll"], "modified plugin")
    pairs = []
    for index, step in enumerate(steps):
        label = f"{case}/{step}"
        original, frame, old_path, before = read_rows(stock, index)
        replay, current, new_path, after = read_rows(actual, index)
        expected_frame = 0 if step == "new" else (12 if case == "rowposted" else 2)
        require(frame == current == expected_frame, f"{label}: frame mismatch")
        require(step == "new" or (old_path and new_path), f"{label}: no active project")
        row = CLICKS[index - 3] if case == "rowposted" and 3 <= index < len(steps) - 1 else 0
        require(original == [int(i == row) for i in range(4)], f"{label}: stock flags {original}")
        require(replay == original, f"{label}: stock {original}, MMS {replay}")
        mask = sum(v << i for i, v in enumerate(replay))
        pair = dict(index=index, step=step, frame=frame, flags=original, mask=mask,
                    stockPacket=before, mmsPacket=after)
        if 3 <= index < len(steps) - 1:
            pair["pointer"] = actions[index - 3]["sample"]
        if step == "new":
            pair.update(stockHasSamplePath=old_path, mmsHasSamplePath=new_path)
        pairs.append(pair)
    return dict(input=stock["input"], vmd=stock["vmd"], client=stock["client"], pairs=pairs)


def compare_reader(folders, result, model):
    reader = "ClassicReader" if model else "HitReader"
    reports, observations = [], []
    for index, folder in enumerate(folders):
        report = json.loads((folder / "result.json").read_bytes())
        require(report["unchanged"] and report["exit"] == 0 and not report.get("error"),
                f"{folder}: incomplete fixture")
        plugins = "PLUGINS/LEGACY" if index else "plugin"
        files = dict(input="sample.pmm", lua=f"{plugins}/MMDLua/MMDLua.dll",
                     reader=f"{plugins}/{reader}/{reader}.dll",
                     mesh="UserFile/Model/model.pmx" if model else "UserFile/Accessory/triangle.x")
        if model:
            files["texture"] = "UserFile/Model/color.bmp"
        require(report["reference"] == result["reference"] and report["lua"] == result["lua"] and
                all(digest(folder / name) == report[key] for key, name in files.items()),
                f"{folder}: modified inputs or reader")
        if index:
            require(report["desktop"]["receivesInput"] is False and
                    report["facade"] == result["facade"] == digest(folder / "MMDFacade.dll") and
                    report["host"] == result["host"] == digest(folder / "MikuMikuStudio.exe") and
                    all(report[k] == reports[0][k] for k in [*files, "steps"]),
                    f"{folder}: different replay")
        else:
            # Some archived runs retained only the verified executable digest.
            binary = folder / "MikuMikuDance.exe"
            require(report["host"] == result["referenceHost"] and
                    (not binary.exists() or digest(binary) == report["host"]),
                    f"{folder}: different reference host")
        samples = [json.loads(line) for line in (folder / "readout.txt").read_bytes().splitlines()]
        require(len(samples) == len(report["steps"]) == (42 if model else 26), "missing reader steps")
        reports.append(report)
        observations.append(samples)
    pairs, differences = [], []
    for i, (step, left, right) in enumerate(zip(reports[0]["steps"], *observations)):
        require(left["step"] == right["step"] == i and left["models"] == right["models"] == int(model)
                and left["camera"] == right["camera"] == int(not model) and left["frame"] == right["frame"],
                f"{step}: inconsistent observation")
        expected = [int(model or i < 23), 0, 0, 0]
        require(left["flags"] == right["flags"] == expected, f"{step}: incorrect retained flags")
        pair = dict(step=step, flags=expected)
        if not model:
            require(left["objects"] == right["objects"] and left["active"] == right["active"],
                    f"{step}: changed object selection or keys")
            marks = [(o["slot"], o["order"]) for o in left["objects"] if o["rowSelected"]]
            pair.update(marks=marks, active=left["active"])
            if i < 23:
                require(not marks, f"{step}: unexpected accessory mark")
            else:
                slot, order = [(2, 0), (0, 1), (5, 3)][i - 23]
                require(step == f"name-{order}" and marks == [(slot, order)] and left["active"] == slot
                        and sum(bool(k[8]) for o in left["objects"] for k in o["keys"]) == 10,
                        f"{step}: expected a single name selection and ten selected keys")
        for field in ("pointer", "list_row_count"):
            if left.get(field) != right.get(field):
                differences.append(dict(step=step, field=field, stock=left[field], mms=right[field]))
        pairs.append(pair)
    return dict(reader=reports[0]["reader"], input=reports[0]["input"], pairs=pairs,
                clients=[r["client"] for r in reports], edges=[r["afterEdge"] for r in reports],
                observationsOutsideScope=differences)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--rows", type=Path, required=True, help="stock MMDLua row report")
    parser.add_argument("--selection", type=Path, required=True, help="folder of stock selection reports")
    parser.add_argument("--run", type=Path, required=True, help="MMS replays with pinned host and Facade")
    parser.add_argument("--reference", type=Path, required=True, help="reference mmd_plugin.h")
    parser.add_argument("--output", type=Path, required=True)
    for case in ("accessory", "model"):
        parser.add_argument("--" + case, type=Path, nargs=2, metavar=("STOCK", "MMS"))
    args = parser.parse_args()
    binaries = dict(host=args.run / "pinned/MikuMikuStudio.exe", facade=args.run / "pinned/MMDFacade.dll")
    rows = json.loads(args.rows.read_bytes())
    cases = {}
    for case, path in [
        ("rowposted", args.rows),
        ("early", args.selection / "stock-repeat.json"),
        ("batch", args.selection / "stock-batch.json"),
        ("toggle", args.selection / "stock-toggle-repeat.json"),
    ]:
        stock = json.loads(path.read_bytes())
        require(stock["sha"] == rows["sha"] and stock["dll"] == rows["dll"], "different reference")
        actual = json.loads((args.run / f"MMDLua-{case}.json").read_bytes())
        cases[case] = compare(case, stock, actual, binaries)
    total = sum(len(case["pairs"]) for case in cases.values())
    result = dict(referenceHost=rows["sha"], lua=rows["dll"], reference=digest(args.reference),
                  host=digest(binaries["host"]), facade=digest(binaries["facade"]), order=ROWS,
                  scope="Retained marks only. No multi-selection, writes, coordinate or path equivalence.",
                  samples=total, cases=cases)
    for name, folders in (("accessory", args.accessory), ("model", args.model)):
        if folders:
            cases[name] = compare_reader(folders, result, name == "model")
            total += len(cases[name]["pairs"])
    result["samples"] = total
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"PASS {total} stock/MMS global row samples, {len(CLICKS)} row clicks, "
          f"{sum(map(len, STEPS.values())) - len(CLICKS)} pipe key actions, {len(STEPS)} resets")


if __name__ == "__main__":
    main()
