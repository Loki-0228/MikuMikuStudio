"""Reproduce the brief viewport blackout when a model is deleted or imported.

The DX12 native preview owns the editor presentation rectangle with its own
child windows, and HandleWindowPaint deliberately excludes that rectangle from
GDI painting. Anything that temporarily tears the preview down (a scene
mutation's ScopedSceneMutation::resetNativeViewport, an export hand-off) used to
leave the window with no image at all: the exposed background is unpainted,
i.e. black, until a replacement preview creates its device and presents.

This probe drives the real host through the ordinary commands on the current
interactive desktop, samples the composited desktop pixels of the viewport and
fails when the viewport stays black for longer than a few frames.

Requirements:
  * Windows with the desktop visible to the caller (composited pixels are read
    through the desktop DC; the real editor window is shown for the duration).
  * The default renderer: the DX12 native preview is the code path under test.
    Pass --renderer dx9 only to record the D3D9 control observation.

Usage:
  python tests/blackout_model_mutation_probe.py \
      --host <build>/Release/MikuMikuStudio.exe --out <evidence-dir>
"""

import argparse
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import time

try:
    import numpy as np
except ImportError:  # numpy is used by other probe runners; keep the message exact.
    raise SystemExit('blackout probe requires numpy (as the other GUI probes do)')


user = c.WinDLL('user32', use_last_error=True)
gdi = c.WinDLL('gdi32', use_last_error=True)


def _api(lib, name, restype, *argtypes):
    fn = getattr(lib, name)
    fn.restype = restype
    fn.argtypes = list(argtypes)
    return fn


class _BITMAPINFOHEADER(c.Structure):
    _fields_ = [('biSize', w.DWORD), ('biWidth', w.LONG), ('biHeight', w.LONG),
                ('biPlanes', w.WORD), ('biBitCount', w.WORD), ('biCompression', w.DWORD),
                ('biSizeImage', w.DWORD), ('biXPelsPerMeter', w.LONG),
                ('biYPelsPerMeter', w.LONG), ('biClrUsed', w.DWORD),
                ('biClrImportant', w.DWORD)]


class _BITMAPINFO(c.Structure):
    _fields_ = [('bmiHeader', _BITMAPINFOHEADER), ('bmiColors', w.DWORD * 3)]


GetDC = _api(user, 'GetDC', w.HDC, w.HWND)
ReleaseDC = _api(user, 'ReleaseDC', c.c_int, w.HWND, w.HDC)
GetClientRect = _api(user, 'GetClientRect', w.BOOL, w.HWND, c.POINTER(w.RECT))
GetWindowRect = _api(user, 'GetWindowRect', w.BOOL, w.HWND, c.POINTER(w.RECT))
SetWindowPos = _api(user, 'SetWindowPos', w.BOOL, w.HWND, w.HWND,
                    c.c_int, c.c_int, c.c_int, c.c_int, w.UINT)
ShowWindow = _api(user, 'ShowWindow', w.BOOL, w.HWND, c.c_int)
SetForegroundWindow = _api(user, 'SetForegroundWindow', w.BOOL, w.HWND)
IsWindowVisible = _api(user, 'IsWindowVisible', w.BOOL, w.HWND)
IsWindow = _api(user, 'IsWindow', w.BOOL, w.HWND)
EnumWindows = _api(user, 'EnumWindows', w.BOOL, c.c_void_p, w.LPARAM)
EnumChildWindows = _api(user, 'EnumChildWindows', w.BOOL, w.HWND, c.c_void_p, w.LPARAM)
GetClassNameW = _api(user, 'GetClassNameW', c.c_int, w.HWND, w.LPWSTR, c.c_int)
GetWindowTextW = _api(user, 'GetWindowTextW', c.c_int, w.HWND, w.LPWSTR, c.c_int)
GetWindowThreadProcessId = _api(user, 'GetWindowThreadProcessId', w.DWORD, w.HWND,
                                c.POINTER(w.DWORD))
GetDlgCtrlID = _api(user, 'GetDlgCtrlID', c.c_int, w.HWND)
GetDlgItem = _api(user, 'GetDlgItem', w.HWND, w.HWND, c.c_int)
PostMessageW = _api(user, 'PostMessageW', w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
SendMessageW = _api(user, 'SendMessageW', c.c_ssize_t, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
GetSystemMetrics = _api(user, 'GetSystemMetrics', c.c_int, c.c_int)
CreateCompatibleDC = _api(gdi, 'CreateCompatibleDC', w.HDC, w.HDC)
CreateDIBSection = _api(gdi, 'CreateDIBSection', w.HBITMAP, w.HDC,
                        c.POINTER(_BITMAPINFO), w.UINT, c.POINTER(c.c_void_p),
                        w.HANDLE, w.DWORD)
SelectObject = _api(gdi, 'SelectObject', w.HGDIOBJ, w.HDC, w.HGDIOBJ)
DeleteObject = _api(gdi, 'DeleteObject', w.BOOL, w.HGDIOBJ)
DeleteDC = _api(gdi, 'DeleteDC', w.BOOL, w.HDC)
BitBlt = _api(gdi, 'BitBlt', w.BOOL, w.HDC, c.c_int, c.c_int, c.c_int, c.c_int,
              w.HDC, c.c_int, c.c_int, w.DWORD)
GdiFlush = _api(gdi, 'GdiFlush', w.BOOL)

WNDENUMPROC = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)

# Read physical pixels: the desktop DC and GetWindowRect must share one
# coordinate space (the host is DPI-unaware, the probe is not).
SetProcessDpiAwarenessContext = getattr(user, 'SetProcessDpiAwarenessContext', None)
if SetProcessDpiAwarenessContext:
    SetProcessDpiAwarenessContext.argtypes = [c.c_void_p]
    SetProcessDpiAwarenessContext.restype = w.BOOL

# Viewport sample window: a centred part of the scene rectangle that is white
# for the default background and cannot be covered by the toolbars or panels.
PATCH_WIDTH = 200
PATCH_HEIGHT = 150
BLACK = 16              # channel average below this counts as black
DARK_FRACTION = 0.85    # a blackout fills the sample with black
BLACKOUT_LIMIT_MS = 250  # before the fix the delete blackout measured ~950 ms


def pmx_fixture(material_color=(0.2, 0.4, 1.0)):
    """A minimal PMX with one triangle and one material (as mme_display_fixtures)."""
    def text(value):
        data = value.encode('utf-16-le')
        return struct.pack('<i', len(data)) + data

    data = bytearray(b'PMX ' + struct.pack('<f', 2.0) + bytes([8, 0, 0, 1, 1, 1, 1, 1, 1]))
    for name in ('表示モデル', 'Display Model', '', ''):
        data += text(name)
    data += struct.pack('<i', 3)
    for x, y in ((-2, 10), (2, 10), (0, 14)):
        data += struct.pack('<8fBBf', x, y, 0, 0, 0, -1, 0, 0, 0, 0, 1)
    data += struct.pack('<i', 3) + bytes([0, 1, 2])
    data += struct.pack('<ii', 0, 1)
    data += text('左腕') + text('CustomArm')
    data += struct.pack('<11fB5fbbBBB', *material_color, 1, 0, 0, 0, 1, *material_color,
                        15, 0, 0, 0, 1, 0, -1, -1, 0, 1, 0)
    data += text('') + struct.pack('<i', 3)
    data += struct.pack('<i', 1) + text('センター') + text('center')
    data += struct.pack('<3fbiH3f', 0, 0, 0, -1, 0, 26, 0, 0, 0)
    data += struct.pack('<4i', 0, 0, 0, 0)
    return data


def isolated_env(directory):
    return dict(os.environ, LOCALAPPDATA=str(directory / 'Local'),
                APPDATA=str(directory / 'Roaming'), TEMP=str(directory), TMP=str(directory))


class DesktopSurface:
    """Read composited desktop pixels through the desktop DC."""

    def __init__(self):
        self.dc = GetDC(None)
        if not self.dc:
            raise RuntimeError('desktop DC unavailable: %d' % c.get_last_error())
        self.width = GetSystemMetrics(0)
        self.height = GetSystemMetrics(1)
        self._buffers = {}

    def _buffer(self, width, height):
        key = (width, height)
        if key in self._buffers:
            return self._buffers[key]
        mem = CreateCompatibleDC(self.dc)
        info = _BITMAPINFO()
        info.bmiHeader.biSize = c.sizeof(_BITMAPINFOHEADER)
        info.bmiHeader.biWidth = width
        info.bmiHeader.biHeight = -height
        info.bmiHeader.biPlanes = 1
        info.bmiHeader.biBitCount = 32
        bits = c.c_void_p()
        dib = CreateDIBSection(self.dc, c.byref(info), 0, c.byref(bits), None, 0)
        old = SelectObject(mem, dib)
        self._buffers[key] = (mem, dib, old, bits)
        return self._buffers[key]

    def sample(self, left, top, width, height):
        mem, dib, old, bits = self._buffer(width, height)
        if not BitBlt(mem, 0, 0, width, height, self.dc, left, top, 0x00CC0020):
            return None
        GdiFlush()
        raw = c.string_at(bits, width * height * 4)
        return np.frombuffer(raw, dtype=np.uint8).reshape(height, width, 4)[:, :, :3].copy()

    def close(self):
        for mem, dib, old, _bits in self._buffers.values():
            SelectObject(mem, old)
            DeleteObject(dib)
            DeleteDC(mem)
        if self.dc:
            ReleaseDC(None, self.dc)
            self.dc = None


def window_rows(pid):
    rows = []

    @WNDENUMPROC
    def visit(hwnd, _):
        owner = w.DWORD()
        GetWindowThreadProcessId(hwnd, c.byref(owner))
        if owner.value == pid:
            kind = c.create_unicode_buffer(256)
            GetClassNameW(hwnd, kind, 256)
            title = c.create_unicode_buffer(512)
            GetWindowTextW(hwnd, title, 512)
            rows.append({'hwnd': hwnd, 'class': kind.value, 'title': title.value,
                         'visible': bool(IsWindowVisible(hwnd))})
        return True

    EnumWindows(visit, 0)
    return rows


def child_rows(parent):
    rows = []

    @WNDENUMPROC
    def visit(child, _):
        kind = c.create_unicode_buffer(256)
        GetClassNameW(child, kind, 256)
        rows.append({'hwnd': child, 'class': kind.value,
                     'id': GetDlgCtrlID(child),
                     'visible': bool(IsWindowVisible(child))})
        return True

    EnumChildWindows(parent, visit, 0)
    return rows


def wait_for(value, label, timeout=30.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = value()
        if result:
            return result
        time.sleep(0.02)
    raise RuntimeError('timed out waiting for ' + label)


def find_dialog(pid, titles):
    for row in window_rows(pid):
        if row['class'] == '#32770' and row['visible'] and any(t in row['title'] for t in titles):
            return row
    return None


def find_edit(parent):
    for row in child_rows(parent):
        if row['class'] == 'Edit' and row['id'] in (1148, 1001):
            return row['hwnd']
    return None


class Probe:
    def __init__(self, host, support, case, renderer):
        self.case = case
        self.exe = case / host.name
        shutil.copy2(host, self.exe)
        shutil.copy2(support / 'MMDFacade.dll', case / 'MMDFacade.dll')
        (case / 'data').mkdir(exist_ok=True)
        for name in ('settings.json', 'mmconfig.ini'):
            source = support / 'data' / name
            if source.is_file():
                shutil.copy2(source, case / 'data' / name)
        self.model = case / 'blackout-model.pmx'
        self.model.write_bytes(pmx_fixture())
        self.second_model = case / 'blackout-model-2.pmx'
        self.second_model.write_bytes(pmx_fixture((1.0, 0.3, 0.2)))
        self.trace = case / 'host.log'
        self.arguments = [str(self.exe)]
        if renderer == 'dx9':
            self.arguments.append('--dx9')
        self.arguments.append(str(self.model))
        self.env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(self.trace))
        self.log = (case / 'probe.log').open('wb')
        self.process = subprocess.Popen(self.arguments, cwd=case, env=self.env,
                                        stdin=subprocess.DEVNULL, stdout=self.log,
                                        stderr=subprocess.STDOUT,
                                        creationflags=0x08000000)
        self.surface = DesktopSurface()
        self.hwnd = None
        self.patch = None
        self.samples = []
        self.phaseStart = {'baseline': time.time(), 'delete': 0.0, 'import': 0.0}

    def close(self):
        try:
            if self.hwnd and IsWindow(self.hwnd):
                PostMessageW(self.hwnd, 0x0010, 0, 0)  # WM_CLOSE
            try:
                self.process.wait(20)
            except subprocess.TimeoutExpired:
                self.process.kill()
        finally:
            if self.surface:
                self.surface.close()
            self.log.close()

    def start(self, renderer):
        self.hwnd = wait_for(
            lambda: next((r['hwnd'] for r in window_rows(self.process.pid)
                          if r['class'] == 'Polygon Movie Maker'), None),
            'main window', 40)
        ShowWindow(self.hwnd, 9)  # SW_RESTORE: the saved placement may be minimized.
        ShowWindow(self.hwnd, 3)  # SW_MAXIMIZE: fixed viewport geometry for the sample
        SetWindowPos(self.hwnd, 0, 0, 0, 0, 0, 0x0055)  # top, no activate, show, keep size
        SetForegroundWindow(self.hwnd)
        # Dismiss the startup model information box, if the host shows one.
        for _ in range(3):
            info = find_dialog(self.process.pid, ('Infomation', 'Information'))
            if not info:
                break
            PostMessageW(GetDlgItem(info['hwnd'], 1), 0x00F5, 0, 0)  # BM_CLICK
            time.sleep(0.2)
        if renderer == 'dx12':
            wait_for(lambda: any(r['class'] == 'MmdNativeD3D12Viewport' and r['visible']
                                 for r in child_rows(self.hwnd)),
                     'DX12 native preview window', 30)
        rect = w.RECT()
        GetWindowRect(self.hwnd, c.byref(rect))
        client = w.RECT()
        GetClientRect(self.hwnd, c.byref(client))
        width, height = client.right, client.bottom
        self.patch = (rect.left + int(width * 0.45), rect.top + int(height * 0.30))
        # Let the first presented scene settle before the baseline sample.
        time.sleep(0.8)
        return self.sample_now('baseline')

    def sample_now(self, phase):
        image = self.surface.sample(self.patch[0], self.patch[1], PATCH_WIDTH, PATCH_HEIGHT)
        if image is None:
            return None
        gray = image.astype(np.int32).mean(axis=2)
        row = {'phase': phase, 't': round(time.monotonic() - self.started, 3),
               'dark': round(float((gray < BLACK).mean()), 3),
               'mean': round(float(gray.mean()), 1)}
        self.samples.append(row)
        return row

    def observe(self, phase, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.sample_now(phase)

    def confirm_dialog(self, titles, label):
        dialog = wait_for(lambda: find_dialog(self.process.pid, titles), label, 20)
        PostMessageW(GetDlgItem(dialog['hwnd'], 1), 0x00F5, 0, 0)
        return dialog

    def delete_model(self):
        self.started = time.monotonic()
        self.phaseStart['delete'] = time.time()
        PostMessageW(self.hwnd, 0x0111, 437, 0)  # ordinary "delete model" command
        self.confirm_dialog(('モデル削除', 'Delete model', '删除模型'), 'delete confirmation')
        self.observe('delete', 2.5)

    def import_model(self):
        self.started = time.monotonic()
        self.phaseStart['import'] = time.time()
        PostMessageW(self.hwnd, 0x0111, 435, 0)  # ordinary "load model" command
        dialog = wait_for(lambda: find_dialog(self.process.pid,
                                              ('模型', 'Model', 'model', 'Open', '打开')),
                          'load model dialog', 20)
        edit = find_edit(dialog['hwnd'])
        if not edit:
            raise RuntimeError('load model dialog has no file name edit')
        name = c.create_unicode_buffer(str(self.second_model))
        SendMessageW(edit, 0x000C, 0, c.addressof(name))  # WM_SETTEXT (marshalled)
        PostMessageW(GetDlgItem(dialog['hwnd'], 1), 0x00F5, 0, 0)
        end = time.monotonic() + 4.0
        dismissed = False
        while time.monotonic() < end:
            self.sample_now('import')
            if not dismissed:
                info = find_dialog(self.process.pid, ('Infomation', 'Information'))
                if info:
                    PostMessageW(GetDlgItem(info['hwnd'], 1), 0x00F5, 0, 0)
                    dismissed = True


def longest_black_run_ms(samples, phase):
    best = run = 0
    best_start = best_end = None
    start = None
    for sample in samples:
        if sample['phase'] != phase:
            continue
        if sample['dark'] >= DARK_FRACTION:
            if start is None:
                start = sample['t']
            run += 1
            if run > best:
                best, best_start, best_end = run, start, sample['t']
        else:
            start = None
            run = 0
    # Each sample is one observation; convert the run length with the median
    # spacing of the phase's samples.
    stamps = [s['t'] for s in samples if s['phase'] == phase]
    spacing = (stamps[-1] - stamps[0]) / max(1, len(stamps) - 1) if len(stamps) > 1 else 0.0
    return {'blackFrames': best, 'blackMs': round(best * spacing * 1000.0, 1),
            'startT': best_start, 'endT': best_end}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', type=Path, required=True, help='MikuMikuStudio.exe to verify')
    parser.add_argument('--support', type=Path, help='directory with MMDFacade.dll and data/ (default: host folder)')
    parser.add_argument('--out', type=Path, required=True, help='evidence directory')
    parser.add_argument('--renderer', choices=('dx12', 'dx9'), default='dx12')
    parser.add_argument('--evidence', type=Path, help='optional .npz/JSON evidence path prefix')
    args = parser.parse_args()

    # Must precede the first USER32 call in this process: window rectangles and
    # the desktop DC then share the physical-pixel coordinate space.
    if SetProcessDpiAwarenessContext:
        SetProcessDpiAwarenessContext(c.c_void_p(-4))  # PER_MONITOR_AWARE_V2
    host = args.host.resolve()
    support = (args.support or host.parent).resolve()
    if not host.is_file():
        parser.error('host does not exist: %s' % host)
    if not (support / 'MMDFacade.dll').is_file():
        parser.error('MMDFacade.dll is missing from %s' % support)
    args.out.mkdir(parents=True, exist_ok=True)
    case = args.out.resolve() / ('blackout-%s-%d' % (time.strftime('%Y%m%d-%H%M%S'),
                                                     time.time_ns() % 1000000))
    case.mkdir()
    print(case, flush=True)
    probe = Probe(host, support, case, args.renderer)
    report = {'passed': False, 'host': str(host), 'renderer': args.renderer,
              'case': str(case), 'patch': PATCH_WIDTH, 'darkLimitMs': BLACKOUT_LIMIT_MS}
    try:
        probe.started = time.monotonic()
        baseline = probe.start(args.renderer)
        report['baseline'] = baseline
        if not baseline or baseline['mean'] < 120:
            raise RuntimeError('viewport sample is not the live scene (baseline %r); '
                               'run the probe with the editor visible' % baseline)
        probe.delete_model()
        probe.import_model()
        delete_samples = [s for s in probe.samples if s['phase'] == 'delete']
        import_samples = [s for s in probe.samples if s['phase'] == 'import']
        report['samples'] = {'delete': len(delete_samples), 'import': len(import_samples)}
        for phase in ('delete', 'import'):
            run = longest_black_run_ms(probe.samples, phase)
            run['limitMs'] = BLACKOUT_LIMIT_MS
            run['ok'] = run['blackMs'] <= BLACKOUT_LIMIT_MS
            if run['startT'] is not None:
                run['startEpoch'] = probe.phaseStart[phase] + run['startT']
                run['endEpoch'] = probe.phaseStart[phase] + run['endT']
            report[phase] = run
        (case / 'samples.json').write_text(json.dumps(probe.samples), encoding='utf-8')
        report['trace'] = probe.trace.read_text(encoding='utf-8', errors='replace')[-4000:] \
            if probe.trace.exists() else ''
        report['passed'] = all(report[p]['ok'] for p in ('delete', 'import'))
        print(json.dumps({k: report[k] for k in ('renderer', 'delete', 'import')}, ensure_ascii=False),
              flush=True)
        if report['passed']:
            print('PASS viewport blackout: delete=%dms import=%dms'
                  % (report['delete']['blackMs'], report['import']['blackMs']))
        else:
            print('FAIL viewport blackout: delete=%dms import=%dms (limit %dms)'
                  % (report['delete']['blackMs'], report['import']['blackMs'],
                     BLACKOUT_LIMIT_MS))
    except Exception as error:  # noqa: BLE001 - report the probe failure as evidence
        report['error'] = repr(error)
        print('FAIL viewport blackout: %s' % error, flush=True)
    finally:
        # Keep the samples for the failure report even when a dialog is still up.
        for path in (args.out / 'blackout-report.json',
                     (args.evidence.with_suffix('.json') if args.evidence else None)):
            if path:
                path.write_text(json.dumps(report, indent=1, ensure_ascii=False) + '\n',
                                encoding='utf-8')
        probe.close()
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
