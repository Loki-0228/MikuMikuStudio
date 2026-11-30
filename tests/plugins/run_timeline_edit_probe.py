"""Exercise range selection and redraw via the ordinary Win32 timeline controls."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import shutil
import struct
import tempfile
import time

import numpy as np
from PIL import Image

from run_camera_motion_write_probe import digest, isolated_env
from run_model_import_probe import ModelImportEditor
from run_signed_scene_probe import write_rig
from private_ui_desktop import gui_test_host, private_desktop
from blackout_model_mutation_probe import (
    CreateCompatibleDC, CreateDIBSection, DeleteDC, DeleteObject, GetClientRect, GetDC,
    GdiFlush, ReleaseDC, SelectObject, _BITMAPINFO,
)


NATIVE_NAME = '\u307e\u3070\u305f\u304d\u8868\u60c5\u8abf\u6574\u30c6\u30b9\u30c8\u9577\u3044\u540d\u524d'


def pmx_text(value):
    encoded = value.encode('utf-16le')
    return struct.pack('<I', len(encoded)) + encoded


def make_model(path):
    write_rig(path)
    data = path.read_bytes()
    data = data.replace(pmx_text('VertexOffset') * 2 + b'\x01',
                        pmx_text(NATIVE_NAME) + pmx_text('Long localized blink') + b'\x02')
    # The existing rig has a single bone display group. Add a facial group
    # that exposes the localized morph in the timeline scope combo.
    group = pmx_text('Bones') * 2
    start = data.index(group)
    data = (data[:start-4] + struct.pack('<I', 2) + group
            + struct.pack('<Bi4B', 0, 2, 0, 0, 0, 1)
            + pmx_text('Facial') * 2 + struct.pack('<Bi2Bii', 1, 1, 1, 0, 0, 0))
    path.write_bytes(data)


def capture(editor, main, path):
    rect = w.RECT()
    if not GetClientRect(main, c.byref(rect)):
        raise RuntimeError('Could not read the MMS client size')
    info = _BITMAPINFO()
    info.bmiHeader.biSize = c.sizeof(info.bmiHeader)
    info.bmiHeader.biWidth, info.bmiHeader.biHeight = rect.right, -rect.bottom
    info.bmiHeader.biPlanes = 1
    info.bmiHeader.biBitCount = 32
    address = c.c_void_p()
    src = GetDC(main)
    dc = CreateCompatibleDC(src)
    bitmap = CreateDIBSection(dc, c.byref(info), 0, c.byref(address), None, 0)
    previous = SelectObject(dc, bitmap) if bitmap else None
    try:
        editor.api.PrintWindow.argtypes = [w.HWND, w.HDC, w.UINT]
        if not previous or not address.value or not editor.api.PrintWindow(main, dc, 3):
            raise RuntimeError('Could not capture the editor')
        GdiFlush()
        buffer = (c.c_uint8 * (rect.right * rect.bottom * 4)).from_address(address.value)
        pixels = np.ctypeslib.as_array(buffer).reshape(rect.bottom, rect.right, 4)
        # Crop the timeline grid. Exclude the frame edit, scope controls, and viewport.
        result = pixels[145:350, 101:274, 2::-1].copy()
        Image.fromarray(result).save(path)
        return result
    finally:
        if previous:
            SelectObject(dc, previous)
        if bitmap:
            DeleteObject(bitmap)
        if dc:
            DeleteDC(dc)
        if src:
            ReleaseDC(main, src)


def run(args, case, report):
    executable = Path(shutil.copy2(args.install / 'MikuMikuStudio.exe', case))
    shutil.copy2(args.install / 'MMDFacade.dll', case)
    report['hostSha256'] = digest(executable)
    model = case / 'timeline.pmx'
    make_model(model)
    env = dict(isolated_env(case), MMS_TEST_DISABLE_IME='1')
    if args.trace_backend and args.renderer == 'dx12':
        env['MIKUMIKUSTUDIO_TRACE_FILE'] = str(case / 'backend.log')
    settings = case / 'data'
    settings.mkdir(exist_ok=True)
    (settings / 'settings.json').write_text(json.dumps({'schemaVersion': 1, 'sections': {
        'autosave': {'enabled': False}}}), encoding='utf-8')
    with private_desktop() as desk, gui_test_host(
            [str(executable), '--test-ui=isolated', '--test-desktop=' + desk,
             '--' + args.renderer, str(model)], case, desk, env, case / 'host.log') as proc:
        editor = ModelImportEditor(proc)
        main = editor.wait(lambda: next((h for h, kind, _ in editor.windows()
                                        if kind == 'Polygon Movie Maker'), None), 'MMS main window')
        editor.wait(lambda: editor.api.GetDlgItem(main, 436), 'model selector')
        editor.wait_for_models(main, 1, 'PMX loaded')
        editor.wait(lambda: editor.api.IsWindowEnabled(main), 'model editor ready')
        editor.choose(main, 436, 1)

        def control(number):
            hwnd = editor.api.GetDlgItem(main, number)
            if not hwnd:
                raise RuntimeError(f'Missing control {number}')
            return hwnd

        def command(number):
            start = time.perf_counter()
            editor.send(main, 0x111, number, control(number))
            return 1000 * (time.perf_counter() - start)

        def set_text(number, value):
            text = c.create_unicode_buffer(str(value))
            editor.send(control(number), 0x0c, 0, c.addressof(text))

        def seek(frame):
            set_text(417, frame)
            editor.send(control(417), 0x100, 13)

        def require_frame(frame):
            text = c.create_unicode_buffer(32)
            editor.send(control(417), 0x0d, len(text), c.addressof(text))
            if text.value.strip() != str(frame):
                raise AssertionError(f'Frame field showed {text.value!r}, expected {frame}')

        def shot(name):
            return capture(editor, main, case / (name + '.png'))

        def diff(a, b):
            return int(np.any(a != b, axis=2).sum())

        named = ('Long localized blink', NATIVE_NAME)
        eye = list(editor.combo_items(control(509)))
        scope = list(editor.combo_items(control(434)))
        report['eyeChoices'], report['scopeChoices'] = eye, scope
        eye_index = next((i for i, name in enumerate(eye) if name in named), None)
        scope_index = next((i for i, name in enumerate(scope) if name in named), None)
        if eye_index is None or scope_index is None:
            raise RuntimeError('Expected the same facial target in registration and range selection')
        editor.choose(main, 509, eye_index)
        seek(1)
        cycles = report['registerAndStepMs'] = []
        for _ in range(args.cycles):
            cycles.append([command(524), command(419)])
        require_frame(args.cycles + 1)
        seek(1)
        editor.choose(main, 434, 0)
        set_text(425, 1000)
        set_text(426, 1001)
        command(415)
        original = shot('unselected')
        editor.choose(main, 434, scope_index)
        set_text(425, 3)
        set_text(426, 7)
        command(415)
        selected = shot('named-range')
        report['rangeChangedPixels'] = diff(original, selected)
        if args.expect_bugs and not report['rangeChangedPixels']:
            editor.choose(main, 434, 0)
            command(415)
            selected = shot('selected-via-all-frames')
        command(423)
        deleted = shot('just-deleted')
        require_frame(1)
        seek(1)
        repainted = shot('after-frame-refresh')
        report['deleteChangedPixels'] = diff(selected, deleted)
        report['staleDeletePixels'] = diff(deleted, repainted)
        command(400)
        undone = shot('undo')
        seek(1)
        undo_repainted = shot('undo-after-frame-refresh')
        report['undoChangedPixels'] = diff(repainted, undone)
        report['staleUndoPixels'] = diff(undone, undo_repainted)
        if not args.expect_bugs:
            command(401)
            require_frame(1)
            redone = shot('redo')
            report['redoMatchesDeletion'] = not diff(redone, deleted)
        editor.post(main, 0x10)
        deadline = time.monotonic() + 120
        while proc.poll() is None and time.monotonic() < deadline:
            for hwnd, kind, title in editor.windows():
                if kind == '#32770' and title in ('終了', 'Quit', '退出') and editor.api.IsWindowVisible(hwnd):
                    editor.post(hwnd, 0x111, 1)
            time.sleep(.1)
        report['hostExitCode'] = proc.poll()
        if report['hostExitCode'] != 0:
            raise RuntimeError('MMS did not exit normally')
        if args.trace_backend and args.renderer == 'dx12':
            lines = (case / 'backend.log').read_text(errors='replace').splitlines()
            report['nativeDx12Adapter'] = next(
                (line for line in lines if 'DX12 viewport generation=' in line and 'adapter=' in line), None)
            if not report['nativeDx12Adapter'] or not any('DX12 viewport presented first frame' in line for line in lines):
                raise AssertionError('No native DX12 viewport presentation was recorded')
        if args.expect_bugs:
            if report['rangeChangedPixels'] or not report['staleDeletePixels']:
                raise AssertionError('The old host did not reproduce both defects')
        elif (not all(report[key] for key in ('rangeChangedPixels', 'deleteChangedPixels', 'undoChangedPixels'))
              or report['staleDeletePixels'] or report['staleUndoPixels'] or not report['redoMatchesDeletion']):
            raise AssertionError('Range selection, deletion, undo or redo did not update the rendered timeline')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--install', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--renderer', choices=('dx9', 'dx12'), default='dx9')
    parser.add_argument('--cycles', type=int, default=32)
    parser.add_argument('--expect-bugs', action='store_true')
    parser.add_argument('--trace-backend', action='store_true', help='Verify native DX12 via trace logging')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='timeline-', dir=args.out.resolve()))
    print(case, flush=True)
    report = {'passed': False, 'renderer': args.renderer}
    try:
        run(args, case, report)
        report['passed'] = True
    finally:
        (case / 'result.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')


if __name__ == '__main__':
    main()
