"""Verify the public 1.24 positive environment writer in ordinary MMS startup and PMM dialogs."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from run_camera_motion_write_probe import digest, isolated_env
from run_negative_environment_author_probe import BASE, POSITIVE, SIGNED, pmm_records
from run_negative_environment_curve_write_probe import CurveWriteEditor


CURSOR = b'org.mikudancestudio.timeline.signed_cursor.v1'
MARKERS = [
    'positive environment 1.24 rejected invalid late lanes and worker calls without publishing history',
    'positive environment 1.24 authored all three tracks, mirrored sparse lanes and updated signed tails through zero',
    'positive environment 1.24 removed all three overrides while retaining mirrored registrations and signed authoring',
    'positive environment 1.24 ordinary Undo restored original signed and positive curves through six edits',
    'positive environment 1.24 ordinary Redo restored all six writes and the final mirrored state',
    'positive environment 1.24 ordinary save and reopen kept all curves and invalidated prior-generation writes',
    'positive environment 1.24 ordinary reopen kept the native mirrors after all positive authors were removed',
    'positive environment 1.24 frozen sources released on normal stop',
]
EMPTY_LIGHT = 'positive environment 1.24 empty negative light held zero through authoring, removal and PMM reopen'


class PositiveCurveWriteEditor(CurveWriteEditor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSPositiveEnvironmentCurveWriteProbe', None):
            if self.owns(current):
                return current

    def verify(self, probe, stage):
        status = self.send(probe, 0x806e, stage)
        if status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'positive environment curve edit stage {stage}: status {status}')
        return True

    def expect_playhead(self, main):
        field = self.api.GetDlgItem(main, 0x1a1)
        value = c.create_unicode_buffer(32)
        if not field or not self.send(field, 0x0d, len(value), c.addressof(value)) or value.value.strip() != '-5':
            raise RuntimeError(f'ordinary timeline field expected frame -5, got {value.value!r}')


def save_and_check(editor, main, project, original, authored):
    editor.save_as(main, project)
    saved = pmm_records(project)
    if any(saved[key] != original[key] for key in (BASE, SIGNED, CURSOR)):
        raise RuntimeError('positive scene edit modified signed registrations, author payload, or playhead')
    if authored and (POSITIVE not in saved or saved[POSITIVE] == original[POSITIVE]):
        raise RuntimeError('ordinary save did not persist the updated positive author payload')
    if not authored and POSITIVE in saved:
        raise RuntimeError('ordinary save retained removed positive author payload')
    return digest(project)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', required=True, type=Path, help='Compiled positive_environment_curve_write_host_probe.dll')
    parser.add_argument('--fixture', required=True, type=Path, help='Generated environment-signed-authored.pmm with triangle.x beside it')
    parser.add_argument('--fallback-fixture', type=Path, help='Generated environment-signed-stale.pmm for the empty signed light case')
    parser.add_argument('--out', required=True, type=Path, help='Directory for isolated production-host runs and evidence')
    parser.add_argument('--default-graphics', action='store_true', help='Use default renderer instead of --dx9')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    fixture = args.fixture.resolve()
    triangle = fixture.with_name('triangle.x')
    for path in (host, support / 'MMDFacade.dll', support / 'MMHack.dll', args.probe, fixture, triangle):
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')
    original = pmm_records(fixture)
    if any(key not in original for key in (BASE, SIGNED, POSITIVE, CURSOR)):
        parser.error('fixture requires both positive and negative environment authored tracks')
    playhead, scroll = struct.unpack('<ii', original[CURSOR])
    if playhead != -5:
        parser.error('fixture must open at frame -5')
    fallback = args.fallback_fixture.resolve() if args.fallback_fixture else None
    if fallback and not fallback.is_file():
        parser.error(f'fallback fixture does not exist: {fallback}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='positive-environment-curve-write-', dir=args.out.resolve()))
    print(case, flush=True)
    report = {'passed': False, 'hostSha256': digest(host), 'probeSha256': digest(args.probe),
              'fixtureSha256': digest(fixture), 'stages': []}
    exe = Path(shutil.copy2(host, case / host.name))
    for name in ('MMDFacade.dll', 'MMHack.dll'):
        shutil.copy2(support / name, case / name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/PositiveEnvironmentCurveWriteProbe'
    package.mkdir(parents=True)
    shutil.copy2(args.probe, package / 'positive_environment_curve_write_host_probe.dll')
    project = Path(shutil.copy2(fixture, case / fixture.name))
    fallback_project = None
    if fallback:
        fallback_project = Path(shutil.copy2(fallback, case / 'environment-stale-author-fallback.pmm'))
        report['fallbackFixtureSha256'] = digest(fallback)
    shutil.copy2(triangle, case / triangle.name)

    trace = case / 'host.log'
    argv = [str(exe)]
    if not args.default_graphics:
        argv.append('--dx9')
    argv.append(str(project))
    report['argv'] = argv
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = PositiveCurveWriteEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(probe, stage, description):
        editor.wait(lambda: editor.verify(probe, stage), description)
        editor.expect_playhead(main)
        report['stages'].append(description)

    try:
        main = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and project.name in title), None),
                           'ordinary signed environment startup')
        editor.api.SetWindowPos(main, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless 1.24 curve writer')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        verify(probe, 1, 'retain original signed and positive author samples with 1.23 prefix canary')
        editor.expect_history(main, 400, False)
        verify(probe, 2, 'atomic invalid late point and worker rejection without history')
        editor.expect_history(main, 400, False)

        tracks = ('light', 'self-shadow', 'gravity')
        for stage, track in enumerate(tracks, 3):
            verify(probe, stage, f'{track} sparse lane union, exact sampled authoring and frame zero write')
        for stage, track in enumerate(tracks, 6):
            verify(probe, stage, f'{track} removed authors with identical native registrations and frozen data')

        for state in reversed(range(6)):
            editor.undo_redo(main, 400)
            verify(probe, 10 + state, f'ordinary Undo restored positive author state {state}')
        editor.expect_history(main, 400, False)
        for state in range(1, 7):
            editor.undo_redo(main, 401)
            verify(probe, 10 + state, f'ordinary Redo restored positive author state {state}')
        editor.expect_history(main, 401, False)

        removed = case / 'environment-positive-mirrors.pmm'
        report['removedSavedSha256'] = save_and_check(editor, main, removed, original, False)
        verify(probe, 20, 'ordinary Save As published the native mirrors and discarded positive author metadata')
        for state in (5, 4, 3):
            editor.undo_redo(main, 400)
            verify(probe, 10 + state, f'ordinary Undo restored positive overrides for save, state {state}')
        authored = case / 'environment-positive-authored.pmm'
        report['authoredSavedSha256'] = save_and_check(editor, main, authored, original, True)
        verify(probe, 21, 'ordinary Save As published new positive curves with signed records byte-identical')

        editor.open(main, authored)
        verify(probe, 17, 'ordinary Open preserved new authors, shared mirror, exact signed cuts and stale source policy')
        editor.open(main, removed)
        verify(probe, 18, 'ordinary Open preserved only the positive native mirrors while signed author payload stayed intact')
        optional_checks = []
        if fallback_project:
            editor.open(main, fallback_project)
            verify(probe, 30, 'without signed light registrations, negative samples held the original authored zero')
            verify(probe, 31, 'editing the positive light moved the effective zero on all negative frames without keys')
            verify(probe, 32, 'removing the positive author kept the mirrored zero throughout the empty signed track')
            fallback_saved = case / 'environment-positive-empty-signed-light.pmm'
            editor.save_as(main, fallback_saved)
            report['fallbackSavedSha256'] = digest(fallback_saved)
            saved = pmm_records(fallback_saved)
            count = struct.unpack_from('<I', saved[BASE], 4)[0]
            has_signed_light = any(struct.unpack_from('<I', saved[BASE], 16 + row * 164)[0] == 3 for row in range(count))
            if has_signed_light or SIGNED in saved or POSITIVE not in saved or saved[CURSOR] != original[CURSOR]:
                raise RuntimeError('saved fallback unexpectedly added signed light or removed other positive authors')
            editor.open(main, fallback_saved)
            verify(probe, 33, 'ordinary reopen held the mirrored zero and did not recreate signed light registrations')
            if digest(fallback_saved) != report['fallbackSavedSha256'] or any(
                    digest(path) != report['fallbackFixtureSha256'] for path in (fallback, fallback_project)):
                raise RuntimeError('fallback verification modified a saved PMM or input fixture')
            optional_checks.append(EMPTY_LIGHT)
        report['negativePlayhead'] = {'frame': playhead, 'scroll': scroll}
        report['signedRecordsUnchanged'] = True
        editor.post(main, 0x10)
        report['exitCode'] = proc.wait(timeout=20)

        markers = MARKERS + optional_checks
        if report['exitCode'] or not all(marker in log() for marker in markers):
            raise RuntimeError('missing normal shutdown or positive environment author checks')
        if digest(fixture) != report['fixtureSha256'] or digest(project) != report['fixtureSha256']:
            raise RuntimeError('input fixture was modified')
        if digest(removed) != report['removedSavedSha256'] or digest(authored) != report['authoredSavedSha256']:
            raise RuntimeError('ordinary open modified a saved PMM')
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
