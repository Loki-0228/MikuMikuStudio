"""Run the ordinary UI DLL against fresh camera and model fixtures on isolated desktops."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

from run_geometry_probe import p, pmd, pmx, text


def mixed_members(reference=False):
    # Build a controlled PMX with an empty Facial header and a repeated
    # expression under two custom headers. The last bone remains unlisted.
    model = pmx(include_face_row=True, include_bone_row=True)

    def table(groups):
        data = bytearray(p("<i", len(groups)))
        for title, special, references in groups:
            data += text(title) + text(title) + p("<Bi", special, len(references))
            for kind, target in references:
                data += p("<Bb", kind, target)
        return data + p("<ii", 0, 0)

    previous = table([("Root", 1, []), ("Expressions", 1, [(1, 0)]), ("Bones", 0, [(0, 1)])])
    if not model.endswith(previous):
        raise ValueError("unexpected PMX display groups")
    if reference:
        # Same authored input as the 9.32 list-selection comparison.
        groups = [("Root", 1, []), ("Facial", 1, []),
                  ("MixA", 0, [(1, 1), (0, 1)]), ("MixB", 0, [(0, 1), (1, 2)])]
        groups.extend((f"Tail{i:02}", 0, [(0, 2)]) for i in range(24))
        return model[:-len(previous)] + table(groups)
    return model[:-len(previous)] + table([
        ("Root", 1, []), ("Facial", 1, []),
        ("MixA", 0, [(1, 1), (0, 1)]), ("MixB", 0, [(0, 1), (1, 2), (1, 1)])])


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, default=Path("build/modern"))
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--private-desktop", action="store_true",
                        help="create a separate non-input desktop and verify each host window from the runner")
    parser.add_argument("--model", choices=("pmx", "pmd", "reference", "members", "morph21"), action="append")
    parser.add_argument("--bone-project", type=Path,
                        help="original bone edit comparison PMM with its adjacent UserFile/Model assets")
    parser.add_argument("--panel-motion", type=Path,
                        help="four-key global VMD from the original timeline observer, imported at frame two")
    parser.add_argument("--check-access", action="store_true",
                        help="also check mixed display groups and restricted capability profiles")
    parser.add_argument("--check-workspace-policy", action="store_true",
                        help="also verify native fallback in safe mode and with replacement disabled")
    args = parser.parse_args()
    if args.private_desktop:
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
        from private_ui_desktop import gui_test_host, private_desktop
    build, output = args.build.resolve(), args.output.resolve()
    binary = build / "tests/ui-catalog-host/Release/ui_catalog_host_tests.exe"
    probe = build / "tests/plugins/ui_catalog/Release/ui_catalog_probe.dll"
    facade = build / "Release/MMDFacade.dll"
    report = {"host": digest(binary), "plugin": digest(probe), "facade": digest(facade), "cases": []}
    output.mkdir(parents=True, exist_ok=False)
    profiles = list(args.model or (() if args.bone_project or args.panel_motion or args.check_workspace_policy else ("pmx", "pmd")))
    if args.panel_motion:
        profiles.insert(0, "panel")
    if args.bone_project:
        profiles.append("edits")
        if args.check_access:
            profiles.append("tracks")
    if args.check_access:
        profiles.extend(("members", "reference", "settings", "handles", "noinput", "nocommand"))
        profiles = list(dict.fromkeys(profiles))
    if args.check_workspace_policy:
        profiles.extend(("safe-ui", "workspace-disabled"))
    for kind in profiles:
        root = output / ("mms-ui-catalog-host-" + kind)
        root.mkdir()
        shutil.copy2(binary, root)
        shutil.copy2(facade, root)
        env = os.environ.copy()
        env["MMS_TEST_DISABLE_IME"] = "1"
        env.pop("MMS_TEST_MEMBER_MODEL", None)
        permission = kind in ("settings", "handles", "noinput", "nocommand")
        policy = kind in ("safe-ui", "workspace-disabled")
        extra = ["--" + kind] if policy else []
        if kind == "panel":
            env.pop("MMS_TEST_CURVE_ACCESS", None)
            env.pop("MMS_UI_CURVE_MODEL", None)
            env["MMS_TEST_MEMBER_MODEL"] = kind
            model = root / "panel-motion.vmd"
            shutil.copy2(args.panel_motion, model)
        elif kind in ("edits", "tracks"):
            env.pop("MMS_TEST_CURVE_ACCESS", None)
            env.pop("MMS_UI_CURVE_MODEL", None)
            env["MMS_TEST_MEMBER_MODEL"] = kind
            model = root / "edits.pmm"
            shutil.copy2(args.bone_project, model)
            folder = Path("UserFile/Model")
            (root / folder).mkdir(parents=True)
            for name in ("model.pmx", "color.bmp"):
                shutil.copy2(args.bone_project.parent / folder / name, root / folder / name)
        elif kind in ("members", "reference", "morph21"):
            env.pop("MMS_TEST_CURVE_ACCESS", None)
            env.pop("MMS_UI_CURVE_MODEL", None)
            env["MMS_TEST_MEMBER_MODEL"] = kind
            if kind == "morph21":
                model = root / "morph21.pmx"
                model.write_bytes(pmx(morph21=True))
            else:
                model = root / "members.pmx"
                model.write_bytes(mixed_members(reference=kind == "reference"))
        elif permission:
            env.pop("MMS_UI_CURVE_MODEL", None)
            env["MMS_TEST_CURVE_ACCESS"] = kind
        else:
            model_kind = "pmx" if policy else kind
            model = root / ("curve-model." + model_kind)
            model.write_bytes(pmx(include_face_row=True, include_bone_row=True)
                              if model_kind == "pmx" else pmd(include_bone_row=True))
            env.pop("MMS_TEST_CURVE_ACCESS", None)
            env["MMS_UI_CURVE_MODEL"] = model_kind
        log = root / "host.log"
        receipt = {}
        if args.private_desktop:
            with private_desktop() as desktop:
                command = [str(root / binary.name), str(probe), "--test-ui=isolated", "--test-desktop=" + desktop, *extra]
                with gui_test_host(command, root, desktop, env, log) as child:
                    code = child.wait(240)
                    receipt = {"desktop": desktop, "observedWindowDesktop": child.actual_desktop}
        else:
            # The standalone launcher creates and checks its own non-input desktop.
            with log.open("wb") as stream:
                code = subprocess.run([root / binary.name, probe, *extra], cwd=root, env=env,
                                      stdout=stream, stderr=subprocess.STDOUT, check=False).returncode
        lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
        selected = [line for line in lines if line.startswith(("Curve DLL ", "Timeline DLL ", "BONE_EDIT ", "PASS actual UI", "FAIL "))]
        required = ("Timeline DLL marquee noinput PASS", "Timeline DLL native notification PASS",
                    "Timeline DLL project notification PASS", "Timeline DLL notification retirement PASS") if kind == "noinput" else (
            f"Curve DLL permission {kind} PASS", "Timeline DLL selection read-only PASS",
            "Timeline DLL read-only notification PASS") if permission else (
            "Timeline DLL camera PASS", "Timeline DLL signed camera PASS", "Timeline DLL model PASS",
            "Timeline DLL mode notification PASS",
            "Timeline DLL marquee camera PASS", "Timeline DLL marquee model PASS",
            "Timeline DLL selection notifications PASS", "Timeline DLL selection delivery PASS",
            "Curve DLL native selection kind=0", "Curve DLL native selection kind=5",
            "Curve DLL native signed camera PASS", "Curve DLL signed bone PASS", "Curve DLL signed Value PASS",
            "Curve DLL axis scope PASS",
            "Curve DLL native signed bone PASS",
            "Curve DLL signed gesture PASS",
            "Curve DLL signed Value pointer PASS", "Curve DLL signed bone Value PASS",
            "Curve DLL signed bone snapshot PASS",
            "Curve DLL positive bone snapshot PASS",
            "Curve DLL independent bone edit PASS",
            "Curve DLL independent signed replay PASS",
            "Curve DLL authored camera Value PASS", "Curve DLL authored camera limits PASS",
            "Curve DLL sparse camera Value PASS",
            "Curve DLL reflow PASS", "Curve DLL event camera Rate PASS", "Curve DLL event camera Value PASS",
            "Curve DLL event bone Rate PASS", "Curve DLL event bone Value PASS",
            "Timeline DLL bone notification PASS",
            "Timeline DLL selection commands PASS", "Timeline DLL selection camera PASS",
            "Timeline DLL selection model PASS", "Timeline DLL selection accessory PASS",
            "Timeline DLL global rows PASS", "Timeline DLL accessory tracks PASS",
            "Timeline DLL group access PASS",
            "Timeline DLL scroll access PASS",
            "Timeline DLL timeline scroll PASS: mode=camera",
            "Timeline DLL timeline seek PASS: mode=camera",
            "Timeline DLL editor mode PASS: mode=camera",
            "Timeline DLL workspace grid PASS:",
            "Timeline DLL row commands PASS", "Timeline DLL row identity PASS",
            "Timeline DLL accessories PASS", "Timeline DLL signed accessories PASS",
            "Timeline DLL folded move PASS",
            "Timeline DLL model tracks PASS",
            "Timeline DLL accessory selector PASS",
            "Timeline DLL occupied gravity marquee PASS",
            "Timeline DLL unselected PASS: frame=33 ", "Timeline DLL unselected PASS: frame=-6 ",
            "Timeline DLL reference PASS", "Timeline DLL model roots: mask=0xe0",
            "Curve DLL settings camera PASS", "Curve DLL settings bone PASS",
            "Curve DLL parameter camera Rate PASS", "Curve DLL parameter camera Value PASS",
            "Curve DLL parameter bone Rate PASS", "Curve DLL parameter bone Value PASS",
            "Curve DLL panel camera Rate PASS", "Curve DLL panel camera Value PASS",
            "Curve DLL panel bone Rate PASS", "Curve DLL panel bone Value PASS",
            "Curve DLL panel camera stale PASS", "Curve DLL panel bone stale PASS",
            "Curve DLL panel multi Rate PASS", "Curve DLL panel linked Rate PASS",
            "Curve DLL detached camera Rate PASS", "Curve DLL detached camera Value PASS",
            "Curve DLL detached bone Rate PASS", "Curve DLL detached bone Value PASS",
            "Curve DLL detached scale PASS", "Curve DLL scale domain PASS",
            "Curve DLL parameter scale PASS", "Curve DLL Bone PASS")
        if kind == "tracks":
            required = ("Timeline DLL read-only track states PASS",)
        elif kind == "edits":
            required = ("Timeline DLL bone edits PASS", "Timeline DLL local pose PASS", "Timeline DLL takeover PASS",
                        "Timeline DLL registered bone keys PASS", "Timeline DLL registered morph keys PASS",
                        "Timeline DLL morph key payload PASS", "Timeline DLL registered morph key batch PASS",
                        "Timeline DLL morph key reopen PASS", "Timeline DLL mixed morph pose PASS",
                        "Timeline DLL mixed morph reopen PASS",
                        "Timeline DLL keyed pose batch PASS",
                        "Timeline DLL pose batch reopen PASS", "Timeline DLL registered bone key batch PASS",
                        "Timeline DLL explicit bone edit flags PASS", "Timeline DLL zero reset marker history PASS")
        elif kind == "panel":
            required = ("Timeline DLL panel handoff PASS", "Timeline DLL panel mapping PASS: preview",
                        "Timeline DLL panel mapping PASS: release", "Timeline DLL panel marquee global PASS",
                        "Timeline DLL panel batch PASS", "Timeline DLL panel sample press ",
                        "Timeline DLL panel sample move ", "Timeline DLL panel sample return ",
                        "Timeline DLL panel sample release ")
        elif kind == "morph21":
            required = ("Timeline DLL PMX 2.1 definitions PASS", "Timeline DLL PMX 2.1 weights PASS",
                        "Timeline DLL PMX 2.1 release PASS")
        elif kind == "members":
            required = ("Timeline DLL member selection PASS", "Timeline DLL mixed members PASS",
                        "Timeline DLL model groups PASS",
                        "Timeline DLL timeline scroll PASS: mode=model",
                        "Timeline DLL timeline seek PASS: mode=model",
                        "Timeline DLL editor mode PASS: mode=model",
                        "Timeline DLL row model mode PASS",
                        "Timeline DLL two-model morph keys PASS", "Timeline DLL two-model morph key batch PASS",
                        "Timeline DLL two-model mixed morph PASS", "Timeline DLL two-model display command PASS",
                        "Timeline DLL independent model marks PASS", "Timeline DLL inactive local pose PASS",
                        "Timeline DLL two-model pose batch PASS", "Timeline DLL two-model bone keys PASS")
        elif kind == "reference":
            required = ("Timeline DLL reference members PASS", "Timeline DLL expression panel PASS",
                        "Timeline DLL model groups PASS",
                        "Timeline DLL timeline scroll PASS: mode=model",
                        "Timeline DLL timeline seek PASS: mode=model",
                        "Timeline DLL editor mode PASS: mode=model",
                        "Timeline DLL model marks:")
        elif kind == "nocommand":
            required = ("Timeline DLL no command PASS",)
        elif permission:
            required += ("Curve DLL target denied PASS",)
            if kind == "noinput":
                required += ("Timeline DLL member retirement PASS", "Timeline DLL row retirement PASS")
        else:
            required += ("Curve DLL target access PASS", "Timeline DLL member selection PASS",
                         "Timeline DLL model groups PASS",
                         "Timeline DLL timeline scroll PASS: mode=model",
                         "Timeline DLL timeline seek PASS: mode=model",
                         "Timeline DLL editor mode PASS: mode=model")
            required += ("Timeline DLL panel bone PASS", "Timeline DLL panel marquee bone PASS")
        if kind in ("edits", "tracks"):
            required += ("Timeline DLL track states PASS", "Timeline DLL playback resample PASS",
                         "Timeline DLL display sample PASS",
                         "Timeline DLL display preview PASS: 2 fields, 512 samples,",
                         "Timeline DLL display playback PASS", "Timeline DLL registered display keys PASS")
            if kind == "edits":
                required += ("Timeline DLL display preview PASS: 3 fields, 512 samples,",
                             "Timeline DLL display command PASS: 2 fields",
                             "Timeline DLL display command PASS: 3 fields",
                             "Timeline DLL display draft PASS", "Timeline DLL display geometry PASS",
                             "Timeline DLL display transfer PASS", "Timeline DLL display viewport PASS",
                             "Timeline DLL display panel PASS",
                             "Timeline DLL display reopen PASS", "Timeline DLL display shutdown PASS")
            else:
                required += ("Timeline DLL read-only display command PASS", "Timeline DLL display draft denied PASS")
        if kind == "settings":
            required += ("Timeline DLL display preview denied PASS",)
        if permission:
            required += ("Timeline DLL group access PASS", "Timeline DLL scroll access PASS", "Timeline DLL row access PASS",)
            required += ("Timeline DLL display draft denied PASS",)
            required += ("Timeline DLL track permission PASS", "Timeline DLL display key permission PASS")
            required += ("Timeline DLL registered morph permission PASS", "Timeline DLL morph key permission PASS",
                         "Timeline DLL mixed morph permission PASS")
        if kind == "pmd":
            required += ("Timeline DLL PMD base morph guard PASS",)
        if policy:
            required += ("Curve DLL workspace fallback PASS", "Curve DLL pointer state PASS")
        elif permission:
            required += ("Curve DLL workspace denied PASS",)
        elif kind in ("pmx", "pmd"):
            required += ("Curve DLL workspace canvas PASS", "Curve DLL workspace custom PASS",
                         "Curve DLL workspace mapping PASS", "Curve DLL rate state PASS",
                         "Curve DLL pointer state PASS")
        passed = (code == 0 and any("PASS actual UI catalog host" in line for line in lines)
                  and all(any(line.startswith(prefix) for line in selected) for prefix in required))
        case = {"access": kind} if permission else {"model": kind, "sha256": digest(model)}
        if policy:
            case.update(model="pmx", policy=kind)
        report["cases"].append({**case, **receipt, "exit": code, "passed": passed,
                                "log": str(log), "summary": selected})
        print(kind, "PASS" if passed else "FAIL", *selected, sep="\n", flush=True)
        if not passed:
            print(*lines[-6:], sep="\n")
        (output / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    return int(not all(case["passed"] for case in report["cases"]))


if __name__ == "__main__":
    raise SystemExit(main())
