"""Exercise accepted and discarded GPU readbacks through a fresh production MMS process."""
import argparse
import json
from pathlib import Path
import re
import shutil
import sys
import tempfile

from run_camera_motion_write_probe import Editor, digest, isolated_env

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop


def install_probe(work, probe, role):
    package = work / 'PLUGINS' / role
    package.mkdir(parents=True)
    dll = package / f'readback_{role}.dll'
    shutil.copy2(probe, dll)
    services = ['mms.render.dx12.readback', 'mms.render.dx12.viewport']
    dependencies = ([dict(id='test.readback.observer', minVersion='1.0.0', maxVersionExclusive='2.0.0')]
                    if role == 'owner' else [])
    manifest = dict(schemaVersion=1, id=f'test.readback.{role}', name=role, version='1.0.0',
                    kind='native', abi=dict(major=1, minMinor=0), entry=dll.name,
                    architecture='x64', minWindows='6.1.7601', capabilities=['render.observe'],
                    requiresServices=[dict(id=s, major=1, minMinor=0) for s in services],
                    dependencies=dependencies, nativeDependencies=[], reloadPolicy='restart')
    (package / 'plugin.json').write_text(json.dumps(manifest), encoding='utf-8')


def run_case(install, probe, work, discard):
    work.mkdir()
    host = Path(shutil.copy2(install / 'MikuMikuStudio.exe', work))
    facade = Path(shutil.copy2(install / 'MMDFacade.dll', work))
    for role in ('observer', 'owner'):
        install_probe(work, probe, role)
    (work / 'data').mkdir()
    (work / 'data/settings.json').write_text(json.dumps(dict(schemaVersion=1, sections={
        'antialias': {'enabled': False, 'algorithm': 0}, 'autosave': {'enabled': False}})), encoding='utf-8')
    trace = work / 'host.log'
    env = dict(isolated_env(work), MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_TEST_DISABLE_IME='1')
    if discard:
        env['MMS_TEST_READBACK_DISCARD'] = '1'
    else:
        env.pop('MMS_TEST_READBACK_DISCARD', None)
    expected = 'readback PASS NOT_SUBMITTED' if discard else 'readback PASS READY two batches'
    with private_desktop() as desktop, gui_test_host(
            [str(host), '--dx12', '--test-ui=isolated', '--test-desktop=' + desktop],
            work, desktop, env, work / 'process.log') as child:
        editor = Editor(child)
        main = editor.wait(lambda: next((h for h, cls, _ in editor.windows()
                                        if cls == 'Polygon Movie Maker'), None), 'MMS main window')

        def completed():
            text = trace.read_text('utf-8', errors='replace') if trace.exists() else ''
            failure = re.search(r'readback FAIL [^\r\n]*', text)
            if failure:
                raise RuntimeError(failure[0])
            if expected in text and 'DX12 viewport presented first frame' in text:
                return text

        text = editor.wait(completed, 'readback and native presentation', timeout=45)
        adapter = re.search(r'readback hardware vendor=([0-9a-f]+) device=([0-9a-f]+) luid=([0-9a-f:]+)', text)
        if not adapter:
            raise RuntimeError('missing physical adapter identity')
        files = sorted(work.glob('readback-*.bin'))
        expected_names = [] if discard else ['readback-1.bin', 'readback-2.bin']
        if [path.name for path in files] != expected_names:
            raise RuntimeError('missing or unexpected evidence buffers')
        for batch, path in enumerate(files, 1):
            reference = bytes((i * 43 + (i >> 4) + batch * 17) & 255 for i in range(64, 64 + 4096))
            if path.read_bytes() != reference:
                raise RuntimeError(f'{path.name}: GPU byte mismatch')
        editor.post(main, 0x10)
        exit_code = child.wait(30)
        if exit_code:
            raise RuntimeError(f'MMS exited with {exit_code}')
        return dict(host=digest(host), facade=digest(facade), probe=digest(probe), desktop=desktop,
                    vendor=adapter[1], device=adapter[2], luid=adapter[3], exitCode=exit_code,
                    buffers={p.name: digest(p) for p in files}, result=expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('install', 'probe', 'out'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='dx12-readback-', dir=args.out.resolve()))
    print(case, flush=True)
    report = dict(passed=False, cases={})
    try:
        for discard in (False, True):
            name = 'discarded' if discard else 'accepted'
            report['cases'][name] = run_case(args.install.resolve(), args.probe.resolve(), case / name, discard)
        report['passed'] = True
    except Exception as error:
        report['error'] = repr(error)
        raise
    finally:
        (case / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
        print(json.dumps(report), flush=True)


if __name__ == '__main__':
    main()
