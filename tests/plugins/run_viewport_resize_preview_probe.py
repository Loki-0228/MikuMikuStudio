"""Verify the displayed viewport during resize on a private desktop or in a background window."""
import argparse
import copy
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from typing import NamedTuple

import numpy as np
from PIL import Image, ImageFilter

from run_camera_motion_write_probe import digest, isolated_env

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mme_display_fixtures import fixture
from private_ui_desktop import gui_test_host, private_desktop, thread_desktop_name


GESTURES = ('sidebar-escape', 'sidebar-capture', 'sidebar-commit', 'bottom-cancel',
            'bottom-commit', 'window-cancel', 'window-commit')


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


class Transfers(NamedTuple):
    gpuCopies: int
    resolves: int
    cpuReadbacks: int


class Capture:
    def __init__(self, work, line):
        name, *numbers = line.split('\t')
        self.name = name
        (self.stride, left, top, right, bottom, sl, st, sr, sb,
         self.draws, self.presents, self.attempts, self.dwm_result, *transfers) = map(int, numbers)
        self.transfers = Transfers(*transfers)
        self.area = np.array([left, top, right, bottom])
        self.scene = np.array([sl, st, sr, sb])
        with Image.open(work / (name + '.ppm')) as image:
            rgb = np.asarray(image.convert('RGB'), dtype=np.int16)
        nx = left + np.arange(rgb.shape[1]) * self.stride
        ny = top + np.arange(rgb.shape[0]) * self.stride
        self.x, self.y = np.meshgrid(nx, ny)
        red, green, blue = rgb.transpose(2, 0, 1)
        self.white = rgb.min(axis=2) > 218
        self.black = rgb.max(axis=2) < 37
        self.blue = (blue > 90) & (blue > red + 45) & (blue > green + 40)
        self.hud_colors = {
            'green': (green > 120) & (green > red + 75) & (green > blue + 75),
            'blue': (blue > 120) & (blue > red + 75) & (blue > green + 75),
        }
        # The production HUD and coordinate strips also contain blue marks.
        # Only use the middle of the real 3-D scene to measure the authored triangle.
        self.center = ((self.x > sl + .18*(sr-sl)) & (self.x < sr - .18*(sr-sl)) &
                       (self.y > st + .18*(sb-st)) & (self.y < sb - .18*(sb-st)))
        require(np.any(self.center), f'{name}: no sampled scene region')
        self.model = self.blue & self.center
        self.bright_fraction = float(self.white[self.center].mean())
        self.dark_fraction = float(self.black[self.center].mean())

    def check_color(self, dark):
        require(int(self.model.sum()) >= 24,
                f'{self.name}: composed capture lacks the blue PMX triangle')
        matching = self.dark_fraction if dark else self.bright_fraction
        require(matching > .5, f'{self.name}: wrong background (white={self.bright_fraction:.3f}, '
                f'black={self.dark_fraction:.3f}, expected {"black" if dark else "white"})')

    def metrics(self):
        return dict(scene=self.scene.tolist(), area=self.area.tolist(), scale=self.stride,
                    white=self.bright_fraction, black=self.dark_fraction, modelPixels=int(self.model.sum()),
                    sceneDraws=self.draws, presents=self.presents, compositeAttempts=self.attempts,
                    dwmFlushResult=f'0x{self.dwm_result:08x}', snapshotTransfers=self.transfers._asdict())


def retained_geometry(base, target):
    # The saved source is the entire successful presentation, including its
    # margins and HUD. Fit it as one image into the newly laid out overlay.
    src, dst = base.area, target.area
    scale = float(min((dst[2:] - dst[:2]) / (src[2:] - src[:2])))
    offset = (dst[:2] + dst[2:] - scale * (src[:2] + src[2:])) / 2
    sx = np.rint(((target.x - offset[0])/scale - base.area[0]) / base.stride).astype(int)
    sy = np.rint(((target.y - offset[1])/scale - base.area[1]) / base.stride).astype(int)
    valid = ((sx >= 0) & (sx < base.model.shape[1]) & (sy >= 0) & (sy < base.model.shape[0]))
    predicted = np.zeros_like(target.model)
    predicted[valid] = base.model[sy[valid], sx[valid]]
    predicted &= target.center
    union = (predicted | target.model).sum()
    overlap = float((predicted & target.model).sum() / max(1, union))
    require(overlap >= .90, f'{target.name}: retained model overlaps uniform-fit prediction by {overlap:.3f}')
    bounds = []
    for axis, coordinates in enumerate((target.x, target.y)):
        actual = coordinates[target.model]
        reference = coordinates[predicted]
        # Compare each extent and centroid independently. Permit one resampling
        # step on either edge at reduced capture resolution.
        delta = abs(float(actual.mean()) - float(reference.mean()))
        extent_error = abs(int(np.ptp(actual)) - int(np.ptp(reference)))
        tolerance = max(2 * target.stride, int(np.ptp(reference)) * .025)
        require(delta <= tolerance and extent_error <= tolerance,
                f'{target.name}: axis {axis} center/extent errors {delta:.2f}/{extent_error}, limit {tolerance}')
        bounds.append([int(actual.min()), int(actual.max())])
    # Check bright scene content and the exposed side margins across a horizontal
    # band free of toolbar controls. A retained central patch alone is insufficient.
    predicted_white = np.zeros_like(target.white)
    predicted_white[valid] = base.white[sy[valid], sx[valid]]
    band = (target.y > dst[1] + .38*(dst[3]-dst[1])) & (target.y < dst[1] + .60*(dst[3]-dst[1]))
    agreement = float((predicted_white[band] == target.white[band]).mean())
    require(agreement >= .93, f'{target.name}: displayed scene and margins agree with prediction by {agreement:.3f}')
    predicted_dark = np.ones_like(target.black)
    predicted_dark[valid] = base.black[sy[valid], sx[valid]]
    dark_agreement = float((predicted_dark == target.black).mean())
    require(dark_agreement >= .93, f'{target.name}: retained and newly exposed black margins disagree '
            f'with the full-frame fit ({dark_agreement:.3f})')
    # The red ground axis crosses this corner. A one-pixel line can fall
    # entirely between sampled rows. The solid green and blue HUD icons
    # identify the two axis columns independently without including that line.
    corner = valid & (target.x > offset[0] + scale*(src[0] + .74*(src[2]-src[0]))) & (
        target.y > offset[1] + scale*(src[1] + .68*(src[3]-src[1])))
    hud_counts, hud_recalls = {}, {}
    for color, source_hud in base.hud_colors.items():
        predicted_hud = np.zeros_like(corner)
        predicted_hud[corner] = source_hud[sy[corner], sx[corner]]
        hud_counts[color] = int(predicted_hud.sum())
        require(hud_counts[color] >= 12, f'{target.name}: insufficient {color} HUD reference pixels')
        actual_hud = target.hud_colors[color] & corner
        neighborhood = np.asarray(Image.fromarray(actual_hud.astype(np.uint8)*255).filter(ImageFilter.MaxFilter(5))) > 0
        recall = float(neighborhood[predicted_hud].mean())
        require(recall >= .80, f'{target.name}: retained {color} HUD marks at expected positions {recall:.3f}')
        hud_recalls[color] = recall
    return dict(modelIoU=overlap, modelBounds=bounds, horizontalBandAgreement=agreement,
                darkMarginAgreement=dark_agreement, hudPixels=sum(hud_counts.values()),
                hudRecall=min(hud_recalls.values()), hudPixelsByColor=hud_counts,
                hudRecallByColor=hud_recalls, uniformScale=scale)


def check_stretch_control(base, target):
    # Stretch the recorded image horizontally around its center while keeping
    # the reported client rectangle fixed. The geometric oracle must reject it.
    cols = np.arange(target.model.shape[1])
    mid = cols[-1] * .5
    cols = np.rint(mid + (cols - mid) / 1.25).astype(int)
    stretched = copy.copy(target)
    stretched.model = target.blue[:, cols] & target.center
    stretched.white = target.white[:, cols]
    stretched.black = target.black[:, cols]
    stretched.hud_colors = {color: mask[:, cols] for color, mask in target.hud_colors.items()}
    try:
        retained_geometry(base, stretched)
    except RuntimeError as error:
        return str(error)
    raise RuntimeError(f'{target.name}: oracle accepted a 25% horizontal stretch')


def analyse(work, report):
    rows = {row.split('\t', 1)[0]: row for row in (work / 'samples.tsv').read_text().splitlines()}
    report['captures'] = {}
    initial = Transfers(*map(int, rows['before-live'].split('\t')[1:]))
    report['snapshotTransfersBeforeLive'] = initial._asdict()
    require(initial.cpuReadbacks == 0, 'snapshot initialization performed a CPU readback')
    previous = initial

    def read(name, *, dragging=False, first_move=False):
        nonlocal previous
        require(name in rows, f'native run did not reach {name}')
        sample = Capture(work, rows[name])
        report['captures'][name] = sample.metrics()
        current = sample.transfers
        require(current.cpuReadbacks == 0, f'{name}: snapshot performed a CPU readback')
        if report['backend'] != 'dx9':
            require(current == initial, f'{name}: retained-layer backend performed snapshot transfers: {initial} -> {current}')
        elif dragging:
            # Only drag entry copies the saved RT into the static swap chain.
            # Resizing or exposing that chain may Present it again without copying.
            expected = previous._replace(gpuCopies=previous.gpuCopies + int(first_move))
            require(current == expected, f'{name}: snapshot transfers during drag: expected {expected}, got {current}')
        else:
            require(current.gpuCopies > previous.gpuCopies and current.resolves >= previous.resolves,
                    f'{name}: live classic frame must copy on the GPU: {previous} -> {current}')
        previous = current
        return sample

    for name, dark in [('cal-white', False), ('cal-black', True), ('cal-white-again', False)]:
        read(name).check_color(dark)
    white, black, restored = (report['captures'][name] for name in ('cal-white', 'cal-black', 'cal-white-again'))
    require(restored['white'] - black['white'] > .45 and restored['sceneDraws'] > black['sceneDraws'] > white['sceneDraws'],
            'PrintWindow did not track three distinct real scene presentations')
    report['composedCaptureCalibrated'] = True
    for gesture in GESTURES:
        baseline = read(gesture + '-baseline')
        baseline.check_color(False)
        for index in range(3):
            for phase in ('paint', 'tick'):
                name = f'{gesture}-step{index}-{phase}'
                current = read(name, dragging=True, first_move=index == 0 and phase == 'paint')
                require(current.attempts == 1, f'{name}: intermediate drag samples must use the first composite')
                current.check_color(False)
                report['captures'][name].update(retained_geometry(baseline, current))
                if gesture == GESTURES[0] and index == 0 and phase == 'paint':
                    report['horizontalStretchControlRejection'] = check_stretch_control(baseline, current)
        released = read(gesture + '-released')
        released.check_color(True)


def watch_foreground(stop, foreground, report, violation):
    # This thread starts before its caller enters the test desktop. It only
    # observes foreground PIDs on the original desktop, never activating a HWND.
    api = c.WinDLL('user32')
    api.GetForegroundWindow.restype = w.HWND
    api.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
    while not stop.is_set():
        pid = w.DWORD()
        if api.GetWindowThreadProcessId(api.GetForegroundWindow(), c.byref(pid)):
            foreground.add(pid.value)
            if pid.value == report.get('pid'):
                violation.set()
        stop.wait(.01)


def run_background(exe, pmx, work, backend, env, report, foreground, violation):
    desktop = thread_desktop_name()
    report['desktop'] = desktop
    cmd = [str(exe), str(pmx), backend, desktop, '--ui-mode', 'background-noactivate']
    startup = subprocess.STARTUPINFO()
    startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
    # Keep initialization hidden. The child explicitly shows its main window
    # at HWND_BOTTOM with SWP_NOACTIVATE after installing its activation guard.
    startup.wShowWindow = 0  # SW_HIDE
    with (work / 'host.log').open('wb') as output:
        with subprocess.Popen(cmd, cwd=work, env=env, stdout=output, stderr=subprocess.STDOUT,
                              stdin=subprocess.DEVNULL, startupinfo=startup,
                              creationflags=subprocess.CREATE_NO_WINDOW) as child:
            report['pid'] = child.pid
            try:
                deadline = time.monotonic() + 150
                while child.poll() is None:
                    if child.pid in foreground or violation.wait(.01):
                        raise RuntimeError('test process acquired the user foreground')
                    if time.monotonic() >= deadline:
                        raise TimeoutError('background test process did not exit within 150 seconds')
            finally:
                if child.poll() is None:
                    child.terminate()
                report['exitCode'] = child.wait(10)


def run_private(exe, pmx, work, backend, env, report):
    old = os.environ.get('MMS_TEST_TEXT_SERVICE_DIR')
    os.environ['MMS_TEST_TEXT_SERVICE_DIR'] = str(work / 'text-service')
    try:
        with private_desktop() as desktop:
            cmd = [str(exe), str(pmx), backend, desktop]
            with gui_test_host(cmd, work, desktop, env, work / 'host.log') as child:
                report.update(desktop=desktop, observedDesktop=child.actual_desktop, pid=child.pid)
                report['exitCode'] = child.wait(150)
    finally:
        if old is None:
            os.environ.pop('MMS_TEST_TEXT_SERVICE_DIR', None)
        else:
            os.environ['MMS_TEST_TEXT_SERVICE_DIR'] = old


def run(host, output, backend, on12_files=None, ui_mode='private'):
    output.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f'viewport-resize-{backend}-', dir=output)).resolve()
    print(work, flush=True)
    exe = Path(shutil.copy2(host, work))
    pmx = work / 'triangle.pmx'
    pmx.write_bytes(fixture(material_color=(0, 0, 1)))
    (work / 'data').mkdir()
    env = dict(isolated_env(work), MMS_TEST_DISABLE_IME='1', MMS_UI_METRICS=str(work / 'metrics.jsonl'),
               MIKUMIKUSTUDIO_TRACE_FILE=str(work / 'runtime.log'))
    report = dict(passed=False, backend=backend, uiMode=ui_mode, executableSha256=digest(exe), modelSha256=digest(pmx),
                  composedCaptureCalibrated=False)
    foreground, stop, violation = set(), threading.Event(), threading.Event()
    watcher = threading.Thread(target=watch_foreground, args=(stop, foreground, report, violation))
    watcher.start()
    try:
        if backend == 'on12':
            report['on12Fixture'] = {}
            for destination, source in on12_files.items():
                path = work / destination
                path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, path)
                report['on12Fixture'][destination] = dict(source=str(source), sha256=digest(path))
            (work / 'PLUGINS/LEGACY/MMEffect_x64_v037/MMEffect.ini').write_text(
                '[System]\nSkipValidation=true\nEMMAutoSave=false\n', encoding='ascii')
        if ui_mode == 'background-noactivate':
            run_background(exe, pmx, work, backend, env, report, foreground, violation)
        else:
            require(ui_mode == 'private', 'unrecognized UI mode')
            run_private(exe, pmx, work, backend, env, report)
        log = (work / 'host.log').read_text(errors='replace')
        desktop = report['desktop']
        if ui_mode == 'private':
            require(report['observedDesktop'] == desktop and f'Verified non-input desktop: {desktop}' in log.splitlines(),
                    'parent/child non-input desktop receipts do not match')
            report.update(actualThreadDesktopName=desktop, desktopReceivesInput=False)
        else:
            prefix = 'Verified background-noactivate desktop: '
            suffix = ' UOI_IO=1 CBT=installed'
            receipts = [line[len(prefix):-len(suffix)] for line in log.splitlines()
                        if line.startswith(prefix) and line.endswith(suffix)]
            require(receipts == [desktop], 'missing matching child input-desktop and CBT receipts')
            report.update(observedDesktop=receipts[0], actualThreadDesktopName=receipts[0],
                          desktopReceivesInput=True, noActivateGuardInstalled=True)
            require('Verified main window: initially hidden, WS_EX_NOACTIVATE, shown at HWND_BOTTOM' in log.splitlines(),
                    'missing background main window protection receipt')
        if backend == 'on12':
            adapters = [line.removeprefix('Verified On12 adapter: ') for line in log.splitlines()
                        if line.startswith('Verified On12 adapter: ')]
            require(len(adapters) == 1, 'missing confirmed D3D9On12 device and native D3D12 adapter')
            report['on12AdapterLuid'] = adapters[0]
            routes = {}
            for line in log.splitlines():
                if line.startswith('On12 retained '):
                    step, route = line.removeprefix('On12 retained ').split()
                    require(step not in routes and route in ('child', 'dcomp'), f'invalid On12 layer receipt: {line}')
                    routes[step] = route
            report['on12RetainedLayers'] = routes
        analyse(work, report)
        if backend == 'on12':
            expected = {f'{gesture}-step{index}' for gesture in GESTURES for index in range(3)}
            require(routes.keys() == expected, 'missing On12 retained layer observations for one or more resize steps')
        require(report['exitCode'] == 0 and
                'PASS viewport resize input, scene history, first live frames and orderly window shutdown' in log.splitlines(),
                'native gesture, history or shutdown assertion failed')
        report['passed'] = True
    except Exception as exc:
        report['error'] = str(exc)
        log_file = work / 'host.log'
        if log_file.is_file():
            failures = [line for line in log_file.read_text(errors='replace').splitlines() if line.startswith('FAIL ')]
            if failures:
                report['nativeFailures'] = failures
    finally:
        stop.set()
        watcher.join()
        report['testProcessBecameUserForeground'] = report.get('pid') in foreground
        if report['testProcessBecameUserForeground']:
            report.update(passed=False, error='test process acquired the user foreground')
        (work / 'report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(report.get('error', 'PASS'), flush=True)
    return report['passed']


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('host', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--backend', choices=['dx9', 'dx12', 'on12', 'both'], default='both')
    parser.add_argument('--ui-mode', choices=['private', 'background-noactivate'], default='private')
    parser.add_argument('--on12-plugin', type=Path, help='dx12mmepatch.dll for the private On12 fixture')
    parser.add_argument('--facade', type=Path, help='combined MMDFacade.dll for the private On12 fixture')
    parser.add_argument('--mme', type=Path, help='original MMEffect.dll for the private On12 fixture')
    args = parser.parse_args()
    on12_files = {}
    if args.backend == 'on12':
        for option, source, destination in (
                ('--on12-plugin', args.on12_plugin, 'PLUGINS/dx12mmepatch/dx12mmepatch.dll'),
                ('--facade', args.facade, 'MMDFacade.dll'),
                ('--mme', args.mme, 'PLUGINS/LEGACY/MMEffect_x64_v037/MMEffect.dll')):
            if source is None or not source.is_file():
                parser.error(f'--backend on12 requires an existing DLL for {option}')
            on12_files[destination] = source.resolve()
    backends = ['dx9', 'dx12'] if args.backend == 'both' else [args.backend]
    raise SystemExit(0 if all([run(args.host.resolve(), args.output, backend, on12_files, args.ui_mode)
                               for backend in backends]) else 1)
