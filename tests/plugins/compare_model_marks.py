"""Compare MMD 9.32 list operations with the ordinary MMS selection probe."""
import argparse
import hashlib
import json
from pathlib import Path

FIELDS = ("selected_bone", "bone_selected", "config_track_visible", "morph_panel_index", "morphMarks")
STEPS = ("morph1", "morph2", "bone1", "morph1-return", "bone1-repeat", "facial", "facial-again",
         "display", "root", "display-again", "bone2", "morph2-control", "display-return")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def compare(stock_path, summary_path):
    stock = json.loads(stock_path.read_bytes())
    summary = json.loads(summary_path.read_bytes())
    case, = (c for c in summary["cases"] if c.get("model") == "reference")
    log = Path(case["log"])
    mesh = digest(log.parent / "members.pmx")
    if not case["passed"] or case["exit"] or mesh != stock["host"]["mesh"] or mesh != case["sha256"]:
        raise ValueError("Require a passing reference probe and identical PMX bytes")
    if digest(Path(__file__).resolve().parents[3] / "refs/mmd_plugin.h") != stock["host"]["reference"]:
        raise ValueError("The header no longer matches the stock observation")
    if digest(Path(stock["observerRun"]) / "readout.txt") != stock["readout"]:
        raise ValueError("The stock readout changed")
    steps = stock["steps"]
    if [s["step"] for s in steps] != ["open", "repeat", "layout", *STEPS]:
        raise ValueError("Missing or reordered original observations")
    observed = []
    for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line.startswith("MODEL_MARK "):
            continue
        _, name, *values = line.split()
        v = list(map(int, values))
        if len(v) != 14:
            raise ValueError(line)
        observed.append(dict(step=name, selected_bone=v[0], activeBone=v[1], bone_selected=v[2:6],
                             config_track_visible=v[6], morph_panel_index=v[7:11], morphMarks=v[11:13],
                             combo=v[13]))
    if [s["step"] for s in observed] != ["setup", *STEPS]:
        raise ValueError("Missing or reordered probe operations")
    pairs = []
    for original, mms in zip(steps[2:], observed, strict=True):
        mismatch = [key for key in FIELDS if original[key] != mms[key]]
        selected = [i for i, flag in enumerate(mms["bone_selected"]) if flag]
        if selected != ([] if mms["activeBone"] == -1 else [mms["activeBone"]]):
            mismatch.append("activeBone")
        if mms["combo"] != mms["morph_panel_index"][3]:
            mismatch.append("combo")
        pairs.append({"step": original["step"], "stock": {k: original[k] for k in FIELDS},
                      "mms": mms, "mismatch": mismatch})
    return {"mesh": mesh, "stock": digest(stock_path), "host": summary["host"], "plugin": summary["plugin"],
            "log": digest(log), "setup": pairs[0], "steps": pairs[1:],
            "matched": sum(not p["mismatch"] for p in pairs[1:]), "passed": all(not p["mismatch"] for p in pairs)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stock", type=Path, required=True)
    parser.add_argument("--mms", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    result = compare(args.stock, args.mms)
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"Matched {result['matched']}/{len(STEPS)} operations, setup differences {result['setup']['mismatch']}")
    raise SystemExit(0 if result["passed"] else 1)
