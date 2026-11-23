"""Compare imported model controls with their positions after a full window layout."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import shutil
import sys

from run_model_import_probe import ModelImportEditor, isolated_env, write_rig
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import private_desktop, gui_test_host


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('install', 'probe', 'out'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--entry', choices=('drop', 'window', 'plugin'), default='drop')
    args = parser.parse_args()
    root = args.out.resolve()
    root.mkdir(parents=True)
    for name in ('MikuMikuStudio.exe', 'MMDFacade.dll'):
        shutil.copy2(args.install / name, root)
    folder = root / 'PLUGINS/ModelImportProbe'
    folder.mkdir(parents=True)
    shutil.copy2(args.probe, folder)
    model = root / 'panel.pmx'
    write_rig(model, follower=False, with_physics=False)
    env = dict(isolated_env(root), MMS_TEST_MODEL_A=str(model))
    with private_desktop() as desk, gui_test_host([str(root / 'MikuMikuStudio.exe'),
            '--test-ui=isolated', '--test-desktop=' + desk, '--dx9'], root, desk, env, root / 'process.log') as proc:
        editor = ModelImportEditor(proc)
        main = editor.wait(lambda: next((h for h, cls, _ in editor.windows() if cls == 'Polygon Movie Maker'), None), 'main window')
        probe = editor.wait(editor.probe, 'model import plugin')
        if args.entry == 'window':
            editor.load_model(main, model, 1)
        elif args.entry == 'plugin':
            (root / 'invalid.pmx').write_bytes(b'invalid model')
            editor.verify(probe, 1)
            editor.wait(lambda: editor.verify(probe, 2, allow_pending=True), 'complete native plugin import')
        else:
            editor.verify(probe, 12, lparam=main)
        editor.wait_for_models(main, 1, 'import PMX')
        editor.wait(lambda: editor.send(editor.combo(main, 436), 0x147) == 1, 'select imported PMX')
        def positions():
            result = {}
            for control in (504, 505, 509, 510, 514, 515, 519, 520, 524, 525, 526, 527, 402, 535):
                hwnd = editor.api.GetDlgItem(main, control)
                rect = w.RECT()
                assert hwnd and editor.api.GetWindowRect(hwnd, c.byref(rect))
                result[control] = rect.left
            return result
        before = positions()
        anchor, slider = w.RECT(), w.RECT()
        assert editor.api.GetWindowRect(editor.api.GetDlgItem(main, 503), c.byref(anchor))
        assert editor.api.GetWindowRect(editor.api.GetDlgItem(main, 510), c.byref(slider))
        frame = w.RECT()
        assert editor.api.GetWindowRect(main, c.byref(frame))
        assert editor.api.SetWindowPos(main, None, 0, 0, frame.right-frame.left+1, frame.bottom-frame.top, 0x16)
        editor.send(main, 0)  # Synchronize with the target thread after WM_SIZE.
        after = positions()
        (root/'positions.json').write_text(json.dumps(dict(afterImport=before, afterResize=after,
            boneAnchor=anchor.left, sliderWidth=slider.right-slider.left), indent=2))
        assert 0 < before[510]-anchor.left < 2*(slider.right-slider.left), 'morph controls still in camera-mode positions'
        assert before == after, (before, after)
        editor.undo_redo(main, 400)
        editor.wait_for_models(main, 0, 'undo import')
        camera = positions()
        assert camera[510] != before[510]
        editor.undo_redo(main, 401)
        editor.wait_for_models(main, 1, 'redo import')
        restored = positions()
        assert restored == before
        (root/'positions.json').write_text(json.dumps(dict(entry=args.entry, afterImport=before,
            afterResize=after, afterUndo=camera, afterRedo=restored), indent=2))


if __name__ == '__main__':
    main()
