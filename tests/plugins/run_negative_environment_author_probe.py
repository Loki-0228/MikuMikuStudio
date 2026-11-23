"""Verify signed environment authoring through ordinary PMM startup, edits and save/reopen."""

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
from run_signed_scene_probe import SignedSceneEditor


BASE = b'org.mikudancestudio.timeline.negative_keys.v1'
SIGNED = b'org.mikudancestudio.timeline.negative_environment_authored.v1'
POSITIVE = b'org.mikumikustudio.animation_curves.v1'
TRAILER = struct.Struct('<8sQQII')
MARKERS = [
    'negative environment PMM decoded native intervals and hidden author steps for light shadow and gravity',
    'negative environment PMM ordinary save and reopen restored authored and native intervals',
    'negative environment PMM ignored stale signed metadata and kept raw rows and positive authors',
    'negative environment PMM ordinary resave omitted stale metadata and preserved frozen samples',
    'negative environment author frozen source released on normal stop',
]
EDIT = 'negative environment PMM changed signed registrations outside the three authored intervals'


class NegativeEnvironmentEditor(SignedSceneEditor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSNegativeEnvironmentAuthorProbe', None):
            if self.owns(current):
                return current

    def verify(self, probe, stage):
        status = self.send(probe, 0x806c, stage)
        if status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'negative environment author probe stage {stage}: status {status}')
        return True


def generate(generator, case):
    folder = case / 'fixture-generator'
    folder.mkdir()
    exe = Path(shutil.copy2(generator, folder / generator.name))
    output = folder / 'generated'
    log = folder / 'result.log'
    env = dict(isolated_env(folder), MMS_TEST_SIGNED_ENVIRONMENT_AUTHOR_FIXTURE='1',
               MIKUMIKUSTUDIO_TRACE_FILE=str(folder / 'host.log'))
    with log.open('wb') as stream:
        result = subprocess.run([str(exe), '--ordinary-global-delete-fixture', str(output)], cwd=folder, env=env,
                                stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT,
                                creationflags=subprocess.CREATE_NO_WINDOW, timeout=60)
    if result.returncode:
        raise RuntimeError(f'fixture generator returned {result.returncode}, see {log}')
    return output


def pmm_records(path):
    data = path.read_bytes()
    footer = len(data) - TRAILER.size
    magic, start, size, checksum, reserved = TRAILER.unpack_from(data, footer)
    if magic != b'MMSXPMM2' or reserved or start + size != footer or zlib.crc32(data[start:footer]) != checksum:
        raise RuntimeError(f'bad PMM extension footer: {path}')
    records = {}
    offset = start
    while offset < footer:
        key_bytes, value_bytes = struct.unpack_from('<II', data, offset)
        offset += 8
        key = data[offset:offset + key_bytes]
        offset += key_bytes
        end = offset + value_bytes
        if not key or key in records or end > footer:
            raise RuntimeError(f'bad PMM extension record: {path}')
        records[key] = data[offset:end]
        offset = end
    return records


def author_binding(records):
    base = records[BASE]
    author = records[SIGNED]
    base_version, base_count = struct.unpack_from('<II', base)
    version, count, checksum = struct.unpack_from('<III', author)
    if base_version != 1 or len(base) != 8 + 164 * base_count or version != 1 or count != 6:
        raise RuntimeError('unexpected environment registration or author envelope')
    locations = []
    payloads = {}
    offset = 12
    for _ in range(count):
        index, length = struct.unpack_from('<II', author, offset)
        offset += 8
        end = offset + length
        if not length or end > len(author) or index >= base_count or (locations and index <= locations[-1]):
            raise RuntimeError('invalid negative environment author position')
        slot, kind, track, frame = struct.unpack_from('<IIIi', base, 8 + index * 164)
        if slot != 255 or kind != 2 or track not in (3, 4, 5) or frame not in (-12, -4) or (track, frame) in payloads:
            raise RuntimeError('persisted negative environment author points to the wrong signed key')
        locations.append(index)
        payloads[track, frame] = author[offset:end]
        offset = end
    if offset != len(author) or POSITIVE not in records:
        raise RuntimeError('bad negative author envelope boundary or lost positive author record')
    return (base_count, locations, checksum, zlib.crc32(base)), payloads


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing MikuMikuStudio.exe and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', required=True, type=Path, help='Compiled negative_environment_author_host_probe.dll')
    fixtures = parser.add_mutually_exclusive_group(required=True)
    fixtures.add_argument('--fixture-generator', type=Path, help='Built pmm_project_settings_tests.exe')
    fixtures.add_argument('--fixture-dir', type=Path, help='Directory containing both signed environment PMMs and triangle.x')
    parser.add_argument('--out', required=True, type=Path, help='Directory for isolated production-host runs and evidence')
    parser.add_argument('--default-graphics', action='store_true', help='Use the default renderer instead of --dx9')
    parser.add_argument('--read-only', action='store_true', help='Skip the 1.22 disjoint registration edit')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    required = [host, support / 'MMDFacade.dll', support / 'MMHack.dll', args.probe]
    if args.fixture_generator:
        required.append(args.fixture_generator)
    for path in required:
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='negative-environment-author-', dir=args.out.resolve()))
    print(case, flush=True)
    fixtures = (args.fixture_dir or generate(args.fixture_generator.resolve(), case)).resolve()
    inputs = tuple(fixtures / name for name in ('environment-signed-authored.pmm', 'environment-signed-stale.pmm'))
    fixture_hashes = ('authoredFixtureSha256', 'staleFixtureSha256')
    report = {'passed': False, 'hostSha256': digest(host), 'probeSha256': digest(args.probe), 'stages': []}
    exe = Path(shutil.copy2(host, case / host.name))
    for name in ('MMDFacade.dll', 'MMHack.dll'):
        shutil.copy2(support / name, case / name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/NegativeEnvironmentAuthorProbe'
    package.mkdir(parents=True)
    shutil.copy2(args.probe, package / 'negative_environment_author_host_probe.dll')
    projects = tuple(Path(shutil.copy2(path, case / path.name)) for path in inputs)
    report.update({field: digest(path) for field, path in zip(fixture_hashes, inputs)})
    shutil.copy2(fixtures / 'triangle.x', case / 'triangle.x')

    trace = case / 'host.log'
    argv = [str(exe)]
    if not args.default_graphics:
        argv.append('--dx9')
    argv.append(str(projects[0]))
    report['argv'] = argv
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = NegativeEnvironmentEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(probe, stage, description):
        editor.wait(lambda: editor.verify(probe, stage), description)
        report['stages'].append(description)

    try:
        main_window = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and projects[0].name in title), None),
                                  'ordinary authored environment project startup')
        editor.api.SetWindowPos(main_window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless negative environment author probe')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        original, input_payloads = author_binding(pmm_records(projects[0]))
        stale, stale_payloads = author_binding(pmm_records(projects[1]))
        if original[2] != original[3] or stale[2] == stale[3] or original[3] != stale[3] or input_payloads != stale_payloads:
            raise RuntimeError('input fixtures must differ only in signed author binding checksum')
        verify(probe, 1, 'negative authored key flags, native intervals and exact hidden steps')
        if not args.read_only:
            verify(probe, 2, 'disjoint 1.22 write replaced one light registration with two earlier records')

        resaved = case / 'environment-signed-resaved.pmm'
        editor.save_as(main_window, resaved)
        report['savedSha256'] = digest(resaved)
        outgoing, output_payloads = author_binding(pmm_records(resaved))
        if outgoing[2] != outgoing[3] or output_payloads != input_payloads:
            raise RuntimeError('ordinary save lost authored payload bytes or used an obsolete base checksum')
        if not args.read_only and (outgoing[0] != original[0] + 1 or outgoing[1] == original[1] or outgoing[2] == original[2]):
            raise RuntimeError('ordinary save failed to rebind author records to the changed registration pool')
        report['authorBindingBefore'] = {'rowCount': original[0], 'indices': original[1], 'baseCrc32': original[2]}
        report['authorBindingAfter'] = {'rowCount': outgoing[0], 'indices': outgoing[1], 'baseCrc32': outgoing[2]}
        editor.open(main_window, resaved)
        verify(probe, 3, 'ordinary reopen replayed the same authored/native intervals and retained old source')

        editor.open(main_window, projects[1])
        verify(probe, 4, 'stale sidecar left selected registered rows, legacy intervals and positive authors')
        fallback = case / 'environment-signed-fallback-resaved.pmm'
        editor.save_as(main_window, fallback)
        report['fallbackSavedSha256'] = digest(fallback)
        fallback_records = pmm_records(fallback)
        if SIGNED in fallback_records or BASE not in fallback_records or POSITIVE not in fallback_records:
            raise RuntimeError('ordinary resave failed to discard stale optional signed author metadata')
        editor.open(main_window, fallback)
        verify(probe, 5, 'ordinary reopen of fallback PMM preserved raw and positive authored curves')
        editor.post(main_window, 0x10)
        report['exitCode'] = proc.wait(timeout=20)

        markers = MARKERS if args.read_only else MARKERS + [EDIT]
        if report['exitCode'] or not all(marker in log() for marker in markers):
            raise RuntimeError('missing normal shutdown or negative environment author evidence')
        for field, source, copied in zip(fixture_hashes, inputs, projects):
            if digest(source) != report[field] or digest(copied) != report[field]:
                raise RuntimeError(f'input PMM fixture was modified: {source.name}')
        if digest(resaved) != report['savedSha256'] or digest(fallback) != report['fallbackSavedSha256']:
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
