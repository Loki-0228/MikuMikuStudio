"""Verify nonnegative accessory authoring through ordinary MMS startup and PMM Save As."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

from run_accessory_author_probe import SELECTION, SIGNED, author_binding
from run_accessory_motion_probe import AccessoryEditor
from run_camera_motion_write_probe import digest, isolated_env
from run_negative_environment_author_probe import BASE, POSITIVE, TRAILER, pmm_records


CURSOR = b'org.mikudancestudio.timeline.signed_cursor.v1'
SIGNED_KEYS = (BASE, SELECTION, SIGNED)
MARKERS = (
    'accessory positive 1.30 negotiated with guarded 1.29 prefix',
    'accessory positive 1.30 rejected invalid lanes BIND and worker mutations atomically',
    'accessory positive 1.30 updated live signed playhead and retained registered negative authors',
    'accessory positive 1.30 removed authored curves and retained their native registration mirror',
    'accessory positive 1.30 ordinary undo and redo restored authored and native layers',
    'accessory positive 1.30 reopened authored curves and rejected the retained stale writer',
    'accessory positive 1.30 reopened the native mirror and preserved negative authors',
    'accessory positive 1.30 held effective zero without negative registrations through save and reopen',
    'accessory motion 1.26 retained source released on normal shutdown',
)


def without_negative_keys(source, target, records):
    """Prepare a copy of the same project and assets with an empty signed accessory track."""
    data = source.read_bytes()
    footer = len(data) - TRAILER.size
    magic, start, _, _, reserved = TRAILER.unpack_from(data, footer)
    chunks = []
    for key, value in records.items():
        if key in SIGNED_KEYS:
            continue
        chunks.append(struct.pack('<II', len(key), len(value)) + key + value)
    block = b''.join(chunks)
    target.write_bytes(data[:start] + block + TRAILER.pack(magic, start, len(block), zlib.crc32(block), reserved))


class PositiveAccessoryEditor(AccessoryEditor):
    probe_class = 'MMSAccessoryPositiveProbe'

    def expect_negative_playhead(self, main):
        field = self.api.GetDlgItem(main, 0x1a1)
        value = c.create_unicode_buffer(32)
        return field and self.send(field, 0x0d, len(value), c.addressof(value)) and value.value.strip() == '-2'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing the host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', type=Path, required=True, help='Compiled positive accessory probe DLL')
    parser.add_argument('--fixture', type=Path, required=True,
                        help='1.29 saved accessory-negative-authored.pmm with adjacent PMX and X files')
    parser.add_argument('--out', type=Path, required=True, help='Output for isolated startup and evidence')
    parser.add_argument('--native-dx12', action='store_true', help='Require native DX12 presentation')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    dlls = tuple(support / name for name in ('MMDFacade.dll', 'MMHack.dll'))
    assets = (args.fixture.with_name('accessory-parent-rig.pmx'), args.fixture.with_name('triangle.x'))
    inputs = (args.fixture, *assets)
    for path in (host, args.probe, *dlls, *inputs):
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='accessory-positive-', dir=args.out.resolve()))
    print(case, flush=True)
    exe = Path(shutil.copy2(host, case / host.name))
    for path in dlls:
        shutil.copy2(path, case / path.name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/AccessoryPositiveProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'accessory_positive_host_probe.dll'))
    copied = tuple(Path(shutil.copy2(path, case / path.name)) for path in inputs)
    authored = copied[0]
    original = pmm_records(authored)
    if POSITIVE not in original or SELECTION not in original:
        raise RuntimeError('fixture needs both the original positive curves and signed selection records')
    binding = author_binding(original)
    unsigned = case / 'accessory-without-negative-keys.pmm'
    without_negative_keys(authored, unsigned, original)
    if pmm_records(unsigned) != {k: v for k, v in original.items() if k not in SIGNED_KEYS}:
        raise RuntimeError('unsigned fixture preparation changed records outside the signed track')

    trace = case / 'host.log'
    argv = [str(exe)] if args.native_dx12 else [str(exe), '--dx9']
    argv.append(str(authored))
    hashes = {path.name: digest(path) for path in copied}
    report = {'passed': False, 'argv': argv, 'hostSha256': digest(exe), 'probeSha256': digest(plugin),
              'fixtureSha256': hashes, 'unsignedFixtureSha256': digest(unsigned), 'signedAuthorBinding': binding, 'stages': []}
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = PositiveAccessoryEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(stage, label):
        editor.wait(lambda: editor.verify(probe, stage), label)
        editor.wait(lambda: editor.expect_negative_playhead(main), 'unchanged negative timeline frame')
        report['stages'].append(label)

    def save_checked(name, authored_layer, has_negative):
        path = case / name
        editor.save_as(main, path)
        saved = pmm_records(path)
        if any(saved.get(key) != (original[key] if has_negative else None) for key in SIGNED_KEYS):
            raise RuntimeError('positive accessory save changed a negative registration, selection or author')
        if struct.unpack('<ii', saved[CURSOR])[0] != -2:
            raise RuntimeError('positive accessory save changed the signed playhead')
        if authored_layer and (POSITIVE not in saved or saved[POSITIVE] == original[POSITIVE]):
            raise RuntimeError('ordinary save failed to write the updated positive layer')
        if not authored_layer and POSITIVE in saved:
            raise RuntimeError('ordinary save retained the removed positive layer')
        report[name] = digest(path)
        return path

    try:
        main = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                           if kind == 'Polygon Movie Maker' and authored.name in title), None),
                           'ordinary accessory project startup')
        editor.api.SetWindowPos(main, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless positive accessory probe')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        if args.native_dx12:
            editor.wait(lambda: 'DX12 viewport presented first frame' in log(), 'native DX12 presented frame')
            report['nativeDx12Presented'] = True
        editor.seek(main, -2)
        verify(1, 'reject malformed late lanes, invalid BIND and worker writes without history')
        button = editor.api.GetDlgItem(main, 400)
        if not button or editor.api.IsWindowEnabled(button):
            raise RuntimeError('rejected writes left an ordinary Undo entry')
        verify(2, 'author sparse lanes on the negative playhead and verify the frame union and hidden BIND')
        verify(3, 'remove the overlay while retaining the native mirror')
        editor.undo_redo(main, 400)
        verify(4, 'ordinary Undo restored the authored layer')
        editor.undo_redo(main, 400)
        verify(5, 'ordinary Undo restored the original positive author and signed pose')
        editor.undo_redo(main, 401)
        verify(6, 'ordinary Redo restored the edited authored layer')
        editor.undo_redo(main, 401)
        verify(7, 'ordinary Redo restored the preserved native mirror')
        editor.undo_redo(main, 400)
        verify(8, 'ordinary Undo restored positive authoring before save')

        saved = save_checked('accessory-positive-authored.pmm', True, True)
        editor.open(main, saved)
        verify(9, 'ordinary Open restored positive and negative curves with fresh object lifetimes')
        verify(10, 'remove the positive layer after reopen')
        raw = save_checked('accessory-positive-mirror.pmm', False, True)
        editor.open(main, raw)
        verify(11, 'ordinary Open restored the native mirror and kept the negative layer')

        editor.open(main, unsigned)
        editor.wait(lambda: any(kind == 'Polygon Movie Maker' and unsigned.name in title
                               for _, kind, title in editor.windows()), 'ordinary Open of the unsigned fixture')
        editor.seek(main, -2)
        verify(12, 'author positive curves on a negative playhead without registered negative keys')
        verify(13, 'remove positive authoring without changing the effective zero pose')
        empty_signed = save_checked('accessory-positive-no-negative-mirror.pmm', False, False)
        editor.open(main, empty_signed)
        verify(14, 'ordinary Open retained effective zero and still has no negative registrations')
        editor.post(main, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        text = log()
        if report['exitCode'] or any(marker not in text for marker in MARKERS):
            raise RuntimeError('missing positive accessory assertions or normal shutdown')
        if args.native_dx12 and 'falling back to DX9' in text:
            raise RuntimeError('native DX12 run fell back to DX9')
        for source, target in zip(inputs, copied):
            if digest(source) != hashes[target.name] or digest(target) != hashes[target.name]:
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
