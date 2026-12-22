"""Exercise the public signed camera-edit ABI using an isolated production UI."""

import argparse
from contextlib import ExitStack
import ctypes as c
from ctypes import wintypes as w
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

from run_legacy_mme_instances import window_api


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


class Editor:
    def __init__(self, proc):
        self.proc = proc
        self.api, self.callback = window_api()
        self.api.FindWindowExW.argtypes = [w.HWND, w.HWND, w.LPCWSTR, w.LPCWSTR]
        self.api.FindWindowExW.restype = w.HWND
        self.api.EnumChildWindows.argtypes = [w.HWND, self.callback, w.LPARAM]
        self.api.GetDlgCtrlID.argtypes = [w.HWND]
        self.api.GetDlgItem.argtypes = [w.HWND, c.c_int]
        self.api.GetDlgItem.restype = w.HWND
        self.api.IsWindowVisible.argtypes = [w.HWND]
        self.api.IsWindowEnabled.argtypes = [w.HWND]
        self.api.IsWindow.argtypes = [w.HWND]

    def owns(self, hwnd):
        pid = w.DWORD()
        self.api.GetWindowThreadProcessId(hwnd, c.byref(pid))
        return pid.value == self.proc.pid

    def classname(self, hwnd):
        buf = c.create_unicode_buffer(256)
        self.api.GetClassNameW(hwnd, buf, len(buf))
        return buf.value

    def windows(self):
        rows = []

        @self.callback
        def find(hwnd, _):
            if self.owns(hwnd):
                title = c.create_unicode_buffer(1024)
                self.api.GetWindowTextW(hwnd, title, len(title))
                rows.append((hwnd, self.classname(hwnd), title.value))
            return True

        self.api.EnumWindows(find, 0)
        return rows

    def wait(self, action, label, timeout=60):
        end = time.monotonic() + timeout
        while time.monotonic() < end and self.proc.poll() is None:
            result = action()
            if result:
                return result
            time.sleep(.1)
        raise RuntimeError(f'{label}: exit={self.proc.poll()}, windows={self.windows()}')

    def send(self, hwnd, message, wp=0, lp=0):
        result = c.c_size_t()
        if self.api.SendMessageTimeoutW(hwnd, message, wp, lp, 2, 12000, c.byref(result)):
            return c.c_ssize_t(result.value).value
        raise RuntimeError(f'Win32 message {message:#x} timed out')

    def post(self, hwnd, message, wp=0, lp=0):
        if not self.api.PostMessageW(hwnd, message, wp, lp):
            raise RuntimeError(f'Win32 message {message:#x} was rejected')

    def probe(self):
        current = None
        while current := self.api.FindWindowExW(c.c_void_p(-3), current, 'MMSCameraMotionWriteProbe', None):
            if self.owns(current):
                return current

    def request(self, probe, stage):
        status = self.send(probe, 0x8062, stage)
        if status in (-7, -8):
            return False
        if status:
            raise RuntimeError(f'probe stage {stage}: status {status}')
        return True

    def undo_redo(self, main, control):
        button = self.api.GetDlgItem(main, control)
        self.wait(lambda: self.api.IsWindowEnabled(button), f'ordinary control {control} available')
        self.send(main, 0x111, control, button)

    def file_dialog(self):
        for hwnd, kind, _ in self.windows():
            if kind != '#32770' or not self.api.IsWindowVisible(hwnd):
                continue
            edits = []

            @self.callback
            def find(child, _):
                if self.api.GetDlgCtrlID(child) in (1148, 1001) and self.classname(child) == 'Edit':
                    edits.append(child)
                return True

            self.api.EnumChildWindows(hwnd, find, 0)
            button = self.api.GetDlgItem(hwnd, 1)
            if len(edits) == 1 and button:
                return edits[0], button

    def open(self, main, project):
        self.post(main, 0x111, 205)
        edit, button = self.wait(self.file_dialog, 'File Open dialog')
        name = c.create_unicode_buffer(str(project))
        assert self.send(edit, 0x0c, 0, c.addressof(name))
        self.post(button, 0xf5)

    def delete_parent_model(self, main):
        combo = self.api.GetDlgItem(main, 436)
        # This fixture contains only one model. Row 0 is the camera mode.
        if not combo or self.send(combo, 0x146) != 2 or self.send(combo, 0x14e, 1) != 1:
            raise RuntimeError('model combo did not expose its single PMX row')
        self.post(main, 0x111, 437)
        titles = ('モデル削除', 'Delete model', '删除模型')
        dialog = self.wait(lambda: next((hwnd for hwnd, kind, title in self.windows()
                                        if kind == '#32770' and title in titles and self.api.IsWindowVisible(hwnd)), None),
                           'ordinary Delete model confirmation')
        button = self.api.GetDlgItem(dialog, 1)
        if not button:
            raise RuntimeError('model deletion confirmation had no OK button')
        self.post(button, 0xf5)
        self.wait(lambda: not self.api.IsWindow(dialog), 'ordinary model deletion dialog dismissed')


def isolated_env(directory):
    return dict(os.environ, LOCALAPPDATA=str(directory / 'Local'), APPDATA=str(directory / 'Roaming'),
                TEMP=str(directory), TMP=str(directory))


SIGNED_CAMERA_AUTHOR_RECORD = b'org.mikudancestudio.timeline.negative_camera_authored.v1'
POSITIVE_CAMERA_AUTHOR_RECORD = b'org.mikumikustudio.animation_curves.v1'


def generate_fixture(generator, case, authored=False, signed_authored=False, parent=False):
    # The test initializes a hidden production app and writes settings beside
    # its executable. Keep both the executable and its output inside this run.
    run = case / 'fixture-generator'
    run.mkdir()
    exe = Path(shutil.copy2(generator, run / generator.name))
    output = run / 'generated'
    log_path = run / 'result.log'
    env = dict(isolated_env(run), MIKUMIKUSTUDIO_TRACE_FILE=str(run / 'host.log'))
    if authored:
        env['MMS_TEST_CAMERA_SAMPLING_FIXTURES'] = '1'
    if signed_authored:
        env['MMS_TEST_SIGNED_CAMERA_AUTHOR_FIXTURE'] = '1'
    if parent:
        env['MMS_TEST_CAMERA_AUTHOR_PARENT_FIXTURE'] = '1'
    try:
        with log_path.open('wb') as log:
            result = subprocess.run([str(exe), '--ordinary-global-delete-fixture', str(output)],
                                    cwd=run, env=env, stdin=subprocess.DEVNULL,
                                    stdout=log, stderr=subprocess.STDOUT,
                                    creationflags=subprocess.CREATE_NO_WINDOW, timeout=60)
    except subprocess.TimeoutExpired as error:
        raise RuntimeError(f'PMM fixture generation timed out; see {log_path}') from error
    project = output / 'global-delete.pmm'
    if result.returncode or not (project.is_file() and (output / 'triangle.x').is_file()):
        raise RuntimeError(f'PMM fixture generation failed (exit {result.returncode}); see {log_path}')
    if authored:
        project = output / 'camera-sampling-authored.pmm'
        if not (project.is_file() and (output / 'camera-sampling-changed.pmm').is_file()):
            raise RuntimeError(f'PMM generator did not produce authored camera fixtures; see {log_path}')
    if signed_authored:
        project = output / 'camera-sampling-signed-authored.pmm'
        if not project.is_file() or SIGNED_CAMERA_AUTHOR_RECORD not in project.read_bytes():
            raise RuntimeError(f'PMM generator did not save the signed camera author record; see {log_path}')
    if parent:
        project = output / 'camera-sampling-signed-authored-parent.pmm'
        if (not project.is_file() or SIGNED_CAMERA_AUTHOR_RECORD not in project.read_bytes() or
                not project.with_name('camera-parent-rig.pmx').is_file()):
            raise RuntimeError(f'PMM generator did not save the authored parent project and PMX model; see {log_path}')
    return project


def main():
    with ExitStack() as resources:
        return run(resources)


def run(resources):
    parser = argparse.ArgumentParser(description=__doc__, epilog=(
        'For a clean full-profile CMake build, run cmake --build <build-dir> --config Release '
        '--target pmm_project_settings_tests, then pass '
        '<build-dir>/tests/Release/pmm_project_settings_tests.exe to --fixture-generator.'))
    launch = parser.add_mutually_exclusive_group(required=True)
    launch.add_argument('--host', type=Path, help='MikuMikuStudio executable to verify')
    launch.add_argument('--install', type=Path, help='Directory containing MikuMikuStudio.exe and support files')
    parser.add_argument('--support-dir', type=Path, help='Directory containing MMDFacade.dll')
    parser.add_argument('--data-dir', type=Path, help='Directory containing optional mmconfig.ini and settings.json '
                                                    '(defaults to data under the support directory)')
    parser.add_argument('--probe', required=True, type=Path, help='Compiled camera_motion_write_host_probe.dll')
    seed = parser.add_mutually_exclusive_group(required=True)
    seed.add_argument('--fixture', type=Path, help='Generated global-delete.pmm with triangle.x beside it')
    seed.add_argument('--fixture-generator', type=Path, help='Full-profile pmm_project_settings_tests.exe; '
                                                          'generates the signed PMM and triangle.x for this run')
    parser.add_argument('--out', required=True, type=Path, help='Writable parent for isolated application copies and evidence')
    parser.add_argument('--default-graphics', action='store_true', help='Use the default startup renderer instead of --dx9')
    parser.add_argument('--private-desktop', action='store_true', help='Verify the host on a separate non-input desktop')
    parser.add_argument('--check-parent-delete', action='store_true', help='Also verify ordinary removal of the real PMX in the disposable scene')
    sampling = parser.add_mutually_exclusive_group()
    sampling.add_argument('--require-sampling', action='store_true', help='Require the probe to verify registered camera sampling (1.0)')
    sampling.add_argument('--require-authored', action='store_true', help='Run the evaluation 1.0 authored camera case; '
                          'with --fixture, provide camera-sampling-authored.pmm and keep camera-sampling-changed.pmm beside it')
    sampling.add_argument('--require-signed-authored', action='store_true',
                          help='Verify negative camera authoring across ordinary Save and Open; '
                               'with --fixture, provide camera-sampling-signed-authored.pmm')
    sampling.add_argument('--require-curve-edit', action='store_true',
                          help='Verify public 1.0 negative author editing and ordinary history; '
                               'with --fixture, provide camera-sampling-signed-authored.pmm')
    sampling.add_argument('--require-curve-parent', action='store_true',
                          help='Verify real PMX bone bindings, ordinary history and project reopen; with --fixture, '
                               'provide camera-sampling-signed-authored-parent.pmm and camera-parent-rig.pmx')
    sampling.add_argument('--require-positive-curve-edit', action='store_true',
                          help='Verify 1.0 positive curve editing; with --fixture, provide camera-sampling-authored.pmm '
                               'or camera-sampling-signed-authored.pmm to check preservation of existing negative authors')
    args = parser.parse_args()
    if args.check_parent_delete and not args.require_curve_parent:
        parser.error('--check-parent-delete requires --require-curve-parent')
    signed_fixture = args.require_signed_authored or args.require_curve_edit

    host = (args.host or args.install / 'MikuMikuStudio.exe').resolve()
    support = (args.support_dir or args.install or host.parent).resolve()
    config = args.data_dir.resolve() if args.data_dir else support / 'data'
    fixture = args.fixture.resolve() if args.fixture else None
    generator = args.fixture_generator.resolve() if args.fixture_generator else None
    required_files = [host, support / 'MMDFacade.dll', args.probe]
    required_files.extend([fixture, fixture.parent / 'triangle.x'] if fixture else [generator])
    if args.require_authored and fixture:
        required_files.append(fixture.with_name('camera-sampling-changed.pmm'))
    if args.require_curve_parent and fixture:
        required_files.append(fixture.with_name('camera-parent-rig.pmx'))
    for path in required_files:
        if not path.is_file():
            parser.error(f'required file does not exist: {path}')
    if args.data_dir and not config.is_dir():
        parser.error(f'data directory does not exist: {config}')

    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='camera-signed-write-', dir=args.out.resolve()))
    print(case, flush=True)
    if generator:
        fixture = generate_fixture(generator, case, args.require_authored or args.require_positive_curve_edit,
                                   signed_fixture, args.require_curve_parent)
    exe = Path(shutil.copy2(host, case / 'MikuMikuStudio.exe'))
    shutil.copy2(support / 'MMDFacade.dll', case / 'MMDFacade.dll')
    (case / 'data').mkdir()
    for name in ('mmconfig.ini', 'settings.json'):
        if (config / name).is_file():
            shutil.copy2(config / name, case / 'data' / name)
    package = case / 'PLUGINS/CameraMotionWrite'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'camera_motion_write_host_probe.dll'))
    project = Path(shutil.copy2(fixture, case / 'signed-camera.pmm'))
    shutil.copy2(fixture.parent / 'triangle.x', case / 'triangle.x')
    if args.require_curve_parent:
        shutil.copy2(fixture.with_name('camera-parent-rig.pmx'), case / 'camera-parent-rig.pmx')
    changed_project = None
    if args.require_authored:
        changed_fixture = fixture.with_name('camera-sampling-changed.pmm')
        changed_project = Path(shutil.copy2(changed_fixture, case / 'changed-camera.pmm'))
        for path in (project, changed_project):
            if b'org.mikumikustudio.animation_curves.v1' not in path.read_bytes():
                parser.error(f'authored PMM fixture lacks the curve extension: {path}')
    if (signed_fixture or args.require_curve_parent) and SIGNED_CAMERA_AUTHOR_RECORD not in project.read_bytes():
        parser.error(f'signed PMM fixture lacks the negative camera author extension: {project}')
    if args.require_positive_curve_edit:
        data = project.read_bytes()
        preserve_negative_author = SIGNED_CAMERA_AUTHOR_RECORD in data
        if not preserve_negative_author and POSITIVE_CAMERA_AUTHOR_RECORD not in data:
            parser.error(f'PMM fixture must have a positive or a negative authored camera track: {project}')

    trace = case / 'host.log'
    argv = [str(exe), *([] if args.default_graphics else ['--dx9']), str(project)]
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    if args.private_desktop:
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
        from private_ui_desktop import gui_test_host, private_desktop
        desktop = resources.enter_context(private_desktop())
        argv[-1:-1] = ['--test-ui=isolated', '--test-desktop=' + desktop]
        env['MMS_TEST_DISABLE_IME'] = '1'
        proc = resources.enter_context(gui_test_host(argv, case, desktop, env, case / 'process.log'))
    else:
        proc = subprocess.Popen(argv, cwd=case, env=env)
    editor = Editor(proc)

    def log():
        return trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''

    report = {'passed': False, 'hostSha256': digest(exe), 'probeSha256': digest(plugin),
              'fixtureSha256': digest(fixture), 'inputSha256': digest(project), 'argv': argv, 'steps': []}
    if generator:
        report['fixtureGeneratorSha256'] = digest(generator)
    if args.private_desktop:
        report['verifiedDesktop'] = proc.actual_desktop
    try:
        main_window = editor.wait(lambda: next((hwnd for hwnd, kind, title in editor.windows()
                                  if kind == 'Polygon Movie Maker' and project.name in title), None), 'ordinary startup')
        editor.api.SetWindowPos(main_window, None, -12000, -12000, 1080, 760, 0x54)
        probe = editor.wait(editor.probe, 'manifestless plugin with evaluation 1.0')
        editor.wait(lambda: 'camera write verified evaluation 1.0 table, required operations and guarded failures' in log(),
                    'full camera API and rejection of short or versioned requests')
        assert 'native DLL discovered without a manifest' in log()
        if args.require_positive_curve_edit:
            editor.wait(lambda: 'camera write project opened' in log() and editor.request(probe, 28),
                        '1.0 reads the authored PMM at a negative playhead')
            if preserve_negative_author:
                assert 'camera positive 1.0 baseline has real negative authors to preserve' in log()
            assert not editor.api.IsWindowEnabled(editor.api.GetDlgItem(main_window, 400))
            editor.wait(lambda: editor.request(probe, 29), 'bad final parent and worker leave both tracks unchanged')
            assert not editor.api.IsWindowEnabled(editor.api.GetDlgItem(main_window, 400))
            editor.wait(lambda: editor.request(probe, 30), 'replace positive sparse tracks and replay unchanged')
            assert digest(project) == report['inputSha256']
            editor.undo_redo(main_window, 400)
            editor.wait(lambda: editor.request(probe, 31), 'ordinary undo restores the original positive author')
            editor.undo_redo(main_window, 401)
            editor.wait(lambda: editor.request(probe, 32), 'ordinary redo restores sparse positive curves and native mirror')
            editor.wait(lambda: editor.request(probe, 34), 'remove author and keep native mirror timing')
            editor.undo_redo(main_window, 400)
            editor.wait(lambda: editor.request(probe, 35), 'undo removing the positive author')
            editor.post(main_window, 0x111, 207)
            editor.wait(lambda: 'camera write project saved' in log() and digest(project) != report['inputSha256'],
                        'ordinary Save replaces the disposable authored PMM')
            new_data = project.read_bytes()
            assert POSITIVE_CAMERA_AUTHOR_RECORD in new_data
            if preserve_negative_author:
                assert SIGNED_CAMERA_AUTHOR_RECORD in new_data
            report['savedSha256'] = digest(project)
            editor.open(main_window, project)
            editor.wait(lambda: log().count('camera write project opened') == 2 and editor.request(probe, 33),
                        'ordinary Open restores positive authored curves while retaining old samples')
            assert digest(project) == report['savedSha256']
            positive_edit = [
                'camera positive 1.0 bad parent tail and worker were rejected without changing the scene',
                'camera positive 1.0 replaced sparse lanes from negative playhead, mirrored keys, and replay was a no-op',
                'camera positive 1.0 one ordinary undo restored original authored and registered keys',
                'camera positive 1.0 ordinary redo restored the edited and mirrored positive curves',
                'camera positive 1.0 removal kept all mirrored keys and restored native sampling',
                'camera positive 1.0 ordinary save and reopen restored edited lanes and left old source frozen',
            ]
            if not all(marker in log() for marker in positive_edit):
                raise RuntimeError('missing positive camera curve edit evidence from the plugin')
            report['positiveCurveEditing'] = positive_edit
            report['preservedNegativeAuthor'] = preserve_negative_author
        elif args.require_curve_parent:
            report['rigSha256'] = digest(case / 'camera-parent-rig.pmx')
            editor.wait(lambda: 'camera write project opened' in log() and editor.request(probe, 21),
                        'real model and unbound camera source through public BIND scene')
            assert not editor.api.IsWindowEnabled(editor.api.GetDlgItem(main_window, 400))
            editor.wait(lambda: editor.request(probe, 22), 'reject unknown bone and stale model lifetime without publishing')
            assert not editor.api.IsWindowEnabled(editor.api.GetDlgItem(main_window, 400))
            editor.wait(lambda: editor.request(probe, 23), 'publish exact parent steps at two real bones')
            assert digest(project) == report['inputSha256']
            editor.undo_redo(main_window, 400)
            editor.wait(lambda: editor.request(probe, 24), 'ordinary undo restores unbound current parents')
            editor.undo_redo(main_window, 401)
            editor.wait(lambda: editor.request(probe, 25), 'ordinary redo restores current bone bindings')
            editor.post(main_window, 0x111, 207)
            editor.wait(lambda: 'camera write project saved' in log() and digest(project) != report['inputSha256'],
                        'ordinary File Save writes updated real model bindings')
            assert SIGNED_CAMERA_AUTHOR_RECORD in project.read_bytes()
            report['savedSha256'] = digest(project)
            editor.open(main_window, project)
            editor.wait(lambda: log().count('camera write project opened') == 2 and editor.request(probe, 26),
                        'ordinary File Open resolves parents against the new scene and preserves old snapshots')
            assert digest(project) == report['savedSha256']
            assert digest(case / 'camera-parent-rig.pmx') == digest(fixture.with_name('camera-parent-rig.pmx')) == report['rigSha256']
            parents = [
                'camera parent 1.0 public BIND IDs agree with evaluation; unknown bone and stale generation left the batch untouched',
                'camera parent 1.0 committed NONE to bone A to bone B to bone A at exact rational boundaries',
                'camera parent 1.0 ordinary undo returned both key parents and hidden samples to NONE',
                'camera parent 1.0 ordinary redo restored both real bone IDs and the stepped parent track',
                'camera parent 1.0 reopened parents match new BIND model and bones; retained samples keep the old lifetime',
            ]
            if args.check_parent_delete:
                editor.delete_parent_model(main_window)
                editor.wait(lambda: editor.request(probe, 27), 'ordinary model deletion releases every current authored parent')
                assert digest(project) == report['savedSha256']
                editor.post(main_window, 0x111, 207)
                editor.wait(lambda: log().count('camera write project saved') == 2 and digest(project) != report['savedSha256'],
                            'ordinary Save commits the disposable project without the deleted model')
                assert SIGNED_CAMERA_AUTHOR_RECORD in project.read_bytes()
                report['deletedModelSha256'] = digest(project)
                parents.append('camera parent 1.0 ordinary model deletion cleared all reachable camera parent points')
            if not all(marker in log() for marker in parents):
                raise RuntimeError('missing real camera parent ABI evidence from the plugin')
            report['negativeCurveParents'] = parents
        elif args.require_curve_edit:
            editor.wait(lambda: 'camera write project opened' in log() and editor.request(probe, 13),
                        '1.0 negotiates and samples the original authored project')
            assert not editor.api.IsWindowEnabled(editor.api.GetDlgItem(main_window, 400))
            editor.wait(lambda: editor.request(probe, 14), 'rejected last article and worker write preserve both authors')
            assert not editor.api.IsWindowEnabled(editor.api.GetDlgItem(main_window, 400))
            editor.wait(lambda: editor.request(probe, 15), 'publish one curve transaction and replay it unchanged')
            assert digest(project) == report['inputSha256']
            editor.undo_redo(main_window, 400)
            editor.wait(lambda: editor.request(probe, 16), 'one ordinary undo brings back the original authors')
            editor.undo_redo(main_window, 401)
            editor.wait(lambda: editor.request(probe, 17), 'ordinary redo brings back the edited author samples')
            editor.wait(lambda: editor.request(probe, 19), 'REMOVE restores linear timing and keeps the destination key')
            editor.undo_redo(main_window, 400)
            editor.wait(lambda: editor.request(probe, 20), 'ordinary undo restores the removed author')
            editor.post(main_window, 0x111, 207)
            editor.wait(lambda: 'camera write project saved' in log() and digest(project) != report['inputSha256'],
                        'ordinary File Save replaces the edited signed authored PMM')
            assert SIGNED_CAMERA_AUTHOR_RECORD in project.read_bytes()
            report['savedSha256'] = digest(project)
            editor.open(main_window, project)
            editor.wait(lambda: log().count('camera write project opened') == 2 and editor.request(probe, 18),
                        'ordinary File Open restores the edited curved samples, with original source still frozen')
            assert digest(project) == report['savedSha256']
            curve_edit = [
                'camera curve 1.0 invalid last article and worker requests preserved both destinations',
                'camera curve 1.0 committed two author articles, kept stale samples readable, and identical replacement was a no-op',
                'camera curve 1.0 one ordinary undo restored both original authors',
                'camera curve 1.0 ordinary redo restored both changed authors',
                'camera curve 1.0 removal restored linear sampling without deleting the registered destination',
                'camera curve 1.0 saved and reopened custom negative curves with retained original samples',
            ]
            if not all(marker in log() for marker in curve_edit):
                raise RuntimeError('missing 1.0 author edit and history evidence from the plugin')
            report['negativeCurveEditing'] = curve_edit
        elif args.require_signed_authored:
            editor.wait(lambda: 'camera write project opened' in log() and editor.request(probe, 11),
                        '1.0 freezes hidden negative lanes before an ordinary registered edit')
            assert digest(project) == report['inputSha256']
            editor.post(main_window, 0x111, 207)
            editor.wait(lambda: 'camera write project saved' in log() and digest(project) != report['inputSha256'],
                        'ordinary File Save replaces the signed authored PMM')
            assert SIGNED_CAMERA_AUTHOR_RECORD in project.read_bytes()
            report['savedSha256'] = digest(project)
            editor.open(main_window, project)
            editor.wait(lambda: log().count('camera write project opened') == 2 and editor.request(probe, 12),
                        'ordinary File Open restores the full signed author and leaves its retained source frozen')
            assert digest(project) == report['savedSha256']
            signed = [
                'camera signed author verified hidden negative lane, exact projection step and independence after live edit',
                'camera signed author restored frozen samples and registered flags after ordinary Save and Open',
            ]
            if not all(marker in log() for marker in signed):
                raise RuntimeError('missing signed camera author persistence evidence from the plugin')
            report['signedAuthoredSampling'] = signed
        elif args.require_authored:
            report['changedFixtureSha256'] = digest(changed_fixture)
            assert report['changedFixtureSha256'] != report['fixtureSha256']
            editor.wait(lambda: 'camera write project opened' in log() and editor.request(probe, 9),
                        '1.0 freezes a genuine PMM camera authoring track')
            editor.open(main_window, changed_project)
            editor.wait(lambda: log().count('camera write project opened') == 2 and editor.request(probe, 10),
                        'changed authored PMM yields a new sample without changing the retained source')
            assert digest(project) == report['inputSha256']
            assert digest(changed_project) == digest(changed_fixture) == report['changedFixtureSha256']
            authored = [
                'camera sample 1.0 verified hidden authored points, step, negative bridge, worker and capture budget',
                'camera sample 1.0 fresh and retained curves diverge only as authored after changed PMM reload',
            ]
            if not all(marker in log() for marker in authored):
                raise RuntimeError('missing evaluation 1.0 authored camera evidence from the plugin')
            report['authoredSampling'] = authored
        else:
            editor.wait(lambda: 'camera write project opened' in log() and editor.request(probe, 1), '1.0 original keys')
            report['steps'].append('1.0 unified table and signed baseline through a manifestless plugin')
            editor.wait(lambda: editor.request(probe, 2), 'malformed ranges and worker call refused')
            assert digest(project) == report['inputSha256']
            report['steps'].append('bad ranges, records and worker call fail without changing keys or revision')
            editor.wait(lambda: editor.request(probe, 3), 'one signed range publication')
            assert digest(project) == report['inputSha256']
            report['steps'].append('add, modify, remove and preserve range exterior with old captures immutable and stale for writes')

            editor.undo_redo(main_window, 400)
            editor.wait(lambda: editor.request(probe, 4), 'ordinary undo restores original signed range')
            editor.undo_redo(main_window, 401)
            editor.wait(lambda: editor.request(probe, 5), 'ordinary redo restores edited signed range')
            report['steps'].extend(('ordinary undo restores all five outcomes', 'ordinary redo restores both negative control matrices'))

            editor.wait(lambda: editor.request(probe, 7), 'empty span removes negative key from a nonzero range')
            editor.undo_redo(main_window, 400)
            editor.wait(lambda: editor.request(probe, 8), 'ordinary undo restores the deleted key and native controls')
            report['steps'].append('empty span deletion of frame -2 and ordinary undo')

            editor.post(main_window, 0x111, 207)
            editor.wait(lambda: 'camera write project saved' in log() and digest(project) != report['inputSha256'], 'ordinary PMM save')
            assert b'org.mikudancestudio.timeline.negative_camera_native.v1' in project.read_bytes()
            report['savedSha256'] = digest(project)
            editor.open(main_window, project)
            editor.wait(lambda: log().count('camera write project opened') == 2 and editor.request(probe, 6),
                        'ordinary PMM reopen reads both negative native control matrices and rejects old generation')
            assert digest(project) == report['savedSha256']
            report['steps'].extend(('ordinary PMM save', 'ordinary reopen reads native control points and retires old generation'))

        editor.post(main_window, 0x10)
        report['exitCode'] = proc.wait(timeout=20)
        assert report['exitCode'] == 0 and 'camera write snapshot released on normal stop' in log()
        assert digest(fixture) == report['fixtureSha256']
        if args.require_sampling:
            sampling = [
                'camera sample 1.0 negotiated and tested on worker; invalid times preserve output',
                'camera sample 1.0 verified signed linear, native curve, cut, exact projection switch and endpoint hold',
                'camera sample 1.0 fresh and old frozen poses survived PMM save/reopen',
            ]
            trace_text = log()
            if not all(marker in trace_text for marker in sampling):
                raise RuntimeError('missing evaluation 1.0 sampling evidence from the plugin')
            report['sampling'] = sampling
        report['passed'] = True
    except Exception as error:
        report['error'] = repr(error)
        report['windows'] = editor.windows()
    finally:
        if not args.private_desktop and proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=10)
        (case / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
        print(json.dumps(report, ensure_ascii=False), flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
