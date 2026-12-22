"""Compare rate snapshots from read-only legacy observers with MMDLua packets."""
import argparse
import hashlib
import json
from pathlib import Path


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def lane(row, i):
    values = row["keys"][1]["interpolation"]
    return [v[i] for v in values]


def canvas(rate):
    x1, y1, x2, y2 = rate
    return [x1, 127 - y1, x2, 127 - y2]


def read_session(folder, stock, binaries):
    info = json.loads((folder / "result.json").read_bytes())
    rows = [json.loads(line) for line in (folder / "readout.txt").read_bytes().splitlines()]
    require(info["kind"] == "mms" and info["exit"] == 0 and not info.get("error"), folder)
    require(not info["desktop"]["receivesInput"] and
            info["desktop"]["desktop"] == info["verified_desktop"], "unverified desktop")
    for field in ("input", "lua", "reference"):
        require(info[field] == stock[field], field)
    for field, path in binaries.items():
        require(info[field] == digest(path), f"{folder}: changed {field}")
    require(info["reader"] == info["observer"] == info["retained_dll"], "observer identity")
    require(info["vmd"] == digest(folder / "MMDLua" / "motion.vmd"), "different input motion")
    require(len(info["steps"]) == len(rows), "incomplete capture")
    records = {}
    for index, (step, row) in enumerate(zip(info["steps"], rows)):
        name = step["label"]
        require(index == row["step"] and name not in records, name)
        records[name] = (step, row)
    return info, records


def check_gestures(info, records):
    origin = info["origin_hypothesis"]
    first = records["channel0"][1]
    require(first["single"] and first["keys"][1]["frame"] == records["open"][1]["frame"] + 33,
            "fixture must contain the selected VMD camera key")
    require(first["controls"] == canvas(lane(first, 0)), "imported camera X")
    presses, moves, anchors = 0, 0, 0
    for name, (event, row) in records.items():
        if not name.endswith("-down") or name == "empty-down":
            continue
        point = [p - o for p, o in zip(event["xy"], origin)]
        published = row["controls"]
        # MMS native Rate grips use ordered squares. Only the archived
        # channel snapshots below participate in the original comparison.
        handle = 0
        if all(0 <= p < 128 for p in point):
            for i in (0, 2):
                if all(abs(point[k] - published[i+k]) <= 4 for k in (0, 1)):
                    handle = i // 2 + 1
                    break
        require(row["drag"] == handle and row["single"], f"{name}: grip")
        up = records[name[:-4] + "up"][1]
        require(not up["drag"], f"{name}: release")
        presses += 1
        if not name.startswith("drag"):
            require(up["controls"] == published, f"{name}: click changed controls")
            continue
        require(handle == int(name[4]), f"{name}: wrong drag owner")
        event_move, moving = records[name[:-4] + "move"]
        moved = [p - o for p, o in zip(event_move["xy"], origin)]
        expected = list(published)
        expected[2 * handle - 2:2 * handle] = moved
        require(moving["drag"] == handle and moving["controls"] == expected and
                moving["keys"] == row["keys"], f"{name}: preview or premature commit")
        require(up["controls"] == expected and canvas(lane(up, 0)) == expected, f"{name}: commit")
        for i in range(1, 6):
            require(lane(up, i) == lane(row, i), f"{name}: changed channel {i}")
        moves += 1
        anchors += moving["mouse"] == event["xy"]
    copy = records["copy"][1]
    require(copy["edit"] == [[value] * 6 for value in lane(copy, 0)], "single-lane clipboard")
    for key in ("channel1", "back", "empty-down", "empty-up"):
        require(records[key][1]["edit"] == copy["edit"], f"{key}: lost clipboard")
    empty = records["empty-up"][1]
    require(not empty["single"] and not empty["drag"] and empty["controls"] == copy["controls"],
            "empty selection cache")
    return {"origin": origin, "presses": presses, "moves": moves, "mouseAtPressDuringMove": anchors}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--stock", type=Path, required=True)
    parser.add_argument("--release", type=Path, required=True)
    parser.add_argument("--channels", type=Path, required=True)
    parser.add_argument("--gestures", nargs="+", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    stock = json.loads(args.stock.read_bytes())
    binaries = {"host": args.release / "MikuMikuStudio.exe", "facade": args.release / "MMDFacade.dll",
                "reader": args.channels.parent / "HitReader.dll"}
    info, states = read_session(args.channels, stock, binaries)
    require(info["vmd"] == stock["vmd"], "stock VMD mismatch")
    packets = stock["archivedPackets"]
    require(len(packets) == 12, "missing MMDLua packets")
    comparisons = []
    for label, index in [("open", 0), ("channel0", 3)] + [
            (f"channel{i}-reference", i + 3) for i in range(1, 7)] + [("channel0-reference", 10)]:
        event, row = states[label]
        require(row["controls"] == packets[index]["controls"], label)
        if index:
            require(row["single"] == (event["combo"] != 6), f"{label}: current rate state")
            if event["combo"] < 6:
                require(row["controls"] == canvas(lane(row, event["combo"])), f"{label}: byte order")
        comparisons.append({"label": label, "packet": index, "canvas": row["controls"]})
    result = {"binaries": {k: digest(p) for k, p in binaries.items()}, "stock": digest(args.stock),
              "stockCanvas": comparisons, "mmsOnly": {}, "totalRows": len(states)}
    for folder in args.gestures:
        info, table = read_session(folder, stock, binaries)
        result["mmsOnly"][folder.name] = check_gestures(info, table)
        result["totalRows"] += len(table)
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print("Matched", len(comparisons), "archived control tuples. MMS-only gestures", result["mmsOnly"])


if __name__ == "__main__":
    main()
