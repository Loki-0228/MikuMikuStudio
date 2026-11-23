"""Verify ABI 4 reset dimensions when the editor grows its backbuffer for a still."""
import argparse
import ctypes as c
import json
from pathlib import Path
import re
import shutil
import struct
import sys

from run_model_import_probe import ModelImportEditor, isolated_env
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import private_desktop, gui_test_host


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('install', 'data', 'mme', 'observer', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True)
    for file in ('MikuMikuStudio.exe', 'MMDFacade.dll'):
        shutil.copy2(args.install / file, root)
    shutil.copytree(args.data, root / 'data')
    for dll, package in ((args.mme, 'mme'), (args.observer, 'observer')):
        folder = root / 'PLUGINS/LEGACY' / package
        folder.mkdir(parents=True)
        shutil.copy2(dll, folder)
    trace, callbacks = root/'host.log', root/'observer.log'
    env = dict(isolated_env(root), MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_EFFECT_FIXTURE_TRACE=str(callbacks))
    with private_desktop() as desk, gui_test_host([str(root/'MikuMikuStudio.exe'), '--dx9', '--test-ui=isolated',
            '--test-desktop=' + desk], root, desk, env, root/'process.log') as process:
        editor = ModelImportEditor(process)
        window = editor.wait(lambda: next((h for h, cls, _ in editor.windows() if cls == 'Polygon Movie Maker'), None), 'editor')
        def set_text(hwnd, text):
            value = c.create_unicode_buffer(str(text))
            assert editor.send(hwnd, 0xc, 0, c.addressof(value))
        def resets():
            return re.findall(r'DEVICE_RESET size=(\d+)x(\d+) hr=0x00000000', trace.read_text(errors='replace'))
        editor.post(window, 0x111, 290)
        initial = editor.wait(lambda: resets() or None, 'initial device reset')[-1]
        width, height = int(initial[0]) + 16, int(initial[1]) + 16
        editor.post(window, 0x111, 212)
        dialog = editor.wait(lambda: next((h for h, cls, _ in editor.windows() if cls == '#32770' and
                             editor.api.GetDlgItem(h, 621) and editor.api.GetDlgItem(h, 622)), None), 'screen size')
        for control, val in ((621,width),(622,height)):
            set_text(editor.api.GetDlgItem(dialog, control), val)
        editor.post(dialog, 0x111, 1)
        editor.wait(lambda: not editor.api.IsWindow(dialog), 'confirm screen size')
        path = root/'expanded.bmp'
        editor.post(window, 0x111, 276)
        edit, button = editor.wait(editor.file_dialog, 'save still')
        set_text(edit, path)
        editor.post(button, 0xf5)
        editor.wait(lambda: path.exists() and path.stat().st_size > 54, 'written bitmap', timeout=60)
        bitmap = path.read_bytes()
        assert bitmap[:2] == b'BM' and struct.unpack_from('<I', bitmap, 2)[0] == len(bitmap)
        actual = struct.unpack_from('<ii', bitmap, 18)
        assert (actual[0], abs(actual[1])) == (width,height), actual
        editor.wait(lambda: len(resets()) >= 3, 'restore editor device')
        observed = resets()
        assert observed[-3:] == [initial, (str(width),str(height)), initial], observed
        rows = [line.split('\t') for line in callbacks.read_text(encoding='utf8').splitlines() if line.startswith(('1100\t','1101\t'))]
        assert [(r[0],r[1],r[3]) for r in rows[-6:]] == [(phase,'00000000','x'.join(size)) for size in observed[-3:] for phase in ('1100','1101')], rows
        log = trace.read_text(errors='replace')
        assert 'org.mikumikustudio.legacy.mme loaded from' in log
        mme_resets = re.findall(r'LEGACY_MME OnLostDevice/Reset/OnResetDevice device=0x00000000 effect=0x00000000\s+'
                                r'[^\n]*?DEVICE_RESET size=(\d+)x(\d+) hr=0x00000000', log)
        assert mme_resets[-2:] == observed[-2:], mme_resets
        (root/'verification.json').write_text(json.dumps(dict(hostSizes=observed, legacyCallbacks=rows,
            mmeResets=mme_resets, bitmap=actual),indent=2))


if __name__ == '__main__':
    main()
