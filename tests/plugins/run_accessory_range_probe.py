"""Verify accessory key range edits through the public SDK and ordinary MMS history."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from run_accessory_motion_probe import AccessoryEditor, FIXTURES, generate
from run_camera_motion_write_probe import digest, isolated_env
from run_negative_environment_author_probe import BASE, POSITIVE, pmm_records


MARKERS = (
    'accessory range 1.28 negotiated write capability with guarded 1.27 prefix',
    'accessory range 1.28 rejected invalid late rows, BIND and worker requests without changing live keys',
    'accessory range 1.28 replaced a signed interval atomically and preserved selected metadata and frozen data',
    'accessory range 1.28 deleted a signed registration with an empty span',
    'accessory range 1.28 two ordinary undo operations restored original registrations and write eligibility',
    'accessory range 1.28 two ordinary redo operations restored replaced and deleted registrations',
    'accessory range 1.28 ordinary PMM reopen restored signed parents and registrations',
    'accessory range 1.28 rejected native changes to positive authored registrations while allowing a negative edit',
    'accessory range 1.28 preserved hidden positive authoring through negative edit undo redo and PMM reopen',
    'accessory motion 1.26 retained source released on normal shutdown',
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', type=Path, required=True, help='Compiled accessory range probe DLL')
    fixture = parser.add_mutually_exclusive_group(required=True)
    fixture.add_argument('--fixture-generator', type=Path, help='Built pmm_project_settings_tests.exe')
    fixture.add_argument('--fixture-dir', type=Path, help='Generated accessory PMMs and X/PMX assets')
    parser.add_argument('--out', type=Path, required=True, help='Output for isolated startup and evidence')
    parser.add_argument('--native-dx12', action='store_true', help='Require a presented native DX12 frame')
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
    case = Path(tempfile.mkdtemp(prefix='accessory-range-', dir=args.out.resolve()))
    print(case, flush=True)
    fixtures = args.fixture_dir.resolve() if args.fixture_dir else generate(args.fixture_generator.resolve(), case)
    exe = Path(shutil.copy2(host, case / host.name))
    for path in dlls:
        shutil.copy2(path, case / path.name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/AccessoryRangeProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'accessory_range_host_probe.dll'))
    copied = tuple(Path(shutil.copy2(fixtures / name, case / name)) for name in FIXTURES)
    authored, native, *_ = copied
    authored_records, native_records = pmm_records(authored), pmm_records(native)
    if BASE not in native_records or authored_records.get(BASE) != native_records[BASE] or \
            POSITIVE not in authored_records or POSITIVE in native_records:
        raise RuntimeError('fixtures must share signed registrations and differ in positive authors')

    trace = case / 'host.log'
    argv = [str(exe)] if args.native_dx12 else [str(exe), '--dx9']
    argv.append(str(native))
    hashes = {path.name: digest(path) for path in copied}
    report = {'passed': False, 'argv': argv, 'hostSha256': digest(exe), 'probeSha256': digest(plugin),
              'fixtureSha256': hashes, 'stages': []}
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = AccessoryEditor(proc)
    editor.probe_class = 'MMSAccessoryRangeProbe'

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(stage, label):
        editor.wait(lambda: editor.verify(probe, stage), label)
        report['stages'].append(label)

    def history_empty(main, control):
        button = editor.api.GetDlgItem(main, control)
        if not button or editor.api.IsWindowEnabled(button):
            raise RuntimeError(f'expected ordinary history control {control} to be disabled')

    def save_and_open(main, name):
        saved = case / name
        editor.save_as(main, saved)
        report[name] = digest(saved)
        editor.open(main, saved)
        return pmm_records(saved)

    try:
        main_window = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and native.name in title), None),
                                  'ordinary native accessory PMM startup')
        editor.api.SetWindowPos(main_window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless accessory range probe')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        if args.native_dx12:
            editor.wait(lambda: 'DX12 viewport presented first frame' in log(), 'native DX12 presented frame')
            report['nativeDx12Presented'] = True
        verify(1, 'reject malformed rows, bad identities and worker writes without changing history')
        history_empty(main_window, 400)
        verify(2, 'replace a cross-zero range and preserve prior frozen samples and key selection')
        verify(3, 'delete a negative key with an empty range')
        editor.undo_redo(main_window, 400)
        verify(4, 'ordinary Undo restored the deleted key')
        editor.undo_redo(main_window, 400)
        verify(5, 'ordinary Undo restored the native registrations and the previous source eligibility')
        history_empty(main_window, 400)
        editor.undo_redo(main_window, 401)
        verify(6, 'ordinary Redo restored the cross-zero range and parent identities')
        editor.undo_redo(main_window, 401)
        verify(7, 'ordinary Redo removed the same negative key')
        history_empty(main_window, 401)

        native_saved = save_and_open(main_window, 'accessory-range-edited.pmm')
        if BASE not in native_saved or native_saved[BASE] == native_records[BASE] or POSITIVE in native_saved:
            raise RuntimeError('ordinary Save As did not persist a changed native signed track')
        verify(8, 'ordinary Save As and Open restored signed motion and refused stale writes')

        editor.open(main_window, authored)
        verify(9, 'reject overwriting positive authors and edit the independent negative track')
        editor.undo_redo(main_window, 400)
        verify(10, 'ordinary Undo restored the authored fixture signed keys and preserved hidden positive samples')
        history_empty(main_window, 400)
        editor.undo_redo(main_window, 401)
        verify(11, 'ordinary Redo re-applied the negative edit and preserved hidden positive samples')
        authored_saved = save_and_open(main_window, 'accessory-range-authored-edited.pmm')
        if BASE not in authored_saved or authored_saved[BASE] == authored_records[BASE] or \
                authored_saved.get(POSITIVE) != authored_records[POSITIVE]:
            raise RuntimeError('ordinary Save As changed the positive authoring bytes or did not persist the signed edit')
        verify(12, 'ordinary Open restored edited negative and untouched authored channels together')

        editor.post(main_window, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        text = log()
        if report['exitCode'] or any(marker not in text for marker in MARKERS):
            raise RuntimeError('missing accessory range assertions or normal shutdown')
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
