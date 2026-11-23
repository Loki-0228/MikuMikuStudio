"""Exercise negative accessory authoring and PMM recovery through ordinary MMS startup."""

import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

from run_accessory_motion_probe import AccessoryEditor, FIXTURES, generate
from run_camera_motion_write_probe import digest, isolated_env
from run_negative_environment_author_probe import BASE, POSITIVE, TRAILER, pmm_records


SIGNED = b'org.mikudancestudio.timeline.negative_accessory_authored.v1'
SELECTION = b'org.mikudancestudio.timeline.negative_selection.v1'
MARKERS = (
    'accessory author 1.29 negotiated with guarded 1.28 prefix',
    'accessory author 1.29 rejected invalid late edits, BIND identities and worker mutation atomically',
    'accessory author 1.29 verified authored endpoints, hidden Bezier and exact stepped BIND',
    'accessory author 1.29 switched native and legacy modes while preserving the endpoint',
    'accessory author 1.29 ordinary undo restored the original registration and modes',
    'accessory author 1.29 ordinary redo restored the authored interval',
    'accessory author 1.29 ordinary PMM reopen restored authoring and stable BIND identity',
    'accessory author 1.29 stale optional record fell back to raw keys and preserved positive authors',
    'accessory author 1.29 reopened recovery save without changing the retained snapshots',
    'accessory motion 1.26 retained source released on normal shutdown',
)


def author_binding(records):
    base, signed = records[BASE], records[SIGNED]
    base_version, base_count = struct.unpack_from('<II', base)
    version, count, crc = struct.unpack_from('<III', signed)
    if base_version != 1 or len(base) != 8 + 164 * base_count or version != 1 or count != 2 or crc != zlib.crc32(base):
        raise RuntimeError('invalid signed accessory binding header')
    offset = 12
    previous = -1
    modes = {}
    for _ in range(count):
        row, size = struct.unpack_from('<II', signed, offset)
        offset += 8
        if row <= previous or row >= base_count or size < 16 or offset + size > len(signed):
            raise RuntimeError('invalid signed accessory binding row')
        slot, kind, track, frame = struct.unpack_from('<IIIi', base, 8 + 164 * row)
        magic, wire_version, family, mode = struct.unpack_from('<4sIII', signed, offset)
        if (slot, kind, track, magic, wire_version, family) != (255, 2, 1000, b'NENV', 1, 4):
            raise RuntimeError('optional author bound to the wrong family or registration')
        if frame in modes or (mode == 1 and size != 16):
            raise RuntimeError('duplicate frame or unexpected native payload')
        previous = row
        modes[frame] = mode
        offset += size
    if modes != {-8: 1, -4: 2} or offset != len(signed):
        raise RuntimeError('ordinary save did not preserve both signed accessory modes')
    return {'baseCrc32': crc, 'modes': modes}


def corrupt_binding(source, target):
    data = bytearray(source.read_bytes())
    footer = len(data) - TRAILER.size
    magic, start, size, _, reserved = TRAILER.unpack_from(data, footer)
    cursor = start
    while cursor < footer:
        key_len, value_len = struct.unpack_from('<II', data, cursor)
        cursor += 8
        value = cursor + key_len
        if data[cursor:value] == SIGNED:
            data[value + 8] ^= 1
            TRAILER.pack_into(data, footer, magic, start, size, zlib.crc32(data[start:footer]), reserved)
            target.write_bytes(data)
            return
        cursor = value + value_len
    raise RuntimeError('cannot locate optional accessory record to corrupt')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing the host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', type=Path, required=True, help='Compiled accessory author probe DLL')
    fixture = parser.add_mutually_exclusive_group(required=True)
    fixture.add_argument('--fixture-generator', type=Path, help='Built pmm_project_settings_tests.exe')
    fixture.add_argument('--fixture-dir', type=Path, help='Generated PMMs and adjacent .x/PMX assets')
    parser.add_argument('--out', type=Path, required=True, help='Output for isolated startup and evidence')
    parser.add_argument('--native-dx12', action='store_true', help='Require native DX12 presentation')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    dlls = tuple(support / name for name in ('MMDFacade.dll', 'MMHack.dll'))
    required = [host, args.probe, *dlls]
    if args.fixture_generator:
        required.append(args.fixture_generator)
    if args.fixture_dir:
        required.extend(args.fixture_dir / name for name in FIXTURES)
    for path in required:
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='accessory-author-', dir=args.out.resolve()))
    print(case, flush=True)
    fixtures = args.fixture_dir.resolve() if args.fixture_dir else generate(args.fixture_generator.resolve(), case)
    exe = Path(shutil.copy2(host, case / host.name))
    for path in dlls:
        shutil.copy2(path, case / path.name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/AccessoryAuthorProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'accessory_author_host_probe.dll'))
    copied = tuple(Path(shutil.copy2(fixtures / name, case / name)) for name in FIXTURES)
    authored = copied[0]
    original = pmm_records(authored)
    if BASE not in original or POSITIVE not in original or SIGNED in original:
        raise RuntimeError('fixture must contain raw signed keys and positive authors before the negative author edit')

    trace = case / 'host.log'
    argv = [str(exe)] if args.native_dx12 else [str(exe), '--dx9']
    argv.append(str(authored))
    hashes = {path.name: digest(path) for path in copied}
    report = {'passed': False, 'argv': argv, 'hostSha256': digest(exe), 'probeSha256': digest(plugin),
              'fixtureSha256': hashes, 'stages': []}
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = AccessoryEditor(proc)
    editor.probe_class = 'MMSAccessoryAuthorProbe'

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(stage, label):
        editor.wait(lambda: editor.verify(probe, stage), label)
        report['stages'].append(label)

    def history_empty(main, control):
        button = editor.api.GetDlgItem(main, control)
        if not button or editor.api.IsWindowEnabled(button):
            raise RuntimeError(f'expected ordinary history control {control} to be disabled')

    try:
        main = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                           if kind == 'Polygon Movie Maker' and authored.name in title), None),
                           'ordinary accessory PMM startup')
        editor.api.SetWindowPos(main, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless accessory author probe')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        if args.native_dx12:
            editor.wait(lambda: 'DX12 viewport presented first frame' in log(), 'native DX12 presented frame')
            report['nativeDx12Presented'] = True
        verify(1, 'reject invalid rows and worker mutations without a partial edit')
        history_empty(main, 400)
        verify(2, 'write native and authored rows, preview a hidden Bezier and a stepped BIND parent')
        verify(3, 'switch the later key to native interpolation and retain its endpoint')
        verify(4, 'switch the later key to legacy interpolation and retain its endpoint')
        editor.undo_redo(main, 400)
        verify(5, 'ordinary Undo restored native interpolation')
        editor.undo_redo(main, 400)
        verify(6, 'ordinary Undo restored the authored interval')
        editor.undo_redo(main, 400)
        verify(7, 'ordinary Undo restored the original registrations and curve modes')
        history_empty(main, 400)
        editor.undo_redo(main, 401)
        verify(8, 'ordinary Redo restored the authored and native rows')

        saved = case / 'accessory-negative-authored.pmm'
        editor.save_as(main, saved)
        records = pmm_records(saved)
        report['authorBinding'] = author_binding(records)
        report['savedSha256'] = digest(saved)
        if records.get(POSITIVE) != original[POSITIVE] or records[BASE] == original[BASE]:
            raise RuntimeError('save failed to persist the edited endpoint or changed positive authoring')
        editor.open(main, saved)
        verify(9, 'ordinary Open restored the optional authoring and validated the new object lifetime')

        stale = case / 'accessory-negative-stale.pmm'
        corrupt_binding(saved, stale)
        stale_records = pmm_records(stale)
        original_other_records = {k: v for k, v in records.items() if k != SIGNED}
        stale_other_records = {k: v for k, v in stale_records.items() if k != SIGNED}
        if records[SIGNED] == stale_records[SIGNED] or stale_other_records != original_other_records:
            raise RuntimeError('test corruption changed data outside the optional accessory record')
        editor.open(main, stale)
        verify(10, 'ordinary Open of a stale optional record fell back to registered keys')
        recovered = case / 'accessory-negative-recovered.pmm'
        editor.save_as(main, recovered)
        recovery = pmm_records(recovered)
        if SIGNED in recovery or recovery.get(BASE) != records[BASE] or recovery.get(POSITIVE) != records[POSITIVE]:
            raise RuntimeError('recovery save kept invalid authoring or changed the independent data')
        if recovery.get(SELECTION) != records[SELECTION]:
            raise RuntimeError('recovery save changed selection metadata')
        report['recoveredSha256'] = digest(recovered)
        editor.open(main, recovered)
        verify(11, 'ordinary Open restored the recovery save and kept earlier snapshots immutable')
        editor.post(main, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        text = log()
        if report['exitCode'] or any(marker not in text for marker in MARKERS):
            raise RuntimeError('missing accessory author assertions or normal shutdown')
        if args.native_dx12 and 'falling back to DX9' in text:
            raise RuntimeError('native DX12 run fell back to DX9')
        for path in copied:
            if digest(path) != hashes[path.name] or digest(fixtures / path.name) != hashes[path.name]:
                raise RuntimeError(f'input changed: {path.name}')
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
