"""Check the mixed PMX fixture's raw and identity-mapped replays against MMD 9.32.

The observer sees a classic projection on both hosts. Its table is not the MMS
input grid. Check the projections and the effects of the gestures separately.
"""
import argparse
import json
from pathlib import Path

from compare_curve_rate_state import digest, require


# Provenance of the archived reference and its controlled PMX / PMM pair.
# The fixture has no other model or accessory. Its two mixed groups each
# reference morph 0 and bone 1, in opposite orders in the original PMX.
REFERENCE = {
    "host": "07516fd3bf1e6b1339836b6773a156f61bdd6f848eeb621fdda012375df313a1",
    "reader": "a0c5192a247dc7db56d8c5e08d8ea9d7d974b905873438a1ec6ee9cd5c3252ad",
    "lua": "d38a5da5333f20bc6ffd265032e2e6b4d4cc3aab23e05f6be1088bd2c9e675c3",
    "input": "32963b09caef63dd6f550ed47175ae3568c0d07a0eb768484756638e9becee5d",
    "mesh": "f98e8482bced8924e41044e7cbb45ac00ca8cd2c9942991f5ffe4bf14828580f",
    "texture": "f0e6271d33dab8669a30f9f48cc20a698fd45bb8bf5b18d5d233f38506dfa4e1",
}
EXTENT = 200
KINDS = ("morph", "bone", "config")
PHASES = ("select", "selected", "press", "move", "return", "release")
FOLDS = {f"{op}{row}": row for row in (2, 5, 7, 3, 6) for op in ("toggle", "restore")}
FOLDS.update({"close-first": 5, "close-both": 6})
GESTURES = {"row4": 4, "row7": 7, "row8": 8, "both-closed": 6}
STEPS = ["open", "repeat", "layout",
         *(f"row{row}-{phase}" for row in (4, 7, 8) for phase in PHASES),
         "cleared", "scroll-down", "scroll-back", *FOLDS,
         *("both-closed-" + phase for phase in PHASES)]


def fields(pairs):
    result = dict(pairs)
    require(len(pairs) == len(result), "duplicate JSON field")
    return result


def capture(folder, stock):
    report = json.loads((folder / "result.json").read_bytes(), object_pairs_hook=fields)
    desktop = report["desktop"]
    require(report["kind"] == ("stock" if stock else "mms") and report["variant"] == "mixed" and
            report["steps"] == STEPS and report["exit"] == 0 and report["unchanged"] is True and
            not report.get("error") and report["verified_desktop"] == desktop["desktop"] and
            report["pid"] == desktop["pid"] == desktop["enumeratedMainWindow"]["pid"] and
            desktop["hwnd"] == desktop["enumeratedMainWindow"]["hwnd"] and
            (report["hidden"] is True if stock else desktop["receivesInput"] is False),
            f"{folder}: invalid replay, sequence or desktop")
    plugin = "plugin" if stock else "PLUGINS/LEGACY"
    files = {"reader": f"{plugin}/ClassicReader/ClassicReader.dll", "lua": f"{plugin}/MMDLua/MMDLua.dll",
             "input": "sample.pmm", "mesh": "UserFile/Model/model.pmx", "texture": "UserFile/Model/color.bmp"}
    if not stock:
        files.update(host="MikuMikuStudio.exe", facade="MMDFacade.dll")
    elif (folder / "MikuMikuDance.exe").exists():
        files.update(host="MikuMikuDance.exe")
    hashes = {key: digest(folder / name) for key, name in files.items()}
    hashes["reference"] = digest(Path(__file__).resolve().parents[3] / "refs/mmd_plugin.h")
    require(all(report[key] == value for key, value in hashes.items()) and
            all(report[key] == value for key, value in REFERENCE.items() if stock or key != "host"),
            f"{folder}: inputs, reader or binary do not match")
    path = folder / "readout.txt"
    samples = [json.loads(line, object_pairs_hook=fields) for line in path.read_bytes().splitlines()]
    require(len(samples) == len(STEPS), f"{folder}: missing or extra observations")
    return dict(hashes, host=report["host"], hostRetained="host" in files, readout=digest(path),
                receipt=digest(folder / "result.json"), edges=[report["beforeEdge"], report["afterEdge"]]), samples


def members(classic):
    # Keep each source occurrence (kind, index, source group) when regrouping.
    groups = [[] for _ in range(29)]
    for group in (3, 4):
        groups[2 if classic else group].append(("morph", 0, group))
        groups[group].append(("bone", 1, group))
    for group in range(5, 29):
        groups[group].append(("bone", 2, group))
    return groups


def layout(expanded, scroll, classic):
    groups = members(classic)
    rows = [("bone", 0, 0), ("config", 0, 1)]
    for g in range(2, len(groups)):
        rows.append(("header", g, g))
        if expanded[g]:
            rows.extend(groups[g])
    visible = rows[:1] + rows[1 + scroll:EXTENT + scroll]
    tree, nodes = [0] * EXTENT, [0] + [-999] * (EXTENT - 1)
    links = {"bone": [0] * 4, "morph": [0] * 6}
    for line, (kind, index, group) in enumerate(visible):
        if kind in ("header", "config"):
            tree[line] = group
            if not expanded[group]:
                for child, target, _ in groups[group]:
                    links[child][target] = -line
        else:
            nodes[line] = index if kind == "bone" else -1 - index
            links[kind][index] = line
    return visible, dict(list_row_count=len(rows), row_tree_index=tree, row_node=nodes,
                         config_track_row=int(scroll == 0), list_scroll=scroll, scroll=scroll,
                         bone_row_map=links["bone"], morph_row_map=links["morph"])


def hits(rows, keys, narrow):
    # Sparse encoding of the entire classic grid. Slots come from the PMM
    # chains. Repeated references draw only at the last visible link.
    tables = {k: {} for k in KINDS}

    def add(kind, line, slot=0, frame=0, marked=False):
        if narrow and frame > 9:
            return
        value = (-1 if marked else -2) if line < 0 else (slot or -10)
        tables[kind][frame * EXTENT + abs(line)] = value

    add("bone", 0)
    if rows["config_track_row"]:
        add("config", 1)
    for kind, count in (("bone", 4), ("morph", 6)):
        for i in range(count):
            line = rows[kind + "_row_map"][i]
            if line:
                add(kind, line, i)
    for kind, target, first, prev, after, key in (("morph", 0, 6, 7, 17, keys[0]), ("bone", 1, 4, 9, 16, keys[1])):
        line = rows[kind + "_row_map"][target]
        add(kind, line, first, prev)
        add(kind, line, first + 1, key[0], key[-1])
        add(kind, line, first + 2, after)
    return tables


def check_grid(runs, wanted, label):
    # Bound each run before using it. Empty background spans must match too.
    offset, seen = 0, 0
    for value, length in runs:
        require(type(length) is int and type(value) is int and 0 < length <= EXTENT ** 2 - offset,
                f"{label}: invalid run")
        if value:
            require(length <= len(wanted) - seen and
                    all(wanted.get(i) == value for i in range(offset, offset + length)),
                    f"{label}: unexpected hit at {offset}")
            seen += length
        offset += length
    require(offset == EXTENT ** 2 and seen == len(wanted), f"{label}: incomplete hit table")


def check_record(row, expected, tables, label):
    for field, value in expected.items():
        require(row[field] == value and json.dumps(row[field]) == json.dumps(value),
                f"{label}: inconsistent {field}")
    for kind, table in tables.items():
        check_grid(row["hit_grid_" + kind], table, label + "/" + kind)
    # The reader prints only presence and count for bone/morph bands.
    # A released 9.32 band may have a stale count without a pointer.
    require(len(row["bands"]) == 8 and all(b["list"] == [] and b["count"] in (0, 1) and
            b["present"] in (0, 1) and b["present"] <= b["count"] for b in row["bands"]),
            f"{label}: invalid band metadata")


def replay(folder, name):
    stock = name == "stock"
    receipt, samples = capture(folder, stock)
    narrow = receipt["edges"][0] < 510
    require(510 <= receipt["edges"][1] <= 650 and (not narrow or receipt["edges"][0] == 247),
            f"{folder}: unknown column range")
    fixed = dict(frame=0, left=0, camera=0, models=1, flags=[1, 0, 0, 0], modifiers=[0, 0],
                 bone_count=4, morph_count=6, keyframe_editor_toplevel_rows=29, morph_display_rows=2,
                 bone_display_rows=26, list_selected_bone=0, display_frame_rows=[1, 1], bone_list_row_names=1,
                 chainEnds=[7, 7, 7, 17, 9, 5, 5, 16], hit_grid_object=[[-1, EXTENT ** 2]])
    for key in ("camera", "light", "shadow", "physics"):
        fixed["hit_" + key] = [-1] * EXTENT

    expanded = [1] * 5 + [1, 0] * 12
    trace = {}
    for i, (step, row) in enumerate(zip(STEPS, samples)):
        old, _ = layout(expanded, 0, True)
        native, _ = layout(expanded, 0, stock)
        keys = [[12, 6, 8, .625, 0], [12, 4, 6, 1.5, 0]]
        point = [0, 0] if i < 2 or not narrow else [600, 315]
        anchor = [0, 0]
        action, phase = step.rsplit("-", 1) if "-" in step else (step, "")
        drag = mode = 0
        if i >= 21:
            point, anchor = [119, 167], [113, 22]
        if step in FOLDS or action in GESTURES:
            line = FOLDS[step] if step in FOLDS else GESTURES[action]
            actual = native.index(old[line]) if name == "mapped" else line
            kind, index, group = native[actual]
            trace[step] = dict(line=actual, kind=kind, index=index, group=group)
            y = 167 + 14 * actual
            if step in FOLDS:
                point = [12, y]
                if kind == "header":
                    expanded[group] ^= 1
            else:
                point = [288 if phase == "move" else 262, y]
                anchor = [256, y - 145]
                drag = int(phase not in ("selected", "release"))
                # At frame 12, this fixture has morph 0 and bone 1.
                # In MMS a folded mixed group hits both, even though
                # the external classic projection moved its morph out.
                targets = members(stock)[group] if kind == "header" and not expanded[group] else [native[actual]]
                for key_kind, target, _ in targets:
                    if (key_kind, target) in (("bone", 1), ("morph", 0)):
                        key = keys[int(key_kind == "bone")]
                        key[-1] = 1
                        key[0] = 14 if phase == "move" else 12
                        mode = int(phase in ("press", "move", "return"))
        _, rows = layout(expanded, int(step == "scroll-down"), True)
        expected = dict(fixed, **rows, step=i, drag=drag, mode=mode, pointer=point, previous=point,
                        anchor=anchor, modelKeys=keys)
        check_record(row, expected, hits(rows, keys, narrow and i < 2), f"{name}/{step}")
    return receipt, dict(zip(STEPS, samples)), trace


ROW_FIELDS = ("list_row_count", "list_scroll", "config_track_row", "row_tree_index", "row_node",
              "bone_row_map", "morph_row_map")
EFFECT_FIELDS = ("modelKeys", "mode", "drag", "chainEnds")
TABLE_FIELDS = tuple("hit_grid_" + k for k in KINDS)


def different(a, b, names):
    return [field for field in names if a[field] != b[field]]


def compare(stock, replayed, mapped):
    _, left, original = stock
    receipt, right, trace = replayed
    differences, actions = [], []
    for step in STEPS:
        old, new = left[step], right[step]
        fields = different(old, new, ROW_FIELDS + EFFECT_FIELDS + TABLE_FIELDS)
        if fields:
            differences.append(dict(step=step, fields=fields))
        if step in FOLDS or step.endswith("-select"):
            actions.append(dict(step=step, stock=original[step], mms=trace[step],
                                projectedRows=[old["list_row_count"], new["list_row_count"]]))
    # Check the same folding operation at different physical positions.
    # The first two observations precede the sidebar width adjustment.
    pairs = []
    for op in ("toggle", "restore"):
        for line in (2, 5, 7):
            source = f"{op}{line}"
            target = next(label for label in FOLDS if label.startswith(op) and
                          trace[label]["kind"] == "header" and trace[label]["group"] == original[source]["group"])
            require(not different(left[source], right[target], ROW_FIELDS + EFFECT_FIELDS + TABLE_FIELDS),
                    f"unmatched folding action {source} / {target}")
            pairs.append([source, target])

    rows = [entry["step"] for entry in differences if "list_row_count" in entry["fields"]]
    effects = [entry["step"] for entry in differences if "modelKeys" in entry["fields"]]
    require(rows == ([] if mapped else [STEPS[i] for i in (26, 28, 30, 32, *range(34, 42))]),
            "unexpected layout divergence")
    require(effects == (([] if mapped else STEPS[9:15]) + STEPS[36:]), "unexpected key divergence")
    return dict(capture=receipt, actions=actions, matchedHeaderActions=pairs, rowCountDifferences=rows,
                keyDifferences=effects, differences=differences,
                moveKeys={step: dict(stock=left[step]["modelKeys"], mms=right[step]["modelKeys"])
                          for step in STEPS if step.endswith("-move")})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("stock", "mms", "mapped", "output"):
        parser.add_argument("--" + name, type=Path, required=name != "mapped")
    args = parser.parse_args()
    stock = replay(args.stock, "stock")
    raw = replay(args.mms, "mms")
    report = dict(stock=stock[0], steps=STEPS, raw=compare(stock, raw, False),
                  scope="Classic view and frame 12 gestures of the pinned mixed model only. "
                        "Pointer coordinates and selection-band storage are not equivalent. "
                        "The final folded target also hits morph 0 on MMS: never forward that click.")
    if args.mapped:
        mapped = replay(args.mapped, "mapped")
        require(all(mapped[0][key] == raw[0][key] for key in ("host", "facade")),
                "mapped run has a different build")
        report["mapped"] = compare(stock, mapped, True)
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"PASS {len(STEPS)} samples per host. Raw layout differences: {len(report['raw']['rowCountDifferences'])}.")
    if args.mapped:
        print("Mapped layout differences: 0. Folded mixed key sets still differ on all six final observations.")


if __name__ == "__main__":
    main()
