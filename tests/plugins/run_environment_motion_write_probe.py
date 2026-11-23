"""Verify public 1.22 signed environment edits through production MMS and ordinary PMM commands."""

import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from run_camera_motion_write_probe import digest, isolated_env
from run_environment_motion_probe import generate
from run_signed_scene_probe import SignedSceneEditor


class EnvironmentWriteEditor(SignedSceneEditor):
    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSEnvironmentMotionWriteProbe', None):
            if self.owns(current):
                return current

    def verify(self, probe, stage):
        status = self.send(probe, 0x806b, stage)
        if status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'environment write stage {stage}: status {status}')
        return True

    def seek_zero(self, main):
        timeline = self.api.GetDlgItem(main, 0x1a1)
        value = c.create_unicode_buffer('0')
        if not timeline or not self.send(timeline, 0x0c, 0, c.addressof(value)):
            raise RuntimeError('ordinary timeline rejected frame zero')
        self.send(timeline, 0x100, 13)  # WM_KEYDOWN / VK_RETURN

    def check_shadow(self, main, edited):
        slider = self.api.GetDlgItem(main, 560)
        edit = self.api.GetDlgItem(main, 561)
        buttons = tuple(self.api.GetDlgItem(main, control) for control in (562, 563, 564))
        if not slider or not edit or not all(buttons):
            raise RuntimeError('ordinary shadow controls missing')
        value = c.create_unicode_buffer(32)
        self.send(edit, 0x0d, len(value), c.addressof(value))  # WM_GETTEXT
        thumb = self.send(slider, 0x400)  # TBM_GETPOS
        modes = tuple(self.send(button, 0xf0) for button in buttons)  # BM_GETCHECK
        actual = (value.value, thumb, modes)
        expected = ('3750', 3750, (0, 1, 0)) if edited else ('-15000', 0, (1, 0, 0))
        if actual != expected:
            raise RuntimeError(f'ordinary self-shadow readout was {actual}, expected {expected}')


MARKERS = [
    'environment 1.22 rejected malformed final rows and worker edits without publishing history',
    'environment 1.22 replaced all three signed ranges with scoped source staleness and replay no-ops',
    'environment 1.22 deleted one signed registration using an empty replacement',
    'environment 1.22 all four ordinary undo operations restored initial data and original source eligibility',
    'environment 1.22 rejected writes from a retained source after undo changed its track',
    'environment 1.22 all four ordinary redo operations restored the edited registered state',
    'environment 1.22 ordinary save and reopen restored edits and rejected the old write generation',
    'environment 1.22 rejected native replacement of all three authored tracks and preserved hidden samples',
    'environment 1.22 ordinary undo restored the native light color within the authored track',
    'environment 1.22 ordinary redo restored the native light color within the authored track',
    'environment 1.22 ordinary reopen preserved both native edits and the positive authored curve together',
    'environment 1.22 retained sources released on normal stop',
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='Production MikuMikuStudio.exe')
    launch.add_argument('--install', type=Path, help='Directory containing host and support DLLs')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll and MMHack.dll')
    parser.add_argument('--probe', required=True, type=Path, help='Compiled environment_motion_write_host_probe.dll')
    fixtures = parser.add_mutually_exclusive_group(required=True)
    fixtures.add_argument('--fixture-generator', type=Path, help='Built pmm_project_settings_tests.exe')
    fixtures.add_argument('--fixture-dir', type=Path, help='Directory containing both environment PMMs and triangle.x')
    parser.add_argument('--out', required=True, type=Path, help='Directory for disposable application runs and evidence')
    parser.add_argument('--default-graphics', action='store_true', help='Start with the default renderer instead of --dx9')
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
    case = Path(tempfile.mkdtemp(prefix='environment-motion-write-', dir=args.out.resolve()))
    print(case, flush=True)
    fixtures = (args.fixture_dir or generate(args.fixture_generator.resolve(), case)).resolve()
    native, authored = (fixtures / name for name in ('environment-native.pmm', 'environment-authored.pmm'))
    report = {'passed': False, 'hostSha256': digest(host), 'probeSha256': digest(args.probe),
              'nativeFixtureSha256': digest(native), 'authoredFixtureSha256': digest(authored), 'stages': []}
    exe = Path(shutil.copy2(host, case / host.name))
    for name in ('MMDFacade.dll', 'MMHack.dll'):
        shutil.copy2(support / name, case / name)
    (case / 'data').mkdir()
    package = case / 'PLUGINS/EnvironmentMotionWriteProbe'
    package.mkdir(parents=True)
    shutil.copy2(args.probe, package / 'environment_motion_write_host_probe.dll')
    projects = tuple(Path(shutil.copy2(path, case / path.name)) for path in (native, authored))
    shutil.copy2(fixtures / 'triangle.x', case / 'triangle.x')

    trace = case / 'host.log'
    argv = [str(exe)]
    if not args.default_graphics:
        argv.append('--dx9')
    argv.append(str(projects[0]))
    report['argv'] = argv
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = EnvironmentWriteEditor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    def verify(probe, stage, description):
        editor.wait(lambda: editor.verify(probe, stage), description)
        report['stages'].append(description)

    def check_control(main_window, control, enabled):
        button = editor.api.GetDlgItem(main_window, control)
        if not button or bool(editor.api.IsWindowEnabled(button)) != enabled:
            raise RuntimeError(f'ordinary history control {control}: expected enabled={enabled}')

    try:
        main_window = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and projects[0].name in title), None),
                                  'ordinary signed environment project startup')
        editor.api.SetWindowPos(main_window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'discover manifestless environment write probe')
        if 'native DLL discovered without a manifest' not in log():
            raise RuntimeError('plugin discovery did not use the manifestless path')
        verify(probe, 1, 'retain initial native registrations, revision and samples')
        check_control(main_window, 400, False)
        verify(probe, 2, 'reject invalid, non-atomic and worker edits')
        check_control(main_window, 400, False)

        for stage, track in enumerate(('light', 'self-shadow', 'gravity'), 3):
            verify(probe, stage, f'replace {track} keys across zero and reject only the changed source track')
        verify(probe, 6, 'delete one negative self-shadow registration')
        editor.seek_zero(main_window)
        editor.check_shadow(main_window, True)

        for count in reversed(range(4)):
            editor.undo_redo(main_window, 400)
            if count == 1:
                editor.check_shadow(main_window, False)
                report['stages'].append('ordinary Undo immediately refreshed shadow mode, range text and slider')
            verify(probe, 10 + count, f'ordinary Undo restored history state {count}')
        check_control(main_window, 400, False)
        for count in range(1, 5):
            editor.undo_redo(main_window, 401)
            if count == 2:
                editor.check_shadow(main_window, True)
                report['stages'].append('ordinary Redo immediately refreshed shadow mode, range text and slider')
            verify(probe, 10 + count, f'ordinary Redo restored history state {count}')
        check_control(main_window, 401, False)

        saved = case / 'environment-edited.pmm'
        editor.save_as(main_window, saved)
        report['savedSha256'] = digest(saved)
        editor.open(main_window, saved)
        verify(probe, 15, 'ordinary Save As and Open restored edited data and rejected previous generation writes')
        editor.open(main_window, projects[1])
        verify(probe, 16, 'preserve hidden curve samples when native edits touch authored tracks')
        check_control(main_window, 400, False)
        verify(probe, 19, 'edit only unprotected light color while the authored direction remains effective')
        editor.undo_redo(main_window, 400)
        verify(probe, 20, 'ordinary Undo restored native color alongside authored direction')
        editor.undo_redo(main_window, 401)
        verify(probe, 21, 'ordinary Redo restored native color alongside authored direction')
        verify(probe, 17, 'edit a negative registration outside the positive authored interval')
        saved_authored = case / 'environment-authored-edited.pmm'
        editor.save_as(main_window, saved_authored)
        report['authoredSavedSha256'] = digest(saved_authored)
        editor.open(main_window, saved_authored)
        verify(probe, 18, 'ordinary Save As and Open restored both signed and authored motion in one PMM')

        editor.post(main_window, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        log_text = log()
        if report['exitCode'] or not all(marker in log_text for marker in MARKERS):
            raise RuntimeError('missing successful ordinary shutdown or required environment write checks')
        fixture_hashes = ('nativeFixtureSha256', 'authoredFixtureSha256')
        for field, source, copied in zip(fixture_hashes, (native, authored), projects):
            if digest(source) != report[field] or digest(copied) != report[field]:
                raise RuntimeError(f'input PMM fixture was modified: {source.name}')
        if digest(saved) != report['savedSha256'] or digest(saved_authored) != report['authoredSavedSha256']:
            raise RuntimeError('reopen unexpectedly modified the saved PMM')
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
