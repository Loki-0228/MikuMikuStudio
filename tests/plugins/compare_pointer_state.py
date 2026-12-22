"""Check read-only editor samples in stock MMDLua and isolated MMS observations."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from compare_curve_rate_state import check_gestures, digest, read_session, require


def packet(report, index):
    # MMDLua Shared.h writes the pipe tag then four signed ints. This is the
    # wire format, independent of either application's in-process layout.
    saved = report["packets"][index]
    data = (Path(report["directory"]) / f"packet{index}.bin").read_bytes()
    require(saved["fromHost"] and saved["bytes"] == len(data) == 840860, "invalid pipe receipt")
    tag, *sample = struct.unpack_from("<I4i", data)
    require(tag == 1, "unexpected MMDLua packet type")
    return sample, hashlib.sha256(data).hexdigest()


def compare(stock, actual, binaries, count):
    require(stock["exit"] == actual["exit"] == 0 and actual["unchanged"], "session did not close cleanly")
    require(not actual["desktop"]["receivesInput"] and not actual.get("error"), "invalid replay")
    for key in ("host", "facade"):
        require(actual[key] == digest(binaries[key]), f"unexpected {key} build")
    require(stock["dll"] == actual["plugins"]["MMDLua"], "different plugin")
    for field in ("client", "input", "vmd", "clicks", "steps"):
        require(stock.get(field) == actual.get(field), f"mismatched {field}")
    require(len(stock["packets"]) == len(actual["packets"]) == count + 4, "incomplete trace")
    # Do not equate two uncontrolled startup positions. Compare only the
    # posted actions, excluding the final document reset.
    points = []
    for index in range(3, count + 3):
        original, before = packet(stock, index)
        replay, after = packet(actual, index)
        require(replay == original, f"sample {index}: stock {original}, MMS {replay}")
        if "clicks" in stock:
            require(original == stock["clicks"][index - 3] * 2, "unexpected row position")
        points.append(dict(index=index, sample=original, stockPacket=before, mmsPacket=after))
    return points


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--rows", type=Path, required=True, help="stock MMDLua row report")
    parser.add_argument("--selection", type=Path, required=True, help="folder of stock selection reports")
    parser.add_argument("--run", type=Path, required=True, help="MMS replays with pinned host and Facade")
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    run = args.run
    binaries = dict(host=run / "pinned/MikuMikuStudio.exe", facade=run / "pinned/MMDFacade.dll",
                    reader=run / "HitReader.dll")
    rows = json.loads(args.rows.read_bytes())
    pairs = {}
    for case, path, count in [
        ("rowposted", args.rows, 5),
        ("early", args.selection / "stock-repeat.json", 6),
        ("batch", args.selection / "stock-batch.json", 6),
        ("toggle", args.selection / "stock-toggle-repeat.json", 10),
    ]:
        stock = json.loads(path.read_bytes())
        require(stock["sha"] == rows["sha"] and stock["dll"] == rows["dll"], "different reference")
        actual = json.loads((run / f"MMDLua-{case}.json").read_bytes())
        pairs[case] = compare(stock, actual, binaries, count)

    reference = dict(input=rows["input"], lua=rows["dll"], reference=digest(args.reference))

    def observe(name):
        info, records = read_session(run / name, reference, binaries)
        require(info["unchanged"] and info["vmd"] == rows["vmd"], "changed fixture")
        return info, records

    info, records = observe("mms-pointer")
    require(info["client"][2:] == rows["client"], "different client area")
    for i, pair in enumerate(pairs["rowposted"]):
        event, value = records[f"row{i}"]
        require(event["xy"] == rows["clicks"][i] and value["mouse"] + value["prev"] == pair["sample"],
                "observer and MMDLua disagree on a row")
    moves = []
    for i in range(5):
        event, value = records[f"move{i}"]
        require(value["mouse"] == value["prev"] == event["xy"], "incorrect settled sample")
        moves.append(event["xy"])
    require([0, 0] in moves and any(x < 0 and y < 0 for x, y in moves), "missing signed samples")
    gestures = []
    for name in ("mms-grips-final", "mms-resized-smoke-pinned"):
        info, records = observe(name)
        gestures.append(check_gestures(info, records))
        for grip in (1, 2):
            press, down = records[f"drag{grip}-down"]
            motion, moving = records[f"drag{grip}-move"]
            require(press["xy"] != motion["xy"] and down["mouse"] == down["prev"] ==
                    moving["mouse"] == moving["prev"] == press["xy"], "unexpected native drag anchor")
    require(gestures[0]["origin"] != gestures[1]["origin"], "missing changed geometry")
    result = dict(referenceHost=rows["sha"], **reference, host=digest(binaries["host"]),
                  facade=digest(binaries["facade"]), pairs=pairs, mmsMoves=moves, mmsDrags=gestures)
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"PASS {sum(map(len, pairs.values()))} stock/MMS pointer samples, "
          f"{len(moves)} signed MMS moves, {sum(item['moves'] for item in gestures)} MMS drag anchors")


if __name__ == "__main__":
    main()
