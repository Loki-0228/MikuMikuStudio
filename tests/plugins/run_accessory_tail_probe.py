"""Exercise accessory zero-frame approach curves through normal project editing and reopening."""

import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

from run_accessory_author_probe import SELECTION, SIGNED, author_binding
from run_accessory_positive_probe import CURSOR, PositiveAccessoryEditor, without_negative_keys
from run_camera_motion_write_probe import digest, isolated_env
from run_negative_environment_author_probe import BASE, POSITIVE, TRAILER, pmm_records


TAIL = b'org.mikudancestudio.timeline.negative_accessory_tail.v1'
MARKERS = (
    'accessory tail 1.31 negotiated with guarded 1.30 prefix',
    'accessory tail 1.31 rejected invalid late rows stale BIND and worker writes atomically',
    'accessory tail 1.31 authored dual BIND and exact open-interval boundaries',
    'accessory tail 1.31 ordinary Undo restored authored and native modes',
    'accessory tail 1.31 ordinary Redo restored the authored interval',
    'accessory tail 1.31 last-key insertion deletion and Undo deactivated and restored the carrier',
    'accessory tail 1.31 ordinary Open restored authored curves and retained BIND identity',
    'accessory tail 1.31 ordinary Open restored native tail mode',
    'accessory tail 1.31 corrupt binding fell back to legacy and stayed cleared on recovery save',
    'accessory tail 1.31 verified an empty negative track and immutable earlier sources',
    'accessory tail 1.31 dormant tail survived PMM reopen and reactivated when the later key was removed',
    'accessory motion 1.26 retained source released on normal shutdown',
)


class AccessoryTailEditor(PositiveAccessoryEditor):
    probe_class = 'MMSAccessoryTailProbe'


def tail_binding(records, expected_mode, dormant=False):
    base = records[BASE]
    tail = records[TAIL]
    version, count, crc, index, size = struct.unpack_from('<IIIII', tail)
    if version != 1 or count != 1 or crc != zlib.crc32(base) or size + 20 != len(tail):
        raise RuntimeError('invalid accessory tail binding envelope')
    base_version, base_count = struct.unpack_from('<II', base)
    if base_version != 1 or len(base) != 8 + 164 * base_count or index >= base_count:
        raise RuntimeError('accessory tail carrier is absent from the signed registration envelope')
    carrier = struct.unpack_from('<IIIi', base, 8 + 164 * index)
    magic, wire_version, family, mode = struct.unpack_from('<4sIII', tail, 20)
    if carrier != (255, 2, 1000, -4) or (magic, wire_version, family, mode) != (b'NENV', 1, 4, expected_mode):
        raise RuntimeError('accessory tail is bound to a different frame, slot, family or mode')
    if (expected_mode == 1 and size != 16) or (expected_mode == 2 and size <= 16):
        raise RuntimeError('accessory tail payload does not agree with its mode')
    registrations = [struct.unpack_from('<IIIi', base, 8 + 164 * row) for row in range(base_count)]
    last = max(frame for slot, kind, track, frame in registrations if (slot, kind, track) == carrier[:3])
    if last != (-1 if dormant else -4):
        raise RuntimeError('saved registered frames did not match the expected active or dormant tail')
    return {'baseCrc32': crc, 'index': index, 'frame': carrier[3], 'mode': mode, 'dormant': dormant}


def make_corrupted_binding(source, target):
    data = bytearray(source.read_bytes())
    footer = len(data) - TRAILER.size
    magic, start, size, _, reserved = TRAILER.unpack_from(data, footer)
    offset = start
    while offset < footer:
        key_size, value_size = struct.unpack_from('<II', data, offset)
        key_start = offset + 8
        value_start = key_start + key_size
        if data[key_start:value_start] == TAIL:
            data[value_start + 8] ^= 1
            TRAILER.pack_into(data, footer, magic, start, size, zlib.crc32(data[start:footer]), reserved)
            target.write_bytes(data)
            return
        offset = value_start + value_size
    raise RuntimeError('could not locate the accessory tail record to corrupt its binding')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing the host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', type=Path, required=True, help='Compiled accessory tail probe DLL')
    parser.add_argument('--fixture', type=Path, required=True,
                        help='1.29 saved accessory-negative-authored.pmm with adjacent PMX and X files')
    parser.add_argument('--out', type=Path, required=True, help='Output for isolated ordinary startup and evidence')
    parser.add_argument('--native-dx12', action='store_true', help='Require native DX12 presentation')
    parser.add_argument('--expected-host-sha256', help='Reject a different host build before launch')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    dlls = tuple(support / name for name in ('MMDFacade.dll', 'MMHack.dll'))
    inputs = (args.fixture, args.fixture.with_name('accessory-parent-rig.pmx'), args.fixture.with_name('triangle.x'))
    for path in (host, args.probe, *dlls, *inputs):
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')
    host_hash = digest(host)
    if args.expected_host_sha256 and args.expected_host_sha256.casefold() != host_hash:
        parser.error(f'host SHA-256 differs from the requested build: {host_hash}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='accessory-tail-', dir=args.out.resolve()))
    print(case, flush=True)
    exe = Path(shutil.copy2(host, case / host.name))
    if digest(exe) != host_hash:
        raise RuntimeError('host changed while copying the test install')
    for path in dlls:
        shutil.copy2(path, case / path.name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/AccessoryTailProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'accessory_tail_host_probe.dll'))
    copied = tuple(Path(shutil.copy2(path, case / path.name)) for path in inputs)
    fixture = copied[0]
    original = pmm_records(fixture)
    if TAIL in original or any(key not in original for key in (BASE, SIGNED, SELECTION, POSITIVE)):
        raise RuntimeError('fixture needs the prior signed and positive accessory curves and no tail coverage')
    unsigned = case / 'accessory-tail-unsigned-input.pmm'
    without_negative_keys(fixture, unsigned, original)
    if pmm_records(unsigned) != {key: value for key, value in original.items() if key not in (BASE, SIGNED, SELECTION)}:
        raise RuntimeError('unsigned fixture preparation changed records outside the negative track')

    trace = case / 'host.log'
    argv = [str(exe)] if args.native_dx12 else [str(exe), '--dx9']
    argv.append(str(fixture))
    fixture_hashes = {path.name: digest(path) for path in copied}
    report = {'passed': False, 'argv': argv, 'hostSha256': host_hash, 'probeSha256': digest(plugin),
              'fixtureSha256': fixture_hashes, 'unsignedFixtureSha256': digest(unsigned),
              'signedAuthorBinding': author_binding(original), 'stages': [], 'saves': {}}
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = AccessoryTailEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(stage, label):
        editor.wait(lambda: editor.verify(probe, stage), label)
        editor.wait(lambda: editor.expect_negative_playhead(main), 'unchanged negative timeline frame')
        report['stages'].append(label)

    def save_checked(name, mode=None, dormant=False):
        path = case / name
        editor.save_as(main, path)
        saved = pmm_records(path)
        unchanged = (POSITIVE,) if dormant else (BASE, SIGNED, SELECTION, POSITIVE)
        for key in unchanged:
            if saved.get(key) != original[key]:
                raise RuntimeError(f'tail edit changed an independent PMM record: {key.decode()}')
        if struct.unpack_from('<i', saved[CURSOR])[0] != -2:
            raise RuntimeError('ordinary Save As changed the signed playhead')
        if mode is None and TAIL in saved:
            raise RuntimeError('ordinary Save As retained the invalid tail')
        evidence = {'sha256': digest(path)}
        if mode is not None:
            evidence['binding'] = tail_binding(saved, mode, dormant=dormant)
        if dormant:
            author_binding(saved)
        report['saves'][name] = evidence
        return path

    try:
        main = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                           if kind == 'Polygon Movie Maker' and fixture.name in title), None),
                           'ordinary startup of the signed accessory project')
        editor.api.SetWindowPos(main, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless accessory tail probe')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        if args.native_dx12:
            editor.wait(lambda: 'DX12 viewport presented first frame' in log(), 'native DX12 presented frame')
            report['nativeDx12Presented'] = True

        editor.seek(main, -2)
        verify(1, 'reject malformed last lane, invalid BIND and worker edits without touching history')
        undo = editor.api.GetDlgItem(main, 400)
        if not undo or editor.api.IsWindowEnabled(undo):
            raise RuntimeError('rejected tail writes left an ordinary Undo entry')
        verify(2, 'write hidden Bezier and dual BIND cuts while preserving registered endpoints')
        verify(3, 'switch only the open interval to native mode')
        verify(4, 'clear tail coverage and restore legacy sampling')
        editor.undo_redo(main, 400)
        verify(5, 'ordinary Undo restored native mode')
        editor.undo_redo(main, 400)
        verify(6, 'ordinary Undo restored authored mode')
        editor.undo_redo(main, 400)
        verify(7, 'ordinary Undo restored original keys and legacy mode')
        editor.undo_redo(main, 401)
        verify(8, 'ordinary Redo restored the authored open interval')
        verify(9, 'adding a later negative registration deactivated the old tail')
        verify(10, 'removing the later registration reactivated the original carrier')
        editor.undo_redo(main, 400)
        verify(11, 'ordinary Undo of removal made the carrier dormant again')
        editor.undo_redo(main, 400)
        verify(12, 'ordinary Undo of insertion restored the authored tail')

        authored = save_checked('accessory-tail-authored.pmm', 2)
        editor.open(main, authored)
        verify(13, 'ordinary Open reconstructed authored tail and resolved both stable BIND parents')
        verify(14, 'replace the reopened tail with native mode')
        native = save_checked('accessory-tail-native.pmm', 1)
        editor.open(main, native)
        verify(15, 'ordinary Open reconstructed the native tail mode')

        corrupt = case / 'accessory-tail-corrupt-binding.pmm'
        make_corrupted_binding(authored, corrupt)
        prior = pmm_records(authored)
        damaged = pmm_records(corrupt)
        if damaged.keys() != prior.keys() or [key for key in prior if prior[key] != damaged[key]] != [TAIL]:
            raise RuntimeError('corrupt test changed an unrelated PMM record')
        report['corruptFixtureSha256'] = digest(corrupt)
        editor.open(main, corrupt)
        verify(16, 'stale optional tail binding fell back to legacy without losing other curves')
        recovered = save_checked('accessory-tail-recovered.pmm')
        editor.open(main, recovered)
        verify(17, 'ordinary Open of the recovery save kept the fallback and earlier curves')
        editor.open(main, unsigned)
        editor.wait(lambda: any(kind == 'Polygon Movie Maker' and unsigned.name in title
                               for _, kind, title in editor.windows()), 'ordinary Open of the fixture without negative keys')
        editor.seek(main, -2)
        verify(18, 'empty negative track held frame zero and rejected native and authored tail writes')

        editor.open(main, authored)
        verify(19, 'reopen the authored tail before the dormant round trip')
        verify(20, 'insert a later negative key without discarding the older tail')
        dormant = save_checked('accessory-tail-dormant.pmm', 2, dormant=True)
        editor.open(main, dormant)
        verify(21, 'ordinary Open kept the old tail dormant while a later key exists')
        verify(22, 'deleting the later key reactivated the PMM-persisted authored tail')
        revived = save_checked('accessory-tail-reactivated.pmm', 2)
        if pmm_records(revived)[TAIL] != pmm_records(authored)[TAIL]:
            raise RuntimeError('dormant round trip changed the authored tail payload')
        editor.open(main, revived)
        verify(23, 'ordinary Open retained the reactivated tail with its original payload')

        editor.post(main, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        text = log()
        if report['exitCode'] or any(marker not in text for marker in MARKERS):
            raise RuntimeError('missing accessory tail assertions or normal shutdown')
        if args.native_dx12 and 'falling back to DX9' in text:
            raise RuntimeError('native DX12 run fell back to DX9')
        for source, target in zip(inputs, copied):
            if digest(source) != fixture_hashes[target.name] or digest(target) != fixture_hashes[target.name]:
                raise RuntimeError(f'input changed: {target.name}')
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
