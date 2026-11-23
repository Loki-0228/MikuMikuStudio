"""Verify texture descriptors, resource reload and frozen leases in an ordinary MMS instance."""
import argparse
import json
from pathlib import Path
import shutil
import struct

from run_camera_motion_write_probe import digest, isolated_env
from run_geometry_probe import pmd
from run_model_import_probe import ModelImportEditor
from run_project_sync_probe import gui_test_host, private_desktop


def bmp(width, height, blue):
    pixels = bytes((blue, 95, 210, 128)) * (width * height)
    return (struct.pack('<2sIHHI', b'BM', 54 + len(pixels), 0, 0, 54) +
            struct.pack('<IiiHHIIiiII', 40, width, height, 1, 32, 0, len(pixels), 0, 0, 0, 0) + pixels)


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
    texture.write_bytes(bmp(8, 4, 30))
    project = root / 'texture.pmm'
    trace = root / 'host.log'
    env = dict(isolated_env(root), MIKUMIKUSTUDIO_TRACE_FILE=str(trace))
    report = dict(host=digest(exe), facade=digest(facade), plugin=digest(plugin),
                  backend='dx12' if args.native_dx12 else 'dx9', results=[])
    try:
        with private_desktop() as desktop:
            command = [str(exe), '--test-ui=isolated', '--test-desktop=' + desktop,
                       '--dx12' if args.native_dx12 else '--dx9']
            with gui_test_host(command, root, desktop, env, root / 'process.log') as process:
                report.update(pid=process.pid, desktop=desktop)
                editor = ModelImportEditor(process)
                main = editor.wait(lambda: next((h for h, cls, _ in editor.windows()
                                   if cls == 'Polygon Movie Maker' and editor.api.IsWindowVisible(h)), None),
                                   'MMS on the private desktop')
                probe = editor.wait(editor.probe, 'manifest-free texture probe')
                editor.load_model(main, model, 1)
                if args.native_dx12:
                    editor.wait(lambda: 'DX12 viewport presented first frame' in trace.read_text(encoding='utf-8'),
                                'native DX12 presented a frame')
                    report['nativeDx12Presented'] = True
                editor.save_as(main, project)
                editor.wait(lambda: any(h == main and project.name in title for h, _, title in editor.windows()),
                            'publish textured PMM')
                materials, textures = 128, 256
                initial = None
                for opened, (stage, size) in enumerate([('initial', [8, 4]), ('reopen-resized', [4, 8]),
                                                        ('reopen-same-size', [4, 8]), ('reload-same-size', [4, 8])]):
                    if stage == 'reload-same-size':
                        texture.write_bytes(bmp(*size, 240))
                        editor.send(main, 0x111, 278)  # View > Reload textures.
                    elif opened:
                        texture.write_bytes(bmp(*size, 80 if opened == 1 else 200))
                        editor.open(main, project)
                        editor.wait(lambda: editor.verify(probe, 20, allow_pending=True, lparam=opened),
                                    'PROJECT_OPENED for ' + stage)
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
                editor.post(main, 0x10)
                report['exitCode'] = process.wait(120)
                assert report['exitCode'] == 0
                if args.native_dx12:
                    assert 'D3D12 native viewport failed' not in trace.read_text(encoding='utf-8')
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        report['passed'] = 'error' not in report and report.get('exitCode') == 0 and len(report['results']) == 4 and all(
            case['passed'] for case in report['results'])
        (root / 'verification.json').write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
    for row in report['results']:
        print(row['stage'], row['combined']['size'], row['combined']['format'], row['passed'])
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('exe', 'facade', 'probe', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--native-dx12', action='store_true', help='Require a presented native DX12 frame')
    raise SystemExit(run(parser.parse_args()))
