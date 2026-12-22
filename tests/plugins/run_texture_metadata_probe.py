"""Verify texture descriptors, resource reload and frozen leases in an ordinary MMS instance."""
import argparse
from contextlib import nullcontext
import ctypes
import json
from pathlib import Path
import shutil
import struct
import time

from run_camera_motion_write_probe import digest, isolated_env
from run_geometry_probe import pmd
from run_model_import_probe import ModelImportEditor
from run_project_sync_probe import ThreadInfo, gui_test_host, private_desktop, thread_desktop_name


def bmp(width, height, blue):
    pixels = bytes((blue, 95, 210, 128)) * (width * height)
    return (struct.pack('<2sIHHI', b'BM', 54 + len(pixels), 0, 0, 54) +
            struct.pack('<IiiHHIIiiII', 40, width, height, 1, 32, 0, len(pixels), 0, 0, 0, 0) + pixels)


def texels(width, height, blue):
    return bytes(component for y in range(height) for x in range(width)
                 for component in ((blue + 3 * x + 5 * y) & 255, 17 + y * 9, 130 + x * 7, 255))


def opaque_bmp(width, height, blue):
    # A bottom-up 24-bit BMP independently exercises row order and opaque decoding.
    source = texels(width, height, blue)
    body = bytearray()
    for y in reversed(range(height)):
        row = source[y * width * 4:(y + 1) * width * 4]
        for x in range(width):
            body.extend(row[x * 4:x * 4 + 3])
        body.extend(bytes((-width * 3) % 4))
    return (struct.pack('<2sIHHI', b'BM', 54 + len(body), 0, 0, 54) +
            struct.pack('<IiiHHIIiiII', 40, width, height, 1, 24, 0, len(body), 0, 0, 0, 0) + body)


def relocate_fixture(template, model, output):
    source = template.read_bytes()
    if not source.startswith(b'Polygon Movie maker 0002\0') or source[54:56] != b'\x01\x00':
        raise ValueError('expected a saved PMM 2 with exactly one model in slot zero')
    offset = 56
    for _ in range(2):  # Length-prefixed local and English model names.
        if offset >= len(source) or source[offset + 1:offset + 1 + source[offset]] != b'ABI PMD':
            raise ValueError('unexpected fixture model name')
        offset += 1 + source[offset]
    field = source[offset:offset + 256]
    old, term, padding = field.partition(b'\0')
    replacement = str(model).encode('cp932')
    if (len(field) != 256 or not term or any(padding) or Path(old.decode('cp932')).name != 'fixture.pmd' or
            source.count(field) != 1 or len(replacement) >= 256):
        raise ValueError('PMM fixture must have one relocatable 256-byte fixture.pmd path')
    output.write_bytes(source[:offset] + replacement.ljust(256, b'\0') + source[offset + 256:])


def reopen(editor, main, probe, project, drop):
    count = 0
    while editor.verify(probe, 20, allow_pending=True, lparam=count + 1):
        count += 1
    if drop:
        editor.verify(probe, 12, lparam=main)
    else:
        editor.open(main, project)
    editor.wait(lambda: editor.verify(probe, 20, allow_pending=True, lparam=count + 1), 'new PROJECT_OPENED event')
    return count + 1


def verify_hidden(editor, main, report, stage):
    info = ThreadInfo(size=ctypes.sizeof(ThreadInfo))
    assert editor.owns(main) and not editor.api.IsWindowVisible(main)
    assert editor.api.GetGUIThreadInfo(editor.proc.tid, ctypes.byref(info)) and not info.active and not info.focus
    assert not any(editor.api.IsWindowVisible(hwnd) for hwnd, _, _ in editor.windows())
    report['hiddenChecks'].append(stage)


def read_images(editor, probe, trace, action, data, labels, width, height, blue):
    with trace.open('rb') as stream:
        stream.seek(0, 2)
        editor.verify(probe, action, lparam=data)
        marker = b'SCENE_IMAGE\t'
        lines = [line.split(marker, 1)[1].decode().split('\t') for line in stream.read().splitlines() if marker in line]
    assert [line[0] for line in lines] == labels, lines
    rows = []
    for label, tid, w, h, fmt, space, alpha, stride, pixels in lines:
        tid, w, h, fmt, space, alpha, stride = map(int, (tid, w, h, fmt, space, alpha, stride))
        assert tid != editor.proc.tid
        assert (w, h, fmt, space, alpha, stride) == (width, height, 2, 0, 0, width * 4)
        assert bytes.fromhex(pixels) == texels(width, height, blue), (label, pixels, texels(width, height, blue).hex())
        rows.append(dict(label=label, worker=tid, width=w, height=h, format=fmt, colorSpace=space,
                         alphaMode=alpha, rowStride=stride, pixels=pixels))
    return rows


def inspect(editor, probe, trace, action, channels):
    with trace.open('rb') as stream:
        stream.seek(0, 2)
        editor.verify(probe, action, lparam=channels)
        marker = b'SCENE_TEXTURE\t'
        [line] = [line.split(marker, 1)[1] for line in stream.read().splitlines() if marker in line]
    values = line.decode('utf-8').split('\t')
    mask, scene, structure, material, hi, lo = map(int, values[:6])
    assert mask == channels
    row = dict(sceneRevision=scene, structureRevision=structure, materialRevision=material, textureId=[hi, lo])
    if len(values) > 6:
        width, height, fmt, space, revision = map(int, values[6:11])
        row.update(size=[width, height], format=fmt, colorSpace=space, revision=revision, path=values[11])
    return row


def run(args):
    if args.shutdown_timeout <= 0:
        raise ValueError('shutdown timeout must be positive')
    if args.local_window and (not args.project_fixture or not args.texture_images):
        raise ValueError('--local-window hidden requires the texture image probe and a saved PMM fixture')
    if args.local_window and (args.probe.name != 'ModelImportProbe.dll' or
                              b'TEST_UI mode=%ls' not in args.exe.read_bytes()):
        raise ValueError('hidden launch requires the model import probe and an MMS test-mode executable')
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    exe = Path(shutil.copy2(args.exe, root / 'MikuMikuStudio.exe'))
    facade = Path(shutil.copy2(args.facade, root / 'MMDFacade.dll'))
    package = root / 'PLUGINS/ModelImportProbe'
    package.mkdir(parents=True)
    plugin = Path(shutil.copy2(args.probe, package / 'ModelImportProbe.dll'))
    (root / 'data').mkdir()
    settings = {'schemaVersion': 1, 'sections': {'history': {'steps': 32, 'memoryMiB': 256}}}
    (root / 'data/settings.json').write_text(json.dumps(settings), encoding='utf-8')
    assets = root / '模型'
    assets.mkdir()
    model = assets / 'fixture.pmd'
    model.write_bytes(pmd())
    texture = assets / 'color.bmp'
    bitmap = opaque_bmp if args.texture_images else bmp
    texture.write_bytes(bitmap(8, 4, 30))
    project = root / 'texture.pmm'
    trace = root / 'host.log'
    env = dict(isolated_env(root), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    if args.project_fixture:
        relocate_fixture(args.project_fixture, model, project)
        env['MMS_TEST_MODEL_A'] = str(project)  # Probe action 12 sends a real WM_DROPFILES for this path.
    if args.texture_images:
        env['MMS_TEST_TEXTURE_IMAGES'] = '1'
    report = dict(host=digest(exe), facade=digest(facade), plugin=digest(plugin),
                  backend='dx12' if args.native_dx12 else 'dx9',
                  projectEntry='command-line-and-drop' if args.project_fixture else 'file-dialogs', results=[])
    report['windowMode'] = args.local_window or 'isolated'
    if args.local_window:
        report['hiddenChecks'] = []
    if args.project_fixture:
        report['fixtureSha256'] = digest(args.project_fixture)
        report['projectSha256'] = digest(project)
    report['reopenEvents'] = []
    try:
        desktop_context = nullcontext(thread_desktop_name()) if args.local_window else private_desktop()
        with desktop_context as desktop:
            command = [str(exe), '--test-ui=' + report['windowMode'], '--dx12' if args.native_dx12 else '--dx9']
            if not args.local_window:
                command.append('--test-desktop=' + desktop)
            if args.project_fixture:
                command.append(str(project))
            with gui_test_host(command, root, desktop, env, root / 'process.log') as process:
                report.update(pid=process.pid, desktop=process.actual_desktop)
                editor = ModelImportEditor(process)
                main = editor.wait(lambda: next((h for h, cls, _ in editor.windows()
                                   if cls == 'Polygon Movie Maker' and
                                   bool(editor.api.IsWindowVisible(h)) == (not args.local_window)), None),
                                   'MMS main window in the requested mode')
                probe = editor.wait(editor.probe, 'manifest-free texture probe')
                if args.native_dx12:
                    # The message-only plugin window exists while the UI thread may still be creating DX12.
                    editor.wait(lambda: 'DX12 viewport presented first frame' in trace.read_text(encoding='utf-8'),
                                'native DX12 presented a frame')
                    report['nativeDx12Presented'] = True
                images = False
                if args.texture_images:
                    version = editor.send(probe, 0x8069, 21)
                    assert version in (-2, 0), version
                    report['textureImages'] = dict(queryResult=version, stages={})
                    images = version == 0
                if not args.project_fixture:
                    editor.load_model(main, model, 1)
                    editor.save_as(main, project)
                editor.wait(lambda: any(h == main and project.name in title for h, _, title in editor.windows()),
                            'publish textured PMM')
                if args.local_window:
                    verify_hidden(editor, main, report, 'startup')
                materials, textures = 128, 256
                initial = None
                for opened, (stage, size, blue) in enumerate([('initial', [8, 4], 30), ('reopen-resized', [4, 8], 80),
                                                        ('reopen-same-size', [4, 8], 200), ('reload-same-size', [4, 8], 240)]):
                    if stage == 'reload-same-size':
                        texture.write_bytes(bitmap(*size, blue))
                        editor.send(main, 0x111, 278)  # View > Reload textures.
                    elif opened:
                        texture.write_bytes(bitmap(*size, blue))
                        report['reopenEvents'].append(reopen(editor, main, probe, project, args.project_fixture))
                    full = inspect(editor, probe, trace, 17 if initial is None else 18, materials | textures)
                    if initial is None:
                        initial = full
                    material = inspect(editor, probe, trace, 18, materials)
                    tex = inspect(editor, probe, trace, 18, textures)
                    held = inspect(editor, probe, trace, 19, materials | textures)
                    passed = (full['size'] == size and full['format'] == 21 and full['colorSpace'] == 0 and
                              Path(full['path']) == texture and full['revision'] != 0 and
                              tex == full and held == initial and
                              material == {key: full[key] for key in ('sceneRevision', 'structureRevision',
                                                                      'materialRevision', 'textureId')})
                    if report['results']:
                        prior = report['results'][-1]['combined']
                        passed = passed and all(full[key] > prior[key] for key in ('revision', 'structureRevision',
                                                                                   'materialRevision'))
                        if stage == 'reload-same-size':
                            passed = passed and full['textureId'] == prior['textureId']
                    report['results'].append(dict(stage=stage, expected=size, combined=full, material=material,
                                                  texture=tex, retained=held, passed=passed))
                    if args.local_window:
                        verify_hidden(editor, main, report, stage)
                    if images:
                        stages = report['textureImages']['stages']
                        # Hold the first image and the immediately preceding same-project snapshot independently.
                        keep = {'initial': 1, 'reopen-same-size': 2}.get(stage, 0)
                        stages[stage] = read_images(editor, probe, trace, 22, keep, ['current'], *size, blue)
                        if opened == 0:
                            texture.write_bytes(bitmap(*size, 99))
                            stages['file-changed-before-reload'] = read_images(
                                editor, probe, trace, 22, 0, ['current'], *size, blue)
                        elif opened == 1:
                            editor.verify(probe, 23)
                            report['textureImages']['staleSnapshotPreservedOutput'] = True
                        elif stage == 'reload-same-size':
                            editor.verify(probe, 24)
                            report['textureImages']['staleCachePreservedOutput'] = True
                if images:
                    report['textureImages']['stages']['after-source-and-image-release'] = read_images(
                        editor, probe, trace, 23, 1, ['retained', 'mapping'], 8, 4, 30)
                    model.write_bytes(pmd(texture_name='missing.bmp'))
                    report['reopenEvents'].append(reopen(editor, main, probe, project, args.project_fixture))
                    missing = inspect(editor, probe, trace, 18, materials | textures)
                    assert Path(missing['path']).name == 'missing.bmp' and missing['size'] == [0, 0]
                    status = editor.send(probe, 0x8069, 22)
                    assert status == -4, ('missing texture', status)
                    report['textureImages']['missingResource'] = dict(status=status, texture=missing)
                if args.local_window:
                    verify_hidden(editor, main, report, 'before-close')
                report['shutdownTimeoutSeconds'] = args.shutdown_timeout
                start_close = time.monotonic()
                editor.post(main, 0x10)
                try:
                    report['exitCode'] = process.wait(args.shutdown_timeout)
                finally:
                    report['shutdownSeconds'] = round(time.monotonic() - start_close, 3)
                assert report['exitCode'] == 0
                if args.native_dx12:
                    assert 'D3D12 native viewport failed' not in trace.read_text(encoding='utf-8')
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        report['passed'] = 'error' not in report and report.get('exitCode') == 0 and len(report['results']) == 4 and all(
            case['passed'] for case in report['results'])
        if args.texture_images:
            pixel_test = report.get('textureImages', {})
            report['passed'] = (report['passed'] and pixel_test.get('staleSnapshotPreservedOutput', False) and
                                pixel_test.get('staleCachePreservedOutput', False) and
                                len(pixel_test.get('stages', {})) == 6 and
                                pixel_test.get('missingResource', {}).get('status') == -4)
        (root / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
    for row in report['results']:
        print(row['stage'], row['combined']['size'], row['combined']['format'], row['passed'])
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('exe', 'facade', 'probe', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--native-dx12', action='store_true', help='Require a presented native DX12 frame')
    parser.add_argument('--texture-images', action='store_true', help='Require mms.scene 1.0 image capture and verify frozen image bytes')
    parser.add_argument('--project-fixture', type=Path, help='Start with a saved probe PMM and reopen with file drops')
    parser.add_argument('--local-window', choices=('hidden',), help='Use hidden windows on this desktop for the dialog-free fixture')
    parser.add_argument('--shutdown-timeout', type=int, default=120, metavar='SECONDS',
                        help='Maximum wait for normal process exit after closing the window (default 120)')
    raise SystemExit(run(parser.parse_args()))
