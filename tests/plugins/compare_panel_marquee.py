"""Compare local panel candidate sets with the two recorded legacy marquee runs."""
import argparse
import hashlib
import json
from pathlib import Path
import re


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read_stock(folder):
    result = json.loads((folder / "result.json").read_bytes())
    data = folder / "readout.txt"
    samples = [json.loads(line) for line in data.read_bytes().splitlines()]
    require(result["exit"] == 0 and result["unchanged"] and
            result["desktop"]["pid"] == result["pid"] and
            result["verified_desktop"] == result["desktop"]["desktop"], f"Incomplete run in {folder}")
    require(len(samples) == len(result["steps"]) == 46 and
            all(v["step"] == i for i, v in enumerate(samples)), f"Missing steps in {folder}")
    return result, samples, digest(data)


def selected(sample):
    # Slot zero represents the four fixed global tracks. All other marked
    # slots must identify a non-root key on the corresponding track.
    keys = set()
    require(sample["frame"] == 2 and sample["camera"], "Unexpected mode or playhead")
    for slot, marks in enumerate(sample["marks"]):
        for kind, mark in enumerate(marks):
            if mark:
                frame = sample["frames"][slot][kind]
                require((slot == 0) == (frame == 0), "Invalid marked slot")
                keys.add((kind, frame))
    return keys


def compare(stock, repeat, mms):
    a, rows, first_digest = read_stock(stock)
    b, second, second_digest = read_stock(repeat)
    require(a["pid"] != b["pid"] or a["directory"] != b["directory"], "Two independent runs required")
    fields = ("host", "lua", "reader", "reference", "vmd", "steps")
    require(all(a[k] == b[k] for k in fields), "Different stock inputs or observation sequences")
    unstable = [i for i, (x, y) in enumerate(zip(rows, second)) if x["marks"] != y["marks"]]
    summary = json.loads(mms.read_bytes())
    panels = [c for c in summary["cases"] if c.get("model") == "panel"]
    require(len(panels) == 1 and panels[0]["sha256"] == a["vmd"], "Require identical panel motion")
    panel = panels[0]
    require(panel["passed"] and panel["exit"] == 0 and
            panel["desktop"] == panel["observedWindowDesktop"], "Panel trial failed")
    path = Path(panel["log"])
    log = path.read_text(encoding="utf-8")
    require("Timeline DLL panel marquee global PASS" in log, "Missing panel assertions")
    matches = re.findall(r"^Panel box step=(\d+) (preview|committed)=(\d+)(?: pixels=(\d+))?$", log, re.M)
    steps = [4, 5, 6, 7, 9, 13, 15, 17, 18, 19, 20, 21, 22, 23, 44]
    require([int(x[0]) for x in matches] == steps, "Missing, reordered or duplicate samples")
    checked = []
    for number, phase, bits, pixels in matches:
        i = int(number)
        require(i not in unstable, f"Unstable stock step {i}")
        require((phase == "committed") == a["steps"][i].startswith("release-"), f"Wrong phase {i}")
        identities = [(0, 0), (1, 0), (2, 0), (3, 0)] if i <= 7 else [(0, 4), (0, 6), (1, 4), (2, 4)]
        require(0 <= int(bits) < 16, f"Bad marker mask {i}")
        keys = {key for bit, key in enumerate(identities) if int(bits) & (1 << bit)}
        require(keys == selected(rows[i]) == selected(second[i]), f"Different logical keys at step {i}")
        if phase == "preview":
            # Folded roots share row zero, with camera repeated in row two.
            expected = (5 if keys else 0) if i <= 7 else int(bits)
            require(pixels and int(pixels) == expected, f"Wrong panel markers {i}")
        checked.append(dict(step=i, action=a["steps"][i], phase=phase, keys=sorted(keys),
                            pixelMask=int(pixels) if pixels else None))
    return dict(stock={k: a[k] for k in fields[:-1]}, readouts=[first_digest, second_digest],
                host=summary["host"], plugin=summary["plugin"], log=digest(path), unstable=unstable,
                matched=len(checked), observations=checked)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("stock", "repeat", "mms", "output"):
        parser.add_argument("--" + arg, type=Path, required=True)
    args = parser.parse_args()
    result = compare(args.stock, args.repeat, args.mms)
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f'Matched {result["matched"]} panel observations. Unstable stock steps {result["unstable"]}')
