"""Verify environment tails via the public 1.25 ABI and ordinary PMM commands."""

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
from run_negative_environment_author_probe import BASE, POSITIVE, SIGNED, TRAILER, pmm_records
from run_positive_environment_curve_write_probe import CURSOR, PositiveCurveWriteEditor


TAIL = b'org.mikudancestudio.timeline.negative_environment_tail.v1'
MARKERS = [
    'environment tail 1.25 rejected atomic late lanes and worker write while allowing frozen worker description',
    'environment tail 1.25 authored light shadow and gravity with exact hidden and zero boundaries',
    "environment tail 1.25 later negative key suspended its track's tail without changing other authors",
    'environment tail 1.25 switched shadow to Native and gravity to Legacy without changing registrations',
    'environment tail 1.25 ordinary Undo restored original trajectories and five history states',
    'environment tail 1.25 ordinary Redo restored mixed tails and earlier curves',
    'environment tail 1.25 ordinary PMM reopen restored all authored tails and rejected the prior source generation',
    'environment tail 1.25 ordinary PMM reopen restored mixed authored, native and legacy tail modes',
    'environment tail 1.25 rejected corrupt optional binding while retaining all original keys and earlier curves',
    'environment tail 1.25 frozen sources released on normal stop',
]
EMPTY = 'environment tail 1.25 empty signed light had no anchor and rejected Native and Authored requests'


class TailEditor(PositiveCurveWriteEditor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSEnvironmentTailCurveWriteProbe', None):
            if self.owns(current):
                return current

    def verify(self, probe, stage):
        status = self.send(probe, 0x806f, stage)
        if status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'environment tail stage {stage}: status {status}')
        return True

    def seek(self, main, frame):
        field = self.api.GetDlgItem(main, 417)
        value = c.create_unicode_buffer(str(frame))
        if not field or not self.send(field, 0x0c, 0, c.addressof(value)):
            raise RuntimeError(f'ordinary timeline rejected frame {frame}')
        self.send(field, 0x100, 13)  # WM_KEYDOWN / VK_RETURN

    def has_shadow_mode(self, main, mode):
        buttons = tuple(self.api.GetDlgItem(main, control) for control in (562, 563, 564))
        if not all(buttons):
            raise RuntimeError('ordinary shadow mode buttons are missing')
        return tuple(self.send(button, 0xf0) for button in buttons) == tuple(int(i == mode) for i in range(3))


def tail_binding(records, expected_modes):
    base = records[BASE]
    payload = records[TAIL]
    version, count, checksum = struct.unpack_from('<III', payload)
    if version != 1 or count != len(expected_modes) or checksum != zlib.crc32(base):
        raise RuntimeError('saved tail envelope has wrong version, count or registration checksum')
    offset = 12
    bound = []
    for _ in range(count):
        index, size = struct.unpack_from('<II', payload, offset)
        offset += 8
        end = offset + size
        row = 8 + index * 164
        if size < 16 or end > len(payload) or row + 164 > len(base) or (bound and index <= bound[-1]['index']):
            raise RuntimeError('saved tail row boundary or order is invalid')
        slot, kind, track, frame = struct.unpack_from('<IIIi', base, row)
        magic, version, family, mode = struct.unpack_from('<4sIII', payload, offset)
        if (slot, kind, frame, magic, version) != (255, 2, -4, b'NENV', 1):
            raise RuntimeError('saved tail is not bound to its signed registration')
        if track not in expected_modes or family != track - 2 or mode != expected_modes[track]:
            raise RuntimeError('saved tail mode or family is wrong')
        bound.append({'index': index, 'track': track, 'frame': frame, 'mode': mode})
        offset = end
    if offset != len(payload) or set(expected_modes) != {row['track'] for row in bound}:
        raise RuntimeError('saved tail missing a track or has trailing data')
    return {'baseCrc32': checksum, 'anchors': bound}


def check_earlier(records, original):
    if any(records[key] != original[key] for key in (BASE, SIGNED, POSITIVE)):
        raise RuntimeError('tail processing altered the earlier signed curves, positive curves or key rows')
    if struct.unpack_from('<i', records[CURSOR])[0] != struct.unpack_from('<i', original[CURSOR])[0]:
        raise RuntimeError('tail processing altered the saved playhead')


def make_bad_binding(source, destination):
    data = bytearray(source.read_bytes())
    footer = len(data) - TRAILER.size
    _, start, _, _, _ = TRAILER.unpack_from(data, footer)
    offset = start
    while offset < footer:
        key_size, value_size = struct.unpack_from('<II', data, offset)
        key_start = offset + 8
        value_start = key_start + key_size
        if data[key_start:value_start] == TAIL:
            data[value_start + 8] ^= 1  # Stale inner checksum; preserve the rest of the extension.
            struct.pack_into('<I', data, footer + 24, zlib.crc32(data[start:footer]))
            destination.write_bytes(data)
            return
        offset = value_start + value_size
    raise RuntimeError('could not locate the tail record to corrupt its binding')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', required=True, type=Path, help='Compiled environment_tail_curve_write_host_probe.dll')
    parser.add_argument('--fixture', required=True, type=Path, help='Generated environment-signed-authored.pmm and adjacent triangle.x')
    parser.add_argument('--empty-fixture', type=Path, help='Generated environment-signed-stale.pmm for the no-negative-anchor test')
    parser.add_argument('--out', required=True, type=Path, help='Directory for ordinary production-host runs and evidence')
    parser.add_argument('--default-graphics', action='store_true', help='Use default renderer instead of --dx9')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    fixture = args.fixture.resolve()
    triangle = fixture.with_name('triangle.x')
    empty = args.empty_fixture.resolve() if args.empty_fixture else None
    required = [host, support / 'MMDFacade.dll', support / 'MMHack.dll', args.probe, fixture, triangle]
    if empty:
        required.append(empty)
    for path in required:
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')
    original = pmm_records(fixture)
    if TAIL in original or any(key not in original for key in (BASE, SIGNED, POSITIVE, CURSOR)):
        parser.error('fixture requires positive and negative authoring before the tail is written')
    playhead, scroll = struct.unpack('<ii', original[CURSOR])
    if playhead != -5:
        parser.error('fixture must open at frame -5')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='environment-tail-curve-write-', dir=args.out.resolve()))
    print(case, flush=True)
    report = {'passed': False, 'hostSha256': digest(host), 'probeSha256': digest(args.probe),
              'fixtureSha256': digest(fixture), 'stages': []}
    exe = Path(shutil.copy2(host, case / host.name))
    for name in ('MMDFacade.dll', 'MMHack.dll'):
        shutil.copy2(support / name, case / name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/EnvironmentTailCurveWriteProbe'
    package.mkdir(parents=True)
    shutil.copy2(args.probe, package / 'environment_tail_curve_write_host_probe.dll')
    project = Path(shutil.copy2(fixture, case / fixture.name))
    empty_project = None
    if empty:
        empty_project = Path(shutil.copy2(empty, case / 'environment-no-tail-anchor-seed.pmm'))
        report['emptyFixtureSha256'] = digest(empty)
    shutil.copy2(triangle, case / triangle.name)

    trace = case / 'host.log'
    argv = [str(exe)]
    if not args.default_graphics:
        argv.append('--dx9')
    argv.append(str(project))
    report['argv'] = argv
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = TailEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(probe, stage, description):
        editor.wait(lambda: editor.verify(probe, stage), description)
        editor.expect_playhead(main)
        report['stages'].append(description)

    try:
        main = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and project.name in title), None),
                           'ordinary environment tail startup')
        editor.api.SetWindowPos(main, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless 1.25 environment tail writer')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        verify(probe, 1, 'retained original signed and positive author samples with guarded 1.24 negotiation')
        editor.expect_history(main, 400, False)
        verify(probe, 2, 'malformed late lane and worker write were atomic, frozen worker description succeeded')
        editor.expect_history(main, 400, False)

        for stage, track in enumerate(('light', 'self-shadow', 'gravity'), 3):
            verify(probe, stage, f'{track} authored tail samples just before and at hidden cuts, with untouched zero')
        editor.seek(main, -2)
        editor.wait(lambda: editor.has_shadow_mode(main, 1), 'ordinary negative seek displayed authored shadow mode 1')
        report['stages'].append('ordinary seek to -2 updated the live self-shadow buttons to authored mode 1')
        editor.seek(main, -5)
        editor.expect_playhead(main)
        verify(probe, 8, 'later negative registration put only its older light tail to sleep')
        editor.undo_redo(main, 400)
        verify(probe, 13, 'ordinary Undo removed later registration and restored original authored light tail')
        verify(probe, 6, 'signed Native self-shadow tail held the prior registered distance')
        editor.seek(main, -2)
        editor.wait(lambda: editor.has_shadow_mode(main, 2), 'ordinary negative seek displayed native shadow mode 2')
        report['stages'].append('ordinary seek to -2 updated the live self-shadow buttons to native mode 2')
        editor.seek(main, -5)
        editor.expect_playhead(main)
        verify(probe, 7, 'Legacy gravity cleared the author and restored registered linear semantics')

        for state in reversed(range(5)):
            editor.undo_redo(main, 400)
            verify(probe, 10 + state, f'ordinary Undo restored tail state {state}')
        editor.expect_history(main, 400, False)
        for state in range(1, 6):
            editor.undo_redo(main, 401)
            verify(probe, 10 + state, f'ordinary Redo restored tail state {state}')
        editor.expect_history(main, 401, False)

        mixed = case / 'environment-tail-mixed.pmm'
        editor.save_as(main, mixed)
        verify(probe, 20, 'ordinary Save As published the mixed tail modes')
        records = pmm_records(mixed)
        check_earlier(records, original)
        report['mixedTailBinding'] = tail_binding(records, {3: 2, 4: 1})
        report['mixedSavedSha256'] = digest(mixed)

        for state in (4, 3):
            editor.undo_redo(main, 400)
            verify(probe, 10 + state, f'ordinary Undo restored authored state {state} before save')
        authored = case / 'environment-tail-authored.pmm'
        editor.save_as(main, authored)
        verify(probe, 21, 'ordinary Save As published all authored tails')
        records = pmm_records(authored)
        check_earlier(records, original)
        report['authoredTailBinding'] = tail_binding(records, {3: 2, 4: 2, 5: 2})
        report['authoredSavedSha256'] = digest(authored)

        editor.open(main, authored)
        verify(probe, 16, 'ordinary Open restored all authored tails and rejected old source writes')
        editor.open(main, mixed)
        verify(probe, 17, 'ordinary Open restored mixed tail modes and frozen sources survived')

        stale = case / 'environment-tail-invalid-binding.pmm'
        make_bad_binding(authored, stale)
        editor.open(main, stale)
        verify(probe, 18, 'optional tail CRC failure fell back without losing any other data')
        recovered = case / 'environment-tail-recovered.pmm'
        editor.save_as(main, recovered)
        verify(probe, 22, 'ordinary resave omitted the stale optional tail record')
        recovered_records = pmm_records(recovered)
        check_earlier(recovered_records, original)
        if TAIL in recovered_records:
            raise RuntimeError('ordinary resave retained the invalid tail record')
        report['recoveredSavedSha256'] = digest(recovered)

        markers = MARKERS.copy()
        if empty_project:
            editor.open(main, empty_project)
            verify(probe, 30, 'track with no negative keys described no anchor and refused Native and Authored writes')
            empty_saved = case / 'environment-tail-empty.pmm'
            editor.save_as(main, empty_saved)
            verify(probe, 23, 'ordinary Save As stored the fixture without any new tail record')
            empty_records = pmm_records(empty_saved)
            if TAIL in empty_records or struct.unpack_from('<i', empty_records[CURSOR])[0] != playhead or any(
                    digest(path) != report['emptyFixtureSha256'] for path in (empty, empty_project)):
                raise RuntimeError('empty-track test unexpectedly wrote a tail or changed the fixture')
            markers.append(EMPTY)

        report['negativePlayhead'] = {'frame': playhead, 'initialScroll': scroll,
                                      'authoredSavedScroll': struct.unpack_from('<i', records[CURSOR], 4)[0]}
        editor.post(main, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        if report['exitCode'] or not all(marker in log() for marker in markers):
            raise RuntimeError('missing successful shutdown or required tail checks')
        if digest(fixture) != report['fixtureSha256'] or digest(project) != report['fixtureSha256']:
            raise RuntimeError('input PMM fixture was modified')
        if digest(authored) != report['authoredSavedSha256'] or digest(mixed) != report['mixedSavedSha256']:
            raise RuntimeError('ordinary Open modified a saved PMM')
        report['checks'] = markers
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
