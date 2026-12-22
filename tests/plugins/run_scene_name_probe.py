"""Read public native names and ordinary Facade getters on a non-input desktop.

Creates its own PMX and disposable installation. Only ordinary model-load,
model deletion, deletion Undo/Redo, Save As and Open modify the scene; the
native probe reads. The MME-enabled legacy import is not assumed undoable.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time
import traceback

import psutil

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
from legacy_mmd_cache import is_mme_generation
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name
from run_model_import_probe import ModelImportEditor
from run_facade_native_flags_probe import (
    ORIGINAL_MME_SHA256, desktop_receipt, digest, expected_mme_image, owned_windows, send, text, u,
)
from run_facade_native_attachment_probe import current_frame, discard_prompt, installation_contract, visible_dialogs
from run_facade_parent_write_probe import delete_parent

PROBE_CLASS = "MMS.SceneName.Probe"
MESSAGE = "MMS.SceneName.Read.v1"
PREFIX = "MMS.SceneName."
PROPERTIES = ("Status", "Checks", "Generation", "ModelIdLo", "ModelIdHi", "StaleRejected", "GeneratedProxyVerified", "NativeSourcePathVerified")


def fixture_names():
    return {
        "object": ["名前APIモデル🙂", "Native Name Model"],
        "bones": [["名前骨あ", "NameBoneAlpha"], ["名前骨い🙂", "NameBoneBeta"]],
        "morphs": [["名前表情あ", "NameMorphAlpha"]],
        "materials": [["名前材質あ🙂", "NameMaterialAlpha"], ["", ""],
                      ["長い材質_" + "名" * 600 + "🙂", "LongMaterial_" + "x" * 600]],
    }


def write_fixture(path):
    names = fixture_names()
    data = bytearray(b"PMX ")

    def put(layout, *values):
        data.extend(struct.pack("<" + layout, *values))

    def pair(values):
        for value in values:
            encoded = value.encode("utf-16le")
            put("i", len(encoded))
            data.extend(encoded)

    put("f9B", 2.0, 8, 0, 0, 1, 1, 1, 1, 1, 1)
    pair(names["object"])
    pair(("", ""))
    put("i", 3)
    for position, uv in (((0, 0, 0), (0, 0)), ((1, 0, 0), (1, 0)), ((0, 1, 0), (0, 1))):
        put("8fBBf", *position, 0, 0, 1, *uv, 0, 0, 1.0)
    put("i3B", 3, 0, 1, 2)
    put("ii", 0, len(names["materials"]))
    for index, material in enumerate(names["materials"]):
        pair(material)
        put("11fB5fbbBBB", .2, .3, .4, 1, 0, 0, 0, 1, .1, .1, .1,
            1, 0, 0, 0, 1, 1, -1, -1, 0, 1, 0)
        put("ii", 0, 3 if index == 0 else 0)  # Memo bytes, face-index count.
    put("i", len(names["bones"]))
    for index, bone in enumerate(names["bones"]):
        pair(bone)
        put("3fbiH3f", index, 0, 0, -1, 0, 0x1e, 0, 1, 0)
    put("i", 1)
    pair(names["morphs"][0])
    put("BBiB3f", 1, 1, 1, 0, .1, 0, 0)  # Vertex morph, vertex zero.
    put("i", 1)
    pair(("Names", "Names"))
    put("Bi4Bii", 0, 2, 0, 0, 0, 1, 0, 0)  # Two bones, no rigid bodies/joints.
    path.write_bytes(data)


def observer(pid):
    matches, previous = [], None
    while window := u.FindWindowExW(w.HWND(-3), previous, PROBE_CLASS, None):
        owner = w.DWORD()
        u.GetWindowThreadProcessId(window, c.byref(owner))
        if owner.value == pid:
            matches.append(window)
        previous = window
    if len(matches) > 1:
        raise RuntimeError(f"Duplicate name observers: {matches}")
    return matches[0] if matches else None


def loaded_modules(process, install, inputs):
    host = psutil.Process(process.pid)
    executable = Path(host.exe()).resolve()
    if executable != install / "MikuMikuStudio.exe" or digest(executable) != inputs[executable.name]["sha256"]:
        raise RuntimeError("The ordinary host does not match its copied input")
    modules = sorted({Path(item.path).resolve() for item in host.memory_maps() if Path(item.path).suffix.casefold() == ".dll"})
    if any(path.name.casefold() in ("mmhack.dll", "mmdplugin.dll") for path in modules):
        raise RuntimeError("A separate compatibility DLL was mapped")
    checked = {executable.name: dict(path=str(executable), sha256=digest(executable))}
    for name in ("MMDFacade.dll", "scene_name_host_probe.dll"):
        found = [path for path in modules if path.name.casefold() == name.casefold()]
        if len(found) != 1 or not found[0].is_relative_to(install) or digest(found[0]) != inputs[name]["sha256"]:
            raise RuntimeError(f"Mapped {name} is not the unique copied input: {found}")
        checked[name] = dict(path=str(found[0]), sha256=digest(found[0]))
    expected, changes = expected_mme_image(inputs["MMEffect.dll"]["path"])
    effects = [path for path in modules if path.name.casefold() == "mmeffect.dll"]
    if len(effects) != 1 or not is_mme_generation(install, effects[0].parent) or effects[0].read_bytes() != expected:
        raise RuntimeError(f"Original MME was not mapped with exactly the accepted import rewrite: {effects}")
    checked["MMEffect.dll"] = dict(path=str(effects[0]), sha256=digest(effects[0]),
        originalSourceSha256=ORIGINAL_MME_SHA256, exactImportRewriteVerified=True, rewrittenRanges=changes)
    return dict(checked=checked, allMappedDllPaths=[str(path) for path in modules])


def wait_ready(editor, process, timeout):
    main = editor.wait(lambda: next((hwnd for hwnd, kind, _ in editor.windows()
        if kind == "Polygon Movie Maker" and u.IsWindowEnabled(hwnd)), None), "ordinary main window", timeout=timeout)
    native = editor.wait(lambda: observer(process.pid), "native names observer", timeout=timeout)
    return main, native


def observe(editor, process, main, native, message, report, stage, label, timeout):
    started = time.monotonic()
    deadline = started + timeout
    diagnostic = dict(stage=stage, label=label, timeoutSeconds=timeout,
                      frameReadinessRetries=0, frameReadiness={})
    report.setdefault("observationDiagnostics", []).append(diagnostic)

    def wait(action, description):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise RuntimeError(f"{label}: name observation exceeded its {timeout}s deadline")
        result = editor.wait(action, description, timeout=remaining)
        if time.monotonic() > deadline:
            raise RuntimeError(f"{label}: name observation exceeded its {timeout}s deadline")
        return result

    def frame(phase):
        frame_started = time.monotonic()
        receipt = dict(attempts=0, timeoutRetries=0)
        diagnostic["frameReadiness"][phase] = receipt

        def read_frame():
            receipt["attempts"] += 1
            try:
                value = current_frame(main)
            except RuntimeError as error:
                if str(error) not in ("Message 0xd failed: 1460", "Message 0xe failed: 1460"):
                    raise
                if process.poll() is not None or not u.IsWindow(main) or time.monotonic() >= deadline:
                    raise
                receipt["timeoutRetries"] += 1
                receipt["lastTimeout"] = str(error)
                diagnostic["frameReadinessRetries"] += 1
                return None
            return (value,)

        try:
            value = wait(read_frame, f"{label}: {phase} current-frame input")[0]
            receipt["frame"] = value
            return value
        finally:
            receipt["waitSeconds"] = time.monotonic() - frame_started

    def read():
        if process.poll() is not None:
            raise RuntimeError("Host exited during a name observation")
        result = send(native, message, stage)
        if result in (-7, -8):
            return None
        if result:
            raise RuntimeError(f"{label}: name probe returned {result}; see ordinary host trace")
        value = {name: int(u.GetPropW(native, PREFIX + name) or 0) for name in PROPERTIES}
        if value["Status"] != 1:
            raise RuntimeError(f"{label}: successful message had no published receipt: {value}")
        return value

    try:
        before = frame("before")
        value = wait(read, label)
        after = frame("after")
        if before != 0 or after != before:
            raise RuntimeError("Read-only name checks moved the playhead")
        row = dict(stage=stage, label=label, result=value, frameBefore=before, frameAfter=after,
                   frameReadiness=diagnostic["frameReadiness"],
                   frameReadinessRetries=diagnostic["frameReadinessRetries"])
        report["steps"].append(row)
        return value
    finally:
        diagnostic["elapsedSeconds"] = time.monotonic() - started


def saved_relative_resource(project, fixture):
    """Check the actual one-model PMM field before accepting a saved notice."""
    raw = project.read_bytes()
    if not raw.startswith(b"Polygon Movie maker 0003\0") or len(raw) < 56 or raw[54:56] != b"\x01\x00":
        raise RuntimeError('The completed-save notice has no expected one-model PMM v3 output')
    offset = 56
    for _ in range(2):
        if offset >= len(raw):
            raise RuntimeError('Saved PMM caption length is truncated')
        offset += 1 + raw[offset]
    field = raw[offset:offset + 256]
    if len(field) != 256 or not field.startswith(b'\xef\xbb\xbf') or b'\0' not in field:
        raise RuntimeError('Saved PMM has no complete marked relative resource field')
    stored = field[3:field.index(0)].decode('utf-8', errors='strict')
    relative = Path(stored)
    if not stored or relative.anchor or (project.parent / relative).resolve() != fixture.resolve():
        raise RuntimeError('Saved relative resource does not identify the original fixture')
    return dict(project=str(project), sha256=digest(project), bytes=len(raw),
                storedRelativePath=stored, originalSourcePath=str(fixture))


def acknowledge_completed_save(editor, process, main, dialog, project, fixture, report):
    """Accept only the owned informational notice for an already saved v3 file."""
    main_pid, dialog_pid = w.DWORD(), w.DWORD()
    main_tid = u.GetWindowThreadProcessId(main, c.byref(main_pid))
    dialog_tid = u.GetWindowThreadProcessId(dialog, c.byref(dialog_pid))
    inspection = dict(mainPid=main_pid.value, dialogPid=dialog_pid.value, expectedPid=process.pid,
                      mainTid=main_tid, dialogTid=dialog_tid)

    def refused(reason):
        rows = report.setdefault('completedSaveNoticeInspections', {})
        previous = rows.get(str(dialog), {})
        inspection['reason'] = reason
        rows[str(dialog)] = inspection
        if previous.get('reason') != reason:
            print(json.dumps(dict(event='saved-notice-refused', dialog=dialog, **inspection)), flush=True)
        return False

    if (not main_tid or dialog_tid != main_tid or main_pid.value != process.pid or
            dialog_pid.value != process.pid):
        return refused('process/thread identity')
    inspection.update(owner=int(u.GetWindow(dialog, 4) or 0), main=int(main), title=text(dialog),
                      mainOwned=editor.owns(main), dialogOwned=editor.owns(dialog), kind=editor.classname(dialog))
    if (not editor.owns(main) or not editor.owns(dialog) or editor.classname(dialog) != '#32770' or
            not u.IsWindowVisible(dialog) or u.GetWindow(dialog, 4) != main or text(dialog) != 'MMS'):
        return refused('owned MMS dialog shape')
    candidates = [(item, u.GetDlgItem(dialog, item)) for item in (1, 2)]
    candidates = [(item, button) for item, button in candidates if button]
    button_id, button = candidates[0] if len(candidates) == 1 else (0, 0)
    inspection.update(button=int(button or 0), buttonId=button_id,
                      otherButtons=[int(u.GetDlgItem(dialog, item) or 0) for item in (6, 7)])
    if (not button or not editor.owns(button) or editor.classname(button) != 'Button' or
            not u.IsWindowVisible(button) or not u.IsWindowEnabled(button) or
            text(button).replace('&', '').strip() not in ('确定', 'OK', 'ＯＫ') or
            any(u.GetDlgItem(dialog, item) for item in (6, 7))):
        return refused('single enabled acknowledgement button')
    bodies, controls = [], []

    @editor.callback
    def collect(child, _):
        kind = editor.classname(child)
        if editor.owns(child):
            controls.append(kind)
            if kind == 'Static' and text(child):
                bodies.append(text(child))
        return True

    editor.api.EnumChildWindows(dialog, collect, 0)
    inspection.update(controls=controls, bodies=bodies)
    expected = (
        ('完全なデータを保存しました。元の MMD 形式に収まらない項目があります。',
         '\n互換コピーは作成していません。完全なファイルは MMS で編集を続けられます。'),
        ('The complete file was saved. Some fields cannot be fully represented in original MMD format.',
         '\nNo compatible copy was created. You can continue editing the complete file in MMS.'),
        ('完整文件已保存。部分字段不能完整写入原版 MMD 格式。',
         '\n未生成兼容副本；完整文件仍可在 MMS 中继续编辑。'),
    )
    if (controls.count('Button') != 1 or 'Edit' in controls or len(bodies) != 1 or
            not any(bodies[0].startswith(prefix + suffix) for prefix, suffix in expected)):
        return refused('exact saved-without-compatible-copy notice')
    receipt = saved_relative_resource(project, fixture)
    report.setdefault('completedSaveNotices', []).append(dict(dialog=dialog, body=bodies[0],
        action='WM_COMMAND', buttonId=button_id, verifiedOutput=receipt, foregroundActivation=False))
    editor.post(dialog, 0x111, button_id, button)
    return True


def wait_idle(editor, process, main, label, timeout, *, completed_save=None, fixture=None, report=None):
    acknowledged = set()
    # The long non-ACP fixture requires v3 and has a mandatory completed-save
    # notice. A temporarily enabled owner while the asynchronous save is still
    # finishing is not its completion signal.
    notice_required = (completed_save is not None and fixture is not None and
                       len(str(fixture).encode('utf-8')) > 255)

    def idle():
        dialogs = visible_dialogs(process.pid)
        if completed_save is not None:
            for dialog, _ in dialogs:
                if dialog not in acknowledged and acknowledge_completed_save(
                        editor, process, main, dialog, completed_save, fixture, report):
                    acknowledged.add(dialog)
        return u.IsWindowEnabled(main) and not dialogs and (not notice_required or bool(acknowledged))

    try:
        editor.wait(idle, label, timeout=timeout)
    except Exception as error:
        dialogs = []
        for hwnd, title in visible_dialogs(process.pid):
            children = []

            @editor.callback
            def collect(child, _):
                if editor.owns(child) and editor.classname(child) in ('Static', 'Button', 'Edit'):
                    children.append(dict(hwnd=child, kind=editor.classname(child), text=text(child)))
                return True

            editor.api.EnumChildWindows(hwnd, collect, 0)
            dialogs.append(dict(hwnd=hwnd, title=title, controls=children))
        raise RuntimeError(f"{error}; owned dialog details={dialogs}") from error


def background_save_as(editor, main, project, report):
    """Dispatch the owned dialog action without relying on active-window clicks."""
    if project.exists():
        raise RuntimeError(f"Refusing to overwrite an existing project: {project}")
    editor.post(main, 0x111, 208)

    def ready():
        pair = editor.file_dialog()
        if pair and all(editor.api.IsWindowEnabled(hwnd) for hwnd in pair):
            return pair
        return None

    edit, button = editor.wait(ready, 'File Save As dialog')
    u.GetParent.argtypes = [w.HWND]
    u.GetParent.restype = w.HWND
    dialog = u.GetParent(button)
    if not dialog or not editor.owns(dialog) or editor.classname(dialog) != '#32770':
        raise RuntimeError('Save As confirmation does not belong to the owned file dialog')
    name = c.create_unicode_buffer(str(project))
    if not editor.send(edit, 0x0C, 0, c.addressof(name)):
        raise RuntimeError('Save As did not accept a project path')
    copied = c.create_unicode_buffer(len(str(project)) + 2)
    editor.send(edit, 0x0D, len(copied), c.addressof(copied))
    if copied.value != str(project):
        raise RuntimeError('The owned Save As filename input did not retain the exact requested path')
    editor.post(dialog, 0x111, 1, button)
    report.setdefault('backgroundSaveActions', []).append(dict(dialog=dialog, edit=edit,
        button=button, action='WM_COMMAND/IDOK', path=str(project), foregroundActivation=False))
    editor.wait(lambda: project.is_file() and project.stat().st_size, 'ordinary PMM save')


def saved_source_path(editor, project, fixture, timeout):
    """Read the real MME sidecar, retaining its precise object path identity."""
    sidecar = project.with_suffix('.emm')

    def read():
        try:
            raw = sidecar.read_bytes()
        except (FileNotFoundError, PermissionError):
            return None
        if not raw:
            return None
        wide = raw.startswith((b'\xff\xfe', b'\xfe\xff'))
        try:
            if wide:
                lines = raw.decode('utf-16').splitlines()
                encoding = 'UTF16'
            else:
                file_utf8 = raw.startswith(b'\xef\xbb\xbf')
                body = raw[3:] if file_utf8 else raw
                lines = body.splitlines()
                encoding = 'UTF8' if file_utf8 else 'ANSI/tagged UTF8 values'
            objects, section = {}, False
            for line in lines:
                line = line.strip()
                if line.startswith('[' if wide else b'['):
                    section = line.casefold() == '[object]' if wide else line.lower() == b'[object]'
                    continue
                separator = '=' if wide else b'='
                if not section or separator not in line:
                    continue
                key, value = (part.strip() for part in line.split(separator, 1))
                if wide:
                    key, value = key.casefold(), value.strip('"')
                else:
                    key = key.decode('ascii').casefold()
                    value = value.strip(b'"')
                    if value.startswith(b'\xef\xbb\xbf'):
                        value = value[3:].decode('utf-8', errors='strict')
                    else:
                        value = value.decode('utf-8' if file_utf8 else 'mbcs', errors='strict')
                if key.startswith('pmd'):
                    objects[key] = value
        except (UnicodeError, ValueError):
            return None
        if not objects:
            return None
        expected = os.path.normcase(os.path.normpath(str(fixture)))
        actual = {key: os.path.normcase(os.path.abspath(os.path.join(str(sidecar.parent), value)))
                  for key, value in objects.items()}
        if len(actual) != 1 or next(iter(actual.values())) != expected:
            raise RuntimeError(f"Real MME persisted the wrong complete source path: {objects}")
        return dict(path=str(sidecar), sha256=digest(sidecar), encoding=encoding,
                    storedObjectPaths=objects, completePathMatchesActualFixture=True)

    return editor.wait(read, "real MME sidecar retains the complete source path", timeout=timeout)


def mme_text(raw):
    if raw.startswith(b'\xff\xfe'):
        return raw[2:].decode('utf-16-le'), lambda value: b'\xff\xfe' + value.encode('utf-16-le')
    if raw.startswith(b'\xfe\xff'):
        return raw[2:].decode('utf-16-be'), lambda value: b'\xfe\xff' + value.encode('utf-16-be')
    # Preserve opaque ANSI bytes and independently tagged path values exactly.
    return raw.decode('latin-1'), lambda value: value.encode('latin-1')


def effect_visibility(project, key):
    text, _ = mme_text(project.with_suffix('.emm').read_bytes())
    in_effect, values = False, []
    for line in text.splitlines():
        line = line.strip().lstrip('\ufeff').lstrip('\xef\xbb\xbf')
        if line.startswith('['):
            in_effect = line.casefold() == '[effect]'
        elif in_effect and '=' in line:
            name, value = (part.strip() for part in line.split('=', 1))
            if name.casefold() == key.casefold():
                values.append(value.casefold())
    if len(values) != 1:
        raise RuntimeError(f"Actual MME saved visibility was absent or ambiguous: {key}={values}")
    return values[0]


def seed_visibility_project(project, target, key):
    shutil.copy2(project, target)
    source = project.with_suffix('.emm')
    raw = source.read_bytes()
    text, encode = mme_text(raw)
    lines = text.splitlines(keepends=True)
    prefix, marker, suffix = key.partition('[')
    object_keys, in_objects = [], False
    for line in lines:
        stripped = line.strip().lstrip('\ufeff').lstrip('\xef\xbb\xbf')
        if stripped.startswith('['):
            in_objects = stripped.casefold() == '[object]'
        elif in_objects and '=' in stripped:
            original_key = stripped.split('=', 1)[0].strip()
            if original_key.casefold() == prefix.casefold():
                object_keys.append(original_key)
    if len(object_keys) != 1:
        raise RuntimeError('The visibility fixture has no unique original object key')
    key = object_keys[0] + marker + suffix
    start = [i for i, line in enumerate(lines)
             if line.strip().lstrip('\ufeff').lstrip('\xef\xbb\xbf').casefold() == '[effect]']
    if len(start) != 1:
        raise RuntimeError("The owned MME fixture has no unique main Effect section")
    begin = start[0] + 1
    end = next((i for i in range(begin, len(lines)) if lines[i].lstrip().startswith('[')), len(lines))
    rows = [i for i in range(begin, end) if '=' in lines[i] and
            lines[i].split('=', 1)[0].strip().casefold() == key.casefold()]
    if len(rows) > 1:
        raise RuntimeError("The owned MME visibility fixture has duplicate keys")
    newline = '\r\n' if '\r\n' in text else '\n'
    row = key + '=false' + newline
    if rows:
        lines[rows[0]] = row
    else:
        if end and not lines[end - 1].endswith(('\r', '\n')):
            lines[end - 1] += newline
        lines.insert(end, row)
    target.with_suffix('.emm').write_bytes(encode(''.join(lines)))
    if source.read_bytes() != raw or effect_visibility(target, key) != 'false':
        raise RuntimeError("Preparing the owned visibility fixture changed its original or lost its value")
    return dict(project=str(target), projectSha256=digest(target), sidecarSha256=digest(target.with_suffix('.emm')),
                key=key, hidden=True, originalSidecarUnchanged=True)


def close_normal(editor, process, main, native, report):
    if not u.PostMessageW(main, 0x10, 0, 0):
        raise c.WinError(c.get_last_error())
    answered, deadline = set(), time.monotonic() + 45
    while process.poll() is None and time.monotonic() < deadline:
        for hwnd, title in visible_dialogs(process.pid):
            if hwnd not in answered:
                if not discard_prompt(hwnd, main, process, report, "close"):
                    raise RuntimeError(f"Unexpected shutdown dialog, left unanswered: {title}")
                answered.add(hwnd)
        try:
            process.wait(.02)
        except subprocess.TimeoutExpired:
            pass
    if process.poll() is None:
        raise RuntimeError("The host did not finish ordinary shutdown")
    report.update(exitCode=process.wait(5), mainWindowDestroyed=not bool(u.IsWindow(main)),
                  nativeWindowDestroyed=not bool(u.IsWindow(native)))
    report["normalHostExit"] = report["exitCode"] == 0
    if not report["normalHostExit"] or not report["mainWindowDestroyed"] or not report["nativeWindowDestroyed"]:
        raise RuntimeError("Normal exit and observer teardown were not proved")


def absolute_file(parser, path, label):
    if not path.is_absolute() or not path.is_file():
        parser.error(f"{label} must be an existing absolute file: {path}")
    return path.resolve(strict=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("host", "facade", "mme", "probe", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--proxy-generator", type=Path, help="Read-only PMM extension fixture generator")
    parser.add_argument("--proxy-abc", type=Path, help="Real Ogawa fixture with material index 3")
    parser.add_argument("--fixture-filename", default="names-fixture.pmx")
    parser.add_argument("--filename-diagnostics", action="store_true")
    parser.add_argument("--accept-source-path", action="store_true", help="Require actual MME saved source path proof")
    parser.add_argument("--verify-mme-path-roundtrip", action="store_true",
                        help="Reopen an owned EMM with a hidden subset and verify an actual second save")
    parser.add_argument("--startup-timeout", type=float, default=180)
    args = parser.parse_args()
    if args.verify_mme_path_roundtrip and not args.accept_source_path:
        parser.error("--verify-mme-path-roundtrip requires --accept-source-path")
    if (Path(args.fixture_filename).name != args.fixture_filename or
            any(char in args.fixture_filename for char in '<>:"/\\|?*\0') or
            not args.fixture_filename.casefold().endswith('.pmx')):
        parser.error("--fixture-filename must be a single legal PMX filename")
    if bool(args.proxy_generator) != bool(args.proxy_abc):
        parser.error("--proxy-generator and --proxy-abc must be supplied together")
    fixture_inputs = {}
    if args.proxy_generator:
        fixture_inputs = {"proxyGenerator": absolute_file(parser, args.proxy_generator, "--proxy-generator"),
                          "proxyAbc": absolute_file(parser, args.proxy_abc, "--proxy-abc")}
    sources = {"MikuMikuStudio.exe": absolute_file(parser, args.host, "--host"),
        "MMDFacade.dll": absolute_file(parser, args.facade, "--facade"),
        "MMEffect.dll": absolute_file(parser, args.mme, "--mme"),
        "scene_name_host_probe.dll": absolute_file(parser, args.probe, "--probe")}
    if digest(sources["MMEffect.dll"]) != ORIGINAL_MME_SHA256:
        parser.error("--mme must be the pinned unmodified MMEffect 0.37 x64")
    support = sources["MikuMikuStudio.exe"].parent / "MMSNvidiaAAFix.dll"
    if support.is_file():
        sources[support.name] = support
    if not args.out.is_absolute() or args.out.exists():
        parser.error("--out must be a fresh absolute evidence directory")
    output = args.out.resolve()
    output.mkdir(parents=True)
    install = output / "install"
    install.mkdir()
    for name, source in sources.items():
        if name == "MMEffect.dll":
            target = install / "PLUGINS/LEGACY/mme" / name
        elif name == "scene_name_host_probe.dll":
            target = install / "PLUGINS" / name
        else:
            target = install / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
    for name in ("data", "Local", "Roaming", "Temp", "resource-cache"):
        (install / name).mkdir()
    (install / "data/settings.json").write_text(json.dumps(dict(schemaVersion=1, sections=dict(
        autosave=dict(enabled=False), history=dict(steps=64, memoryMiB=256),
        language=dict(modelInfo=1, autoTranslate=0)))), encoding="utf-8")
    if args.accept_source_path:
        (install / 'PLUGINS/LEGACY/mme/MMEffect.ini').write_text(
            '[System]\nSkipValidation=true\nEMMAutoSave=true\n', encoding='ascii')
    # Filename transcoding is a separate old-ANSI boundary. Keep all model,
    # bone, morph and material Unicode payloads intact while isolating names.
    fixture = install / args.fixture_filename
    write_fixture(fixture)
    (output / "expected-fixture-names.json").write_text(json.dumps(fixture_names(), ensure_ascii=False, indent=2), encoding="utf-8")
    all_inputs = dict(sources, **fixture_inputs)
    inputs = {name: dict(path=str(path), sha256=digest(path)) for name, path in all_inputs.items()}
    before = {name: value["sha256"] for name, value in inputs.items()}
    trace = output / "host-trace.log"
    report = dict(passed=False, inputs=inputs, steps=[], ordinaryCommands=[], normalHostExit=False,
        nativePoseTestBindingRequested=False, probeUsesSceneSnapshot=False, generatedProxyMaterialTested=False,
        autoTranslationDictionaryTested=False, fullMmdHeaderCompatibility=False, globalGoalComplete=False,
        importUndoTested=False, importHistoryFixed=False,
        filenameDiagnosticsRequested=args.filename_diagnostics,
        nativeSourcePathTested=False, managedMmePathIssueFixed=False, legacyExpFilenameMigrated=False,
        pathFixScope="managed MME registration consumes native sourcePath; the 37 legacy filename forwarding exports remain unchanged",
        legacyNonAcpPathSupported=False, legacyPathIssueFixed=False,
        importUndoExclusion="The frozen MME-enabled candidate uses the original window import loader: model_import::CanPrepare refuses LegacyMmeModule/LegacyMmeHackLoaded. See docs/abi/history.md, Ordinary model import. Names lifecycle uses ordinary model deletion history instead.",
        acceptanceScope="native UTF8 source names and current non-proxy rendered material names, plus ordinary Facade getters",
        fixture=dict(path=str(fixture), sha256=digest(fixture)), installationBefore=installation_contract(install))
    prior_failure = ROOT / "build/facade-native-names-20261202/ordinary-names-04/report.json"
    if prior_failure.is_file():
        prior = json.loads(prior_failure.read_text(encoding="utf-8"))
        report["preservedImportUndoFailure"] = dict(path=str(prior_failure), sha256=digest(prior_failure),
            passed=prior.get("passed"), explanation="Kept unchanged; stage0/1 passed, but ordinary Undo import was unavailable.")
    path_failure = ROOT / "build/facade-native-names-20261202/ordinary-names-05/report.json"
    if path_failure.is_file():
        report["pathIssueEvidence"] = dict(path=str(path_failure), sha256=digest(path_failure),
            explanation="Unchanged Unicode name payload, earlier non-ACP emoji filename: names passed but MME history capture rejected a mismatched assignment object. Old filename encoding is not repaired or accepted by this names batch.")
    env = dict(os.environ, LOCALAPPDATA=str(install / "Local"), APPDATA=str(install / "Roaming"),
        TEMP=str(install / "Temp"), TMP=str(install / "Temp"), MMS_TEST_DISABLE_IME="1",
        MMS_CACHE_MANAGER_DIR=str(install / "resource-cache"), MIKUMIKUSTUDIO_TRACE_FILE=str(trace),
        MMS_TEST_TEXT_SERVICE_DIR=str(output / "text-service"))
    env.pop("MMS_PLUGIN_TEST_DIR", None)
    env["MMS_TEST_EXPECTED_SOURCE_PATH"] = str(fixture)
    env.pop("MMS_TEST_FILENAME_DIAGNOSTIC", None)
    if args.filename_diagnostics:
        env["MMS_TEST_FILENAME_DIAGNOSTIC"] = "1"
    previous = os.environ.get("MMS_TEST_TEXT_SERVICE_DIR")
    os.environ["MMS_TEST_TEXT_SERVICE_DIR"] = env["MMS_TEST_TEXT_SERVICE_DIR"]
    try:
        with private_desktop() as desktop:
            command = [str(install / "MikuMikuStudio.exe"), "--dx9", "--test-ui=isolated", "--test-desktop=" + desktop]
            report["command"] = command
            with gui_test_host(command, install, desktop, env, output / "process.log") as process:
                report.update(hostPid=process.pid, hostTid=process.tid, desktop=desktop,
                    runnerDesktop=thread_desktop_name(), observedDesktop=process.actual_desktop)
                if not desktop == report["runnerDesktop"] == process.actual_desktop:
                    raise RuntimeError("Runner and ordinary host do not share the private desktop")
                editor = ModelImportEditor(process)
                main, native = wait_ready(editor, process, args.startup_timeout)
                for name, window in (("mainWindow", main), ("observerWindow", native)):
                    receipt = desktop_receipt(window, process.pid, desktop, main=main)
                    if receipt["receivesInput"] or receipt["tid"] != process.tid:
                        raise RuntimeError("A test window is not on the verified non-input GUI thread")
                    report[name] = receipt
                report["receivesInput"] = False
                message = u.RegisterWindowMessageW(MESSAGE)
                if not message:
                    raise c.WinError(c.get_last_error())
                observe(editor, process, main, native, message, report, 0, "empty ordinary startup and old88 rejection", args.startup_timeout)
                editor.load_model(main, fixture, 1)
                report["ordinaryCommands"].append(dict(command=435, entry="Model/Load", path=str(fixture)))
                first = observe(editor, process, main, native, message, report, 1,
                    "public multilingual raw/display names and ordinary legacy names", args.startup_timeout)
                if first["NativeSourcePathVerified"] != 1:
                    raise RuntimeError("Native source path identity was not independently verified")
                report["nativeSourcePathTested"] = True
                report["loadedModules"] = loaded_modules(process, install, inputs)
                # The current MME-enabled loader intentionally does not use
                # native import history. Exercise the existing ordinary model
                # Delete transaction instead, including its owned confirmation.
                editor.choose(main, 436, 1)
                report["ordinaryCommands"].append(dict(control=436, row=1, notification="CBN_SELCHANGE"))
                delete_parent(editor, process, main, report, args.startup_timeout)
                editor.wait_for_models(main, 0, "ordinary model Delete")
                observe(editor, process, main, native, message, report, 2,
                    "old original object name rejects after ordinary model deletion", args.startup_timeout)
                editor.undo_redo(main, 400)
                report["ordinaryCommands"].append(dict(command=400, entry="Undo model deletion"))
                editor.wait_for_models(main, 1, "ordinary Undo model deletion")
                restored = observe(editor, process, main, native, message, report, 3,
                    "native and Facade names after Undo model deletion at a fresh generation", args.startup_timeout)
                editor.undo_redo(main, 401)
                report["ordinaryCommands"].append(dict(command=401, entry="Redo model deletion"))
                editor.wait_for_models(main, 0, "ordinary Redo model deletion")
                observe(editor, process, main, native, message, report, 2,
                    "model absent again and old original reference still rejected", args.startup_timeout)
                editor.undo_redo(main, 400)
                report["ordinaryCommands"].append(dict(command=400, entry="Undo redone model deletion"))
                editor.wait_for_models(main, 1, "ordinary second model restoration")
                restored_again = observe(editor, process, main, native, message, report, 3,
                    "second restoration retains named elements and rejects the prior restored reference", args.startup_timeout)
                for value in (restored, restored_again):
                    if any(value[key] != first[key] for key in ("ModelIdLo", "ModelIdHi")) or not value["StaleRejected"]:
                        raise RuntimeError("Deletion history changed the logical object ID or accepted its previous reference")
                generations = [first["Generation"], restored["Generation"], restored_again["Generation"]]
                if len(set(generations)) != 3 or not all(generations):
                    raise RuntimeError("The two ordinary model restorations did not produce fresh generations")
                project = install / "names-saved.pmm"
                background_save_as(editor, main, project, report)
                wait_idle(editor, process, main, "ordinary Save As complete", args.startup_timeout,
                    completed_save=project, fixture=fixture, report=report)
                if args.accept_source_path:
                    report["actualMmeSourcePath"] = saved_source_path(editor, project, fixture, args.startup_timeout)
                reopen_project = project
                if args.verify_mme_path_roundtrip:
                    object_key = next(iter(report["actualMmeSourcePath"]["storedObjectPaths"]))
                    visibility_key = object_key + '[0].show'
                    reopen_project = install / 'names-roundtrip.pmm'
                    report['mmePathRoundtrip'] = seed_visibility_project(project, reopen_project, visibility_key)
                editor.open(main, reopen_project)
                editor.wait_for_models(main, 1, "ordinary saved project reopened")
                wait_idle(editor, process, main, "ordinary Open complete", args.startup_timeout)
                reopened = observe(editor, process, main, native, message, report, 4,
                    "names and stable element IDs after ordinary PMM reopen", args.startup_timeout)
                report["ordinaryCommands"] += [dict(command=208, entry="File/Save As", path=str(project)),
                    dict(command=205, entry="File/Open", path=str(reopen_project))]
                if args.verify_mme_path_roundtrip:
                    checked = install / 'names-roundtrip-checked.pmm'
                    background_save_as(editor, main, checked, report)
                    wait_idle(editor, process, main, 'ordinary roundtrip Save As complete', args.startup_timeout,
                        completed_save=checked, fixture=fixture, report=report)
                    receipt = saved_source_path(editor, checked, fixture, args.startup_timeout)
                    value = effect_visibility(checked, visibility_key)
                    if value not in ('false', '0'):
                        raise RuntimeError(f"Real MME lost a hidden subset while reopening its full source path: {value}")
                    report['mmePathRoundtrip'].update(verified=True, actualMmeSourcePath=receipt,
                        visibilityValue=value, checkedProject=str(checked))
                    report['ordinaryCommands'].append(dict(command=208, entry='File/Save As roundtrip proof', path=str(checked)))
                report["savedProject"] = dict(path=str(project), sha256=digest(project), bytes=project.stat().st_size)
                report["modelGenerations"] = generations + [reopened["Generation"]]
                report["modelDeletionHistory"] = dict(tested=True, deletionCommand=437, undoCommand=400,
                    redoCommand=401, restorationCount=2, usedOrdinaryOwnedConfirmation=True,
                    modelStableIdPreserved=True, namedElementIdsPreserved=True,
                    originalReferenceRejectedWhenAbsent=True, priorRestoredReferenceRejectedOnNextRestore=True,
                    importUndoTested=False)
                if args.accept_source_path:
                    try:
                        str(fixture).encode('mbcs', errors='strict')
                        non_acp = False
                    except UnicodeEncodeError:
                        non_acp = True
                    report["managedMmePathIssueFixed"] = True
                    report["managedMmeNonAcpPathTested"] = non_acp
                    report["sourcePathLengths"] = dict(utf8PayloadBytes=len(str(fixture).encode('utf-8')),
                        utf16CodeUnits=len(str(fixture).encode('utf-16-le'))//2)
                if fixture_inputs:
                    sidecar = install / "generated-extra-3.mdsmesh.abc"
                    shutil.copy2(fixture_inputs["proxyAbc"], sidecar)
                    generated = install / "names-generated.pmm"
                    saved_hash = digest(project)
                    prepare = [str(fixture_inputs["proxyGenerator"]), "--bind-pmm", str(project),
                               str(generated), sidecar.name, "0"]
                    with (output / "prepare-generated-fixture.log").open("w", encoding="utf-8") as log:
                        result = subprocess.run(prepare, cwd=install, stdout=log, stderr=subprocess.STDOUT,
                            timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
                    report["generatedFixturePreparation"] = dict(command=prepare, exitCode=result.returncode,
                        originalProjectUnchanged=digest(project) == saved_hash,
                        sidecar=dict(path=str(sidecar), sha256=digest(sidecar)))
                    if result.returncode or digest(project) != saved_hash or digest(sidecar) != inputs["proxyAbc"]["sha256"]:
                        raise RuntimeError("Read-only generated material fixture preparation failed")
                    editor.open(main, generated)
                    editor.wait_for_models(main, 1, "ordinary generated-cache project reopened")
                    wait_idle(editor, process, main, "ordinary generated-cache Open complete", args.startup_timeout)
                    proxy = observe(editor, process, main, native, message, report, 5,
                        "actual proxy extra material native and Facade names", args.startup_timeout)
                    if proxy["GeneratedProxyVerified"] != 1:
                        raise RuntimeError("The observer did not prove an actual generated material")
                    report["ordinaryCommands"].append(dict(command=205, entry="File/Open generated cache", path=str(generated)))
                    report["generatedFixturePreparation"]["project"] = dict(path=str(generated), sha256=digest(generated))
                    report["generatedProxyMaterialTested"] = True
                    report["acceptanceScope"] = "native UTF8 source names, actual generated proxy material names, and ordinary Facade getters"
                    report["modelGenerations"].append(proxy["Generation"])
                close_normal(editor, process, main, native, report)
        trace_text = trace.read_text(encoding="utf-8", errors="replace")
        if "native DLL discovered without a manifest" not in trace_text or "LEGACY_MME " not in trace_text:
            raise RuntimeError("Trace did not confirm manifestless native discovery and actual MME")
        for stage in range(6 if fixture_inputs else 5):
            if f"scene-name-probe stage={stage} " not in trace_text:
                raise RuntimeError(f"Native check completion for stage {stage} is absent")
        report.update(passed=True, manifestlessLoadingConfirmed=True, originalMmeMapped=True)
    except Exception as error:
        report.update(error=repr(error), traceback=traceback.format_exc())
    finally:
        if previous is None:
            os.environ.pop("MMS_TEST_TEXT_SERVICE_DIR", None)
        else:
            os.environ["MMS_TEST_TEXT_SERVICE_DIR"] = previous
        report["inputHashesAfter"] = {name: digest(path) for name, path in all_inputs.items()}
        report["sourceFilesUnchanged"] = report["inputHashesAfter"] == before and digest(fixture) == report["fixture"]["sha256"]
        report["passed"] = report["passed"] and report["sourceFilesUnchanged"]
        report["installationAfter"] = installation_contract(install)
        (output / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(dict(report=str(output / "report.json"), passed=report["passed"])), flush=True)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
