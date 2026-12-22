"""Exercise successful and failed .x/VAC imports in the ordinary native DX12 viewport."""
import argparse
import ctypes as c
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from run_camera_motion_write_probe import Editor, digest, isolated_env
from run_geometry_probe import accessory

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop


def check_scene_timing(trace):
    records = {'frame': {}, 'stages': {}, 'scene': {}}
    for kind, fields in re.findall(r'dx12-gpu-(frame|stages|scene) ([^\r\n]+)', trace):
        row = dict(re.findall(r'(\w+)=([^\s]+)', fields))
        serial = int(row['serial'])
        if serial in records[kind]:
            raise AssertionError(('duplicate GPU record', kind, serial))
        records[kind][serial] = row
    frames = records['frame']
    if not frames or any(rows.keys() != frames.keys() for rows in records.values()):
        raise AssertionError('unpaired frame, stages or scene timestamps')
    empty = 0
    for serial, frame in frames.items():
        stages = records['stages'][serial]
        scene = records['scene'][serial]
        for group, total, names in (
                (scene, stages['scene_ms'], 'targets layers preprocess projected opaque transparent edges resolve finish'),
                (stages, frame['render_ms'], 'geometry shadow scene viewport post hud')):
            parts = [float(group[name+'_ms']) for name in names.split()]
            # Each field, including the aggregate, is rounded to 0.0001 ms.
            if not (min(parts) >= 0 and abs(sum(parts)-float(total)) < 0.0006):
                raise AssertionError(('inconsistent GPU timing', serial, group, total))
        if int(frame['vertices']) == 0:
            empty += 1
            if float(frame['skin_ms']) or float(frame['submit_gap_ms']):
                raise AssertionError(('unexpected skinning on empty scene', serial))
    if not 0 < empty < len(frames):
        raise AssertionError('expected both empty and populated scene timings')
    return {'frames': len(frames), 'empty': empty}


def run(install, out):
    out.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix='accessory-import-', dir=out))
    exe = work / 'MikuMikuStudio.exe'
    shutil.copy2(install / exe.name, exe)
    shutil.copy2(install / 'MMDFacade.dll', work)
    (work / 'data').mkdir()
    (work / 'data/settings.json').write_text(json.dumps({'schemaVersion': 1, 'sections': {
        'antialias': {'algorithm': 0, 'enabled': False}, 'autosave': {'enabled': False}}}), encoding='utf8')
    valid = work / 'triangle.x'
    valid.write_text(accessory().replace('TextureFilename {"color.bmp";}', ''), encoding='ascii')
    invalid = work / 'invalid.vac'
    invalid.write_text('Missing mesh\nnot-present.x\n1\n0,0,0\n0,0,0\n', encoding='ascii')
    trace = work / 'mms.trace'
    env = dict(isolated_env(work), MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_DX12_GPU_TIMING='3',
               MMS_TEST_DISABLE_IME='1')
    report = {'host': digest(exe), 'steps': [], 'passed': False}

    def log():
        return trace.read_text('utf8', errors='replace') if trace.exists() else ''

    try:
        with private_desktop() as desktop, gui_test_host(
                [str(exe), '--dx12', '--test-ui=isolated', '--test-desktop='+desktop],
                work, desktop, env, work/'studio.log') as process:
            editor = Editor(process)
            report['desktop'] = process.actual_desktop
            main = editor.wait(lambda: next((h for h, _, _ in editor.windows()
                                             if editor.api.GetDlgItem(h, 472)), None), 'accessory controls')
            combo = editor.api.GetDlgItem(main, 471)
            editor.wait(lambda: 'DX12 viewport presented first frame' in log(), 'native presentation')

            def observe(label, expected_count):
                frames = log().count('dx12-gpu-frame')
                editor.wait(lambda: log().count('dx12-gpu-frame') >= frames+2, 'frames after '+label)
                count = editor.send(combo, 0x146)  # CB_GETCOUNT
                current = editor.send(combo, 0x147)  # CB_GETCURSEL
                generations = re.findall(r'DX12 viewport generation=(\d+)', log())
                report['steps'].append(dict(action=label, count=count, selection=current, generations=generations))
                if count != expected_count or current != expected_count-1:
                    raise AssertionError(report['steps'][-1])
                if len(generations) != 1 or 'fallback frame after preview teardown' in log():
                    raise AssertionError(f'{label} rebuilt the viewport: {generations}')

            def import_file(path):
                editor.post(main, 0x111, 472, editor.api.GetDlgItem(main, 472))
                edit, button = editor.wait(editor.file_dialog, 'accessory file picker')
                value = c.create_unicode_buffer(str(path))
                editor.send(edit, 0x0c, 0, c.addressof(value))
                editor.post(button, 0xf5)
                editor.wait(lambda: not editor.api.IsWindow(edit), 'file picker closed')
                if path == invalid:
                    def error_button():
                        for window, kind, _ in editor.windows():
                            if kind == '#32770' and editor.api.IsWindowVisible(window):
                                button = editor.api.FindWindowExW(window, None, 'Button', None)
                                if button and not editor.api.FindWindowExW(window, button, 'Button', None):
                                    return button
                    dismiss = editor.wait(error_button, 'missing accessory error')
                    editor.post(dismiss, 0xf5)
                    editor.wait(lambda: not editor.api.IsWindow(dismiss), 'error dismissed')
                editor.send(main, 0)

            observe('empty', 0)
            import_file(invalid)
            observe('rejected on empty scene', 0)
            import_file(valid)
            observe('appended', 1)
            import_file(invalid)
            observe('rejected with accessory selected', 1)
            editor.post(main, 0x10)
            deadline = time.monotonic()+180
            while time.monotonic() < deadline:
                for dialog, kind, _ in editor.windows():
                    if kind == '#32770' and editor.api.IsWindowVisible(dialog):
                        button = editor.api.GetDlgItem(dialog, 7) or editor.api.GetDlgItem(dialog, 1)
                        if button:
                            editor.post(button, 0xf5)
                try:
                    report['exit'] = process.wait(.25)
                    break
                except subprocess.TimeoutExpired:
                    pass
            if report.get('exit') != 0:
                raise RuntimeError('MMS did not exit normally')
            report['timing'] = check_scene_timing(log())
            report['passed'] = True
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        target = work / 'verification.json'
        target.write_text(json.dumps(report, indent=2), encoding='utf8')
        print(target, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--install', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    run(args.install.resolve(), args.out.resolve())
