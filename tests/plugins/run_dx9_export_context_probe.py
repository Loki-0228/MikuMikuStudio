"""Verify the DX9 callback context against two same-size stills from the ordinary File menu."""
import argparse
import ctypes as c
import json
import math
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

from run_camera_motion_write_probe import digest, isolated_env
from run_facade_native_attachment_probe import discard_prompt
from run_signed_dependency_probe import DependencyEditor

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from private_ui_desktop import gui_test_host, private_desktop


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def frames(text):
    pattern = (r'export-context frame serial=(\d+) generation=(\d+) session=(\d+) output=(\d+) sample=(\d+) '
               r'mode=(\d+) isExport=(\d+) seconds=([^ ]+) viewport=(\d+)x(\d+) device=([0-9a-fA-F]+) result=(-?\d+)')
    fields = ('serial', 'generation', 'session', 'output', 'sample', 'mode', 'isExport',
              'seconds', 'width', 'height', 'device', 'result')
    rows = []
    for match in re.finditer(pattern, text):
        row = dict(zip(fields, match.groups()))
        for key in fields:
            if key == 'seconds':
                row[key] = float(row[key])
            elif key != 'device':
                row[key] = int(row[key])
        rows.append(row)
    return rows


def set_text(editor, window, text):
    value = c.create_unicode_buffer(str(text))
    require(editor.send(window, 0x0c, 0, c.addressof(value)), 'control rejected its new value')


def set_output_size(editor, main, width, height):
    editor.post(main, 0x111, 212)
    dialog = editor.wait(lambda: next((h for h, cls, _ in editor.windows() if cls == '#32770' and
                         editor.api.GetDlgItem(h, 621) and editor.api.GetDlgItem(h, 622)), None), 'screen size')
    set_text(editor, editor.api.GetDlgItem(dialog, 621), width)
    set_text(editor, editor.api.GetDlgItem(dialog, 622), height)
    editor.post(dialog, 0x111, 1)
    editor.wait(lambda: not editor.api.IsWindow(dialog), 'apply output size')


def save_still(editor, main, path):
    editor.post(main, 0x111, 276)
    edit, ok = editor.wait(editor.file_dialog, 'File / render to picture file')
    set_text(editor, edit, path)
    editor.post(ok, 0xf5)
    editor.wait(lambda: path.is_file() and path.stat().st_size > 54 and
                all(cls != 'RecWindow' for _, cls, _ in editor.windows()), 'saved ' + path.name)


def check_bitmap(path, row):
    data = path.read_bytes()
    size, offset = struct.unpack_from('<I4xI', data, 2)
    width, height, planes, bits, compression = struct.unpack_from('<iiHHI', data, 18)
    require(data[:2] == b'BM' and size == len(data) and planes == 1 and bits in (24, 32) and
            compression in (0, 3), 'unexpected BMP encoding')
    require((width, abs(height)) == (row['width'], row['height']), 'saved size differs from actual viewport')
    center_y = height - 1 - height // 2 if height > 0 else -height // 2
    stride = (width * bits + 31) // 32 * 4
    position = offset + center_y * stride + (width // 2) * (bits // 8)
    bgr = data[position:position + 3]
    serial = row['serial']
    require(bgr == bytes((serial & 255, (serial >> 8) & 255, 0xc7)),
            f'{path.name}: marker {bgr.hex()} does not match actual callback frame {serial}')
    return dict(file=path.name, sha256=digest(path), width=width, height=abs(height), markerBgr=bgr.hex())


def exercise(case, install, dll, report):
    host = Path(shutil.copy2(install / 'MikuMikuStudio.exe', case))
    facade = Path(shutil.copy2(install / 'MMDFacade.dll', case))
    package = case / 'PLUGINS/observer'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(dll, package))
    manifest = dict(schemaVersion=1, id='test.dx9.export.context', name='DX9 export context observer', version='1.0.0',
                    kind='native', abi=dict(major=1, minMinor=0), entry=plugin.name, architecture='x64',
                    minWindows='6.1.7601', capabilities=['render.observe'], dependencies=[], nativeDependencies=[],
                    reloadPolicy='restart', requiresServices=[
                        dict(id=name, major=1, minMinor=0) for name in (
                            'mms.render.dx9.scene', 'mms.render.dx9.material', 'mms.render.dx9.export-context')])
    (package / 'plugin.json').write_text(json.dumps(manifest), encoding='utf-8')
    (case / 'data').mkdir()
    (case / 'data/settings.json').write_text(json.dumps(dict(schemaVersion=1, sections={
        'antialias': {'algorithm': 0, 'enabled': False}, 'autosave': {'enabled': False},
        'viewportBackend': {'preferDx9': True}})), encoding='utf-8')
    trace = case / 'host.log'
    env = dict(isolated_env(case), MIKUMIKUSTUDIO_TRACE_FILE=str(trace), MMS_TEST_DISABLE_IME='1')
    report.update(hostSha256=digest(host), facadeSha256=digest(facade), probeSha256=digest(plugin),
                  frames=[], sessionSamples=[], images=[])

    def log():
        text = trace.read_text(encoding='utf-8', errors='replace') if trace.exists() else ''
        failure = re.search(r'export-context FAIL [^\r\n]*', text)
        if failure:
            raise RuntimeError(failure[0])
        return text

    with private_desktop() as desk, gui_test_host(
            [str(host), '--dx9', '--test-ui=isolated', '--test-desktop=' + desk],
            case, desk, env, case / 'process.log') as child:
        editor = DependencyEditor(child)
        report.update(pid=child.pid, desktop=child.actual_desktop)
        main = editor.wait(lambda: next((h for h, cls, _ in editor.windows()
                           if cls == 'Polygon Movie Maker' and editor.api.GetDlgItem(h, 0x1a1)), None), 'editor')
        # The timeline HWND is created before the host finishes starting the renderer.
        # Pump synchronous messages on the private desktop until its first real frame completes.
        deadline = time.monotonic() + 60
        while not frames(log()) and child.poll() is None and time.monotonic() < deadline:
            try:
                child.wait(.1)
            except subprocess.TimeoutExpired:
                pass
        require(frames(log()) and child.poll() is None, 'initial DX9 preview did not complete')
        editor.seek(main, 12)
        def preview_after(serial):
            return next((r for r in reversed(frames(log())) if r['serial'] > serial and
                         r['mode'] == 0 and math.isclose(r['seconds'], 12 / 30, abs_tol=1e-6)), None)
        observed = editor.wait(lambda: preview_after(0), 'hardware preview at frame 12')
        width, height = observed['width'], observed['height']
        set_output_size(editor, main, width, height)
        before = editor.wait(lambda: preview_after(observed['serial']), 'preview after applying render dimensions')
        require((before['width'], before['height']) == (width, height), 'viewport changed when matching output size')
        report['frames'].append(before)
        for trial in range(2):
            path = case / f'still-{trial + 1}.bmp'
            save_still(editor, main, path)
            rows = [r for r in frames(log()) if r['serial'] > before['serial'] and r['mode'] == 1]
            require(rows, 'the exported image had no STILL scene callback')
            require(len({r['session'] for r in rows}) == 1 and rows[0]['session'] > 0,
                    'the still changed export sessions before publication')
            require([r['sample'] for r in rows] == list(range(len(rows))) and
                    all(r['result'] == 0 and r['output'] == 0 and r['isExport'] == 1 for r in rows),
                    'still renders must be consecutive samples of the same output frame')
            require(all(a['serial'] < b['serial'] for a, b in zip(rows, rows[1:])),
                    'frameSerial did not advance for each render sample')
            report['sessionSamples'].append(rows)
            # The actual GPU marker identifies which recorded frame reached the image writer.
            still = rows[-1]
            report['images'].append(check_bitmap(path, still))
            after = editor.wait(lambda: preview_after(still['serial']), 'return to preview')
            report['frames'].extend([still, after])
            before = after
        samples = report['frames']
        require([r['mode'] for r in samples] == [0, 1, 0, 1, 0] and
                [r['isExport'] for r in samples] == [0, 1, 0, 1, 0], 'contexts did not alternate')
        require(all(r['session'] == 0 for r in samples[::2]) and 0 < samples[1]['session'] < samples[3]['session'],
                'export sessions failed to restart/advance')
        require(all(r['result'] == 0 and r['output'] == 0 and r['sample'] == 0 for r in samples[::2]),
                'unexpected preview result or output indices')
        all_samples = samples[::2] + [r for group in report['sessionSamples'] for r in group]
        require(all(math.isclose(r['seconds'], 12 / 30, abs_tol=1e-6) for r in all_samples),
                'preview and export timeline disagree')
        for field in ('generation', 'device', 'width', 'height'):
            require(len({r[field] for r in all_samples}) == 1, f'{field} changed between preview and still')
        require(all(a['serial'] < b['serial'] for a, b in zip(samples, samples[1:])), 'frameSerial did not advance')
        def outside():
            text = log()
            entries = re.findall(r'export-context outside serial=(\d+) result=(-?\d+)', text)
            found = [int(serial) for serial, result in entries if int(result) == -8]
            # The probe enqueues one UI read at each transition, tagged with its first frame serial.
            transitions = []
            previous = None
            for row in frames(text):
                if row['session'] != previous:
                    transitions.append(row['serial'])
                    previous = row['session']
            if len(transitions) == 5 and 0 in found and all(serial in found for serial in transitions):
                return found
        observed_outside = editor.wait(outside, 'callback-external NOT_READY')
        report['outsideNotReadySerials'] = observed_outside
        adapter = re.search(r'export-context hardware ([^\r\n]+)', log())
        require(adapter, 'missing physical DX9 adapter identity')
        report['adapter'] = adapter[1]
        editor.post(main, 0x10)
        # The screen-size change can trigger the ordinary QuitUnsaved (OK/Cancel) dialog.
        deadline = time.monotonic() + 30
        answered = set()
        while child.poll() is None and time.monotonic() < deadline:
            for h, cls, _ in editor.windows():
                if cls == '#32770' and h not in answered and discard_prompt(h, main, child, report, 'close'):
                    answered.add(h)
            try:
                child.wait(.25)
            except subprocess.TimeoutExpired:
                pass
        require(child.poll() == 0, f'MMS exit code {child.poll()}')
        report['exitCode'] = child.poll()
        log()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('install', 'probe', 'out'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='dx9-export-', dir=args.out.resolve()))
    report = dict(passed=False)
    print(case, flush=True)
    try:
        exercise(case, args.install.resolve(), args.probe.resolve(), report)
        report['passed'] = True
    except Exception as error:
        report['error'] = repr(error)
        raise
    finally:
        (case / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
        print(json.dumps(report), flush=True)
