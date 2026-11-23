"""Exercise the public 1.21 environment motion ABI through ordinary MMS startup and PMM dialogs."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from run_camera_motion_write_probe import digest, isolated_env
from run_signed_scene_probe import SignedSceneEditor


class EnvironmentEditor(SignedSceneEditor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSEnvironmentMotionProbe', None):
            if self.owns(current):
                return current

    def verify(self, probe, stage):
        status = self.send(probe, 0x806a, stage)
        if status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'environment probe stage {stage}: status {status}')
        return True


def generate(generator, case):
    folder = case / 'fixture-generator'
    folder.mkdir()
    exe = Path(shutil.copy2(generator, folder / generator.name))
    assets = folder / 'generated'
    log = folder / 'result.log'
    env = dict(isolated_env(folder), MMS_TEST_ENVIRONMENT_MOTION_FIXTURE='1',
               MIKUMIKUSTUDIO_TRACE_FILE=str(folder / 'host.log'))
    with log.open('wb') as output:
        result = subprocess.run([str(exe), '--ordinary-global-delete-fixture', str(assets)],
                                cwd=folder, env=env, stdin=subprocess.DEVNULL, stdout=output,
                                stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW, timeout=60)
    if result.returncode:
        raise RuntimeError(f'fixture generator returned {result.returncode}, see {log}')
    return assets


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', required=True, type=Path, help='Built environment_motion_host_probe.dll')
    fixtures = parser.add_mutually_exclusive_group(required=True)
    fixtures.add_argument('--fixture-generator', type=Path, help='Built pmm_project_settings_tests.exe')
    fixtures.add_argument('--fixture-dir', type=Path, help='Directory containing both environment PMMs and triangle.x')
    parser.add_argument('--out', required=True, type=Path, help='Writable directory for isolated runs and evidence')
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
    case = Path(tempfile.mkdtemp(prefix='environment-motion-', dir=args.out.resolve()))
    print(case, flush=True)
    fixtures = (args.fixture_dir or generate(args.fixture_generator.resolve(), case)).resolve()
    native, authored = (fixtures / name for name in ('environment-native.pmm', 'environment-authored.pmm'))
    report = {'passed': False, 'hostSha256': digest(host), 'probeSha256': digest(args.probe),
              'nativeFixtureSha256': digest(native), 'authoredFixtureSha256': digest(authored)}
    exe = Path(shutil.copy2(host, case / host.name))
    for name in ('MMDFacade.dll', 'MMHack.dll'):
        shutil.copy2(support / name, case / name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/EnvironmentMotionProbe'
    package.mkdir(parents=True)
    shutil.copy2(args.probe, package / 'environment_motion_host_probe.dll')
    projects = tuple(Path(shutil.copy2(path, case / path.name)) for path in (native, authored))
    shutil.copy2(fixtures / 'triangle.x', case / 'triangle.x')
    trace = case / 'host.log'
    argv = [str(exe), '--dx9', str(projects[0])]
    report['argv'] = argv
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = EnvironmentEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    try:
        main_window = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and projects[0].name in title), None),
                                  'ordinary signed environment project startup')
        editor.api.SetWindowPos(main_window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless environment probe')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        editor.wait(lambda: editor.verify(probe, 1), 'native frozen environment')
        editor.wait(lambda: editor.verify(probe, 2), 'thread and abi validation')
        native_saved = case / 'native-reopened.pmm'
        editor.save_as(main_window, native_saved)
        report['nativeSavedSha256'] = digest(native_saved)
        editor.open(main_window, native_saved)
        editor.wait(lambda: editor.verify(probe, 3), 'resaved native environment')
        editor.open(main_window, projects[1])
        editor.wait(lambda: editor.verify(probe, 4), 'authored environment source')
        authored_saved = case / 'authored-reopened.pmm'
        editor.save_as(main_window, authored_saved)
        report['authoredSavedSha256'] = digest(authored_saved)
        editor.open(main_window, authored_saved)
        editor.wait(lambda: editor.verify(probe, 5), 'resaved authored environment')
        editor.post(main_window, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        markers = [
            'environment 1.21 verified signed registered light shadow gravity interpolation and exact cut states',
            'environment 1.21 verified worker reads UI-only capture and caller output canaries',
            'environment 1.21 resaved and reopened signed native light shadow and gravity rows',
            'environment 1.21 verified positive free curves and their hidden exact-time steps independent of signed registration',
            'environment 1.21 resaved and reopened hidden authored lanes while both old sources stayed frozen',
            'environment sources released on normal stop',
        ]
        if report['exitCode'] or not all(marker in log() for marker in markers):
            raise RuntimeError('missing successful ordinary shutdown or required environment check')
        if digest(native) != report['nativeFixtureSha256'] or digest(authored) != report['authoredFixtureSha256']:
            raise RuntimeError('input fixture changed')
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
