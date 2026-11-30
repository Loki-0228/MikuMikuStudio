"""Check all four registration buttons against native SDK snapshots on a private desktop."""
import argparse
import ctypes as c
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

from run_camera_motion_write_probe import digest, isolated_env
from run_model_import_probe import ModelImportEditor
from run_native_registration_probe import pmd, pmx
from run_negative_environment_author_probe import BASE, pmm_records
from run_ordinary_morph_workflow import differs, read_snapshot, verify_signed_pmm, with_keys
from private_ui_desktop import gui_test_host, private_desktop
from pmd_selection_fixtures import make_fixture


class MorphEditor(ModelImportEditor):
    probe_class = 'MMSOrdinaryMorphWorkflowProbe'

    def loaded(self, main):
        if self.dismiss_model_information() or not self.api.IsWindowEnabled(main):
            return False
        combo = self.api.GetDlgItem(main, 436)
        rows = c.c_size_t()
        # Initial plugin discovery and GPU setup can occupy the UI thread even
        # after the model selector HWND exists. Only poll the read-only count.
        return combo and self.api.SendMessageTimeoutW(combo, 0x146, 0, 0, 2, 250, c.byref(rows)) and rows.value == 2


def exercise(process, case, report):
    editor = MorphEditor(process)
    main = editor.wait(lambda: next((h for h, kind, _ in editor.windows()
                                    if kind == 'Polygon Movie Maker'), None), 'MMS main window')
    editor.wait(lambda: editor.loaded(main), 'model load', timeout=120)
    editor.select_mode(main, 1)
    probe = editor.wait(editor.probe, 'manifestless motion probe', timeout=15)

    def snapshot(label, expected_frame, expected_keys=None, expected_selection=None):
        sequence = len(report['steps']) + 1

        def read():
            status = editor.send(probe, 0x8074, sequence)
            if status in (-4, -7, -8):
                return None
            if status:
                raise RuntimeError(f'{label}: SDK snapshot returned {status}')
            return read_snapshot(case / f'motion-{sequence}.tsv')

        frame, active, tracks, keys = editor.wait(read, label, timeout=15)
        if frame != expected_frame or not active & 1:
            raise AssertionError(f'{label}: frame {frame}, active flags {active}')
        if expected_keys is not None and (delta := differs(expected_keys, keys)):
            raise AssertionError(f'{label}: {delta}')
        selected = set()
        for line in (case / f'motion-{sequence}.tsv').read_text(encoding='utf8').splitlines():
            row = line.split('\t')
            if row[0] == 'key' and int(row[4]) & 1:
                selected.add((tracks[row[1]][0], int(row[2])))
        if expected_selection is not None and selected != expected_selection:
            raise AssertionError(f'{label}: selected {selected}, expected {expected_selection}')
        report['steps'].append({'label': label, 'frame': frame, 'keys': keys, 'selected': sorted(selected)})
        return tracks, keys

    def button(button_id):
        control = editor.api.GetDlgItem(main, button_id)
        if not control or not editor.api.IsWindowEnabled(control):
            raise RuntimeError(f'button {button_id} is unavailable')
        editor.send(control, 0xF5)  # BM_CLICK sends BN_CLICKED to the main window.

    tracks, original = snapshot('initial SDK snapshot', 0)
    names = [(int(index), name) for index, (name, flags) in tracks.items() if not flags & 2]
    if len(names) != 4 or any(set(original[name]) != {0} for _, name in names):
        raise AssertionError(f'fixture must contain four editable morphs with only root keys: {original}')
    states = [original]
    edits = [(504, 525, 7, 25), (509, 524, -9, 50), (514, 527, 13, 75), (519, 526, -15, 100)]
    for (index, name), (combo_id, button_id, frame, percent) in zip(names, edits, strict=True):
        combo = editor.combo(main, combo_id)
        if editor.send(combo, 0x146) != 1:
            raise AssertionError(f'morph selector {combo_id} should contain one fixture morph')
        editor.choose(main, combo_id, 0)
        editor.seek(main, frame)
        slider = editor.api.GetDlgItem(main, combo_id + 1)
        editor.send(slider, 0x405, 1, percent)  # TBM_SETPOS
        editor.send(main, 0x114, 8, slider)  # WM_HSCROLL, TB_ENDTRACK
        button(button_id)
        states.append(with_keys(states[-1], {name: {frame: percent / 100}}))
        snapshot(f'button {button_id} registered only {name}', frame, states[-1])
        if button_id == 524:
            # The in-process probe writes an independent key through the public ABI.
            status = editor.send(probe, 0x8076, index, 19)
            if status:
                raise RuntimeError(f'plugin range write failed: {status}')
            states.append(with_keys(states[-1], {name: {19: .875}}))
            snapshot('plugin inserted one key between button operations', frame, states[-1])

    editor.seek(main, -2)
    for i in reversed(range(1, len(states))):
        editor.undo_redo(main, 400)
        snapshot(f'undo operation {i}', -2, states[i - 1])
    editor.seek(main, 3)
    for i in range(1, len(states)):
        editor.undo_redo(main, 401)
        snapshot(f'redo operation {i}', 3, states[i])

    brow, eyes, _, other = [name for _, name in names]
    final = with_keys(states[-1], {brow: {22: .875}})
    if status := editor.send(probe, 0x8076, names[0][0], 22):
        raise RuntimeError(f'second plugin range write failed: {status}')
    snapshot('plugin authored the next redo candidate', 3, final)
    editor.undo_redo(main, 400)
    snapshot('undid the second plugin edit', 3, states[-1])
    editor.choose(main, 434, 0)  # All frames
    for edit in (425, 426):
        text = c.create_unicode_buffer('-15')
        editor.send(editor.api.GetDlgItem(main, edit), 0x0C, 0, c.addressof(text))
    button(415)
    snapshot('selected just the other negative key', 3, states[-1], {(other, -15)})
    editor.seek(main, 7)
    button(525)
    snapshot('same positive value selected the brow without clearing negative keys', 7, states[-1],
             {(brow, 7), (other, -15)})
    editor.seek(main, -9)
    button(524)
    snapshot('same negative value selected the eyes and cleared positive marks', -9, states[-1],
             {(eyes, -9), (other, -15)})
    editor.undo_redo(main, 401)
    snapshot('redo survived both selection-only registrations', -9, final)
    editor.seek(main, 3)

    project = case / 'single-morph.pmm'
    editor.save_as(main, project)
    editor.wait(lambda: editor.api.IsWindowEnabled(main), 'Save As completed')
    report['savedNegativeKeys'] = verify_signed_pmm(pmm_records(project)[BASE], tracks, final)
    report['projectSha256'] = digest(project)
    editor.open(main, project)
    editor.wait(lambda: editor.api.IsWindowEnabled(main)
                and not editor.api.IsWindowEnabled(editor.api.GetDlgItem(main, 400)), 'PMM reopen reset history')
    editor.wait_for_models(main, 1, 'reloaded model')
    editor.select_mode(main, 1)
    snapshot('reopened project', 3, final)
    editor.post(main, 0x10)
    start = time.monotonic()
    deadline = start + 130
    while process.poll() is None and time.monotonic() < deadline:
        for dialog, kind, title in editor.windows():
            if kind == '#32770' and title in ('終了', 'Quit', '退出') and editor.api.IsWindowVisible(dialog):
                editor.post(dialog, 0x111, 1)
        # COM and USER32 may synchronously message the driver during teardown.
        try:
            process.wait(timeout=.5)
        except subprocess.TimeoutExpired:
            pass
    report['exitSeconds'] = round(time.monotonic() - start, 3)
    report['exitCode'] = process.poll()
    if report['exitCode'] != 0:
        raise RuntimeError(f'MMS did not exit cleanly, code {report["exitCode"]}, windows {editor.windows()}')


def run(args, kind):
    case = Path(tempfile.mkdtemp(prefix=f'single-{kind}-', dir=args.out.resolve()))
    print(case, flush=True)
    host = Path(shutil.copy2(args.install / 'MikuMikuStudio.exe', case))
    shutil.copy2(args.install / 'MMDFacade.dll', case)
    package = case / 'PLUGINS/MotionProbe'
    package.mkdir(parents=True)
    dll = Path(shutil.copy2(args.probe, package))
    make_fixture(case, 255, [''] * 10)
    model = case / ('registration.' + kind)
    model.write_bytes((pmx if kind == 'pmx' else pmd)())
    settings = case / 'data'
    settings.mkdir()
    (settings / 'settings.json').write_text(json.dumps({'schemaVersion': 1, 'sections': {
        'autosave': {'enabled': False}, 'history': {'steps': 64, 'memoryMiB': 256}}}), encoding='utf-8')
    trace = case / 'host.log'
    env = dict(isolated_env(case), MMS_TEST_DISABLE_IME='1', MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    report = {'passed': False, 'model': kind, 'renderer': args.renderer, 'steps': [],
              'hostSha256': digest(host), 'probeSha256': digest(dll), 'modelSha256': digest(model)}
    try:
        with private_desktop() as desk, gui_test_host(
                [str(host), '--test-ui=isolated', '--test-desktop=' + desk, '--' + args.renderer, str(model)],
                case, desk, env, case / 'process.log') as process:
            report['desktop'] = process.actual_desktop
            exercise(process, case, report)
        log = trace.read_text(encoding='utf8', errors='replace')
        if 'native DLL discovered without a manifest' not in log:
            raise AssertionError('missing native discovery in the host trace')
        if args.renderer == 'dx12' and 'DX12 viewport presented first frame' not in log:
            raise AssertionError('missing native DX12 presentation in the host trace')
        report['passed'] = True
    except Exception as error:
        report['error'] = repr(error)
        raise
    finally:
        (case / 'verification.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for path in ('install', 'probe', 'out'):
        parser.add_argument('--' + path, type=Path, required=True)
    parser.add_argument('--model', choices=('pmx', 'pmd'), action='append')
    parser.add_argument('--renderer', choices=('dx9', 'dx12'), default='dx9')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    if sys.getwindowsversion().major >= 10:
        # The common file dialogs initialize TSF on this non-input desktop.
        # Owning its monitor separately lets MMS release COM on normal exit.
        if importlib.util.find_spec('win32job') is None:
            parser.error('This test uses private Windows text services. Run it with Python and pywin32 installed.')
        if not os.environ.get('MMS_TEST_TEXT_SERVICE_DIR'):
            os.environ['MMS_TEST_TEXT_SERVICE_DIR'] = str(args.out.resolve() / 'text-service')
    for kind in args.model or ('pmx', 'pmd'):
        run(args, kind)


if __name__ == '__main__':
    main()
