"""Exercise File/Open failures and project relocation in a copied product on a non-input desktop."""
import argparse
import ctypes as c
import json
from pathlib import Path
import re
import shutil
import struct
import sys
import traceback

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name
from run_camera_motion_write_probe import digest, isolated_env
from run_facade_native_attachment_probe import close_fixture, control_text, current_frame, discard_prompt
from run_geometry_probe import accessory
from run_model_import_probe import ModelImportEditor


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def path_field(path):
    encoded = str(path).encode("ascii")
    if len(encoded) >= 256:
        raise ValueError(f"Choose a shorter ASCII fixture directory: {path}")
    return encoded.ljust(256, b"\0")


def with_accessory(project_bytes, path, empty_v1):
    # Same single V1 X record as pmm_input_host_tests::WriteV1AccessoryBlock.
    offset = len(project_bytes) - len(empty_v1) + 235
    require(project_bytes[offset:] == empty_v1[235:], "unexpected V1 accessory list or standard tail")
    name = b"marker".ljust(100, b"\0")
    wire = (b"\1" + name + b"\0" + name + path_field(path) + bytes(13)
            + struct.pack("<Bii7fBBi", 1, -1, 0, 2.5, 0, 0, 0, 0, 0, 1.25, 1, 0, 0)
            + struct.pack("<Bii7fB", 1, -1, 0, 0, 0, 0, 1.25, 2.5, 0, 0, 1))
    return project_bytes[:offset] + wire + project_bytes[offset + 1:]


def prepare(run, archive):
    seed, = archive.glob("v2rel-*/seed.pmm")
    empty = archive / "native-v1.pmm"
    clean = empty.read_bytes()
    require(len(clean) == 1073 and clean[:-1] == (archive / "v1-short-last-field.pmm").read_bytes(),
            "expected checked V1 no-object fixture ending immediately after the mandatory capture-mode field")
    project = bytearray(seed.read_bytes())
    require(len(project) == 2853 and project[-len(clean[54:]):] == clean[54:],
            "unexpected four-model seed layout")
    fields = list(re.finditer(rb"[A-Za-z]:[ -~]+?v2rel\.pmd", project))
    require(len(fields) == 4, "expected four model path fields")
    sources = [seed, empty]
    base = run / "original/Models"
    for key, match in zip("ABCD", fields, strict=True):
        parsed = Path(match.group().decode("ascii"))
        require(parsed.parent.name == key and project[match.start():match.start()+256] == path_field(parsed),
                "fixture field identification")
        source = seed.parent / ("old" if key == "C" else "new/UserFile/r") / key / "v2rel.pmd"
        target = base / key / "v2rel.pmd"
        target.parent.mkdir(parents=True)
        shutil.copy2(source, target)
        sources.append(source)
        require(target.read_bytes()[7:27].split(b"\0")[0] == f"rel-{key}".encode(), "fixture model identity")
        project[match.start():match.start()+256] = path_field(target)
    marker = base / "Props/marker.x"
    marker.parent.mkdir()
    marker.write_text(accessory().replace('TextureFilename {"color.bmp";}', ''), encoding="ascii")
    files = {key: run / f"{key}.pmm" for key in ("healthy", "invalid", "short", "mixed", "alternate")}
    files["healthy"].write_bytes(project)
    files["short"].write_bytes(project[:-1])
    files["invalid"].write_bytes(b"invalid movie maker" + bytes(40))
    files["mixed"].write_bytes(with_accessory(project, marker, clean))
    shutil.copy2(empty, files["alternate"])
    return files, {str(p): digest(p) for p in sources}


class Driver(ModelImportEditor):
    def __init__(self, process, report):
        super().__init__(process)
        self.report = report
        self.main = self.wait(lambda: next((h for h, k, _ in self.windows() if k == "Polygon Movie Maker"), None),
                              "main window")
        self.wait(lambda: self.api.IsWindowEnabled(self.main) and self.api.GetDlgItem(self.main, 436), "model selector")

    def pick(self, path, label):
        answered = set()
        def ready():
            for h, kind, _ in self.windows():
                if (h not in answered and kind == "#32770" and
                        discard_prompt(h, self.main, self.proc, self.report, "open")):
                    answered.add(h)
                    return None
            return self.file_dialog()
        entry, ok = self.wait(ready, label, timeout=30)
        name = c.create_unicode_buffer(str(path))
        require(self.send(entry, 12, 0, c.addressof(name)), "shell rejected the fixture path")
        self.post(ok, 0xf5)
        self.wait(lambda: not self.api.IsWindow(entry), "file picker closed")
        self.report["picks"].append(dict(operation=label, path=str(path)))

    def open_project(self, path):
        self.post(self.main, 0x111, 205)
        self.pick(path, "File/Open")

    def scene(self):
        main = self.main
        return dict(title=next(title for h, _, title in self.windows() if h == main),
                    models=list(self.combo_items(self.combo(main, 436)))[1:],
                    selected=self.send(self.combo(main, 436), 0x147), frame=current_frame(main),
                    visible=self.send(self.api.GetDlgItem(main, 439), 0xf0),
                    undoEnabled=bool(self.api.IsWindowEnabled(self.api.GetDlgItem(main, 400))))

    def loaded(self, path, count):
        def ready():
            return (self.api.IsWindowEnabled(self.main) and self.model_count(self.main) == count and
                    any(h == self.main and path.name in title for h, _, title in self.windows()))
        self.wait(ready, f"open {path.name} with {count} models", timeout=30)
        return self.scene()

    def error_box(self, path):
        def find():
            for h, kind, title in self.windows():
                if kind != "#32770" or not self.api.IsWindowVisible(h):
                    continue
                bodies, buttons = [], []
                @self.callback
                def read(child, _):
                    kind = self.classname(child).lower()
                    if kind == "static":
                        bodies.append(control_text(child))
                    elif kind == "button" and self.api.IsWindowVisible(child):
                        buttons.append(child)
                    return True
                self.api.EnumChildWindows(h, read, 0)
                if (path.name in "\n".join(bodies) and len(buttons) == 1 and
                        self.api.GetDlgCtrlID(buttons[0]) in (1, 2)):
                    return h, buttons[0], dict(title=title, body="\n".join(bodies))
        h, button, message = self.wait(find, f"user error for {path.name}", timeout=20)
        self.post(button, 0xf5)
        self.wait(lambda: not self.api.IsWindow(h) and self.api.IsWindowEnabled(self.main), "error acknowledged")
        return message

    def missing(self):
        return self.wait(lambda: next((h for h, k, _ in self.windows() if k == "#32770" and
                                       self.api.IsWindowVisible(h) and self.api.GetDlgItem(h, 687)), None),
                         "resource recovery prompt", timeout=25)

    def relocate(self, project, choices):
        self.open_project(project)
        for choice in choices:
            question = self.missing()
            self.report["recoveryPrompts"].append(dict(text=control_text(self.api.GetDlgItem(question, 686)),
                                                       chosen=str(choice)))
            self.post(self.api.GetDlgItem(question, 687), 0xf5)
            self.pick(choice, "Locate resource")
        return self.loaded(project, 4)


def verify_saved_paths(path, actual):
    data = path.read_bytes()
    for target in actual:
        # In this fixture each dependency has one fixed path field. Accept the
        # two ordinary writer spellings (absolute and project-relative).
        names = (str(target), str(target.relative_to(path.parent)))
        require(any(name.encode("ascii") + b"\0" in data for name in names), f"saved PMM lacks {target}")
    return {str(target): digest(target) for target in actual}


def exercise(driver, files, run, report):
    d = driver
    healthy = files["healthy"]
    d.open_project(healthy)
    report["healthy"] = d.loaded(healthy, 4)
    # Exercise a genuine standard V2 saved by this particular product.
    saved = run / "before-edits.pmm"
    d.save_as(d.main, saved)
    data = saved.read_bytes()
    require(data.startswith(b"Polygon Movie maker 0002") and data[54] == 4, "expected ordinary saved V2")
    field = 56
    for _ in range(2):
        field += 1 + data[field]
    require(b"v2rel.pmd" in data[field:field+256], "unexpected first V2 model path field")
    bad_v2 = run / "short-model-path.pmm"
    bad_v2.write_bytes(data[:field+128])
    last_model_names = b"\x05rel-D\x05rel-D"
    require(data.count(last_model_names) == 1, "fourth model name fields must be unique")
    later_field = data.index(last_model_names) + len(last_model_names)
    require(b"v2rel.pmd" in data[later_field:later_field+256], "unexpected fourth V2 model path field")
    later_v2 = run / "short-fourth-model.pmm"
    later_v2.write_bytes(data[:later_field+128])
    d.open_project(healthy)
    d.loaded(healthy, 4)
    d.choose(d.main, 436, 1)
    d.register_visibility(d.main, 37, 0)
    d.seek(d.main, 0)
    require(d.scene()["visible"] == 1, "source model must be visible at frame zero")
    d.seek(d.main, 37)
    require(d.scene()["visible"] == 0, "unsaved display key at frame 37")
    for bad, offset, wanted, got in ((files["invalid"], None, None, None),
                                     (files["short"], healthy.stat().st_size - 4, 4, 3),
                                     (bad_v2, field, 256, 128),
                                     (later_v2, later_field, 256, 128)):
        report["stage"] = f"reject {bad.name}"
        row = dict(before=d.scene(), sha256=digest(bad), expectedBytes=wanted, receivedBytes=got, offset=offset)
        report["failuresExercised"][bad.name] = row
        require(row["before"]["frame"] == 37 and len(row["before"]["models"]) == 4, "dirty old scene")
        prompts = len(report.get("discardPrompts", []))
        d.open_project(bad)
        row["discardConfirmed"] = len(report.get("discardPrompts", [])) == prompts + 1
        require(row["discardConfirmed"], "expected exactly one ordinary OpenUnsaved prompt for the live edit")
        row["errorDialog"] = d.error_box(bad)
        if offset is not None:
            body = row["errorDialog"]["body"].split(str(bad))[-1]
            require(re.findall(r"\d+", body) == [str(offset), str(wanted), str(got)], f"wrong short read diagnostic: {body}")
        row["after"] = d.scene()
        require(row["before"] == row["after"], "failed File/Open lost the previous project or unsaved UI state")
        d.seek(d.main, 0)
        require(d.scene()["visible"] == 1, "unchanged frame-zero display key")
        d.seek(d.main, 37)
        require(d.scene()["visible"] == 0, "failed File/Open lost the unsaved registered visibility key")
        row["oldScenePreserved"] = True
    report["unsavedEditVerified"] = True
    report["stage"] = "one choice repairs mixed PMD and X paths"
    mixed = files["mixed"]
    original, moved = run / "original", run / "first"
    original.rename(moved)
    model_names = [Path("Models") / key / "v2rel.pmd" for key in "ABCD"]
    marker = Path("Models/Props/marker.x")
    paths = [moved / name for name in (*model_names, marker)]
    report["singleChoice"] = d.relocate(mixed, paths[:1])
    target = run / "recovered.pmm"
    d.save_as(d.main, target)
    report["singleChoicePaths"] = verify_saved_paths(target, paths)
    d.open_project(target)
    report["reopened"] = d.loaded(target, 4)

    report["stage"] = "same-name split-root conflict"
    # A/B are confirmed separately. Both learned roots then contain a C decoy.
    # C must require an explicit third choice. D is uniquely inferred from it.
    roots = [run / name for name in ("second", "third")]
    targets = [paths[0], roots[0] / model_names[1], roots[1] / "Cast/C/v2rel.pmd", roots[1] / "Cast/D/v2rel.pmd"]
    moved_marker = roots[1] / "Cast/Props/marker.x"
    for old, new in zip(paths[1:], [*targets[1:], moved_marker], strict=True):
        new.parent.mkdir(parents=True)
        old.rename(new)
    for base in (moved, roots[0]):
        decoy = base / model_names[2]
        decoy.parent.mkdir(exist_ok=True)
        shutil.copy2(paths[0], decoy)
    report["splitRoot"] = d.relocate(mixed, targets[:3])
    second_save = run / "split-roots.pmm"
    d.save_as(d.main, second_save)
    report["splitRootPaths"] = verify_saved_paths(second_save, [*targets, moved_marker])
    d.open_project(second_save)
    report["splitReopened"] = d.loaded(second_save, 4)

    report["stage"] = "cancel and open another project"
    d.open_project(mixed)
    question = d.missing()
    d.post(question, 0x111, 2)
    d.wait(lambda: not d.api.IsWindow(question) and d.api.IsWindowEnabled(d.main), "cancel loading")
    d.open_project(files["alternate"])
    report["openedAfterCancel"] = d.loaded(files["alternate"], 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--install", type=Path, required=True)
    parser.add_argument("--fixture-dir", type=Path, required=True, help="data/pmm-input-host from the full PMM fixture suite")
    parser.add_argument("--sha", required=True, help="expected SHA-256 of the exact product executable")
    parser.add_argument("--out", type=Path, required=True, help="new output directory")
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    source = args.install.resolve()
    run = out / "host"
    require(digest(source / "MikuMikuStudio.exe") == args.sha.lower(), "wrong product")
    shutil.copytree(source, run)
    exe = run / "MikuMikuStudio.exe"
    require(digest(exe) == args.sha.lower(), "staged product differs")
    files, sources = prepare(run, args.fixture_dir.resolve())
    report = dict(group="MAIN-LOAD", passed=False, candidate=str(source), exeSha256=digest(exe),
                  sources=sources, inputsBefore={key:digest(path) for key,path in files.items()},
                  picks=[], recoveryPrompts=[], failuresExercised={}, stage="launch")
    def flush():
        (out / "receipt.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    flush()
    env = dict(isolated_env(run), MMS_TEST_DISABLE_IME="1", MIKUMIKUSTUDIO_TRACE_FILE=str(out/"trace.log"))
    try:
        with private_desktop() as desk, gui_test_host([str(exe), "--test-ui=isolated", "--test-desktop="+desk, "--dx9"],
                run, desk, env, out/"process.log") as process:
            require(process.actual_desktop == desk == thread_desktop_name(), "non-input desktop mismatch")
            report.update(desktop=desk, pid=process.pid, receivesInput=False)
            driver = Driver(process, report)
            try:
                exercise(driver, files, run, report)
            except Exception:
                report["testFailure"] = traceback.format_exc()
                raise
            finally:
                flush()
                close_fixture(process, driver.main, report)
            report["passed"] = True
    except Exception:
        report["error"] = traceback.format_exc()
    finally:
        report["inputsAfter"] = {key:digest(path) for key,path in files.items()}
        report["sourceUnchanged"] = all(digest(Path(path)) == value for path, value in sources.items())
        report["passed"] &= report["inputsAfter"] == report["inputsBefore"] and report["sourceUnchanged"]
        flush()
    print(out/"receipt.json")
    return int(not report["passed"])


if __name__ == "__main__":
    raise SystemExit(main())
