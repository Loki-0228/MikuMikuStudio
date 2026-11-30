"""Read the reference-header view flags across real editing commands on a private desktop."""
import argparse
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time

from run_camera_motion_write_probe import digest, isolated_env
from run_mmdfacade_candidates import modules
from run_model_import_probe import ModelImportEditor

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mme_display_fixtures import fixture
from private_ui_desktop import gui_test_host, private_desktop


VIEW_FLAG_PROBE = 0x851c
FALSE_REPLY = 0x740
# (UI command, reference-header field), in order of the native snapshot bits.
FLAGS = (
    (221, 'ground_shadow_enabled'),
    (214, 'character_transparency'),
    (247, 'camera_light_tracking'),
    (414, 'play_from_current_frame'),
    (254, 'ground_shadow_transparency'),
    (279, 'self_shadow_enabled'),
    (282, 'black_background'),
    (283, 'character_hidden'),
    (284, 'menu_11c_flag'),
    (285, 'menu_11d_flag'),
    (287, 'show_wireframe'),
)


def check_flags(editor, main, native, report):
    api = editor.api
    menu = api.GetMenu(main)
    for bit, (command, name) in enumerate(FLAGS):
        button = api.GetDlgItem(main, command) if command == 414 else None
        if command == 414 and not (button and api.IsWindowEnabled(button)):
            raise RuntimeError('The play-from-current-frame checkbox is unavailable')
        samples = report[name] = []
        for stage in ('initial', 'toggled', 'restored'):
            if stage != 'initial':
                if button:
                    editor.send(button, 0xf5)  # BM_CLICK on the real autocheckbox
                else:
                    editor.send(main, 0x111, command)
            if button:
                ui = editor.send(button, 0xf0)  # BM_GETCHECK
            else:
                item = api.GetMenuState(menu, command, 0)
                if item == 0xffffffff or item & 3:
                    raise RuntimeError(f'{name}: missing or disabled menu command {command}')
                ui = int(bool(item & 8))
            reply = editor.send(main, VIEW_FLAG_PROBE, command)
            value = reply - FALSE_REPLY
            samples.append({'stage': stage, 'ui': ui, 'getter': value})
            expected = samples[0]['ui'] ^ int(stage == 'toggled')
            if ui != expected or value != expected:
                raise AssertionError(f'{name}: expected {expected}, UI {ui}, getter reply {reply:#x} at {stage}')
            if native:
                flags = editor.send(native, 0x8069, 25)
                if flags < 0:
                    raise AssertionError(f'{name}: native viewport snapshot failed with {flags} at {stage}')
                samples[-1]['nativeMask'] = flags
                if ((flags >> bit) & 1) != expected:
                    raise AssertionError(f'{name}: native mask {flags:#x} disagrees with UI {ui} at {stage}')


def units(path):
    return len(str(path).encode('utf-16-le')) // 2


def cached_observer(root, name):
    return list((root / 'cache/plugins/legacy_mmdplugin').glob('*/*/' + name))


def run(release, output, mme, native_probe, cache_entry_length=None, reopen=False):
    output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='vf-', dir=output)).resolve()
    fixture_name = 'legacy_scene_dispatch_fixture.dll'
    observer_name = fixture_name if cache_entry_length else 'view.dll'
    if cache_entry_length:
        # Automatic package ID = auto.legacy. + 16 hex digits, content key = SHA-256.
        shape = root / 'cache/plugins/legacy_mmdplugin' / ('auto.legacy.' + '0' * 16) / ('0' * 64) / observer_name
        padding = cache_entry_length - units(shape)
        if padding:
            if not 2 <= padding <= 256:
                raise ValueError(f'Choose a shorter --out or adjust --cache-entry-length (base {units(shape)})')
            root /= 'p' * (padding - 1)
            root.mkdir()
    print(root, flush=True)
    exe = Path(shutil.copy2(release / 'MikuMikuStudio.exe', root))
    facade = Path(shutil.copy2(release / 'MMDFacade.dll', root))
    package = root / 'PLUGINS/LEGACY/view-flags'
    package.mkdir(parents=True)
    observer = Path(shutil.copy2(release / fixture_name, package / observer_name))
    dependency = Path(shutil.copy2(release / 'native_auto_dependency.dll', package))
    if mme:
        mme_folder = package.parent / 'mme'
        mme_folder.mkdir()
        shutil.copy2(mme, mme_folder / 'MMEffect.dll')
    (root / 'data').mkdir()
    model = root / 'model.pmx'
    model.write_bytes(fixture())
    report = {'passed': False, 'exeSha256': digest(exe), 'facadeSha256': digest(facade),
              'observerSha256': digest(observer), 'flags': {}}
    if mme:
        report['mmeSha256'] = digest(mme)
    if native_probe:
        native_package = root / 'PLUGINS/ModelImportProbe'
        native_package.mkdir()
        report['nativeProbeSha256'] = digest(Path(shutil.copy2(native_probe, native_package)))
    def launch(run, trace, process_log):
        env = dict(isolated_env(root), MMS_TEST_ORDINARY_GETTER='1', MMS_TEST_DISABLE_IME='1',
                   MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
        run['cachePresentAtStart'] = bool(cached_observer(root, observer_name))
        with private_desktop() as desktop:
            args = [str(exe), '--test-ui=isolated', '--test-desktop=' + desktop, '--dx9', str(model)]
            with gui_test_host(args, root, desktop, env, process_log) as process:
                run.update(pid=process.pid, desktop=process.actual_desktop)
                editor = ModelImportEditor(process)
                main = editor.wait(lambda: next((h for h, cls, _ in editor.windows()
                                   if cls == 'Polygon Movie Maker'), None),
                                   'ordinary editor')
                editor.wait(lambda: editor.api.GetDlgItem(main, 436), 'model selector initialized')
                editor.wait_for_models(main, 1, 'single PMX loaded')
                def ready():
                    lines = trace.read_text(errors='replace').splitlines() if trace.exists() else []
                    for line in lines:
                        if 'LEGACY_MMD startup failed:' in line:
                            raise RuntimeError(line)
                    return editor.api.IsWindowVisible(main) and editor.api.IsWindowEnabled(main)
                editor.wait(ready, 'editor accepts input')
                editor.wait(lambda: editor.send(main, VIEW_FLAG_PROBE, 282) in (FALSE_REPLY, FALSE_REPLY + 1),
                            'manifestless ABI 3 getter')
                native = editor.wait(editor.probe, 'manifestless native plugin') if native_probe else None
                check_flags(editor, main, native, run['flags'])
                cached, = cached_observer(root, observer_name)
                loaded = [Path(path) for path in modules(process.handle)]
                expected_files = [cached, dependency]
                if mme:
                    cached_mme, = (root / 'cache/plugins/legacy_mme').glob('*/MMEffect.dll')
                    expected_files.append(cached_mme)
                for source in expected_files:
                    matches = [path for path in loaded if path.name.lower() == source.name.lower()]
                    if len(matches) != 1 or not matches[0].samefile(source):
                        raise RuntimeError(f'Expected {source} but found {matches}')
                    run.setdefault('loadedFiles', {})[source.name] = {
                        'observedPath': str(matches[0]), 'expectedPath': str(source),
                        'pathUtf16Units': units(source), 'sha256': digest(source)}
                if cache_entry_length and units(cached) != cache_entry_length:
                    raise RuntimeError(f'Expected {cache_entry_length} UTF-16 units at {cached}')
                if mme:
                    if 'org.mikumikustudio.legacy.mme loaded from' not in trace.read_text(errors='replace'):
                        raise AssertionError('the supplied MME did not start')
                editor.post(main, 0x10)
                def closing():
                    for hwnd, cls, title in editor.windows():
                        if cls == '#32770' and title in ('終了', 'Quit', '退出') and editor.api.IsWindowVisible(hwnd):
                            editor.post(hwnd, 0x111, 1)
                    return process.poll() is not None
                deadline = time.monotonic() + 30
                while not closing() and time.monotonic() < deadline:
                    time.sleep(.1)
                if process.poll() != 0:
                    raise RuntimeError(f'ordinary editor did not exit normally: {process.poll()}')
                run['exitCode'] = process.returncode
    try:
        launch(report, root / 'host.log', root / 'process.log')
        if report['cachePresentAtStart']:
            raise RuntimeError('First launch unexpectedly used a pre-existing cache')
        if reopen:
            second = report['reopen'] = {'flags': {}}
            launch(second, root / 'reopen.log', root / 'reopen-process.log')
            if not second['cachePresentAtStart'] or second['loadedFiles'] != report['loadedFiles']:
                raise RuntimeError('Second launch did not reuse the same verified cache')
        report['passed'] = True
    except Exception as error:
        report['error'] = str(error)
        report['cachedEntries'] = [{'path': str(p), 'pathUtf16Units': units(p),
                                    'sha256': digest(p)} for p in cached_observer(root, observer_name)]
        raise
    finally:
        (root / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--mme', type=Path, help='Optional original MMEffect.dll for a co-loaded run')
    parser.add_argument('--native-probe', type=Path, help='Optional model_import_host_probe.dll')
    parser.add_argument('--cache-entry-length', type=int,
                        help='Use the original fixture DLL name and size its cache path in UTF-16 units')
    parser.add_argument('--reopen', action='store_true', help='Also restart from the same installed cache')
    args = parser.parse_args()
    run(args.release.resolve(), args.out.resolve(), args.mme, args.native_probe, args.cache_entry_length, args.reopen)
