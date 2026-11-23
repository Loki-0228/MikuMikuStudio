"""Exercise ordinary all-morph registration and VSQ import in a Release window."""

import argparse
import ctypes as c
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from run_accessory_motion_probe import AccessoryEditor
from run_camera_motion_write_probe import digest, isolated_env
from run_geometry_probe import pmd, pmx
from run_negative_environment_author_probe import BASE, pmm_records

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pmd_selection_fixtures import make_fixture


def vsq(vowel):
    source = ('[EventList]\n0=ID#0000\n0=ID#0001\n480=EOS\n[ID#0001]\nLength=480\n'
              f'LyricHandle=h#00000001\n[h#00000001]\nL0="{vowel}","{vowel}",0\n').encode('ascii')
    track = bytearray(b'\0\xff\x51\x03\x07\xa1\x20')
    for index in range(0, len(source), 100):
        data = source[index:index + 100]
        line = b'DM:0000:' + data
        track.extend(b'\0\xff\x01' + bytes([len(line)]) + line)
    track.extend(b'\0\xff\x2f\0')
    return b'MThd' + struct.pack('>IHHH', 6, 0, 1, 480) + b'MTrk' + struct.pack('>I', len(track)) + track


class MorphEditor(AccessoryEditor):
    probe_class = 'MMSOrdinaryMorphWorkflowProbe'

    def import_vsq(self, main, path):
        self.post(main, 0x111, 224)
        edit, button = self.wait(self.file_dialog, 'ordinary Import VSQ dialog')
        name = c.create_unicode_buffer(str(path))
        if not self.send(edit, 0x0c, 0, c.addressof(name)):
            raise RuntimeError('VSQ picker rejected the fixture path')
        self.post(button, 0xf5)
        self.wait(lambda: not self.api.IsWindow(edit) and self.api.IsWindowEnabled(main), 'VSQ picker completed')


def read_snapshot(path):
    tracks, keys = {}, {}
    frame = active = None
    for line in path.read_text(encoding='utf-8').splitlines():
        flavor, *values = line.split('\t')
        if flavor == 'frame':
            frame, active = map(int, values)
        elif flavor == 'track':
            index, flags, name = values
            tracks[index] = (name, int(flags))
            keys[name] = {}
        elif flavor == 'key':
            index, at, value, _ = values
            keys[tracks[index][0]][int(at)] = float(value)
        else:
            raise RuntimeError(f'unexpected motion probe output {line!r}')
    if frame is None or not tracks or len(tracks) != len(keys):
        raise RuntimeError(f'invalid motion probe output {path}')
    return frame, active, tracks, keys


def with_keys(tracks, additions):
    result = {name: keys.copy() for name, keys in tracks.items()}
    for name, keys in additions.items():
        result[name].update(keys)
    return result


def differs(expected, got):
    for name in sorted(expected.keys() | got.keys()):
        left, right = expected.get(name, {}), got.get(name, {})
        if left.keys() != right.keys() or any(not math.isclose(value, right[at], abs_tol=1e-6)
                                              for at, value in left.items()):
            return f'{name!r}: expected {left}, got {right}'


def verify_signed_pmm(data, tracks, expected):
    version, count = struct.unpack_from('<II', data)
    if version != 1 or len(data) != 8 + 164 * count:
        raise RuntimeError('ordinary saved PMM has a malformed signed key section')
    rows = {}
    for index in range(count):
        offset = 8 + 164 * index
        slot, kind, morph, frame = struct.unpack_from('<IIIi', data, offset)
        if slot or kind != 1 or str(morph) not in tracks or frame >= 0:
            raise RuntimeError(f'unexpected saved signed morph row {index}')
        name, _ = tracks[str(morph)]
        weight, = struct.unpack_from('<d', data, offset + 36)
        motions = rows.setdefault(name, {})
        if frame in motions:
            raise RuntimeError(f'duplicate saved signed morph key {name!r} at {frame}')
        motions[frame] = weight
    signed = {name: {frame: value for frame, value in keys.items() if frame < 0}
              for name, keys in expected.items()}
    if difference := differs(signed, rows):
        raise RuntimeError(f'ordinary saved PMM signed registrations: {difference}')
    return count


def run(kind, args, host_hash):
    case = Path(tempfile.mkdtemp(prefix=f'ordinary-morph-{kind}-', dir=args.out))
    print(case, flush=True)
    exe = Path(shutil.copy2(args.install / 'MikuMikuStudio.exe', case / 'MikuMikuStudio.exe'))
    if digest(exe) != host_hash:
        raise RuntimeError('Release changed while copying the test install')
    for name in ('MMDFacade.dll', 'MMHack.dll'):
        shutil.copy2(args.install / name, case / name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/OrdinaryMorphWorkflowProbe'
    package.mkdir(parents=True)
    dll = Path(shutil.copy2(args.probe, package / 'ordinary_morph_workflow_host_probe.dll'))
    make_fixture(case, 255, [''] * 10)
    model = case / f'model.{kind}'
    model.write_bytes((pmx if kind == 'pmx' else pmd)(include_vsq_faces=True))
    menu_vsq, drop_vsq = case / 'lip-menu.vsq', case / 'lip-drop.VSQ'
    menu_vsq.write_bytes(vsq('e'))
    drop_vsq.write_bytes(vsq('a'))
    trace = case / 'host.log'
    argv = [str(exe), *([] if args.native_dx12 else ['--dx9']), str(model)]
    fixtures = (model, menu_vsq, drop_vsq, case / 'color.bmp')
    report = dict(passed=False, argv=argv, hostSha256=host_hash, probeSha256=digest(dll),
                  inputs={path.name: digest(path) for path in fixtures}, stages=[])
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    process = subprocess.Popen(argv, cwd=case, env=env)
    editor = MorphEditor(process)
    stage = 0

    def capture(label, expected_frame=None, expected=None, require_active=True):
        nonlocal stage
        stage += 1
        path = case / f'motion-{stage}.tsv'

        def attempt():
            result = editor.send(probe, 0x8074, stage)
            if result in (-4, -7, -8):
                return False
            if result:
                raise RuntimeError(f'{label}: motion probe returned {result}')
            return read_snapshot(path)

        frame, active, tracks, keys = editor.wait(attempt, label, timeout=30)
        if expected_frame is not None and frame != expected_frame:
            raise RuntimeError(f'{label}: expected playhead {expected_frame}, got {frame}')
        if require_active and not (active & 1):
            raise RuntimeError(f'{label}: the model is not selected for editing')
        if expected is not None and (difference := differs(expected, keys)):
            raise RuntimeError(f'{label}: {difference}')
        report['stages'].append(dict(step=label, frame=frame, keys=keys))
        return tracks, keys

    def undo_redo(command, label, frame, expected):
        editor.undo_redo(main, command)
        capture(label, frame, expected)

    def file_has_analysis(path, label):
        if not path.is_file() or not path.stat().st_size:
            raise RuntimeError(f'{label}: missing the native analysis output')

    try:
        main = editor.wait(lambda: next((window for window, cls, _ in editor.windows()
                                        if cls == 'Polygon Movie Maker'), None), 'ordinary Release main window')
        editor.api.SetWindowPos(main, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless morph workflow probe')
        def loaded_model():
            for dialog, cls, title in editor.windows():
                if cls == '#32770' and ('model infoma' in title.casefold() or 'model informa' in title.casefold()):
                    button = editor.api.GetDlgItem(dialog, 1)
                    if not button:
                        raise RuntimeError('model information dialog did not expose its OK button')
                    editor.post(button, 0xf5)
                    return False
            combo = editor.api.GetDlgItem(main, 436)
            return combo and editor.send(combo, 0x146) == 2 and editor.api.IsWindowEnabled(main)

        editor.wait(loaded_model, 'ordinary model startup published its selector row')
        editor.select_mode(main, 1)
        tracks, original = capture('initial morph roots', 0)
        editable = {name for name, flags in tracks.values() if not flags & 2}
        if len(editable) < 5 or not {'あ', 'い'} <= editable or any(set(keys) != {0} for name, keys in original.items()
                                                                    if name in editable):
            raise RuntimeError(f'fixture did not open with a clean editable morph roster: {original}')

        editor.seek(main, 17)
        editor.send(main, 0x111, 229)
        positive = with_keys(original, {name: {17: original[name][0]} for name in editable})
        capture('command 229 registered every editable morph at frame 17', 17, positive)
        editor.seek(main, -9)
        editor.send(main, 0x111, 229)
        signed = with_keys(positive, {name: {-9: original[name][0]} for name in editable})
        capture('command 229 registered every editable morph at frame -9', -9, signed)

        editor.import_vsq(main, menu_vsq)
        menu = with_keys(signed, {'あ': {-2: 0, 0: .5, 13: .5, 15: 0},
                                 'い': {-2: 0, 0: .3, 13: .3, 15: 0}})
        capture('command 224 inserted cross-zero vowel keys and landed on the last note', 15, menu)
        file_has_analysis(menu_vsq.with_suffix('.txt'), 'ordinary menu VSQ')
        editor.seek(main, -1)
        undo_redo(400, 'Undo 224 restored both signed sides without seeking', -1, signed)
        undo_redo(400, 'Undo latest 229 removed only negative registrations', -1, positive)
        undo_redo(400, 'Undo earliest 229 removed all 17-frame registrations atomically', -1, original)
        undo_redo(401, 'Redo earliest 229 restored positive keys from a negative playhead', -1, positive)
        undo_redo(401, 'Redo latest 229 restored negative keys', -1, signed)
        undo_redo(401, 'Redo 224 restored native and negative keys without seeking', -1, menu)
        undo_redo(400, 'Undo 224 restored a distinct source before the drop', -1, signed)

        if editor.send(probe, 0x8075):
            raise RuntimeError('same-process WM_DROPFILES delivery failed')
        dropped = with_keys(signed, {'あ': {-2: 0, 0: .7, 13: .7, 15: 0}})
        capture('uppercase VSQ drop inserted independent native and signed keys', 15, dropped)
        file_has_analysis(drop_vsq.with_suffix('.txt'), 'ordinary dropped VSQ')
        editor.seek(main, 6)
        if editor.send(probe, 0x8075):
            raise RuntimeError('second same-process WM_DROPFILES delivery failed')
        capture('identical VSQ drop did not seek or add history', 6, dropped)
        undo_redo(400, 'one Undo removed the dropped import and superseded old Redo', 6, signed)
        undo_redo(401, 'one Redo restored the dropped import', 6, dropped)

        project = case / 'ordinary-morph-workflow.pmm'
        editor.save_as(main, project)
        records = pmm_records(project)
        if BASE not in records:
            raise RuntimeError('ordinary saved PMM lacks signed morph registrations')
        report['savedSignedMorphCount'] = verify_signed_pmm(records[BASE], tracks, dropped)
        report['projectSha256'] = digest(project)
        editor.open(main, project)
        editor.wait(lambda: any(cls == 'Polygon Movie Maker' and project.name in title
                                for _, cls, title in editor.windows()), 'ordinary PMM Open completed')
        editor.select_mode(main, 1)
        capture('ordinary PMM reopened the signed and native morph keys', 6, dropped)
        undo = editor.api.GetDlgItem(main, 400)
        editor.wait(lambda: undo and not editor.api.IsWindowEnabled(undo),
                    'ordinary PMM Open cleared undo controls after deferred refresh', timeout=8)
        editor.post(main, 0x10)
        report['exitCode'] = process.wait(timeout=20)
        log = trace.read_text(encoding='utf-8', errors='replace')
        if report['exitCode'] or 'native DLL discovered without a manifest' not in log:
            raise RuntimeError('expected manifestless discovery and clean shutdown')
        if args.native_dx12 and ('DX12 viewport presented first frame' not in log or 'falling back to DX9' in log):
            raise RuntimeError('the ordinary host did not present a native DX12 frame')
        if args.native_dx12:
            report['nativeDx12Presented'] = True
        if any(report['inputs'][path.name] != digest(path) for path in fixtures):
            raise RuntimeError('an ordinary edit changed the source fixtures')
        report['passed'] = True
    except Exception as failure:
        report['error'] = repr(failure)
        report['windows'] = editor.windows()
    finally:
        if process.poll() is None:
            process.terminate()
            process.wait(timeout=10)
        (case / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
    print(json.dumps(dict(kind=kind, passed=report['passed'], stageCount=len(report['stages']),
                          error=report.get('error'), report=str(case / 'verification.json')), ensure_ascii=False), flush=True)
    return report['passed']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for path in ('install', 'probe', 'out'):
        parser.add_argument('--' + path, type=Path, required=True)
    parser.add_argument('--expected-host-sha256')
    parser.add_argument('--model', choices=('pmx', 'pmd'), action='append')
    parser.add_argument('--native-dx12', action='store_true')
    args = parser.parse_args()
    args.install, args.probe, args.out = (path.resolve() for path in (args.install, args.probe, args.out))
    host = args.install / 'MikuMikuStudio.exe'
    for path in (host, args.install / 'MMDFacade.dll', args.install / 'MMHack.dll', args.probe):
        if not path.is_file():
            parser.error(f'required file does not exist {path}')
    host_hash = digest(host)
    if args.expected_host_sha256 and args.expected_host_sha256.casefold() != host_hash:
        parser.error(f'Release SHA-256 differs from requested build {host_hash}')
    args.out.mkdir(parents=True, exist_ok=True)
    passed = [run(kind, args, host_hash) for kind in (args.model or ('pmx', 'pmd'))]
    return 0 if all(passed) else 1


if __name__ == '__main__':
    raise SystemExit(main())
