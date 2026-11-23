"""Check PMD companion labels in a native plugin and the original MMEffect editor."""
import argparse
import ctypes as c
import json
from pathlib import Path
import shutil
import sys

from run_camera_motion_write_probe import digest, isolated_env
from run_geometry_probe import pmd
from run_model_import_probe import ModelImportEditor
from run_project_sync_probe import private_desktop, gui_test_host


def mme_rows(editor, main, probe):
    editor.post(main, 0x111, 40005)

    def expand():
        for window, _, _ in editor.windows():
            if window == main or not editor.api.IsWindowVisible(window):
                continue
            lists = []
            @editor.callback
            def child(hwnd, unused):
                if editor.classname(hwnd) == 'SysListView32' and editor.api.IsWindowVisible(hwnd):
                    lists.append(hwnd)
                return True
            editor.api.EnumChildWindows(window, child, 0)
            for hwnd in lists:
                if editor.verify(probe, 14, allow_pending=True, lparam=hwnd):
                    return window, hwnd
    dialog, control = editor.wait(expand, 'expand model in the original MMEffect assignment window')
    editor.wait(lambda: editor.verify(probe, 15, allow_pending=True, lparam=control),
                'first and third material captions in the real MMEffect list')
    editor.post(dialog, 0x111, 40011)
    editor.wait(lambda: not editor.api.IsWindowVisible(dialog), 'close MMEffect editor')


def run(args):
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    exe = Path(shutil.copy2(args.exe, root / 'MikuMikuStudio.exe'))
    facade = Path(shutil.copy2(args.facade, root / 'MMDFacade.dll'))
    package = root / 'PLUGINS/ModelImportProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package))
    if args.mme:
        mme_dir = root / 'PLUGINS/LEGACY/mme'
        mme_dir.mkdir(parents=True)
        shutil.copy2(args.mme, mme_dir / 'MMEffect.dll')
        (mme_dir / 'MMEffect.ini').write_text('[System]\nSkipValidation=true\nEMMAutoSave=false\n', encoding='ascii')
    (root / 'data').mkdir()
    (root / 'data/settings.json').write_text(json.dumps({'schemaVersion': 1, 'sections': {
        'history': {'steps': 32, 'memoryMiB': 256}, 'language': {'autoTranslate': 0}}}), encoding='utf-8')
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from pmd_selection_fixtures import make_fixture
    assets = root / '模型'
    make_fixture(assets, 255, [''] * 10)
    model = assets / 'fixture.pmd'
    model.write_bytes(pmd(material_index_counts=(3, 0, 3)))
    project = root / 'captions.pmm'
    text = model.with_suffix('.txt')
    ansi = next(ch for ch in '骨éЖA' if ch.encode('mbcs', errors='replace').decode('mbcs') == ch)
    rows = ('衣装_😀', '髪_青')
    replacement = (ansi + '_Body', 'Ribbon')
    report = dict(host=digest(exe), facade=digest(facade), plugin=digest(plugin), mme=digest(args.mme) if args.mme else None,
                  ansiCodePage=c.windll.kernel32.GetACP(), cases=[])
    with private_desktop() as desktop:
        for stage in ('import', 'reopen', 'malformed', 'missing'):
            first, last = rows if stage == 'import' else replacement if stage == 'reopen' else ('', '')
            if stage == 'import':
                text.write_bytes(('\ufeff' + first + '\r\n\r' + last + '\nunused').encode('utf-8'))
            elif stage == 'malformed':
                text.write_bytes(b'\xef\xbb\xbfdiscard\r\n\r\n\xff')
            elif stage == 'missing':
                text.unlink()
            env = dict(isolated_env(root), MMS_TEST_PMD_FIRST=first, MMS_TEST_PMD_LAST=last,
                       MIKUMIKUSTUDIO_TRACE_FILE=str(root / f'{stage}-host.log'))
            if args.mme:
                env['MMS_TEST_PMD_MME'] = '1'
            else:
                env.pop('MMS_TEST_PMD_MME', None)
            command = [str(exe), '--test-ui=isolated', '--test-desktop=' + desktop, '--dx9']
            if stage != 'import':
                command.append(str(project))
            with gui_test_host(command, root, desktop, env, root / f'{stage}.log') as process:
                editor = ModelImportEditor(process)
                main = editor.wait(lambda: next((h for h, cls, _ in editor.windows()
                    if cls == 'Polygon Movie Maker' and editor.api.IsWindowVisible(h)), None), 'MMS ready')
                probe = editor.wait(editor.probe, 'native scene plugin loaded')
                if stage == 'import':
                    editor.load_model(main, model, 1)
                else:
                    editor.wait_for_models(main, 1, 'reopen PMM with source model')
                def verify():
                    return editor.verify(probe, 13, allow_pending=True)
                editor.wait(verify, f'{stage} native snapshot, live labels and Facade')
                if stage == 'import':
                    # Replay the retained object after changing the companion on disk.
                    text.write_bytes((replacement[0] + '\n\n' + replacement[1]).encode('mbcs'))
                    if args.mme:
                        mme_rows(editor, main, probe)
                    else:
                        # The host enables prepared model import history on the native path.
                        editor.undo_redo(main, 400)
                        editor.wait_for_models(main, 0, 'undo PMD import')
                        editor.undo_redo(main, 401)
                        editor.wait_for_models(main, 1, 'redo PMD import')
                        editor.wait(verify, 'retained labels after redo')
                    editor.save_as(main, project)
                    editor.wait(lambda: 'captions.pmm' in dict((h,t) for h,_,t in editor.windows()).get(main, ''),
                                'PMM publish and window title')
                elif stage == 'reopen' and args.mme:
                    mme_rows(editor, main, probe)
                editor.post(main, 0x10)
                if process.wait(90) != 0:
                    raise RuntimeError('MMS failed to exit normally')
            case = dict(stage=stage, expected=[first, '', last], importHistory=not args.mme and stage == 'import')
            if args.mme and stage in ('import', 'reopen'):
                trace = (root / f'{stage}-host.log').read_text(encoding='utf-8')
                marker = 'MMEffect subset row: '
                case['mmeRows'] = [line.split(marker, 1)[1] for line in trace.splitlines() if marker in line]
                assert len(case['mmeRows']) == 3, case
            report['cases'].append(case)
            print(stage, 'passed', flush=True)
    (root / 'verification.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('exe', 'facade', 'probe', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--mme', type=Path, help='Original MMEffect 0.37 x64 DLL for the Facade and editor checks')
    run(parser.parse_args())
