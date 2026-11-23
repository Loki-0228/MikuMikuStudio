"""Verify frozen camera transforms through the public ABI in the ordinary MMS executable."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from run_camera_motion_write_probe import Editor, digest, generate_fixture, isolated_env


class CameraWorldEditor(Editor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSCameraWorldProbe', None):
            if self.owns(current):
                return current

    def verify(self, probe, stage, allow_pending=False, data=0):
        status = self.send(probe, 0x8064, stage, data)
        if allow_pending and status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'camera world stage {stage}: status {status}')
        return True

    def select_mode(self, main, row):
        combo = self.api.GetDlgItem(main, 436)
        if not combo or self.send(combo, 0x146) != 2 or self.send(combo, 0x14e, row) != row:
            raise RuntimeError('model selector did not expose the camera and one PMX')
        self.send(main, 0x111, (1 << 16) | 436, combo)

    def seek(self, main, frame, probe):
        field = self.api.GetDlgItem(main, 0x1a1)
        if not field:
            raise RuntimeError('timeline frame field missing')
        self.verify(probe, 7, data=field)
        value = c.create_unicode_buffer(str(frame))
        self.send(field, 0xc, 0, c.addressof(value))
        self.send(field, 0x100, 13)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing MikuMikuStudio.exe and support files')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll')
    parser.add_argument('--probe', required=True, type=Path, help='Built camera_world_host_probe.dll')
    seed = parser.add_mutually_exclusive_group(required=True)
    seed.add_argument('--fixture', type=Path, help='camera-sampling-signed-authored-parent.pmm with adjacent PMX and X assets')
    seed.add_argument('--fixture-generator', type=Path, help='Full-profile pmm_project_settings_tests.exe')
    parser.add_argument('--out', required=True, type=Path, help='Writable directory for isolated runs and evidence')
    parser.add_argument('--check-dx9-view', action='store_true', help='Also compare against the ordinary viewport device transforms')
    args = parser.parse_args()

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    required = [host, support / 'MMDFacade.dll', args.probe]
    if args.fixture:
        fixture = args.fixture.resolve()
        required.extend([fixture, fixture.with_name('camera-parent-rig.pmx'), fixture.with_name('triangle.x')])
    else:
        required.append(args.fixture_generator)
    for path in required:
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='camera-world-', dir=args.out.resolve()))
    print(case, flush=True)
    if args.fixture_generator:
        fixture = generate_fixture(args.fixture_generator.resolve(), case, parent=True)
    exe = Path(shutil.copy2(host, case / 'MikuMikuStudio.exe'))
    shutil.copy2(support / 'MMDFacade.dll', case / 'MMDFacade.dll')
    (case / 'data').mkdir()
    package = case / 'PLUGINS/CameraWorldProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'camera_world_host_probe.dll'))
    project = Path(shutil.copy2(fixture, case / 'bound-camera.pmm'))
    for name in ('camera-parent-rig.pmx', 'triangle.x'):
        shutil.copy2(fixture.with_name(name), case / name)
    trace = case / 'host.log'
    argv = [str(exe), '--dx9', str(project)]
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    if args.check_dx9_view:
        env['MMS_PROBE_CAMERA_WORLD_DX9'] = '1'

    report = {'passed': False, 'argv': argv, 'hostSha256': digest(exe), 'probeSha256': digest(plugin),
              'fixtureSha256': digest(fixture), 'rigSha256': digest(case / 'camera-parent-rig.pmx')}
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = CameraWorldEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    try:
        main_window = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and project.name in title), None), 'ordinary startup')
        editor.api.SetWindowPos(main_window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless 1.19 camera probe')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        editor.wait(lambda: editor.verify(probe, 1, allow_pending=True), 'unbound authored negative world transform')
        editor.select_mode(main_window, 1)
        editor.verify(probe, 2)
        editor.select_mode(main_window, 0)
        editor.verify(probe, 3)
        editor.verify(probe, 4)
        if args.check_dx9_view:
            editor.seek(main_window, 15, probe)
            editor.wait(lambda: editor.verify(probe, 6, allow_pending=True),
                        'compare the frame 15 camera against real DX9 device matrices', timeout=20)
        editor.post(main_window, 0x111, 207)
        editor.wait(lambda: digest(project) != report['fixtureSha256'], 'ordinary save')
        reopened = case / 'reopened-camera.pmm'
        shutil.copy2(project, reopened)
        report['savedSha256'] = digest(reopened)
        editor.open(main_window, reopened)
        editor.wait(lambda: editor.verify(probe, 5, allow_pending=True), 'ordinary reopen and frozen generation checks')
        editor.post(main_window, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        markers = [
            'camera world 1.19 verified an unbound negative authored sample without a scene frame',
            'camera world fixture registered a translated rotated nonuniformly scaled real PMX bone',
            'camera world fixture registered a bound camera and a later unbound orthographic cut',
            'camera world 1.19 verified real translated rotated scaled bone composition, inverse, exact time and worker reads',
            'camera world 1.19 verified ordinary PMM reopen, preserved retained pair and rejected mixed generations',
            'camera world retained pair released on normal stop',
        ]
        if args.check_dx9_view:
            markers.append('camera world 1.19 matches the ordinary DX9 world times view at the bound key')
        if report['exitCode'] or not all(marker in log() for marker in markers):
            raise RuntimeError('missing successful ordinary shutdown or required probe verification markers')
        if digest(fixture) != report['fixtureSha256'] or digest(fixture.with_name('camera-parent-rig.pmx')) != report['rigSha256']:
            raise RuntimeError('source PMM or rig changed')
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
