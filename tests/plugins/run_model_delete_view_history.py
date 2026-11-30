"""Compare the rendered PMX before deletion and after undo in a production DX12 host."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time

import numpy as np
from PIL import Image

from run_camera_motion_write_probe import digest, isolated_env
from run_model_import_probe import ModelImportEditor

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from blackout_model_mutation_probe import (GetDC, ReleaseDC, CreateCompatibleDC, DeleteDC,
    _BITMAPINFO, CreateDIBSection, SelectObject, DeleteObject, GetClientRect, GdiFlush)
from mme_display_fixtures import fixture
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name


def scene_pixels(editor, main):
    rect = w.RECT()
    if not GetClientRect(main, c.byref(rect)):
        raise OSError('Cannot determine the editor client area')
    width, height = rect.right, rect.bottom
    info = _BITMAPINFO()
    info.bmiHeader.biSize = c.sizeof(info.bmiHeader)
    info.bmiHeader.biWidth = width
    info.bmiHeader.biHeight = -height
    info.bmiHeader.biPlanes = 1
    info.bmiHeader.biBitCount = 32
    address = c.c_void_p()
    src = GetDC(main)
    dc = CreateCompatibleDC(src)
    bitmap = CreateDIBSection(dc, c.byref(info), 0, c.byref(address), None, 0)
    previous = SelectObject(dc, bitmap) if bitmap else None
    try:
        if not previous or not address.value:
            raise OSError('Cannot allocate the screenshot bitmap')
        editor.api.PrintWindow.argtypes = [w.HWND, w.HDC, w.UINT]
        if not editor.api.PrintWindow(main, dc, 3):  # Client area including composed child windows.
            raise OSError('PrintWindow failed')
        GdiFlush()
        buffer = (c.c_uint8 * (width * height * 4)).from_address(address.value)
        pixels = np.ctypeslib.as_array(buffer).reshape(height, width, 4)
        # Omit the timeline, bottom controls, HUD, and edges of the viewport.
        return pixels[int(height*.23):int(height*.61), int(width*.40):int(width*.90), 2::-1].copy()
    finally:
        if previous:
            SelectObject(dc, previous)
        if bitmap:
            DeleteObject(bitmap)
        if dc:
            DeleteDC(dc)
        if src:
            ReleaseDC(main, src)


def model_mask(pixels):
    red, green, blue = pixels.astype(np.int16).transpose(2, 0, 1)
    return (blue > 150) & (blue > red + 70) & (blue > green + 70)


def view_fields(editor, main):
    values = []
    for control in range(0x220, 0x227):
        field = editor.api.GetDlgItem(main, control)
        if not field:
            raise RuntimeError(f'View field {control} missing')
        text = c.create_unicode_buffer(80)
        editor.send(field, 0x000d, len(text), c.addressof(text))  # WM_GETTEXT
        values.append(text.value)
    return values


def verify(editor, main, work, rows):
    images = {}
    combo = editor.combo(main, 436)

    def sample(name, row, compare=None):
        frame = scene_pixels(editor, main)
        mask = model_mask(frame)
        y, x = np.nonzero(mask)
        image = Image.fromarray(frame)
        image.save(work / (name + '.png'))
        record = rows[name] = {
            'modelCount': editor.model_count(main), 'selectedRow': editor.send(combo, 0x147),
            'panel': 'camera' if row == 0 else 'bone', 'bottomViewFields': view_fields(editor, main),
            'samplePixels': int(mask.size), 'modelPixels': int(mask.sum()),
            'modelBounds': [int(x.min()), int(y.min()), int(x.max()), int(y.max())] if x.size else None,
            'modelCentroid': [float(x.mean()), float(y.mean())] if x.size else None,
        }
        if record['selectedRow'] != row or record['modelCount'] != row:
            raise RuntimeError(f'{name}: unexpected model selection or membership: {record}')
        if compare:
            reference = images[compare]
            record.update(comparedTo=compare,
                          changedPixels=int(np.any(frame != reference, axis=2).sum()),
                          changedModelPixels=int((mask != model_mask(reference)).sum()))
        images[name] = frame

    editor.wait_for_models(main, 1, 'initial ordinary PMX import')
    editor.wait(lambda: editor.api.IsWindowEnabled(main), 'enabled model editor')
    time.sleep(1)
    sample('before', 1)
    if rows['before']['modelPixels'] < 1000:
        raise RuntimeError('The blue PMX triangle was not visible in the initial capture')
    for button, name in [(2, 'cancel'), (1, 'confirm')]:
        editor.post(editor.api.GetDlgItem(main, 437), 0x00f5)
        titles = ('モデル削除', 'Delete model', '删除模型')
        dialog = editor.wait(lambda: next((h for h, cls, title in editor.windows()
                             if cls == '#32770' and title in titles and editor.api.IsWindowVisible(h)), 0),
                             'delete confirmation')
        if editor.api.IsWindowEnabled(main):
            raise RuntimeError('Model deletion confirmation did not disable its owner')
        time.sleep(.35)
        sample(name + '-prompt', 1, 'before')
        editor.post(editor.api.GetDlgItem(dialog, button), 0x00f5)
        editor.wait(lambda: not editor.api.IsWindow(dialog) and editor.api.IsWindowEnabled(main),
                    'confirmation closed')
        editor.wait_for_models(main, int(button == 2), 'model membership after ' + name)
        time.sleep(.5)
        if button == 2:
            sample('cancelled', 1, 'before')
        else:
            sample('deleted', 0)
    for name, command, row, reference in [('undo', 400, 1, 'before'), ('redo', 401, 0, 'deleted'),
                                         ('undo-again', 400, 1, 'before')]:
        editor.undo_redo(main, command)
        editor.wait_for_models(main, row, name + ' model membership')
        time.sleep(.5)
        sample(name, row, reference)


def run(release, output):
    output.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix='delete-view-', dir=output))
    print(work, flush=True)
    exe = Path(shutil.copy2(release / 'MikuMikuStudio.exe', work))
    shutil.copy2(release / 'MMDFacade.dll', work)
    (work / 'data').mkdir()
    model = work / 'triangle.pmx'
    model.write_bytes(fixture(material_color=(0, 0, 1)))
    trace = work / 'trace.log'
    env = dict(isolated_env(work), MMS_TEST_DISABLE_IME='1', MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    report = {'passed': False, 'exeSha256': digest(exe), 'pmxSha256': digest(model), 'captures': {}}
    try:
        with private_desktop() as desk, gui_test_host(
            [str(exe), '--test-ui=isolated', '--test-desktop=' + desk, '--dx12', str(model)],
            work, desk, env, work / 'host.log') as child:
            if desk != child.actual_desktop or thread_desktop_name() != desk:
                raise RuntimeError('Host and test driver must use the same private desktop')
            report.update(pid=child.pid, desktop=desk)
            editor = ModelImportEditor(child)
            main = editor.wait(lambda: next((h for h, cls, _ in editor.windows()
                               if cls == 'Polygon Movie Maker'), 0), 'main window')
            def presented():
                # A command-line PMX can open its information dialog before the first frame.
                if editor.dismiss_model_information():
                    return False
                return trace.is_file() and b'DX12 viewport presented first frame' in trace.read_bytes()

            editor.wait(presented, 'first native DX12 presentation', timeout=120)
            editor.wait(lambda: editor.api.GetDlgItem(main, 436), 'model selector initialized')
            verify(editor, main, work, report['captures'])
            editor.post(main, 0x0010)
            close_started = time.monotonic()
            until = close_started + 120
            while child.poll() is None and time.monotonic() < until:
                for h, cls, title in editor.windows():
                    if cls == '#32770' and title in ('終了', 'Quit', '退出') and editor.api.IsWindowVisible(h):
                        editor.post(h, 0x0111, 1)
                time.sleep(.1)
            report['closeSeconds'] = round(time.monotonic() - close_started, 3)
            report['exitCode'] = child.poll()
            if child.poll() != 0:
                raise RuntimeError(f'Host did not close normally: {child.poll()}')
        adapters = [s for s in trace.read_text(errors='replace').splitlines()
                    if 'DX12 viewport generation=' in s and 'adapter=' in s]
        report['dx12Viewport'] = adapters
        if not adapters:
            raise RuntimeError('The native DX12 viewport did not report its adapter')
        samples = report['captures']
        failures = []
        for name in ('cancel-prompt', 'confirm-prompt', 'cancelled'):
            if samples[name]['changedPixels']:
                failures.append(name + ': scene changed')
        if samples['deleted']['modelPixels'] or samples['redo']['modelPixels']:
            failures.append('deleted PMX triangle still visible')
        for name in ('undo', 'redo', 'undo-again'):
            row = samples[name]
            if row['changedPixels'] or row['bottomViewFields'] != samples[row['comparedTo']]['bottomViewFields']:
                failures.append(f"{name}: {row['changedPixels']} scene pixels changed or panel values differ")
        if failures:
            raise AssertionError(', '.join(failures))
        report['passed'] = True
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        (work / 'summary.json').write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
        print(work / 'summary.json', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--release', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    run(args.release.resolve(), args.out.resolve())
