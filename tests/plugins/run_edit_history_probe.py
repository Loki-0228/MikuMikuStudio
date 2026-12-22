"""Run original PMX/PMD fixtures with a real edit DLL in isolated hidden hosts."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from run_geometry_probe import pmd, pmx, accessory

binary, plugin, output = [Path(value).resolve() for value in sys.argv[1:4]]
case = sys.argv[4] if len(sys.argv) >= 5 else "--edit-history-only"
private = sys.argv[5:] == ["--private-desktop"]
if sys.argv[5:] and not private:
    raise ValueError("unknown desktop option")
if private and case not in ("--ordinary-legacy-undo-wrap-only", "--ordinary-plugin-undo-order-only", "--ordinary-slider-pairs-only",
                            "--ordinary-timeline-drag-only", "--ordinary-model-timeline-drag-only"):
    raise ValueError("this sidebar case does not accept isolated desktop arguments")
if case not in ("--edit-history-only", "--ordinary-slider-pairs-only", "--curve-motion-only", "--motion-transaction-only", "--morph-motion-transaction-only",
                "--all-morph-registration-only", "--force-paste-only", "--ordinary-force-paste-only",
                "--ordinary-legacy-undo-wrap-only", "--ordinary-plugin-undo-order-only", "--ordinary-timeline-drag-only", "--ordinary-model-timeline-drag-only",
                "--ordinary-cross-zero-light-only", "--ordinary-cross-zero-environment-only", "--ordinary-cross-zero-camera-only",
                "--ordinary-model-frame-lines-only", "--ordinary-global-frame-lines-only",
                "--vsq-history-only"):
    raise ValueError("unsupported edit host case")
output.mkdir(exist_ok=False)
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pmd_selection_fixtures import make_fixture

def vsq(text):
    track = b"\0\xff\x51\x03\x07\xa1\x20"
    encoded = text.encode("ascii")
    for i in range(0, len(encoded), 100):
        part = b"DM:0000:" + encoded[i:i + 100]
        track += b"\0\xff\x01" + bytes([len(part)]) + part
    track += b"\0\xff\x2f\0"
    return b"MThd" + struct.pack(">IHHH", 6, 0, 1, 480) + b"MTrk" + struct.pack(">I", len(track)) + track

report = {"binary": str(binary), "sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
          "pluginSha256": hashlib.sha256(plugin.read_bytes()).hexdigest(), "cases": []}
for kind, filename in (("pmx", "MikuMikuDance.exe"), ("pmd", "自定义名称.exe")):
    root = output / kind
    make_fixture(root, 255, [""] * 10)
    model = root / ("model." + kind)
    has_vsq = case == "--vsq-history-only"
    has_bone_row = case in ("--ordinary-model-timeline-drag-only", "--ordinary-cross-zero-camera-only")
    has_face_row = case in ("--force-paste-only", "--ordinary-force-paste-only", "--ordinary-legacy-undo-wrap-only",
                            "--ordinary-model-frame-lines-only")
    model.write_bytes(pmx(include_face_row=has_face_row, include_vsq_faces=has_vsq, include_bone_row=has_bone_row)
                      if kind == "pmx" else pmd(include_vsq_faces=has_vsq, include_bone_row=has_bone_row))
    if has_vsq:
        notes = vsq('[EventList]\n0=ID#0000\n0=ID#0001\n480=EOS\n'
                    '[ID#0001]\nLength=480\nLyricHandle=h#00000001\n[h#00000001]\nL0="e","e",0\n')
        (root / "lip-menu.vsq").write_bytes(notes)
        (root / "lip-drop.VSQ").write_bytes(notes)
        (root / "no-notes.vsq").write_bytes(vsq("[EventList]\n0=ID#0000\n480=EOS\n"))
    accessory_path = root / "triangle.x"
    accessory_path.write_text(accessory(), encoding="ascii")
    (root / "Data").mkdir()
    (root / "local").mkdir()
    package = root / "PLUGINS" / "编辑" / "测试"
    package.mkdir(parents=True)
    shutil.copy2(plugin, package / "manager_edit_probe.dll")
    manifest = dict(schemaVersion=1, id="org.example.editprobe", name="Edit history probe", version="1.0.0",
                    kind="native", abi=dict(major=1, minMinor=0), entry="manager_edit_probe.dll", architecture="x64",
                    minWindows="6.1.7601", capabilities=["ui.command", "ui.element"],
                    requiresServices=[dict(id="mms.ui", major=1, minMinor=0)], dependencies=[],
                    nativeDependencies=[], reloadPolicy="restart")
    (package / "plugin.json").write_text(json.dumps(manifest), encoding="utf-8")
    shutil.copy2(binary, root / filename)
    env = os.environ.copy()
    env.update(LOCALAPPDATA=str(root / "local"), MMS_SCENE_TEST_MODEL=str(model),
               MMS_SCENE_TEST_ACCESSORY=str(accessory_path))
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 0
    entry = {"kind": kind, "name": filename}
    if private:
        from private_ui_desktop import gui_test_host, private_desktop
        with private_desktop() as desktop:
            command = [str(root / filename), case, "--test-ui=isolated", "--test-desktop=" + desktop]
            with gui_test_host(command, root, desktop, env, root / "result.log", allow_windowless_exit=True) as proc:
                entry.update(pid=proc.pid, desktop=desktop, exitCode=proc.wait(300), exitCodeSource="GetExitCodeProcess")
    else:
        with (root / "result.log").open("w", encoding="utf-8") as log:
            result = subprocess.run([str(root / filename), case], cwd=root, env=env,
                                    startupinfo=startup, stdout=log, stderr=subprocess.STDOUT, timeout=300)
        entry["exitCode"] = result.returncode
    print(kind, (root / "result.log").read_text(encoding="utf-8", errors="replace"))
    report["cases"].append(entry)
    if private and entry["exitCode"]:
        break
(output / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
sys.exit(any(case["exitCode"] for case in report["cases"]))
