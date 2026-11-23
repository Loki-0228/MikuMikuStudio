"""Verify the 1.23 negative environment curve writer through an ordinary MMS installation."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

from run_camera_motion_write_probe import digest, isolated_env
from run_negative_environment_author_probe import BASE, POSITIVE, SIGNED, author_binding, pmm_records
from run_signed_scene_probe import SignedSceneEditor


CURSOR = b'org.mikudancestudio.timeline.signed_cursor.v1'
MARKERS = [
    'environment curve 1.23 rejected malformed late rows and worker without publishing mode or endpoint changes',
    'environment curve 1.23 authored all three tracks, edited raw endpoints and kept unrelated frozen sources eligible',
    'environment curve 1.23 switched Native and Authored intervals to Legacy while retaining their raw values',
    'environment curve 1.23 ordinary Undo restored all three initial tracks without losing frozen writes',
    'environment curve 1.23 ordinary Redo restored the two Legacy shadow modes and the other authored tracks',
    'environment curve 1.23 ordinary Save and Open kept registered values, hidden authoring and stale-source isolation',
    'environment curve 1.23 original and authored sources released on normal stop',
]


class CurveWriteEditor(SignedSceneEditor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSNegativeEnvironmentCurveWriteProbe', None):
            if self.owns(current):
                return current

    def verify(self, probe, stage):
        status = self.send(probe, 0x806d, stage)
        if status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'negative environment curve edit stage {stage}: status {status}')
        return True

    def expect_history(self, main, control, enabled):
        button = self.api.GetDlgItem(main, control)
        if not button or bool(self.api.IsWindowEnabled(button)) != enabled:
            raise RuntimeError(f'ordinary history control {control}: expected enabled={enabled}')

    def expect_frame(self, main, expected):
        control = self.api.GetDlgItem(main, 417)
        text = c.create_unicode_buffer(32)
        if not control or not self.send(control, 0x0d, len(text), c.addressof(text)) or text.value != str(expected):
            raise RuntimeError(f'ordinary timeline frame was {text.value!r}, expected {expected}')


def check_saved(original, saved):
    records = pmm_records(saved)
    binding, payloads = author_binding(records)
    row_count, indices, checksum, actual_crc = binding
    if checksum != actual_crc or checksum == zlib.crc32(original[BASE]):
        raise RuntimeError('runtime writer did not save a new matching negative registration checksum')
    if row_count != struct.unpack_from('<I', original[BASE], 4)[0] or records[POSITIVE] != original[POSITIVE]:
        raise RuntimeError('runtime writer changed registration count or independent positive authoring')
    if records.get(CURSOR) != original[CURSOR]:
        raise RuntimeError('runtime writer changed the signed playhead or timeline scroll')
    author_rows = []
    for (track, frame), payload in sorted(payloads.items()):
        magic, version, family, mode = struct.unpack_from('<4sIII', payload)
        if magic != b'NENV' or version != 1 or family != track - 2 or mode != (1 if frame == -12 else 2):
            raise RuntimeError(f'runtime writer saved the wrong author mode or family at {track}/{frame}')
        author_rows.append({'track': track, 'frame': frame, 'mode': mode})
    return {'rowCount': row_count, 'indices': indices, 'baseCrc32': checksum, 'authors': author_rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', required=True, type=Path, help='Compiled negative_environment_curve_write_host_probe.dll')
    parser.add_argument('--fixture', required=True, type=Path, help='Generated environment-signed-base.pmm with triangle.x beside it')
    parser.add_argument('--out', required=True, type=Path, help='Directory for isolated ordinary startup runs and evidence')
    parser.add_argument('--default-graphics', action='store_true', help='Use the default renderer instead of --dx9')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    fixture = args.fixture.resolve()
    triangle = fixture.with_name('triangle.x')
    for path in (host, support / 'MMDFacade.dll', support / 'MMHack.dll', args.probe, fixture, triangle):
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')
    original = pmm_records(fixture)
    if SIGNED in original or POSITIVE not in original or BASE not in original:
        parser.error('fixture requires negative registrations and positive authored lanes without pre-existing signed authoring')
    frame, scroll = struct.unpack('<ii', original[CURSOR])
    if frame >= 0:
        parser.error('fixture must open at a negative playhead')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='negative-environment-curve-write-', dir=args.out.resolve()))
    print(case, flush=True)
    report = {'passed': False, 'hostSha256': digest(host), 'probeSha256': digest(args.probe),
              'fixtureSha256': digest(fixture), 'stages': []}
    exe = Path(shutil.copy2(host, case / host.name))
    for name in ('MMDFacade.dll', 'MMHack.dll'):
        shutil.copy2(support / name, case / name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/NegativeEnvironmentCurveWriteProbe'
    package.mkdir(parents=True)
    shutil.copy2(args.probe, package / 'negative_environment_curve_write_host_probe.dll')
    project = Path(shutil.copy2(fixture, case / fixture.name))
    shutil.copy2(triangle, case / triangle.name)

    trace = case / 'host.log'
    argv = [str(exe)]
    if not args.default_graphics:
        argv.append('--dx9')
    argv.append(str(project))
    report['argv'] = argv
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = CurveWriteEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(probe, stage, description):
        editor.wait(lambda: editor.verify(probe, stage), description)
        editor.expect_frame(main, frame)
        report['stages'].append(description)

    try:
        main = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and project.name in title), None),
                           'ordinary signed environment project startup')
        editor.api.SetWindowPos(main, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless 1.23 curve writer')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        verify(probe, 1, 'retain original legacy negative and free positive tracks with 1.22 prefix canary')
        editor.expect_history(main, 400, False)
        verify(probe, 2, 'late malformed lane and worker edit leave no scene mutation or history')
        editor.expect_history(main, 400, False)

        for stage, track in enumerate(('light', 'self-shadow', 'gravity'), 3):
            verify(probe, stage, f'{track} native and authored modes, hidden curves, raw endpoint and scoped stale source')
        verify(probe, 6, 'two shadow authors return to legacy interpolation without changing raw endpoints')

        for state in reversed(range(4)):
            editor.undo_redo(main, 400)
            verify(probe, 10 + state, f'ordinary Undo restored signed author state {state}')
        editor.expect_history(main, 400, False)
        for state in range(1, 5):
            editor.undo_redo(main, 401)
            verify(probe, 10 + state, f'ordinary Redo restored signed author state {state}')
        editor.expect_history(main, 401, False)
        editor.undo_redo(main, 400)
        verify(probe, 13, 'ordinary Undo restored all three authors before Save As')

        saved = case / 'environment-signed-authored-by-plugin.pmm'
        editor.save_as(main, saved)
        report['savedSha256'] = digest(saved)
        report['savedAuthorBinding'] = check_saved(original, saved)
        report['unchangedSignedCursor'] = {'frame': frame, 'scroll': scroll}
        editor.open(main, saved)
        verify(probe, 15, 'ordinary Open kept the new modes, raw endpoints and exact curve results; old generation refused writes')

        editor.post(main, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        if report['exitCode'] or not all(marker in log() for marker in MARKERS):
            raise RuntimeError('missing successful normal shutdown or signed curve edit checks')
        if digest(fixture) != report['fixtureSha256'] or digest(project) != report['fixtureSha256']:
            raise RuntimeError('input fixture was modified')
        if digest(saved) != report['savedSha256']:
            raise RuntimeError('reopen modified the saved PMM')
        report['checks'] = MARKERS
        report['passed'] = True
    except Exception as error:
        report['error'] = repr(error)
        report['windows'] = editor.windows()
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=10)
        (case / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
        print(json.dumps(report, ensure_ascii=False), flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
